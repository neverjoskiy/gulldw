// GullDW - PS4 Multi-Thread Downloader
// orbis_api.cpp
#include "orbis_api.hpp"

#include "log.hpp"
#include "util.hpp"

namespace orbis {

int load_module(const char* path) {
    int res = 0;
    int handle = sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, &res);
    if (handle < 0) {
        LOGW("load_module(%s) failed: handle=0x%08X res=0x%08X", path, (uint32_t)handle,
             (uint32_t)res);
        return handle;
    }
    LOGI("load_module(%s) ok handle=%d", path, handle);
    return handle;
}

bool dlsym(int handle, const char* name, void** out) {
    int r = sceKernelDlsym(handle, name, out);
    if (r != 0) {
        LOGE("dlsym(%s) failed: 0x%08X", name, (uint32_t)r);
        return false;
    }
    return true;
}

bool resolve(const char* sprxPath, const char* symbol, void** out, std::string* errText) {
    int h = load_module(sprxPath);
    if (h < 0) {
        if (errText) *errText = util::sprintf_str("load %s failed (0x%08X)", sprxPath, (uint32_t)h);
        return false;
    }
    if (!dlsym(h, symbol, out)) {
        if (errText)
            *errText = util::sprintf_str("symbol %s not found in %s", symbol, sprxPath);
        return false;
    }
    return true;
}

bool get_foreground_user(int32_t* userId) {
    int32_t r = sceUserServiceGetForegroundUser(userId);
    if (r != 0) {
        LOGE("sceUserServiceGetForegroundUser failed: 0x%08X", (uint32_t)r);
        return false;
    }
    return true;
}

void power_tick() {
    sceSystemServicePowerTick();
}

} // namespace orbis
