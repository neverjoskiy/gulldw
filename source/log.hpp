// GullDW - PS4 Multi-Thread Downloader
// log.hpp - simple file logger (writes to /data/gulldw/gulldw.log)
#pragma once
#include <time.h>

#include <string>

namespace logx {

void init(const std::string& path);
void write_line(const char* level, const char* fmt, ...);
void close();

} // namespace logx

#define LOGI(...) logx::write_line("INFO", __VA_ARGS__)
#define LOGW(...) logx::write_line("WARN", __VA_ARGS__)
#define LOGE(...) logx::write_line("ERR ", __VA_ARGS__)
