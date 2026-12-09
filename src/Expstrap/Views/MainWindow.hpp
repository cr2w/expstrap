#pragma once
/// @file MainWindow.hpp
/// @brief Hardware-accelerated Direct2D + DirectWrite Win32 explorer window (`expstrap v0.0.2-alpha`):
///        - Custom borderless DWM chrome (`WM_NCCALCSIZE`, `WM_NCHITTEST` + `HTMAXBUTTON` Win11 Snap Layouts,
///          `DwmExtendFrameIntoClientArea`, rounded corners, Mica/Acrylic, XP Luna/Win98/Aero/macOS caption buttons)
///        - Customizable Toolbar (`settings.toolbar_buttons`) + **Customize Mode** clickable zone overlay
///        - Collapsible Sidebar (`Pinned` above real `SHGetKnownFolderPath` `Quick Access`, Drive usage rings/bars, MTP/SFTP)
///        - Virtualized File View (Details, List, Grid, Tiles) with real BGRA icons, 2x2 folder composites
///        - Cascading Arbitrary-Depth Context Menu (150 ms hover intent, click, Right/Left Arrow, async spinner)
///        - Floating Movable **Quick View** Popup (Video scrub/motion, Image zoom/pan, Audio waveform, `.lrc`/Text)
///        - Full 12-Section Searchable Settings Window (`Ctrl+,`), Multi-Rename Dialog (`Ctrl+Shift+R`), Live Theme Editor,
///          and Tray `WH_KEYBOARD_LL` `Win+E` Interceptor

#include "../ViewModels/ExplorerState.hpp"
#include "../Shell/MediaPlayback.hpp"

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "../Shell/FileDrop.hpp"

#if defined(_WIN32)
  #include <windows.h>
  #include <d2d1.h>
  #include <dwrite.h>
  #include <shellapi.h>
#endif

namespace expstrap::views {

struct HitZone {
    enum class Kind {
        None,
        ChromeMinimize,
        ChromeMaximize,
        ChromeClose,
        TabSelect,
        TabClose,
        NewTabBtn,
        NavBack,
        NavForward,
        NavUp,
        NavRefresh,
        NavHome,
        ToolbarCustomCmd,
        BreadcrumbSegment,
        AddressBarField,
        AutocompleteItem,
        SearchField,
        ViewMenuBtn,
        ViewMenuOption,
        DualPaneButton,
        SettingsButton,
        SidebarGroupToggle,
        SidebarNode,
        HomeCard,
        HomeOpenFolderBtn,
        HomeCustomizeBtn,
        CustomGroupManage,
        CustomGroupVis,
        CustomGroupTitleEdit,
        CustomGroupIconCycle,
        CustomGroupUp,
        CustomGroupDown,
        CustomGroupDelete,
        CustomGroupAdd,
        CustomGroupAddFolder,
        CustomGroupRemovePath,
        HomeCustomizeToggle,
        HomeCustomizeUp,
        HomeCustomizeDown,
        HomeCustomizeReset,
        ColumnHeader,
        FileRow,
        ContextMenuItem,
        PaletteRow,
        SetupThemeChip,
        SetupStartFolderChip,
        SetupShellToggle,
        SetupIntegrationToggle,
        SetupFinishBtn,
        SettingsSectionTab,
        SettingsSearchField,
        SettingsToggleControl,
        SettingsCycleControl,
        SettingsResetControl,
        SettingsActionBtn,
        MultiRenameField,
        MultiRenameToggle,
        MultiRenameApply,
        PreviewZoomIn,
        PreviewZoomOut,
        PreviewScrubBar,
        PreviewOpenExternal,
        PreviewMuteToggle,
        PreviewVolDown,
        PreviewVolUp,
        PreviewPaneClose,
        SettingsDropdownOption,
        SidebarGroupToggleVis,
        SidebarGroupMoveUp,
        SidebarGroupMoveDown,
        HomeTileRemove,
        HomeTilePin,
        FileOpErrorRetry,
        FileOpErrorRetryAdmin,
        FileOpErrorClose,
        UntrustedRunOnce,
        UntrustedTrust,
        UntrustedCancel,
        ConfirmDeleteYes,
        ConfirmDeleteNo,
        GenericOverlayClose,
        ThemeEditorOpenBtn,
        SizesToggleBtn,
        FilterDropdownBtn,
        FilterDropdownOption,
        PanelToggleBtn,
        CustomizeZoneTarget,
        EditorActionBtn,
        OverlayCloseBtn,
        UpdateToast,
        UpdateToastDismiss,
        PreviewPlayPause,
        ThemePickerSV,
        ThemePickerHue,
        OpenArchiveBtn,
        SortMenuBtn,
        SortMenuOption,
        ColumnToggleOption,
        FolderSizesMenuOption,
        ScrollThumb,
        ScrollTrackBtn
    };

    Kind kind = Kind::None;
    float x = 0, y = 0, w = 0, h = 0;
    size_t index = 0;
    std::string payload;
    bool right_pane = false;
    int menu_depth = 0;

    bool contains(float px, float py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

// §21: short-lived press state for global button press feedback (cleared on button-up / after 180 ms)
struct PressFeedbackState {
    HitZone zone{};
    std::chrono::steady_clock::time_point start{};   // §21 (v0.0.6): drives the fading fill-flash animation
    bool active = false;
};

class MainWindow {
public:
    explicit MainWindow(vm::MainViewModel& view_model);
    ~MainWindow();

    bool create_and_show(int cmd_show, double* cold_start_ms_out = nullptr);
    int run_message_loop();

private:
    vm::MainViewModel& vm_;
    std::vector<HitZone> hit_zones_;
    /// Index into hit_zones_ where the active modal overlay's zones begin (render_active_overlay pushes
    /// last). When a modal overlay is up, clicks/wheels may only dispatch to zones at/after this index.
    size_t overlay_zone_base_ = 0;
    /// Index of the folder row under an external OLE drag (kNoExternalDropRow when none). Drives the
    /// drop-target highlight + routes drops onto that folder instead of the current directory.
    static constexpr size_t kNoExternalDropRow = static_cast<size_t>(-1);
    size_t external_drop_row_ = kNoExternalDropRow;
    size_t row_index_under(float x, float y) const;
    void reset_drop_indicator();
    PressFeedbackState press_feedback_{};

    float mouse_x_ = -1.0f;
    float mouse_y_ = -1.0f;
#if defined(_WIN32)
    D2D1_RECT_F preview_pane_rect_{};   // §17 (v0.0.7): stored by render_preview_pane for wheel hit-testing
    // §7 (v0.0.7): Theme Editor picker rects (stored by render for WM_MOUSEMOVE hit-testing while dragging)
    D2D1_RECT_F te_sv_rect_{};
    D2D1_RECT_F te_hue_rect_{};
    D2D1_RECT_F te_token_list_rect_{};   // Advanced token list (mouse wheel scrolls it)
    const core::ThemeDefinition& ui_theme() const;  // live overlay draft while Theme Editor is open (app chrome repaints)
    std::unordered_map<std::string, void*> theme_font_cache_;  // theme-id -> IDWriteTextFormat* (own font for gallery cards)
    void release_theme_font_cache();
#endif
    bool window_active_ = true;
    bool search_focused_ = false;
    bool search_backspace_latch_ = false;  // §5 (v0.0.6): stay true after any search activity — Backspace deletes text, never ascends folders
    std::string search_input_;

    // Caption button rects for Win11 `HTMAXBUTTON` Snap Layouts flyout & hover glow
    float cap_min_x_ = 0.0f, cap_max_x_ = 0.0f, cap_close_x_ = 0.0f, cap_btn_w_ = 46.0f, cap_bar_h_ = 38.0f;

    // Cascading submenu path (`open_submenu_indices_[depth]` = child index opened at `depth`) + 150 ms hover intent
    std::vector<size_t> open_submenu_path_;
    int pending_hover_depth_ = -1;
    size_t pending_hover_idx_ = 0;
    std::chrono::steady_clock::time_point hover_enter_time_{};

    // Quick View media playback (MCI child window; §2.5 real audio/video playback, 0.0.5)
    shell::MediaPlayback quickview_media_;
    std::string panel_media_path_; // file currently loaded in the MCI engine for the right panel transport
    std::string media_open_attempted_for_;
    bool media_open_failed_ = false;

    // File drag-out gesture (left-button drag from a selected file row; §24)
    bool filter_dropdown_open_ = false;
    bool sort_menu_open_ = false;
    // §12 (v0.0.6): grabbable scrollbar state
    bool scrollbar_drag_ = false;
    size_t scrollbar_drag_pane_ = 0;   // 0 = primary tab (left), 1 = secondary pane (right)
    float scrollbar_grab_off_ = 0.0f;
    struct ScrollMetrics { float list_y = 0.0f, list_h = 0.0f, total_h = 0.0f, thumb_h = 0.0f, max_scroll = 0.0f, thumb_x = 0.0f; };
    ScrollMetrics scroll_metrics_[2]{};
    // §2 (v0.0.6): inline rename editor geometry (for click-to-caret positioning)
    struct RenameCellRect { float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f; };
    RenameCellRect rename_cell_rect_{};
    struct QVTextStage { float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f; };
    QVTextStage qv_text_stage_{};
    bool qv_text_selecting_ = false;
    struct SortBtnRect { float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f; };
    SortBtnRect sort_btn_rect_{};
    bool view_dropdown_open_ = false;
    struct ViewBtnRect { float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f; };
    ViewBtnRect view_btn_rect_{};

    bool file_drag_maybe_ = false;
#if defined(_WIN32)
    POINT file_drag_start_{};
#else
    struct { long x = 0, y = 0; } file_drag_start_{};
#endif
    size_t file_drag_index_ = static_cast<size_t>(-1);

    // OLE drop target for files dropped onto the window (§25: copy into the folder on screen)
    shell::DropTarget* drop_target_ = nullptr; // §25 drop target (registered on this window's OLE thread)

    // Window title path cache (settings show_full_path_in_title)
    std::string last_title_path_;

    // Context menu editor draft fields
    std::string draft_menu_label_ = "Open in PowerShell";
    std::string draft_menu_cmd_   = "powershell.exe";
    std::string draft_menu_args_  = "-NoExit -Command \"Set-Location '{dir}'\"";

#if defined(_WIN32)
    HWND hwnd_ = nullptr;
    NOTIFYICONDATAW tray_nid_{};
    bool tray_icon_added_ = false;
    ID2D1Factory* d2d_factory_ = nullptr;
    IDWriteFactory* dwrite_factory_ = nullptr;
    ID2D1HwndRenderTarget* rt_ = nullptr;
    IDWriteTextFormat* fmt_body_ = nullptr;
    IDWriteTextFormat* fmt_bold_ = nullptr;
    IDWriteTextFormat* fmt_small_ = nullptr;
    IDWriteTextFormat* fmt_title_ = nullptr;
    IDWriteTextFormat* fmt_mono_ = nullptr;
    std::string cached_font_key_;

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_message(UINT msg, WPARAM wp, LPARAM lp);
    LRESULT hit_test_custom_chrome(POINT screen_pt) const;
    /// UI density multiplier from settings (appearance.density): compact 0.82 / cozy 1.0 / spacious 1.18.
    float density_scale() const;

    bool ensure_device_resources();
    void discard_device_resources();
    void rebuild_text_formats();
    void apply_dwm_frame_theme();
    void update_tray_and_win_e_hook();
    void draw_bgra_bitmap(const shell::RgbaIconBitmap& bmp, const D2D1_RECT_F& dst_rect, float opacity = 1.0f);
    void draw_vector_icon(ID2D1SolidColorBrush* br, std::string_view icon_id, float cx, float cy, float size, const core::RgbaColor& col);

    void render_frame();
    void render_tab_bar(float width, float y, float h);
    void render_caption_buttons(ID2D1SolidColorBrush* br, float width, float y, float h);
    void render_nav_toolbar(float width, float y, float h);
    void render_sidebar(float x, float y, float w, float h);
    void render_home_view(float x, float y, float w, float h);
    void render_pane(vm::TabState& pane, bool is_right_pane, float x, float y, float w, float h);
    void render_preview_pane(float x, float y, float w, float h);
    std::optional<size_t> qv_text_hit_at(float mx, float my);         // §17 (v0.0.6): text position under the cursor in the Quick View text preview
    core::RgbaColor file_icon_tint(const core::RgbaColor& fallback) const;  // §8 (v0.0.6): icon recolor (theme-derived or custom hex), honouring the on/off toggle
    size_t pinned_sidebar_group_index() const;               // §18 (v0.0.6): index of the "pinned" sidebar group (SIZE_MAX when absent)
    bool sidebar_pin_drop_at(float cx, float cy) const; // §18: is (cx,cy) over the Pinned sidebar header/rows?
    void dwell_navigate_tick();                  // §5 (v0.0.6): auto-enter a folder row while dragging over it
    int dwell_row_ = -1;                              // file-list row dwelled over during an OLE drag
    std::chrono::steady_clock::time_point dwell_since_{};
    bool dwell_fired_ = false;
    void render_status_bar(float width, float y, float h);
    void render_context_menu(float win_w, float win_h);
    void render_active_overlay(float win_w, float win_h);
    void render_settings_window(ID2D1SolidColorBrush* br, float win_w, float win_h);
    void render_multi_rename_dialog(ID2D1SolidColorBrush* br, float win_w, float win_h);
    void render_customize_overlay(float win_w, float win_h);
    void sync_panel_media(const D2D1_RECT_F& stage);
    void close_panel_media();
    float measure_text_width(IDWriteTextFormat* fmt, std::string_view utf8);
    void update_window_title();
    void render_view_dropdown(float win_w, float win_h);
    void render_filter_dropdown(float win_w, float win_h);
    void render_sort_menu(float win_w, float win_h);

    void on_left_click(float px, float py, bool double_click, bool ctrl, bool shift);
    void apply_picker_drag(float px, float py);   // §7 (v0.0.7): Theme Editor SV square / hue strip dragging
    IDWriteTextFormat* theme_font_for(const core::ThemeDefinition& t);   // §9 (v0.0.7): per-theme gallery card font (cached)
    void on_middle_click(float px, float py);
    void on_right_click(float px, float py);
    void on_key_down(WPARAM vk, bool ctrl, bool shift, bool alt);
    void on_char_input(wchar_t ch);
#endif
};

} // namespace expstrap::views
