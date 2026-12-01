// GullDW - PS4 Multi-Thread Downloader
// net_util.cpp
#include "net_util.hpp"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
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

} // namespace

std::string local_ip() {
    std::string ip = ip_via_udp_trick();
    if (ip.empty()) ip = "127.0.0.1";
    return ip;
}

std::string resolve_host(const std::string& host) {
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    int rc = getaddrinfo(host.c_str(), nullptr, &hints, &res);
    if (rc != 0 || !res) {
        if (res) freeaddrinfo(res);
        return "";
    }
    char buf[INET_ADDRSTRLEN] = {0};
    sockaddr_in* sa = (sockaddr_in*)res->ai_addr;
    inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf));
    freeaddrinfo(res);
    return buf;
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
