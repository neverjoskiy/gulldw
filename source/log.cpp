// GullDW - PS4 Multi-Thread Downloader
// log.cpp
#include "log.hpp"

#include <cstdarg>
#include <cstdio>
#include <mutex>

#include "util.hpp"

namespace logx {

namespace {
std::mutex g_mutex;
FILE* g_file = nullptr;
} // namespace

void init(const std::string& path) {
    std::lock_guard<std::mutex> g(g_mutex);
    if (g_file) fclose(g_file);
    g_file = fopen(path.c_str(), "ab");
}

void write_line(const char* level, const char* fmt, ...) {
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    std::lock_guard<std::mutex> g(g_mutex);
    if (g_file) {
        fprintf(g_file, "[%s] %s %s\n", util::now_string().c_str(), level, msg);
        fflush(g_file);
    }
}

void close() {
    std::lock_guard<std::mutex> g(g_mutex);
    if (g_file) {
        fclose(g_file);
        g_file = nullptr;
    }
}

} // namespace logx
