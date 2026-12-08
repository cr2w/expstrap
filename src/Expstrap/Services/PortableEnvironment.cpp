#include "PortableEnvironment.hpp"
#include "../Shell/WinUtils.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#endif

#include <algorithm>
#include <fstream>
#include <sstream>

namespace expstrap::services {

namespace {

/// §17: resolve Adaptive Theme "auto" against the Windows light/dark personalization setting.
/// Defaults to dark when the value is missing or unreadable (matches historic behavior).
bool system_prefers_light() noexcept {
#if defined(_WIN32)
    DWORD value = 0;
    DWORD size  = sizeof(value);
    LSTATUS rc  = RegGetValueW(HKEY_CURRENT_USER,
                               L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                               L"AppsUseLightTheme",
                               RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (rc != ERROR_SUCCESS) return false;
    return value != 0;
#else
    return false;
#endif
}

std::string read_file_utf8(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

bool write_file_utf8(const std::filesystem::path& p, std::string_view content) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    ofs.flush();
    return static_cast<bool>(ofs);
}

/// Pick a writable data-directory root: the portable exe dir if possible, otherwise
/// per-user %LOCALAPPDATA%/expstrap (Program Files installs, read-only media, etc.).
std::filesystem::path choose_data_dir(const std::filesystem::path& exe_dir) {
    std::error_code ec;
    const auto portable = exe_dir / "expstrap" / "data";
    std::filesystem::create_directories(portable, ec);
    if (!ec) {
        const auto probe = portable / ".write_probe";
        {
            std::ofstream ofs(probe, std::ios::binary | std::ios::trunc);
            if (ofs) {
                ofs << "ok";
                ofs.close();
                if (ofs) {
                    std::error_code rec;
                    std::filesystem::remove(probe, rec);
                    return portable;
                }
            }
        }
    }
#if defined(_WIN32)
    const char* appdata = std::getenv("LOCALAPPDATA");
    if (appdata && *appdata) {
        return std::filesystem::path(appdata) / "expstrap" / "data";
    }
    const char* xdg = std::getenv("XDG_DATA_HOME");
    if (xdg && *xdg) return std::filesystem::path(xdg) / "expstrap" / "data";
    const char* home = std::getenv("HOME");
    if (home && *home) return std::filesystem::path(home) / ".local" / "share" / "expstrap" / "data";
    return portable;
#else
    const char* xdg = std::getenv("XDG_DATA_HOME");
    if (xdg && *xdg) return std::filesystem::path(xdg) / "expstrap" / "data";
    const char* home = std::getenv("HOME");
    if (home && *home) return std::filesystem::path(home) / ".local" / "share" / "expstrap" / "data";
    return portable;
#endif
}

} // namespace

PortableEnvironment::PortableEnvironment(std::filesystem::path base_exe_dir)
    : exe_dir_(base_exe_dir.empty() ? win::executable_directory() : std::move(base_exe_dir)),
      data_dir_(choose_data_dir(exe_dir_)),
      themes_dir_(data_dir_ / "themes"),
      plugins_dir_(data_dir_ / "plugins"),
      logs_dir_(data_dir_ / "logs"),
      cache_dir_(data_dir_ / "cache"),
      index_dir_(data_dir_ / "index"),
      icons_dir_(data_dir_ / "icons"),
      settings_path_(data_dir_ / "settings.json"),
      context_menu_path_(data_dir_ / "contextmenu.json"),
      sidebar_path_(data_dir_ / "sidebar.json"),
      tags_path_(data_dir_ / "tags.json"),
      named_sessions_path_(data_dir_ / "sessions.json"),
      search_index_path_(index_dir_ / "search.idx"),
      keybindings_path_(data_dir_ / "keybindings.json"),
      folder_templates_path_(data_dir_ / "folder-templates.json"),
      sftp_profiles_path_(data_dir_ / "sftp-profiles.json"),
      session_path_(data_dir_ / "session.json"),
      logger_(logs_dir_ / "expstrap.log", 2 * 1024 * 1024, 3, true),
      ops_logger_(core::RotatingLogger::daily_ops_log_path(logs_dir_), 4 * 1024 * 1024, 5, true) {}

void PortableEnvironment::initialize() {
    std::error_code ec;
    std::filesystem::create_directories(themes_dir_, ec);
    std::filesystem::create_directories(plugins_dir_, ec);
    std::filesystem::create_directories(logs_dir_, ec);
    std::filesystem::create_directories(cache_dir_ / "thumbs", ec);
    std::filesystem::create_directories(cache_dir_ / "archive", ec);
    std::filesystem::create_directories(index_dir_, ec);
    std::filesystem::create_directories(icons_dir_, ec);

    // Load or seed settings.json
    if (std::filesystem::exists(settings_path_, ec)) {
        core::AppSettings loaded;
        if (core::AppSettings::from_json_string(read_file_utf8(settings_path_), loaded)) {
            settings_ = std::move(loaded);
        }
    } else {
        save_settings();
    }
    logger_.set_enabled(settings_.logging_enabled);
    ops_logger_.set_enabled(settings_.logging_enabled);

    // Seed built-in JSON themes into expstrap/data/themes/ if missing so users can inspect/customize them
    for (const auto& builtin : core::ThemeDefinition::builtin_themes()) {
        const auto tfile = themes_dir_ / (builtin.id + ".json");
        if (!std::filesystem::exists(tfile, ec)) {
            write_file_utf8(tfile, builtin.to_json_string(2) + "\n");
        }
    }
    reload_themes();
    set_active_theme(settings_.theme_id);

    // Seed or load contextmenu.json
    if (!std::filesystem::exists(context_menu_path_, ec)) {
        context_menu_ = core::ContextMenuConfig::seeded_defaults();
        save_context_menu();
    } else {
        reload_context_menu();
    }

    // Seed or load sidebar.json (§3.7)
    if (!std::filesystem::exists(sidebar_path_, ec)) {
        sidebar_ = core::SidebarConfig::seeded_defaults();
        for (const auto& legacy_pin : settings_.pinned_folders) {
            sidebar_.pin_folder(legacy_pin);
        }
        save_sidebar();
    } else {
        reload_sidebar();
    }

    // Load tags.json (§4.10) & named sessions.json (§4.2) & local search.idx (§3.1)
    if (std::filesystem::exists(tags_path_, ec)) {
        tags_.from_json_string(read_file_utf8(tags_path_));
    }
    if (std::filesystem::exists(named_sessions_path_, ec)) {
        named_sessions_.from_json_string(read_file_utf8(named_sessions_path_));
    }
    if (std::filesystem::exists(search_index_path_, ec)) {
        search_index_.load_from_file(search_index_path_);
    }

    // Seed or load keybindings.json (§2.7)
    if (!std::filesystem::exists(keybindings_path_, ec)) {
        keybindings_ = core::KeybindingSpec::default_keybindings();
        save_keybindings();
    } else {
        core::JsonValue kb_root;
        if (core::JsonValue::parse(read_file_utf8(keybindings_path_), kb_root) && kb_root.is_array()) {
            keybindings_.clear();
            for (const auto& el : kb_root.as_array()) {
                core::KeybindingSpec ks;
                ks.command_id    = el.get_string("commandId");
                ks.label         = el.get_string("label");
                ks.chord         = el.get_string("chord");
                ks.default_chord = el.get_string("defaultChord", ks.chord);
                if (!ks.command_id.empty()) keybindings_.push_back(std::move(ks));
            }
            // Ensure new v0.0.5 keybindings (Ctrl+Shift+B, Ctrl+Shift+T, view:toggle_info) exist
            for (const auto& def_kb : core::KeybindingSpec::default_keybindings()) {
                const bool exists = std::any_of(keybindings_.begin(), keybindings_.end(), [&](const auto& k) {
                    return k.command_id == def_kb.command_id;
                });
                if (!exists) keybindings_.push_back(def_kb);
            }
        } else {
            keybindings_ = core::KeybindingSpec::default_keybindings();
        }
    }

    // Seed or load folder-templates.json (§3.5)
    if (!std::filesystem::exists(folder_templates_path_, ec)) {
        save_folder_templates();
    } else {
        folder_templates_.from_json_string(read_file_utf8(folder_templates_path_));
    }

    // Sync optional sftp-profiles.json (§3.3)
    sftp_profiles_ = settings_.sftp_profiles;
    if (std::filesystem::exists(sftp_profiles_path_, ec)) {
        core::JsonValue sp_root;
        if (core::JsonValue::parse(read_file_utf8(sftp_profiles_path_), sp_root) && sp_root.is_array()) {
            sftp_profiles_.clear();
            for (const auto& el : sp_root.as_array()) {
                sftp_profiles_.push_back(core::remote::SftpProfile::from_json(el));
            }
        }
    }
}

void PortableEnvironment::reload_sidebar() {
    core::SidebarConfig parsed;
    std::string err;
    if (core::SidebarConfig::from_json_string(read_file_utf8(sidebar_path_), parsed, &err)) {
        sidebar_ = std::move(parsed);
    } else {
        sidebar_ = core::SidebarConfig::seeded_defaults();
    }
}

void PortableEnvironment::save_sidebar() {
    write_file_utf8(sidebar_path_, sidebar_.to_json_string(2) + "\n");
}

void PortableEnvironment::save_tags() {
    write_file_utf8(tags_path_, tags_.to_json_string(2) + "\n");
}

void PortableEnvironment::save_named_sessions() {
    write_file_utf8(named_sessions_path_, named_sessions_.to_json_string(2) + "\n");
}

void PortableEnvironment::save_search_index() {
    search_index_.save_to_file(search_index_path_);
}

void PortableEnvironment::save_keybindings() {
    core::JsonValue::Array arr;
    for (const auto& k : keybindings_) {
        core::JsonValue o = core::JsonValue::Object{};
        o["commandId"]    = k.command_id;
        o["label"]        = k.label;
        o["chord"]        = k.chord;
        o["defaultChord"] = k.default_chord;
        arr.push_back(std::move(o));
    }
    write_file_utf8(keybindings_path_, core::JsonValue(std::move(arr)).dump(2) + "\n");
}

void PortableEnvironment::save_folder_templates() {
    write_file_utf8(folder_templates_path_, folder_templates_.to_json_string(2) + "\n");
}

void PortableEnvironment::save_sftp_profiles() {
    core::JsonValue::Array arr;
    for (const auto& p : sftp_profiles_) arr.push_back(p.to_json());
    write_file_utf8(sftp_profiles_path_, core::JsonValue(std::move(arr)).dump(2) + "\n");
}

void PortableEnvironment::save_settings() {
    logger_.set_enabled(settings_.logging_enabled);
    ops_logger_.set_enabled(settings_.logging_enabled);
    refresh_active_theme();
    if (!write_file_utf8(settings_path_, settings_.to_json_string(2) + "\n")) {
        logger_.log("ERROR", "Settings", "Could not write settings.json to " + settings_path_.string() +
                                         " — changes will not persist. Check write permissions on the expstrap data folder.");
    }
}

void PortableEnvironment::reload_context_menu() {
    const std::string raw = read_file_utf8(context_menu_path_);
    context_menu_parse_error_.clear();
    core::ContextMenuConfig parsed;
    std::string err;
    if (!raw.empty() && core::ContextMenuConfig::from_json_string(raw, parsed, &err)) {
        context_menu_ = std::move(parsed);
        return;
    }
    // §context-menu-fix: strict parse failed — salvage every valid entry instead of silently
    // dropping the user's custom items (e.g. "Edit in Notepad++").
    size_t skipped = 0;
    std::string lenient_err;
    core::ContextMenuConfig salvaged;
    if (!raw.empty() && core::ContextMenuConfig::from_json_string_lenient(raw, salvaged, &lenient_err, &skipped)
        && (!salvaged.items.empty() || skipped == 0)) {
        context_menu_ = std::move(salvaged);
        context_menu_parse_error_ = lenient_err.empty()
            ? ("contextmenu.json had " + std::to_string(skipped) + " invalid entr" + (skipped == 1 ? "y" : "ies") + " (skipped)")
            : lenient_err;
        logger_.log("WARN", "ContextMenu", context_menu_parse_error_);
        return;
    }
    if (!err.empty()) logger_.log("WARN", "ContextMenu", "Failed parsing contextmenu.json: " + err);
    context_menu_parse_error_ = err.empty() ? "contextmenu.json could not be parsed (showing built-in items only)" : err;
    context_menu_ = core::ContextMenuConfig::seeded_defaults();
}

void PortableEnvironment::save_context_menu() {
    write_file_utf8(context_menu_path_, context_menu_.to_json_string(2) + "\n");
}

void PortableEnvironment::reload_themes() {
    themes_ = core::ThemeDefinition::builtin_themes();
    std::error_code ec;
    for (const auto& ent : std::filesystem::directory_iterator(themes_dir_, ec)) {
        if (!ent.is_regular_file(ec) || ent.path().extension() != ".json") continue;
        core::ThemeDefinition td;
        if (core::ThemeDefinition::from_json_string(read_file_utf8(ent.path()), td)) {
            register_or_update_theme(td, false);
        }
    }
}

void PortableEnvironment::refresh_active_theme() {
    if (settings_.theme_id == "adaptive") {
        core::RgbaColor seed{217, 119, 6, 255};
        core::RgbaColor::parse_hex(settings_.adaptive_seed_hex, seed);
        // §17: "auto" follows the OS light/dark personalization; both variants are generated from the same seed.
        std::string preset = settings_.adaptive_preset;
        if (preset == "auto") preset = system_prefers_light() ? "light" : "dark";
        active_theme_ = core::ThemeDefinition::generate_adaptive_theme(
            seed, preset, "adaptive", "Adaptive (" + settings_.adaptive_preset + ")");
    } else {
        bool matched = false;
        for (const auto& t : themes_) {
            if (t.id == settings_.theme_id) {
                active_theme_ = t;
                matched = true;
                break;
            }
        }
        if (!matched && !themes_.empty()) {
            active_theme_ = themes_.front();
        }
    }

    // Apply optional custom accent color, font family, and font size overrides (§1.5 Appearance matrix!)
    if (!settings_.accent_color_override.empty()) {
        core::RgbaColor custom_acc;
        if (core::RgbaColor::parse_hex(settings_.accent_color_override, custom_acc)) {
            active_theme_.colors.accent       = custom_acc;
            active_theme_.colors.accent_hover = custom_acc;
            active_theme_.colors.selection_bg = {custom_acc.r, custom_acc.g, custom_acc.b, 48};
            active_theme_.colors.menu_hover   = {custom_acc.r, custom_acc.g, custom_acc.b, 48};
        }
    }
    if (!settings_.font_override.empty()) {
        active_theme_.font_family = settings_.font_override;
    }
    if (settings_.font_size_override > 0) {
        active_theme_.metrics.font_size      = static_cast<float>(settings_.font_size_override);
        active_theme_.metrics.mono_font_size = static_cast<float>(std::max(10, settings_.font_size_override - 1));
    }
}

bool PortableEnvironment::set_active_theme(std::string_view theme_id) {
    if (theme_id == "adaptive") {
        settings_.theme_id = "adaptive";
        refresh_active_theme();
        return true;
    }
    for (const auto& t : themes_) {
        if (t.id == theme_id) {
            settings_.theme_id = t.id;
            refresh_active_theme();
            return true;
        }
    }
    if (!themes_.empty()) {
        active_theme_ = themes_.front();
    }
    return false;
}

void PortableEnvironment::register_or_update_theme(const core::ThemeDefinition& theme, bool persist_to_disk) {
    bool found = false;
    for (auto& existing : themes_) {
        if (existing.id == theme.id) {
            existing = theme;
            found = true;
            break;
        }
    }
    if (!found) {
        themes_.push_back(theme);
    }
    if (settings_.theme_id == theme.id) {
        refresh_active_theme();
    }
    if (persist_to_disk) {
        write_file_utf8(themes_dir_ / (theme.id + ".json"), theme.to_json_string(2) + "\n");
    }
}

SessionState PortableEnvironment::load_session() const {
    SessionState st;
    const std::string raw = read_file_utf8(session_path_);
    if (raw.empty()) return st;
    core::JsonValue root;
    if (!core::JsonValue::parse(raw, root) || !root.is_object()) return st;

    for (const auto& v : root.get("tabs").as_array()) {
        if (v.is_string()) {
            st.tab_paths.push_back(v.as_string());
        } else if (v.is_object()) {
            core::SavedTabSpec rt;
            rt.path            = v.get_string("path", "shell:Home");
            rt.custom_title    = v.get_string("customTitle");
            rt.group_name      = v.get_string("groupName");
            rt.group_color_hex = v.get_string("groupColorHex");
            rt.pinned          = v.get_bool("pinned", false);
            rt.view_mode       = static_cast<core::ViewMode>(std::clamp<int64_t>(v.get_int64("viewMode", 0), 0, 3));
            rt.active_filter   = v.get_string("activeFilter", "all");
            st.tab_paths.push_back(rt.path);
            st.rich_tabs.push_back(std::move(rt));
        }
    }
    st.active_tab = static_cast<size_t>(std::max<int64_t>(0, root.get_int64("activeTab", 0)));
    st.secondary_pane_path = root.get_string("secondaryPanePath", "shell:Home");
    st.dual_pane = root.get_bool("dualPane", settings_.dual_pane);

    if (root.contains("folderColumns") && root.get("folderColumns").is_object()) {
        for (const auto& [folder, cols_val] : root.get("folderColumns").as_object()) {
            std::vector<core::ColumnState> cols;
            for (const auto& cv : cols_val.as_array()) {
                core::ColumnState cs;
                cs.id            = cv.get_string("id");
                cs.title         = cv.get_string("title", cs.id);
                cs.width         = static_cast<int>(cv.get_int64("width", 140));
                cs.visible       = cv.get_bool("visible", true);
                cs.right_aligned = cv.get_bool("rightAligned", false);
                if (!cs.id.empty()) cols.push_back(std::move(cs));
            }
            if (!cols.empty()) st.folder_columns[folder] = std::move(cols);
        }
    }
    return st;
}

void PortableEnvironment::save_session(const SessionState& session) const {
    core::JsonValue root = core::JsonValue::Object{};
    core::JsonValue::Array tabs;
    if (!session.rich_tabs.empty()) {
        for (const auto& rt : session.rich_tabs) {
            core::JsonValue tj = core::JsonValue::Object{};
            tj["path"]          = rt.path;
            tj["customTitle"]   = rt.custom_title;
            tj["groupName"]     = rt.group_name;
            tj["groupColorHex"] = rt.group_color_hex;
            tj["pinned"]        = rt.pinned;
            tj["viewMode"]      = static_cast<int64_t>(rt.view_mode);
            tj["activeFilter"]  = rt.active_filter;
            tabs.push_back(std::move(tj));
        }
    } else {
        for (const auto& p : session.tab_paths) tabs.emplace_back(p);
    }
    root["tabs"]              = std::move(tabs);
    root["activeTab"]         = static_cast<int64_t>(session.active_tab);
    root["secondaryPanePath"] = session.secondary_pane_path;
    root["dualPane"]          = session.dual_pane;

    core::JsonValue fcols = core::JsonValue::Object{};
    for (const auto& [folder, cols] : session.folder_columns) {
        core::JsonValue::Array arr;
        for (const auto& cs : cols) {
            core::JsonValue co = core::JsonValue::Object{};
            co["id"]           = cs.id;
            co["title"]        = cs.title;
            co["width"]        = cs.width;
            co["visible"]      = cs.visible;
            co["rightAligned"] = cs.right_aligned;
            arr.push_back(std::move(co));
        }
        fcols[folder] = std::move(arr);
    }
    root["folderColumns"] = std::move(fcols);

    write_file_utf8(session_path_, root.dump(2) + "\n");
}

void PortableEnvironment::record_recent_folder(std::string_view folder_path) {
    if (folder_path.empty() || folder_path.rfind("shell:", 0) == 0) return;
    const std::string norm = core::PathUtils::normalize_windows_path(folder_path);
    auto& rec = settings_.recent_folders;
    rec.erase(std::remove(rec.begin(), rec.end(), norm), rec.end());
    rec.insert(rec.begin(), norm);
    if (rec.size() > 14) rec.resize(14);
}

void PortableEnvironment::toggle_pinned_folder(std::string_view folder_path) {
    const std::string norm = core::PathUtils::normalize_windows_path(folder_path);
    auto& pin = settings_.pinned_folders;
    const auto it = std::find(pin.begin(), pin.end(), norm);
    if (it != pin.end()) {
        pin.erase(it);
        sidebar_.unpin_folder(norm);
    } else {
        pin.push_back(norm);
        sidebar_.pin_folder(norm);
    }
    save_sidebar();
    save_settings();
}

bool PortableEnvironment::is_pinned(std::string_view folder_path) const {
    const std::string norm = core::PathUtils::normalize_windows_path(folder_path);
    if (sidebar_.is_pinned(norm)) return true;
    return std::find(settings_.pinned_folders.begin(), settings_.pinned_folders.end(), norm) != settings_.pinned_folders.end();
}

} // namespace expstrap::services
