// GullDW - PS4 Multi-Thread Downloader
// http_client.hpp - minimal HTTP/1.1 client (raw sockets) + libcurl for HTTPS
//
// Supports: GET with Range headers, redirects, Content-Length and chunked
// bodies, read/write timeouts, cancel via callback return value.
// HTTPS requires libcurl (GULL_HAVE_LIBCURL). HTTP works with plain POSIX
// sockets, exactly like the OpenOrbis "networking" sample.
#pragma once
#include <time.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>

namespace httpx {

enum class Err {
    None = 0,
    BadUrl,
    Dns,
    Connect,
    Send,
    Recv,
    Tls,
    BadResponse,
    Aborted,   // callback requested cancellation
    Redirects, // too many redirects
    Status,    // 4xx/5xx (status code available in outHead)
    CurlInit,  // libcurl global init failed
};

const char* err_text(Err e);

struct ResponseHead {
    int status = 0;
    std::map<std::string, std::string> headers; // keys lower-cased

    bool has(const char* key) const;
    std::string get(const char* key) const;
    std::string location() const { return get("location"); }
    // Content-Length or (uint64_t)-1 when absent / non-numeric.
    uint64_t content_length() const;
    // Parses "bytes 0-0/12345" -> 12345, or (uint64_t)-1.
    uint64_t content_range_total() const;
    bool chunked() const;
};

struct Callbacks {
    // Called once per received response head (after redirects are followed by
    // the caller). Return false to abort.
    std::function<bool(int status, const ResponseHead&)> on_head;
    // Called per decoded body chunk. Return false to abort.
    std::function<bool(const char* data, size_t len)> on_body;
};

// Performs GET url (optionally with a "bytes=a-b" Range header).
// Redirects (3xx + Location) are followed up to maxRedirects times.
// On success returns Err::None and fills *outHead (if given) with the final
// response head. on_head is invoked for every non-redirect response.
Err get(const std::string& url, const std::string& range, int maxRedirects, const Callbacks& cb,
        ResponseHead* outHead = nullptr, std::string* errText = nullptr);

struct ProbeResult {
    bool ok = false;
    uint64_t size = 0;
    bool sizeKnown = false;
    bool ranges = false;   // server accepted a range request (HTTP 206)
    Err err = Err::None;
    std::string errText;
};

// Probes a URL: issues "Range: bytes=0-0" to discover size + range support.
ProbeResult probe(const std::string& url);

// curl_global_init/cleanup when built with libcurl. Safe no-ops otherwise.
bool init_global(std::string& errText);
void shutdown_global();

// True when this build contains HTTPS support.
bool https_supported();

} // namespace httpx
