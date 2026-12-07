#pragma once
/// @file FileDialogInjection.hpp
/// @brief EXPERIMENTAL (Method 2): owns the expstrap-side half of system-wide Open/Save file dialog
///        interception via `expstrap-fdt.dll` — see docs/file-picker.md ("Method 2").
///
///        How it works: this process `LoadLibraryW()`s `expstrap-fdt.dll` (next to the executable) and
///        calls the exported `Fdt_InstallGlobalHook()`, which registers a **global** `WH_GETMESSAGE`
///        hook. The OS then loads the DLL into GUI processes by itself (no `CreateRemoteThread`, no
///        manual injection), and the DLL's IAT-interposition detours reroute COM-based
///        (`CoCreateInstance(CLSID_FileOpen/SaveDialog)`) and classic comdlg32
///        (`GetOpenFileNameW`/`GetSaveFileNameW`) file pickers to `expstrap.exe --fdt-pipe=...`.
///
///        Guarantees and limits (documented in docs/file-picker.md):
///        - Windows 10 & 11 only. Any failure -> the foreign process keeps its stock dialog.
///        - Processes at a *higher* integrity level (elevated apps) never receive the hook (UIPI).
///        - The picker only answers while a reachable `expstrap.exe` exists next to the DLL; if the
///          portable folder was moved or deleted, native dialogs are shown instead.
///        - Unhooking happens on disable and on process exit; the OS also drops hooks automatically
///          when this process terminates.
///        - No-ops on non-Windows platforms.

#include <string>

namespace expstrap::shell {

class FileDialogInjection {
public:
    static FileDialogInjection& instance();

    /// Enables/disables the global hook to match the persisted EXPERIMENTAL setting
    /// (`integration.file_dialogs_injection`). Returns true when the hook ends in the desired state.
    /// Lazy-loads (never bundles/embeds) the DLL on first enable; reports failures via `last_error()`.
    bool sync_with_settings(bool enabled);

    bool is_hook_installed() const;

    /// Unregisters the global hook. The DLL intentionally stays loaded for the process lifetime —
    /// foreign processes may still have it mapped, so never FreeLibrary while it is hooked (or ever).
    void unregister_hook();

    const std::string& last_error() const;

private:
    FileDialogInjection() = default;
    ~FileDialogInjection();
    FileDialogInjection(const FileDialogInjection&) = delete;
    FileDialogInjection& operator=(const FileDialogInjection&) = delete;

    bool ensure_module_loaded(); // resolve module + exports; populates last_error_ on failure

    void* module_ = nullptr;             // HMODULE (void* to keep windows.h out of the header)
    void* hook_mutex_ = nullptr;         // named mutex owning the global hook (one hook owner at a time)
    void* install_hook_ = nullptr;       // Fdt_InstallGlobalHook
    void* uninstall_hook_ = nullptr;     // Fdt_UninstallGlobalHook
    bool hook_installed_ = false;
    std::string last_error_;
};

} // namespace expstrap::shell
