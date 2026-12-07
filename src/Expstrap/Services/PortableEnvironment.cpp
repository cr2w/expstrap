#include "PortableEnvironment.hpp"
#include "../Shell/WinUtils.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace expstrap::services {

namespace {

std::string read_file_utf8(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

void write_file_utf8(const std::filesystem::path& p, std::string_view content) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (ofs) {
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
}

} // namespace

PortableEnvironment::PortableEnvironment(std::filesystem::path base_exe_dir)
    : exe_dir_(base_exe_dir.empty() ? win::executable_directory() : std::move(base_exe_dir)),
      data_dir_(exe_dir_ / "expstrap" / "data"),
      themes_dir_(data_dir_ / "themes"),
      plugins_dir_(data_dir_ / "plugins"),
      logs_dir_(data_dir_ / "logs"),
      cache_dir_(data_dir_ / "cache"),
      settings_path_(data_dir_ / "settings.json"),
      context_menu_path_(data_dir_ / "contextmenu.json"),
      session_path_(data_dir_ / "session.json"),
      logger_(logs_dir_ / "expstrap.log", 2 * 1024 * 1024, 3, true) {}

void PortableEnvironment::initialize() {
    std::error_code ec;
    std::filesystem::create_directories(themes_dir_, ec);
    std::filesystem::create_directories(plugins_dir_, ec);
    std::filesystem::create_directories(logs_dir_, ec);
    std::filesystem::create_directories(cache_dir_, ec);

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
}

void PortableEnvironment::save_settings() {
    logger_.set_enabled(settings_.logging_enabled);
    write_file_utf8(settings_path_, settings_.to_json_string(2) + "\n");
}

void PortableEnvironment::reload_context_menu() {
    const std::string raw = read_file_utf8(context_menu_path_);
    core::ContextMenuConfig parsed;
    std::string err;
    if (!raw.empty() && core::ContextMenuConfig::from_json_string(raw, parsed, &err)) {
        context_menu_ = std::move(parsed);
    } else {
        if (!err.empty()) logger_.log("WARN", "ContextMenu", "Failed parsing contextmenu.json: " + err);
        context_menu_ = core::ContextMenuConfig::seeded_defaults();
    }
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

bool PortableEnvironment::set_active_theme(std::string_view theme_id) {
    for (const auto& t : themes_) {
        if (t.id == theme_id) {
            active_theme_ = t;
            settings_.theme_id = t.id;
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
    if (active_theme_.id == theme.id) {
        active_theme_ = theme;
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
        if (v.is_string()) st.tab_paths.push_back(v.as_string());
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
    for (const auto& p : session.tab_paths) tabs.emplace_back(p);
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
    } else {
        pin.push_back(norm);
    }
    save_settings();
}

bool PortableEnvironment::is_pinned(std::string_view folder_path) const {
    const std::string norm = core::PathUtils::normalize_windows_path(folder_path);
    return std::find(settings_.pinned_folders.begin(), settings_.pinned_folders.end(), norm) != settings_.pinned_folders.end();
}

} // namespace expstrap::services
