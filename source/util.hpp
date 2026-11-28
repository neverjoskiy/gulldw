// GullDW - PS4 Multi-Thread Downloader
// util.hpp - string / filesystem / formatting helpers (C++17, POSIX only)
#pragma once
#include <time.h>

#include <cstdint>
#include <string>
#include <vector>

namespace util {

// ---------- strings ----------
std::string trim(const std::string& s);
std::string to_lower(const std::string& s);
bool starts_with(const std::string& s, const std::string& prefix);
bool ends_with(const std::string& s, const std::string& suffix);
std::string replace_all(std::string s, const std::string& from, const std::string& to);
std::vector<std::string> split(const std::string& s, char sep);

// ---------- URL helpers ----------
// Returns the file name part of a URL path (without query string), or "".
std::string url_filename(const std::string& url);
// Percent-decodes a string ("hello%20world" -> "hello world").
std::string url_decode(const std::string& s);
// Percent-encodes a URL path/query value when embedding it in HTML.
std::string html_escape(const std::string& s);
// Produces a safe file name for /data/pkg (no slashes, "..", control chars).
std::string sanitize_filename(const std::string& name);

// ---------- formatting ----------
std::string human_size(uint64_t bytes);        // "1.42 GB"
std::string human_speed(double bytes_per_sec); // "42.7 MB/s"
std::string human_eta(uint64_t seconds);       // "1h 02m", "3m 45s", "-"
std::string json_escape(const std::string& s); // escapes for JSON string body
std::string utf16_to_utf8(const uint16_t* utf16, size_t max_units);
std::vector<uint16_t> utf8_to_utf16(const std::string& utf8);
std::string sprintf_str(const char* fmt, ...); // vsnprintf wrapper (max 4096)

// ---------- filesystem ----------
bool file_exists(const std::string& path);
bool mkdir_p(const std::string& path, uint32_t mode = 0777); // recursive mkdir
uint64_t file_size(const std::string& path);
bool read_text_file(const std::string& path, std::string& out);
// Atomic write: writes to "<path>.tmp" then rename()s over <path>.
bool atomic_write_text(const std::string& path, const std::string& data);
bool delete_file(const std::string& path);

// ---------- time ----------
uint64_t now_ms();
std::string now_string(); // "2026-11-28 14:03:11"

} // namespace util
