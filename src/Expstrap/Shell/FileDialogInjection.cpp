/// @file FileDialogInjection.cpp
/// @brief EXPERIMENTAL (Method 2): process-side host for `expstrap-fdt.dll` — see FileDialogInjection.hpp.

#include "FileDialogInjection.hpp"

#if defined(_WIN32)

#include "WinUtils.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <windows.h>

#include <string>

namespace expstrap::shell {

namespace {

using InstallHookFn   = HHOOK (WINAPI*)();
using UninstallHookFn = BOOL  (WINAPI*)();
using VersionFn       = int   (WINAPI*)();

constexpr int kFdtSdkVersion = 1;

} // namespace

FileDialogInjection::~FileDialogInjection() {
    unregister_hook();
}

FileDialogInjection& FileDialogInjection::instance() {
    static FileDialogInjection inst;
    return inst;
}

const std::string& FileDialogInjection::last_error() const {
    return last_error_;
}

bool FileDialogInjection::is_hook_installed() const {
    return hook_installed_;
}

bool FileDialogInjection::ensure_module_loaded() {
    if (module_) return true;
    last_error_.clear();

    const std::string dll_path = core::PathUtils::to_utf8(
        win::executable_directory() / "expstrap-fdt.dll");
    const std::wstring dll_wide = win::utf8_to_wide(dll_path);

    HMODULE mod = LoadLibraryW(dll_wide.c_str());
    if (!mod) {
        const DWORD err = GetLastError();
        last_error_ = "expstrap-fdt.dll could not be loaded from the expstrap folder (error " +
                      std::to_string(err) + "). Enable the setting only in a complete portable package.";
        return false;
    }
    auto* version = reinterpret_cast<VersionFn>(GetProcAddress(mod, "Fdt_Version"));
    auto* install = reinterpret_cast<InstallHookFn>(GetProcAddress(mod, "Fdt_InstallGlobalHook"));
    auto* uninstall = reinterpret_cast<UninstallHookFn>(GetProcAddress(mod, "Fdt_UninstallGlobalHook"));
    if (!version || !install || !uninstall) {
        last_error_ = "expstrap-fdt.dll is missing required exports (Fdt_InstallGlobalHook/Fdt_UninstallGlobalHook/Fdt_Version).";
        return false; // keep the module mapped; never FreeLibrary
    }
    if (version() != kFdtSdkVersion) {
        last_error_ = "expstrap-fdt.dll version mismatch (expected SDK v1). Re-extract the portable package.";
        return false;
    }
    module_ = mod;
    install_hook_ = reinterpret_cast<void*>(install);
    uninstall_hook_ = reinterpret_cast<void*>(uninstall);
    return true;
}

void FileDialogInjection::unregister_hook() {
    if (hook_installed_ && uninstall_hook_) {
        // The process keeps the DLL mapped forever after this; other processes may have it loaded too.
        reinterpret_cast<UninstallHookFn>(uninstall_hook_)();
        hook_installed_ = false;
    }
    if (hook_mutex_) {
        CloseHandle(static_cast<HANDLE>(hook_mutex_));
        hook_mutex_ = nullptr;
    }
}

bool FileDialogInjection::sync_with_settings(bool enabled) {
    last_error_.clear();
    if (!enabled) {
        unregister_hook();
        return !hook_installed_;
    }
    if (hook_installed_) return true;
    if (!ensure_module_loaded()) return false;
    // Named mutex: only ONE expstrap process may own the global hook at a time (mirrors Method 1).
    if (!hook_mutex_) {
        hook_mutex_ = CreateMutexW(nullptr, FALSE, L"Local\expstrap-fdt-hook-v1");
        if (hook_mutex_ && GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(static_cast<HANDLE>(hook_mutex_));
            hook_mutex_ = nullptr;
            last_error_ = "another expstrap process already owns the injection hook (Local\expstrap-fdt-hook-v1)";
            return false;
        }
        if (!hook_mutex_) {
            last_error_ = "could not create Local\expstrap-fdt-hook-v1 (error " + std::to_string(GetLastError()) + ")";
            return false;
        }
    }
    HHOOK hook = reinterpret_cast<InstallHookFn>(install_hook_)();
    if (!hook) {
        const DWORD err = GetLastError();
        last_error_ = "SetWindowsHookExW(WH_GETMESSAGE) failed with error " + std::to_string(err) +
                      " — the injection mode could not be enabled.";
        CloseHandle(static_cast<HANDLE>(hook_mutex_));
        hook_mutex_ = nullptr;
        return false;
    }
    hook_installed_ = true;
    return true;
}

} // namespace expstrap::shell

#else // !defined(_WIN32)

namespace expstrap::shell {

FileDialogInjection& FileDialogInjection::instance() {
    static FileDialogInjection inst;
    return inst;
}

const std::string& FileDialogInjection::last_error() const {
    static const std::string kUnsupported = "File dialog injection is only supported on Windows 10 & 11.";
    return kUnsupported;
}

bool FileDialogInjection::is_hook_installed() const { return false; }

bool FileDialogInjection::sync_with_settings(bool) { return false; }

void FileDialogInjection::unregister_hook() {}

bool FileDialogInjection::ensure_module_loaded() { return false; }

FileDialogInjection::~FileDialogInjection() = default;

} // namespace expstrap::shell

#endif // defined(_WIN32)
