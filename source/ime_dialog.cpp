// GullDW - PS4 Multi-Thread Downloader
// ime_dialog.cpp
//
// Uses the system IME dialog (libSceImeDialog.sprx). Struct layout and status
// codes match the ABI proven by the SSPI homebrew and the OpenOrbis
// orbis/ImeDialog.h header. Text buffers are UTF-16LE (uint16_t), exactly how
// the shipped installer apps use it.
#include "ime_dialog.hpp"

#include <string.h>

#include <mutex>
#include <vector>

#include "log.hpp"
#include "orbis_api.hpp"
#include "util.hpp"

namespace ime {

namespace {

#pragma pack(push, 8)
struct ImeDialogSetting {
    uint32_t userId;
    uint32_t type;              // 0=default 1=basic latin 2=url 3=mail 4=number
    uint64_t supportedLanguages;
    uint32_t enterLabel;        // 0=default 1=send 2=search 3=go
    uint32_t inputMethod;
    void* filter;
    uint32_t option;
    uint32_t maxTextLength;
    void* inputTextBuffer;
    float posx;
    float posy;
    uint32_t horizontalAlignment;
    uint32_t verticalAlignment;
    const void* placeholder;
    const void* title;
    uint64_t reserved[2];
};

struct ImeDialogResult {
    uint32_t endStatus; // 0=ok 1=user canceled 2=aborted
    uint32_t reserved0;
    uint64_t reserved1;
};
#pragma pack(pop)

static_assert(sizeof(ImeDialogSetting) == 0x60, "IME setting ABI mismatch");
static_assert(sizeof(ImeDialogResult) == 0x10, "IME result ABI mismatch");

// libSceImeDialog (direct import, resolved by the OrbisOS loader)
extern "C" {
int32_t sceImeDialogInit(const ImeDialogSetting* param, void* paramExtended);
uint32_t sceImeDialogGetStatus(void);
int32_t sceImeDialogGetResult(ImeDialogResult* result);
int32_t sceImeDialogTerm(void);
}

struct ImeState {
    bool ready = false;
    bool dialogsOk = false; // CommonDialog stack loaded and initialized
    bool busy = false;
    uint16_t buffer[512 + 1] = {};
};

ImeState g_ime;
std::mutex g_imeM;

} // namespace

bool init(std::string& errText) {
    (void)errText; // init currently never fails hard; callers treat it as best-effort
    std::lock_guard<std::mutex> g(g_imeM);
    if (g_ime.ready) return true;

    // Dialog stack, order mirroring SDL's PS4_LoadModules (proven on 13.x):
    // libSceSystemService must be in the process BEFORE CommonDialog - it
    // exports the libSceLncUtil library CommonDialog imports; klog showed
    // that import unbound (PRX_NOT_RESOLVED_FUNCTION, fatal) when the
    // service module was absent (docs/TROUBLESHOOTING.md §6.2). IME is
    // best-effort: on any failure the web UI covers text input.
    if (sceSysmoduleLoadModuleInternal(orbis::SYSMODULE_INTERNAL_SYSTEM_SERVICE) != 0)
        LOGW("SYSTEM_SERVICE sysmodule load failed (continuing)");
    if (sceSysmoduleLoadModuleInternal(orbis::SYSMODULE_INTERNAL_USER_SERVICE) != 0)
        LOGW("USER_SERVICE sysmodule load failed (continuing)");
    uint32_t rc = (uint32_t)sceSysmoduleLoadModuleInternal(orbis::SYSMODULE_INTERNAL_COMMON_DIALOG);
    if (rc != 0) {
        LOGW("CommonDialog sysmodule load: 0x%08X - IME disabled (web UI covers input)", rc);
        g_ime.ready = true;
        return true;
    }
    if (sceSysmoduleLoadModule(orbis::SYSMODULE_LIBIME) != 0)
        LOGW("libSceIme sysmodule load failed (continuing)");
    if (sceSysmoduleLoadModule(orbis::SYSMODULE_IME_DIALOG) != 0)
        LOGW("libSceImeDialog sysmodule load failed (continuing)");

    int32_t crc = sceCommonDialogInitialize();
    if (crc != 0 && crc != (int32_t)0x80B80002 /* already initialized */) {
        LOGW("sceCommonDialogInitialize: 0x%08X - IME disabled (web UI covers input)",
             (uint32_t)crc);
        g_ime.ready = true;
        return true;
    }
    g_ime.dialogsOk = true;
    g_ime.ready = true;
    LOGI("IME dialog ready");
    return true;

    g_ime.ready = true;
    LOGI("IME dialog ready");
    return true;
}

bool open(const std::string& title, const std::string& initialText, std::string& errText) {
    {
        std::lock_guard<std::mutex> g(g_imeM);
        if (g_ime.busy) {
            errText = "keyboard already open";
            return false;
        }
        if (!g_ime.ready) {
            std::string e;
            if (!init(e)) {
                errText = e;
                return false;
            }
        }
        if (!g_ime.dialogsOk) {
            errText = "system keyboard unavailable - enter the URL via the web interface";
            return false;
        }
    }

    int32_t userId = 0;
    if (!orbis::get_foreground_user(&userId)) {
        errText = "cannot get foreground user";
        return false;
    }

    std::vector<uint16_t> titleU = util::utf8_to_utf16(title.substr(0, 128));
    std::vector<uint16_t> initialU = util::utf8_to_utf16(initialText.substr(0, 512));

    std::lock_guard<std::mutex> g(g_imeM);
    memset(g_ime.buffer, 0, sizeof(g_ime.buffer));
    size_t copy = initialU.size() < 513 ? initialU.size() : 512;
    memcpy(g_ime.buffer, initialU.data(), copy * sizeof(uint16_t));

    ImeDialogSetting setting;
    memset(&setting, 0, sizeof(setting));
    setting.userId = (uint32_t)userId;
    setting.type = 2;        // URL keyboard
    setting.supportedLanguages = 0;
    setting.enterLabel = 3;  // "Go"
    setting.inputMethod = 0;
    setting.filter = nullptr;
    setting.option = 0;
    setting.maxTextLength = 512;
    setting.inputTextBuffer = g_ime.buffer;
    setting.posx = 960.0f;   // centered on 1080p frame
    setting.posy = 540.0f;
    setting.horizontalAlignment = 1;
    setting.verticalAlignment = 1;
    setting.placeholder = nullptr;
    setting.title = titleU.empty() ? nullptr : (const void*)titleU.data();

    int32_t rc = sceImeDialogInit(&setting, nullptr);
    if (rc != 0) {
        errText = util::sprintf_str("sceImeDialogInit failed: 0x%08X", (uint32_t)rc);
        LOGE("%s", errText.c_str());
        return false;
    }
    g_ime.busy = true;
    return true;
}

Poll poll(std::string& result) {
    std::lock_guard<std::mutex> g(g_imeM);
    if (!g_ime.busy || !g_ime.ready) return Poll::Idle;

    uint32_t status = sceImeDialogGetStatus();
    // 0=none 1=running 2=finished
    if (status == 1) return Poll::Running;
    if (status != 2) {
        // dialog not actually up (user closed fast / system closed it)
        sceImeDialogTerm();
        g_ime.busy = false;
        return Poll::Cancelled;
    }

    ImeDialogResult res;
    memset(&res, 0, sizeof(res));
    int32_t rc = sceImeDialogGetResult(&res);
    sceImeDialogTerm();
    g_ime.busy = false;
    if (rc != 0) {
        LOGE("sceImeDialogGetResult: 0x%08X", (uint32_t)rc);
        return Poll::Error;
    }
    if (res.endStatus != 0) return Poll::Cancelled; // 1=canceled 2=aborted

    result = util::utf16_to_utf8(g_ime.buffer, 512);
    result = util::trim(result);
    return Poll::Done;
}

bool busy() {
    std::lock_guard<std::mutex> g(g_imeM);
    return g_ime.busy;
}

} // namespace ime
