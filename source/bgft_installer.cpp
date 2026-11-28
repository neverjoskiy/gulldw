// GullDW - PS4 Multi-Thread Downloader
// bgft_installer.cpp
//
// ABI notes (verified against a shipping PS4 homebrew installer, SSPI):
//  - struct SceBgftDownloadParam is 104 bytes with packageSize (uint64) at
//    offset 96. The OpenOrbis orbis/Bgft.h header wrongly declares packageSize
//    as uint32_t, so we define our own struct and static_assert the layout.
//  - sceBgftServiceIntDownloadRegisterTaskByStorageEx(&ex, &taskId) installs a
//    package from local storage. The BGFT service lives outside the app
//    sandbox: a file at /data/pkg/x.pkg must be passed as /user/data/pkg/x.pkg.
//  - Option flag 0x10000 = SCE_BGFT_TASK_OPT_DISABLE_CDN_QUERY_PARAM.
//  - entitlementType 5 works for local game packages on GoldHEN consoles.
#include "bgft_installer.hpp"

#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <sys/stat.h>
#include <cstdlib>
#include <mutex>

#include "log.hpp"
#include "orbis_api.hpp"
#include "util.hpp"

namespace bgft {

namespace {

#pragma pack(push, 8)
struct GullBgftDownloadParam {
    int32_t userId;
    int32_t entitlementType;
    const char* id;               // "" (content id is read from the pkg itself)
    const char* contentUrl;       // /user/data/pkg/<name> for storage installs
    const char* contentExUrl;     // NULL
    const char* contentName;      // display name
    const char* iconPath;         // ""
    const char* skuId;            // NULL
    uint32_t option;              // ORBIS_BGFT_TASK_OPT_DISABLE_CDN_QUERY_PARAM
    const char* playgoScenarioId; // "0"
    const char* releaseDate;      // NULL
    const char* packageType;      // ""
    const char* packageSubType;   // ""
    uint64_t packageSize;
};
#pragma pack(pop)

struct GullBgftDownloadParamEx {
    GullBgftDownloadParam params;
    uint32_t slot;
};

// Verified 64-byte progress layout (OpenOrbis header uses 32-bit sizes: wrong).
struct GullBgftTaskProgress {
    uint32_t bits;
    int32_t errorResult;
    uint64_t length;
    uint64_t transferred;
    uint64_t lengthTotal;
    uint64_t transferredTotal;
    uint32_t numIndex;
    uint32_t numTotal;
    uint32_t restSec;
    uint32_t restSecTotal;
    int32_t preparingPercent;
    int32_t localCopyPercent;
};

static_assert(sizeof(GullBgftDownloadParam) == 104, "BGFT param ABI mismatch");
static_assert(offsetof(GullBgftDownloadParam, packageSize) == 96, "packageSize offset mismatch");
static_assert(sizeof(GullBgftDownloadParamEx) == 112, "BGFT paramEx ABI mismatch");
static_assert(sizeof(GullBgftTaskProgress) == 64, "BGFT progress ABI mismatch");

typedef int32_t (*fn_bgft_int_init)(void* initParams);
typedef int32_t (*fn_bgft_register_by_storage_ex)(void* paramsEx, int32_t* taskId);
typedef int32_t (*fn_bgft_get_progress)(int32_t taskId, void* progress);
typedef int32_t (*fn_bgft_download_start)(int32_t taskId);

struct BgftState {
    void* heap = nullptr;
    fn_bgft_int_init initFn = nullptr;
    fn_bgft_register_by_storage_ex registerFn = nullptr;
    fn_bgft_get_progress progressFn = nullptr;
    fn_bgft_download_start startFn = nullptr;
    bool ready = false;
    std::string lastError;
};

BgftState g_bgft;
std::mutex g_bgftM;

constexpr size_t BGFT_HEAP_SIZE = 1024 * 1024; // 1 MB, same as SSPI

} // namespace

bool init(std::string& errText) {
    std::lock_guard<std::mutex> g(g_bgftM);
    if (g_bgft.ready) return true;

    void* initP = nullptr;
    void* regP = nullptr;
    void* progP = nullptr;
    void* startP = nullptr;

    int h = orbis::load_module("/system/common/lib/libSceBgft.sprx");
    if (h < 0) {
        errText = "cannot load libSceBgft.sprx";
        return false;
    }
    if (!orbis::dlsym(h, "sceBgftServiceIntInit", &initP) ||
        !orbis::dlsym(h, "sceBgftServiceIntDownloadRegisterTaskByStorageEx", &regP)) {
        errText = "BGFT symbols not found";
        return false;
    }
    orbis::dlsym(h, "sceBgftServiceDownloadGetProgress", &progP); // optional
    orbis::dlsym(h, "sceBgftServiceIntDownloadStartTask", &startP); // optional

    g_bgft.heap = malloc(BGFT_HEAP_SIZE);
    if (!g_bgft.heap) {
        errText = "BGFT heap allocation failed";
        return false;
    }
    memset(g_bgft.heap, 0, BGFT_HEAP_SIZE);

    struct BgftInitParams {
        void* heap;
        size_t heapSize;
    } initParams{g_bgft.heap, BGFT_HEAP_SIZE};

    fn_bgft_int_init initFn = (fn_bgft_int_init)initP;
    int32_t rc = initFn(&initParams);
    if (rc != 0 && rc != (int32_t)0x80990001 /* already initialized */) {
        errText = util::sprintf_str("sceBgftServiceIntInit failed: 0x%08X", (uint32_t)rc);
        free(g_bgft.heap);
        g_bgft.heap = nullptr;
        return false;
    }

    g_bgft.initFn = initFn;
    g_bgft.registerFn = (fn_bgft_register_by_storage_ex)regP;
    g_bgft.progressFn = (fn_bgft_get_progress)progP;
    g_bgft.startFn = (fn_bgft_download_start)startP;
    g_bgft.ready = true;
    LOGI("BGFT initialized");
    return true;
}

bool install_local_pkg(const std::string& pkgPath, int& taskId, std::string& errText) {
    taskId = -1;
    if (!init(errText)) return false;

    std::lock_guard<std::mutex> g(g_bgftM);

    int32_t userId = 0;
    if (!orbis::get_foreground_user(&userId)) {
        errText = "cannot get foreground user";
        return false;
    }

    struct stat st;
    if (stat(pkgPath.c_str(), &st) != 0) {
        errText = "pkg not accessible: " + pkgPath;
        return false;
    }
    uint64_t pkgSize = (uint64_t)st.st_size;

    // The BGFT service sees the global VFS: /data/... -> /user/data/...
    std::string contentUrl = pkgPath;
    if (util::starts_with(contentUrl, "/data/")) contentUrl = "/user" + contentUrl;

    std::string fileName = pkgPath;
    size_t slash = pkgPath.rfind('/');
    if (slash != std::string::npos) fileName = pkgPath.substr(slash + 1);

    GullBgftDownloadParamEx ex;
    memset(&ex, 0, sizeof(ex));
    ex.params.userId = userId;
    ex.params.entitlementType = 5;
    ex.params.id = "";
    ex.params.contentUrl = contentUrl.c_str();
    ex.params.contentExUrl = nullptr;
    ex.params.contentName = fileName.c_str();
    ex.params.iconPath = "";
    ex.params.skuId = nullptr;
    ex.params.option = 0x10000; // DISABLE_CDN_QUERY_PARAM
    ex.params.playgoScenarioId = "0";
    ex.params.releaseDate = nullptr;
    ex.params.packageType = "";
    ex.params.packageSubType = "";
    ex.params.packageSize = pkgSize;
    ex.slot = 0;

    int32_t tid = -1;
    int32_t rc = g_bgft.registerFn(&ex, &tid);
    if (rc != 0 || tid < 0) {
        errText = util::sprintf_str("registerTaskByStorageEx rc=0x%08X taskId=%d", (uint32_t)rc,
                                    (int)tid);
        return false;
    }
    taskId = (int)tid;
    orbis::power_tick();
    return true;
}

bool install_appinst(const std::string& pkgPath, std::string& errText) {
    // libSceAppInstUtil.sprx route (global /data path, no /user prefix).
    int h = orbis::load_module("/system/common/lib/libSceAppInstUtil.sprx");
    if (h < 0) {
        errText = "cannot load libSceAppInstUtil.sprx";
        return false;
    }
    void* initP = nullptr;
    void* installP = nullptr;
    if (!orbis::dlsym(h, "sceAppInstUtilInitialize", &initP) ||
        !orbis::dlsym(h, "sceAppInstUtilAppInstallPkg", &installP)) {
        errText = "AppInstUtil symbols not found";
        return false;
    }
    typedef int32_t (*fn_init)(void);
    typedef int32_t (*fn_install)(const char*, void*);
    fn_init initFn = (fn_init)initP;
    fn_install installFn = (fn_install)installP;

    int32_t rc = initFn();
    if (rc != 0 && rc != (int32_t)0x80990001) {
        errText = util::sprintf_str("sceAppInstUtilInitialize rc=0x%08X", (uint32_t)rc);
        return false;
    }
    rc = installFn(pkgPath.c_str(), nullptr);
    if (rc != 0) {
        errText = util::sprintf_str("sceAppInstUtilAppInstallPkg rc=0x%08X", (uint32_t)rc);
        return false;
    }
    orbis::power_tick();
    return true;
}

bool get_task_progress(int taskId, uint32_t* percent, std::string& errText) {
    std::lock_guard<std::mutex> g(g_bgftM);
    if (!g_bgft.ready || !g_bgft.progressFn) {
        *percent = 0;
        return false;
    }
    GullBgftTaskProgress prog;
    memset(&prog, 0, sizeof(prog));
    int32_t rc = g_bgft.progressFn((int32_t)taskId, &prog);
    if (rc != 0) {
        errText = util::sprintf_str("getProgress rc=0x%08X", (uint32_t)rc);
        *percent = 0;
        return false;
    }
    if (prog.transferredTotal > 0)
        *percent = (uint32_t)(prog.transferred * 100ULL / prog.transferredTotal);
    else if (prog.localCopyPercent > 0)
        *percent = (uint32_t)prog.localCopyPercent;
    else
        *percent = prog.preparingPercent > 0 ? (uint32_t)prog.preparingPercent : 0;
    return true;
}

} // namespace bgft
