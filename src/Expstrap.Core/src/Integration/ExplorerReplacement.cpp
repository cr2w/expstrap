#include "Expstrap/Core/Integration/ExplorerReplacement.hpp"

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <shlwapi.h>
#endif

namespace expstrap::core::integration {

namespace {

class Win32RegistryStore final : public IUserRegistryStore {
public:
    bool write_string(std::string_view root_hive, std::string_view subkey, std::string_view name, std::string_view value) override {
#if defined(_WIN32)
        HKEY root = (root_hive == "HKLM") ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
        const std::wstring wsub = to_wide(subkey);
        const std::wstring wnam = to_wide(name);
        const std::wstring wval = to_wide(value);
        HKEY hk = nullptr;
        if (RegCreateKeyExW(root, wsub.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS) {
            return false;
        }
        const LONG rc = RegSetValueExW(
            hk,
            name.empty() ? nullptr : wnam.c_str(),
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(wval.c_str()),
            static_cast<DWORD>((wval.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(hk);
        return rc == ERROR_SUCCESS;
#else
        (void)root_hive; (void)subkey; (void)name; (void)value;
        return false;
#endif
    }

    std::string read_string(std::string_view root_hive, std::string_view subkey, std::string_view name) const override {
#if defined(_WIN32)
        HKEY root = (root_hive == "HKLM") ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
        const std::wstring wsub = to_wide(subkey);
        const std::wstring wnam = to_wide(name);
        wchar_t buf[2048]{};
        DWORD cb = sizeof(buf);
        if (SHRegGetValueW(root, wsub.c_str(), name.empty() ? nullptr : wnam.c_str(),
                           SRRF_RT_REG_SZ | SRRF_RT_REG_EXPAND_SZ, nullptr, buf, &cb) == ERROR_SUCCESS) {
            return to_utf8(buf);
        }
#else
        (void)root_hive; (void)subkey; (void)name;
#endif
        return {};
    }

    bool delete_tree(std::string_view root_hive, std::string_view subkey) override {
#if defined(_WIN32)
        HKEY root = (root_hive == "HKLM") ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
        const std::wstring wsub = to_wide(subkey);
        const LONG rc = RegDeleteTreeW(root, wsub.c_str());
        return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND;
#else
        (void)root_hive; (void)subkey;
        return true;
#endif
    }

private:
#if defined(_WIN32)
    static std::wstring to_wide(std::string_view u8) {
        if (u8.empty()) return {};
        const int n = MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
        std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), w.data(), n);
        return w;
    }
    static std::string to_utf8(const wchar_t* ws) {
        if (!ws || !ws[0]) return {};
        const int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
        if (n <= 1) return {};
        std::string s(static_cast<size_t>(n - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, ws, -1, s.data(), n - 1, nullptr, nullptr);
        return s;
    }
#endif
};

Win32RegistryStore& default_win32_store() {
    static Win32RegistryStore inst;
    return inst;
}

} // namespace

std::string IntegrationStatusCard::state_label() const {
    switch (overall_state) {
        case DefaultManagerState::Expstrap:        return "expstrap";
        case DefaultManagerState::Mixed:           return "mixed";
        case DefaultManagerState::WindowsExplorer: return "Windows Explorer";
    }
    return "Windows Explorer";
}

ExplorerReplacementManager::ExplorerReplacementManager(IUserRegistryStore* custom_store)
    : store_(custom_store ? custom_store : &default_win32_store()) {}

IntegrationStatusCard ExplorerReplacementManager::query_status(
    std::string_view /*expstrap_exe_path*/,
    bool win_e_hook_running,
    bool tray_mode) const {
    IntegrationStatusCard card;
    card.background_tray_enabled  = tray_mode;

    const std::string clsid_cmd = store_->read_string(
        "HKCU",
        "Software\\Classes\\CLSID\\{52205fd8-5dfb-447d-801a-d0b52f2e83e1}\\shell\\opennewwindow\\command",
        "");
    const std::string def_verb = store_->read_string("HKCU", "Software\\Classes\\Directory\\shell", "");
    const std::string open_cmd = store_->read_string("HKCU", "Software\\Classes\\Directory\\shell\\open_in_expstrap\\command", "");
    const std::string ifeo_dbg = store_->read_string("HKLM", "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\explorer.exe", "Debugger");

    card.win_e_clsid_active         = (clsid_cmd.find("expstrap") != std::string::npos);
    card.win_e_intercept_active     = win_e_hook_running || card.win_e_clsid_active;
    card.folder_double_click_active = (def_verb == "open_in_expstrap" && !open_cmd.empty());
    card.folder_context_open_active = !open_cmd.empty();
    card.system_wide_ifeo_active    = (ifeo_dbg.find("expstrap") != std::string::npos);

    const int active_channels =
        (card.win_e_intercept_active ? 1 : 0) +
        (card.folder_double_click_active ? 1 : 0) +
        (card.folder_context_open_active ? 1 : 0) +
        (card.system_wide_ifeo_active ? 1 : 0);

    if (active_channels == 0) {
        card.overall_state = DefaultManagerState::WindowsExplorer;
    } else if (card.win_e_intercept_active && card.folder_double_click_active) {
        card.overall_state = DefaultManagerState::Expstrap;
    } else {
        card.overall_state = DefaultManagerState::Mixed;
    }
    return card;
}

bool ExplorerReplacementManager::apply_per_user_registration(
    std::string_view expstrap_exe_path,
    bool intercept_double_click,
    bool add_context_open_verb,
    std::string* error_out) {
    std::string cmd_val = "\"";
    cmd_val.append(expstrap_exe_path);
    cmd_val.append("\" \"%1\"");

    std::string bg_val = "\"";
    bg_val.append(expstrap_exe_path);
    bg_val.append("\" \"%V\"");

    if (add_context_open_verb || intercept_double_click) {
        if (!store_->write_string("HKCU", "Software\\Classes\\Directory\\shell\\open_in_expstrap", "", "Open in expstrap") ||
            !store_->write_string("HKCU", "Software\\Classes\\Directory\\shell\\open_in_expstrap", "Icon", std::string(expstrap_exe_path)) ||
            !store_->write_string("HKCU", "Software\\Classes\\Directory\\shell\\open_in_expstrap\\command", "", cmd_val)) {
            if (error_out) *error_out = "Failed writing HKCU\\Software\\Classes\\Directory\\shell\\open_in_expstrap";
            return false;
        }
        store_->write_string("HKCU", "Software\\Classes\\Directory\\Background\\shell\\open_in_expstrap", "", "Open in expstrap");
        store_->write_string("HKCU", "Software\\Classes\\Directory\\Background\\shell\\open_in_expstrap\\command", "", bg_val);
        store_->write_string("HKCU", "Software\\Classes\\Drive\\shell\\open_in_expstrap", "", "Open in expstrap");
        store_->write_string("HKCU", "Software\\Classes\\Drive\\shell\\open_in_expstrap\\command", "", cmd_val);
    } else {
        store_->delete_tree("HKCU", "Software\\Classes\\Directory\\shell\\open_in_expstrap");
        store_->delete_tree("HKCU", "Software\\Classes\\Directory\\Background\\shell\\open_in_expstrap");
        store_->delete_tree("HKCU", "Software\\Classes\\Drive\\shell\\open_in_expstrap");
    }

    if (intercept_double_click) {
        store_->write_string("HKCU", "Software\\Classes\\Directory\\shell", "", "open_in_expstrap");
        store_->write_string("HKCU", "Software\\Classes\\Folder\\shell\\open_in_expstrap", "", "Open in expstrap");
        store_->write_string("HKCU", "Software\\Classes\\Folder\\shell\\open_in_expstrap", "Icon", std::string(expstrap_exe_path));
        store_->write_string("HKCU", "Software\\Classes\\Folder\\shell\\open_in_expstrap\\command", "", cmd_val);
        store_->write_string("HKCU", "Software\\Classes\\Folder\\shell", "", "open_in_expstrap");
        store_->write_string("HKCU", "Software\\Classes\\Drive\\shell", "", "open_in_expstrap");
        store_->write_string("HKCU", "Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\expstrap.exe", "", std::string(expstrap_exe_path));
    } else {
        store_->write_string("HKCU", "Software\\Classes\\Directory\\shell", "", "none");
        store_->delete_tree("HKCU", "Software\\Classes\\Folder\\shell");
        store_->write_string("HKCU", "Software\\Classes\\Drive\\shell", "", "none");
    }
    return true;
}

bool ExplorerReplacementManager::apply_win_e_clsid_override(
    std::string_view expstrap_exe_path,
    bool enable,
    std::string* error_out) {
    const std::string clsid_root = "Software\\Classes\\CLSID\\{52205fd8-5dfb-447d-801a-d0b52f2e83e1}";
    if (!enable) {
        return store_->delete_tree("HKCU", clsid_root);
    }
    std::string cmd_val = "\"";
    cmd_val.append(expstrap_exe_path);
    cmd_val.append("\"");
    const std::string cmd_key = clsid_root + "\\shell\\opennewwindow\\command";
    if (!store_->write_string("HKCU", cmd_key, "", cmd_val) ||
        !store_->write_string("HKCU", cmd_key, "DelegateExecute", "")) {
        if (error_out) *error_out = "Failed writing HKCU Win+E OpenNewWindow CLSID override";
        return false;
    }
    return true;
}

bool ExplorerReplacementManager::apply_system_wide_ifeo_redirect(
    std::string_view expstrap_exe_path,
    bool enable,
    std::string* error_out) {
    const std::string sub = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\explorer.exe";
    if (!enable) {
        return store_->delete_tree("HKLM", sub);
    }
    // Pass `--ifeo-shim` so desktop/taskbar shell startup (`explorer.exe` with no folder arg) forwards cleanly to `%WINDIR%\explorer.exe`
    std::string val = "\"";
    val.append(expstrap_exe_path);
    val.append("\" --ifeo-shim");
    if (!store_->write_string("HKLM", sub, "Debugger", val)) {
        if (error_out) *error_out = "Administrator privileges required to modify HKLM Image File Execution Options";
        return false;
    }
    return true;
}

bool ExplorerReplacementManager::restore_windows_defaults(std::string* /*error_out*/) {
    store_->write_string("HKCU", "Software\\Classes\\Directory\\shell", "", "none");
    store_->write_string("HKCU", "Software\\Classes\\Drive\\shell", "", "none");
    store_->delete_tree("HKCU", "Software\\Classes\\Folder\\shell");
    store_->delete_tree("HKCU", "Software\\Classes\\Directory\\shell\\open_in_expstrap");
    store_->delete_tree("HKCU", "Software\\Classes\\Directory\\Background\\shell\\open_in_expstrap");
    store_->delete_tree("HKCU", "Software\\Classes\\Drive\\shell\\open_in_expstrap");
    store_->delete_tree("HKCU", "Software\\Classes\\CLSID\\{52205fd8-5dfb-447d-801a-d0b52f2e83e1}");
    store_->delete_tree("HKCU", "Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\expstrap.exe");
    store_->delete_tree("HKLM", "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\explorer.exe");
    return true;
}

} // namespace expstrap::core::integration
