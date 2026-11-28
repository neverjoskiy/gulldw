// GullDW - PS4 Multi-Thread Downloader
// bgft_installer.hpp - trigger .pkg installation through PS4 system services
#pragma once
#include <time.h>

#include <cstdint>
#include <string>

namespace bgft {

// Loads libSceBgft.sprx, allocates the BGFT heap and calls
// sceBgftServiceIntInit(). Safe to call multiple times.
bool init(std::string& errText);

// Registers a local package (path relative to the app sandbox, e.g.
// /data/pkg/foo.pkg) as a BGFT install task. The BGFT service runs outside
// the sandbox, so the path is transparently mapped to /user/data/...
// Returns true and fills taskId (>= 0) on success.
bool install_local_pkg(const std::string& pkgPath, int& taskId, std::string& errText);

// Fallback route: sceAppInstUtilAppInstallPkg() (works when BGFT task
// registration is refused on some firmware/GoldHEN combinations).
bool install_appinst(const std::string& pkgPath, std::string& errText);

// Install progress for a registered task; percent 0..100.
bool get_task_progress(int taskId, uint32_t* percent, std::string& errText);

} // namespace bgft
