#pragma once
/// @file ExplorerState.hpp
/// @brief ViewModels for Tabs, Panes, Sidebar Tree, Home Page, Search, Preview, Command Palette,
///        First-Run Setup Overlay, Context Menu Editor, Theme Editor, and Properties Dialog.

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
#include "Expstrap/Core/SettingsCatalog.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

namespace expstrap::vm {

struct TabState {
    std::string title = "Home";
    std::string current_path = "shell:Home";
    std::vector<std::string> back_stack;
    std::vector<std::string> forward_stack;
    std::vector<core::FileEntry> items;
    std::unordered_set<size_t> selected_indices;
    size_t anchor_index = 0;
    size_t focused_index = 0;

    core::ViewMode view_mode = core::ViewMode::Details;
    core::SortSpec sort_spec{};
    std::vector<core::ColumnState> columns = core::ColumnState::default_columns();
    float scroll_y = 0.0f;

    bool in_search_mode = false;
    std::string search_query_text;
    double last_enum_ms = 0.0;

    // Inline F2 rename state
    bool is_renaming = false;
    size_t rename_index = 0;
    std::string rename_buffer;

    bool is_home() const noexcept { return current_path.empty() || current_path == "shell:Home"; }
};

struct SidebarGroup {
    std::string id;
    std::string title;
    bool collapsed = false;
    struct Node {
        std::string label;
        std::string icon;
        std::string target_path;
        double used_ratio = -1.0; // >=0 for drive free-space meter
        std::string subtext;
    };
    std::vector<Node> nodes;
};

enum class ActiveOverlay {
    None,
    FirstRunSetup,
    CommandPalette,
    SettingsWindow,
    MultiRenameDialog,
    QuickViewPopup,
    CustomizeModeOverlay,
    ThemeEditor,
    ContextMenuEditor,
    PropertiesDialog,
    ProgressDialog
};

struct QuickViewState {
    bool open = false;
    std::string target_path;
    core::PreviewData data;
    float pos_x = 240.0f;
    float pos_y = 110.0f;
    float width = 540.0f;
    float height = 420.0f;
    float image_zoom = 1.0f;
    float image_pan_x = 0.0f;
    float image_pan_y = 0.0f;
    float video_scrub_ratio = 0.0f;
    bool video_playing = true;
    int text_scroll_line = 0;
};

struct MultiRenameState {
    core::rename::MultiRenameSpec spec;
    std::vector<core::rename::MultiRenamePreviewRow> plan;
    std::string regex_error;
    int active_field = 0; // 0=find_pattern, 1=replace_template
};

struct SettingsUiState {
    size_t section_index = 0; // index into SettingsCatalog::sections() (0..11)
    std::string search_query;
    bool search_focused = false;
    float scroll_y = 0.0f;
    core::integration::IntegrationStatusCard integration_status;
    std::string banner_note;
};

class MainViewModel {
public:
    explicit MainViewModel(services::PortableEnvironment& env, void* hwnd = nullptr);
    ~MainViewModel();

    void set_window_handle(void* hwnd, std::function<void()> request_repaint);
    void initialize_startup(std::string_view cli_folder = {});

    // Tabs & Navigation
    std::vector<TabState>& tabs() noexcept { return tabs_; }
    const std::vector<TabState>& tabs() const noexcept { return tabs_; }
    size_t active_tab_index() const noexcept { return active_tab_; }
    TabState& active_tab();
    const TabState& active_tab() const;

    void new_tab(std::string_view path = "shell:Home");
    void duplicate_tab(size_t index);
    void close_tab(size_t index);
    void select_tab(size_t index);
    void reorder_tab(size_t from_idx, size_t to_idx);
    void cycle_tab(bool forward = true);

    // Dual-pane support (F3)
    bool is_dual_pane() const noexcept { return dual_pane_; }
    bool is_right_pane_focused() const noexcept { return right_pane_focused_; }
    void set_right_pane_focused(bool right) noexcept { right_pane_focused_ = right; }
    void toggle_dual_pane();
    TabState& focused_pane();
    const TabState& focused_pane() const;
    TabState& right_pane() noexcept { return secondary_pane_; }
    const TabState& right_pane() const noexcept { return secondary_pane_; }

    void navigate_to(std::string_view raw_input, bool push_history = true);
    void go_back();
    void go_forward();
    void go_up();
    void go_home();
    void refresh_current();

    // Selection & item activation
    void select_single(size_t index, bool extend_shift, bool toggle_ctrl, bool defer_preview = false);
    void select_all();
    void clear_selection();
    void activate_item(size_t index, bool in_new_tab = false);
    std::vector<std::string> selected_paths() const;
    uint64_t selected_total_bytes() const;

    // Inline rename (F2)
    void begin_inline_rename();
    void commit_inline_rename();
    void cancel_inline_rename();

    // Sort & Columns
    void toggle_sort_column(std::string_view col_id);
    void toggle_column_visibility(std::string_view col_id);
    void reorder_column(size_t from_idx, size_t to_idx);

    // File Operations
    void cmd_new_folder();
    void cmd_new_file();
    void cmd_copy_selection(bool is_cut);
    void cmd_paste();
    void cmd_delete_selection(bool permanent);
    void cmd_undo();
    void cmd_redo();
    void cmd_compress_zip();
    void cmd_extract_zip();
    void cmd_copy_sha256();
    void cmd_copy_path(bool with_quotes, bool name_only = false);
    void cmd_open_properties();

    // Search
    void run_search(std::string_view query_text);
    void cancel_search();

    // Address bar state
    bool address_edit_mode() const noexcept { return address_edit_mode_; }
    void set_address_edit_mode(bool edit);
    std::string& address_buffer() noexcept { return address_buffer_; }
    const std::vector<std::string>& autocomplete_items() const noexcept { return autocomplete_items_; }
    void update_autocomplete();

    // Sidebar & Home data
    const std::vector<SidebarGroup>& sidebar_groups() const noexcept { return sidebar_groups_; }
    const std::vector<shell::DriveInfo>& drives() const noexcept { return drives_; }
    const std::vector<shell::QuickLink>& quick_links() const noexcept { return quick_links_; }
    void rebuild_sidebar();

    // Preview Pane & Middle-Click Quick View (§2.5 + User Request)
    const core::PreviewData& current_preview() const noexcept { return preview_; }
    void refresh_preview();

    QuickViewState& quick_view() noexcept { return quick_view_; }
    const QuickViewState& quick_view() const noexcept { return quick_view_; }
    void open_quick_view_for_index(size_t index, int anchor_x = -1, int anchor_y = -1);
    void open_quick_view_for_path(std::string_view file_path, int anchor_x = -1, int anchor_y = -1);
    void close_quick_view() noexcept { quick_view_.open = false; }

    // Multi-Rename Dialog (`Ctrl+Shift+R`, §3.1)
    MultiRenameState& multi_rename() noexcept { return multi_rename_; }
    const MultiRenameState& multi_rename() const noexcept { return multi_rename_; }
    void open_multi_rename();
    void rebuild_multi_rename_plan();
    void apply_multi_rename();

    // Settings Window (`Ctrl+,`, §2.2 & §2.8)
    SettingsUiState& settings_ui() noexcept { return settings_ui_; }
    const SettingsUiState& settings_ui() const noexcept { return settings_ui_; }
    void open_settings(size_t initial_section_idx = 0);
    void refresh_integration_status();
    void toggle_explorer_integration(bool enable);
    void apply_integration_setting_change(std::string_view setting_id);
    void toggle_win_e_override(bool enable);
    void toggle_system_ifeo_redirect(bool enable);
    void restore_windows_explorer_defaults();

    // Customize Mode (§3.4)
    bool is_customize_mode() const noexcept { return customize_mode_; }
    void toggle_customize_mode() noexcept { customize_mode_ = !customize_mode_; }

    // Context Menu
    const shell::BuiltContextMenu& open_context_menu_model() const noexcept { return context_menu_model_; }
    bool is_context_menu_open() const noexcept { return context_menu_open_; }
    int context_menu_x() const noexcept { return context_menu_x_; }
    int context_menu_y() const noexcept { return context_menu_y_; }
    void open_context_menu_at(int client_x, int client_y, bool background_only);
    void close_context_menu() noexcept { context_menu_open_ = false; }
    void invoke_context_menu_entry(const shell::UnifiedMenuItem& entry, int screen_x, int screen_y);

    // Command Palette & Overlays
    ActiveOverlay active_overlay() const noexcept { return overlay_; }
    void set_overlay(ActiveOverlay ov);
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

    shell::Win32ShellFileOperation shell_ops_;
    core::FileOperationCoordinator coordinator_;
    shell::ShellContextMenuExtractor menu_extractor_;
    shell::ThumbnailCache thumbnails_;
    services::PluginHost plugin_host_;
    shell::DirectoryWatcher watcher_;

    std::vector<TabState> tabs_;
    size_t active_tab_ = 0;
    bool dual_pane_ = false;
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
    QuickViewState quick_view_;
    MultiRenameState multi_rename_;
    SettingsUiState settings_ui_;
    bool customize_mode_ = false;
    core::remote::RemoteVirtualFs remote_vfs_;
    core::integration::ExplorerReplacementManager integration_mgr_;
    std::string palette_query_;
    std::vector<core::ScoredCommand> palette_results_;
    size_t palette_selected_ = 0;

    std::atomic<bool> search_cancel_{false};
    std::thread search_thread_;
    std::mutex search_mutex_;

    std::string status_message_ = "Ready";

    void load_pane_directory(TabState& pane);
    core::MenuTargetContext build_menu_context(bool force_background) const;
    std::vector<core::CommandItem> collect_all_commands() const;
};

} // namespace expstrap::vm
