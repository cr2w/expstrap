#pragma once
/// @file PortableEnvironment.hpp
/// @brief Manages the self-contained portable data folder (`expstrap/data/` next to `expstrap.exe`),
///        settings, sidebar, tags, named sessions, local search index, themes, custom `contextmenu.json`,
///        and redacted rotating logs + daily `ops-YYYYMMDD.log`.

#include "Expstrap/Core/ContextMenuSchema.hpp"
#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/Remote/RemoteVfs.hpp"
#include "Expstrap/Core/SearchIndex.hpp"
#include "Expstrap/Core/SettingsCatalog.hpp"
#include "Expstrap/Core/SidebarSchema.hpp"
#include "Expstrap/Core/ThemeSchema.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace expstrap::services {

struct SessionState {
    std::vector<std::string> tab_paths;
    std::vector<core::SavedTabSpec> rich_tabs;
    size_t active_tab = 0;
    std::string secondary_pane_path;
    bool dual_pane = false;
    std::unordered_map<std::string, std::vector<core::ColumnState>> folder_columns;
};

class PortableEnvironment {
public:
    explicit PortableEnvironment(std::filesystem::path base_exe_dir = {});

    /// @summary Initialize `expstrap/data/{themes,plugins,logs,cache,index}` and seed defaults on first run.
    void initialize();

    const std::filesystem::path& data_dir() const noexcept { return data_dir_; }
    const std::filesystem::path& themes_dir() const noexcept { return themes_dir_; }
    const std::filesystem::path& plugins_dir() const noexcept { return plugins_dir_; }
    const std::filesystem::path& logs_dir() const noexcept { return logs_dir_; }
    const std::filesystem::path& cache_dir() const noexcept { return cache_dir_; }
    const std::filesystem::path& index_dir() const noexcept { return index_dir_; }
    const std::filesystem::path& icons_dir() const noexcept { return icons_dir_; }
    const std::filesystem::path& context_menu_file() const noexcept { return context_menu_path_; }
    const std::filesystem::path& sidebar_file() const noexcept { return sidebar_path_; }
    const std::filesystem::path& settings_file() const noexcept { return settings_path_; }
    const std::filesystem::path& keybindings_file() const noexcept { return keybindings_path_; }
    const std::filesystem::path& folder_templates_file() const noexcept { return folder_templates_path_; }

    core::AppSettings& settings() noexcept { return settings_; }
    const core::AppSettings& settings() const noexcept { return settings_; }
    void save_settings();

    core::SidebarConfig& sidebar() noexcept { return sidebar_; }
    const core::SidebarConfig& sidebar() const noexcept { return sidebar_; }
    void reload_sidebar();
    void save_sidebar();

    core::TagDatabase& tags() noexcept { return tags_; }
    const core::TagDatabase& tags() const noexcept { return tags_; }
    void save_tags();

    core::SessionRegistry& named_sessions() noexcept { return named_sessions_; }
    const core::SessionRegistry& named_sessions() const noexcept { return named_sessions_; }
    void save_named_sessions();

    core::LocalSearchIndex& search_index() noexcept { return search_index_; }
    const core::LocalSearchIndex& search_index() const noexcept { return search_index_; }
    void save_search_index();

    core::FolderSizeCache& folder_sizes() noexcept { return folder_sizes_; }
    const core::FolderSizeCache& folder_sizes() const noexcept { return folder_sizes_; }

    std::vector<core::KeybindingSpec>& keybindings() noexcept { return keybindings_; }
    const std::vector<core::KeybindingSpec>& keybindings() const noexcept { return keybindings_; }
    void save_keybindings();

    core::FolderTemplateRegistry& folder_templates() noexcept { return folder_templates_; }
    const core::FolderTemplateRegistry& folder_templates() const noexcept { return folder_templates_; }
    void save_folder_templates();

    std::vector<core::remote::SftpProfile>& sftp_profiles() noexcept { return sftp_profiles_; }
    const std::vector<core::remote::SftpProfile>& sftp_profiles() const noexcept { return sftp_profiles_; }
    void save_sftp_profiles();

    core::ContextMenuConfig& context_menu() noexcept { return context_menu_; }
    const core::ContextMenuConfig& context_menu() const noexcept { return context_menu_; }
    void reload_context_menu();
    void save_context_menu();
    const std::string& context_menu_parse_error() const noexcept { return context_menu_parse_error_; }

    /// §17: resolve Adaptive Theme "auto" against the Windows light/dark personalization setting.
    /// Defaults to dark when the value is missing or unreadable (matches historic behavior).
    static bool system_prefers_light() noexcept;
    const std::vector<core::ThemeDefinition>& themes() const noexcept { return themes_; }
    const core::ThemeDefinition& active_theme() const noexcept { return active_theme_; }
    bool set_active_theme(std::string_view theme_id);
    void refresh_active_theme();
    void register_or_update_theme(const core::ThemeDefinition& theme, bool persist_to_disk);
    void reload_themes();

    SessionState load_session() const;
    void save_session(const SessionState& session) const;

    void record_recent_folder(std::string_view folder_path);
    void toggle_pinned_folder(std::string_view folder_path);
    bool is_pinned(std::string_view folder_path) const;

    core::RotatingLogger& logger() noexcept { return logger_; }
    core::RotatingLogger& ops_logger() noexcept { return ops_logger_; }

private:
    std::filesystem::path exe_dir_;
    std::filesystem::path data_dir_;
    std::filesystem::path themes_dir_;
    std::filesystem::path plugins_dir_;
    std::filesystem::path logs_dir_;
    std::filesystem::path cache_dir_;
    std::filesystem::path index_dir_;
    std::filesystem::path icons_dir_;
    std::filesystem::path settings_path_;
    std::filesystem::path context_menu_path_;
    std::string context_menu_parse_error_;
    std::filesystem::path sidebar_path_;
    std::filesystem::path tags_path_;
    std::filesystem::path named_sessions_path_;
    std::filesystem::path search_index_path_;
    std::filesystem::path keybindings_path_;
    std::filesystem::path folder_templates_path_;
    std::filesystem::path sftp_profiles_path_;
    std::filesystem::path session_path_;

    core::AppSettings settings_;
    core::ContextMenuConfig context_menu_;
    core::SidebarConfig sidebar_;
    core::TagDatabase tags_;
    core::SessionRegistry named_sessions_;
    core::LocalSearchIndex search_index_;
    core::FolderSizeCache folder_sizes_;
    std::vector<core::KeybindingSpec> keybindings_;
    core::FolderTemplateRegistry folder_templates_;
    std::vector<core::remote::SftpProfile> sftp_profiles_;
    std::vector<core::ThemeDefinition> themes_;
    core::ThemeDefinition active_theme_;
    core::RotatingLogger logger_;
    core::RotatingLogger ops_logger_;
};

} // namespace expstrap::services
