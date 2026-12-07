#pragma once
/// @file FileOperations.hpp
/// @brief Testable file-operation backend interface (`IFileOperationBackend`), undo/redo stack,
///        SHA-256 calculator, built-in dependency-free ZIP pack/unpack, rotating structured logger,
///        and schema-versioned `AppSettings` (v2 — ≥72 user-configurable options).

#include "Expstrap/Core/Json.hpp"
#include "Expstrap/Core/Remote/RemoteVfs.hpp"
#include "Expstrap/Core/SettingsCatalog.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::core {

enum class ConflictResolution {
    RenameWithSuffix,
    Overwrite,
    Skip,
    Cancel
};

struct FileOpProgress {
    std::string operation_title;
    std::string current_item;
    uint64_t completed_items = 0;
    uint64_t total_items     = 0;
    uint64_t completed_bytes = 0;
    uint64_t total_bytes     = 0;
    bool cancelled           = false;
};

using FileOpProgressCallback = std::function<bool(const FileOpProgress&)>;
using ConflictPromptCallback = std::function<ConflictResolution(std::string_view src, std::string_view dst)>;

struct FileOpResult {
    bool success = true;
    bool aborted = false;
    std::string error_message;
    std::vector<std::string> produced_paths;
};

class IFileOperationBackend {
public:
    virtual ~IFileOperationBackend() = default;

    virtual FileOpResult copy_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution conflict_policy,
        FileOpProgressCallback progress = nullptr) = 0;

    virtual FileOpResult move_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution conflict_policy,
        FileOpProgressCallback progress = nullptr) = 0;

    virtual FileOpResult delete_items(
        const std::vector<std::string>& targets,
        bool recycle_bin,
        FileOpProgressCallback progress = nullptr) = 0;

    virtual FileOpResult rename_item(
        std::string_view target_path,
        std::string_view new_leaf_name) = 0;

    virtual FileOpResult create_folder(std::string_view folder_path) = 0;
    virtual FileOpResult create_empty_file(std::string_view file_path) = 0;
};

enum class UndoActionKind {
    CopyCreated,
    MovedItems,
    RenamedItem,
    BatchRenamed,
    CreatedFolder,
    CreatedFile
};

struct UndoRecord {
    UndoActionKind kind;
    std::vector<std::string> source_paths;
    std::vector<std::string> result_paths;
    std::string original_dir;
    std::string target_dir;
    std::string old_name;
    std::string new_name;
    std::vector<std::pair<std::string, std::string>> batch_rename_pairs;
};

class FileOperationCoordinator {
public:
    explicit FileOperationCoordinator(IFileOperationBackend& backend) noexcept : backend_(backend) {}

    IFileOperationBackend& backend() noexcept { return backend_; }

    FileOpResult copy_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution policy = ConflictResolution::RenameWithSuffix,
        FileOpProgressCallback progress = nullptr);

    FileOpResult move_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution policy = ConflictResolution::RenameWithSuffix,
        FileOpProgressCallback progress = nullptr);

    FileOpResult delete_items(
        const std::vector<std::string>& targets,
        bool recycle_bin = true,
        FileOpProgressCallback progress = nullptr);

    FileOpResult rename_item(std::string_view target_path, std::string_view new_leaf_name);
    FileOpResult create_folder(std::string_view folder_path);
    FileOpResult create_empty_file(std::string_view file_path);

    void push_batch_rename_undo(std::string directory, std::vector<std::pair<std::string, std::string>> old_to_new);

    bool can_undo() const noexcept { return !undo_stack_.empty(); }
    bool can_redo() const noexcept { return !redo_stack_.empty(); }
    FileOpResult undo();
    FileOpResult redo();

private:
    IFileOperationBackend& backend_;
    std::vector<UndoRecord> undo_stack_;
    std::vector<UndoRecord> redo_stack_;
};

class StdFsFileOperationBackend final : public IFileOperationBackend {
public:
    FileOpResult copy_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution conflict_policy,
        FileOpProgressCallback progress = nullptr) override;

    FileOpResult move_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution conflict_policy,
        FileOpProgressCallback progress = nullptr) override;

    FileOpResult delete_items(
        const std::vector<std::string>& targets,
        bool recycle_bin,
        FileOpProgressCallback progress = nullptr) override;

    FileOpResult rename_item(std::string_view target_path, std::string_view new_leaf_name) override;
    FileOpResult create_folder(std::string_view folder_path) override;
    FileOpResult create_empty_file(std::string_view file_path) override;
};

class Sha256 {
public:
    static std::string hash_bytes_hex(const uint8_t* data, size_t len) noexcept;
    static std::string hash_string_hex(std::string_view text) noexcept {
        return hash_bytes_hex(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    }
    static bool hash_file_hex(const std::filesystem::path& file_path, std::string& out_hex, std::string* error_out = nullptr);
};

class ZipArchive {
public:
    static bool compress_to_zip(
        const std::vector<std::filesystem::path>& input_paths,
        const std::filesystem::path& output_zip_path,
        std::string* error_out = nullptr);

    static bool extract_zip(
        const std::filesystem::path& zip_path,
        const std::filesystem::path& destination_dir,
        std::string* error_out = nullptr);
};

class RotatingLogger {
public:
    explicit RotatingLogger(
        std::filesystem::path log_file_path = {},
        size_t max_bytes = 2 * 1024 * 1024,
        int max_files = 3,
        bool enabled = true);

    void set_enabled(bool enabled) noexcept { enabled_ = enabled; }
    bool is_enabled() const noexcept { return enabled_; }

    void log(std::string_view level, std::string_view component, std::string_view message);

private:
    std::filesystem::path log_path_;
    size_t max_bytes_;
    int max_files_;
    bool enabled_;
    std::mutex mutex_;

    void rotate_if_needed_unlocked();
};

/// @summary Portable schema-versioned settings stored at `expstrap/data/settings.json` (Schema v2 — 74 options).
struct AppSettings {
    int schema_version                = 2;

    // 1. General
    bool first_run_completed          = false;
    std::string language              = "en-US";
    std::string startup_behavior      = "open-home"; // "open-home", "restore-tabs", "default-folder"
    bool restore_last_session         = true;
    bool dual_pane                    = false;
    bool single_instance              = false;
    std::string default_start_folder  = "shell:Home";
    bool startup_splash               = false;

    // 2. Appearance & Custom Window Chrome
    std::string theme_id              = "ember";
    std::string density               = "cozy";      // "compact", "cozy", "spacious"
    std::string chrome_spacing        = "relaxed";   // "compact", "relaxed"
    std::string tab_width_mode        = "full";      // "full", "icon-only"
    std::string tab_position          = "top";       // "top", "bottom", "left"
    std::string sidebar_position      = "left";      // "left", "right"
    int sidebar_width_px              = 225;
    std::string preview_position      = "right";     // "right", "bottom"
    int preview_width_px              = 295;
    std::string font_override         = "";
    int font_size_override            = 0;           // 0 = theme default
    std::string icon_set              = "fluent";    // "system", "fluent", "minimal"
    std::string backdrop_mode         = "solid";     // "solid", "mica", "acrylic"
    bool show_sidebar                 = true;
    bool show_status_bar              = true;
    bool show_toolbar                 = true;
    bool custom_window_chrome         = true;
    bool rounded_window_corners       = true;
    int  ui_scale_percent             = 100;
    std::string toolbar_label_mode    = "icon-text"; // "icon-only", "icon-text"
    bool animations_enabled           = true;
    int animation_speed_pct           = 100;
    bool terminal_scanlines           = false;
    bool terminal_blinking_cursor     = false;
    std::string accent_color_override = "";

    // 3. Behavior
    bool folders_first                = true;
    bool show_hidden_files            = false;
    bool show_system_files            = false;
    bool show_file_extensions         = true;
    bool show_full_path_in_title      = false;
    bool single_click_to_open         = false;
    bool backspace_goes_up            = true;
    bool delete_to_recycle_bin        = true;
    bool ask_before_permanent_delete  = true;
    int multi_delete_confirm_threshold = 5;
    bool tree_auto_expand             = true;
    bool middle_click_quick_view      = true;  // User request: Middle-click Quick View modal!
    bool spacebar_quick_view          = true;

    // 4. File Operations
    std::string default_conflict_policy = "keep-both"; // "keep-both", "replace", "skip"
    bool copy_on_drag_same_drive      = false;
    int undo_history_limit            = 50;
    bool verify_copy_checksum         = false;
    bool auto_apply_folder_templates  = true;

    // 5. Context Menu
    bool enable_native_shell_menu     = true;
    bool run_shell_extensions_out_of_proc = true; // §0.3 & §7 mandatory default ON!
    std::string submenu_open_mode     = "hover-and-click"; // "hover-and-click", "click-only"
    int submenu_hover_delay_ms        = 150;
    bool show_shell_menu_icons        = true;

    // 6. Preview & Quick View
    bool show_preview_pane            = true;
    int preview_size_limit_mb         = 16;
    bool preview_images               = true;
    bool preview_text_and_lrc         = true;
    bool preview_video                = true;
    bool preview_audio_waveform       = true;
    bool preview_pdf                  = true;
    bool preview_fonts                = true;
    bool preview_archives             = true;
    bool out_of_proc_preview_service  = true;

    // 7. Search
    bool use_windows_search_index     = true;
    std::string default_search_scope  = "subfolders"; // "current", "subfolders"
    std::string default_search_filter = "";
    int search_max_results            = 1500;

    // 8. Performance
    int thumbnail_cache_size_mb       = 256;
    bool thumbnail_pregeneration      = true;
    bool folder_composite_thumbnails  = true;
    std::string cache_location_mode   = "portable"; // "portable", "localappdata"
    bool startup_prewarm              = true;

    // 9. Plugins
    bool plugins_enabled              = true;
    bool plugin_developer_mode        = false;
    int plugin_timeout_ms             = 15;

    // 10. Integration & Explorer Replacement
    bool default_file_manager_per_user = false;
    bool intercept_win_e_hotkey       = false;
    bool replace_folder_double_click  = false;
    bool add_folder_context_verb      = false;
    bool background_tray_mode         = false;
    bool system_ifeo_redirect         = false;
    bool always_on_top                = false;
    bool enable_global_hotkey         = false;
    std::string global_hotkey         = "Win+Shift+E";

    // 11. Advanced & Crash Diagnostics
    bool logging_enabled              = true;
    std::string log_level             = "INFO"; // "DEBUG", "INFO", "WARN", "ERROR"
    bool customize_mode_overlay       = false;

    // User collections
    std::vector<std::string> pinned_folders;
    std::vector<std::string> recent_folders;
    std::vector<std::string> hidden_context_verbs;
    std::vector<ToolbarButtonSpec> toolbar_buttons = ToolbarButtonSpec::default_toolbar();
    std::vector<KeybindingSpec> keybindings        = KeybindingSpec::default_keybindings();
    std::vector<remote::SftpProfile> sftp_profiles;

    static bool from_json_string(std::string_view text, AppSettings& out, std::string* error_out = nullptr);
    std::string to_json_string(int indent = 2) const;
};

} // namespace expstrap::core
