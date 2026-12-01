// GullDW - PS4 Multi-Thread Downloader
// net_util.hpp - IP discovery + socket helpers
#pragma once
#include <time.h>

#include <cstdint>
#include <string>

namespace netutil {

// Returns the console's LAN IPv4 address ("192.168.1.42") for display.
// Uses a UDP getsockname trick against the default route (no sceNet*
// static imports - their NIDs are unpatched on 13.52 and calling them is
// fatal). Never blocks longer than ~1s.
std::string local_ip();

// Creates a TCP client socket connected to host:port with a connect timeout.
// Returns fd >= 0 on success, -1 on failure (errText filled).
int tcp_connect(const std::string& host, uint16_t port, int timeout_ms, std::string& errText);

// Resolves host to the first IPv4 address as dotted string; "" on failure.
std::string resolve_host(const std::string& host);

} // namespace netutil
