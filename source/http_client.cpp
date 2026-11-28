// GullDW - PS4 Multi-Thread Downloader
// http_client.cpp
#include "http_client.hpp"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "log.hpp"
#include "net_util.hpp"
#include "util.hpp"

#ifdef GULL_HAVE_LIBCURL
#include <curl/curl.h>
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace httpx {

namespace {

struct Url {
    bool valid = false;
    bool tls = false;
    std::string host;
    uint16_t port = 80;
    std::string path; // includes leading '/' (plus query)
};

Url parse_url(const std::string& url) {
    Url u;
    size_t scheme = url.find("://");
    if (scheme == std::string::npos || scheme == 0) return u;
    std::string schemeStr = util::to_lower(url.substr(0, scheme));
    if (schemeStr == "http") {
        u.tls = false;
        u.port = 80;
    } else if (schemeStr == "https") {
        u.tls = true;
        u.port = 443;
    } else {
        return u;
    }
    std::string rest = url.substr(scheme + 3);
    size_t slash = rest.find('/');
    std::string hostport = (slash == std::string::npos) ? rest : rest.substr(0, slash);
    u.path = (slash == std::string::npos) ? "/" : rest.substr(slash);
    if (hostport.empty()) return u;
    if (hostport[0] == '[') {
        // IPv6 literal [..]:port - not supported (IPv4 only console use case)
        return u;
    }
    size_t colon = hostport.rfind(':');
    if (colon != std::string::npos) {
        u.host = hostport.substr(0, colon);
        std::string portStr = hostport.substr(colon + 1);
        int p = atoi(portStr.c_str());
        if (p > 0 && p < 65536) u.port = (uint16_t)p;
    } else {
        u.host = hostport;
    }
    if (u.host.empty()) return u;
    u.valid = true;
    return u;
}

std::string normalize_host(const std::string& host) {
    return util::to_lower(host);
}

std::string resolve_location(const std::string& baseUrl, const Url& base, const std::string& loc) {
    if (util::starts_with(util::to_lower(loc), "http://") ||
        util::starts_with(util::to_lower(loc), "https://"))
        return loc;
    // Relative Location: resolve against base scheme/host/port
    if (!loc.empty() && loc[0] == '/') {
        char buf[32];
        snprintf(buf, sizeof(buf), "%u", (unsigned)base.port);
        std::string portSuffix = ":";
        portSuffix += buf;
        return base.tls ? "https://" + base.host + (base.port == 443 ? "" : portSuffix) + loc
                        : "http://" + base.host + (base.port == 80 ? "" : portSuffix) + loc;
    }
    // Last path segment replacement (rare for pkg hosts)
    size_t qp = baseUrl.find('?');
    size_t slash = baseUrl.rfind('/', qp == std::string::npos ? baseUrl.size() : qp);
    if (slash == std::string::npos) return baseUrl;
    return baseUrl.substr(0, slash + 1) + loc;
}

bool recv_some(int fd, std::string& buf) {
    char tmp[16384];
    ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
    if (n <= 0) {
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) return false;
        return false;
    }
    buf.append(tmp, (size_t)n);
    return true;
}

bool send_all(int fd, const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, len - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}

// Reads until "\r\n\r\n" (max 32 KB). Returns false on error / overflow.
bool read_head(int fd, std::string& raw) {
    size_t scanFrom = 0;
    while (raw.size() < 32768) {
        size_t pos = raw.find("\r\n\r\n", scanFrom);
        if (pos != std::string::npos) {
            raw.resize(pos + 4);
            return true;
        }
        scanFrom = raw.size() > 3 ? raw.size() - 3 : 0;
        if (!recv_some(fd, raw)) return false;
    }
    return false;
}

bool parse_head(const std::string& raw, ResponseHead& head) {
    size_t lineEnd = raw.find("\r\n");
    if (lineEnd == std::string::npos) return false;
    std::string statusLine = raw.substr(0, lineEnd);
    // "HTTP/1.1 206 Partial Content"
    if (statusLine.compare(0, 5, "HTTP/") != 0) return false;
    size_t sp1 = statusLine.find(' ');
    if (sp1 == std::string::npos) return false;
    head.status = atoi(statusLine.c_str() + sp1 + 1);

    size_t pos = lineEnd + 2;
    while (pos < raw.size()) {
        size_t eol = raw.find("\r\n", pos);
        if (eol == std::string::npos || eol == pos) break;
        std::string line = raw.substr(pos, eol - pos);
        pos = eol + 2;
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = util::to_lower(util::trim(line.substr(0, colon)));
        std::string val = util::trim(line.substr(colon + 1));
        head.headers[key] = val;
    }
    return head.status != 0;
}

int open_connection(const Url& u, std::string& errText) {
    if (u.tls) {
#ifdef GULL_HAVE_LIBCURL
        errText.clear();
        return 0; // connections are handled by curl for TLS
#else
        errText = "HTTPS support requires libcurl (rebuild with GULL_HAVE_LIBCURL)";
        return -1;
#endif
    }
    return netutil::tcp_connect(u.host, u.port, 20000, errText);
}

// Raw-socket GET used for http:// URLs.
Err raw_get(const std::string& url, const std::string& range, int maxRedirects,
            const Callbacks& cb, ResponseHead* outHead, std::string* errText) {
    Url u = parse_url(url);
    if (!u.valid) {
        if (errText) *errText = "invalid URL: " + url;
        return Err::BadUrl;
    }

    std::string current = url;
    for (int redirect = 0; redirect <= maxRedirects; redirect++) {
        u = parse_url(current);
        if (!u.valid) {
            if (errText) *errText = "invalid URL: " + current;
            return Err::BadUrl;
        }

        std::string connErr;
        int fd = open_connection(u, connErr);
        if (fd < 0) {
            if (errText) *errText = connErr;
            return Err::Connect;
        }

        std::string hostHeader = normalize_host(u.host);
        if (!((u.tls && u.port == 443) || (!u.tls && u.port == 80)))
            hostHeader += util::sprintf_str(":%u", (unsigned)u.port);

        std::string req = "GET " + u.path + " HTTP/1.1\r\n";
        req += "Host: " + hostHeader + "\r\n";
        req += "User-Agent: GullDW/1.0\r\n";
        req += "Accept: */*\r\n";
        req += "Accept-Encoding: identity\r\n";
        req += "Connection: close\r\n";
        if (!range.empty()) req += "Range: " + range + "\r\n";
        req += "\r\n";

        if (!send_all(fd, req.data(), req.size())) {
            close(fd);
            return Err::Send;
        }

        std::string raw;
        if (!read_head(fd, raw)) {
            close(fd);
            return Err::BadResponse;
        }
        ResponseHead head;
        if (!parse_head(raw, head)) {
            close(fd);
            return Err::BadResponse;
        }

        int status = head.status;
        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308)) {
            std::string loc = head.location();
            close(fd);
            if (loc.empty()) return Err::BadResponse;
            current = resolve_location(current, u, loc);
            continue;
        }

        if (outHead) *outHead = head;
        if (cb.on_head && !cb.on_head(status, head)) {
            close(fd);
            return Err::Aborted;
        }
        if (status < 200 || status >= 300) {
            close(fd);
            return Err::Status;
        }

        // ---- body streaming ----
        bool isChunked = head.chunked();
        uint64_t contentLen = head.content_length();

        if (isChunked) {
            std::string buf;
            bool done = false;
            while (!done) {
                // ensure we have at least one line
                size_t nl;
                while ((nl = buf.find("\r\n")) == std::string::npos) {
                    if (!recv_some(fd, buf)) {
                        close(fd);
                        return Err::Recv;
                    }
                }
                std::string sizeLine = buf.substr(0, nl);
                buf.erase(0, nl + 2);
                uint64_t chunkLen = strtoull(sizeLine.c_str(), nullptr, 16);
                if (chunkLen == 0) {
                    done = true;
                    break;
                }
                while (buf.size() < chunkLen + 2) { // chunk data + CRLF
                    if (!recv_some(fd, buf)) {
                        close(fd);
                        return Err::Recv;
                    }
                }
                if (cb.on_body && !cb.on_body(buf.data(), (size_t)chunkLen)) {
                    close(fd);
                    return Err::Aborted;
                }
                buf.erase(0, (size_t)chunkLen + 2);
            }
            close(fd);
            return Err::None;
        }

        if (contentLen != (uint64_t)-1) {
            uint64_t remaining = contentLen;
            char tmp[16384];
            while (remaining > 0) {
                size_t want = (remaining < sizeof(tmp)) ? (size_t)remaining : sizeof(tmp);
                ssize_t n = recv(fd, tmp, want, 0);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) {
                    close(fd);
                    return Err::Recv;
                }
                if (cb.on_body && !cb.on_body(tmp, (size_t)n)) {
                    close(fd);
                    return Err::Aborted;
                }
                remaining -= (uint64_t)n;
            }
            close(fd);
            return Err::None;
        }

        // Unknown length: stream until EOF
        char tmp[16384];
        while (true) {
            ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) {
                close(fd);
                return Err::Recv;
            }
            if (n == 0) break; // EOF = end of body
            if (cb.on_body && !cb.on_body(tmp, (size_t)n)) {
                close(fd);
                return Err::Aborted;
            }
        }
        close(fd);
        return Err::None;
    }
    if (errText) *errText = "too many redirects";
    return Err::Redirects;
}

#ifdef GULL_HAVE_LIBCURL

struct CurlCtx {
    const Callbacks* cb;
    ResponseHead* outHead;
    ResponseHead head; // accumulates final response headers
    bool aborted = false;
};

size_t curl_header_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    CurlCtx* ctx = (CurlCtx*)userdata;
    size_t len = size * nmemb;
    std::string line(ptr, len);
    // A new "HTTP/1.x NNN" line resets the accumulated head (redirect hops)
    if (line.compare(0, 5, "HTTP/") == 0) {
        ctx->head = ResponseHead();
        size_t sp1 = line.find(' ');
        if (sp1 != std::string::npos) ctx->head.status = atoi(line.c_str() + sp1 + 1);
    } else {
        size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string key = util::to_lower(util::trim(line.substr(0, colon)));
            std::string val = util::trim(line.substr(colon + 1));
            if (!val.empty() && val.back() == '\r') val.pop_back();
            ctx->head.headers[key] = val;
        }
    }
    return len;
}

size_t curl_write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    CurlCtx* ctx = (CurlCtx*)userdata;
    size_t len = size * nmemb;
    if (ctx->aborted) return 0;
    if (ctx->cb->on_body && !ctx->cb->on_body(ptr, len)) {
        ctx->aborted = true;
        return 0; // abort transfer -> CURLE_WRITE_ERROR
    }
    return len;
}

Err curl_get(const std::string& url, const std::string& range, int maxRedirects,
             const Callbacks& cb, ResponseHead* outHead, std::string* errText) {
    CURL* c = curl_easy_init();
    if (!c) return Err::CurlInit;
    CurlCtx ctx;
    ctx.cb = &cb;
    ctx.outHead = outHead;

    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, (long)maxRedirects);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "GullDW/1.0");
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "identity");
    curl_easy_setopt(c, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 20000L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L);   // < 1 KB/s
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);      // for 30s -> abort
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, curl_header_cb);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &ctx);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &ctx);
    if (!range.empty()) curl_easy_setopt(c, CURLOPT_RANGE, range.c_str());

    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);

    if (outHead) *outHead = ctx.head;
    if (ctx.head.status != 0) ctx.head.status = (int)code;

    if (rc == CURLE_WRITE_ERROR && ctx.aborted) return Err::Aborted;
    if (rc == CURLE_OK) {
        if (code >= 400) return Err::Status;
        return Err::None;
    }
    if (errText) *errText = std::string("curl: ") + curl_easy_strerror(rc);
    switch (rc) {
    case CURLE_COULDNT_RESOLVE_HOST: return Err::Dns;
    case CURLE_COULDNT_CONNECT: return Err::Connect;
    case CURLE_OPERATION_TIMEDOUT: return Err::Recv;
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_PEER_FAILED_VERIFICATION: return Err::Tls;
    case CURLE_TOO_MANY_REDIRECTS: return Err::Redirects;
    default: return Err::Recv;
    }
}
#endif // GULL_HAVE_LIBCURL

} // namespace

const char* err_text(Err e) {
    switch (e) {
    case Err::None: return "ok";
    case Err::BadUrl: return "invalid URL";
    case Err::Dns: return "DNS failure";
    case Err::Connect: return "connection failed";
    case Err::Send: return "send failed";
    case Err::Recv: return "receive failed / timeout";
    case Err::Tls: return "TLS failure";
    case Err::BadResponse: return "malformed HTTP response";
    case Err::Aborted: return "aborted";
    case Err::Redirects: return "too many redirects";
    case Err::Status: return "HTTP error status";
    case Err::CurlInit: return "libcurl init failed";
    }
    return "unknown";
}

bool ResponseHead::has(const char* key) const {
    return headers.find(key) != headers.end();
}

std::string ResponseHead::get(const char* key) const {
    auto it = headers.find(key);
    return it != headers.end() ? it->second : std::string();
}

uint64_t ResponseHead::content_length() const {
    std::string v = get("content-length");
    if (v.empty()) return (uint64_t)-1;
    char* endp = nullptr;
    uint64_t n = strtoull(v.c_str(), &endp, 10);
    if (endp == v.c_str()) return (uint64_t)-1;
    return n;
}

uint64_t ResponseHead::content_range_total() const {
    // "bytes 0-0/12345" or "bytes */12345"
    std::string v = get("content-range");
    if (v.empty()) return (uint64_t)-1;
    size_t slash = v.rfind('/');
    if (slash == std::string::npos) return (uint64_t)-1;
    std::string total = util::trim(v.substr(slash + 1));
    if (total == "*") return (uint64_t)-1;
    char* endp = nullptr;
    uint64_t n = strtoull(total.c_str(), &endp, 10);
    if (endp == total.c_str()) return (uint64_t)-1;
    return n;
}

bool ResponseHead::chunked() const {
    std::string v = util::to_lower(get("transfer-encoding"));
    return v.find("chunked") != std::string::npos;
}

Err get(const std::string& url, const std::string& range, int maxRedirects, const Callbacks& cb,
        ResponseHead* outHead, std::string* errText) {
    Url u = parse_url(url);
    if (!u.valid) {
        if (errText) *errText = "invalid URL: " + url;
        return Err::BadUrl;
    }
#ifdef GULL_HAVE_LIBCURL
    if (u.tls) return curl_get(url, range, maxRedirects, cb, outHead, errText);
#else
    if (u.tls) {
        if (errText)
            *errText = "HTTPS requires libcurl support in this build (GULL_HAVE_LIBCURL)";
        return Err::Tls;
    }
#endif
    return raw_get(url, range, maxRedirects, cb, outHead, errText);
}

ProbeResult probe(const std::string& url) {
    ProbeResult pr;
    ResponseHead head;
    Callbacks cb;
    cb.on_head = [](int status, const ResponseHead&) -> bool { (void)status; return true; };
    cb.on_body = [](const char*, size_t) { return false; }; // stop as soon as body starts
    Err e = get(url, "bytes=0-0", 5, cb, &head, &pr.errText);
    if (e == Err::Aborted) {
        // expected: we abort as soon as the 1-byte body arrives
        e = Err::None;
    }
    if (e != Err::None) {
        pr.err = e;
        return pr;
    }
    if (head.status == 206) {
        pr.ok = true;
        pr.ranges = true;
        pr.sizeKnown = true;
        pr.size = head.content_range_total();
        if (pr.size == (uint64_t)-1) {
            pr.sizeKnown = false;
            pr.ok = false;
            pr.errText = "206 without Content-Range";
        }
        return pr;
    }
    if (head.status == 200) {
        pr.ok = true;
        pr.ranges = false;
        uint64_t cl = head.content_length();
        pr.sizeKnown = (cl != (uint64_t)-1);
        pr.size = pr.sizeKnown ? cl : 0;
        return pr;
    }
    pr.err = Err::Status;
    pr.errText = util::sprintf_str("probe HTTP %d", head.status);
    return pr;
}

bool https_supported() {
#ifdef GULL_HAVE_LIBCURL
    return true;
#else
    return false;
#endif
}

bool init_global(std::string& errText) {
    (void)errText;
#ifdef GULL_HAVE_LIBCURL
    CURLcode rc = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (rc != CURLE_OK) {
        errText = "curl_global_init failed";
        return false;
    }
#endif
    return true;
}

void shutdown_global() {
#ifdef GULL_HAVE_LIBCURL
    curl_global_cleanup();
#endif
}

} // namespace httpx
