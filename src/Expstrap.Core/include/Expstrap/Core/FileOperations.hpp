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
    // §9 (v0.0.6): true when the backend could NOT attribute the failure to a concrete cause
    // (e.g. the shell returned a generic 0x80004005 E_FAIL with no per-item detail). Callers use
    // this to tell the user the operation is unreliable here and hand off to the Windows GUI.
    bool error_reason_unknown = false;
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
    const std::vector<UndoRecord>& undo_history() const noexcept { return undo_stack_; }
    const std::vector<UndoRecord>& redo_history() const noexcept { return redo_stack_; }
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

    /// Redact user home directories (`C:\Users\<name>` / `/home/<name>`) so logs are safe to paste into bug reports.
    static std::string redact_paths(std::string_view text);

    /// Daily operations log helper (`logs/ops-YYYYMMDD.log`).
    static std::filesystem::path daily_ops_log_path(const std::filesystem::path& logs_dir);

    void log(std::string_view level, std::string_view component, std::string_view message);
    void log_file_op(
        std::string_view op_name,
        const std::vector<std::string>& sources,
        std::string_view destination,
        uint32_t win32_or_hr_code,
        std::string_view detail);

private:
    std::filesystem::path log_path_;
    size_t max_bytes_;
    int max_files_;
    bool enabled_;
    std::mutex mutex_;

    void rotate_if_needed_unlocked();
};

/// @summary Portable schema-versioned settings stored at `expstrap/data/settings.json` (Schema v2 — 74 options).
constexpr size_t kFolderMemoryCap = 200;   ///< LRU cap for per-folder view memory
struct FolderMemoryEntry {
    std::string column;               // sort column id ("" if unknown)
    bool        ascending  = true;
    std::string filter;               // quick-filter id ("" = unknown)
    std::string view;                 // "details" | "list" | "grid" | "tiles" ("" = unknown)
    int64_t     touched_ms = 0;       // last-touch epoch ms (LRU eviction key)
};

/// §10 (v0.0.7): a user-created sidebar group, persisted in settings.json as `customSidebarGroups`.
/// `icon` is a built-in vector icon id or "" (none) — no external image files.
struct CustomSidebarGroup {
    std::string id;             // app-generated, stable ("cg-<ms>-<seq>")
    std::string title;
    std::string icon = "folder";
    bool        visible   = true;
    bool        collapsed = false;
    std::vector<std::string> paths;
};

struct AppSettings {
    int schema_version                = 2;

    // 1. General
    bool first_run_completed          = false;
    std::string language              = "en-US";
    std::string startup_behavior      = "open-home"; // "open-home", "restore-tabs", "default-folder"
    bool restore_last_session         = true;
    bool dual_pane                    = false;
    bool single_instance              = true;        // default ON: forwarded folders reuse the running instance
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
    std::string icon_set           = "minimal-filled";   // §3.5 minimalist accent-tinted folder icons (new installs)    // "system", "fluent", "minimal-outline", "minimal-filled", "duotone", "flat-solid"
    std::string backdrop_mode         = "solid";     // "solid", "mica", "acrylic"
    bool show_sidebar                 = true;
    bool show_sidebar_system          = true;        // §3.7 hide System / Drives independently
    bool show_sidebar_network         = true;        // §3.7 hide Network / Remote independently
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
    std::string adaptive_seed_hex     = "#D97706";   // §3.3 OKLCH adaptive theme seed color
    std::string adaptive_preset       = "auto";      // "auto" (follow OS), "dark", "light", "high-contrast"
    bool        icon_recolor_enabled  = false;      // §8 (v0.0.6): paint all styled icons with one color
    std::string icon_recolor_source   = "theme";    // "theme" (derived from active theme accent) | "custom"
    std::string icon_recolor_hex      = "";         // custom icon color; empty = fall back to theme accent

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
    bool spacebar_quick_view          = true;   // deprecated (Quick View removed in 0.0.7) — kept so old settings.json still round-trips
    std::string spacebar_action       = "toggle-info"; // §1.4 & §4.5: "toggle-info" (Space toggles right Info/Preview panel) or "off"
    std::string default_open_filter   = "all";       // §3.8: "all", "files", "folders", "images", "videos", "audio", "documents", "archives"
    bool remember_last_filter         = true;        // §3.8 remember last filter per folder
    bool type_to_search               = true;        // §3.1 typing in folder starts search

    // 4. File Operations
    std::string default_conflict_policy = "keep-both"; // "keep-both", "replace", "skip"
    bool use_windows_file_dialogs     = false;       // §3.2: false = expstrap own themed progress + error dialogs; true = native Windows IFileOperation UI
    bool copy_on_drag_same_drive      = false;
    int undo_history_limit            = 50;
    bool verify_copy_checksum         = false;
    bool auto_apply_folder_templates  = true;

    // 5. Context Menu
    bool enable_native_shell_menu     = true;
    bool run_shell_extensions_out_of_proc = true; // §0.3 & §7 mandatory default ON!
    std::string submenu_open_mode     = "hover-and-click"; // "hover-and-click", "click-only"
    int submenu_hover_delay_ms        = 150;
    int context_menu_max_width_px     = 480;         // §1.7 auto-size menu up to max width (default 480 px), then ellipsize + hover tooltip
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
    bool use_everything_search        = true;        // §3.1 Voidtools Everything integration when installed/running
    bool use_windows_search_index     = true;
    std::string default_search_scope  = "subfolders"; // "current", "subfolders"
    std::string default_search_filter = "";
    int search_max_results            = 1500;

    // 8. Performance
    int thumbnail_cache_size_mb       = 256;
    bool thumbnail_pregeneration      = true;
    bool folder_composite_thumbnails  = true;
    bool lazy_folder_sizes            = true;        // §3.9 calculate folder sizes asynchronously in background
    bool show_home_drive_sizes        = true;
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
    /// EXPERIMENTAL (§5): Intercept system-wide Open/Save file dialogs via SetWinEventHook and re-open
    /// them in expstrap (Method 1 — no DLL injection, Windows 10 & 11). Off by default.
    bool replace_file_dialogs         = false;
    /// EXPERIMENTAL scope selector: "open-and-save" (default), "open-only", or "save-only".
    std::string file_dialog_scope     = "open-and-save";
    /// EXPERIMENTAL (§5, Method 2): register a global WH_GETMESSAGE hook so `expstrap-fdt.dll` is loaded
    /// into GUI processes and interposes Open/Save dialog creation (COM CLSIDs + comdlg32 W functions)
    /// via IAT detours — no remote threads, no code relocation. Off by default; alternative to Method 1.
    bool replace_file_dialogs_injection = false;

    // 11. Advanced & Crash Diagnostics
    bool auto_check_updates           = true;  // §3: one-time GitHub release check on app open
    std::string update_snoozed_version;          // tag the user dismissed the toast for (e.g. "v0.0.5")
    std::string update_channel = "stable";   // §8 (v0.0.6): "stable" (releases/latest) | "prerelease" (includes pre-release builds)
    bool logging_enabled              = true;
    std::string log_level             = "INFO"; // "DEBUG", "INFO", "WARN", "ERROR"
    bool customize_mode_overlay       = false;

    // User collections & per-folder customizations
    std::vector<std::string> pinned_folders;
    std::vector<std::string> recent_folders;
    /// §16 (v0.0.7): Home page card customization — order + hidden set (by quick-link target_path).
    /// Cards absent from home_card_order keep their natural relative order at the end.
    std::vector<std::string> home_card_order;
    std::vector<std::string> home_hidden_cards;
    std::vector<std::string> hidden_context_verbs;
    std::unordered_map<std::string, std::string> approved_plugin_hashes; // §5 plugin_id -> sha256 hex approved by user
    /// §3.8 (0.0.7): per-folder memory — last sort column/direction, quick filter and view mode.
    /// Capped LRU (kFolderMemoryCap entries, evicted by `touched_ms`), persisted in settings.json as `folderMemory`.
    std::unordered_map<std::string, FolderMemoryEntry> folder_memory;
    std::unordered_map<std::string, std::string> folder_icon_overrides; // §3.5 normalized folder -> tint hex or icon preset
    /// §10 (v0.0.7): user-created sidebar groups (see CustomSidebarGroup).
    std::vector<CustomSidebarGroup> custom_sidebar_groups;
    std::vector<ToolbarButtonSpec> toolbar_buttons = ToolbarButtonSpec::default_toolbar();
    std::vector<KeybindingSpec> keybindings        = KeybindingSpec::default_keybindings();
    std::vector<remote::SftpProfile> sftp_profiles;

    static bool from_json_string(std::string_view text, AppSettings& out, std::string* error_out = nullptr);
    std::string to_json_string(int indent = 2) const;
};

} // namespace expstrap::core
