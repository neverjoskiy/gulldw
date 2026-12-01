// GullDW - PS4 Multi-Thread Downloader
// orbis_api.hpp - PS4 system API surface (direct imports + dynamic loaders)
//
// Direct imports (linked via OpenOrbis stub libs, auto-resolved by the OrbisOS
// loader at process start - the standard, sample-proven pattern):
//   libkernel, libSceUserService, libSceSysmodule,
//   libSceImeDialog, libSceSystemService
// (libSceNetCtl is NOT imported statically: its NID is unpatched on 13.52 and
// the first call is fatal - net_util uses a UDP fallback, see TROUBLESHOOTING §6.2)
//
// Runtime loading (sceKernelLoadStartModule + sceKernelDlsym, the pattern
// proven by shipping GoldHEN homebrew such as SSPI) is used for service
// libraries that must degrade gracefully if unavailable:
//   libSceBgft.sprx, libSceAppInstUtil.sprx, libSceCommonDialog
//   (its v0.5.4-era stub NID does not resolve on firmware 13.x and an
//   unresolved static import is FATAL - PRX_NOT_RESOLVED_FUNCTION, see
//   docs/TROUBLESHOOTING.md §6.2)
#pragma once
#include <time.h>

#include <cstdint>
#include <string>

// ---- direct imports (resolved via import stubs at link time) ----
extern "C" {

// libkernel
int sceKernelLoadStartModule(const char* path, std::uint64_t args, const void* argp,
                             std::uint32_t flags, const void* pOpt, int* pRes);
int sceKernelDlsym(int handle, const char* symbol, void** addr);

// libSceUserService
std::int32_t sceUserServiceGetForegroundUser(std::int32_t* userId);

// libSceSysmodule
std::int32_t sceSysmoduleLoadModule(std::int32_t moduleId);
std::int32_t sceSysmoduleUnloadModule(std::int32_t moduleId);
// Undocumented but exported; required for modules whose dependencies must be
// resolved by the system module manager (CommonDialog, see ime_dialog.cpp).
std::int32_t sceSysmoduleLoadModuleInternal(std::uint32_t moduleId);

// libSceCommonDialog - safe to call ONLY after
// sceSysmoduleLoadModuleInternal(SYSMODULE_INTERNAL_COMMON_DIALOG): lazy
// binding resolves the import against the module the manager loaded, with
// its dependencies. Calling it without that load is FATAL on firmware 13.x
// (PRX_NOT_RESOLVED_FUNCTION, docs/TROUBLESHOOTING.md §6.2).
std::int32_t sceCommonDialogInitialize(void);

// libSceSystemService
void sceSystemServicePowerTick(void);

} // extern "C"

namespace orbis {

// Loads a system .sprx and returns a module handle (< 0 on error).
int load_module(const char* path);

// Resolves a symbol (by C name) from a previously loaded module.
bool dlsym(int handle, const char* name, void** out);

// load_module + dlsym combo. Returns false and fills errText on failure.
bool resolve(const char* sprxPath, const char* symbol, void** out, std::string* errText = nullptr);

// Foreground user id via sceUserServiceGetForegroundUser.
bool get_foreground_user(int32_t* userId);

// sceSystemServicePowerTick wrapper (safe no-op on failure).
void power_tick();

// Internal sysmodule ids used by GullDW.
constexpr int32_t SYSMODULE_LIBIME = 0x0095;
constexpr int32_t SYSMODULE_IME_DIALOG = 0x0096;
constexpr int32_t SYSMODULE_FREETYPE_OL = 0x009A;
constexpr int32_t SYSMODULE_MESSAGE_DIALOG = 0x00A4;
constexpr std::uint32_t SYSMODULE_INTERNAL_SYSTEM_SERVICE = 0x80000010;
constexpr std::uint32_t SYSMODULE_INTERNAL_USER_SERVICE = 0x80000011;
constexpr std::uint32_t SYSMODULE_INTERNAL_COMMON_DIALOG = 0x80000018;

} // namespace orbis
