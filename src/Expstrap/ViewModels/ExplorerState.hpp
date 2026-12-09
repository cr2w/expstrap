#pragma once
/// @file ExplorerState.hpp
/// @brief ViewModels for Tabs (groups, pinning, custom labels, Ctrl+Shift+T reopen), Dual-Pane Split View,
///        Customizable Sidebar & Home (`sidebar.json`), 3-Tier Search + Auto Type-to-Search, Filter Dropdown,
///        Lazy Folder Sizes, Duplicate Finder, Checksum Inspector, Undo/Redo History Viewer,
///        Themed File-Op Progress & Error Dialogs, Performance Diagnostics, and Security Trust Prompts.

#include "../Services/PluginHost.hpp"
#include "../Services/PortableEnvironment.hpp"
#include "../Shell/ShellContextMenu.hpp"
#include "../Shell/ShellEnumerator.hpp"
#include "../Shell/ShellFileOperations.hpp"
#include "../Shell/ThumbnailCache.hpp"
#include "Expstrap/Core/Archive/ArchiveVfs.hpp"
#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/Integration/ExplorerReplacement.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/PreviewDetector.hpp"
#include "Expstrap/Core/Remote/RemoteVfs.hpp"
#include "Expstrap/Core/Rename/MultiRename.hpp"
#include "Expstrap/Core/SearchIndex.hpp"
#include "Expstrap/Core/SettingsCatalog.hpp"
#include "Expstrap/Core/SidebarSchema.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace expstrap::vm {

struct TabState {
    std::string title = "Home";
    std::string custom_title;     // §4.1 user-renamed tab title
    std::string group_name;       // §4.1 tab group label (e.g. "Work", "Media")
    std::string group_color_hex;  // §4.1 tab group color stripe
    bool pinned = false;          // §4.1 pinned tab (compact, protected from accidental close)

    std::string current_path = "shell:Home";
    std::vector<std::string> back_stack;
    std::vector<std::string> forward_stack;
    std::vector<core::FileEntry> all_items; // Unfiltered items enumerated in folder/search
    std::vector<core::FileEntry> items;     // Visible items after quick filter (`active_filter`)
    std::unordered_set<size_t> selected_indices;
    size_t anchor_index = 0;
    size_t focused_index = 0;

    core::ViewMode view_mode = core::ViewMode::Details;
    core::SortSpec sort_spec{};
    std::vector<core::ColumnState> columns = core::ColumnState::default_columns();
    std::string active_filter = "all"; // §3.8: "all", "files", "folders", "images", "videos", "audio", "documents", "archives"
    bool folder_sizes_view = false;    // §3.9: sort & visualize proportional folder size bars
    float scroll_y = 0.0f;

    bool in_search_mode = false;
    bool type_to_search_active = false; // §3.1: inline auto-opened search bar when typing in folder
    std::string search_query_text;
    core::SearchTier last_search_tier = core::SearchTier::LocalIndex;
    double last_search_ms = 0.0;
    double last_enum_ms = 0.0;

    // Inline F2 rename state (real single-line editor: caret, selection, click-to-position)
    bool is_renaming = false;
    size_t rename_index = 0;
    std::string rename_buffer;
    size_t rename_cursor     = 0;        // byte offset of the caret inside rename_buffer
    size_t rename_sel_anchor = SIZE_MAX; // selection anchor (byte offset); SIZE_MAX = no selection

    std::string effective_title() const { return custom_title.empty() ? title : custom_title; }
    bool is_home() const noexcept { return current_path.empty() || current_path == "shell:Home"; }
};

struct SidebarGroup {
    std::string id;
    std::string title;
    bool collapsed = false;
    /// §10 (v0.0.7): built-in vector icon id for groups that carry one (custom groups); "" = none.
    std::string icon;
    struct Node {
        std::string label;
        std::string icon;
        std::string target_path;
        double used_ratio = -1.0; // >=0 for drive free-space meter
        std::string subtext;
        std::string color_hex;
    };
    std::vector<Node> nodes;
};

enum class ActiveOverlay {
    None,
    FirstRunSetup,
    CommandPalette,
    SettingsWindow,
    MultiRenameDialog,
    CustomizeModeOverlay,
    ThemeEditor,
    ContextMenuEditor,
    PropertiesDialog,
    ProgressDialog,
    FileOpErrorDialog,      // §3.2 expstrap's own human-readable file operation error dialog (Retry / Skip / Cancel)
    UntrustedCommandPrompt, // §5 security prompt before running untrusted contextmenu.json command
    DuplicateFinderDialog,  // §4.7 streaming duplicate file finder
    UndoHistoryDialog,      // §4.9 visual undo/redo stack inspector
    PerformancePanel,       // §2.5 live Performance & Diagnostics panel
    SessionsDialog,         // §4.2 save / switch named tab & split-view sessions
    ConfirmPermanentDelete, // 0.0.5 destructive-action confirmation (§delete_to_recycle_bin)
    HomeCustomize,          // §16 (0.0.7): pin/unpin/reorder Home page cards
    CustomSidebarGroups     // §10 (0.0.7): manage user-created sidebar groups
};

/// §17 (v0.0.7): the floating Quick View window was removed — the right-hand Info/Preview
/// panel IS the preview now. This struct carries the panel's interactive state
/// (zoom/pan, audio volume, media scrub, scroll + text selection) for files shown there.
struct PreviewInteractionState {
    float image_zoom = 1.0f;
    float image_pan_x = 0.0f;
    float image_pan_y = 0.0f;
    float media_volume = 0.85f; // 0.0 .. 1.0
    bool media_muted = false;
    float video_scrub_ratio = 0.0f;
    int text_scroll_line = 0;
    // §17 (v0.0.6): text selection inside the preview (byte offsets into lines joined by '\n')
    size_t text_sel_anchor = SIZE_MAX;
    size_t text_sel_cursor = SIZE_MAX;
};

struct FileOpDialogState {
    bool active = false;
    std::string title;
    std::string current_item;
    size_t completed_items = 0;
    size_t total_items = 0;
    double speed_mbps = 0.0;
    std::atomic<bool> cancel_requested{false};

    // Error dialog state (§3.2)
    std::string error_title;
    std::string error_detail;
    std::vector<std::string> retry_sources;
    std::string retry_dest;
    bool retry_is_move = false;
    /// What the Retry button must redo: "copy" | "move" | "delete" (recycle) | "delete_permanent".
    /// (v0.0.6: previously "retry" after a failed delete COPIED each target into the same folder.)
    std::string retry_op = "copy";
};

struct UntrustedPromptState {
    core::CustomMenuItem item;
    core::ExpandedCommand expanded;
};

struct DuplicateUiState {
    bool scanning = false;
    std::string root_folder;
    std::vector<core::DuplicateGroup> groups;
    float scroll_y = 0.0f;
};

struct ChecksumUiState {
    std::string target_path;
    core::ChecksumSet hashes;
    bool ready = false;
};

struct PerfMetricsState {
    double cold_start_ms        = 0.0;
    double last_frame_ms        = 0.0;
    double last_menu_ms         = 0.0;
    double last_search_ms       = 0.0;
    double last_enum_ms         = 0.0;
    uint64_t working_set_bytes  = 0;
    size_t open_tabs_count      = 0;
    size_t thumb_queue_depth    = 0;
    uint64_t thumbs_decoded     = 0;
    size_t indexed_files_count  = 0;
    uint32_t worker_restarts    = 0;
};

struct DropIndicatorState {
    bool active = false;
    std::string target_folder;
    size_t item_count = 0;
    bool is_virtual_archive = false;
    bool is_pin_target = false;   // §18 (v0.0.6): drop onto the Pinned sidebar group pins folders
    int hover_x = 0;
    int hover_y = 0;
};

struct MultiRenameState {
    core::rename::MultiRenameSpec spec;
    std::vector<core::rename::MultiRenamePreviewRow> plan;
    std::string regex_error;
    int active_field = 0; // 0=find_pattern, 1=replace_template
};

struct SettingsUiState {
    size_t section_index = 0; // index into SettingsCatalog::sections() (0 = "All Settings")
    std::string search_query;
    bool search_focused = false;
    float scroll_y = 0.0f;
    std::string open_choice_setting_id; // §1.5 inline dropdown open for Choice/Number setting
    bool editing_text_setting = false;  // §1.5 inline text/color/path input
    std::string editing_setting_id;
    std::string editing_buffer;
    core::integration::IntegrationStatusCard integration_status;
    std::string banner_note;
};

/// Update-check / self-update state machine (§3: About page card + one-time check on open).
struct UpdateUiState {
    enum class Phase { Idle, Checking, UpToDate, Available, Downloading, ReadyToRestart, Failed };
    Phase phase = Phase::Idle;
    std::string latest_version;   // set when phase == Available/ReadyToRestart ("0.0.6")
    std::string latest_tag;       // "v0.0.6"
    std::string notes;            // release body excerpt
    std::string release_url;      // browser fallback
    std::string asset_url;        // portable zip direct download
    std::string asset_name;
    int64_t     asset_size = 0;
    bool        available_is_prerelease = false;  // §8 (v0.0.6): the fetched release is an unstable pre-release
    std::string error;            // set when phase == Failed
    float       progress = 0.0f;  // [0,1] while Downloading
    bool        check_started = false;
    // Toast (one-time, non-modal, drawn bottom-right)
    std::string toast_text;
    bool        toast_visible = false;
    std::string toast_tag;
};

/// Live theme-editor state (ActiveOverlay::ThemeEditor). Simple mode derives the whole palette
/// from one seed color via the OKLCH engine; advanced mode edits individual tokens live.
/// Lightweight view of the advanced-mode token table (shared with the renderer; the color
/// member pointers stay private to the .cpp).
struct ThemeTokenDisplay {
    const char* label;
};
const std::vector<ThemeTokenDisplay>& theme_token_table();
/// §8 (v0.0.6): hex (#RRGGBB(AA)) of token `index` inside `theme` — used by the editor's swatch grid.
std::string theme_token_hex(const core::ThemeDefinition& theme, size_t index);

struct ThemeEditorUiState {
    bool advanced = false;              // tab == 1
    bool adaptive = false;              // tab == 2 (Adaptive Studio — 0.0.7)
    bool name_editing = false;
    std::string name_buffer;
    bool seed_editing = false;
    std::string seed_buffer;
    std::string simple_variant = "dark"; // "dark" | "light"
    // Adaptive Studio (0.0.7): seed-driven, always-live preview; Save commits to settings.
    std::string adaptive_seed_buffer = "#D97706";
    std::string adaptive_variant = "dark"; // "auto" | "light" | "dark"
    int focused_token = -1;             // advanced mode: index into the token table (-1 = none)
    std::string token_hex_buffer;       // buffered hex for the focused token (Enter applies)
    std::string status;                 // one-line status shown in the editor footer
    core::ThemeDefinition draft;        // working palette (rendered live — app chrome repaints with it)
    // Advanced mode: palette token list scroll (wheel over the list)
    int token_scroll = 0;
    // Shared SV-square + hue-strip picker (Advanced token editing & Adaptive Studio)
    float picker_h = 0.08f, picker_s = 0.75f, picker_v = 0.85f;
    bool picker_drag_sv = false;
    bool picker_drag_hue = false;
    // Field editing within Hex/RGB (advanced token or adaptive seed):
    //   -1 = not editing, 0 = hex field (buffer: token_hex_buffer / adaptive_seed_buffer), 1..3 = R/G/B (buffer: rgb_buffer)
    int editing_field = -1;
    std::string rgb_buffer;
};

class MainViewModel {
public:
    explicit MainViewModel(services::PortableEnvironment& env, void* hwnd = nullptr);
    ~MainViewModel();

    void set_window_handle(void* hwnd, std::function<void()> request_repaint);
    void initialize_startup(std::string_view cli_folder = {});
    void set_cold_start_ms(double ms) noexcept { perf_metrics_.cold_start_ms = ms; }

    // Tabs & Navigation (§4.1: groups, pin, rename, Ctrl+Shift+T reopen closed tab)
    std::vector<TabState>& tabs() noexcept { return tabs_; }
    const std::vector<TabState>& tabs() const noexcept { return tabs_; }
    size_t active_tab_index() const noexcept { return active_tab_; }
    TabState& active_tab();
    const TabState& active_tab() const;

    void new_tab(std::string_view path = "shell:Home");
    /// Win+E behavior: reuse the existing Home tab when one is open (never stack duplicate
    /// Home tabs); create one only when none exists. Manual Ctrl+T still creates a new Home tab.
    void open_home_tab_singleton();
    void reopen_closed_tab();
    void duplicate_tab(size_t index);
    void close_tab(size_t index);
    void close_other_tabs(size_t keep_index);
    void close_tabs_to_right(size_t index);
    void toggle_pin_tab(size_t index);
    void rename_tab(size_t index, std::string_view custom_title);
    void set_tab_group(size_t index, std::string_view group_name, std::string_view color_hex);
    void select_tab(size_t index);
    void reorder_tab(size_t from_idx, size_t to_idx);
    void cycle_tab(bool forward = true);

    // Named Sessions (§4.2)
    void save_current_as_named_session(std::string_view session_name);
    bool load_named_session(std::string_view session_name);

    // EXPERIMENTAL (§5): apply integration.file_dialogs / integration.file_dialog_scope —
    // start or stop the SetWinEventHook picker interceptor (no-op off Windows).
    void sync_file_picker_interceptor();
    void sync_file_dialog_injection();

    // Dual-pane support (F3 + synchronized navigation §4.3)
    bool is_dual_pane() const noexcept { return dual_pane_; }
    bool is_sync_navigation() const noexcept { return sync_dual_nav_; }
    void toggle_sync_navigation() noexcept { sync_dual_nav_ = !sync_dual_nav_; }
    bool is_right_pane_focused() const noexcept { return right_pane_focused_; }
    void set_right_pane_focused(bool right) noexcept { right_pane_focused_ = right; }
    void toggle_dual_pane();
    void copy_or_move_across_panes(bool move_items);
    TabState& focused_pane();
    const TabState& focused_pane() const;
    TabState& right_pane() noexcept { return secondary_pane_; }
    const TabState& right_pane() const noexcept { return secondary_pane_; }

    void navigate_to(std::string_view raw_input, bool push_history = true);
    /// §14: open an archive file as a browsable virtual folder tab (zip:///7z://...).
    void open_archive_path(std::string_view archive_path);
    void go_back();
    void go_forward();
    void go_up();
    void go_home();
    void refresh_current();

    // Filter Dropdown & Folder Sizes (§3.8 & §3.9)
    /// §3.8 (0.0.7): per-folder memory (LRU, capped at kFolderMemoryCap) — snapshot the outbound
    /// folder's sort column/direction, quick filter and view mode; applied on re-entry when
    /// `remember_last_filter` is on. Filter writes go through set_active_filter / sort / view changes.
    void touch_folder_memory_(const TabState& pane);
    void apply_folder_memory_(TabState& pane);
    /// Public: snapshot the focused pane's current state into the folder memory (write-through).
    void remember_current_folder_state() { touch_folder_memory_(focused_pane()); }
    void set_active_filter(std::string_view filter_mode);
    void reapply_filter_and_sort(TabState& pane);
    void toggle_folder_sizes_view();
    void request_lazy_folder_sizes(TabState& pane);
    /// @summary Drain folder-size snapshots computed by background threads and stamp them onto the
    ///          current entries (must be called on the UI thread). Never touches the filesystem.
    void apply_pending_folder_sizes();
    /// @summary Register a lightweight repaint (paint-only, no re-enumeration) callback — used by
    ///          background completions (thumbnails, folder sizes, search, checksums) so they don't
    ///          trigger a full directory reload on every event.
    void set_light_repaint_callback(std::function<void()> cb) { light_repaint_cb_ = std::move(cb); }

    // Selection & item activation
    void select_single(size_t index, bool extend_shift, bool toggle_ctrl, bool defer_preview = false);
    void select_all();
    void clear_selection();
    void activate_item(size_t index, bool in_new_tab = false);
    std::vector<std::string> selected_paths() const;
    uint64_t selected_total_bytes() const;

    // Tags / Color Labels (§4.10)
    void apply_tag_to_selection(std::string_view label, std::string_view color_hex);
    void clear_tag_on_selection();

    // Inline rename (F2) — Explorer-grade single-line editing
    void begin_inline_rename();
    void commit_inline_rename();
    void cancel_inline_rename();
    void rename_text_input(std::string_view utf8);
    void rename_backspace();
    void rename_delete_forward();
    void rename_move_cursor(bool move_left, bool extend_selection);
    void rename_home_end(bool to_start, bool extend_selection);
    void rename_select_all();
    void rename_set_cursor(size_t byte_offset, bool extend_selection);
    std::string rename_selected_text() const;
    void rename_delete_selection();

    // Sort & Columns
    void toggle_sort_column(std::string_view col_id);
    void toggle_column_visibility(std::string_view col_id);
    void reorder_column(size_t from_idx, size_t to_idx);

    // File Operations & Drag-and-Drop (§1.9, §1.10, §3.2)
    void cmd_new_folder();
    void cmd_new_file();
    void cmd_copy_selection(bool is_cut);
    void cmd_paste();
    void cmd_delete_selection(bool permanent);
    /// Pending permanent-delete confirmation (UX §4: ask before destroying data).
    const std::vector<std::string>& pending_permanent_delete() const noexcept { return pending_permanent_delete_; }
    void confirm_pending_permanent_delete(bool accept);
    void cmd_undo();
    void cmd_redo();
    void cmd_compress_zip();
    void cmd_extract_zip();
    void cmd_copy_sha256();
    void cmd_compute_all_checksums();
    void cmd_copy_path(bool with_quotes, bool name_only = false);
    void cmd_open_properties();
    void handle_dropped_files(const std::vector<std::string>& paths, std::string_view dest_folder, bool force_copy);
    void retry_failed_file_op();
    /// Rerun the failed operation through an elevated helper (UAC, `--file-op-elevated`).
    void retry_failed_file_op_elevated();
    /// §9 (v0.0.6): when the shell can't attribute a failure (generic E_FAIL & friends), tell the user
    /// and hand the operation off to the default Windows GUI. Never runs when items already landed
    /// (partial success) — that would duplicate files. Returns a human-readable outcome.
    std::string handoff_unknown_file_op_to_windows_gui();

    const core::FileOperationCoordinator& coordinator() const noexcept { return coordinator_; }
    FileOpDialogState& file_op_dialog() noexcept { return file_op_dialog_; }
    const FileOpDialogState& file_op_dialog() const noexcept { return file_op_dialog_; }
    DropIndicatorState& drop_indicator() noexcept { return drop_indicator_; }
    const DropIndicatorState& drop_indicator() const noexcept { return drop_indicator_; }

    // 3-Tier Search & Type-to-Search (§3.1)
    void run_search(std::string_view query_text);
    void append_type_to_search_utf8(std::string_view utf8_chars);
    void backspace_type_to_search();
    void clear_search_bar();
    void cancel_search();

    // Duplicate Finder & Checksums (§4.7 & §4.8)
    void open_duplicate_finder();
    DuplicateUiState& duplicate_ui() noexcept { return duplicate_ui_; }
    const DuplicateUiState& duplicate_ui() const noexcept { return duplicate_ui_; }
    const ChecksumUiState& checksum_ui() const noexcept { return checksum_ui_; }

    // Address bar state
    bool is_any_text_input_focused() const noexcept;
    bool address_edit_mode() const noexcept { return address_edit_mode_; }
    void set_address_edit_mode(bool edit);
    std::string& address_buffer() noexcept { return address_buffer_; }
    const std::vector<std::string>& autocomplete_items() const noexcept { return autocomplete_items_; }
    void update_autocomplete();

    // Sidebar & Home data (§3.7)
    const std::vector<SidebarGroup>& sidebar_groups() const noexcept { return sidebar_groups_; }
    const std::vector<shell::DriveInfo>& drives() const noexcept { return drives_; }
    const std::vector<shell::QuickLink>& quick_links() const noexcept { return quick_links_; }
    /// §16 (v0.0.7): Home cards honoring homeCardOrder/homeHiddenCards.
    std::vector<shell::QuickLink> ordered_home_cards() const;
    /// §16: effective full order including hidden cards (for the customize panel).
    std::vector<shell::QuickLink> full_home_cards() const;
    // §10 (v0.0.7): user-created sidebar groups (persisted in settings.json `customSidebarGroups`).
    void custom_group_add();
    void custom_group_rename(std::string_view id, std::string_view title);
    void custom_group_cycle_icon(std::string_view id);
    void custom_group_remove(std::string_view id);
    void custom_group_toggle_visible(std::string_view id);
    void custom_group_toggle_collapsed(std::string_view id);
    void custom_group_move(std::string_view id, int delta);
    void custom_group_add_path(std::string_view id, std::string_view path);
    void custom_group_remove_path(std::string_view id, size_t path_index);
    void custom_group_begin_edit(std::string_view id);
    void custom_group_end_edit(bool commit);
    std::string& custom_group_edit_buffer() noexcept { return custom_group_edit_buffer_; }
    const std::string& custom_group_edit_id() const noexcept { return custom_group_edit_id_; }
    void toggle_home_card(std::string_view target_path);
    void move_home_card(std::string_view target_path, int delta);
    void reset_home_cards();
    void rebuild_sidebar();
    void toggle_sidebar_group(size_t index);
    void toggle_sidebar_visibility();

    // Right Info / Preview Pane (§1.3 & §1.4: strict user-controlled state!)
    bool is_right_panel_visible() const noexcept { return env_.settings().show_preview_pane; }
    void set_right_panel_visible(bool visible);
    void toggle_right_panel();
    void handle_spacebar_shortcut();
    const core::PreviewData& current_preview() const noexcept { return preview_; }
    /// Absolute path of the file currently shown in the right preview panel (empty for none/home).
    const std::string& preview_target_path() const noexcept { return preview_target_path_; }
    void refresh_preview();

    PreviewInteractionState& quick_view() noexcept { return preview_interaction_; }   // interaction state of the right-hand Info panel (Quick View window removed in 0.0.7)
    const PreviewInteractionState& quick_view() const noexcept { return preview_interaction_; }
    void show_preview_for_index(size_t index);
    void show_preview_for_path(std::string_view file_path);
    void clear_preview_override();
    void reset_preview_interaction_for_target();

    // Multi-Rename Dialog (`Ctrl+Shift+R`, §3.1)
    std::string preview_text_selected_text() const;      // §17 (v0.0.6): preview-pane text selection
    /// §7 (v0.0.6): expand a lazy native submenu (7-Zip, Send To, …) in place.
    /// `path` = [depth0_index, depth1_index, …]; no-op for items without a pending lazy submenu.
    bool expand_context_menu_submenu(const std::vector<size_t>& path);
    MultiRenameState& multi_rename() noexcept { return multi_rename_; }
    const MultiRenameState& multi_rename() const noexcept { return multi_rename_; }
    void open_multi_rename();
    void rebuild_multi_rename_plan();
    void apply_multi_rename();

    // Settings Window (`Ctrl+,`, §1.5, §1.6)
    SettingsUiState& settings_ui() noexcept { return settings_ui_; }
    ThemeEditorUiState& theme_editor_ui() noexcept { return theme_editor_ui_; }
    const ThemeEditorUiState& theme_editor_ui() const noexcept { return theme_editor_ui_; }
    const SettingsUiState& settings_ui() const noexcept { return settings_ui_; }
    UpdateUiState& update_ui() noexcept { return update_ui_; }
    const UpdateUiState& update_ui() const noexcept { return update_ui_; }
    /// Kick off an async update check against GitHub Releases (no-op if one is in flight).
    void start_update_check(bool user_initiated);
    /// Download the portable zip for the available release (no-op unless phase == Available).
    void start_update_download();
    /// Installer swapped the exe; tell the window to close so the updater can replace it.
    void restart_to_apply_update();
    void dismiss_update_toast();
    void show_update_toast_for(const std::string& tag);
    void open_settings(size_t initial_section_idx = 0);
    /// Theme editor (ActiveOverlay::ThemeEditor). Opens with a draft cloned from `base_id`
    /// (falls back to the active theme), simple mode by default.
    void open_theme_editor(std::string_view base_id = {});
    void theme_editor_derive_simple();       // re-derive draft palette from seed_buffer + simple_variant
    void theme_editor_apply_token_hex();     // commit token_hex_buffer -> focused token
    void theme_editor_focus_token(int token_index);
    void theme_editor_focus_tab(int tab);          // 0 simple, 1 advanced, 2 adaptive (Adaptive Studio)
    void theme_editor_apply_picker_hsv();          // picker state -> focused token (advanced) or adaptive seed (adaptive), live
    void theme_editor_sync_picker_from_target();   // pull HSV from the focused token / adaptive seed
    void theme_editor_apply_rgb_field();            // Enter in a R/G/B field: commit that channel to the focused token
    void theme_editor_adaptive_regenerate();        // adaptive seed buffer -> draft (OKLCH), does NOT persist
    void theme_editor_adaptive_save();              // commit adaptive seed/preset to settings + apply now
    std::string theme_editor_channel(int channel) const;   // R/G/B channel preview of the current target (0..2)
    void theme_editor_save(bool apply);      // write expstrap/data/themes/<id>.json (never clobbers a builtin id)
    void theme_editor_refresh_themes();      // reload expstrap/data/themes/*.json from disk
    void apply_setting_mutation(std::string_view setting_id);
    void apply_setting_value(std::string_view setting_id, std::string_view choice_value);
    void apply_setting_reset(std::string_view setting_id);
    void refresh_integration_status();
    void toggle_explorer_integration(bool enable);
    void apply_integration_setting_change(std::string_view setting_id);
    void toggle_win_e_override(bool enable);
    void toggle_system_ifeo_redirect(bool enable);
    void restore_windows_explorer_defaults();

    // Customize Mode (§3.4)
    bool is_customize_mode() const noexcept { return customize_mode_; }
    void toggle_customize_mode() noexcept { customize_mode_ = !customize_mode_; }

    // Context Menu (§1.7, §2.1, §5)
    shell::BuiltContextMenu& open_context_menu_model() noexcept { return context_menu_model_; }
    const shell::BuiltContextMenu& open_context_menu_model() const noexcept { return context_menu_model_; }
    shell::ShellContextMenuExtractor& menu_extractor() noexcept { return menu_extractor_; }
    bool is_context_menu_open() const noexcept { return context_menu_open_; }
    int context_menu_x() const noexcept { return context_menu_x_; }
    int context_menu_y() const noexcept { return context_menu_y_; }
    void open_context_menu_at(int client_x, int client_y, bool background_only);
    void close_context_menu() noexcept { context_menu_open_ = false; }
    void invoke_context_menu_entry(const shell::UnifiedMenuItem& entry, int screen_x, int screen_y);
    const UntrustedPromptState& untrusted_prompt() const noexcept { return untrusted_prompt_; }
    void confirm_untrusted_command(bool trust_permanently);

    // Command Palette, Overlays & Live Performance Metrics (§2.5)
    ActiveOverlay active_overlay() const noexcept { return overlay_; }
    void set_overlay(ActiveOverlay ov);
    PerfMetricsState& perf_metrics() noexcept { return perf_metrics_; }
    const PerfMetricsState& perf_metrics() const noexcept { return perf_metrics_; }
    void refresh_perf_metrics();

    std::string& palette_query() noexcept { return palette_query_; }
    const std::vector<core::ScoredCommand>& palette_results() const noexcept { return palette_results_; }
    size_t palette_selected() const noexcept { return palette_selected_; }
    void set_palette_selected(size_t idx) noexcept { palette_selected_ = idx; }
    void update_palette_results();
    void execute_command_by_id(std::string_view cmd_id);

    // Status banner / feedback
    const std::string& status_message() const noexcept { return status_message_; }
    void set_status_message(std::string msg);
    uint64_t current_drive_free_bytes() const;

    services::PortableEnvironment& env() noexcept { return env_; }
    services::PluginHost& plugin_host() noexcept { return plugin_host_; }
    shell::ThumbnailCache& thumbnails() noexcept { return thumbnails_; }

    void persist_session();

private:
    services::PortableEnvironment& env_;
    void* hwnd_ = nullptr;
    std::function<void()> repaint_cb_;
    std::function<void()> light_repaint_cb_;

    shell::Win32ShellFileOperation shell_ops_;
    core::FileOperationCoordinator coordinator_;
    shell::ShellContextMenuExtractor menu_extractor_;
    shell::ThumbnailCache thumbnails_;
    services::PluginHost plugin_host_;
    shell::DirectoryWatcher watcher_;

    std::vector<TabState> tabs_;
    std::vector<core::SavedTabSpec> closed_tabs_; // §4.1 Ctrl+Shift+T stack
    size_t active_tab_ = 0;
    bool dual_pane_ = false;
    bool sync_dual_nav_ = false;
    bool right_pane_focused_ = false;
    TabState secondary_pane_;

    std::vector<shell::DriveInfo> drives_;
    std::vector<shell::QuickLink> quick_links_;
    std::vector<SidebarGroup> sidebar_groups_;

    bool address_edit_mode_ = false;
    std::string address_buffer_;
    std::vector<std::string> autocomplete_items_;

    core::PreviewData preview_;

    bool context_menu_open_ = false;
    int context_menu_x_ = 0;
    int context_menu_y_ = 0;
    core::MenuTargetContext last_menu_ctx_;
    shell::BuiltContextMenu context_menu_model_;

    ActiveOverlay overlay_ = ActiveOverlay::None;
    PreviewInteractionState preview_interaction_;
    /// §10 (v0.0.7): inline title edit state for the Custom Sidebar Groups panel.
    std::string custom_group_edit_id_;
    std::string custom_group_edit_buffer_;
    std::vector<std::string> pending_permanent_delete_;
    FileOpDialogState file_op_dialog_;
    UntrustedPromptState untrusted_prompt_;
    DuplicateUiState duplicate_ui_;
    ChecksumUiState checksum_ui_;
    PerfMetricsState perf_metrics_;
    DropIndicatorState drop_indicator_;
    MultiRenameState multi_rename_;
    std::string preview_target_path_;
    SettingsUiState settings_ui_;
    ThemeEditorUiState theme_editor_ui_;
    void theme_editor_sync_token_buffers_(const core::RgbaColor& c);
    UpdateUiState update_ui_;
    bool customize_mode_ = false;
    core::remote::RemoteVirtualFs remote_vfs_;
    core::integration::ExplorerReplacementManager integration_mgr_;
    std::string palette_query_;
    std::vector<core::ScoredCommand> palette_results_;
    size_t palette_selected_ = 0;

    std::atomic<bool> search_cancel_{false};
    std::thread search_thread_;
    std::mutex search_mutex_;

    std::atomic<uint64_t> folder_size_gen_{0};
    std::atomic<bool> shutting_down_{false};
    std::mutex pending_sizes_mutex_;
    std::unordered_map<std::string, core::FolderSizeSnapshot> pending_folder_sizes_;

    std::string status_message_ = "Ready";

    void load_pane_directory(TabState& pane);
    core::ConflictResolution active_conflict_policy() const noexcept;
    core::MenuTargetContext build_menu_context(bool force_background) const;
    std::vector<core::CommandItem> collect_all_commands() const;
};

} // namespace expstrap::vm
