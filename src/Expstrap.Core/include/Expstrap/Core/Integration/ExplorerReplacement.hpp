#pragma once
/// @file ExplorerReplacement.hpp
/// @brief Default File Manager integration (§2.8) — strictly OPT-IN (never writes registry by default!):
///        - Per-user (`HKCU\Software\Classes\Directory\shell`, `Folder\shell`, `App Paths`) default folder handler
///        - Optional advanced system-wide (`HKLM\...\Image File Execution Options\explorer.exe`) redirect behind explicit warning
///        - `WH_KEYBOARD_LL` low-level `Win+E` keyboard hook interceptor when running in background tray mode
///        - Status card inspector (`Windows Explorer` / `expstrap` / `mixed`) across all 3 channels:
///          (`Win+E`, Folder double-click, Folder context "Open")
///        - One-click reversible `restore_windows_defaults()` cleanup.

#include <string>
#include <string_view>

namespace expstrap::core::integration {

enum class DefaultManagerState {
    WindowsExplorer = 0,
    Expstrap        = 1,
    Mixed           = 2
};

struct IntegrationStatusCard {
    DefaultManagerState overall_state = DefaultManagerState::WindowsExplorer;
    bool win_e_intercept_active       = false;
    bool win_e_clsid_active           = false;
    bool folder_double_click_active   = false;
    bool folder_context_open_active   = false;
    bool background_tray_enabled      = false;
    bool system_wide_ifeo_active      = false;

    std::string state_label() const;
};

/// @summary Abstract registry sink so unit tests verify exact `HKCU` writes & clean rollback without touching host OS.
class IUserRegistryStore {
public:
    virtual ~IUserRegistryStore() = default;
    virtual bool write_string(std::string_view root_hive, std::string_view subkey, std::string_view name, std::string_view value) = 0;
    virtual std::string read_string(std::string_view root_hive, std::string_view subkey, std::string_view name) const = 0;
    virtual bool delete_tree(std::string_view root_hive, std::string_view subkey) = 0;
};

class ExplorerReplacementManager {
public:
    explicit ExplorerReplacementManager(IUserRegistryStore* custom_store = nullptr);

    IntegrationStatusCard query_status(std::string_view expstrap_exe_path, bool win_e_hook_running, bool tray_mode) const;

    /// @summary Opt-in per-user registration (`HKCU\Software\Classes\Directory\shell` + `Drive\shell`) — no admin required, never touches taskbar/desktop shell.
    bool apply_per_user_registration(
        std::string_view expstrap_exe_path,
        bool intercept_double_click,
        bool add_context_open_verb,
        std::string* error_out = nullptr);

    /// @summary Register or remove native Windows 10/11 per-user `Win+E` OpenNewWindow CLSID override
    ///          (`HKCU\Software\Classes\CLSID\{52205fd8-5dfb-447d-801a-d0b52f2e83e1}\shell\opennewwindow\command`).
    ///          Works even when `expstrap.exe` is completely closed — zero admin required!
    bool apply_win_e_clsid_override(
        std::string_view expstrap_exe_path,
        bool enable,
        std::string* error_out = nullptr);

    /// @summary Advanced system-wide IFEO redirect (requires administrator elevation; safe wrapper passing shell launch args through to real `explorer.exe`).
    bool apply_system_wide_ifeo_redirect(
        std::string_view expstrap_exe_path,
        bool enable,
        std::string* error_out = nullptr);

    /// @summary Cleanly remove every registry key written by `expstrap` and restore Windows Explorer defaults.
    bool restore_windows_defaults(std::string* error_out = nullptr);

private:
    IUserRegistryStore* store_ = nullptr;
};

} // namespace expstrap::core::integration
