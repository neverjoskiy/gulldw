// GullDW - PS4 Multi-Thread Downloader
// net_util.cpp
#include "net_util.hpp"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include "log.hpp"
#include "orbis_api.hpp"
#include "util.hpp"

// NOTE: libSceNetCtl (sceNetCtlInit / sceNetCtlGetInfo) is intentionally NOT
// imported statically. On firmware 13.52 with GoldHEN its NID
// (0x9C22F437266C7790 in libSceNet) is not patched, and the first call to an
// unresolved static import is FATAL (PRX_NOT_RESOLVED_FUNCTION, see
// docs/TROUBLESHOOTING.md §6.2). local_ip() uses the UDP getsockname trick
// below, which needs no sceNet* symbols at all.

namespace netutil {

namespace {

std::string ip_via_udp_trick() {
    // connect() a UDP socket to a public address (no packets are sent) and
    // read the local address the kernel picked for the default route.
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return "";
    sockaddr_in remote;
    memset(&remote, 0, sizeof(remote));
    remote.sin_family = AF_INET;
    remote.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &remote.sin_addr);
    std::string ip;
    if (connect(fd, (sockaddr*)&remote, sizeof(remote)) == 0) {
        sockaddr_in local;
        socklen_t len = sizeof(local);
        if (getsockname(fd, (sockaddr*)&local, &len) == 0) {
            char buf[INET_ADDRSTRLEN] = {0};
            if (inet_ntop(AF_INET, &local.sin_addr, buf, sizeof(buf))) ip = buf;
        }
    }
    close(fd);
    if (ip == "0.0.0.0") ip = "";
    return ip;
}

// Hand-rolled DNS A query (no getaddrinfo -> no resolvconf -> no libSceNet).
// Sends a UDP A/IN query to the default resolver (8.8.8.8 / 1.1.1.1) and
// parses the first A record. Returns dotted-quad or "" on failure.
std::string dns_query_a(const std::string& host) {
    // Build the DNS query.
    std::string q;
    auto push16 = [&q](uint16_t v) { q.push_back((char)(v >> 8)); q.push_back((char)(v & 0xff)); };
    uint16_t txid = (uint16_t)(util::now_ms() & 0xffff);
    push16(txid);
    push16(0x0100); // RD=1
    push16(1);      // QDCOUNT
    push16(0);      // ANCOUNT
    push16(0);      // NSCOUNT
    push16(0);      // ARCOUNT
    // encode labels properly
    std::string labels;
    size_t start = 0;
    while (start < host.size()) {
        size_t dot = host.find('.', start);
        if (dot == std::string::npos) dot = host.size();
        size_t len = dot - start;
        if (len > 63) return "";
        labels.push_back((char)len);
        labels.append(host, start, len);
        start = dot + 1;
    }
    labels.push_back(0); // root
    q += labels;
    push16(1); // QTYPE A
    push16(1); // QCLASS IN

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return "";
    struct timeval tv;
    tv.tv_sec = 2;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    static const char* resolvers[] = {"8.8.8.8", "1.1.1.1"};
    std::string ip;
    for (const char* r : resolvers) {
        sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(53);
        if (inet_pton(AF_INET, r, &dst.sin_addr) != 1) continue;
        if (sendto(fd, q.data(), q.size(), 0, (sockaddr*)&dst, sizeof(dst)) < 0) continue;

        char buf[1500];
        ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, nullptr, nullptr);
        if (n < 12) continue;
        // verify txid + QR
        if ((unsigned char)buf[0] != (txid >> 8) || (unsigned char)buf[1] != (txid & 0xff)) continue;
        if ((buf[2] & 0x80) == 0) continue; // not a response
        uint16_t ancount = ((unsigned char)buf[6] << 8) | (unsigned char)buf[7];
        if (ancount == 0) continue;
        // skip question
        size_t p = 12;
        while (p < (size_t)n && buf[p] != 0) p += (unsigned char)buf[p] + 1;
        p += 5; // null + QTYPE + QCLASS
        for (uint16_t i = 0; i < ancount && p + 10 <= (size_t)n; i++) {
            // name (possibly compressed)
            if ((buf[p] & 0xc0) == 0xc0) p += 2;
            else { while (p < (size_t)n && buf[p] != 0) p += (unsigned char)buf[p] + 1; p += 1; }
            if (p + 10 > (size_t)n) break;
            uint16_t type = ((unsigned char)buf[p] << 8) | (unsigned char)buf[p + 1];
            uint16_t rdlen = ((unsigned char)buf[p + 8] << 8) | (unsigned char)buf[p + 9];
            p += 10;
            if (type == 1 && rdlen == 4 && p + 4 <= (size_t)n) {
                char obuf[INET_ADDRSTRLEN] = {0};
                inet_ntop(AF_INET, buf + p, obuf, sizeof(obuf));
                ip = obuf;
                break;
            }
            p += rdlen;
        }
        if (!ip.empty()) break;
    }
    close(fd);
    return ip;
}

} // namespace

std::string local_ip() {
    std::string ip = ip_via_udp_trick();
    if (ip.empty()) ip = "127.0.0.1";
    return ip;
}

std::string resolve_host(const std::string& host) {
    // If host is already a dotted-quad IPv4 literal, use it directly.
    {
        sockaddr_in a;
        memset(&a, 0, sizeof(a));
        if (inet_pton(AF_INET, host.c_str(), &a.sin_addr) == 1) return host;
    }
    // Minimal DNS A-record query over UDP. getaddrinfo() is intentionally NOT
    // used: glibc's getaddrinfo pulls resolvconf.lo which references
    // sceNetGetDnsInfo (libSceNet, NID 0x9C22F437266C7790) - unpatched on
    // 13.52, the first call is fatal (PRX_NOT_RESOLVED_FUNCTION). A hand-rolled
    // query needs only socket/sendto/recvfrom (libkernel).
    std::string ip = dns_query_a(host);
    return ip;
}

int tcp_connect(const std::string& host, uint16_t port, int timeout_ms, std::string& errText) {
    std::string ip = resolve_host(host);
    if (ip.empty()) {
        errText = "DNS resolution failed for " + host;
        return -1;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        errText = "socket() failed: " + std::string(strerror(errno));
        return -1;
    }

    // SIGPIPE would kill the process on send/recv to a closed socket.
#ifdef SO_NOSIGPIPE
    int nosig = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &nosig, sizeof(nosig));
#endif

    // non-blocking connect with timeout
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, ip.c_str(), &addr.sin_addr);

    int rc = connect(fd, (sockaddr*)&addr, sizeof(addr));
    if (rc != 0) {
        if (errno != EINPROGRESS) {
            errText = "connect() failed: " + std::string(strerror(errno));
            close(fd);
            return -1;
        }
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        struct timeval tv;
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        rc = select(fd + 1, nullptr, &wfds, nullptr, &tv);
        if (rc <= 0) {
            errText = "connect() timed out";
            close(fd);
            return -1;
        }
        int soerr = 0;
        socklen_t olen = sizeof(soerr);
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &olen);
        if (soerr != 0) {
            errText = "connect() error: " + std::string(strerror(soerr));
            close(fd);
            return -1;
        }
    }

    // back to blocking mode for the transfer loops
    fcntl(fd, F_SETFL, flags);

    struct timeval rw;
    rw.tv_sec = 15;
    rw.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rw, sizeof(rw));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &rw, sizeof(rw));

    return fd;
}

} // namespace netutil
