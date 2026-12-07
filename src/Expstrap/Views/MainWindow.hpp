#pragma once
/// @file MainWindow.hpp
/// @brief Hardware-accelerated Direct2D + DirectWrite Win32 explorer window implementing:
///        - Tab bar (new, close, duplicate, drag-reorder, macOS traffic-light option)
///        - Navigation toolbar + hybrid Breadcrumb / Editable Address Bar + Search box + Theme quick button
///        - Collapsible Left Sidebar tree with drive free-space meters
///        - Home Page with Quick Access, Drives, Pinned Favorites, Recent Folders, and non-blocking First-Run Setup Overlay
///        - Virtualized File View (Details, List, Grid, Tiles) with box-select, inline F2 rename, dual-pane F3 split
///        - Live Preview Pane (Image WIC bitmap, Text, Audio/Video, Folder summary, Plugin Markdown)
///        - Custom themed two-layer Context Menu (<30 ms)
///        - Command Palette (Ctrl+K / Ctrl+Shift+P), Context Menu GUI Editor, Theme GUI Editor, and Properties Dialog

#include "../ViewModels/ExplorerState.hpp"

#include <functional>
#include <string>
#include <vector>

#if defined(_WIN32)
  #include <windows.h>
  #include <d2d1.h>
  #include <dwrite.h>
#endif

namespace expstrap::views {

struct HitZone {
    enum class Kind {
        None,
        TabSelect,
        TabClose,
        NewTabBtn,
        NavBack,
        NavForward,
        NavUp,
        NavRefresh,
        NavHome,
        BreadcrumbSegment,
        AddressBarField,
        AutocompleteItem,
        SearchField,
        ViewModeCycle,
        ThemeButton,
        DualPaneButton,
        SidebarGroupToggle,
        SidebarNode,
        HomeCard,
        HomeOpenFolderBtn,
        ColumnHeader,
        FileRow,
        ContextMenuItem,
        PaletteRow,
        SetupThemeChip,
        SetupStartFolderChip,
        SetupShellToggle,
        SetupFinishBtn,
        EditorActionBtn,
        OverlayCloseBtn
    };

    Kind kind = Kind::None;
    float x = 0, y = 0, w = 0, h = 0;
    size_t index = 0;
    std::string payload;
    bool right_pane = false;

    bool contains(float px, float py) const noexcept {
        return px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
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

    float mouse_x_ = -1.0f;
    float mouse_y_ = -1.0f;
    bool search_focused_ = false;
    std::string search_input_;

    // Box selection state
    bool box_selecting_ = false;
    float box_start_x_ = 0.0f;
    float box_start_y_ = 0.0f;

    // Context menu editor draft fields
    std::string draft_menu_label_ = "Open in PowerShell";
    std::string draft_menu_cmd_   = "powershell.exe";
    std::string draft_menu_args_  = "-NoExit -Command \"Set-Location '{dir}'\"";
    int active_editor_field_      = 0;

#if defined(_WIN32)
    HWND hwnd_ = nullptr;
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

    bool ensure_device_resources();
    void discard_device_resources();
    void rebuild_text_formats();
    void apply_dwm_frame_theme();

    void render_frame();
    void render_tab_bar(float width, float y, float h);
    void render_nav_toolbar(float width, float y, float h);
    void render_sidebar(float x, float y, float w, float h);
    void render_home_view(float x, float y, float w, float h);
    void render_pane(vm::TabState& pane, bool is_right_pane, float x, float y, float w, float h);
    void render_preview_pane(float x, float y, float w, float h);
    void render_status_bar(float width, float y, float h);
    void render_context_menu(float win_w, float win_h);
    void render_active_overlay(float win_w, float win_h);

    void on_left_click(float px, float py, bool double_click, bool ctrl, bool shift);
    void on_right_click(float px, float py);
    void on_key_down(WPARAM vk, bool ctrl, bool shift, bool alt);
    void on_char_input(wchar_t ch);
#endif
};

} // namespace expstrap::views
