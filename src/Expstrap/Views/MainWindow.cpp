#include "MainWindow.hpp"
#include "../Shell/WinUtils.hpp"
#include "../Shell/UpdateChecker.hpp"
#include "../Shell/FilePickerInterceptor.hpp"
#include "../Shell/FileDialogInjection.hpp"
#include "../Shell/FileDrop.hpp"
#include "Expstrap/Core/SettingsCatalog.hpp"
#include "Expstrap/Core/UnicodeText.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <unordered_map>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <system_error>

#if defined(_WIN32)
  #include <windowsx.h>
  #include <dwmapi.h>
  #include <shellapi.h>
  #include <shlobj.h>
#endif

namespace expstrap::views {

#if defined(_WIN32)
namespace {

constexpr UINT WM_EXPSTRAP_FS_CHANGED = WM_APP + 42;
constexpr UINT WM_EXPSTRAP_TRAY_EVENT = WM_APP + 43;
constexpr UINT WM_EXPSTRAP_LIGHT_REPAINT = WM_APP + 44;
constexpr UINT WM_EXPSTRAP_ACTIVATE_EXISTING = WM_APP + 45; // single-instance activate (from Program.cpp)
constexpr UINT_PTR TIMER_SUBMENU_HOVER = 0xE571;
constexpr UINT_PTR TIMER_PREVIEW_DEBOUNCE = 0xE572;
constexpr UINT_PTR TIMER_FS_DEBOUNCE      = 0xE573;
constexpr UINT_PTR TIMER_PANEL_MEDIA   = 0xE574;
constexpr UINT_PTR TIMER_DWELL            = 0xE575;
constexpr UINT_PTR TIMER_PRESS_FADE      = 0xE576;
constexpr int  HOTKEY_GLOBAL_SUMMON   = 0xE570;

// Optional low-level Win+E hook (ONLY installed when user explicitly enables Settings -> Integration -> Intercept Win+E!)
HHOOK g_win_e_hook = nullptr;
HWND  g_win_e_target_hwnd = nullptr;

LRESULT CALLBACK win_e_low_level_proc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN)) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        if (kb && kb->vkCode == 'E') {
            const bool win_down = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                                  ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
            const bool shift_down = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool ctrl_down  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            if (win_down && !shift_down && !ctrl_down && g_win_e_target_hwnd) {
                PostMessageW(g_win_e_target_hwnd, WM_HOTKEY, HOTKEY_GLOBAL_SUMMON, 0);
                return 1; // Swallow default explorer.exe launch cleanly!
            }
        }
    }
    return CallNextHookEx(g_win_e_hook, code, wp, lp);
}

D2D1_COLOR_F to_d2d(const core::RgbaColor& c) noexcept {
    return D2D1::ColorF(c.rf(), c.gf(), c.bf(), c.af());
}

// ---------- §7 (v0.0.7): HSV picker helpers for the Theme Editor / Adaptive Studio ----------
static core::RgbaColor pick_hsv_to_rgb(float h, float sat, float val) {
    h = std::fmod(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    sat = std::clamp(sat, 0.0f, 1.0f);
    val = std::clamp(val, 0.0f, 1.0f);
    const float c = val * sat;
    const float hp = h / 60.0f;
    const float x = c * (1.0f - std::fabs(std::fmod(hp, 2.0f) - 1.0f));
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (hp < 1.0f)      { r = c; g = x; }
    else if (hp < 2.0f) { r = x; g = c; }
    else if (hp < 3.0f) { g = c; b = x; }
    else if (hp < 4.0f) { g = x; b = c; }
    else if (hp < 5.0f) { r = x; b = c; }
    else                { r = c; b = x; }
    const float m = val - c;
    auto q = [m](float f) { return static_cast<uint8_t>(std::lround(std::clamp(f + m, 0.0f, 1.0f) * 255.0f)); };
    return core::RgbaColor{q(r), q(g), q(b), 255};
}

void draw_sv_square(ID2D1RenderTarget* rt, const D2D1_RECT_F& sq, float hue, float sat, float val) {
    // horizontal: gray -> pure hue
    const core::RgbaColor hue_pure = pick_hsv_to_rgb(hue, 1.0f, 1.0f);
    const core::RgbaColor gray{128, 128, 128, 255};
    D2D1_GRADIENT_STOP hstops[2] = {
        {0.0f, to_d2d(gray)},
        {1.0f, to_d2d(hue_pure)},
    };
    ID2D1GradientStopCollection* col = nullptr;
    ID2D1LinearGradientBrush* grad = nullptr;
    if (rt->CreateGradientStopCollection(hstops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &col) == S_OK && col) {
        if (rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({sq.left, sq.top}, {sq.right, sq.top}), col, &grad) == S_OK && grad) {
            rt->FillRectangle(sq, grad);
            grad->Release();
        }
        // vertical: transparent -> black (darkens toward v=0)
        D2D1_GRADIENT_STOP vstops[2] = {
            {0.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)},
            {1.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f)},
        };
        col->Release();
        col = nullptr;
        if (rt->CreateGradientStopCollection(vstops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &col) == S_OK && col) {
            if (rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({sq.left, sq.top}, {sq.left, sq.bottom}), col, &grad) == S_OK && grad) {
                rt->FillRectangle(sq, grad);
                grad->Release();
            }
            col->Release();
        }
    }
    // thumb
    const float tx = sq.left + sat * (sq.right - sq.left);
    const float ty = sq.top + (1.0f - val) * (sq.bottom - sq.top);
    ID2D1SolidColorBrush* ring = nullptr;
    if (rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &ring) == S_OK && ring) {
        D2D1_ELLIPSE thumb{{tx, ty}, 7.0f, 7.0f};
        rt->DrawEllipse(thumb, ring, 2.2f);
        ring->Release();
    }
    if (rt->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.65f), &ring) == S_OK && ring) {
        D2D1_ELLIPSE thumb{{tx, ty}, 4.5f, 4.5f};
        rt->DrawEllipse(thumb, ring, 1.2f);
        ring->Release();
    }
}

void draw_hue_strip(ID2D1RenderTarget* rt, const D2D1_RECT_F& strip, float hue) {
    D2D1_GRADIENT_STOP stops[7];
    const float hues[7] = {0, 60, 120, 180, 240, 300, 360};
    for (int i = 0; i < 7; ++i) stops[i] = {hues[i] / 360.0f, to_d2d(pick_hsv_to_rgb(hues[i], 1.0f, 1.0f))};
    ID2D1GradientStopCollection* col = nullptr;
    ID2D1LinearGradientBrush* grad = nullptr;
    if (rt->CreateGradientStopCollection(stops, 7, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &col) == S_OK && col) {
        if (rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({strip.left, strip.top}, {strip.right, strip.top}), col, &grad) == S_OK && grad) {
            rt->FillRectangle(strip, grad);
            grad->Release();
        }
        col->Release();
    }
    // thumb bar
    const float tx = strip.left + std::clamp(hue, 0.0f, 360.0f) / 360.0f * (strip.right - strip.left);
    ID2D1SolidColorBrush* ring = nullptr;
    if (rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &ring) == S_OK && ring) {
        const D2D1_RECT_F bar{tx - 3.0f, strip.top - 2.0f, tx + 3.0f, strip.bottom + 2.0f};
        rt->FillRectangle(bar, ring);
        ring->Release();
    }
}

void draw_rect_themed(
    ID2D1RenderTarget* rt,
    ID2D1SolidColorBrush* brush,
    const core::ThemeDefinition& theme,
    const D2D1_RECT_F& rect,
    float radius,
    const core::RgbaColor& fill_col,
    const core::RgbaColor* border_col = nullptr) {
    brush->SetColor(to_d2d(fill_col));
    if (radius > 0.5f && !theme.effects.classic_bevels) {
        const D2D1_ROUNDED_RECT rr{rect, radius, radius};
        rt->FillRoundedRectangle(rr, brush);
        if (border_col) {
            brush->SetColor(to_d2d(*border_col));
            rt->DrawRoundedRectangle(rr, brush, theme.metrics.border_width);
        }
    } else {
        rt->FillRectangle(rect, brush);
        if (theme.effects.classic_bevels && theme.colors.bevel_light.a > 0) {
            // Authentic Windows 98 / XP 3D bevel highlight + shadow
            brush->SetColor(to_d2d(theme.colors.bevel_light));
            rt->DrawLine({rect.left, rect.top}, {rect.right - 1, rect.top}, brush, 1.0f);
            rt->DrawLine({rect.left, rect.top}, {rect.left, rect.bottom - 1}, brush, 1.0f);
            brush->SetColor(to_d2d(theme.colors.bevel_shadow));
            rt->DrawLine({rect.left, rect.bottom - 1}, {rect.right, rect.bottom - 1}, brush, 1.0f);
            rt->DrawLine({rect.right - 1, rect.top}, {rect.right - 1, rect.bottom}, brush, 1.0f);
        } else if (border_col) {
            brush->SetColor(to_d2d(*border_col));
            rt->DrawRectangle(rect, brush, theme.metrics.border_width);
        }
    }
}

void draw_utf8_text(
    ID2D1RenderTarget* rt,
    IDWriteTextFormat* fmt,
    ID2D1SolidColorBrush* brush,
    const core::RgbaColor& color,
    std::string_view text,
    const D2D1_RECT_F& rect) {
    if (text.empty() || !fmt || rect.right <= rect.left) return;
    const std::wstring wide = win::utf8_to_wide(text);
    brush->SetColor(to_d2d(color));
    rt->DrawText(
        wide.c_str(),
        static_cast<UINT32>(wide.size()),
        fmt,
        rect,
        brush,
        D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

const shell::UnifiedMenuItem* resolve_submenu_parent(
    const std::vector<shell::UnifiedMenuItem>& root_items,
    const std::vector<size_t>& path,
    size_t depth) {
    const std::vector<shell::UnifiedMenuItem>* cur = &root_items;
    const shell::UnifiedMenuItem* found = nullptr;
    for (size_t d = 0; d <= depth && d < path.size(); ++d) {
        const size_t idx = path[d];
        if (idx >= cur->size()) return nullptr;
        found = &(*cur)[idx];
        cur = &found->children;
    }
    return found;
}

} // namespace
#endif

#if defined(_WIN32)
static size_t zone_index_of(const std::vector<HitZone>& zones, const std::vector<HitZone>::reverse_iterator& it) {
    return static_cast<size_t>(zones.rend() - it) - 1;
}

float MainWindow::measure_text_width(IDWriteTextFormat* fmt, std::string_view utf8) {
    if (!dwrite_factory_ || !fmt || utf8.empty()) return 0.0f;
    const std::wstring wide = win::utf8_to_wide(utf8);
    IDWriteTextLayout* layout = nullptr;
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(dwrite_factory_->CreateTextLayout(wide.c_str(), static_cast<UINT32>(wide.size()),
                                                 fmt, 4096.0f, 64.0f, &layout)) || !layout) {
        return static_cast<float>(utf8.size()) * 7.0f;
    }
    layout->GetMetrics(&metrics);
    const float w = metrics.width;
    layout->Release();
    return w;
}

void MainWindow::close_panel_media() {
#if defined(_WIN32)
    if (hwnd_) KillTimer(hwnd_, TIMER_PANEL_MEDIA);
#endif
    quickview_media_.close();
    media_open_attempted_for_.clear();
    media_open_failed_ = false;
}

const core::ThemeDefinition& MainWindow::ui_theme() const {
    // §7 (v0.0.7): while the Theme Editor overlay is open, ALL chrome renders with the draft palette,
    // so the app background, sidebar, toolbar, status bar etc. repaint live as you edit (not just the mini card).
    if (vm_.active_overlay() == vm::ActiveOverlay::ThemeEditor) {
        return vm_.theme_editor_ui().draft;
    }
    return vm_.env().active_theme();
}

void MainWindow::release_theme_font_cache() {
    for (auto& [k, v] : theme_font_cache_) {
        if (v) static_cast<IDWriteTextFormat*>(v)->Release();
    }
    theme_font_cache_.clear();
}

/// §9 (v0.0.7): per-theme "card font" — the theme gallery renders each palette's name in the theme's OWN typeface.
IDWriteTextFormat* MainWindow::theme_font_for(const core::ThemeDefinition& t) {
    const std::string key = t.id + "|" + t.font_family;
    auto it = theme_font_cache_.find(key);
    if (it != theme_font_cache_.end()) return static_cast<IDWriteTextFormat*>(it->second);
    if (!dwrite_factory_) return fmt_small_;
    const std::wstring fam = win::utf8_to_wide(t.font_family.empty() ? std::string("Segoe UI") : t.font_family);
    const float size = std::clamp(t.metrics.font_size - 2.0f, 8.5f, 15.0f);
    IDWriteTextFormat* fmt = nullptr;
    if (FAILED(dwrite_factory_->CreateTextFormat(fam.c_str(), nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                 size, L"en-us", &fmt)) || !fmt) {
        return fmt_small_;
    }
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    theme_font_cache_.emplace(key, fmt);
    return fmt;
}

void MainWindow::sync_panel_media(const D2D1_RECT_F& stage) {
    auto& qv = vm_.quick_view();
    const auto& pv = vm_.current_preview();
    const std::string target = vm_.preview_target_path();
#if defined(_WIN32)
    const bool is_video = pv.type == core::PreviewType::Video || pv.type == core::PreviewType::AudioVideo;
    const bool is_audio = pv.type == core::PreviewType::Audio;
    if (!is_video && !is_audio) { close_panel_media(); return; }
    if (is_video && !vm_.env().settings().preview_video) { close_panel_media(); return; }

    if (media_open_attempted_for_ != target) {
        close_panel_media();
        media_open_attempted_for_ = target;
        media_open_failed_ = false;
        qv.media_volume = qv.media_volume <= 0.0f ? 0.85f : qv.media_volume;
        const bool ok = quickview_media_.open(target, is_video, hwnd_,
                                              static_cast<int>(stage.left), static_cast<int>(stage.top),
                                              static_cast<int>(stage.right - stage.left),
                                              static_cast<int>(stage.bottom - stage.top));
        if (ok) {
            quickview_media_.set_volume(static_cast<int>(qv.media_volume * 1000.0f));
            quickview_media_.set_mute(qv.media_muted);
            SetTimer(hwnd_, TIMER_PANEL_MEDIA, 250, nullptr);
        } else {
            media_open_failed_ = true;
        }
    }
    quickview_media_.set_rect(static_cast<int>(stage.left), static_cast<int>(stage.top),
                              static_cast<int>(stage.right - stage.left),
                              static_cast<int>(stage.bottom - stage.top));
    const bool modal_up = vm_.is_context_menu_open() || vm_.active_overlay() != vm::ActiveOverlay::None || vm_.is_customize_mode();
    quickview_media_.set_visible(!modal_up);
#else
    (void)stage;
#endif
}

void MainWindow::update_window_title() {
#if defined(_WIN32)
    const auto& pane = vm_.focused_pane();
    const std::string path = pane.is_home() ? std::string("Home") : pane.current_path;
    if (path == last_title_path_) return;
    last_title_path_ = path;
    const std::string title = vm_.env().settings().show_full_path_in_title && !pane.is_home()
        ? (path + "  —  expstrap")
        : std::string("expstrap");
    const std::wstring wtitle = win::utf8_to_wide(title);
    if (hwnd_) SetWindowTextW(hwnd_, wtitle.c_str());
#endif
}


#endif

MainWindow::MainWindow(vm::MainViewModel& view_model) : vm_(view_model) {}

MainWindow::~MainWindow() {
#if defined(_WIN32)
    if (g_win_e_hook) {
        UnhookWindowsHookEx(g_win_e_hook);
        g_win_e_hook = nullptr;
    }
    if (tray_icon_added_) {
        Shell_NotifyIconW(NIM_DELETE, &tray_nid_);
        tray_icon_added_ = false;
    }
    discard_device_resources();
    release_theme_font_cache();   // per-theme gallery card formats hold their own DWrite refs
    if (fmt_body_) fmt_body_->Release();
    if (fmt_bold_) fmt_bold_->Release();
    if (fmt_small_) fmt_small_->Release();
    if (fmt_title_) fmt_title_->Release();
    if (fmt_mono_) fmt_mono_->Release();
    if (dwrite_factory_) dwrite_factory_->Release();
    if (d2d_factory_) d2d_factory_->Release();
#endif
}

bool MainWindow::create_and_show(int cmd_show, double* cold_start_ms_out) {
#if defined(_WIN32)
    const auto t0 = std::chrono::steady_clock::now();

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d_factory_))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(&dwrite_factory_)))) {
        return false;
    }

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc   = &MainWindow::wnd_proc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon         = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(101), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    wc.hIconSm       = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    if (!wc.hIcon)   wc.hIcon   = LoadIconW(nullptr, IDI_APPLICATION);
    if (!wc.hIconSm) wc.hIconSm = wc.hIcon;
    wc.lpszClassName = L"ExpstrapMainWindowClass";
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        wc.lpszClassName,
        L"expstrap",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1300, 800,
        nullptr, nullptr, wc.hInstance, this);
    if (!hwnd_) return false;

    vm_.set_window_handle(hwnd_, [this]() {
        if (hwnd_) PostMessageW(hwnd_, WM_EXPSTRAP_FS_CHANGED, 0, 0);
    });
    vm_.set_light_repaint_callback([this]() {
        if (hwnd_) PostMessageW(hwnd_, WM_EXPSTRAP_LIGHT_REPAINT, 0, 0);
    });

    if (vm_.env().settings().always_on_top) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    }
    if (vm_.env().settings().enable_global_hotkey) {
        RegisterHotKey(hwnd_, HOTKEY_GLOBAL_SUMMON, MOD_WIN | MOD_SHIFT | MOD_NOREPEAT, 'E');
    }

    apply_dwm_frame_theme();
    update_tray_and_win_e_hook();
    // Force frame recalculation so custom borderless chrome activates cleanly on first paint
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    ShowWindow(hwnd_, cmd_show);
    UpdateWindow(hwnd_);

    const double ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    if (cold_start_ms_out) *cold_start_ms_out = ms;
    return true;
#else
    (void)cmd_show;
    if (cold_start_ms_out) *cold_start_ms_out = 1.0;
    return false;
#endif
}

int MainWindow::run_message_loop() {
#if defined(_WIN32)
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
#else
    return 0;
#endif
}

#if defined(_WIN32)

LRESULT CALLBACK MainWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        try {
            return self->handle_message(msg, wp, lp);
        } catch (const std::exception& ex) {
            self->vm_.env().logger().log("ERROR", "WndProc", std::string("Caught UI exception: ") + ex.what());
            return 0;
        } catch (...) {
            self->vm_.env().logger().log("ERROR", "WndProc", "Caught unknown UI exception");
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void MainWindow::apply_dwm_frame_theme() {
    if (!hwnd_) return;
    const auto& th = ui_theme();
    const auto& st = vm_.env().settings();

    // 1. Dark/light frame hint (DWMWA_USE_IMMERSIVE_DARK_MODE = 20)
    const BOOL dark = th.is_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, 20, &dark, sizeof(dark));

    // 2. Extend 1 px DWM shadow frame into client area for borderless chrome (`0003-custom-chrome.md`)
    if (st.custom_window_chrome) {
        const MARGINS margins{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(hwnd_, &margins);
    }

    // 3. Windows 11 corner preference (DWMWA_WINDOW_CORNER_PREFERENCE = 33: 1=DONOTROUND, 2=ROUND)
    const DWORD corner_pref = (!st.rounded_window_corners || th.metrics.corner_radius < 1.0f) ? 1u : 2u;
    DwmSetWindowAttribute(hwnd_, 33, &corner_pref, sizeof(corner_pref));

    // 4. Optional Mica / Acrylic backdrop (DWMWA_SYSTEMBACKDROP_TYPE = 38: 1=None, 2=Mica, 3=Acrylic)
    DWORD backdrop = 1u;
    if (st.backdrop_mode == "mica") backdrop = 2u;
    else if (st.backdrop_mode == "acrylic" || th.effects.glass_blur) backdrop = 3u;
    DwmSetWindowAttribute(hwnd_, 38, &backdrop, sizeof(backdrop));
}

void MainWindow::update_tray_and_win_e_hook() {
    if (!hwnd_) return;
    const bool want_tray  = vm_.env().settings().background_tray_mode;
    const bool want_win_e = vm_.env().settings().intercept_win_e_hotkey && want_tray;
    if (want_tray && !tray_icon_added_) {
        tray_nid_ = {};
        tray_nid_.cbSize = sizeof(tray_nid_);
        tray_nid_.hWnd   = hwnd_;
        tray_nid_.uID    = 1;
        tray_nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        tray_nid_.uCallbackMessage = WM_EXPSTRAP_TRAY_EVENT;
        tray_nid_.hIcon  = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
        if (!tray_nid_.hIcon) tray_nid_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wcsncpy(tray_nid_.szTip, L"expstrap", 63);
        tray_icon_added_ = (Shell_NotifyIconW(NIM_ADD, &tray_nid_) != FALSE);
    } else if (!want_tray && tray_icon_added_) {
        Shell_NotifyIconW(NIM_DELETE, &tray_nid_);
        tray_icon_added_ = false;
    }

    if (want_win_e && !g_win_e_hook) {
        g_win_e_target_hwnd = hwnd_;
        g_win_e_hook = SetWindowsHookExW(WH_KEYBOARD_LL, &win_e_low_level_proc, GetModuleHandleW(nullptr), 0);
    } else if (!want_win_e && g_win_e_hook) {
        UnhookWindowsHookEx(g_win_e_hook);
        g_win_e_hook = nullptr;
    }
}

bool MainWindow::ensure_device_resources() {
    rebuild_text_formats();
    if (rt_) return true;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const D2D1_SIZE_U sz = D2D1::SizeU(
        static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
        static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
    props.dpiX = 96.0f;
    props.dpiY = 96.0f;
    return SUCCEEDED(d2d_factory_->CreateHwndRenderTarget(
        props,
        D2D1::HwndRenderTargetProperties(hwnd_, sz),
        &rt_));
}

void MainWindow::discard_device_resources() {
    if (rt_) {
        rt_->Release();
        rt_ = nullptr;
    }
}

void MainWindow::rebuild_text_formats() {
    const auto& th = ui_theme();
    const float scale = std::clamp(vm_.env().settings().ui_scale_percent, 75, 200) / 100.0f;
    const float fsz   = th.metrics.font_size * scale;
    const std::string key = th.font_family + "|" + th.mono_font + "|" + std::to_string(static_cast<int>(fsz * 10));
    if (key == cached_font_key_ && fmt_body_) return;
    cached_font_key_ = key;
    release_theme_font_cache();

    if (fmt_body_)  { fmt_body_->Release(); fmt_body_ = nullptr; }
    if (fmt_bold_)  { fmt_bold_->Release(); fmt_bold_ = nullptr; }
    if (fmt_small_) { fmt_small_->Release(); fmt_small_ = nullptr; }
    if (fmt_title_) { fmt_title_->Release(); fmt_title_ = nullptr; }
    if (fmt_mono_)  { fmt_mono_->Release(); fmt_mono_ = nullptr; }

    const std::wstring wfont = win::utf8_to_wide(th.font_family);
    const std::wstring wmono = win::utf8_to_wide(th.mono_font);

    auto make_fmt = [&](const std::wstring& fam, float sz, DWRITE_FONT_WEIGHT wt, IDWriteTextFormat** out, bool wrap = false) {
        dwrite_factory_->CreateTextFormat(
            fam.c_str(), nullptr, wt, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            sz, L"en-us", out);
        if (*out) {
            (*out)->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
            (*out)->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    };

    make_fmt(wfont, fsz, DWRITE_FONT_WEIGHT_NORMAL, &fmt_body_);
    make_fmt(wfont, fsz, DWRITE_FONT_WEIGHT_SEMI_BOLD, &fmt_bold_);
    make_fmt(wfont, std::max(9.5f, fsz - 1.5f), DWRITE_FONT_WEIGHT_NORMAL, &fmt_small_);
    make_fmt(wfont, fsz + 5.0f, DWRITE_FONT_WEIGHT_BOLD, &fmt_title_);
    make_fmt(wmono, th.metrics.mono_font_size * scale, DWRITE_FONT_WEIGHT_NORMAL, &fmt_mono_, true);
    apply_dwm_frame_theme();
}

void MainWindow::draw_bgra_bitmap(const shell::RgbaIconBitmap& bmp, const D2D1_RECT_F& dst_rect, float opacity) {
    if (!rt_ || bmp.width <= 0 || bmp.height <= 0 || bmp.bgra_pixels.size() < static_cast<size_t>(bmp.width * bmp.height * 4)) {
        return;
    }
    D2D1_BITMAP_PROPERTIES bprops = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ID2D1Bitmap* d2d_bmp = nullptr;
    if (SUCCEEDED(rt_->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(bmp.width), static_cast<UINT32>(bmp.height)),
            bmp.bgra_pixels.data(),
            static_cast<UINT32>(bmp.width * 4),
            &bprops,
            &d2d_bmp)) && d2d_bmp) {
        rt_->DrawBitmap(d2d_bmp, dst_rect, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        d2d_bmp->Release();
    }
}

void MainWindow::draw_vector_icon(
    ID2D1SolidColorBrush* br,
    std::string_view icon_id,
    float x,
    float y,
    float sz,
    const core::RgbaColor& col) {
    // §2.4 Visual Mandate: ZERO emoji as primary icons — crisp geometric vector strokes!
    br->SetColor(to_d2d(col));
    const float sw = 1.4f;
    if (icon_id == "folder" || icon_id == "folder-plus" || icon_id == "folder-open") {
        if (icon_id == "folder-open") {
            rt_->DrawLine({x + 1, y + sz - 3}, {x + sz - 1, y + sz - 3}, br, sw);   // tray line
            rt_->DrawLine({x + 1, y + 4}, {x + 6, y + 4}, br, sw);                  // tab
            rt_->DrawLine({x + 1, y + 4}, {x + 1, y + sz - 6}, br, sw);             // spine
            rt_->DrawLine({x + 1, y + sz - 6}, {x + 4, y + sz - 8}, br, sw);
            rt_->DrawLine({x + sz - 1, y + sz - 6}, {x + sz - 4, y + sz - 8}, br, sw);
            rt_->DrawLine({x + 5, y + 7}, {x + 9, y + 4}, br, sw);
        } else {
            rt_->DrawRectangle({x + 1, y + 4, x + sz - 1, y + sz - 2}, br, sw);
            rt_->DrawLine({x + 1, y + 4}, {x + 6, y + 4}, br, sw);
            rt_->DrawLine({x + 1, y + 2}, {x + 5, y + 2}, br, sw);
        }
    } else if (icon_id == "drive") {
        rt_->DrawRoundedRectangle({{x + 1, y + 4, x + sz - 1, y + sz - 3}, 2.0f, 2.0f}, br, sw);
        rt_->FillEllipse(D2D1::Ellipse({x + sz - 4.0f, y + sz - 6.0f}, 1.3f, 1.3f), br);
    } else if (icon_id == "pin") {
        rt_->DrawLine({x + sz * 0.5f, y + 2}, {x + sz * 0.5f, y + sz - 2}, br, sw);
        rt_->DrawLine({x + 3, y + 5}, {x + sz - 3, y + 5}, br, sw);
    } else if (icon_id == "home") {
        rt_->DrawLine({x + 2, y + 7}, {x + sz * 0.5f, y + 2}, br, sw);
        rt_->DrawLine({x + sz * 0.5f, y + 2}, {x + sz - 2, y + 7}, br, sw);
        rt_->DrawRectangle({x + 3.5f, y + 7, x + sz - 3.5f, y + sz - 2}, br, sw);
    } else if (icon_id == "nav_back") {
        const float my = y + sz * 0.5f;
        rt_->DrawLine({x + sz - 2.0f, my}, {x + 2.5f, my}, br, sw);
        rt_->DrawLine({x + 2.5f, my}, {x + 6.5f, my - 4.0f}, br, sw);
        rt_->DrawLine({x + 2.5f, my}, {x + 6.5f, my + 4.0f}, br, sw);
    } else if (icon_id == "nav_forward") {
        const float my = y + sz * 0.5f;
        rt_->DrawLine({x + 2.0f, my}, {x + sz - 2.5f, my}, br, sw);
        rt_->DrawLine({x + sz - 2.5f, my}, {x + sz - 6.5f, my - 4.0f}, br, sw);
        rt_->DrawLine({x + sz - 2.5f, my}, {x + sz - 6.5f, my + 4.0f}, br, sw);
    } else if (icon_id == "nav_up") {
        const float mx = x + sz * 0.5f;
        rt_->DrawLine({mx, y + sz - 2.0f}, {mx, y + 2.5f}, br, sw);
        rt_->DrawLine({mx, y + 2.5f}, {mx - 4.0f, y + 6.5f}, br, sw);
        rt_->DrawLine({mx, y + 2.5f}, {mx + 4.0f, y + 6.5f}, br, sw);
    } else if (icon_id == "nav_refresh") {
        rt_->DrawEllipse(D2D1::Ellipse({x + sz * 0.5f, y + sz * 0.5f}, sz * 0.34f, sz * 0.34f), br, sw);
        rt_->DrawLine({x + sz - 4.5f, y + 2.0f}, {x + sz - 1.5f, y + 4.5f}, br, sw);
    } else if (icon_id == "download") {
        const float mx = x + sz * 0.5f;
        rt_->DrawLine({mx, y + 2.0f}, {mx, y + sz - 4.0f}, br, sw);
        rt_->DrawLine({mx, y + sz - 4.0f}, {mx - 3.5f, y + sz - 7.5f}, br, sw);
        rt_->DrawLine({mx, y + sz - 4.0f}, {mx + 3.5f, y + sz - 7.5f}, br, sw);
        rt_->DrawLine({x + 2.5f, y + sz - 2.0f}, {x + sz - 2.5f, y + sz - 2.0f}, br, sw);
    } else if (icon_id == "desktop") {
        rt_->DrawRoundedRectangle({{x + 1.5f, y + 2.5f, x + sz - 1.5f, y + sz - 4.5f}, 1.5f, 1.5f}, br, sw);
        rt_->DrawLine({x + 4.5f, y + sz - 2.0f}, {x + sz - 4.5f, y + sz - 2.0f}, br, sw);
    } else if (icon_id == "image") {
        rt_->DrawRectangle({x + 1.5f, y + 2.5f, x + sz - 1.5f, y + sz - 2.5f}, br, sw);
        rt_->DrawLine({x + 3.0f, y + sz - 4.0f}, {x + sz * 0.45f, y + sz * 0.5f}, br, 1.2f);
        rt_->DrawLine({x + sz * 0.45f, y + sz * 0.5f}, {x + sz - 3.0f, y + sz - 4.0f}, br, 1.2f);
    } else if (icon_id == "music") {
        rt_->DrawLine({x + 5.0f, y + sz - 3.5f}, {x + 5.0f, y + 3.0f}, br, sw);
        rt_->DrawLine({x + 5.0f, y + 3.0f}, {x + sz - 3.0f, y + 2.0f}, br, sw);
        rt_->DrawLine({x + sz - 3.0f, y + 2.0f}, {x + sz - 3.0f, y + sz - 4.5f}, br, sw);
        rt_->FillEllipse(D2D1::Ellipse({x + 4.0f, y + sz - 3.5f}, 2.0f, 1.6f), br);
        rt_->FillEllipse(D2D1::Ellipse({x + sz - 4.0f, y + sz - 4.5f}, 2.0f, 1.6f), br);
    } else if (icon_id == "video") {
        rt_->DrawRoundedRectangle({{x + 1.5f, y + 3.0f, x + sz - 1.5f, y + sz - 3.0f}, 2.0f, 2.0f}, br, sw);
        rt_->DrawLine({x + 6.0f, y + 5.0f}, {x + sz - 4.5f, y + sz * 0.5f}, br, 1.2f);
        rt_->DrawLine({x + sz - 4.5f, y + sz * 0.5f}, {x + 6.0f, y + sz - 5.0f}, br, 1.2f);
        rt_->DrawLine({x + 6.0f, y + 5.0f}, {x + 6.0f, y + sz - 5.0f}, br, 1.2f);
    } else if (icon_id == "cloud") {
        rt_->DrawRoundedRectangle({{x + 1.5f, y + 5.0f, x + sz - 1.5f, y + sz - 2.5f}, 3.5f, 3.5f}, br, sw);
    } else if (icon_id == "network") {
        rt_->DrawEllipse(D2D1::Ellipse({x + sz * 0.5f, y + sz * 0.5f}, sz * 0.38f, sz * 0.38f), br, sw);
        rt_->DrawLine({x + 2, y + sz * 0.5f}, {x + sz - 2, y + sz * 0.5f}, br, 1.0f);
    } else if (icon_id == "trash") {
        rt_->DrawRectangle({x + 3.5f, y + 4.5f, x + sz - 3.5f, y + sz - 2}, br, sw);
        rt_->DrawLine({x + 2, y + 4.5f}, {x + sz - 2, y + 4.5f}, br, sw);
    } else if (icon_id == "play") {
        const D2D1_POINT_2F a{x + sz * 0.32f, y + sz * 0.18f}, b{x + sz * 0.32f, y + sz * 0.82f}, c{x + sz * 0.84f, y + sz * 0.50f};
        rt_->DrawLine(a, b, br, sw); rt_->DrawLine(b, c, br, sw); rt_->DrawLine(c, a, br, sw);
    } else if (icon_id == "pause") {
        const float bw = sz * 0.18f;
        rt_->FillRectangle({x + sz * 0.28f, y + sz * 0.20f, x + sz * 0.28f + bw, y + sz * 0.80f}, br);
        rt_->FillRectangle({x + sz * 0.56f, y + sz * 0.20f, x + sz * 0.56f + bw, y + sz * 0.80f}, br);
    } else if (icon_id == "volume") {
        rt_->DrawLine({x + 2.0f, y + sz * 0.40f}, {x + sz * 0.38f, y + sz * 0.40f}, br, sw);
        rt_->DrawLine({x + 2.0f, y + sz * 0.62f}, {x + sz * 0.38f, y + sz * 0.62f}, br, sw);
        rt_->DrawLine({x + sz * 0.38f, y + sz * 0.24f}, {x + sz * 0.38f, y + sz * 0.78f}, br, sw);
        rt_->DrawEllipse(D2D1::Ellipse({x + sz * 0.55f, y + sz * 0.51f}, sz * 0.14f, sz * 0.18f), br, sw);
        rt_->DrawEllipse(D2D1::Ellipse({x + sz * 0.68f, y + sz * 0.51f}, sz * 0.22f, sz * 0.30f), br, sw);
    } else if (icon_id == "mute") {
        rt_->DrawLine({x + 2.0f, y + sz * 0.40f}, {x + sz * 0.36f, y + sz * 0.40f}, br, sw);
        rt_->DrawLine({x + 2.0f, y + sz * 0.62f}, {x + sz * 0.36f, y + sz * 0.62f}, br, sw);
        rt_->DrawLine({x + sz * 0.36f, y + sz * 0.24f}, {x + sz * 0.36f, y + sz * 0.78f}, br, sw);
        rt_->DrawLine({x + sz * 0.56f, y + sz * 0.38f}, {x + sz * 0.88f, y + sz * 0.64f}, br, sw);
        rt_->DrawLine({x + sz * 0.88f, y + sz * 0.38f}, {x + sz * 0.56f, y + sz * 0.64f}, br, sw);
    } else if (icon_id == "view_details") {
        // Bullet rows with text lines = details/list hybrid (name | size | type)
        for (int i = 0; i < 3; ++i) {
            const float yy = y + sz * (0.24f + i * 0.28f);
            rt_->FillRectangle({x + sz * 0.10f, yy - 1.2f, x + sz * 0.26f, yy + 1.2f}, br);
            rt_->DrawLine({x + sz * 0.36f, yy}, {x + sz * 0.90f, yy}, br, sw);
        }
    } else if (icon_id == "view_list") {
        // Three bare text lines = compact list
        for (int i = 0; i < 3; ++i) {
            const float yy = y + sz * (0.24f + i * 0.28f);
            rt_->DrawLine({x + sz * 0.14f, yy}, {x + sz * 0.86f, yy}, br, sw);
        }
    } else if (icon_id == "view_tiles") {
        // Two wide cells stacked = tiles (big thumbnail + text row)
        rt_->DrawRectangle({x + sz * 0.10f, y + sz * 0.14f, x + sz * 0.90f, y + sz * 0.44f}, br, sw);
        rt_->DrawRectangle({x + sz * 0.10f, y + sz * 0.56f, x + sz * 0.90f, y + sz * 0.86f}, br, sw);
    } else if (icon_id == "view_grid") {
        const float c = sz * 0.16f, g = sz * 0.10f;
        rt_->DrawRectangle({x + c, y + c, x + c + sz * 0.28f, y + c + sz * 0.28f}, br, sw);
        rt_->DrawRectangle({x + sz - c - sz * 0.28f, y + c, x + sz - c, y + c + sz * 0.28f}, br, sw);
        rt_->DrawRectangle({x + c, y + sz - c - sz * 0.28f, x + c + sz * 0.28f, y + sz - c}, br, sw);
        rt_->DrawRectangle({x + sz - c - sz * 0.28f, y + sz - c - sz * 0.28f, x + sz - c, y + sz - c}, br, sw);
        (void)g;
    } else if (icon_id == "dual_pane") {
        rt_->DrawRectangle({x + 1.5f, y + 2.5f, x + sz - 1.5f, y + sz - 2.5f}, br, sw);
        rt_->DrawLine({x + sz * 0.5f, y + 2.5f}, {x + sz * 0.5f, y + sz - 2.5f}, br, sw);
    } else if (icon_id == "sort") {
        // A over Z with a descending arrow — classic sort glyph
        rt_->DrawLine({x + sz * 0.18f, y + sz * 0.22f}, {x + sz * 0.44f, y + sz * 0.22f}, br, sw);
        rt_->DrawLine({x + sz * 0.18f, y + sz * 0.22f}, {x + sz * 0.31f, y + sz * 0.46f}, br, sw);
        rt_->DrawLine({x + sz * 0.44f, y + sz * 0.22f}, {x + sz * 0.31f, y + sz * 0.46f}, br, sw);
        rt_->DrawLine({x + sz * 0.52f, y + sz * 0.46f}, {x + sz * 0.74f, y + sz * 0.46f}, br, sw);
        rt_->DrawLine({x + sz * 0.52f, y + sz * 0.60f}, {x + sz * 0.70f, y + sz * 0.60f}, br, sw);
        rt_->DrawLine({x + sz * 0.52f, y + sz * 0.74f}, {x + sz * 0.64f, y + sz * 0.74f}, br, sw);
        rt_->DrawLine({x + sz * 0.84f, y + sz * 0.18f}, {x + sz * 0.84f, y + sz * 0.80f}, br, sw);
        rt_->DrawLine({x + sz * 0.76f, y + sz * 0.70f}, {x + sz * 0.84f, y + sz * 0.80f}, br, sw);
        rt_->DrawLine({x + sz * 0.92f, y + sz * 0.70f}, {x + sz * 0.84f, y + sz * 0.80f}, br, sw);
    } else if (icon_id == "sizes") {
        // Ascending bar chart = size column emphasis
        const float bw = sz * 0.14f;
        rt_->FillRectangle({x + sz * 0.14f, y + sz * 0.62f, x + sz * 0.14f + bw, y + sz * 0.86f}, br);
        rt_->FillRectangle({x + sz * 0.40f, y + sz * 0.40f, x + sz * 0.40f + bw, y + sz * 0.86f}, br);
        rt_->FillRectangle({x + sz * 0.66f, y + sz * 0.18f, x + sz * 0.66f + bw, y + sz * 0.86f}, br);
    } else if (icon_id == "filter") {
        // Funnel: wide rim tapering to a narrow spout with a stem.
        rt_->DrawLine({x + sz * 0.12f, y + sz * 0.20f}, {x + sz * 0.88f, y + sz * 0.20f}, br, sw);
        rt_->DrawLine({x + sz * 0.12f, y + sz * 0.20f}, {x + sz * 0.42f, y + sz * 0.55f}, br, sw);
        rt_->DrawLine({x + sz * 0.88f, y + sz * 0.20f}, {x + sz * 0.58f, y + sz * 0.55f}, br, sw);
        rt_->DrawLine({x + sz * 0.42f, y + sz * 0.55f}, {x + sz * 0.42f, y + sz * 0.82f}, br, sw);
        rt_->DrawLine({x + sz * 0.58f, y + sz * 0.55f}, {x + sz * 0.58f, y + sz * 0.82f}, br, sw);
    } else if (icon_id == "panel_right") {
        rt_->DrawRectangle({x + 1.5f, y + 2.5f, x + sz - 1.5f, y + sz - 2.5f}, br, sw);
        rt_->DrawLine({x + sz * 0.66f, y + 2.5f}, {x + sz * 0.66f, y + sz - 2.5f}, br, sw);
    } else if (icon_id == "gear") {
        const D2D1_ELLIPSE c{{x + sz * 0.5f, y + sz * 0.5f}, sz * 0.20f, sz * 0.20f};
        rt_->DrawEllipse(c, br, sw);
        for (int i = 0; i < 6; ++i) {
            const float ang = 3.14159265f * i / 3.0f + 0.52359877f;
            const float dx = std::cos(ang), dy = std::sin(ang);
            rt_->DrawLine({x + sz * 0.5f + dx * sz * 0.24f, y + sz * 0.5f + dy * sz * 0.24f},
                          {x + sz * 0.5f + dx * sz * 0.40f, y + sz * 0.5f + dy * sz * 0.40f}, br, sw);
        }
    } else {
        // Crisp file page with folded corner
        rt_->DrawRectangle({x + 2.5f, y + 1.5f, x + sz - 2.5f, y + sz - 1.5f}, br, sw);
        rt_->DrawLine({x + sz - 6.0f, y + 1.5f}, {x + sz - 2.5f, y + 5.0f}, br, 1.1f);
    }
}

LRESULT MainWindow::hit_test_custom_chrome(POINT screen_pt) const {
    RECT win_rc{};
    GetWindowRect(hwnd_, &win_rc);
    const bool maximized = IsZoomed(hwnd_) != FALSE;
    const int border = maximized ? 0 : 6;

    // 1. 8-edge resize borders (Aero Snap + multi-monitor resize)
    if (!maximized) {
        const bool left   = screen_pt.x < win_rc.left + border;
        const bool right  = screen_pt.x >= win_rc.right - border;
        const bool top    = screen_pt.y < win_rc.top + border;
        const bool bottom = screen_pt.y >= win_rc.bottom - border;
        if (top && left)     return HTTOPLEFT;
        if (top && right)    return HTTOPRIGHT;
        if (bottom && left)  return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left)            return HTLEFT;
        if (right)           return HTRIGHT;
        if (top)             return HTTOP;
        if (bottom)          return HTBOTTOM;
    }

    POINT cpt = screen_pt;
    ScreenToClient(hwnd_, &cpt);
    const float px = static_cast<float>(cpt.x);
    const float py = static_cast<float>(cpt.y);

    if (py >= 0.0f && py < cap_bar_h_) {
        const auto& th = ui_theme();
        if (!th.effects.traffic_lights) {
            // Windows-style right-aligned caption buttons: returning HTMAXBUTTON triggers real Win11 Snap Layouts!
            if (px >= cap_close_x_ && px < cap_close_x_ + cap_btn_w_) return HTCLOSE;
            if (px >= cap_max_x_   && px < cap_max_x_   + cap_btn_w_) return HTMAXBUTTON;
            if (px >= cap_min_x_   && px < cap_min_x_   + cap_btn_w_) return HTMINBUTTON;
            if (px < 34.0f) return HTSYSMENU;
        }
        // Check if cursor is over an interactive tab or '+' button; if so return HTCLIENT, else HTCAPTION for native drag/dblclick!
        for (const auto& hz : hit_zones_) {
            if ((hz.kind == HitZone::Kind::TabSelect ||
                 hz.kind == HitZone::Kind::TabClose ||
                 hz.kind == HitZone::Kind::NewTabBtn ||
                 hz.kind == HitZone::Kind::ChromeClose ||
                 hz.kind == HitZone::Kind::ChromeMinimize ||
                 hz.kind == HitZone::Kind::ChromeMaximize) &&
                hz.contains(px, py)) {
                return HTCLIENT;
            }
        }
        return HTCAPTION;
    }
    return HTCLIENT;
}

LRESULT MainWindow::handle_message(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCCALCSIZE: {
            if (wp == TRUE && vm_.env().settings().custom_window_chrome) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                if (IsZoomed(hwnd_)) {
                    // Compensate maximized overhang so tabs/buttons aren't clipped off-screen!
                    HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{};
                    mi.cbSize = sizeof(mi);
                    if (GetMonitorInfoW(mon, &mi)) {
                        params->rgrc[0] = mi.rcWork;
                    }
                }
                return 0;
            }
            break;
        }
        case WM_NCHITTEST: {
            if (vm_.env().settings().custom_window_chrome) {
                POINT spt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                return hit_test_custom_chrome(spt);
            }
            break;
        }
        case WM_NCLBUTTONDOWN: {
            if (vm_.env().settings().custom_window_chrome) {
                if (wp == HTMINBUTTON) { ShowWindow(hwnd_, SW_MINIMIZE); return 0; }
                if (wp == HTMAXBUTTON) { ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE); return 0; }
                if (wp == HTCLOSE)     { PostMessageW(hwnd_, WM_CLOSE, 0, 0); return 0; }
            }
            break;
        }
        case WM_NCMOUSEMOVE: {
            POINT cpt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd_, &cpt);
            mouse_x_ = static_cast<float>(cpt.x);
            mouse_y_ = static_cast<float>(cpt.y);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_NCACTIVATE: {
            window_active_ = (wp != FALSE);
            InvalidateRect(hwnd_, nullptr, FALSE);
            if (vm_.env().settings().custom_window_chrome) return TRUE;
            break;
        }
        case WM_ACTIVATE: {
            window_active_ = (LOWORD(wp) != WA_INACTIVE);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = 680;
            mmi->ptMinTrackSize.y = 440;
            return 0;
        }
        case WM_SIZE: {
            if (rt_) {
                rt_->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            render_frame();
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            mouse_x_ = static_cast<float>(GET_X_LPARAM(lp));
            mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp));
            // §12 (v0.0.6): live scrollbar thumb drag
            if (scrollbar_drag_) {
                const size_t pi = scrollbar_drag_pane_;
                const auto& m = scroll_metrics_[pi];
                auto& spane = (pi == 1) ? vm_.right_pane() : vm_.active_tab();
                const float span = std::max(1.0f, m.list_h - m.thumb_h);
                const float t = std::clamp((mouse_y_ - m.list_y - scrollbar_grab_off_) / span, 0.0f, 1.0f);
                spane.scroll_y = t * std::max(0.0f, m.max_scroll);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            // §7 (v0.0.7): Theme Editor / Adaptive Studio picker drag (SV square + hue strip)
            {
                auto& te_state = vm_.theme_editor_ui();
                if (te_state.picker_drag_sv || te_state.picker_drag_hue) {
                    apply_picker_drag(mouse_x_, mouse_y_);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    return 0;
                }
            }
            // §24: initiate OLE drag-out when the user drags a selected file row
            if (file_drag_maybe_ && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) {
                const float dx = mouse_x_ - static_cast<float>(file_drag_start_.x);
                const float dy = mouse_y_ - static_cast<float>(file_drag_start_.y);
                if (dx * dx + dy * dy > 36.0f) {
                    file_drag_maybe_ = false;
                    std::vector<std::string> drag_paths;
                    const auto& sel = vm_.selected_paths();
                    if (!sel.empty()) drag_paths = sel;
                    else {
                        const auto& pane_now = vm_.focused_pane();
                        if (file_drag_index_ < pane_now.items.size()) drag_paths.push_back(pane_now.items[file_drag_index_].full_path);
                    }
                    if (!drag_paths.empty()) {
                        shell::Win32ShellFileOperation::begin_shell_drag_drop(drag_paths);
                    }
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    return 0;
                }
            } else if (file_drag_maybe_) {
                file_drag_maybe_ = false;
            }
            if (qv_text_selecting_ && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) {
                if (auto hit = qv_text_hit_at(mouse_x_, mouse_y_)) {
                    vm_.quick_view().text_sel_cursor = *hit;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    return 0;
                }
            } else {
                qv_text_selecting_ = false;
            }
            // Submenu ~150 ms hover intent detection (§2.6)
            if (vm_.is_context_menu_open()) {
                for (auto it = hit_zones_.rbegin(); it != hit_zones_.rend(); ++it) {
                    if (it->kind == HitZone::Kind::ContextMenuItem && it->contains(mouse_x_, mouse_y_)) {
                        if (pending_hover_depth_ != it->menu_depth || pending_hover_idx_ != it->index) {
                            pending_hover_depth_ = it->menu_depth;
                            pending_hover_idx_   = it->index;
                            hover_enter_time_    = std::chrono::steady_clock::now();
                            SetTimer(hwnd_, TIMER_SUBMENU_HOVER, 150, nullptr);
                            // §7 (v0.0.6): lazily expand native shell submenus (7-Zip, Send To, …) NOW so
                            // the branch can open after the hover intent elapses (or on click).
                            const size_t d = static_cast<size_t>(it->menu_depth);
                            std::vector<size_t> path(open_submenu_path_.begin(),
                                                    open_submenu_path_.begin() + std::min(d, open_submenu_path_.size()));
                            path.push_back(it->index);
                            vm_.expand_context_menu_submenu(path);
                        }
                        break;
                    }
                }
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_TIMER: {
            if (wp == TIMER_PANEL_MEDIA) {
                if (quickview_media_.is_open()) {
                    const uint64_t len = quickview_media_.duration_ms();
                    const uint64_t pos = quickview_media_.position_ms();
                    if (quickview_media_.at_end()) {
                        quickview_media_.pause();
                        vm_.quick_view().video_scrub_ratio = 1.0f;
                    } else if (len > 0) {
                        vm_.quick_view().video_scrub_ratio = std::clamp(static_cast<float>(pos) / static_cast<float>(len), 0.0f, 1.0f);
                    }
                    InvalidateRect(hwnd_, nullptr, FALSE);
                } else {
                    KillTimer(hwnd_, TIMER_PANEL_MEDIA);
                }
                return 0;
            }
            if (wp == TIMER_FS_DEBOUNCE) {
                KillTimer(hwnd_, TIMER_FS_DEBOUNCE);
                vm_.refresh_current();
                vm_.apply_pending_folder_sizes();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (wp == TIMER_PREVIEW_DEBOUNCE) {
                KillTimer(hwnd_, TIMER_PREVIEW_DEBOUNCE);
                vm_.refresh_preview();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (wp == TIMER_DWELL) {
                dwell_navigate_tick();
                return 0;
            }
            if (wp == TIMER_PRESS_FADE) {
                const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - press_feedback_.start).count();
                if (!press_feedback_.active || t >= 0.30) {
                    press_feedback_.active = false;
                    KillTimer(hwnd_, TIMER_PRESS_FADE);
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (wp == TIMER_SUBMENU_HOVER) {
                KillTimer(hwnd_, TIMER_SUBMENU_HOVER);
                if (vm_.is_context_menu_open() && pending_hover_depth_ >= 0) {
                    const size_t d = static_cast<size_t>(pending_hover_depth_);
                    if (open_submenu_path_.size() > d) open_submenu_path_.resize(d);
                    // Check if hovered item at depth `d` has children
                    const auto* list_ptr = &vm_.open_context_menu_model().items;
                    if (d > 0) {
                        const auto* par = resolve_submenu_parent(*list_ptr, open_submenu_path_, d - 1);
                        list_ptr = par ? &par->children : nullptr;
                    }
                    if (list_ptr && pending_hover_idx_ < list_ptr->size() &&
                        !(*list_ptr)[pending_hover_idx_].children.empty()) {
                        open_submenu_path_.push_back(pending_hover_idx_);
                    }
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            qv_text_selecting_ = false;
            file_drag_maybe_ = false;
            scrollbar_drag_ = false;   // §12: release the scrollbar thumb
            vm_.theme_editor_ui().picker_drag_sv = false;   // §7 (v0.0.7): release the picker drag
            vm_.theme_editor_ui().picker_drag_hue = false;
            press_feedback_.active = false;   // §21: release the global press highlight
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const short delta = GET_WHEEL_DELTA_WPARAM(wp);
            // §17 (v0.0.7): the wheel drives the right-hand Info/Preview panel when the cursor is over it.
            if (vm_.env().settings().show_preview_pane && vm_.active_overlay() == vm::ActiveOverlay::None
                && mouse_x_ >= preview_pane_rect_.left && mouse_x_ <= preview_pane_rect_.right
                && mouse_y_ >= preview_pane_rect_.top && mouse_y_ <= preview_pane_rect_.bottom) {
                auto& qv = vm_.quick_view();
                const auto& pv = vm_.current_preview();
                if (pv.type == core::PreviewType::Image && vm_.env().settings().preview_images) {
                    qv.image_zoom = std::clamp(qv.image_zoom + (delta > 0 ? 0.15f : -0.15f), 0.25f, 5.0f);
                } else if (pv.type == core::PreviewType::Text && !pv.text_lines.empty()) {
                    const size_t max_line = pv.text_lines.size() - 1;
                    qv.text_scroll_line = std::clamp(qv.text_scroll_line + (delta > 0 ? -3 : 3), 0, static_cast<int>(max_line));
                } else if (pv.type == core::PreviewType::LyricsLrc && !pv.lrc_lines.empty()) {
                    const size_t max_line = pv.lrc_lines.size() - 1;
                    qv.text_scroll_line = std::clamp(qv.text_scroll_line + (delta > 0 ? -3 : 3), 0, static_cast<int>(max_line));
                } else if (pv.type == core::PreviewType::Folder && !pv.archive_entries.empty()) {
                    const size_t max_line = pv.archive_entries.size() - 1;
                    qv.text_scroll_line = std::clamp(qv.text_scroll_line + (delta > 0 ? -2 : 2), 0, static_cast<int>(max_line));
                } else if (pv.type == core::PreviewType::Archive && !pv.archive_entries.empty()) {
                    const size_t max_line = pv.archive_entries.size() - 1;
                    qv.text_scroll_line = std::clamp(qv.text_scroll_line + (delta > 0 ? -3 : 3), 0, static_cast<int>(max_line));
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (vm_.active_overlay() == vm::ActiveOverlay::SettingsWindow) {
                vm_.settings_ui().scroll_y = std::max(0.0f, vm_.settings_ui().scroll_y - static_cast<float>(delta) * 0.5f);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (vm_.active_overlay() == vm::ActiveOverlay::ThemeEditor) {
                auto& te = vm_.theme_editor_ui();
                if (!te.adaptive && !te.advanced) {
                    return 0; // simple/adaptive tab: nothing scrolls
                }
                if (mouse_x_ >= te_token_list_rect_.left && mouse_x_ <= te_token_list_rect_.right &&
                    mouse_y_ >= te_token_list_rect_.top && mouse_y_ <= te_token_list_rect_.bottom) {
                    const size_t n = vm::theme_token_table().size();
                    const float row_h = 26.0f;
                    const float list_h = te_token_list_rect_.bottom - te_token_list_rect_.top;
                    const size_t visible = static_cast<size_t>(std::max(1.0f, std::floor(list_h / row_h)));
                    const int max_scroll = static_cast<int>(n > visible ? n - visible : 0);
                    te.token_scroll = std::clamp(te.token_scroll + (delta < 0 ? 3 : -3), 0, max_scroll);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return 0; // modal: swallow either way
            }
            if (vm_.active_overlay() != vm::ActiveOverlay::None) {
                return 0; // any other modal overlay: the file view behind stays put
            }
            auto& pane = vm_.focused_pane();
            const float before = pane.scroll_y;
            pane.scroll_y = std::max(0.0f, pane.scroll_y - static_cast<float>(delta) * 0.6f);
            if (pane.scroll_y != before) {
                // §1 FIX: fast scrolling through video thumbnails used to enqueue one shell
                // decode per video per flick — bump the epoch so only in-view jobs survive.
                vm_.thumbnails().advance_viewport_epoch();
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            SetFocus(hwnd_);
            qv_text_selecting_ = false;
            {   // §21: capture the pressed control for visible press feedback (drawn on top, cleared on release)
                const float mx = static_cast<float>(GET_X_LPARAM(lp));
                const float my = static_cast<float>(GET_Y_LPARAM(lp));
                press_feedback_.active = false;
                for (auto it = hit_zones_.rbegin(); it != hit_zones_.rend(); ++it) {
                    if (zone_index_of(hit_zones_, it) < overlay_zone_base_) continue;
                    if (it->contains(mx, my)) { press_feedback_.zone = *it; press_feedback_.active = true; press_feedback_.start = std::chrono::steady_clock::now(); SetTimer(hwnd_, TIMER_PRESS_FADE, 16, nullptr); break; }
                }
            }
            on_left_click(
                static_cast<float>(GET_X_LPARAM(lp)),
                static_cast<float>(GET_Y_LPARAM(lp)),
                false,
                (GetKeyState(VK_CONTROL) & 0x8000) != 0,
                (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            on_left_click(
                static_cast<float>(GET_X_LPARAM(lp)),
                static_cast<float>(GET_Y_LPARAM(lp)),
                true,
                (GetKeyState(VK_CONTROL) & 0x8000) != 0,
                (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_MBUTTONUP: {
            // Middle-click on tab closes tab; middle-click on file selects it.
            on_middle_click(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)));
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_RBUTTONUP: {
            on_right_click(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)));
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            on_key_down(
                wp,
                (GetKeyState(VK_CONTROL) & 0x8000) != 0,
                (GetKeyState(VK_SHIFT) & 0x8000) != 0,
                (GetKeyState(VK_MENU) & 0x8000) != 0);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_CHAR: {
            on_char_input(static_cast<wchar_t>(wp));
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_CREATE: {
            // §25: OLE IDropTarget — accepts HDROP **and** CIDA (7-Zip/shell PIDL arrays)
            OleInitialize(nullptr); // IDropTarget registration requires OLE on this thread
            drop_target_ = new shell::DropTarget([this](IDataObject* data, const std::vector<std::string>& paths) {
                // §18 (v0.0.6): released over the Pinned sidebar group -> pin folders, never copy.
                if (vm_.drop_indicator().is_pin_target) {
                    size_t pinned = 0, skipped = 0;
                    for (const auto& p : paths) {
                        std::error_code ec;
                        const bool is_dir = std::filesystem::is_directory(core::PathUtils::from_utf8(p), ec) && !ec;
                        if (!is_dir) { ++skipped; continue; }
                        if (vm_.env().is_pinned(p)) { ++skipped; continue; }
                        vm_.env().toggle_pinned_folder(p);
                        ++pinned;
                    }
                    if (pinned > 0) {
                        vm_.rebuild_sidebar();
                        vm_.set_status_message(pinned == 1 ? "Pinned 1 folder to Quick Access"
                                                           : "Pinned " + std::to_string(pinned) + " folders to Quick Access");
                    } else if (skipped > 0) {
                        vm_.set_status_message("Nothing to pin (only folders can be pinned)");
                    }
                    reset_drop_indicator();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    return;
                }
                if (vm_.focused_pane().is_home()) { reset_drop_indicator(); return; }
                // §9 (v0.0.6): dropping onto a *folder row* copies INTO that folder; otherwise the
                // current directory. (The drop-target highlight already told the user which applies.)
                std::string dest = vm_.focused_pane().current_path;
                if (external_drop_row_ < vm_.focused_pane().items.size()) {
                    const auto& e = vm_.focused_pane().items[external_drop_row_];
                    if (e.is_directory) dest = e.full_path;
                }
                // §11 (v0.0.6): if every dragged path already lives in the destination folder this
                // is a drag-back/cancel — do nothing instead of copying "file - Copy.ext".
                {
                    bool all_same = !paths.empty() && !dest.empty();
                    if (all_same) {
                        for (const auto& p : paths) {
                            const std::string parent = core::PathUtils::parent_path(p);
                            if (core::UnicodeText::fold_case(parent) != core::UnicodeText::fold_case(dest)) { all_same = false; break; }
                        }
                    }
                    if (all_same) { reset_drop_indicator(); return; }
                }
                // §25: shell copy engine understands CF_HDROP + CIDA PIDL arrays (7-Zip & Explorer).
                const bool ok = shell::Win32ShellFileOperation::copy_dropped_data_object(hwnd_, data, dest);
                if (!ok && !paths.empty()) {
                    // Fallback through the normal pipeline — it surfaces a retryable error dialog.
                    vm_.handle_dropped_files(paths, dest, /*force_copy=*/true);
                }
                reset_drop_indicator();
                vm_.refresh_current();
                InvalidateRect(hwnd_, nullptr, FALSE);
            });
            drop_target_->set_drag_hover_callbacks(
                [this](LONG sx, LONG sy, const std::vector<std::string>& paths) {
                    POINT client{sx, sy};
                    ScreenToClient(hwnd_, &client);
                    const bool home = vm_.focused_pane().is_home();
                    // §18 (v0.0.6): dragging folders over the Pinned sidebar group pins them on release.
                    if (sidebar_pin_drop_at(static_cast<float>(client.x), static_cast<float>(client.y))) {
                        external_drop_row_ = kNoExternalDropRow;
                        auto& di = vm_.drop_indicator();
                        di.active = true;
                        di.is_pin_target = true;
                        di.item_count = paths.size();
                        di.hover_x = client.x;
                        di.hover_y = client.y;
                        di.target_folder.clear();
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        return;
                    }
                    external_drop_row_ = home ? kNoExternalDropRow
                                       : row_index_under(static_cast<float>(client.x), static_cast<float>(client.y));
                    // §5 (v0.0.6): dwell ~1100 ms over a folder row auto-navigates into it, with a fill bar on the ghost card (like Explorer).
                    {
                        const bool over_folder = external_drop_row_ != kNoExternalDropRow
                            && static_cast<size_t>(external_drop_row_) < vm_.focused_pane().items.size()
                            && vm_.focused_pane().items[static_cast<size_t>(external_drop_row_)].is_directory;
                        const int hover_row = over_folder ? static_cast<int>(external_drop_row_) : -1;
                        if (hover_row != dwell_row_) {
                            dwell_row_ = hover_row;
                            dwell_since_ = std::chrono::steady_clock::now();
                            dwell_fired_ = false;
                            if (dwell_row_ >= 0) SetTimer(hwnd_, TIMER_DWELL, 100, nullptr);
                            else KillTimer(hwnd_, TIMER_DWELL);
                        }
                    }
                    // §11 (v0.0.6): same-folder drops are a no-op (like Explorer) — releasing a
                    // dragged item back onto its own folder must NOT create "… - Copy" duplicates.
                    {
                        std::string would_dest = home ? std::string() : vm_.focused_pane().current_path;
                        if (external_drop_row_ < vm_.focused_pane().items.size()) {
                            const auto& e0 = vm_.focused_pane().items[external_drop_row_];
                            if (e0.is_directory) would_dest = e0.full_path;
                        }
                        bool all_same = !paths.empty() && !would_dest.empty();
                        if (all_same) {
                            for (const auto& p : paths) {
                                const std::string parent = core::PathUtils::parent_path(p);
                                if (core::UnicodeText::fold_case(parent) != core::UnicodeText::fold_case(would_dest)) { all_same = false; break; }
                            }
                        }
                        if (all_same) { external_drop_row_ = kNoExternalDropRow; }
                    }
                    std::string dest = home ? std::string() : vm_.focused_pane().current_path;
                    if (external_drop_row_ < vm_.focused_pane().items.size()) {
                        const auto& e = vm_.focused_pane().items[external_drop_row_];
                        if (e.is_directory) dest = e.full_path;
                    }
                    auto& di = vm_.drop_indicator();
                    di.active = !home;
                    di.item_count = paths.size();
                    di.hover_x = client.x;
                    di.hover_y = client.y;
                    di.target_folder = dest;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                },
                [this]() { reset_drop_indicator(); });
            RegisterDragDrop(hwnd_, static_cast<IDropTarget*>(drop_target_));
            return 0;
        }
        case WM_DROPFILES: {
            HDROP hDrop = reinterpret_cast<HDROP>(wp);
            const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            std::vector<std::string> dropped;
            for (UINT i = 0; i < count; ++i) {
                const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                std::wstring wbuf(len + 1, L'\0');
                DragQueryFileW(hDrop, i, wbuf.data(), len + 1);
                wbuf.resize(len);
                dropped.push_back(win::wide_to_utf8(wbuf));
            }
            DragFinish(hDrop);
            if (!dropped.empty() && !vm_.focused_pane().is_home()) {
                shell::Win32ShellFileOperation ops(hwnd_);
                ops.copy_items(dropped, vm_.focused_pane().current_path, core::ConflictResolution::RenameWithSuffix);
                vm_.refresh_current();
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_EXPSTRAP_FS_CHANGED: {
            // Coalesce file-system change bursts (e.g. mass writes) into one refresh after 200 ms.
            vm_.apply_pending_folder_sizes();
            InvalidateRect(hwnd_, nullptr, FALSE);
            SetTimer(hwnd_, TIMER_FS_DEBOUNCE, 200, nullptr);
            return 0;
        }
        case WM_EXPSTRAP_LIGHT_REPAINT: {
            // Paint-only refresh: background work completed (thumbnails/folder sizes/search/checksums).
            // Never re-enumerate the directory on this path.
            vm_.apply_pending_folder_sizes();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_EXPSTRAP_TRAY_EVENT: {
            const UINT ev = static_cast<UINT>(lp);
            if (ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK) {
                ShowWindow(hwnd_, SW_RESTORE);
                SetForegroundWindow(hwnd_);
                return 0;
            }
            if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
                // §8 (v0.0.6): full tray menu — Open / Settings / Check for Updates / Restart / Exit.
                constexpr UINT kTrayOpen = 41001, kTraySettings = 41002, kTrayUpdates = 41003,
                               kTrayRestart = 41004, kTrayExit = 41005;
                HMENU menu = CreatePopupMenu();
                if (menu) {
                    AppendMenuW(menu, MF_STRING, kTrayOpen,     L"Open expstrap");
                    AppendMenuW(menu, MF_STRING, kTraySettings, L"Settings");
                    AppendMenuW(menu, MF_STRING, kTrayUpdates,  L"Check for Updates");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, kTrayRestart,  L"Restart expstrap");
                    AppendMenuW(menu, MF_STRING, kTrayExit,     L"Exit");
                    POINT pt{};
                    GetCursorPos(&pt);
                    // Required so the menu dismisses when the user clicks elsewhere.
                    SetForegroundWindow(hwnd_);
                    const UINT picked = static_cast<UINT>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                                                          pt.x, pt.y, 0, hwnd_, nullptr));
                    DestroyMenu(menu);
                    switch (picked) {
                        case kTrayOpen:
                            ShowWindow(hwnd_, SW_RESTORE);
                            SetForegroundWindow(hwnd_);
                            break;
                        case kTraySettings:
                            vm_.open_settings();
                            ShowWindow(hwnd_, SW_RESTORE);
                            SetForegroundWindow(hwnd_);
                            break;
                        case kTrayUpdates:
                            vm_.start_update_check(/*user_initiated=*/true);
                            break;
                        case kTrayRestart:
                            // Relaunch AFTER the old process exits (single-instance will otherwise
                            // just forward to this still-running instance and exit).
                            {
                                wchar_t exe[MAX_PATH]{};
                                if (GetModuleFileNameW(nullptr, exe, MAX_PATH) > 0) {
                                    wchar_t cmd[MAX_PATH + 64]{};
                                    _snwprintf(cmd, MAX_PATH + 64, L"/c timeout /t 2 /nobreak >nul & start \"\" \"%ls\"", exe);
                                    const HINSTANCE rc = ShellExecuteW(nullptr, L"open", L"cmd.exe", cmd, nullptr, SW_HIDE);
                                    (void)rc;
                                }
                                PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                            }
                            break;
                        case kTrayExit:
                            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                            break;
                        default: break; // menu dismissed
                    }
                }
                return 0;
            }
            return 0;
        }
        case WM_COPYDATA: {
            // Single-instance handoff: another expstrap process forwarded the folder to open.
            const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
            if (cds && cds->dwData == 0x45585346u /* 'EXSF' */ && cds->lpData && cds->cbData >= sizeof(wchar_t)) {
                std::wstring w(reinterpret_cast<const wchar_t*>(cds->lpData), cds->cbData / sizeof(wchar_t));
                while (!w.empty() && w.back() == L'\0') w.pop_back();
                const std::string path = win::wide_to_utf8(w);
                ShowWindow(hwnd_, SW_RESTORE);
                SetForegroundWindow(hwnd_);
                if (!path.empty()) vm_.new_tab(path);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return TRUE;
            }
            return FALSE;
        }
        case WM_EXPSTRAP_ACTIVATE_EXISTING: {
            ShowWindow(hwnd_, SW_RESTORE);
            SetForegroundWindow(hwnd_);
            return 0;
        }
        case WM_HOTKEY: {
            if (wp == HOTKEY_GLOBAL_SUMMON) {
                ShowWindow(hwnd_, SW_RESTORE);
                SetForegroundWindow(hwnd_);
                vm_.open_home_tab_singleton(); // §11: reuse an existing Home tab instead of stacking
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_CLOSE: {
            // §3 updater: when an update is staged, closing must terminate the process so the
            // self-updater script can swap the binaries and relaunch. The tray-hide path would
            // leave the exe locked and the update would silently fail.
            const bool update_ready = vm_.update_ui().phase == vm::UpdateUiState::Phase::ReadyToRestart;
            if (!update_ready && vm_.env().settings().intercept_win_e_hotkey && vm_.env().settings().background_tray_mode) {
                ShowWindow(hwnd_, SW_HIDE);
                return 0;
            }
            DestroyWindow(hwnd_);
            return 0;
        }
        case WM_DESTROY: {
            if (drop_target_) {
                RevokeDragDrop(hwnd_);
                static_cast<shell::DropTarget*>(drop_target_)->Release();
                drop_target_ = nullptr;
            }
            KillTimer(hwnd_, TIMER_SUBMENU_HOVER);
            KillTimer(hwnd_, TIMER_PREVIEW_DEBOUNCE);
            KillTimer(hwnd_, TIMER_FS_DEBOUNCE);
            KillTimer(hwnd_, TIMER_PANEL_MEDIA);
            close_panel_media();
            UnregisterHotKey(hwnd_, HOTKEY_GLOBAL_SUMMON);
            shell::FilePickerInterceptor::instance().stop(); // §5: unhook file-picker interception promptly
            shell::FileDialogInjection::instance().unregister_hook(); // §5 (Method 2): drop the global hook promptly
            vm_.persist_session();
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

namespace {
// §17 (v0.0.6): UTF-8/codepoint helpers for the Quick View text editor (Russian-safe).
inline size_t qv_cp_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}
inline size_t qv_cp_count(std::string_view s) {  // number of codepoints (display columns in a mono font)
    size_t n = 0, i = 0;
    while (i < s.size()) { i += qv_cp_len(static_cast<unsigned char>(s[i])); ++n; }
    return n;
}
inline size_t qv_cp_to_byte(std::string_view s, size_t cp_index) {  // byte offset of the cp_index-th codepoint
    size_t i = 0, n = 0;
    while (i < s.size() && n < cp_index) { i += qv_cp_len(static_cast<unsigned char>(s[i])); ++n; }
    return i;
}
// Byte offset of line `line_index` in the joined text (lines joined by single '\n').
inline size_t qv_line_offset(const std::vector<std::string>& lines, size_t line_index) {
    size_t off = 0;
    for (size_t i = 0; i < line_index && i < lines.size(); ++i) off += lines[i].size() + 1;
    return off;
}
} // namespace

std::optional<size_t> MainWindow::qv_text_hit_at(float mx, float my) {
    const auto& qv = vm_.quick_view();
    const auto& pv = vm_.current_preview();
    const auto& lines = pv.text_lines;
    if (lines.empty()) return std::nullopt;
    const D2D1_RECT_F stage{qv_text_stage_.left, qv_text_stage_.top, qv_text_stage_.right, qv_text_stage_.bottom};
    if (mx < stage.left || mx > stage.right || my < stage.top || my > stage.bottom) return std::nullopt;
    const float char_w = std::max(1.0f, measure_text_width(fmt_mono_, "0"));
    const float line_h = 17.0f;
    const float ty0 = stage.top + 8.0f;
    const size_t vis = static_cast<size_t>(std::max(1.0f, (stage.bottom - 8.0f - ty0) / line_h));
    const size_t total = lines.size();
    const size_t max_start = total > vis ? total - vis : 0;
    const size_t start = std::min<size_t>(static_cast<size_t>(std::max(0, qv.text_scroll_line)), max_start);
    const size_t li = start + static_cast<size_t>(std::floor((my - ty0) / line_h));
    if (li >= total) return std::nullopt;
    const float col_f = (mx - (stage.left + 10.0f)) / char_w;
    size_t cp = col_f <= 0.0f ? 0 : static_cast<size_t>(std::floor(col_f + 0.5f));
    const size_t line_cps = qv_cp_count(lines[li]);
    if (cp > line_cps) cp = line_cps;
    const size_t line_off = qv_line_offset(lines, li);
    return line_off + qv_cp_to_byte(lines[li], cp);
}


// In search mode every result should say WHERE it lives. If the user's column set has no visible
// "path" column, synthesize a temporary "Location" column right after Name (render-only; the user's
// saved column layout is untouched).
std::vector<core::ColumnState> effective_columns(const vm::TabState& pane) {
    std::vector<core::ColumnState> cols = pane.columns;
    if (!pane.in_search_mode) return cols;
    bool has_path = false;
    for (const auto& c : cols) {
        if (c.id == "path" && c.visible) { has_path = true; break; }
    }
    if (has_path) return cols;
    core::ColumnState path_col;
    path_col.id = "path";
    path_col.title = "Location";
    path_col.width = 340;
    path_col.visible = true;
    auto it = cols.begin();
    for (; it != cols.end(); ++it) {
        if (it->id == "name") { ++it; break; }
    }
    cols.insert(it, path_col);
    return cols;
}

float MainWindow::density_scale() const {
    const std::string& d = vm_.env().settings().density;
    if (d == "compact") return 0.82f;
    if (d == "spacious") return 1.18f;
    return 1.0f;
}

void MainWindow::dwell_navigate_tick() {
    if (!vm_.drop_indicator().active || dwell_fired_ || dwell_row_ < 0) {
        if (!vm_.drop_indicator().active) KillTimer(hwnd_, TIMER_DWELL);
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - dwell_since_ < std::chrono::milliseconds(1100)) { InvalidateRect(hwnd_, nullptr, FALSE); return; }
    const auto& pane = vm_.focused_pane();
    if (static_cast<size_t>(dwell_row_) >= pane.items.size()) { dwell_row_ = -1; return; }
    const auto& e = pane.items[static_cast<size_t>(dwell_row_)];
    if (!e.is_directory) { dwell_row_ = -1; return; }
    dwell_fired_ = true;   // one navigation per dwell; re-arm when the hovered row changes
    external_drop_row_ = kNoExternalDropRow;
    reset_drop_indicator();
    KillTimer(hwnd_, TIMER_DWELL);
    vm_.navigate_to(e.full_path, /*new_tab=*/false);
    vm_.set_status_message("Opened " + e.name + " (drop-into navigation)");
    InvalidateRect(hwnd_, nullptr, FALSE);
}

size_t MainWindow::pinned_sidebar_group_index() const {
    const auto& groups = vm_.sidebar_groups();
    for (size_t i = 0; i < groups.size(); ++i) {
        if (groups[i].id == "pinned") return i;
    }
    return static_cast<size_t>(-1);
}

bool MainWindow::sidebar_pin_drop_at(float cx, float cy) const {
    const size_t pin_gi = pinned_sidebar_group_index();
    if (pin_gi == static_cast<size_t>(-1)) return false;
    for (const auto& zone : hit_zones_) {
        if (!zone.contains(cx, cy)) continue;
        if (zone.kind == HitZone::Kind::SidebarGroupToggle && static_cast<size_t>(zone.index) == pin_gi) return true;
        if (zone.kind == HitZone::Kind::SidebarNode) {
            // A sidebar node belongs to the Pinned group iff its target equals one of the pinned folders.
            for (const auto& pf : vm_.env().settings().pinned_folders) {
                if (core::UnicodeText::fold_case(pf) == core::UnicodeText::fold_case(zone.payload)) return true;
            }
            for (const auto& g : vm_.env().sidebar().groups) {
                if (g.id != "pinned") continue;
                for (const auto& it : g.items) {
                    if (core::UnicodeText::fold_case(it.path) == core::UnicodeText::fold_case(zone.payload)) return true;
                }
            }
        }
    }
    return false;
}

static constexpr std::array<const char*, 8> kThemeSeedPresets = {
    "#D97706", "#3B82F6", "#10B981", "#E11D48", "#8B5CF6", "#0D9488", "#F59E0B", "#64748B"
};

static void utf8_pop_back(std::string& s) {
    // §4-style fix (v0.0.6): never split a multi-byte UTF-8 codepoint on Backspace.
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
}

core::RgbaColor MainWindow::file_icon_tint(const core::RgbaColor& fallback) const {
    const auto& s = vm_.env().settings();
    if (!s.icon_recolor_enabled) return fallback;
    if (s.icon_recolor_source == "custom") {
        core::RgbaColor c;
        if (!s.icon_recolor_hex.empty() && core::RgbaColor::parse_hex(s.icon_recolor_hex, c)) return c;
    }
    return ui_theme().colors.accent;
}

void MainWindow::reset_drop_indicator() {
    external_drop_row_ = kNoExternalDropRow;
    auto& di = vm_.drop_indicator();
    di.active = false;
    di.is_pin_target = false;
    dwell_row_ = -1;
    dwell_fired_ = false;
    KillTimer(hwnd_, TIMER_DWELL);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

size_t MainWindow::row_index_under(float x, float y) const {
    for (auto it = hit_zones_.rbegin(); it != hit_zones_.rend(); ++it) {
        if (it->kind != HitZone::Kind::FileRow || !it->contains(x, y)) continue;
        const auto& pane = vm_.focused_pane();
        if (it->index < pane.items.size() && pane.items[it->index].is_directory) {
            return static_cast<size_t>(it->index);
        }
        return kNoExternalDropRow;
    }
    return kNoExternalDropRow;
}

void MainWindow::render_frame() {
    if (!ensure_device_resources()) return;
    hit_zones_.clear();

    const auto& th = ui_theme();
    const D2D1_SIZE_F sz = rt_->GetSize();

    rt_->BeginDraw();
    rt_->Clear(to_d2d(th.colors.background));

    cap_bar_h_ = th.metrics.titlebar_height;
    const float dscale = density_scale();
    const float kToolbarH   = 44.0f * dscale;
    const float kStatusBarH = 26.0f * dscale;
    const bool show_toolbar_now    = vm_.env().settings().show_toolbar;
    const bool show_statusbar_now  = vm_.env().settings().show_status_bar;
    const float toolbar_h   = show_toolbar_now   ? kToolbarH   : 0.0f;
    const float statusbar_h = show_statusbar_now ? kStatusBarH : 0.0f;

    render_tab_bar(sz.width, 0.0f, cap_bar_h_);
    if (show_toolbar_now) {
        render_nav_toolbar(sz.width, cap_bar_h_, kToolbarH);
    }
    update_window_title();

    const float body_y = cap_bar_h_ + toolbar_h;
    const float body_h = std::max(0.0f, sz.height - body_y - statusbar_h);

    float content_x = 0.0f;
    float content_w = sz.width;

    if (vm_.env().settings().show_sidebar) {
        const float sb_w = static_cast<float>(std::clamp(vm_.env().settings().sidebar_width_px, 160, 480));
        const bool sidebar_right = (vm_.env().settings().sidebar_position == "right");
        if (sidebar_right) {
            render_sidebar(std::max(0.0f, sz.width - sb_w), body_y, sb_w, body_h);
            content_w = std::max(0.0f, content_w - sb_w);   // content stays left; sidebar docks right
        } else {
            render_sidebar(0.0f, body_y, sb_w, body_h);
            content_x += sb_w;
            content_w = std::max(0.0f, content_w - sb_w);
        }
    }

    if (vm_.env().settings().show_preview_pane && !vm_.active_tab().is_home()) {
        const float pv_w = static_cast<float>(std::clamp(vm_.env().settings().preview_width_px, 200, 640));
        if (content_w > pv_w + 260.0f) {
            content_w -= pv_w;
            render_preview_pane(content_x + content_w, body_y, pv_w, body_h);
        }
    }

    if (vm_.is_dual_pane()) {
        const float half_w = std::floor(content_w * 0.5f);
        if (vm_.active_tab().is_home()) render_home_view(content_x, body_y, half_w - 2.0f, body_h);
        else render_pane(vm_.active_tab(), false, content_x, body_y, half_w - 2.0f, body_h);

        if (vm_.right_pane().is_home()) render_home_view(content_x + half_w + 2.0f, body_y, content_w - half_w - 2.0f, body_h);
        else render_pane(vm_.right_pane(), true, content_x + half_w + 2.0f, body_y, content_w - half_w - 2.0f, body_h);
    } else {
        if (vm_.active_tab().is_home()) {
            render_home_view(content_x, body_y, content_w, body_h);
        } else {
            render_pane(vm_.active_tab(), false, content_x, body_y, content_w, body_h);
        }
    }

    if (show_statusbar_now) {
        render_status_bar(sz.width, sz.height - kStatusBarH, kStatusBarH);
    }

    // Subtle paper grain / scanline option (off by default on Terminal per §2.4!)
    if (th.effects.scanlines) {
        ID2D1SolidColorBrush* sbr = nullptr;
        rt_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.14f), &sbr);
        if (sbr) {
            for (float sy = 0.0f; sy < sz.height; sy += 3.0f) {
                rt_->DrawLine({0.0f, sy}, {sz.width, sy}, sbr, 1.0f);
            }
            sbr->Release();
        }
    }

    if (!vm_.env().settings().show_preview_pane) {
        close_panel_media();
    }
    render_view_dropdown(sz.width, sz.height);
    render_filter_dropdown(sz.width, sz.height);
    render_sort_menu(sz.width, sz.height);
    if (vm_.is_context_menu_open()) {
        render_context_menu(sz.width, sz.height);
    }
    if (vm_.is_customize_mode()) {
        render_customize_overlay(sz.width, sz.height);
    }
    overlay_zone_base_ = hit_zones_.size();
    if (vm_.active_overlay() != vm::ActiveOverlay::None) {
        render_active_overlay(sz.width, sz.height);
    } else {
        overlay_zone_base_ = 0; // every zone is clickable
    }

    // §9 (v0.0.6): external drag-over — highlight the hovered folder row and float a "drop N items"
    // badge at the cursor. DragLeave/Drop reset it (see reset_drop_indicator).
    if (vm_.drop_indicator().active) {
        const auto& di = vm_.drop_indicator();
        ID2D1SolidColorBrush* drow_br = nullptr;
        if (rt_->CreateSolidColorBrush(to_d2d(th.colors.selection_bg), &drow_br) == S_OK && drow_br) {
            if (external_drop_row_ != kNoExternalDropRow) {
                const bool want_right = vm_.is_right_pane_focused();
                for (const auto& zone : hit_zones_) {
                    if (zone.kind != HitZone::Kind::FileRow) continue;
                    if (static_cast<size_t>(zone.index) != external_drop_row_) continue;
                    if (zone.right_pane != want_right) continue;
                    const D2D1_RECT_F zr{zone.x - 1.0f, zone.y, zone.x + zone.w + 1.0f, zone.y + zone.h};
                    rt_->FillRectangle(zr, drow_br);
                    drow_br->SetColor(to_d2d(th.colors.accent));
                    rt_->DrawRectangle(zr, drow_br, 1.5f);
                    break;
                }
            }
            drow_br->Release();
        }
        // §18: glow the Pinned sidebar group header while hovering it with folders.
        if (di.is_pin_target) {
            const size_t pin_gi = pinned_sidebar_group_index();
            ID2D1SolidColorBrush* glow = nullptr;
            if (pin_gi != static_cast<size_t>(-1) && rt_->CreateSolidColorBrush(to_d2d(th.colors.accent), &glow) == S_OK && glow) {
                for (const auto& zone : hit_zones_) {
                    if (zone.kind != HitZone::Kind::SidebarGroupToggle || static_cast<size_t>(zone.index) != pin_gi) continue;
                    const D2D1_RECT_F gr{zone.x + 2.0f, zone.y - 1.0f, zone.x + zone.w - 2.0f, zone.y + zone.h + 1.0f};
                    rt_->DrawRectangle(gr, glow, 1.6f);
                    break;
                }
                glow->Release();
            }
        }
        // §5 (v0.0.6): ghost card following the cursor — big action line, muted target line,
        // accent icon chip, and a dwell progress bar that fills while hovering a folder row.
        std::string line1, line2, icon = "folder";
        if (di.is_pin_target) {
            line1 = "Pin " + std::to_string(di.item_count) + (di.item_count == 1 ? " item" : " items") + " to Quick Access";
            line2 = "Release to pin the folder(s)";
            icon  = "pin";
        } else {
            const std::string target = di.target_folder.empty() ? vm_.focused_pane().current_path : di.target_folder;
            const std::string target_leaf = core::PathUtils::file_name(target);
            line1 = "Copy " + std::to_string(di.item_count) + (di.item_count == 1 ? " item" : " items") +
                    (target_leaf.empty() ? std::string(" here") : std::string(" into ") + target_leaf);
            line2 = target.empty() ? std::string("here") : target;
            icon  = dwell_row_ >= 0 ? "folder-open" : "folder";
            if (dwell_row_ >= 0 && !dwell_fired_) {
                const auto held_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - dwell_since_).count();
                if (held_ms >= 880) { line1 = std::string("Open ") + target_leaf + "\u2026"; }
            }
        }
        if (line2.size() > 46) line2 = "\u2026" + line2.substr(line2.size() - 45);
        const float card_w = std::min(340.0f, std::max(measure_text_width(fmt_bold_, line1), measure_text_width(fmt_small_, line2)) + 58.0f);
        const float card_h = 52.0f;
        const float bx = std::clamp(static_cast<float>(di.hover_x) + 18.0f, 6.0f, std::max(6.0f, sz.width - card_w - 6.0f));
        const float by = std::clamp(static_cast<float>(di.hover_y) + 20.0f, 6.0f, std::max(6.0f, sz.height - card_h - 6.0f));
        const D2D1_RECT_F card{bx, by, bx + card_w, by + card_h};
        ID2D1SolidColorBrush* c_br = nullptr;
        if (rt_->CreateSolidColorBrush(to_d2d(th.colors.surface), &c_br) == S_OK && c_br) {
            draw_rect_themed(rt_, c_br, th, card, 7.0f, th.colors.surface, &th.colors.accent);
            // accent icon chip
            const D2D1_RECT_F chip{card.left + 8.0f, card.top + 9.0f, card.left + 42.0f, card.top + 43.0f};
            c_br->SetColor(to_d2d(th.colors.accent));
            rt_->FillRectangle(chip, c_br);
            draw_vector_icon(c_br, icon, chip.left + 4.5f, chip.top + 4.5f, 25.0f, th.colors.background);
            // two-line label
            draw_utf8_text(rt_, fmt_bold_, c_br, th.colors.text_primary, line1,
                           {card.left + 52.0f, card.top + 6.0f, card.right - 8.0f, card.top + 24.0f});
            draw_utf8_text(rt_, fmt_small_, c_br, th.colors.text_muted, line2,
                           {card.left + 52.0f, card.top + 24.0f, card.right - 8.0f, card.top + 44.0f});
            // dwell progress bar along the bottom edge while hovering a folder row
            if (dwell_row_ >= 0 && !dwell_fired_) {
                const auto held = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - dwell_since_).count();
                const float frac = std::clamp(static_cast<float>(held) / 1100.0f, 0.0f, 1.0f);
                if (frac > 0.03f) {
                    c_br->SetColor(to_d2d(th.colors.accent));
                    const D2D1_RECT_F bar{card.left + 3.0f, card.bottom - 4.5f,
                                          card.left + 3.0f + (card.right - card.left - 6.0f) * frac, card.bottom - 1.5f};
                    rt_->FillRectangle(bar, c_br);
                }
            }
            c_br->Release();
        }
    }

    // §3 update toast: bottom-right, non-modal, one-time per release (suppressed while a modal overlay is up)
    if (vm_.active_overlay() == vm::ActiveOverlay::None && !vm_.is_context_menu_open() && !vm_.is_customize_mode() && vm_.update_ui().toast_visible) {
        ID2D1SolidColorBrush* br = nullptr;
        const bool got_brush = rt_->CreateSolidColorBrush(to_d2d(th.colors.text_primary), &br) == S_OK && br;
        if (!got_brush) {
            br = nullptr; // brush creation failed; skip toast this frame
        } else {
        const auto& upd = vm_.update_ui();
        const float tw = std::min(380.0f, sz.width - 24.0f);
        const float th_h = 92.0f;
        const float tx = sz.width - tw - 16.0f;
        const float ty = sz.height - th_h - 26.0f - 12.0f;   // above the status bar
        draw_rect_themed(rt_, br, th, {tx, ty, tx + tw, ty + th_h}, 6.0f, th.colors.surface, &th.colors.accent);
        const D2D1_RECT_F badge{tx + 12.0f, ty + 14.0f, tx + 36.0f, ty + 38.0f};
        draw_rect_themed(rt_, br, th, badge, badge.right - badge.left, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "i",
                       {badge.left, badge.top, badge.right, badge.bottom});
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Update available",
                       {tx + 46.0f, ty + 8.0f, tx + tw - 34.0f, ty + 28.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, upd.toast_text,
                       {tx + 46.0f, ty + 28.0f, tx + tw - 12.0f, ty + 56.0f});
        const D2D1_RECT_F view_btn{tx + 46.0f, ty + 58.0f, tx + 132.0f, ty + 80.0f};
        draw_rect_themed(rt_, br, th, view_btn, 4.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "View update",
                       {view_btn.left + 12.0f, view_btn.top, view_btn.right, view_btn.bottom});
        const D2D1_RECT_F dismiss_btn{tx + tw - 30.0f, ty + 6.0f, tx + tw - 8.0f, ty + 26.0f};
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_muted, "x",
                       {dismiss_btn.left, dismiss_btn.top, dismiss_btn.right, dismiss_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::UpdateToast, tx, ty, tw, th_h, 0, {}, false, 0});
        hit_zones_.push_back({HitZone::Kind::UpdateToastDismiss, dismiss_btn.left, dismiss_btn.top, 22.0f, 20.0f, 0, {}, false, 0});
        }
        if (br) br->Release();
    }

    // §21 (v0.0.6): press animation = accent fill flash that blooms and fades (no border ring).
    if (press_feedback_.active) {
        const auto& pz = press_feedback_.zone;
        const auto elapsed = std::chrono::steady_clock::now() - press_feedback_.start;
        const float k = std::clamp(1.0f - static_cast<float>(std::chrono::duration<double>(elapsed).count()) / 0.28f, 0.0f, 1.0f);
        if (k <= 0.0f) {
            press_feedback_.active = false;
        } else if (pz.kind != HitZone::Kind::None && pz.w > 0.0f && pz.h > 0.0f) {
            ID2D1SolidColorBrush* pbr = nullptr;
            if (rt_->CreateSolidColorBrush(to_d2d(th.colors.accent), &pbr) == S_OK && pbr) {
                // translucent accent fill that fades out smoothly
                const float a = 0.34f * k;
                D2D1_COLOR_F col = to_d2d(th.colors.accent);
                col.a = a;
                pbr->SetColor(col);
                const D2D1_RECT_F pr{pz.x, pz.y, pz.x + pz.w, pz.y + pz.h};
                const float rr = std::max(3.0f, 4.0f + (1.0f - k) * 3.0f);  // subtle bloom outward while fading
                rt_->FillRoundedRectangle({pr, rr, rr}, pbr);
                // soft highlight band sweeping downward as the flash dies out
                D2D1_COLOR_F hl = col; hl.a = a * 0.55f; pbr->SetColor(hl);
                const float band_h = std::max(6.0f, pr.bottom - pr.top);
                const float band_top = pr.bottom - band_h * k;
                rt_->FillRoundedRectangle({{pr.left, band_top, pr.right, pr.bottom}, rr, rr}, pbr);
                pbr->Release();
            }
        }
    }

    // Outer 1px border in borderless custom chrome mode
    if (vm_.env().settings().custom_window_chrome && !IsZoomed(hwnd_)) {
        ID2D1SolidColorBrush* fbr = nullptr;
        rt_->CreateSolidColorBrush(to_d2d(window_active_ ? th.colors.border : th.colors.surface_alt), &fbr);
        if (fbr) {
            rt_->DrawRectangle({0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f}, fbr, 1.0f);
            fbr->Release();
        }
    }

    if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) {
        discard_device_resources();
    }
}

void MainWindow::render_caption_buttons(ID2D1SolidColorBrush* br, float width, float y, float h) {
    const auto& th = ui_theme();
    if (!vm_.env().settings().custom_window_chrome) return;

    if (th.effects.traffic_lights) {
        // Authentic macOS Classic / Aqua traffic lights on left side (Close, Minimize, Zoom)
        const float cy = y + h * 0.5f;
        const float xs[3] = {18.0f, 38.0f, 58.0f};
        const core::RgbaColor cols[3] = {{255, 95, 86, 255}, {255, 189, 46, 255}, {39, 201, 63, 255}};
        const HitZone::Kind kinds[3] = {HitZone::Kind::ChromeClose, HitZone::Kind::ChromeMinimize, HitZone::Kind::ChromeMaximize};
        for (int i = 0; i < 3; ++i) {
            const core::RgbaColor fill = window_active_ ? cols[i] : th.colors.text_muted;
            br->SetColor(to_d2d(fill));
            rt_->FillEllipse(D2D1::Ellipse({xs[i], cy}, 6.0f, 6.0f), br);
            hit_zones_.push_back({kinds[i], xs[i] - 7.0f, cy - 7.0f, 14.0f, 14.0f, 0, {}, false, 0});
        }
        cap_min_x_ = cap_max_x_ = cap_close_x_ = -200.0f;
        return;
    }

    cap_btn_w_ = th.effects.classic_bevels ? 26.0f : 46.0f;
    const float pad_r = th.effects.classic_bevels ? 6.0f : 0.0f;
    cap_close_x_ = width - pad_r - cap_btn_w_;
    cap_max_x_   = cap_close_x_ - (th.effects.classic_bevels ? 28.0f : cap_btn_w_);
    cap_min_x_   = cap_max_x_   - (th.effects.classic_bevels ? 28.0f : cap_btn_w_);

    auto draw_cap_btn = [&](float bx, bool is_close, int sym_kind) {
        const float top = th.effects.classic_bevels ? (y + 6.0f) : y;
        const float bot = th.effects.classic_bevels ? (y + h - 6.0f) : (y + h);
        const D2D1_RECT_F r{bx, top, bx + cap_btn_w_, bot};
        const bool hov = (mouse_x_ >= r.left && mouse_x_ < r.right && mouse_y_ >= r.top && mouse_y_ < r.bottom);

        if (th.id == "windows-xp") {
            // Authentic Windows XP Luna caption buttons (orange-red close pill, blue min/max pills!)
            const core::RgbaColor fill = is_close
                ? (hov ? core::RgbaColor{238, 92, 66, 255} : core::RgbaColor{221, 72, 43, 255})
                : (hov ? core::RgbaColor{78, 142, 247, 255} : core::RgbaColor{45, 108, 223, 255});
            const core::RgbaColor white{255, 255, 255, 230};
            draw_rect_themed(rt_, br, th, {bx + 3, y + 6, bx + cap_btn_w_ - 3, y + h - 6}, 3.0f, fill, &white);
        } else if (th.effects.classic_bevels) {
            // Authentic Windows 98 raised 3D gray caption buttons
            draw_rect_themed(rt_, br, th, r, 0.0f, th.colors.surface);
        } else if (hov) {
            const core::RgbaColor close_red{232, 17, 35, 255};
            draw_rect_themed(rt_, br, th, r, 0.0f, is_close ? close_red : th.colors.hover_bg);
        }

        const core::RgbaColor fg = (th.id == "windows-xp" || (hov && is_close))
            ? core::RgbaColor{255, 255, 255, 255}
            : (window_active_ ? th.colors.chrome_text : th.colors.text_muted);
        br->SetColor(to_d2d(fg));
        const float cx = (r.left + r.right) * 0.5f;
        const float cy = (r.top + r.bottom) * 0.5f;
        if (sym_kind == 0) { // Minimize line
            rt_->DrawLine({cx - 5.0f, cy}, {cx + 5.0f, cy}, br, 1.3f);
        } else if (sym_kind == 1) { // Maximize / Restore square
            rt_->DrawRectangle({cx - 4.5f, cy - 4.5f, cx + 4.5f, cy + 4.5f}, br, 1.2f);
        } else { // Crisp vector X close glyph
            rt_->DrawLine({cx - 4.5f, cy - 4.5f}, {cx + 4.5f, cy + 4.5f}, br, 1.4f);
            rt_->DrawLine({cx + 4.5f, cy - 4.5f}, {cx - 4.5f, cy + 4.5f}, br, 1.4f);
        }
    };

    draw_cap_btn(cap_min_x_, false, 0);
    draw_cap_btn(cap_max_x_, false, 1);
    draw_cap_btn(cap_close_x_, true, 2);
}

void MainWindow::render_tab_bar(float width, float y, float h) {
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    const core::RgbaColor bar_col = window_active_ ? th.colors.chrome_bg : th.colors.tab_inactive;
    rt_->CreateSolidColorBrush(to_d2d(bar_col), &br);
    if (!br) return;

    rt_->FillRectangle({0, y, width, y + h}, br);
    if (th.effects.title_gradient && window_active_) {
        // Subtle historic titlebar top highlight band for XP Luna / Win98 / Aero
        br->SetColor(to_d2d(th.colors.chrome_bg_end));
        rt_->FillRectangle({0, y, width, y + 3.0f}, br);
    }

    float tx = th.effects.traffic_lights ? 76.0f : 34.0f;
    if (!th.effects.traffic_lights) {
        // App emblem on far-left system-menu slot
        draw_vector_icon(br, "folder", 10.0f, y + (h - 16.0f) * 0.5f, 16.0f, th.colors.accent);
    }

    const float right_reserve = (!vm_.env().settings().custom_window_chrome || th.effects.traffic_lights) ? 44.0f : 156.0f;
    const auto& tabs = vm_.tabs();
    for (size_t i = 0; i < tabs.size(); ++i) {
        const float tw = 172.0f;
        if (tx + tw > width - right_reserve) break;
        const bool is_act = (i == vm_.active_tab_index());
        const D2D1_RECT_F trect{tx, y + 5.0f, tx + tw, y + h};
        draw_rect_themed(
            rt_, br, th, trect, th.metrics.corner_radius,
            is_act ? th.colors.tab_active : th.colors.tab_inactive,
            is_act ? &th.colors.border : nullptr);

        if (is_act) {
            br->SetColor(to_d2d(th.colors.accent));
            rt_->FillRectangle({tx + 8.0f, y + 5.0f, tx + tw - 8.0f, y + 7.2f}, br);
        }

        draw_utf8_text(rt_, is_act ? fmt_bold_ : fmt_body_, br,
                       is_act ? th.colors.text_primary : th.colors.chrome_text,
                       tabs[i].title, {tx + 12.0f, y + 5.0f, tx + tw - 28.0f, y + h});

        // Vector 'x' close button on tab
        const float cx = tx + tw - 15.0f, cy = y + 5.0f + (h - 5.0f) * 0.5f;
        br->SetColor(to_d2d(th.colors.text_muted));
        rt_->DrawLine({cx - 3.5f, cy - 3.5f}, {cx + 3.5f, cy + 3.5f}, br, 1.2f);
        rt_->DrawLine({cx + 3.5f, cy - 3.5f}, {cx - 3.5f, cy + 3.5f}, br, 1.2f);

        hit_zones_.push_back({HitZone::Kind::TabClose, tx + tw - 24.0f, y + 8.0f, 18.0f, h - 12.0f, i, {}, false, 0});
        hit_zones_.push_back({HitZone::Kind::TabSelect, trect.left, trect.top, tw - 26.0f, h - 5.0f, i, {}, false, 0});
        tx += tw + 4.0f;
    }

    // '+' New Tab button
    const D2D1_RECT_F plus_r{tx + 2.0f, y + 7.0f, tx + 30.0f, y + h - 4.0f};
    draw_rect_themed(rt_, br, th, plus_r, th.metrics.button_radius, th.colors.surface, &th.colors.border);
    draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, " +", plus_r);
    hit_zones_.push_back({HitZone::Kind::NewTabBtn, plus_r.left, plus_r.top, 28.0f, h - 11.0f, 0, {}, false, 0});

    render_caption_buttons(br, width, y, h);
    br->Release();
}

void MainWindow::render_nav_toolbar(float width, float y, float h) {
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.toolbar), &br);
    if (!br) return;

    rt_->FillRectangle({0, y, width, y + h}, br);
    br->SetColor(to_d2d(th.colors.border));
    rt_->DrawLine({0, y + h - 1}, {width, y + h - 1}, br, 1.0f);

    struct BtnSpec { const char* icon_id; HitZone::Kind kind; };
    const BtnSpec nav_btns[] = {
        {"nav_back",    HitZone::Kind::NavBack},
        {"nav_forward", HitZone::Kind::NavForward},
        {"nav_up",      HitZone::Kind::NavUp},
        {"nav_refresh", HitZone::Kind::NavRefresh},
        {"home",        HitZone::Kind::NavHome},
    };

    float x = 8.0f;
    for (const auto& nb : nav_btns) {
        const D2D1_RECT_F r{x, y + 6.0f, x + 30.0f, y + h - 6.0f};
        const bool hov = (mouse_x_ >= r.left && mouse_x_ <= r.right && mouse_y_ >= r.top && mouse_y_ <= r.bottom);
        draw_rect_themed(rt_, br, th, r, th.metrics.button_radius,
                         hov ? th.colors.surface_alt : th.colors.surface, &th.colors.border);
        draw_vector_icon(br, nb.icon_id, r.left + 8.0f, r.top + (r.bottom - r.top - 14.0f) * 0.5f, 14.0f, th.colors.text_primary);
        hit_zones_.push_back({nb.kind, r.left, r.top, 30.0f, h - 12.0f, 0, {}, false, 0});
        x += 34.0f;
    }

    // Right-side utility cluster: neat mono icons (View / Dual Pane / Folder Sizes / Info Panel / Settings).
    // Themes moved into Settings -> Appearance (Theme Gallery + In-App Theme Editor), no more pills.
    const float search_w = 196.0f;
    const float right_btns_w = 238.0f;
    const float addr_w = std::max(140.0f, width - x - search_w - right_btns_w - 20.0f);

    const D2D1_RECT_F addr_r{x + 4.0f, y + 6.0f, x + 4.0f + addr_w, y + h - 6.0f};
    draw_rect_themed(rt_, br, th, addr_r, th.metrics.button_radius, th.colors.background,
                     vm_.address_edit_mode() ? &th.colors.accent : &th.colors.border);

    if (vm_.address_edit_mode()) {
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary,
                       vm_.address_buffer() + "|",
                       {addr_r.left + 10.0f, addr_r.top, addr_r.right - 8.0f, addr_r.bottom});
    } else {
        const auto crumbs = core::PathUtils::split_breadcrumbs(vm_.focused_pane().current_path);
        float cx = addr_r.left + 8.0f;
        for (size_t i = 0; i < crumbs.size(); ++i) {
            const float seg_w = std::min(155.0f, static_cast<float>(crumbs[i].label.size()) * 7.8f + 16.0f);
            if (cx + seg_w > addr_r.right - 12.0f) break;
            const D2D1_RECT_F cr{cx, addr_r.top + 3.0f, cx + seg_w, addr_r.bottom - 3.0f};
            const bool chov = (mouse_x_ >= cr.left && mouse_x_ <= cr.right && mouse_y_ >= cr.top && mouse_y_ <= cr.bottom);
            if (chov) draw_rect_themed(rt_, br, th, cr, 4.0f, th.colors.hover_bg);
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, crumbs[i].label,
                           {cr.left + 6.0f, cr.top, cr.right, cr.bottom});
            hit_zones_.push_back({HitZone::Kind::BreadcrumbSegment, cr.left, cr.top, seg_w, cr.bottom - cr.top, i, crumbs[i].full_path, false, 0});
            cx += seg_w;
            if (i + 1 < crumbs.size()) {
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "/", {cx, addr_r.top, cx + 12.0f, addr_r.bottom});
                cx += 12.0f;
            }
        }
        hit_zones_.push_back({HitZone::Kind::AddressBarField, cx, addr_r.top, std::max(12.0f, addr_r.right - cx), addr_r.bottom - addr_r.top, 0, {}, false, 0});
    }

    const float sx = addr_r.right + 8.0f;
    const D2D1_RECT_F sr{sx, y + 6.0f, sx + search_w, y + h - 6.0f};
    draw_rect_themed(rt_, br, th, sr, th.metrics.button_radius, th.colors.background,
                     search_focused_ ? &th.colors.accent : &th.colors.border);
    const std::string live_q = vm_.focused_pane().search_query_text;
    const std::string disp_search = search_focused_
        ? (search_input_ + "  |")
        : (search_input_.empty()
               ? (live_q.empty() ? std::string("Search (*.png size:>1mb)") : live_q)
               : search_input_);
    // §2 (v0.0.7): muted placeholder styling follows the SHOWN text, not raw search_input_ —
    // an active type-to-search query shown from live_q must render as primary text.
    const bool showing_placeholder = search_input_.empty() && !search_focused_ && vm_.focused_pane().search_query_text.empty();
    draw_utf8_text(rt_, fmt_small_, br,
                   showing_placeholder ? th.colors.text_muted : th.colors.text_primary,
                   disp_search, {sr.left + 8.0f, sr.top, sr.right - 6.0f, sr.bottom});
    hit_zones_.push_back({HitZone::Kind::SearchField, sr.left, sr.top, search_w, sr.bottom - sr.top, 0, {}, false, 0});

    float ux = sr.right + 8.0f;
    const auto& focused_now = vm_.focused_pane();
    auto draw_icon_btn = [&](const char* icon, HitZone::Kind kind, bool active) {
        const D2D1_RECT_F r{ux, y + 6.0f, ux + 34.0f, y + h - 6.0f};
        const bool hov = (mouse_x_ >= r.left && mouse_x_ <= r.right && mouse_y_ >= r.top && mouse_y_ <= r.bottom);
        const core::RgbaColor fill = active ? th.colors.selection_bg : (hov ? th.colors.hover_bg : th.colors.surface);
        draw_rect_themed(rt_, br, th, r, th.metrics.button_radius, fill, active ? &th.colors.accent : &th.colors.border);
        draw_vector_icon(br, icon, r.left + 9.0f, r.top + (r.bottom - r.top - 16.0f) * 0.5f, 16.0f, th.colors.text_primary);
        hit_zones_.push_back({kind, r.left, r.top, 34.0f, r.bottom - r.top, 0, {}, false, 0});
        ux += 38.0f;
    };
    // §13: ONE View button opens a picker (Details / List / Grid / Tiles) — no more mystery cycle button.
    {
        const float ux0 = ux;
        const D2D1_RECT_F vr{ux0, y + 6.0f, ux0 + 34.0f, y + h - 6.0f};
        const bool hov = (mouse_x_ >= vr.left && mouse_x_ <= vr.right && mouse_y_ >= vr.top && mouse_y_ <= vr.bottom);
        const char* cur_icon = (focused_now.view_mode == core::ViewMode::Details) ? "view_details"
                             : (focused_now.view_mode == core::ViewMode::List)    ? "view_list"
                             : (focused_now.view_mode == core::ViewMode::Grid)    ? "view_grid" : "view_tiles";
        draw_rect_themed(rt_, br, th, vr, th.metrics.button_radius,
                         (view_dropdown_open_ ? th.colors.selection_bg : (hov ? th.colors.hover_bg : th.colors.surface)),
                         (view_dropdown_open_ ? &th.colors.accent : &th.colors.border));
        draw_vector_icon(br, cur_icon, vr.left + 9.0f, vr.top + (vr.bottom - vr.top - 16.0f) * 0.5f, 16.0f, th.colors.text_primary);
        hit_zones_.push_back({HitZone::Kind::ViewMenuBtn, vr.left, vr.top, 34.0f, vr.bottom - vr.top, 0, {}, false, 0});
        view_btn_rect_ = ViewBtnRect{vr.left, vr.top, vr.right, vr.bottom};
        ux += 38.0f;
    }
    draw_icon_btn("dual_pane",    HitZone::Kind::DualPaneButton, vm_.is_dual_pane());
    draw_icon_btn("filter",       HitZone::Kind::FilterDropdownBtn, filter_dropdown_open_);
    {
        const float ux0 = ux;
        const D2D1_RECT_F rr{ux0, y + 6.0f, ux0 + 34.0f, y + h - 6.0f};
        const bool hov = (mouse_x_ >= rr.left && mouse_x_ <= rr.right && mouse_y_ >= rr.top && mouse_y_ <= rr.bottom);
        const core::RgbaColor fill = sort_menu_open_ ? th.colors.selection_bg : (hov ? th.colors.hover_bg : th.colors.surface);
        draw_rect_themed(rt_, br, th, rr, th.metrics.button_radius, fill, sort_menu_open_ ? &th.colors.accent : &th.colors.border);
        draw_vector_icon(br, "sort", rr.left + 9.0f, rr.top + (rr.bottom - rr.top - 16.0f) * 0.5f, 16.0f, th.colors.text_primary);
        hit_zones_.push_back({HitZone::Kind::SortMenuBtn, rr.left, rr.top, 34.0f, rr.bottom - rr.top, 0, {}, false, 0});
        sort_btn_rect_ = SortBtnRect{rr.left, rr.top, rr.right, rr.bottom};
        ux = ux0 + 38.0f;
    }
    draw_icon_btn("panel_right",  HitZone::Kind::PanelToggleBtn, vm_.env().settings().show_preview_pane);
    draw_icon_btn("gear",         HitZone::Kind::SettingsButton, false);

    br->Release();
}

void MainWindow::render_sidebar(float x, float y, float w, float h) {
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.sidebar), &br);
    if (!br) return;

    rt_->FillRectangle({x, y, x + w, y + h}, br);
    br->SetColor(to_d2d(th.colors.border));
    rt_->DrawLine({x + w - 1, y}, {x + w - 1, y + h}, br, 1.0f);

    float cy = y + 10.0f;
    auto& groups = const_cast<std::vector<vm::SidebarGroup>&>(vm_.sidebar_groups());
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const auto& grp = groups[gi];
        if (cy + 24.0f > y + h) break;

        float hdr_x = x + 12.0f;
        if (!grp.icon.empty()) {
            draw_vector_icon(br, grp.icon, x + 10.0f, cy + 2.0f, 17.0f, th.colors.text_muted);
            hdr_x = x + 34.0f;
        }
        const std::string hdr = (grp.collapsed ? "> " : "v ") + grp.title;
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_muted, hdr, {hdr_x, cy, x + w - 8.0f, cy + 22.0f});
        hit_zones_.push_back({HitZone::Kind::SidebarGroupToggle, x, cy, w, 22.0f, gi, {}, false, 0});
        cy += 24.0f;

        if (grp.collapsed) continue;
        for (const auto& node : grp.nodes) {
            const float row_h = ((node.used_ratio >= 0.0) ? 42.0f : 28.0f) * density_scale();
            if (cy + row_h > y + h) break;

            const bool active = (vm_.focused_pane().current_path == node.target_path);
            const D2D1_RECT_F nr{x + 6.0f, cy, x + w - 8.0f, cy + row_h - 2.0f};
            if (active) {
                draw_rect_themed(rt_, br, th, nr, th.metrics.button_radius, th.colors.selection_bg, &th.colors.accent);
            } else if (mouse_x_ >= nr.left && mouse_x_ <= nr.right && mouse_y_ >= nr.top && mouse_y_ <= nr.bottom) {
                draw_rect_themed(rt_, br, th, nr, th.metrics.button_radius, th.colors.hover_bg);
            }

            draw_vector_icon(br, node.icon, nr.left + 8.0f, nr.top + 6.0f, 14.0f,
                             file_icon_tint(active ? th.colors.accent : th.colors.text_secondary));
            draw_utf8_text(rt_, active ? fmt_bold_ : fmt_body_, br, th.colors.text_primary,
                           node.label, {nr.left + 28.0f, nr.top + 2.0f, nr.right - 8.0f, nr.top + 24.0f});

            if (node.used_ratio >= 0.0) {
                const D2D1_RECT_F track{nr.left + 28.0f, nr.top + 27.0f, nr.right - 10.0f, nr.top + 32.5f};
                draw_rect_themed(rt_, br, th, track, 2.5f, th.colors.surface_alt);
                const float fill_w = (track.right - track.left) * static_cast<float>(std::clamp(node.used_ratio, 0.0, 1.0));
                const core::RgbaColor bar_col = (node.used_ratio > 0.9) ? th.colors.danger : th.colors.accent;
                draw_rect_themed(rt_, br, th, {track.left, track.top, track.left + fill_w, track.bottom}, 2.5f, bar_col);
            }

            hit_zones_.push_back({HitZone::Kind::SidebarNode, nr.left, nr.top, nr.right - nr.left, row_h, 0, node.target_path, false, 0});
            cy += row_h;
        }
        cy += 8.0f;
    }

    br->Release();
}

void MainWindow::render_home_view(float x, float y, float w, float h) {
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.background), &br);
    if (!br) return;

    rt_->PushAxisAlignedClip({x, y, x + w, y + h}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float cy = y + 20.0f;
    draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, "Home", {x + 24.0f, cy, x + 360.0f, cy + 32.0f});

    const D2D1_RECT_F open_btn{x + w - 164.0f, cy + 2.0f, x + w - 24.0f, cy + 32.0f};
    draw_rect_themed(rt_, br, th, open_btn, th.metrics.button_radius, th.colors.accent);
    draw_utf8_text(rt_, fmt_bold_, br, {255, 255, 255, 255}, "Open Folder...", {open_btn.left + 18.0f, open_btn.top, open_btn.right, open_btn.bottom});
    hit_zones_.push_back({HitZone::Kind::HomeOpenFolderBtn, open_btn.left, open_btn.top, 140.0f, 30.0f, 0, {}, false, 0});
    // §16: secondary "Customize" button — reorder/pin/unpin the cards below.
    const D2D1_RECT_F cust_btn{x + w - 276.0f, cy + 2.0f, x + w - 176.0f, cy + 32.0f};
    draw_rect_themed(rt_, br, th, cust_btn, th.metrics.button_radius, th.colors.surface_alt, &th.colors.border);
    draw_vector_icon(br, "gear", cust_btn.left + 10.0f, cust_btn.top + 7.0f, 16.0f, th.colors.text_secondary);
    draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Customize", {cust_btn.left + 32.0f, cust_btn.top, cust_btn.right, cust_btn.bottom});
    hit_zones_.push_back({HitZone::Kind::HomeCustomizeBtn, cust_btn.left, cust_btn.top, 100.0f, 30.0f, 0, {}, false, 0});
    cy += 44.0f;

    draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_secondary, "Quick Access", {x + 24.0f, cy, x + w, cy + 24.0f});
    cy += 28.0f;

    float cx = x + 24.0f;
    for (const auto& q : vm_.ordered_home_cards()) {
        const float cw = 158.0f, ch = 54.0f;
        if (cx + cw > x + w - 20.0f) {
            cx = x + 24.0f;
            cy += ch + 10.0f;
        }
        const D2D1_RECT_F card{cx, cy, cx + cw, cy + ch};
        draw_rect_themed(rt_, br, th, card, th.metrics.corner_radius, th.colors.surface, &th.colors.border);
        draw_vector_icon(br, q.icon, card.left + 12.0f, card.top + 11.0f, 15.0f, file_icon_tint(th.colors.accent));
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, q.label, {card.left + 33.0f, card.top + 6.0f, card.right - 8.0f, card.top + 30.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, q.is_cloud ? "Cloud Folder" : "Known Folder",
                       {card.left + 33.0f, card.top + 28.0f, card.right - 8.0f, card.bottom - 4.0f});
        hit_zones_.push_back({HitZone::Kind::HomeCard, card.left, card.top, cw, ch, 0, q.target_path, false, 0});
        cx += cw + 12.0f;
    }
    cy += 72.0f;

    draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_secondary, "Devices and Drives", {x + 24.0f, cy, x + w, cy + 24.0f});
    cy += 28.0f;
    cx = x + 24.0f;
    for (const auto& d : vm_.drives()) {
        const float cw = 248.0f, ch = 72.0f;
        if (cx + cw > x + w - 20.0f) {
            cx = x + 24.0f;
            cy += ch + 10.0f;
        }
        const D2D1_RECT_F card{cx, cy, cx + cw, cy + ch};
        draw_rect_themed(rt_, br, th, card, th.metrics.corner_radius, th.colors.surface, &th.colors.border);

        // §2.5 Drive usage ring + progress bar
        const float rcx = card.left + 24.0f, rcy = card.top + 36.0f;
        br->SetColor(to_d2d(th.colors.surface_alt));
        rt_->DrawEllipse(D2D1::Ellipse({rcx, rcy}, 13.0f, 13.0f), br, 3.0f);
        br->SetColor(to_d2d(d.used_ratio() > 0.9 ? th.colors.danger : th.colors.accent));
        rt_->DrawEllipse(D2D1::Ellipse({rcx, rcy}, 9.0f, 9.0f), br, 2.0f);

        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, d.label, {card.left + 46.0f, card.top + 7.0f, card.right - 10.0f, card.top + 27.0f});
        const D2D1_RECT_F bar{card.left + 46.0f, card.top + 33.0f, card.right - 14.0f, card.top + 40.0f};
        draw_rect_themed(rt_, br, th, bar, 3.5f, th.colors.surface_alt);
        const float fw = (bar.right - bar.left) * static_cast<float>(std::clamp(d.used_ratio(), 0.0, 1.0));
        draw_rect_themed(rt_, br, th, {bar.left, bar.top, bar.left + fw, bar.bottom}, 3.5f, th.colors.accent);

        const std::string sub = core::FileEntry::format_bytes(d.free_bytes) + " free of " + core::FileEntry::format_bytes(d.total_bytes);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, sub, {card.left + 46.0f, card.top + 44.0f, card.right - 10.0f, card.bottom - 4.0f});
        hit_zones_.push_back({HitZone::Kind::HomeCard, card.left, card.top, cw, ch, 0, d.root_path, false, 0});
        cx += cw + 12.0f;
    }
    cy += 88.0f;

    if (!vm_.env().settings().recent_folders.empty()) {
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_secondary, "Recent Folders", {x + 24.0f, cy, x + w, cy + 24.0f});
        cy += 26.0f;
        for (size_t i = 0; i < std::min<size_t>(6, vm_.env().settings().recent_folders.size()); ++i) {
            if (cy + 28.0f > y + h) break;
            const auto& rf = vm_.env().settings().recent_folders[i];
            const D2D1_RECT_F rr{x + 24.0f, cy, x + w - 24.0f, cy + 26.0f};
            draw_rect_themed(rt_, br, th, rr, 4.0f, th.colors.surface);
            draw_vector_icon(br, "folder", rr.left + 10.0f, rr.top + 5.0f, 15.0f, file_icon_tint(th.colors.accent));
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, rf, {rr.left + 32.0f, rr.top, rr.right - 12.0f, rr.bottom});
            hit_zones_.push_back({HitZone::Kind::HomeCard, rr.left, rr.top, rr.right - rr.left, 26.0f, i, rf, false, 0});
            cy += 30.0f;
        }
    }

    rt_->PopAxisAlignedClip();
    br->Release();
}

void MainWindow::render_pane(vm::TabState& pane, bool is_right_pane, float x, float y, float w, float h) {
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.background), &br);
    if (!br) return;

    rt_->PushAxisAlignedClip({x, y, x + w, y + h}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // §16 FIX: clamp scroll to the real content height every frame (wheel overshoot at list end
    // produced an infinite-looking scroll / blank rows).
    {
        const float cell_w0 = (pane.view_mode == core::ViewMode::Grid) ? 140.0f
                            : (pane.view_mode == core::ViewMode::Tiles) ? 230.0f : 0.0f;
        const size_t cols0 = (cell_w0 > 0.0f) ? std::max<size_t>(1, static_cast<size_t>(std::floor((w - 16.0f) / cell_w0))) : 1;
        const float row_h0 = (cell_w0 > 0.0f) ? 114.0f : th.metrics.row_height * density_scale();
        const float list_h0 = h - ((pane.view_mode == core::ViewMode::Details) ? 28.0f : 0.0f);
        const double rows = std::ceil(pane.items.size() / static_cast<double>(cols0));
        const float max_scroll = std::max(0.0f, static_cast<float>(rows) * row_h0 - std::max(0.0f, list_h0));
        pane.scroll_y = std::clamp(pane.scroll_y, 0.0f, max_scroll);
    }

    float list_y = y;
    float list_h = h;

    if (pane.view_mode == core::ViewMode::Details) {
        const float hdr_h = 28.0f;
        draw_rect_themed(rt_, br, th, {x, y, x + w, y + hdr_h}, 0.0f, th.colors.surface, &th.colors.border);
        const auto eff_cols = effective_columns(pane);
        float col_x = x + 12.0f;
        for (size_t ci = 0; ci < eff_cols.size(); ++ci) {
            const auto& col = eff_cols[ci];
            if (!col.visible) continue;
            std::string title = col.title;
            if (pane.sort_spec.column_id == col.id) {
                title += pane.sort_spec.ascending ? " ^" : " v";
            }
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_secondary, title,
                           {col_x, y, col_x + col.width - 6.0f, y + hdr_h});
            hit_zones_.push_back({HitZone::Kind::ColumnHeader, col_x, y, static_cast<float>(col.width), hdr_h, ci, col.id, is_right_pane, 0});
            col_x += col.width;
        }
        list_y += hdr_h;
        list_h = std::max(0.0f, list_h - hdr_h);
    }

    const bool is_grid = (pane.view_mode == core::ViewMode::Grid || pane.view_mode == core::ViewMode::Tiles);
    const float cell_w = (pane.view_mode == core::ViewMode::Grid) ? 140.0f : 230.0f;
    const size_t cols_per_row = is_grid ? std::max<size_t>(1, static_cast<size_t>(std::floor((w - 16.0f) / cell_w))) : 1;
    const float row_h = is_grid ? 114.0f : th.metrics.row_height * density_scale();

    const auto slice = core::FileListEngine::compute_virtual_slice(
        pane.items.size(), pane.scroll_y, list_h, row_h, cols_per_row);

    for (size_t idx = slice.first_index; idx < slice.end_index; ++idx) {
        const auto& entry = pane.items[idx];
        const size_t rel = idx - slice.first_index;
        const size_t r_idx = rel / cols_per_row;
        const size_t c_idx = rel % cols_per_row;

        const float rx = is_grid ? (x + 8.0f + static_cast<float>(c_idx) * cell_w) : (x + 4.0f);
        const float ry = list_y + slice.first_row_offset_px + static_cast<float>(r_idx) * row_h;
        const float rw = is_grid ? (cell_w - 6.0f) : (w - 14.0f);
        const D2D1_RECT_F rrect{rx, ry, rx + rw, ry + row_h - 1.0f};

        const bool selected = pane.selected_indices.count(idx) > 0;
        const bool modal_up = vm_.is_context_menu_open()
            || vm_.active_overlay() != vm::ActiveOverlay::None
            || vm_.is_customize_mode();
        const bool hovered  = !modal_up
            && mouse_x_ >= rrect.left && mouse_x_ <= rrect.right && mouse_y_ >= rrect.top && mouse_y_ <= rrect.bottom;

        if (selected) {
            draw_rect_themed(rt_, br, th, rrect, th.metrics.button_radius, th.colors.selection_bg, &th.colors.accent);
        } else if (hovered) {
            draw_rect_themed(rt_, br, th, rrect, th.metrics.button_radius, th.colors.hover_bg);
        }

        if (is_grid) {
            // §2.5: Real image/video thumbnails + 2x2 folder media composites in Grid view!
            shell::RgbaIconBitmap thumb_bmp;
            bool got_bmp = false;
            if (entry.is_directory && vm_.env().settings().folder_composite_thumbnails && entry.full_path.find("://") == std::string::npos) {
                got_bmp = vm_.thumbnails().try_get_or_request_thumbnail_async(entry.full_path, 64, thumb_bmp, shell::ThumbnailPriority::Visible, true);
            } else if (!entry.is_directory && entry.full_path.find("://") == std::string::npos) {
                got_bmp = vm_.thumbnails().try_get_or_request_thumbnail_async(entry.full_path, 72, thumb_bmp, shell::ThumbnailPriority::Visible, false);
            }

            if (got_bmp) {
                draw_bgra_bitmap(thumb_bmp, {rrect.left + (rw - 56.0f) * 0.5f, rrect.top + 6.0f, rrect.left + (rw + 56.0f) * 0.5f, rrect.top + 62.0f});
            } else {
                shell::RgbaIconBitmap large_ico;
                if (vm_.thumbnails().get_icon_fast_or_async(entry.full_path, entry.is_directory, true, vm_.env().settings().icon_set, file_icon_tint(th.colors.accent), large_ico, vm_.env().settings().icon_recolor_enabled) && large_ico.width > 0) {
                    draw_bgra_bitmap(large_ico, {rrect.left + (rw - 44.0f) * 0.5f, rrect.top + 10.0f, rrect.left + (rw + 44.0f) * 0.5f, rrect.top + 54.0f});
                } else {
                    draw_vector_icon(br, entry.is_directory ? "folder" : "file",
                                     rrect.left + (rw - 30.0f) * 0.5f, rrect.top + 16.0f, 30.0f,
                                     file_icon_tint(entry.is_directory ? th.colors.accent : th.colors.text_secondary));
                }
            }

            std::string display_name = entry.name;
            if (!vm_.env().settings().show_file_extensions && !entry.is_directory) {
                const size_t dot = display_name.find_last_of('.');
                if (dot != std::string::npos && dot > 0) display_name = display_name.substr(0, dot);
            }
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary,
                           display_name,
                           {rrect.left + 6.0f, rrect.top + 66.0f, rrect.right - 6.0f, rrect.top + 88.0f});
            {
                std::string sub = entry.is_directory ? "Folder" : entry.formatted_size();
                if (pane.in_search_mode) {
                    const std::string parent = core::PathUtils::parent_path(entry.full_path);
                    sub = parent.empty() ? entry.full_path : parent;
                    if (sub.size() > 46) sub = "..." + sub.substr(sub.size() - 43); // keep the tail (closest folder)
                }
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                               sub,
                               {rrect.left + 6.0f, rrect.top + 88.0f, rrect.right - 6.0f, rrect.bottom - 4.0f});
            }
        } else {
            // Details / List view: real cached BGRA shell icon + overlays (`SHGFI_ADDOVERLAYS`) — zero emoji!
            shell::RgbaIconBitmap ico;
            if (vm_.thumbnails().get_icon_fast_or_async(entry.full_path, entry.is_directory, false, vm_.env().settings().icon_set, file_icon_tint(th.colors.accent), ico, vm_.env().settings().icon_recolor_enabled) && ico.width > 0) {
                const float iy = rrect.top + (row_h - 16.0f) * 0.5f;
                draw_bgra_bitmap(ico, {x + 12.0f, iy, x + 28.0f, iy + 16.0f});
            } else {
                draw_vector_icon(br, entry.is_directory ? "folder" : "file",
                                 x + 12.0f, rrect.top + (row_h - 15.0f) * 0.5f, 15.0f,
                                 file_icon_tint(entry.is_directory ? th.colors.accent : th.colors.text_secondary));
            }

            const auto eff_cols2 = effective_columns(pane);
            float col_x = x + 12.0f;
            for (const auto& col : eff_cols2) {
                if (!col.visible) continue;
                std::string cell;
                float text_pad = 0.0f;
                const bool renaming_this = (col.id == "name") && pane.is_renaming && pane.rename_index == idx;
                if (col.id == "name") {
                    text_pad = 22.0f;
                    std::string dn = entry.name;
                    if (!vm_.env().settings().show_file_extensions && !entry.is_directory) {
                        const size_t dot = dn.find_last_of('.');
                        if (dot != std::string::npos && dot > 0) dn = dn.substr(0, dot);
                    }
                    cell = dn;
                } else if (col.id == "size") cell = entry.formatted_size();
                else if (col.id == "type") cell = entry.type_label;
                else if (col.id == "modified") cell = entry.formatted_modified();
                else if (col.id == "created") cell = entry.formatted_created();
                else if (col.id == "attributes") cell = entry.formatted_attributes();
                else if (col.id == "extension") cell = entry.extension;
                else if (col.id == "path") {
                    if (pane.in_search_mode) {
                        const std::string parent = core::PathUtils::parent_path(entry.full_path);
                        cell = parent.empty() ? entry.full_path : parent; // show WHERE the result lives
                    } else {
                        cell = entry.full_path;
                    }
                }
                else {
                    cell = vm_.plugin_host().compute_column_cell(col.id, entry.full_path, entry.is_directory);
                }

                if (renaming_this) {
                    // §2 (v0.0.6): real single-line editor — selection highlight + caret, codepoint-safe.
                    const float tx0 = col_x + text_pad, tx1 = col_x + col.width - 8.0f;
                    const float ty0 = rrect.top + 2.0f, ty1 = rrect.bottom - 2.0f;
                    draw_rect_themed(rt_, br, th, {tx0 - 4.0f, ty0, tx1, ty1}, 3.0f, th.colors.surface_alt, &th.colors.accent);
                    const std::string& buf = pane.rename_buffer;
                    const size_t cur = std::min(pane.rename_cursor, buf.size());
                    const size_t anchor = pane.rename_sel_anchor;
                    const bool has_sel = anchor != SIZE_MAX && anchor != cur;
                    size_t sel_a = 0, sel_b = 0;
                    if (has_sel) { sel_a = std::min(anchor, cur); sel_b = std::max(anchor, cur); }
                    const float pre_w = measure_text_width(fmt_body_, std::string_view(buf).substr(0, cur));
                    if (has_sel) {
                        const float sx0 = tx0 + measure_text_width(fmt_body_, std::string_view(buf).substr(0, sel_a));
                        const float sx1 = tx0 + measure_text_width(fmt_body_, std::string_view(buf).substr(0, sel_b));
                        br->SetColor(to_d2d(th.colors.selection_bg));
                        rt_->FillRectangle({sx0, ty0 + 2.0f, std::min(sx1, tx1), ty1 - 2.0f}, br);
                    }
                    draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, buf, {tx0, ty0, tx1, ty1});
                    const float caret_x = std::min(tx0 + pre_w, tx1 - 2.0f);
                    br->SetColor(to_d2d(th.colors.accent));
                    rt_->DrawLine({caret_x, ty0 + 2.0f}, {caret_x, ty1 - 2.0f}, br, 1.6f);
                    rename_cell_rect_ = RenameCellRect{tx0, rrect.top, tx1, rrect.bottom};
                } else {
                    draw_utf8_text(
                        rt_, (col.id == "name") ? fmt_body_ : fmt_small_, br,
                        (col.id == "name") ? th.colors.text_primary : th.colors.text_secondary,
                        cell, {col_x + text_pad, rrect.top, col_x + col.width - 8.0f, rrect.bottom});
                }
                col_x += col.width;
                if (pane.view_mode == core::ViewMode::List) break;
            }
        }

        hit_zones_.push_back({HitZone::Kind::FileRow, rrect.left, rrect.top, rw, row_h, idx, {}, is_right_pane, 0});
    }

    if (slice.total_content_height_px > list_h && list_h > 20.0f) {
        const float ratio = list_h / slice.total_content_height_px;
        const float thumb_h = std::max(24.0f, list_h * ratio);
        const float max_scroll = slice.total_content_height_px - list_h;
        const float thumb_y = list_y + (pane.scroll_y / max_scroll) * (list_h - thumb_h);
        // §12 (v0.0.6): the scroller is grabbable now — generous 12px hit zones + track page-jump.
        const bool sb_hov = (mouse_x_ >= x + w - 13.0f && mouse_x_ <= x + w && mouse_y_ >= thumb_y && mouse_y_ <= thumb_y + thumb_h);
        if (scrollbar_drag_ || sb_hov) {
            draw_rect_themed(rt_, br, th, {x + w - 8.0f, thumb_y, x + w - 2.0f, thumb_y + thumb_h}, 3.0f, th.colors.accent);
        } else {
            draw_rect_themed(rt_, br, th, {x + w - 7.0f, thumb_y, x + w - 2.0f, thumb_y + thumb_h}, 3.0f, th.colors.text_muted);
        }
        const size_t sb_idx = is_right_pane ? 1u : 0u;
        hit_zones_.push_back({HitZone::Kind::ScrollThumb, x + w - 13.0f, thumb_y, 13.0f, thumb_h, sb_idx, {}, is_right_pane, 0});
        hit_zones_.push_back({HitZone::Kind::ScrollTrackBtn, x + w - 13.0f, list_y, 13.0f, thumb_y - list_y, sb_idx, "up", is_right_pane, 0});
        hit_zones_.push_back({HitZone::Kind::ScrollTrackBtn, x + w - 13.0f, thumb_y + thumb_h, 13.0f, (list_y + list_h) - (thumb_y + thumb_h), sb_idx, "down", is_right_pane, 0});
        scroll_metrics_[sb_idx] = ScrollMetrics{list_y, list_h, slice.total_content_height_px, thumb_h, max_scroll, x + w - 13.0f};
    }

    rt_->PopAxisAlignedClip();

    // §20: dual-pane focus affordance — the focused pane gets a persistent accent outline.
    if (vm_.is_dual_pane()) {
        const bool this_focused = (is_right_pane == vm_.is_right_pane_focused());
        const core::RgbaColor bc = this_focused ? th.colors.accent : th.colors.border;
        ID2D1SolidColorBrush* fbr = nullptr;
        if (rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0), &fbr) == S_OK && fbr) {
            fbr->SetColor(to_d2d(bc));
            rt_->DrawRectangle({x + 1.0f, y + 1.0f, x + w - 1.0f, y + h - 1.0f}, fbr, this_focused ? 2.0f : 1.0f);
            fbr->Release();
        }
    }
    br->Release();
}

void MainWindow::render_preview_pane(float x, float y, float w, float h) {
    // §17 (v0.0.7): the floating Quick View window was REMOVED. This right-hand Info/Preview
    // panel IS the preview — every preview type (folder contents, archives, binary summaries,
    // zoomable images, selectable text, LRC, audio/video transport) renders right here.
    preview_pane_rect_ = D2D1_RECT_F{x, y, x + w, y + h};
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.surface), &br);
    if (!br) return;

    rt_->FillRectangle({x, y, x + w, y + h}, br);
    br->SetColor(to_d2d(th.colors.border));
    rt_->DrawLine({x, y}, {x, y + h}, br, 1.0f);

    const auto& pv = vm_.current_preview();
    // Default: no text stage (stamped only for text-like previews below)
    qv_text_stage_ = QVTextStage{};

    // §15: explicit close button (persistent hide; Space / Alt+P toggles back)
    const D2D1_RECT_F pclose{x + w - 30.0f, y + 10.0f, x + w - 8.0f, y + 30.0f};
    {
        const bool hov = (mouse_x_ >= pclose.left && mouse_x_ <= pclose.right && mouse_y_ >= pclose.top && mouse_y_ <= pclose.bottom);
        draw_rect_themed(rt_, br, th, pclose, 4.0f, hov ? th.colors.hover_bg : th.colors.surface_alt, &th.colors.border);
        const float cxp = (pclose.left + pclose.right) * 0.5f, cyp = (pclose.top + pclose.bottom) * 0.5f;
        br->SetColor(to_d2d(th.colors.text_primary));
        rt_->DrawLine({cxp - 4.0f, cyp - 4.0f}, {cxp + 4.0f, cyp + 4.0f}, br, 1.3f);
        rt_->DrawLine({cxp + 4.0f, cyp - 4.0f}, {cxp - 4.0f, cyp + 4.0f}, br, 1.3f);
        hit_zones_.push_back({HitZone::Kind::PreviewPaneClose, pclose.left, pclose.top, 22.0f, 20.0f, 0, {}, false, 0});
    }

    if (pv.type == core::PreviewType::None) {
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_muted,
                       "Select a file or folder to preview it here",
                       {x + 16.0f, y + 24.0f, x + w - 16.0f, y + 56.0f});
        br->Release();
        return;
    }

    float cy = y + 14.0f;
    draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, pv.title, {x + 14.0f, cy, x + w - 40.0f, cy + 24.0f});
    cy += 24.0f;
    draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, pv.subtitle, {x + 14.0f, cy, x + w - 14.0f, cy + 20.0f});
    cy += 26.0f;

    const bool is_media = (pv.type == core::PreviewType::Video || pv.type == core::PreviewType::AudioVideo ||
                           pv.type == core::PreviewType::Audio);
    const bool video_pane_ok = (pv.type == core::PreviewType::Video || pv.type == core::PreviewType::AudioVideo)
        && vm_.env().settings().preview_video;
    const bool audio_pane_ok = (pv.type == core::PreviewType::Audio || pv.type == core::PreviewType::AudioVideo);
    const bool image_pane_ok = (pv.type == core::PreviewType::Image) && vm_.env().settings().preview_images;
    auto& qv = vm_.quick_view();

    // ---------- Image (zoomable via wheel / +/-, pan via drag? keep wheel-zoom + pan offsets) ----------
    if (image_pane_ok && !pv.image_path.empty()) {
        shell::RgbaIconBitmap bmp;
        if (vm_.thumbnails().try_get_or_request_thumbnail_async(pv.image_path, 512, bmp, shell::ThumbnailPriority::Visible, false) && bmp.width > 0 && bmp.height > 0) {
            const D2D1_RECT_F stage{x + 14.0f, cy, x + w - 14.0f, y + h - 56.0f};
            rt_->PushAxisAlignedClip(stage, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            const float fit = std::min(stage.right - stage.left, stage.bottom - stage.top) /
                              static_cast<float>(std::max(bmp.width, bmp.height));
            const float dw = static_cast<float>(bmp.width) * fit * qv.image_zoom;
            const float dh = static_cast<float>(bmp.height) * fit * qv.image_zoom;
            const float ix = (stage.left + stage.right - dw) * 0.5f + qv.image_pan_x;
            const float iy = (stage.top + stage.bottom - dh) * 0.5f + qv.image_pan_y;
            draw_bgra_bitmap(bmp, {ix, iy, ix + dw, iy + dh});
            rt_->PopAxisAlignedClip();
            cy = stage.bottom + 4.0f;
            // zoom footer row
            const float fy = y + h - 46.0f;
            char zlbl[48];
            std::snprintf(zlbl, sizeof(zlbl), "Zoom: %d%% (mouse wheel)", static_cast<int>(qv.image_zoom * 100.0f));
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, zlbl,
                           {x + 14.0f, fy, x + w - 104.0f, fy + 26.0f});
            const D2D1_RECT_F zm_out{x + w - 100.0f, fy, x + w - 60.0f, fy + 26.0f};
            const D2D1_RECT_F zm_in {x + w - 54.0f,  fy, x + w - 14.0f, fy + 26.0f};
            draw_rect_themed(rt_, br, th, zm_out, 4.0f, th.colors.surface_alt, &th.colors.border);
            draw_rect_themed(rt_, br, th, zm_in,  4.0f, th.colors.surface_alt, &th.colors.border);
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "  -", zm_out);
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "  +", zm_in);
            hit_zones_.push_back({HitZone::Kind::PreviewZoomOut, zm_out.left, zm_out.top, 40.0f, 26.0f, 0, {}, false, 0});
            hit_zones_.push_back({HitZone::Kind::PreviewZoomIn,  zm_in.left,  zm_in.top,  40.0f, 26.0f, 0, {}, false, 0});
        }
    } else if (pv.type == core::PreviewType::Image && !vm_.env().settings().preview_images) {
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_muted,
                       "Image preview disabled in Settings (previewImages).",
                       {x + 16.0f, cy, x + w - 16.0f, cy + 40.0f});
    }

    // ---------- Video (MCI child window paints into a stage) ----------
    if (pv.type == core::PreviewType::Video || (pv.type == core::PreviewType::AudioVideo && pv.audio_waveform.empty())) {
        const D2D1_RECT_F stage{x + 14.0f, cy, x + w - 14.0f, cy + 190.0f};
        draw_rect_themed(rt_, br, th, stage, 4.0f, th.colors.background, &th.colors.border);
        if (!video_pane_ok) {
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_muted,
                           "Video preview disabled in Settings (previewVideo).",
                           {stage.left + 16.0f, stage.top + 20.0f, stage.right - 16.0f, stage.top + 48.0f});
            close_panel_media();
        } else if (media_open_failed_) {
            sync_panel_media(stage);
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary,
                           "Video codec unsupported on this PC",
                           {stage.left + 16.0f, stage.top + 14.0f, stage.right - 16.0f, stage.top + 40.0f});
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                           "Tried the built-in Windows MCI decoder. Install a codec or open the file in your default player.",
                           {stage.left + 16.0f, stage.top + 42.0f, stage.right - 16.0f, stage.top + 90.0f});
        } else {
            sync_panel_media(stage);
            if (!quickview_media_.is_open()) {
                draw_utf8_text(rt_, fmt_body_, br, th.colors.text_muted, "Loading video...",
                               {stage.left + 16.0f, stage.top + 18.0f, stage.right - 16.0f, stage.top + 44.0f});
            }
        }
        cy = stage.bottom + 10.0f;
    }

    // ---------- Audio waveform ----------
    if ((pv.type == core::PreviewType::Audio || pv.type == core::PreviewType::AudioVideo)
        && vm_.env().settings().preview_audio_waveform && !pv.audio_waveform.empty()) {
        const float wx = x + 14.0f, ww = w - 28.0f, wh = 56.0f;
        draw_rect_themed(rt_, br, th, {wx, cy, wx + ww, cy + wh}, 4.0f, th.colors.background, &th.colors.border);
        br->SetColor(to_d2d(th.colors.accent));
        const float step = ww / static_cast<float>(pv.audio_waveform.size());
        for (size_t i = 0; i < pv.audio_waveform.size(); ++i) {
            const float amp = std::max(2.0f, pv.audio_waveform[i] * (wh * 0.44f));
            const float bx  = wx + static_cast<float>(i) * step + 1.0f;
            rt_->DrawLine({bx, cy + wh * 0.5f - amp}, {bx, cy + wh * 0.5f + amp}, br, std::max(1.2f, step - 1.5f));
        }
        cy += wh + 10.0f;
    } else if (audio_pane_ok && pv.audio_waveform.empty() && vm_.env().settings().preview_audio_waveform) {
        // No waveform data (e.g. unsupported container) — keep space minimal
    }

    // ---------- Transport (audio / video): play, time, scrub, mute, volume ----------
    if (is_media) {
        const std::string ppath = vm_.preview_target_path();
        const bool panel_media_open = quickview_media_.is_open() && !panel_media_path_.empty() && panel_media_path_ == ppath;
        const bool is_playing = panel_media_open && quickview_media_.is_playing();
        if (qv.media_volume <= 0.0f) qv.media_volume = 0.85f;
        const float ty = cy + 2.0f;

        const D2D1_RECT_F pp{x + 14.0f, ty, x + 50.0f, ty + 30.0f};
        draw_rect_themed(rt_, br, th, pp, 4.0f, th.colors.accent, &th.colors.border);
        draw_vector_icon(br, is_playing ? "pause" : "play", pp.left + 10.0f, pp.top + 7.0f, 15.0f, core::RgbaColor{255, 255, 255, 255});
        hit_zones_.push_back({HitZone::Kind::PreviewPlayPause, pp.left, pp.top, 36.0f, 30.0f, 0, {}, false, 0});

        const uint64_t pos_ms = panel_media_open ? quickview_media_.position_ms() : 0;
        const uint64_t len_ms = panel_media_open ? quickview_media_.duration_ms() : 0;
        char tbuf[64];
        std::snprintf(tbuf, sizeof(tbuf), "%u:%02u / %u:%02u",
            static_cast<unsigned>((pos_ms / 1000) / 60), static_cast<unsigned>((pos_ms / 1000) % 60),
            static_cast<unsigned>((len_ms / 1000) / 60), static_cast<unsigned>((len_ms / 1000) % 60));
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, tbuf,
                       {pp.right + 6.0f, ty, pp.right + 104.0f, ty + 30.0f});

        // Mute toggle beside the time label, then vol - / vol + at the right edge
        const D2D1_RECT_F mute{pp.right + 112.0f, ty, pp.right + 142.0f, ty + 30.0f};
        draw_rect_themed(rt_, br, th, mute, 4.0f, qv.media_muted ? th.colors.selection_bg : th.colors.surface_alt, &th.colors.border);
        draw_vector_icon(br, qv.media_muted ? "mute" : "volume", mute.left + 8.0f, mute.top + 7.0f, 15.0f, th.colors.text_primary);
        hit_zones_.push_back({HitZone::Kind::PreviewMuteToggle, mute.left, mute.top, 30.0f, 30.0f, 0, {}, false, 0});
        const D2D1_RECT_F vdn2{x + w - 66.0f, ty, x + w - 40.0f, ty + 30.0f};
        const D2D1_RECT_F vup2{x + w - 40.0f, ty, x + w - 14.0f, ty + 30.0f};
        draw_rect_themed(rt_, br, th, vdn2, 4.0f, th.colors.surface_alt, &th.colors.border);
        draw_rect_themed(rt_, br, th, vup2, 4.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, " -", vdn2);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, " +", vup2);
        hit_zones_.push_back({HitZone::Kind::PreviewVolDown, vdn2.left, vdn2.top, 26.0f, 30.0f, 0, {}, false, 0});
        hit_zones_.push_back({HitZone::Kind::PreviewVolUp,   vup2.left, vup2.top, 26.0f, 30.0f, 0, {}, false, 0});

        // Scrub bar across the next line
        const float sy = ty + 38.0f;
        const D2D1_RECT_F scrub{x + 14.0f, sy, x + w - 14.0f, sy + 12.0f};
        draw_rect_themed(rt_, br, th, scrub, 4.0f, th.colors.surface_alt, &th.colors.border);
        const float ratio = panel_media_open && len_ms > 0
            ? std::clamp(static_cast<float>(pos_ms) / static_cast<float>(len_ms), 0.0f, 1.0f)
            : std::clamp(qv.video_scrub_ratio, 0.0f, 1.0f);
        const float fill = (scrub.right - scrub.left) * std::max(0.02f, ratio);
        draw_rect_themed(rt_, br, th, {scrub.left, scrub.top, scrub.left + fill, scrub.bottom}, 4.0f, th.colors.accent);
        hit_zones_.push_back({HitZone::Kind::PreviewScrubBar, scrub.left, sy - 4.0f, scrub.right - scrub.left, 20.0f, 0, {}, false, 0});
        char vol_lbl[40];
        std::snprintf(vol_lbl, sizeof(vol_lbl), "Vol %d%%", static_cast<int>(qv.media_volume * 100.0f + 0.5f));
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, vol_lbl,
                       {x + 14.0f, sy + 16.0f, x + w - 14.0f, sy + 34.0f});
        cy = sy + 40.0f;
    }

    // ---------- Binary summary (icon + PE metadata) ----------
    if (pv.type == core::PreviewType::BinarySummary) {
        shell::RgbaIconBitmap app_bmp;
        const std::string target = vm_.preview_target_path();
        bool got_app_icon = !target.empty() &&
            vm_.thumbnails().try_get_or_request_thumbnail_async(target, 48, app_bmp, shell::ThumbnailPriority::Visible, false) &&
            app_bmp.width > 0;
        float ay = cy + 4.0f;
        if (got_app_icon) {
            draw_bgra_bitmap(app_bmp, {x + 16.0f, ay, x + 16.0f + 48.0f, ay + 48.0f});
        }
        const float tx = x + (got_app_icon ? 76.0f : 16.0f);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary,
                       target.empty() ? pv.title : core::PathUtils::file_name(target),
                       {tx, ay, x + w - 16.0f, ay + 24.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                       pv.subtitle, {tx, ay + 24.0f, x + w - 16.0f, ay + 44.0f});
        ay += 58.0f;
        for (const auto& [k, v] : pv.metadata_kv) {
            if (ay + 18.0f > y + h - 44.0f) break;
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, k + ":  " + v, {x + 16.0f, ay, x + w - 12.0f, ay + 18.0f});
            ay += 18.0f;
        }
        if (!target.empty()) {
            const D2D1_RECT_F open_btn{x + 14.0f, y + h - 42.0f, x + 190.0f, y + h - 14.0f};
            draw_rect_themed(rt_, br, th, open_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Open with…",
                           {open_btn.left + 16.0f, open_btn.top, open_btn.right, open_btn.bottom});
            hit_zones_.push_back({HitZone::Kind::PreviewOpenExternal, open_btn.left, open_btn.top,
                                  open_btn.right - open_btn.left, 28.0f, 0, target, false, 0});
        }
        br->Release();
        return;
    }

    // ---------- Metadata kv (all types) ----------
    for (const auto& [k, v] : pv.metadata_kv) {
        if (cy + 18.0f >= y + h - 8.0f) break;
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, k + ": " + v,
                       {x + 14.0f, cy, x + w - 14.0f, cy + 18.0f});
        cy += 20.0f;
    }

    // ---------- Folder (scrollable contents) ----------
    if (pv.type == core::PreviewType::Folder && !pv.archive_entries.empty()) {
        const D2D1_RECT_F box{x + 12.0f, cy + 4.0f, x + w - 12.0f, y + h - 12.0f};
        draw_rect_themed(rt_, br, th, box, 4.0f, th.colors.background, &th.colors.border);
        float ly = box.top + 8.0f;
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_secondary, "Folder contents",
                       {box.left + 10.0f, ly, box.right - 10.0f, ly + 20.0f});
        ly += 24.0f;
        const float line_h = 16.5f;
        const int start_i = std::clamp(qv.text_scroll_line, 0,
                                       static_cast<int>(pv.archive_entries.size()) - 1);
        for (size_t i = static_cast<size_t>(start_i); i < pv.archive_entries.size() && ly + line_h < box.bottom - 4.0f;
             ++i, ly += line_h) {
            const std::string& line = pv.archive_entries[i];
            const bool is_dir = line.compare(0, 6, "[dir] ") == 0 || line.compare(7, 6, "[dir] ") == 0;
            draw_utf8_text(rt_, fmt_small_, br, is_dir ? th.colors.accent : th.colors.text_secondary,
                           line, {box.left + 10.0f, ly, box.right - 8.0f, ly + line_h});
        }
        const float sb_h = box.bottom - 4.0f - (box.top + 32.0f);
        if (sb_h > 20.0f && pv.archive_entries.size() > 1) {
            const size_t total = pv.archive_entries.size();
            const size_t max_start = total - 1;
            const size_t start = static_cast<size_t>(std::clamp(qv.text_scroll_line, 0, static_cast<int>(max_start)));
            const float thumb_h = std::max(16.0f, sb_h * (16.0f / (static_cast<float>(total) * line_h)) * 8.0f);
            const float frac = max_start == 0 ? 0.0f : static_cast<float>(start) / static_cast<float>(max_start);
            const float thumb_y = box.top + 32.0f + frac * std::max(0.0f, sb_h - thumb_h);
            br->SetColor(to_d2d(th.colors.text_muted));
            rt_->FillRectangle({box.right - 5.0f, thumb_y, box.right - 2.5f, thumb_y + thumb_h}, br);
        }
        br->Release();
        return;
    }

    // ---------- Archive (scrollable contents + open button) ----------
    if (pv.type == core::PreviewType::Archive && cy + 40.0f < y + h) {
        const D2D1_RECT_F box{x + 12.0f, cy + 6.0f, x + w - 12.0f, y + h - 50.0f};
        draw_rect_themed(rt_, br, th, box, 4.0f, th.colors.background, &th.colors.border);
        float ly = box.top + 8.0f;
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_secondary, "Archive contents",
                       {box.left + 10.0f, ly, box.right - 10.0f, ly + 20.0f});
        ly += 22.0f;
        const float line_h = 16.5f;
        const int start_i = std::clamp(qv.text_scroll_line, 0,
                                       static_cast<int>(pv.archive_entries.size()) - 1);
        for (size_t i = static_cast<size_t>(start_i); i < pv.archive_entries.size() && ly + line_h < box.bottom - 4.0f;
             ++i, ly += line_h) {
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, pv.archive_entries[i],
                           {box.left + 10.0f, ly, box.right - 8.0f, ly + line_h});
        }
        const D2D1_RECT_F open_btn{box.left + 2.0f, y + h - 42.0f, box.left + 200.0f, y + h - 14.0f};
        draw_rect_themed(rt_, br, th, open_btn, 5.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255, 255, 255, 255}, "Open Archive in expstrap",
                       {open_btn.left + 14.0f, open_btn.top, open_btn.right, open_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::OpenArchiveBtn, open_btn.left, open_btn.top,
                              open_btn.right - open_btn.left, 28.0f, 0, {}, false, 0});
        br->Release();
        return;
    }

    // ---------- LRC lyrics (scrollable) ----------
    if (pv.type == core::PreviewType::LyricsLrc && !pv.lrc_lines.empty() && cy + 40.0f < y + h) {
        const D2D1_RECT_F box{x + 12.0f, cy + 6.0f, x + w - 12.0f, y + h - 12.0f};
        draw_rect_themed(rt_, br, th, box, 4.0f, th.colors.background, &th.colors.border);
        float ly = box.top + 8.0f;
        const int start_i = std::clamp(qv.text_scroll_line, 0, static_cast<int>(pv.lrc_lines.size()) - 1);
        for (size_t i = static_cast<size_t>(start_i); i < pv.lrc_lines.size() && ly + 20.0f < box.bottom - 4.0f; ++i) {
            const int sec = static_cast<int>(pv.lrc_lines[i].time_ms / 1000);
            char ts[24];
            std::snprintf(ts, sizeof(ts), "[%02d:%02d]", sec / 60, sec % 60);
            draw_utf8_text(rt_, fmt_small_, br, th.colors.accent, ts, {box.left + 8.0f, ly, box.left + 64.0f, ly + 20.0f});
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, pv.lrc_lines[i].lyric_text, {box.left + 64.0f, ly, box.right - 8.0f, ly + 20.0f});
            ly += 21.0f;
        }
        br->Release();
        return;
    }

    // ---------- Text (scrollable, selectable, Ctrl+C copies) ----------
    if (!pv.text_body.empty() && cy + 40.0f < y + h) {
        if (!vm_.env().settings().preview_text_and_lrc) {
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                           "Text preview disabled in Settings (previewTextAndLrc).",
                           {x + 14.0f, cy + 8.0f, x + w - 14.0f, cy + 32.0f});
            br->Release();
            return;
        }
        const auto& lines = pv.text_lines.empty() ? std::vector<std::string>{pv.text_body} : pv.text_lines;
        const D2D1_RECT_F stage{x + 12.0f, cy + 6.0f, x + w - 12.0f, y + h - 12.0f};
        draw_rect_themed(rt_, br, th, stage, 4.0f, th.colors.background, &th.colors.border);
        const float char_w = std::max(1.0f, measure_text_width(fmt_mono_, "0"));
        const float line_h = 17.0f;
        const float tx0 = stage.left + 10.0f, ty0 = stage.top + 8.0f;
        qv_text_stage_ = QVTextStage{stage.left, stage.top, stage.right, stage.bottom};
        const size_t vis = static_cast<size_t>(std::max(1.0f, (stage.bottom - 8.0f - ty0) / line_h));
        const size_t total = lines.size();
        const size_t max_start = total > vis ? total - vis : 0;
        const size_t start = std::min<size_t>(static_cast<size_t>(std::max(0, qv.text_scroll_line)), max_start);
        const size_t end = std::min(total, start + vis);
        const size_t sel_a = (qv.text_sel_anchor == SIZE_MAX) ? SIZE_MAX : std::min(qv.text_sel_anchor, qv.text_sel_cursor);
        const size_t sel_b = (qv.text_sel_anchor == SIZE_MAX) ? 0 : std::max(qv.text_sel_anchor, qv.text_sel_cursor);
        rt_->PushAxisAlignedClip(stage, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        float ly = ty0;
        size_t off = qv_line_offset(lines, start);
        for (size_t i = start; i < end; ++i, ly += line_h) {
            const std::string& ln = lines[i];
            const size_t ls = off, le = off + ln.size();
            if (sel_a != SIZE_MAX && sel_b > sel_a && sel_b > ls && sel_a < le) {
                const size_t fa = std::max(sel_a, ls), fb = std::min(sel_b, le);
                const size_t ca = qv_cp_count(std::string_view(ln).substr(0, fa - ls));
                const size_t cb = qv_cp_count(std::string_view(ln).substr(0, fb - ls));
                br->SetColor(to_d2d(th.colors.selection_bg));
                rt_->FillRectangle({tx0 + ca * char_w, ly, tx0 + cb * char_w, ly + line_h}, br);
            }
            draw_utf8_text(rt_, fmt_mono_, br, th.colors.text_primary, ln, {tx0, ly, stage.right - 10.0f, ly + line_h});
            off = le + 1; // join newline
        }
        // caret at the selection anchor (collapsed selection = both equal)
        if (sel_a != SIZE_MAX && sel_a == sel_b) {
            size_t li = 0, lo2 = 0;
            while (li < lines.size()) {
                const size_t ln_end = lo2 + lines[li].size() + 1;
                if (sel_a < ln_end) break;
                lo2 = ln_end; ++li;
            }
            if (li >= start && li < end) {
                const size_t col_bytes = sel_a - lo2;
                const size_t col_cp = qv_cp_count(std::string_view(lines[li]).substr(0, col_bytes));
                const float cx = std::min(tx0 + col_cp * char_w, stage.right - 4.0f);
                br->SetColor(to_d2d(th.colors.accent));
                rt_->DrawLine({cx, ty0 + (li - start) * line_h + 1.5f}, {cx, ty0 + (li - start) * line_h + line_h - 1.5f}, br, 1.6f);
            }
        }
        rt_->PopAxisAlignedClip();
        // thin scrollbar thumb on the right edge
        if (total > vis) {
            const float sb_top = ty0, sb_h = stage.bottom - 8.0f - ty0;
            const float thumb_h = std::max(16.0f, sb_h * (static_cast<float>(vis) / static_cast<float>(total)));
            const float thumb_y = sb_top + (max_start == 0 ? 0.0f : (static_cast<float>(start) / static_cast<float>(max_start)) * (sb_h - thumb_h));
            br->SetColor(to_d2d(th.colors.text_muted));
            rt_->FillRectangle({stage.right - 4.5f, thumb_y, stage.right - 2.0f, thumb_y + thumb_h}, br);
        }
        br->Release();
        return;
    }

    br->Release();
}

void MainWindow::render_status_bar(float width, float y, float h) {
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.toolbar), &br);
    if (!br) return;

    rt_->FillRectangle({0, y, width, y + h}, br);
    br->SetColor(to_d2d(th.colors.border));
    rt_->DrawLine({0, y}, {width, y}, br, 1.0f);

    const auto& pane = vm_.focused_pane();
    std::string left = std::to_string(pane.items.size()) + " items";
    if (!pane.selected_indices.empty()) {
        left += "  |  " + std::to_string(pane.selected_indices.size()) + " selected (" +
                core::FileEntry::format_bytes(vm_.selected_total_bytes()) + ")";
    }
    left += "  |  " + vm_.status_message();
    draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, left, {12.0f, y, width - 260.0f, y + h});

    const std::string right = core::FileEntry::format_bytes(vm_.current_drive_free_bytes()) + " free";
    draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, right, {width - 200.0f, y, width - 12.0f, y + h});

    // §6 (v0.0.6): the filter menu now lives in the toolbar (third icon) as a funnel glyph. When a
    // non-default filter is active, surface it as a small chip on the far right of the status bar.
    if (pane.active_filter != "all" && !pane.active_filter.empty()) {
        const float chip_w = std::min(150.0f, measure_text_width(fmt_small_, pane.active_filter) + 56.0f);
        const D2D1_RECT_F chip{width - chip_w - 12.0f, y + 4.0f, width - 12.0f, y + h - 4.0f};
        draw_rect_themed(rt_, br, th, chip, 4.0f, th.colors.selection_bg);
        draw_vector_icon(br, "filter", chip.left + 4.0f, chip.top + 3.0f, 12.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.accent, pane.active_filter, {chip.left + 20.0f, chip.top, chip.right - 6.0f, chip.bottom});
    }

    br->Release();
}

void MainWindow::render_view_dropdown(float win_w, float win_h) {
    if (!view_dropdown_open_) return;
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.menu_bg), &br);
    if (!br) return;

    struct ViewOpt { const char* icon; const char* label; core::ViewMode mode; };
    static const ViewOpt kOpts[] = {
        {"view_details", "Details", core::ViewMode::Details},
        {"view_list",    "List",    core::ViewMode::List},
        {"view_grid",    "Grid",    core::ViewMode::Grid},
        {"view_tiles",   "Tiles",   core::ViewMode::Tiles},
    };
    const size_t n = std::size(kOpts);
    const float item_h = 28.0f * density_scale(), pad = 6.0f;
    const float mw = 132.0f;
    const float mh = pad * 2.0f + n * item_h;
    const float anchor_r = view_btn_rect_.right > view_btn_rect_.left ? view_btn_rect_.right : (win_w - 40.0f);
    const float mx = std::clamp(anchor_r - mw, 6.0f, std::max(6.0f, win_w - mw - 6.0f));
    const float my = std::max(40.0f, cap_bar_h_ + 44.0f + 2.0f);

    draw_rect_themed(rt_, br, th, {mx, my, mx + mw, my + mh}, th.metrics.menu_radius, th.colors.menu_bg, &th.colors.border);
    const auto cur = vm_.focused_pane().view_mode;
    float iy = my + pad;
    for (size_t i = 0; i < n; ++i) {
        const D2D1_RECT_F ir{mx + 4.0f, iy, mx + mw - 4.0f, iy + item_h - 2.0f};
        const bool sel = (cur == kOpts[i].mode);
        const bool hov = (mouse_x_ >= ir.left && mouse_x_ <= ir.right && mouse_y_ >= ir.top && mouse_y_ <= ir.bottom);
        if (sel || hov) draw_rect_themed(rt_, br, th, ir, 3.0f, sel ? th.colors.selection_bg : th.colors.menu_hover);
        draw_vector_icon(br, kOpts[i].icon, ir.left + 8.0f, ir.top + 5.0f, 15.0f,
                         sel ? th.colors.accent : th.colors.text_primary);
        draw_utf8_text(rt_, sel ? fmt_bold_ : fmt_body_, br, sel ? th.colors.accent : th.colors.text_primary,
                       kOpts[i].label, {ir.left + 32.0f, ir.top, ir.right - 6.0f, ir.bottom});
        hit_zones_.push_back({HitZone::Kind::ViewMenuOption, ir.left, ir.top, ir.right - ir.left, ir.bottom - ir.top,
                              i, {}, false, 0});
        iy += item_h;
    }
    br->Release();
}

void MainWindow::render_filter_dropdown(float win_w, float win_h) {
    if (!filter_dropdown_open_) return;
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.menu_bg), &br);
    if (!br) return;

    static const char* kFilters[] = {"all", "files", "folders", "images", "videos", "audio", "documents", "archives"};
    const size_t n = std::size(kFilters);
    const float item_h = 26.0f * density_scale(), pad = 6.0f;
    const float mw = 150.0f;
    const float mh = pad * 2.0f + n * item_h;
    const float kToolbarH = 44.0f * density_scale();
    const float mx = std::clamp(win_w - mw - 8.0f, 6.0f, win_w - mw - 6.0f);
    const float my = std::max(40.0f, cap_bar_h_ + kToolbarH + 2.0f); // drop down from the toolbar button

    draw_rect_themed(rt_, br, th, {mx, my, mx + mw, my + mh}, th.metrics.menu_radius, th.colors.menu_bg, &th.colors.border);
    const std::string cur = vm_.focused_pane().active_filter;
    float iy = my + pad;
    for (size_t i = 0; i < n; ++i) {
        const D2D1_RECT_F ir{mx + 4.0f, iy, mx + mw - 4.0f, iy + item_h - 2.0f};
        const bool sel = (cur == kFilters[i]);
        const bool hov = (mouse_x_ >= ir.left && mouse_x_ <= ir.right && mouse_y_ >= ir.top && mouse_y_ <= ir.bottom);
        if (sel || hov) draw_rect_themed(rt_, br, th, ir, 3.0f, sel ? th.colors.selection_bg : th.colors.menu_hover);
        draw_utf8_text(rt_, sel ? fmt_bold_ : fmt_body_, br, sel ? th.colors.accent : th.colors.text_primary,
                       kFilters[i], {ir.left + 10.0f, ir.top, ir.right - 6.0f, ir.bottom});
        hit_zones_.push_back({HitZone::Kind::FilterDropdownOption, ir.left, ir.top, ir.right - ir.left, ir.bottom - ir.top, i, kFilters[i], false, 0});
        iy += item_h;
    }
    br->Release();
}

void MainWindow::render_sort_menu(float win_w, float win_h) {
    if (!sort_menu_open_) return;
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.menu_bg), &br);
    if (!br) return;

    const auto& pane = vm_.focused_pane();
    static const char* kSortCols[] = {"name", "size", "type", "modified", "created"};
    static const char* kSortLbls[] = {"Name", "Size", "Type", "Date Modified", "Date Created"};
    struct ColToggle { const char* id; const char* title; };
    static const ColToggle kCols[] = {
        {"size",       "Size"},
        {"type",       "Type"},
        {"modified",   "Date modified"},
        {"created",    "Date created"},
        {"attributes", "Attributes"},
        {"extension",  "Extension"},
        {"path",       "Path / Location"},
    };
    const size_t n_sort = std::size(kSortCols);
    const size_t n_cols = std::size(kCols);
    const float item_h = 26.0f * density_scale(), pad = 6.0f, hdr_h = 19.0f;
    const float mw = 226.0f;
    const float mh = pad * 2.0f + hdr_h + n_sort * item_h + 8.0f + hdr_h + n_cols * item_h + 8.0f + item_h;
    const float kToolbarH = 44.0f * density_scale();
    float mx = sort_btn_rect_.right > 0.0f ? (sort_btn_rect_.left - mw + 34.0f) : (win_w - mw - 8.0f);
    mx = std::clamp(mx, 6.0f, std::max(6.0f, win_w - mw - 6.0f));
    const float my = std::max(40.0f, cap_bar_h_ + kToolbarH + 2.0f);

    draw_rect_themed(rt_, br, th, {mx, my, mx + mw, my + mh}, th.metrics.menu_radius, th.colors.menu_bg, &th.colors.border);
    float iy = my + pad;
    auto draw_header = [&](const char* t) {
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, t, {mx + 12.0f, iy, mx + mw - 12.0f, iy + hdr_h});
        iy += hdr_h;
    };
    const std::string cur_sort = pane.sort_spec.column_id;
    const bool asc = pane.sort_spec.ascending;
    draw_header("Sort by");
    for (size_t i = 0; i < n_sort; ++i) {
        const D2D1_RECT_F ir{mx + 4.0f, iy, mx + mw - 4.0f, iy + item_h - 2.0f};
        const bool sel = (cur_sort == kSortCols[i]);
        const bool hov = (mouse_x_ >= ir.left && mouse_x_ <= ir.right && mouse_y_ >= ir.top && mouse_y_ <= ir.bottom);
        if (sel || hov) draw_rect_themed(rt_, br, th, ir, 3.0f, sel ? th.colors.selection_bg : th.colors.menu_hover);
        // radio dot
        const D2D1_ELLIPSE dot{{ir.left + 12.0f, (ir.top + ir.bottom) * 0.5f}, 4.5f, 4.5f};
        if (sel) {
            br->SetColor(to_d2d(th.colors.accent));
            rt_->FillEllipse(dot, br);
        } else {
            br->SetColor(to_d2d(th.colors.border));
            rt_->DrawEllipse(dot, br, 1.5f);
        }
        draw_utf8_text(rt_, sel ? fmt_bold_ : fmt_body_, br, sel ? th.colors.accent : th.colors.text_primary,
                       kSortLbls[i], {ir.left + 26.0f, ir.top, ir.right - 30.0f, ir.bottom});
        if (sel) {
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.accent, asc ? "↑" : "↓",
                           {ir.right - 26.0f, ir.top, ir.right - 4.0f, ir.bottom});
        }
        hit_zones_.push_back({HitZone::Kind::SortMenuOption, ir.left, ir.top, ir.right - ir.left, ir.bottom - ir.top, i, kSortCols[i], false, 0});
        iy += item_h;
    }
    // divider
    iy += 2.0f;
    br->SetColor(to_d2d(th.colors.border));
    rt_->DrawLine({mx + 10.0f, iy + 2.0f}, {mx + mw - 10.0f, iy + 2.0f}, br, 1.0f);
    iy += 8.0f;
    draw_header("Columns");
    for (size_t i = 0; i < n_cols; ++i) {
        const D2D1_RECT_F ir{mx + 4.0f, iy, mx + mw - 4.0f, iy + item_h - 2.0f};
        bool vis = false;
        for (const auto& c : pane.columns) if (c.id == kCols[i].id) { vis = c.visible; break; }
        const bool hov = (mouse_x_ >= ir.left && mouse_x_ <= ir.right && mouse_y_ >= ir.top && mouse_y_ <= ir.bottom);
        if (hov) draw_rect_themed(rt_, br, th, ir, 3.0f, th.colors.menu_hover);
        const D2D1_RECT_F box{ir.left + 6.0f, (ir.top + ir.bottom) * 0.5f - 5.0f, ir.left + 16.0f, (ir.top + ir.bottom) * 0.5f + 5.0f};
        draw_rect_themed(rt_, br, th, box, 2.0f, vis ? th.colors.accent : th.colors.surface_alt, &th.colors.border);
        if (vis) {
            br->SetColor(to_d2d(core::RgbaColor{255, 255, 255, 255}));
            rt_->DrawLine({box.left + 2.0f, box.top + 5.0f}, {box.left + 4.5f, box.bottom - 2.0f}, br, 1.6f);
            rt_->DrawLine({box.left + 4.5f, box.bottom - 2.0f}, {box.right - 1.0f, box.top + 2.0f}, br, 1.6f);
        }
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, kCols[i].title, {ir.left + 26.0f, ir.top, ir.right - 6.0f, ir.bottom});
        hit_zones_.push_back({HitZone::Kind::ColumnToggleOption, ir.left, ir.top, ir.right - ir.left, ir.bottom - ir.top, i, kCols[i].id, false, 0});
        iy += item_h;
    }
    iy += 2.0f;
    br->SetColor(to_d2d(th.colors.border));
    rt_->DrawLine({mx + 10.0f, iy + 2.0f}, {mx + mw - 10.0f, iy + 2.0f}, br, 1.0f);
    iy += 8.0f;
    {
        const D2D1_RECT_F ir{mx + 4.0f, iy, mx + mw - 4.0f, iy + item_h - 2.0f};
        const bool on = pane.folder_sizes_view;
        const bool hov = (mouse_x_ >= ir.left && mouse_x_ <= ir.right && mouse_y_ >= ir.top && mouse_y_ <= ir.bottom);
        if (hov) draw_rect_themed(rt_, br, th, ir, 3.0f, th.colors.menu_hover);
        const D2D1_RECT_F box{ir.left + 6.0f, (ir.top + ir.bottom) * 0.5f - 5.0f, ir.left + 16.0f, (ir.top + ir.bottom) * 0.5f + 5.0f};
        draw_rect_themed(rt_, br, th, box, 2.0f, on ? th.colors.accent : th.colors.surface_alt, &th.colors.border);
        if (on) {
            br->SetColor(to_d2d(core::RgbaColor{255, 255, 255, 255}));
            rt_->DrawLine({box.left + 2.0f, box.top + 5.0f}, {box.left + 4.5f, box.bottom - 2.0f}, br, 1.6f);
            rt_->DrawLine({box.left + 4.5f, box.bottom - 2.0f}, {box.right - 1.0f, box.top + 2.0f}, br, 1.6f);
        }
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Folder size bars", {ir.left + 26.0f, ir.top, ir.right - 6.0f, ir.bottom});
        hit_zones_.push_back({HitZone::Kind::FolderSizesMenuOption, ir.left, ir.top, ir.right - ir.left, ir.bottom - ir.top, 0, {}, false, 0});
    }
    br->Release();
}

void MainWindow::render_context_menu(float win_w, float win_h) {
    const auto& th = ui_theme();
    const auto& menu = vm_.open_context_menu_model();
    if (menu.items.empty()) return;

    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.menu_bg), &br);
    if (!br) return;

    // §2.6: Render root menu + cascading open submenus up to arbitrary depth!
    const float max_menu_w = static_cast<float>(std::clamp(vm_.env().settings().context_menu_max_width_px, 200, 720));
    auto render_menu_column = [&](const std::vector<shell::UnifiedMenuItem>& items, float base_x, float base_y, int depth, float& out_right_x, std::vector<float>& row_ys_out) {
        // §1.7/§18: auto-size each column to its widest row (measured with DirectWrite metrics),
        // capped by contextMenuMaxWidthPx; text is clipped to avoid overlap but never bleeds.
        const float max_text = max_menu_w - 36.0f - 96.0f;
        float widest = 0.0f;
        for (const auto& it : items) {
            if (it.origin == shell::MenuEntryOrigin::Separator) continue;
            widest = std::max(widest, measure_text_width(it.is_default ? fmt_bold_ : fmt_body_, it.label));
        }
        const float mw = std::clamp(36.0f + widest + 96.0f, 180.0f, max_menu_w);
        (void)max_text;
        const float dscale = density_scale();
        const float item_h = 27.0f * dscale;
        const float sep_h = 9.0f * dscale;
        float mh = 12.0f;
        for (const auto& it : items) {
            mh += (it.origin == shell::MenuEntryOrigin::Separator) ? sep_h : item_h;
        }
        mh = std::min(mh, win_h - 16.0f);

        const float mx = std::clamp(base_x, 6.0f, std::max(6.0f, win_w - mw - 6.0f));
        const float my = std::clamp(base_y, 6.0f, std::max(6.0f, win_h - mh - 6.0f));
        out_right_x = mx + mw;

        draw_rect_themed(rt_, br, th, {mx, my, mx + mw, my + mh}, th.metrics.menu_radius, th.colors.menu_bg, &th.colors.border);

        float iy = my + 6.0f;
        row_ys_out.assign(items.size(), iy);
        for (size_t i = 0; i < items.size(); ++i) {
            row_ys_out[i] = iy;
            const auto& it = items[i];
            if (iy + item_h - 3.0f > my + mh) break;

            if (it.origin == shell::MenuEntryOrigin::Separator) {
                br->SetColor(to_d2d(th.colors.border));
                rt_->DrawLine({mx + 10.0f, iy + 4.0f}, {mx + mw - 10.0f, iy + 4.0f}, br, 1.0f);
                iy += sep_h;
                continue;
            }

            const D2D1_RECT_F ir{mx + 5.0f, iy, mx + mw - 5.0f, iy + item_h - 1.0f};
            const bool is_open_branch = (static_cast<size_t>(depth) < open_submenu_path_.size() && open_submenu_path_[depth] == i);
            const bool hov = (mouse_x_ >= ir.left && mouse_x_ <= ir.right && mouse_y_ >= ir.top && mouse_y_ <= ir.bottom);
            if ((hov || is_open_branch) && !it.disabled) {
                draw_rect_themed(rt_, br, th, ir, th.metrics.button_radius, th.colors.menu_hover);
            }

            if (it.icon_bitmap.width > 0 && it.icon_bitmap.height > 0) {
                draw_bgra_bitmap(it.icon_bitmap, {ir.left + 6.0f, ir.top + 5.0f, ir.left + 22.0f, ir.top + 21.0f});
            }

            const D2D1_RECT_F label_rect{ir.left + 28.0f, ir.top, ir.right - 78.0f, ir.bottom};
            rt_->PushAxisAlignedClip(label_rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            draw_utf8_text(rt_, it.is_default ? fmt_bold_ : fmt_body_, br,
                           it.disabled ? th.colors.text_muted : th.colors.text_primary,
                           it.label, label_rect);
            rt_->PopAxisAlignedClip();

            if (!it.children.empty() || it.has_lazy_submenu) {
                // Submenu chevron '>' (§7: also shown while a lazy native submenu is still collapsed)
                draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_secondary, ">",
                               {ir.right - 20.0f, ir.top, ir.right - 6.0f, ir.bottom});
            } else if (!it.shortcut_hint.empty()) {
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, it.shortcut_hint,
                               {ir.right - 84.0f, ir.top, ir.right - 8.0f, ir.bottom});
            }

            hit_zones_.push_back({HitZone::Kind::ContextMenuItem, ir.left, ir.top, ir.right - ir.left, item_h - 1.0f, i, {}, false, depth});
            iy += item_h;
        }
    };

    float next_x = static_cast<float>(vm_.context_menu_x());
    float next_y = static_cast<float>(vm_.context_menu_y());
    const std::vector<shell::UnifiedMenuItem>* cur_list = &menu.items;
    std::vector<float> row_ys;

    for (size_t depth = 0; depth <= open_submenu_path_.size() && depth <= 8; ++depth) {
        float col_right = 0.0f;
        render_menu_column(*cur_list, next_x, next_y, static_cast<int>(depth), col_right, row_ys);
        if (depth >= open_submenu_path_.size()) break;
        const size_t branch_idx = open_submenu_path_[depth];
        if (branch_idx >= cur_list->size() || (*cur_list)[branch_idx].children.empty()) break;
        next_x   = col_right - 2.0f;
        next_y   = (branch_idx < row_ys.size()) ? (row_ys[branch_idx] - 4.0f) : next_y;
        cur_list = &(*cur_list)[branch_idx].children;
    }

    br->Release();
}

void MainWindow::render_customize_overlay(float win_w, float win_h) {
    // §3.4: "Customize Mode" clickable zone overlay — outlines every customizable region with its live editor shortcut!
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(D2D1::ColorF(th.colors.accent.rf(), th.colors.accent.gf(), th.colors.accent.bf(), 0.22f), &br);
    if (!br) return;

    struct ZoneDef { float x, y, w, h; const char* label; const char* action; };
    const ZoneDef zones[] = {
        {8.0f, 4.0f, win_w - 16.0f, cap_bar_h_ - 6.0f, "Window Chrome & Tab Bar  ->  Appearance Settings", "settings:appearance"},
        {8.0f, cap_bar_h_ + 4.0f, win_w - 16.0f, 36.0f, "Navigation Toolbar & Search  ->  Toolbar Settings", "settings:general"},
        {8.0f, cap_bar_h_ + 48.0f, th.metrics.sidebar_width - 12.0f, win_h - cap_bar_h_ - 82.0f, "Sidebar & Known Folders  ->  Pinned / Quick Access", "settings:behavior"},
        {th.metrics.sidebar_width + 8.0f, cap_bar_h_ + 48.0f, win_w - th.metrics.sidebar_width - 20.0f, win_h - cap_bar_h_ - 82.0f, "File View, Context Menu & Folder Templates  ->  Click to Edit Menu", "edit:context_menu"},
    };

    for (const auto& z : zones) {
        const D2D1_RECT_F zr{z.x, z.y, z.x + z.w, z.y + z.h};
        br->SetColor(D2D1::ColorF(th.colors.accent.rf(), th.colors.accent.gf(), th.colors.accent.bf(), 0.14f));
        rt_->FillRoundedRectangle({zr, 6.0f, 6.0f}, br);
        br->SetColor(to_d2d(th.colors.accent));
        rt_->DrawRoundedRectangle({zr, 6.0f, 6.0f}, br, 1.8f);

        const D2D1_RECT_F badge{zr.left + 12.0f, zr.top + 8.0f, std::min(zr.right - 12.0f, zr.left + 440.0f), zr.top + 32.0f};
        draw_rect_themed(rt_, br, th, badge, 4.0f, th.colors.surface, &th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, z.label, {badge.left + 10.0f, badge.top, badge.right - 6.0f, badge.bottom});
        hit_zones_.push_back({HitZone::Kind::CustomizeZoneTarget, zr.left, zr.top, z.w, z.h, 0, z.action, false, 0});
    }

    br->Release();
}

void MainWindow::render_settings_window(ID2D1SolidColorBrush* br, float win_w, float win_h) {
    // §2.2 & §2.8: Searchable Settings Window (`Ctrl+,`) with per-setting Reset; first tab "All Settings" = single page.
    const auto& th = ui_theme();
    auto& sui = vm_.settings_ui();
    auto& st  = vm_.env().settings();

    const float pw = std::min(960.0f, win_w - 36.0f);
    const float ph = std::min(650.0f, win_h - 36.0f);
    const float px = (win_w - pw) * 0.5f;
    const float py = (win_h - ph) * 0.5f;

    draw_rect_themed(rt_, br, th, {px, py, px + pw, py + ph}, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.border);

    // Header + live search filter + Close button
    draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, "Settings", {px + 20.0f, py + 12.0f, px + 220.0f, py + 44.0f});

    const D2D1_RECT_F sbox{px + 220.0f, py + 12.0f, px + pw - 120.0f, py + 42.0f};
    draw_rect_themed(rt_, br, th, sbox, 4.0f, th.colors.background, sui.search_focused ? &th.colors.accent : &th.colors.border);
    const std::string stxt = sui.search_focused
        ? (sui.search_query + "|")
        : (sui.search_query.empty()
            ? ("Filter " + std::to_string(core::SettingsCatalog::all_descriptors().size()) +
               " settings (" + std::to_string(core::SettingsCatalog::sections().size() - 1) + " sections)...")
            : sui.search_query);
    draw_utf8_text(rt_, fmt_body_, br, sui.search_query.empty() && !sui.search_focused ? th.colors.text_muted : th.colors.text_primary,
                   stxt, {sbox.left + 10.0f, sbox.top, sbox.right - 10.0f, sbox.bottom});
    hit_zones_.push_back({HitZone::Kind::SettingsSearchField, sbox.left, sbox.top, sbox.right - sbox.left, 30.0f, 0, {}, false, 0});

    const D2D1_RECT_F cls{px + pw - 104.0f, py + 12.0f, px + pw - 18.0f, py + 42.0f};
    draw_rect_themed(rt_, br, th, cls, 4.0f, th.colors.surface_alt, &th.colors.border);
    draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Close", {cls.left + 22.0f, cls.top, cls.right, cls.bottom});
    hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, cls.left, cls.top, 86.0f, 30.0f, 0, {}, false, 0});

    br->SetColor(to_d2d(th.colors.border));
    rt_->DrawLine({px, py + 52.0f}, {px + pw, py + 52.0f}, br, 1.0f);

    // Left navigation rail ("All Settings" + the real sections)
    const auto all_sections = core::SettingsCatalog::sections();
    const size_t active_idx = std::min(sui.section_index, all_sections.empty() ? size_t(0) : all_sections.size() - 1);
    const std::string active_sec_name = all_sections.empty() ? "General" : all_sections[active_idx];

    const float rail_w = 196.0f;
    const float ds = density_scale();
    rt_->DrawLine({px + rail_w, py + 52.0f}, {px + rail_w, py + ph}, br, 1.0f);
    const float ri_h = 28.0f * ds;   // rail item height (cozy baseline, density-aware)
    const float ri_step = 32.0f * ds;
    float sy = py + 60.0f;
    for (size_t s = 0; s < all_sections.size(); ++s) {
        const bool act = sui.search_query.empty() && (s == active_idx);
        const D2D1_RECT_F sr{px + 10.0f, sy, px + rail_w - 10.0f, sy + ri_h};
        if (act) draw_rect_themed(rt_, br, th, sr, 4.0f, th.colors.selection_bg, &th.colors.accent);
        const std::string rail_lbl = (all_sections[s] == "Integration") ? "Explorer Replacement" : all_sections[s];
        draw_utf8_text(rt_, act ? fmt_bold_ : fmt_small_, br, th.colors.text_primary,
                       rail_lbl, {sr.left + 10.0f, sr.top, sr.right - 4.0f, sr.bottom});
        hit_zones_.push_back({HitZone::Kind::SettingsSectionTab, sr.left, sr.top, sr.right - sr.left, ri_h, s, {}, false, 0});
        sy += ri_step;
    }

    // Right scrollable pane
    const D2D1_RECT_F body{px + rail_w + 14.0f, py + 58.0f, px + pw - 14.0f, py + ph - 12.0f};
    rt_->PushAxisAlignedClip(body, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    float cy = body.top + 4.0f - sui.scroll_y;

    // Prominent Quick-Jump Hero Card in General section so Explorer Replacement (`Win+E` & `explorer.exe`) is impossible to miss!
    if (sui.search_query.empty() && active_sec_name == "General") {
        const D2D1_RECT_F jump_card{body.left, cy, body.right - 8.0f, cy + 68.0f};
        draw_rect_themed(rt_, br, th, jump_card, 5.0f, th.colors.surface_alt, &th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary,
                       "Explorer Replacement (Win+E Shortcut, Folders & explorer.exe)",
                       {jump_card.left + 14.0f, jump_card.top + 8.0f, jump_card.right - 220.0f, jump_card.top + 32.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                       "Current Status: " + sui.integration_status.state_label() + "  |  Configure Win+E, folder open, and explorer.exe redirect",
                       {jump_card.left + 14.0f, jump_card.top + 32.0f, jump_card.right - 220.0f, jump_card.bottom - 8.0f});
        const D2D1_RECT_F jbtn{jump_card.right - 208.0f, jump_card.top + 16.0f, jump_card.right - 14.0f, jump_card.bottom - 16.0f};
        draw_rect_themed(rt_, br, th, jbtn, 4.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Configure Replacement ->",
                       {jbtn.left + 12.0f, jbtn.top, jbtn.right - 6.0f, jbtn.bottom});
        hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, jbtn.left, jbtn.top, 194.0f, 36.0f, 0, "jump_integration", false, 0});
        cy += 78.0f;
    }

    // Special rich card for Adaptive Theme — one seed color drives perceptual OKLCH light/dark palettes.
    if (sui.search_query.empty() && active_sec_name == "Adaptive Theme") {
        const D2D1_RECT_F card{body.left, cy, body.right - 8.0f, cy + 108.0f};
        draw_rect_themed(rt_, br, th, card, 5.0f, th.colors.surface_alt, &th.colors.accent);
        draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, "Adaptive Studio",
                       {card.left + 14.0f, card.top + 8.0f, card.right - 14.0f, card.top + 38.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                       "Pick ONE color and expstrap derives a fully-harmonized palette — every surface, accent, selection and border recomputes.",
                       {card.left + 14.0f, card.top + 36.0f, card.right - 14.0f, card.top + 54.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                       "The app repaints live while you drag the picker; nothing is persisted until you press Save.",
                       {card.left + 14.0f, card.top + 52.0f, card.right - 14.0f, card.top + 70.0f});
        const D2D1_RECT_F open_btn{card.left + 14.0f, card.top + 72.0f, card.left + 228.0f, card.bottom - 8.0f};
        draw_rect_themed(rt_, br, th, open_btn, 4.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Open Adaptive Studio",
                       {open_btn.left + 12.0f, open_btn.top, open_btn.right - 4.0f, open_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, open_btn.left, open_btn.top, open_btn.right - open_btn.left, open_btn.bottom - open_btn.top, 0, "open_adaptive_studio", false, 0});
        cy += 116.0f;

        // Live preview strip of the CURRENT adaptive palette (derived from the saved seed, not the editor draft)
        {
            core::RgbaColor seed{217, 119, 6, 255};
            core::RgbaColor::parse_hex(vm_.env().settings().adaptive_seed_hex, seed);
            std::string preset = vm_.env().settings().adaptive_preset;
            if (preset == "auto") preset = vm_.env().system_prefers_light() ? "light" : "dark";
            const core::ThemeDefinition ad = core::ThemeDefinition::generate_adaptive_theme(seed, preset, "adaptive", "Adaptive");
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Current adaptive palette",
                           {body.left, cy, body.right - 150.0f, cy + 22.0f});
            cy += 24.0f;
            const core::RgbaColor swatches[] = {
                ad.colors.background, ad.colors.surface, ad.colors.surface_alt,
                ad.colors.accent, ad.colors.selection_bg, ad.colors.text_primary
            };
            float sx = body.left;
            for (const auto& sc : swatches) {
                const D2D1_RECT_F sw{sx, cy, sx + 60.0f, cy + 44.0f};
                draw_rect_themed(rt_, br, th, sw, 3.0f, sc, &ad.colors.border);
                sx += 66.0f;
            }
            cy += 54.0f;
        }
        // Variant chips (moved from the Appearance section)
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, "Variant  (all derive from your seed)",
                       {body.left, cy, body.right - 8.0f, cy + 20.0f});
        cy += 22.0f;
        {
            const std::string& preset = vm_.env().settings().adaptive_preset;
            const bool adaptive_active = (th.id == "adaptive");
            core::RgbaColor seed{217, 119, 6, 255};
            core::RgbaColor::parse_hex(vm_.env().settings().adaptive_seed_hex, seed);
            const char* labels[] = {"Auto (Windows)", "Light", "Dark"};
            const char* payloads[] = {"adaptive_auto", "adaptive_light", "adaptive_dark"};
            const char* preset_ids[] = {"auto", "light", "dark"};
            float ax = body.left;
            for (int vi = 0; vi < 3; ++vi) {
                const float wchip = 150.0f;
                const D2D1_RECT_F chip{ax, cy, ax + wchip, cy + 44.0f};
                const bool sel = adaptive_active && (preset == preset_ids[vi]);
                draw_rect_themed(rt_, br, th, chip, 4.0f, th.colors.surface, sel ? &th.colors.accent : &th.colors.border);
                draw_rect_themed(rt_, br, th, {chip.left + 8.0f, chip.top + 10.0f, chip.left + 16.0f, chip.bottom - 10.0f}, 2.0f, seed);
                draw_utf8_text(rt_, sel ? fmt_bold_ : fmt_small_, br, th.colors.text_primary, labels[vi],
                               {chip.left + 22.0f, chip.top, chip.right - 6.0f, chip.bottom});
                hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, chip.left, chip.top, wchip, 44.0f, 0, payloads[vi], false, 0});
                ax += wchip + 8.0f;
            }
            cy += 54.0f;
        }
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                       "Picking a variant activates the Adaptive theme immediately (same as the Theme Editor's Save).",
                       {body.left, cy, body.right - 8.0f, cy + 18.0f});
        cy += 24.0f;
    }

    // Special rich cards for Appearance (Theme Gallery), Integration (Status + Restore Windows Defaults), and About!
    if (sui.search_query.empty() && active_sec_name == "Appearance") {
        const D2D1_RECT_F sb_card{body.left, cy, body.right - 8.0f, cy + 26.0f};
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Sidebar Groups (visibility & order)",
                       {sb_card.left, sb_card.top, sb_card.right, sb_card.bottom});
        cy += 28.0f;
        {
            auto& scfg = vm_.env().sidebar();
            for (size_t gi = 0; gi < scfg.groups.size(); ++gi) {
                auto& g = scfg.groups[gi];
                const D2D1_RECT_F row{body.left, cy, body.right - 8.0f, cy + 24.0f};
                const bool vis = g.visible;
                draw_rect_themed(rt_, br, th, row, 3.0f, vis ? th.colors.surface : th.colors.background, &th.colors.border);
                draw_utf8_text(rt_, fmt_small_, br, vis ? th.colors.text_primary : th.colors.text_muted,
                               g.title + (g.is_dynamic_drives ? "  (drives)" : g.is_dynamic_network ? "  (network)" : ""),
                               {row.left + 10.0f, row.top, row.right - 158.0f, row.bottom});
                // visibility toggle
                const D2D1_RECT_F vis_b{row.right - 120.0f, row.top + 2.0f, row.right - 88.0f, row.bottom - 2.0f};
                draw_rect_themed(rt_, br, th, vis_b, 3.0f, vis ? th.colors.accent : th.colors.surface_alt, &th.colors.border);
                draw_utf8_text(rt_, fmt_small_, br, vis ? core::RgbaColor{255,255,255,255} : th.colors.text_muted,
                               vis ? "shown" : "hidden", {vis_b.left + 3.0f, vis_b.top, vis_b.right, vis_b.bottom});
                hit_zones_.push_back({HitZone::Kind::SidebarGroupToggleVis, vis_b.left, vis_b.top, vis_b.right - vis_b.left, vis_b.bottom - vis_b.top, gi, {}, false, 0});
                // up / down reorder
                const D2D1_RECT_F up_b{row.right - 78.0f, row.top + 2.0f, row.right - 48.0f, row.bottom - 2.0f};
                const D2D1_RECT_F dn_b{row.right - 40.0f, row.top + 2.0f, row.right - 10.0f, row.bottom - 2.0f};
                draw_rect_themed(rt_, br, th, up_b, 3.0f, th.colors.surface_alt, &th.colors.border);
                draw_rect_themed(rt_, br, th, dn_b, 3.0f, th.colors.surface_alt, &th.colors.border);
                draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, " ^ ", {up_b.left, up_b.top, up_b.right, up_b.bottom});
                draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, " v ", {dn_b.left, dn_b.top, dn_b.right, dn_b.bottom});
                hit_zones_.push_back({HitZone::Kind::SidebarGroupMoveUp,   up_b.left, up_b.top, 30.0f, 20.0f, gi, {}, false, 0});
                hit_zones_.push_back({HitZone::Kind::SidebarGroupMoveDown, dn_b.left, dn_b.top, 30.0f, 20.0f, gi, {}, false, 0});
                cy += 28.0f;
            }
        }
        // §10 (v0.0.7): custom sidebar groups — show/hide here, manage in the panel (rename, icon, pinned paths, reorder, delete).
        {
            const auto& cgs = vm_.env().settings().custom_sidebar_groups;
            if (!cgs.empty()) {
                draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Custom Groups",
                               {body.left, cy + 2.0f, body.right - 8.0f, cy + 22.0f});
                cy += 24.0f;
                for (size_t gi = 0; gi < cgs.size(); ++gi) {
                    const auto& g = cgs[gi];
                    const D2D1_RECT_F row{body.left, cy, body.right - 8.0f, cy + 24.0f};
                    const bool vis = g.visible;
                    draw_rect_themed(rt_, br, th, row, 3.0f, vis ? th.colors.surface : th.colors.background, &th.colors.border);
                    if (!g.icon.empty()) draw_vector_icon(br, g.icon, row.left + 8.0f, row.top + 3.0f, 16.0f, th.colors.text_secondary);
                    draw_utf8_text(rt_, fmt_small_, br, vis ? th.colors.text_primary : th.colors.text_muted,
                                   g.title + "  (" + std::to_string(g.paths.size()) + " pinned)",
                                   {row.left + (g.icon.empty() ? 10.0f : 30.0f), row.top, row.right - 140.0f, row.bottom});
                    const D2D1_RECT_F vis_b{row.right - 124.0f, row.top + 2.0f, row.right - 88.0f, row.bottom - 2.0f};
                    draw_rect_themed(rt_, br, th, vis_b, 3.0f, vis ? th.colors.accent : th.colors.surface_alt, &th.colors.border);
                    draw_utf8_text(rt_, fmt_small_, br, vis ? core::RgbaColor{255,255,255,255} : th.colors.text_muted,
                                   vis ? "shown" : "hidden", {vis_b.left + 3.0f, vis_b.top, vis_b.right, vis_b.bottom});
                    hit_zones_.push_back({HitZone::Kind::CustomGroupVis, vis_b.left, vis_b.top, vis_b.right - vis_b.left, vis_b.bottom - vis_b.top, 0, g.id, false, 0});
                    cy += 28.0f;
                }
            }
            const D2D1_RECT_F mgr_b{body.left, cy + 2.0f, body.left + 220.0f, cy + 28.0f};
            draw_rect_themed(rt_, br, th, mgr_b, 4.0f, th.colors.surface_alt, &th.colors.accent);
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary,
                           cgs.empty() ? "+ New Custom Group..." : "Manage Custom Groups...",
                           {mgr_b.left + 12.0f, mgr_b.top, mgr_b.right, mgr_b.bottom});
            hit_zones_.push_back({HitZone::Kind::CustomGroupManage, mgr_b.left, mgr_b.top, 220.0f, 26.0f, 0, {}, false, 0});
            cy += 34.0f;
        }
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                       "Tip: edit expstrap/data/sidebar.json for full pin/rename/reorder control (pinned folders + home tiles). Custom groups live in settings.json.",
                       {body.left, cy + 2.0f, body.right - 8.0f, cy + 20.0f});
        cy += 26.0f;
        const D2D1_RECT_F te_card{body.left, cy, body.right - 8.0f, cy + 56.0f};
        draw_rect_themed(rt_, br, th, te_card, 5.0f, th.colors.surface_alt, &th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary,
                       "In-App Theme Editor",
                       {te_card.left + 14.0f, te_card.top + 7.0f, te_card.right - 190.0f, te_card.top + 28.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                       "Duplicate any palette, tweak colors live, and save your own themes into expstrap/data/themes/.",
                       {te_card.left + 14.0f, te_card.top + 27.0f, te_card.right - 190.0f, te_card.bottom - 4.0f});
        const D2D1_RECT_F te_btn{te_card.right - 182.0f, te_card.top + 12.0f, te_card.right - 12.0f, te_card.bottom - 12.0f};
        draw_rect_themed(rt_, br, th, te_btn, 4.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Open Theme Editor",
                       {te_btn.left + 12.0f, te_btn.top, te_btn.right - 4.0f, te_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, te_btn.left, te_btn.top, 170.0f, 32.0f, 0, "open_theme_editor", false, 0});
        cy += 64.0f;
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary,
                       "Theme Gallery  (" + std::to_string(vm_.env().themes().size()) + " palettes)", {body.left, cy, body.right - 150.0f, cy + 24.0f});
        {   // §8 (v0.0.6): refresh button — picks up user themes dropped into expstrap/data/themes/
            const D2D1_RECT_F rf{body.right - 146.0f, cy - 2.0f, body.right - 8.0f, cy + 26.0f};
            draw_rect_themed(rt_, br, th, rf, 4.0f, th.colors.surface_alt, &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, "Refresh Themes", {rf.left + 10.0f, rf.top, rf.right - 4.0f, rf.bottom});
            hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, rf.left, rf.top, rf.right - rf.left, rf.bottom - rf.top, 0, "appearance_refresh_themes", false, 0});
        }
        if (!sui.banner_note.empty()) {
            draw_utf8_text(rt_, fmt_small_, br, th.colors.accent, sui.banner_note, {body.left, cy + 2.0f, body.right - 160.0f, cy + 22.0f});
        }
        cy += 28.0f;
        float gx = body.left;
        for (const auto& t : vm_.env().themes()) {
            const float cw = 166.0f, ch = 44.0f;
            if (gx + cw > body.right) { gx = body.left; cy += ch + 8.0f; }
            const D2D1_RECT_F tc{gx, cy, gx + cw, cy + ch};
            const bool is_sel = (t.id == th.id);
            draw_rect_themed(rt_, br, th, tc, 4.0f, t.colors.surface, is_sel ? &th.colors.accent : &t.colors.border);
            br->SetColor(to_d2d(t.colors.accent));
            rt_->FillRectangle({tc.left + 8.0f, tc.top + 10.0f, tc.left + 16.0f, tc.bottom - 10.0f}, br);
            // §9 (v0.0.7): the theme's OWN typeface renders the card label — cards preview the theme's typography.
            IDWriteTextFormat* name_fmt = theme_font_for(t);
            draw_utf8_text(rt_, name_fmt, br, t.colors.text_primary, t.name,
                           {tc.left + 22.0f, tc.top + 3.0f, tc.right - 44.0f, tc.bottom - 12.0f});
            // §9 (v0.0.7): miniature sample button rendered in the theme's OWN button style
            //   (corner radius, border width, classic 3D bevels vs flat accent fill).
            const D2D1_RECT_F btn{tc.left + 22.0f, tc.bottom - 13.0f, tc.right - 22.0f, tc.bottom - 5.0f};
            const float btn_r = std::clamp(t.metrics.button_radius, 0.0f, 6.0f);
            if (t.effects.classic_bevels && t.colors.bevel_light.a > 0) {
                // Windows 98 style: gray face + highlight/shadow edges
                br->SetColor(to_d2d(t.colors.surface_alt));
                rt_->FillRectangle(btn, br);
                br->SetColor(to_d2d(t.colors.bevel_light));
                rt_->DrawLine({btn.left, btn.top}, {btn.right - 1.0f, btn.top}, br, 1.0f);
                rt_->DrawLine({btn.left, btn.top}, {btn.left, btn.bottom - 1.0f}, br, 1.0f);
                br->SetColor(to_d2d(t.colors.bevel_shadow));
                rt_->DrawLine({btn.left, btn.bottom - 1.0f}, {btn.right, btn.bottom - 1.0f}, br, 1.0f);
                rt_->DrawLine({btn.right - 1.0f, btn.top}, {btn.right - 1.0f, btn.bottom}, br, 1.0f);
            } else {
                br->SetColor(to_d2d(t.colors.accent));
                if (btn_r > 0.5f) {
                    const D2D1_ROUNDED_RECT rr{btn, btn_r, btn_r};
                    rt_->FillRoundedRectangle(rr, br);
                    if (t.metrics.border_width > 1.0f) {
                        br->SetColor(to_d2d(t.colors.border));
                        rt_->DrawRoundedRectangle(rr, br, t.metrics.border_width);
                    }
                } else {
                    rt_->FillRectangle(btn, br);
                    br->SetColor(to_d2d(t.colors.border));
                    rt_->DrawRectangle(btn, br, t.metrics.border_width);
                }
            }
            hit_zones_.push_back({HitZone::Kind::SetupThemeChip, tc.left, tc.top, cw, ch, 0, t.id, false, 0});
            gx += cw + 8.0f;
        }
        cy += 58.0f;
    } else if (sui.search_query.empty() && active_sec_name == "Integration") {
        const D2D1_RECT_F icard{body.left, cy, body.right - 8.0f, cy + 162.0f};
        draw_rect_themed(rt_, br, th, icard, 5.0f, th.colors.surface_alt, &th.colors.accent);
        const auto& ist = sui.integration_status;
        const bool is_hkcu_active = ist.folder_double_click_active && ist.win_e_intercept_active;

        std::string stat_txt = "Default File Manager: " + ist.state_label() + "   |   Win+E: " +
                               (ist.win_e_intercept_active ? "expstrap" : "Explorer") + "   |   Folders: " +
                               (ist.folder_double_click_active ? "expstrap" : "Explorer") + "   |   explorer.exe IFEO: " +
                               (ist.system_wide_ifeo_active ? "Active" : "Off");
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, stat_txt,
                       {icard.left + 14.0f, icard.top + 10.0f, icard.right - 14.0f, icard.top + 34.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                       "Per-user Win+E (OpenNewWindow CLSID) & Folder Open require ZERO admin and work even when expstrap is closed. Optional explorer.exe IFEO shim intercepts direct explorer.exe <folder> launches.",
                       {icard.left + 14.0f, icard.top + 36.0f, icard.right - 14.0f, icard.top + 70.0f});

        const D2D1_RECT_F en_btn{icard.left + 14.0f, icard.top + 78.0f, icard.left + 236.0f, icard.top + 112.0f};
        draw_rect_themed(rt_, br, th, en_btn, 4.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255},
                       is_hkcu_active ? "Disable Win+E & Folders" : "Replace Win+E & Folders",
                       {en_btn.left + 14.0f, en_btn.top, en_btn.right, en_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, en_btn.left, en_btn.top, 222.0f, 34.0f, 0, "toggle_hkcu", false, 0});

        const D2D1_RECT_F ifeo_btn{icard.left + 246.0f, icard.top + 78.0f, icard.left + 486.0f, icard.top + 112.0f};
        draw_rect_themed(rt_, br, th, ifeo_btn, 4.0f, ist.system_wide_ifeo_active ? th.colors.selection_bg : th.colors.surface, &th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary,
                       ist.system_wide_ifeo_active ? "Disable explorer.exe IFEO" : "Intercept explorer.exe (UAC)",
                       {ifeo_btn.left + 12.0f, ifeo_btn.top, ifeo_btn.right, ifeo_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, ifeo_btn.left, ifeo_btn.top, 240.0f, 34.0f, 0, "toggle_ifeo", false, 0});

        const D2D1_RECT_F rst_btn{icard.left + 496.0f, icard.top + 78.0f, std::min(icard.right - 12.0f, icard.left + 716.0f), icard.top + 112.0f};
        draw_rect_themed(rt_, br, th, rst_btn, 4.0f, th.colors.surface, &th.colors.danger);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.danger, "Restore Windows Defaults",
                       {rst_btn.left + 14.0f, rst_btn.top, rst_btn.right, rst_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, rst_btn.left, rst_btn.top, rst_btn.right - rst_btn.left, 34.0f, 0, "restore_win_defaults", false, 0});

        if (!sui.banner_note.empty()) {
            draw_utf8_text(rt_, fmt_small_, br, th.colors.accent, sui.banner_note,
                           {icard.left + 14.0f, icard.top + 120.0f, icard.right - 14.0f, icard.bottom - 8.0f});
        }
        cy += 174.0f;
    } else if (sui.search_query.empty() && active_sec_name == "About") {
        draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, std::string("expstrap ") + EXPSTRAP_VERSION, {body.left, cy, body.right, cy + 30.0f});
        cy += 34.0f;
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_secondary,
                       "Portable native C++20 / Direct2D Windows file explorer  |  Zero telemetry  |  Out-of-process shell sandbox",
                       {body.left, cy, body.right, cy + 24.0f});
        cy += 32.0f;
        const D2D1_RECT_F data_btn{body.left, cy, body.left + 210.0f, cy + 32.0f};
        draw_rect_themed(rt_, br, th, data_btn, 4.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Open Portable Data Folder", {data_btn.left + 14.0f, data_btn.top, data_btn.right, data_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, data_btn.left, data_btn.top, 210.0f, 32.0f, 0, "open_data_dir", false, 0});
        cy += 44.0f;

        const auto& upd = vm_.update_ui();
        const std::string ch = vm_.env().settings().update_channel;   // "stable" | "prerelease"
        const bool pre_ch = (ch == "prerelease");
        const D2D1_RECT_F ucard{body.left, cy, body.right - 8.0f, cy + 168.0f};
        draw_rect_themed(rt_, br, th, ucard, 5.0f, th.colors.surface_alt, &th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Updates",
                       {ucard.left + 14.0f, ucard.top + 10.0f, ucard.left + 120.0f, ucard.top + 32.0f});
        // §8 (v0.0.6): update channel — Stable (Latest release only) vs Pre-release (unstable builds too).
        {
            const float pill_w = 108.0f, pill_h = 24.0f, pill_gap = 6.0f;
            const float py0 = ucard.top + 12.0f;
            const float pr_x = ucard.right - 14.0f - pill_w;
            const float st_x = pr_x - pill_gap - pill_w;
            struct Pill { const char* label; bool sel; const char* payload; };
            const Pill pills[2] = {
                {"Stable",     !pre_ch, "update_channel_stable"},
                {"Pre-release", pre_ch, "update_channel_prerelease"},
            };
            const float xs[2] = {st_x, pr_x};
            for (int i = 0; i < 2; ++i) {
                const Pill& pl = pills[i];
                const D2D1_RECT_F pr{xs[i], py0, xs[i] + pill_w, py0 + pill_h};
                draw_rect_themed(rt_, br, th, pr, 12.0f, pl.sel ? th.colors.accent : th.colors.surface,
                                 pl.sel ? nullptr : &th.colors.border);
                draw_utf8_text(rt_, fmt_small_, br, pl.sel ? core::RgbaColor{255,255,255,255} : th.colors.text_secondary,
                               pl.label, {pr.left + 8.0f, pr.top, pr.right - 8.0f, pr.bottom});
                hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, pr.left, pr.top, pill_w, pill_h, 0, pl.payload, false, 0});
            }
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "update channel",
                           {st_x - 110.0f, py0, st_x - 8.0f, py0 + pill_h});
            if (pre_ch) {
                draw_utf8_text(rt_, fmt_small_, br, th.colors.warning, "Pre-release channel: offers unstable builds (untested, may break).",
                               {ucard.left + 14.0f, ucard.top + 36.0f, ucard.right - 14.0f, ucard.top + 54.0f});
            }
        }
        std::string uset;
        const float text_top = pre_ch ? 56.0f : 36.0f;
        switch (upd.phase) {
            case vm::UpdateUiState::Phase::Idle:
                uset = pre_ch ? "Check for the newest release (including pre-releases) on GitHub."
                              : "Check for the latest release on GitHub. Expired installs stay fully usable offline."; break;
            case vm::UpdateUiState::Phase::Checking:
                uset = "Checking for updates..."; break;
            case vm::UpdateUiState::Phase::UpToDate:
                uset = "You are on the latest version (" + std::string(EXPSTRAP_VERSION) + ")."; break;
            case vm::UpdateUiState::Phase::Available:
                uset = std::string(upd.available_is_prerelease ? "Pre-release available: expstrap " : "expstrap ") +
                       upd.latest_version + " is available (you are on " + EXPSTRAP_VERSION + ")."; break;
            case vm::UpdateUiState::Phase::Downloading:
                uset = "Downloading " + (upd.asset_name.empty() ? std::string("update") : upd.asset_name) +
                       "  " + std::to_string(static_cast<int>(upd.progress * 100.0f + 0.5f)) + "%"; break;
            case vm::UpdateUiState::Phase::ReadyToRestart:
                uset = "Update downloaded. Restart expstrap to install " + upd.latest_version + "."; break;
            case vm::UpdateUiState::Phase::Failed:
                uset = "Update check failed: " + (upd.error.empty() ? std::string("network error") : upd.error); break;
        }
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, uset,
                       {ucard.left + 14.0f, ucard.top + text_top, ucard.right - 14.0f, ucard.top + text_top + 26.0f});
        if (upd.phase == vm::UpdateUiState::Phase::Downloading) {
            const D2D1_RECT_F track{ucard.left + 14.0f, ucard.top + text_top + 26.0f, ucard.right - 14.0f, ucard.top + text_top + 36.0f};
            draw_rect_themed(rt_, br, th, track, 5.0f, th.colors.surface);
            const float fill_w = (track.right - track.left) * std::clamp(upd.progress, 0.0f, 1.0f);
            if (fill_w > 0.0f) {
                draw_rect_themed(rt_, br, th, {track.left, track.top, track.left + fill_w, track.bottom}, 5.0f, th.colors.accent);
            }
        }
        const float btn_y = ucard.top + 112.0f;
        if (upd.phase == vm::UpdateUiState::Phase::Available) {
            const D2D1_RECT_F dl{ucard.left + 14.0f, btn_y, ucard.left + 196.0f, btn_y + 32.0f};
            draw_rect_themed(rt_, br, th, dl, 4.0f, th.colors.accent);
            draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Download & Install",
                           {dl.left + 14.0f, dl.top, dl.right, dl.bottom});
            hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, dl.left, dl.top, 182.0f, 32.0f, 0, "download_update", false, 0});
            const D2D1_RECT_F rel{ucard.left + 210.0f, btn_y, ucard.left + 342.0f, btn_y + 32.0f};
            draw_rect_themed(rt_, br, th, rel, 4.0f, th.colors.surface, &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, "Release Notes",
                           {rel.left + 14.0f, rel.top, rel.right, rel.bottom});
            hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, rel.left, rel.top, 132.0f, 32.0f, 0, "update_release_notes", false, 0});
        } else if (upd.phase == vm::UpdateUiState::Phase::ReadyToRestart) {
            const D2D1_RECT_F rst{ucard.left + 14.0f, btn_y, ucard.left + 230.0f, btn_y + 32.0f};
            draw_rect_themed(rt_, br, th, rst, 4.0f, th.colors.accent);
            draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Restart & Install Now",
                           {rst.left + 14.0f, rst.top, rst.right, rst.bottom});
            hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, rst.left, rst.top, 216.0f, 32.0f, 0, "restart_update", false, 0});
        } else {
            const bool busy = upd.phase == vm::UpdateUiState::Phase::Checking || upd.phase == vm::UpdateUiState::Phase::Downloading;
            const D2D1_RECT_F chk{ucard.left + 14.0f, btn_y, ucard.left + 196.0f, btn_y + 32.0f};
            draw_rect_themed(rt_, br, th, chk, 4.0f, busy ? th.colors.surface : th.colors.accent);
            draw_utf8_text(rt_, fmt_bold_, br, busy ? th.colors.text_muted : core::RgbaColor{255,255,255,255},
                           busy ? "Checking..." : "Check for Updates",
                           {chk.left + 14.0f, chk.top, chk.right, chk.bottom});
            if (!busy) hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, chk.left, chk.top, 182.0f, 32.0f, 0, "check_updates", false, 0});
            const D2D1_RECT_F rel{ucard.left + 210.0f, btn_y, ucard.left + 342.0f, btn_y + 32.0f};
            draw_rect_themed(rt_, br, th, rel, 4.0f, th.colors.surface, &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, "Release Notes",
                           {rel.left + 14.0f, rel.top, rel.right, rel.bottom});
            hit_zones_.push_back({HitZone::Kind::SettingsActionBtn, rel.left, rel.top, 132.0f, 32.0f, 0, "update_release_notes", false, 0});
        }
        cy += 182.0f;
    }

    const core::AppSettings factory_defaults;
    const auto descriptors = sui.search_query.empty()
        ? core::SettingsCatalog::filter_descriptors(active_sec_name == "All Settings" ? std::string_view{} : std::string_view{active_sec_name}, "")
        : core::SettingsCatalog::filter_descriptors("", sui.search_query);

    D2D1_RECT_F drop_anchor{};
    std::string drop_current;
    const core::SettingDescriptor* drop_desc = nullptr;
    if (!sui.open_choice_setting_id.empty()) {
        for (const auto& d : core::SettingsCatalog::all_descriptors()) {
            if (d.id == sui.open_choice_setting_id && d.kind == core::SettingControlKind::Choice && !d.choices.empty()) {
                drop_desc = &d;
                break;
            }
        }
        if (drop_desc) drop_current = core::SettingsCatalog::format_value(st, drop_desc->id);
    }

    const float row_h = 46.0f * ds;
    const float row_gap = 3.0f * ds;
    for (const auto& d : descriptors) {
        const float rh = row_h;
        if (cy + rh >= body.top - 20.0f && cy <= body.bottom + 20.0f) {
            const D2D1_RECT_F row{body.left, cy, body.right - 8.0f, cy + rh - row_gap};
            draw_rect_themed(rt_, br, th, row, 4.0f, th.colors.background, &th.colors.border);

            const float label_h = 17.0f * ds;
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, d.label,
                           {row.left + 10.0f, row.top + 2.0f * ds, row.right - 220.0f, row.top + 2.0f * ds + label_h});
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, d.description,
                           {row.left + 10.0f, row.top + 1.0f + label_h, row.right - 220.0f, row.bottom - 2.0f * ds});

            const std::string val_str = core::SettingsCatalog::format_value(st, d.id);
            const std::string def_str = core::SettingsCatalog::format_value(factory_defaults, d.id);
            const float ctrl_inset = std::max(4.0f, row.bottom - row.top - 30.0f) * 0.5f;
            const D2D1_RECT_F ctrl{row.right - 196.0f, row.top + ctrl_inset, row.right - 68.0f, row.bottom - ctrl_inset};
            if (d.kind == core::SettingControlKind::Text) {
                // §1.5 inline free-text editor (e.g. Custom Icon Color): click to edit, Enter commits.
                const bool editing_this = sui.editing_text_setting && sui.editing_setting_id == d.id;
                const std::string shown = editing_this ? sui.editing_buffer : val_str;
                draw_rect_themed(rt_, br, th, ctrl, 4.0f, th.colors.surface_alt,
                                 editing_this ? &th.colors.accent : &th.colors.border);
                draw_utf8_text(rt_, fmt_small_, br, shown.empty() ? th.colors.text_muted : th.colors.text_primary,
                               (shown.empty() && !editing_this) ? std::string("(empty)") : shown,
                               {ctrl.left + 8.0f, ctrl.top, ctrl.right - 6.0f, ctrl.bottom});
                if (editing_this) {
                    const float pre_w = measure_text_width(fmt_small_, shown);
                    const float caret_x = std::min(ctrl.left + 8.0f + pre_w, ctrl.right - 2.5f);
                    br->SetColor(to_d2d(th.colors.accent));
                    rt_->DrawLine({caret_x, ctrl.top + 5.0f}, {caret_x, ctrl.bottom - 5.0f}, br, 1.5f);
                }
                hit_zones_.push_back({HitZone::Kind::SettingsCycleControl, ctrl.left, ctrl.top,
                                      ctrl.right - ctrl.left, ctrl.bottom - ctrl.top, 0, d.id, false, 0});
            } else if (d.kind == core::SettingControlKind::Action) {
                // §1.5 informational row (About): plain right-aligned value, no dead control.
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, val_str,
                               {ctrl.left, ctrl.top, row.right - 10.0f, ctrl.bottom});
            } else {
            const bool is_on = (d.kind == core::SettingControlKind::Toggle &&
                                (val_str == "ON" || val_str.rfind("ON ", 0) == 0 || val_str == "On" || val_str == "true"));
            draw_rect_themed(rt_, br, th, ctrl, 4.0f, is_on ? th.colors.selection_bg : th.colors.surface_alt,
                             is_on ? &th.colors.accent : &th.colors.border);
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, val_str,
                           {ctrl.left + 10.0f, ctrl.top, ctrl.right - 6.0f, ctrl.bottom});
            hit_zones_.push_back({
                d.kind == core::SettingControlKind::Toggle ? HitZone::Kind::SettingsToggleControl : HitZone::Kind::SettingsCycleControl,
                ctrl.left, ctrl.top, ctrl.right - ctrl.left, ctrl.bottom - ctrl.top, 0, d.id, false, 0});
            }
            if (drop_desc && d.id == drop_desc->id) drop_anchor = ctrl;

            if (val_str != def_str) {
                const D2D1_RECT_F rbtn{row.right - 62.0f, row.top + ctrl_inset, row.right - 10.0f, row.bottom - ctrl_inset};
                draw_rect_themed(rt_, br, th, rbtn, 4.0f, th.colors.surface_alt, &th.colors.border);
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, "Reset", {rbtn.left + 9.0f, rbtn.top, rbtn.right, rbtn.bottom});
                hit_zones_.push_back({HitZone::Kind::SettingsResetControl, rbtn.left, rbtn.top, 52.0f, ctrl.bottom - ctrl.top, 0, d.id, false, 0});
            }
        }
        cy += rh;
    }

    rt_->PopAxisAlignedClip();

    // §1.5 Inline dropdown menu for Choice settings (drawn above everything in the panel)
    if (drop_desc && drop_anchor.right > drop_anchor.left) {
        const float item_h = 26.0f;
        const float pad    = 6.0f;
        const size_t n     = drop_desc->choices.size();
        const float list_h = pad * 2.0f + static_cast<float>(n) * item_h;
        float list_y = drop_anchor.bottom + 4.0f;
        if (list_y + list_h > win_h - 10.0f) {
            list_y = drop_anchor.top - list_h - 4.0f;
        }
        float list_x = drop_anchor.left;
        const float max_w = std::min(320.0f, win_w - list_x - 10.0f);
        const D2D1_RECT_F list_rect{list_x, list_y, list_x + std::max(180.0f, max_w), list_y + list_h};
        draw_rect_themed(rt_, br, th, list_rect, 5.0f, th.colors.surface, &th.colors.accent);
        float iy = list_rect.top + pad;
        for (size_t i = 0; i < n; ++i) {
            const D2D1_RECT_F ir{list_rect.left + 4.0f, iy, list_rect.right - 4.0f, iy + item_h - 2.0f};
            const bool hov = (mouse_x_ >= ir.left && mouse_x_ <= ir.right && mouse_y_ >= ir.top && mouse_y_ <= ir.bottom);
            const bool sel = (drop_desc->choices[i] == drop_current);
            if (hov || sel) {
                draw_rect_themed(rt_, br, th, ir, 3.0f, sel ? th.colors.selection_bg : th.colors.hover_bg);
            }
            if (sel) {
                draw_utf8_text(rt_, fmt_bold_, br, th.colors.accent, "✓", {ir.left + 4.0f, ir.top, ir.left + 20.0f, ir.bottom});
            }
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, drop_desc->choices[i],
                           {ir.left + 22.0f, ir.top, ir.right - 6.0f, ir.bottom});
            hit_zones_.push_back({HitZone::Kind::SettingsDropdownOption, ir.left, ir.top, ir.right - ir.left, ir.bottom - ir.top, i, drop_desc->id, false, 0});
            iy += item_h;
        }
    }
}

void MainWindow::render_multi_rename_dialog(ID2D1SolidColorBrush* br, float win_w, float win_h) {
    // §3.1: Power-Tool Regex + Token + Counter + Case Multi-Rename (`Ctrl+Shift+R`) with live preview & Undo!
    const auto& th = ui_theme();
    auto& mr = vm_.multi_rename();

    const float pw = std::min(820.0f, win_w - 40.0f);
    const float ph = std::min(540.0f, win_h - 40.0f);
    const float px = (win_w - pw) * 0.5f;
    const float py = (win_h - ph) * 0.5f;

    draw_rect_themed(rt_, br, th, {px, py, px + pw, py + ph}, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.accent);
    draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, "Multi-Rename Tool", {px + 20.0f, py + 12.0f, px + 420.0f, py + 42.0f});

    // Find & Replace fields
    const D2D1_RECT_F f_find{px + 20.0f, py + 52.0f, px + pw * 0.5f - 8.0f, py + 84.0f};
    const D2D1_RECT_F f_repl{px + pw * 0.5f + 8.0f, py + 52.0f, px + pw - 20.0f, py + 84.0f};
    draw_rect_themed(rt_, br, th, f_find, 4.0f, th.colors.background, mr.active_field == 0 ? &th.colors.accent : &th.colors.border);
    draw_rect_themed(rt_, br, th, f_repl, 4.0f, th.colors.background, mr.active_field == 1 ? &th.colors.accent : &th.colors.border);

    draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary,
                   "Find: " + mr.spec.find_pattern + (mr.active_field == 0 ? "|" : ""),
                   {f_find.left + 10.0f, f_find.top, f_find.right - 8.0f, f_find.bottom});
    draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary,
                   "Template: " + mr.spec.replace_template + (mr.active_field == 1 ? "|" : ""),
                   {f_repl.left + 10.0f, f_repl.top, f_repl.right - 8.0f, f_repl.bottom});
    hit_zones_.push_back({HitZone::Kind::MultiRenameField, f_find.left, f_find.top, f_find.right - f_find.left, 32.0f, 0, {}, false, 0});
    hit_zones_.push_back({HitZone::Kind::MultiRenameField, f_repl.left, f_repl.top, f_repl.right - f_repl.left, 32.0f, 1, {}, false, 0});

    // Option pills: Regex, Counter, Case transform
    float ox = px + 20.0f, oy = py + 92.0f;
    auto opt_btn = [&](const std::string& lbl, const char* id, float bw) {
        const D2D1_RECT_F r{ox, oy, ox + bw, oy + 26.0f};
        draw_rect_themed(rt_, br, th, r, 4.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, lbl, {r.left + 8.0f, r.top, r.right, r.bottom});
        hit_zones_.push_back({HitZone::Kind::MultiRenameToggle, r.left, r.top, bw, 26.0f, 0, id, false, 0});
        ox += bw + 8.0f;
    };
    opt_btn(mr.spec.use_regex ? "[x] Regex" : "[ ] Regex", "regex", 88.0f);
    opt_btn("Insert {counter:03}", "ins_counter", 142.0f);
    opt_btn("Insert {date:YYYY-MM-DD}", "ins_date", 176.0f);
    opt_btn("Cycle Case", "cycle_case", 96.0f);

    if (!mr.regex_error.empty()) {
        draw_utf8_text(rt_, fmt_small_, br, th.colors.danger, mr.regex_error, {px + 20.0f, py + 122.0f, px + pw - 20.0f, py + 140.0f});
    }

    // Before -> After preview table
    const D2D1_RECT_F tbl{px + 20.0f, py + 144.0f, px + pw - 20.0f, py + ph - 58.0f};
    draw_rect_themed(rt_, br, th, tbl, 4.0f, th.colors.background, &th.colors.border);
    float ry = tbl.top + 8.0f;
    for (size_t i = 0; i < mr.plan.size() && ry + 22.0f < tbl.bottom - 6.0f; ++i) {
        const auto& c = mr.plan[i];
        const core::RgbaColor col = c.has_conflict ? th.colors.danger : (!c.changed ? th.colors.text_muted : th.colors.accent);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, c.original_name, {tbl.left + 10.0f, ry, tbl.left + (pw - 60.0f) * 0.45f, ry + 20.0f});
        draw_utf8_text(rt_, fmt_bold_, br, col,
                       "->  " + c.proposed_name + (c.has_conflict ? ("  [" + c.conflict_reason + "]") : ""),
                       {tbl.left + (pw - 60.0f) * 0.46f, ry, tbl.right - 10.0f, ry + 20.0f});
        ry += 22.0f;
    }

    const D2D1_RECT_F ap_btn{px + pw - 240.0f, py + ph - 46.0f, px + pw - 118.0f, py + ph - 14.0f};
    draw_rect_themed(rt_, br, th, ap_btn, 4.0f, th.colors.accent);
    draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Rename All", {ap_btn.left + 20.0f, ap_btn.top, ap_btn.right, ap_btn.bottom});
    hit_zones_.push_back({HitZone::Kind::MultiRenameApply, ap_btn.left, ap_btn.top, 122.0f, 32.0f, 0, {}, false, 0});

    const D2D1_RECT_F cl_btn{px + pw - 110.0f, py + ph - 46.0f, px + pw - 20.0f, py + ph - 14.0f};
    draw_rect_themed(rt_, br, th, cl_btn, 4.0f, th.colors.surface_alt, &th.colors.border);
    draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Cancel", {cl_btn.left + 22.0f, cl_btn.top, cl_btn.right, cl_btn.bottom});
    hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, cl_btn.left, cl_btn.top, 90.0f, 32.0f, 0, {}, false, 0});
}

void MainWindow::render_active_overlay(float win_w, float win_h) {
    const auto& th = ui_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.38f), &br);
    if (!br) return;

    const auto ov = vm_.active_overlay();

    if (ov == vm::ActiveOverlay::FirstRunSetup) {
        // §12 (0.0.5): reworked setup — version stamp, privacy line, theme incl. Adaptive,
        // start location, and the two opt-in Explorer integrations, all adjustable later in Settings.
        const float cw = 500.0f, ch = 430.0f;
        const D2D1_RECT_F card{win_w - cw - 24.0f, win_h - ch - 42.0f, win_w - 24.0f, win_h - 42.0f};
        draw_rect_themed(rt_, br, th, card, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.accent);

        float cy = card.top + 14.0f;
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Welcome to expstrap",
                       {card.left + 16.0f, cy, card.right - 16.0f, cy + 26.0f});
        cy += 24.0f;
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                       std::string("v") + EXPSTRAP_VERSION + "  ·  zero telemetry  ·  everything stays in data/ next to expstrap.exe",
                       {card.left + 16.0f, cy, card.right - 16.0f, cy + 18.0f});
        cy += 24.0f;
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, "1. Pick a Theme:",
                       {card.left + 16.0f, cy, card.right - 16.0f, cy + 20.0f});
        cy += 22.0f;

        const char* quick_themes[][2] = {
            {"ember", "Ember"}, {"deep-sea", "Deep Sea"}, {"paper", "Paper"},
            {"nord", "Nord"}, {"windows-xp", "Win XP"}, {"adaptive", "Adaptive"}
        };
        float cx = card.left + 16.0f;
        for (const auto& qt : quick_themes) {
            const D2D1_RECT_F chip{cx, cy, cx + 74.0f, cy + 26.0f};
            const bool sel = (ui_theme().id == qt[0]);
            draw_rect_themed(rt_, br, th, chip, 4.0f, sel ? th.colors.accent : th.colors.surface_alt, &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, sel ? core::RgbaColor{255,255,255,255} : th.colors.text_primary,
                           qt[1], {chip.left + 10.0f, chip.top, chip.right, chip.bottom});
            hit_zones_.push_back({HitZone::Kind::SetupThemeChip, chip.left, chip.top, 74.0f, 26.0f, 0, qt[0], false, 0});
            cx += 79.0f;
        }
        cy += 36.0f;

        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, "2. Default Start Location:",
                       {card.left + 16.0f, cy, card.right - 16.0f, cy + 20.0f});
        cy += 22.0f;
        const char* starts[][2] = {{"shell:Home", "Home Page"}, {"shell:Downloads", "Downloads"}, {"shell:Documents", "Documents"}, {"C:\\", "Local Disk C:"}};
        cx = card.left + 16.0f;
        for (const auto& st : starts) {
            const D2D1_RECT_F chip{cx, cy, cx + 116.0f, cy + 26.0f};
            const bool sel = (vm_.env().settings().default_start_folder == st[0]);
            draw_rect_themed(rt_, br, th, chip, 4.0f, sel ? th.colors.accent : th.colors.surface_alt, &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, sel ? core::RgbaColor{255,255,255,255} : th.colors.text_primary,
                           st[1], {chip.left + 10.0f, chip.top, chip.right, chip.bottom});
            hit_zones_.push_back({HitZone::Kind::SetupStartFolderChip, chip.left, chip.top, 116.0f, 26.0f, 0, st[0], false, 0});
            cx += 124.0f;
        }
        cy += 36.0f;

        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, "3. Explorer Replacement (per-user, no admin):",
                       {card.left + 16.0f, cy, card.right - 16.0f, cy + 20.0f});
        cy += 22.0f;
        const bool replace_on = vm_.env().settings().default_file_manager_per_user;
        {
            const D2D1_RECT_F tog{card.left + 16.0f, cy, card.right - 16.0f, cy + 28.0f};
            draw_rect_themed(rt_, br, th, tog, 4.0f, th.colors.surface_alt, replace_on ? &th.colors.accent : &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary,
                           std::string(replace_on ? "[x] " : "[ ] ") + "Replace Win+E & double-clicked folders with expstrap",
                           {tog.left + 10.0f, tog.top, tog.right - 8.0f, tog.bottom});
            hit_zones_.push_back({HitZone::Kind::SetupIntegrationToggle, tog.left, tog.top, tog.right - tog.left, 28.0f, 0, {}, false, 0});
        }
        cy += 32.0f;
        const bool nat_on = vm_.env().settings().enable_native_shell_menu;
        {
            const D2D1_RECT_F tog{card.left + 16.0f, cy, card.right - 16.0f, cy + 28.0f};
            draw_rect_themed(rt_, br, th, tog, 4.0f, th.colors.surface_alt, nat_on ? &th.colors.accent : &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary,
                           std::string(nat_on ? "[x] " : "[ ] ") + "Native Windows Shell Extensions (Open With, 7-Zip)",
                           {tog.left + 10.0f, tog.top, tog.right - 8.0f, tog.bottom});
            hit_zones_.push_back({HitZone::Kind::SetupShellToggle, tog.left, tog.top, tog.right - tog.left, 28.0f, 0, {}, false, 0});
        }
        cy += 40.0f;

        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                       "Everything here can be changed later in Settings (Ctrl+,).",
                       {card.left + 16.0f, cy, card.right - 150.0f, cy + 18.0f});
        const D2D1_RECT_F done{card.right - 134.0f, cy - 6.0f, card.right - 16.0f, cy + 28.0f};
        draw_rect_themed(rt_, br, th, done, th.metrics.button_radius, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255, 255, 255, 255}, "Start Exploring",
                       {done.left + 10.0f, done.top, done.right, done.bottom});
        hit_zones_.push_back({HitZone::Kind::SetupFinishBtn, done.left, done.top, 118.0f, 34.0f, 0, {}, false, 0});
        br->Release();
        return;
    }

    rt_->FillRectangle({0, 0, win_w, win_h}, br);

    if (ov == vm::ActiveOverlay::SettingsWindow) {
        render_settings_window(br, win_w, win_h);
        br->Release();
        return;
    }
    if (ov == vm::ActiveOverlay::MultiRenameDialog) {
        render_multi_rename_dialog(br, win_w, win_h);
        br->Release();
        return;
    }

    if (ov == vm::ActiveOverlay::CommandPalette) {
        const float pw = std::min(620.0f, win_w - 40.0f);
        const float ph = 390.0f;
        const float px = (win_w - pw) * 0.5f;
        const float py = 72.0f;
        draw_rect_themed(rt_, br, th, {px, py, px + pw, py + ph}, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.accent);

        draw_rect_themed(rt_, br, th, {px + 12.0f, py + 12.0f, px + pw - 12.0f, py + 46.0f}, 5.0f, th.colors.background, &th.colors.accent);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary,
                       "> " + vm_.palette_query() + "|",
                       {px + 22.0f, py + 12.0f, px + pw - 22.0f, py + 46.0f});

        float ry = py + 54.0f;
        const auto& results = vm_.palette_results();
        for (size_t i = 0; i < results.size() && ry + 30.0f < py + ph - 8.0f; ++i) {
            const D2D1_RECT_F rr{px + 10.0f, ry, px + pw - 10.0f, ry + 28.0f};
            const bool sel = (i == vm_.palette_selected());
            if (sel) draw_rect_themed(rt_, br, th, rr, 4.0f, th.colors.selection_bg, &th.colors.accent);
            const std::string lbl = results[i].item.category + ": " + results[i].item.title;
            draw_utf8_text(rt_, sel ? fmt_bold_ : fmt_body_, br, th.colors.text_primary, lbl,
                           {rr.left + 10.0f, rr.top, rr.right - 90.0f, rr.bottom});
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, results[i].item.shortcut,
                           {rr.right - 88.0f, rr.top, rr.right - 8.0f, rr.bottom});
            hit_zones_.push_back({HitZone::Kind::PaletteRow, rr.left, rr.top, rr.right - rr.left, 28.0f, i, results[i].item.id, false, 0});
            ry += 29.0f;
        }
    } else if (ov == vm::ActiveOverlay::ThemeEditor) {
        // §6/§8 (v0.0.6): REMADE theme editor — segmented Simple/Advanced control, seed preset swatches,
        // per-token color swatches in Advanced, a live mini-chrome preview and a pinned action footer.
        auto& te = vm_.theme_editor_ui();
        const auto& d   = te.draft;
        const auto& dc  = d.colors;

        const float pw = std::min(760.0f, win_w - 24.0f), ph = std::min(640.0f, win_h - 36.0f);
        const float px = (win_w - pw) * 0.5f, py = (win_h - ph) * 0.5f;
        draw_rect_themed(rt_, br, th, {px, py, px + pw, py + ph}, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.border);
        // Brand accent stripe along the left edge of the sheet
        draw_rect_themed(rt_, br, th, {px, py + 10.0f, px + 4.0f, py + ph - 10.0f}, 2.0f, th.colors.accent);

        // ---- Header: caption + title + X close ----
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "A P P E A R A N C E",
                       {px + 20.0f, py + 10.0f, px + 300.0f, py + 24.0f});
        draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, te.adaptive ? "Adaptive Studio" : "Theme Editor",
                       {px + 20.0f, py + 22.0f, px + 300.0f, py + 48.0f});
        const D2D1_RECT_F x_btn{px + pw - 52.0f, py + 16.0f, px + pw - 16.0f, py + 16.0f + 26.0f};
        draw_rect_themed(rt_, br, th, x_btn, 4.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "X",
                       {x_btn.left, x_btn.top, x_btn.right, x_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, x_btn.left, x_btn.top, 36.0f, 26.0f, 0, {}, false, 0});

        // ---- Segmented Simple | Advanced | Adaptive control ----
        const D2D1_RECT_F seg{px + 20.0f, py + 54.0f, px + pw - 20.0f, py + 86.0f};
        draw_rect_themed(rt_, br, th, seg, 7.0f, th.colors.surface_alt);
        const int active_tab = te.adaptive ? 2 : (te.advanced ? 1 : 0);
        const char* tab_labels[3] = {"Simple  —  one seed color", "Advanced  —  edit every token", "Adaptive  —  any color, live"};
        const char* tab_payloads[3] = {"te_tab_simple", "te_tab_advanced", "te_tab_adaptive"};
        for (int i = 0; i < 3; ++i) {
            const bool sel = (active_tab == i);
            const float seg_w = (seg.right - seg.left - 8.0f) / 3.0f;
            const D2D1_RECT_F half{seg.left + 4.0f + i * seg_w, seg.top + 4.0f,
                                   seg.left + 4.0f + (i + 1) * seg_w - 2.0f, seg.bottom - 4.0f};
            if (sel) draw_rect_themed(rt_, br, th, half, 5.0f, th.colors.accent);
            draw_utf8_text(rt_, fmt_bold_, br, sel ? core::RgbaColor{255,255,255,255} : th.colors.text_secondary,
                           tab_labels[i],
                           {half.left + 12.0f, half.top, half.right - 12.0f, half.bottom});
            hit_zones_.push_back({HitZone::Kind::EditorActionBtn, half.left, half.top, half.right - half.left, half.bottom - half.top, 0,
                                  tab_payloads[i], false, 0});
        }

        float cy = py + 100.0f;

        if (te.adaptive) {
            // Adaptive Studio: no name row — this IS the built-in Adaptive theme.
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "A D A P T I V E   —   B U I L T - I N",
                           {px + 20.0f, cy, px + 300.0f, cy + 15.0f});
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                           "Pick any color — the app repaints live as you drag. Nothing is saved until you press Save.",
                           {px + 20.0f, cy + 16.0f, px + pw - 20.0f, cy + 34.0f});
            cy += 44.0f;
        } else {
            // ---- Theme name (label above, input below) ----
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "THEME NAME",
                           {px + 20.0f, cy, px + 240.0f, cy + 15.0f});
            if (!te.draft.id.empty()) {
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "id: " + te.draft.id,
                               {px + pw - 260.0f, cy, px + pw - 20.0f, cy + 15.0f});
            }
            cy += 17.0f;
            const D2D1_RECT_F name_row{px + 20.0f, cy, px + pw - 20.0f, cy + 32.0f};
            draw_rect_themed(rt_, br, th, name_row, 4.0f, th.colors.input_bg, te.name_editing ? &th.colors.accent : &th.colors.border);
            const std::string shown_name = te.name_editing ? (te.name_buffer + "|") : te.name_buffer;
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, shown_name,
                           {name_row.left + 10.0f, name_row.top, name_row.right - 10.0f, name_row.bottom});
            hit_zones_.push_back({HitZone::Kind::EditorActionBtn, name_row.left, name_row.top, name_row.right - name_row.left, 32.0f, 0, "te_name_edit", false, 0});
            cy += 44.0f;
        }

        if (te.adaptive) {
            // ================= ADAPTIVE STUDIO =================
            const float col_x = px + 20.0f;
            // Left column: seed picker
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "S E E D   C O L O R",
                           {col_x, cy, col_x + 240.0f, cy + 15.0f});
            cy += 19.0f;
            const D2D1_RECT_F sv{col_x, cy, col_x + 200.0f, cy + 200.0f};
            draw_sv_square(rt_, sv, te.picker_h, te.picker_s, te.picker_v);
            te_sv_rect_ = sv;
            hit_zones_.push_back({HitZone::Kind::ThemePickerSV, sv.left, sv.top, sv.right - sv.left, sv.bottom - sv.top, 0, {}, false, 0});
            cy += 208.0f;
            const D2D1_RECT_F hue{col_x, cy, col_x + 200.0f, cy + 16.0f};
            draw_hue_strip(rt_, hue, te.picker_h);
            te_hue_rect_ = hue;
            hit_zones_.push_back({HitZone::Kind::ThemePickerHue, hue.left, hue.top, hue.right - hue.left, hue.bottom - hue.top, 0, {}, false, 0});
            cy += 26.0f;

            // hex + RGB row under the picker
            const D2D1_RECT_F hex_f{col_x, cy, col_x + 200.0f, cy + 32.0f};
            draw_rect_themed(rt_, br, th, hex_f, 4.0f, th.colors.input_bg, te.editing_field == 0 ? &th.colors.accent : &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, "#", {hex_f.left + 8.0f, hex_f.top, hex_f.left + 22.0f, hex_f.bottom});
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary,
                           te.editing_field == 0 ? te.token_hex_buffer + "|" : te.adaptive_seed_buffer,
                           {hex_f.left + 20.0f, hex_f.top, hex_f.right - 6.0f, hex_f.bottom});
            hit_zones_.push_back({HitZone::Kind::EditorActionBtn, hex_f.left, hex_f.top, hex_f.right - hex_f.left, 32.0f, 0, "te_hex_field", false, 0});
            cy += 38.0f;
            // R / G / B numeric fields
            for (int ch = 0; ch < 3; ++ch) {
                const D2D1_RECT_F rf{col_x + ch * 68.0f, cy, col_x + ch * 68.0f + 62.0f, cy + 44.0f};
                draw_rect_themed(rt_, br, th, rf, 4.0f, th.colors.input_bg, te.editing_field == ch + 1 ? &th.colors.accent : &th.colors.border);
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, (ch == 0 ? "R" : (ch == 1 ? "G" : "B")),
                               {rf.left + 6.0f, rf.top + 2.0f, rf.right - 6.0f, rf.top + 16.0f});
                std::string chval = (te.editing_field == ch + 1) ? (te.rgb_buffer + "|") : vm_.theme_editor_channel(ch);
                draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, chval,
                               {rf.left + 6.0f, rf.top + 13.0f, rf.right - 4.0f, rf.bottom - 2.0f});
                hit_zones_.push_back({HitZone::Kind::EditorActionBtn, rf.left, rf.top, 62.0f, 44.0f,
                                      static_cast<size_t>(ch), "te_rgb_channel", false, 0});
            }
            cy += 52.0f;
            // variant pills
            const char* variant_labels[3] = {"Auto (Windows)", "Dark", "Light"};
            const char* variant_ids[3] = {"auto", "dark", "light"};
            float vx = col_x;
            for (int vi = 0; vi < 3; ++vi) {
                const bool sel = (te.adaptive_variant == variant_ids[vi]);
                const D2D1_RECT_F vr{vx, cy, vx + 124.0f, cy + 28.0f};
                draw_rect_themed(rt_, br, th, vr, 4.0f, sel ? th.colors.selection_bg : th.colors.surface_alt, sel ? &th.colors.accent : &th.colors.border);
                draw_utf8_text(rt_, sel ? fmt_bold_ : fmt_small_, br, sel ? th.colors.accent : th.colors.text_primary,
                               variant_labels[vi], {vr.left + 10.0f, vr.top, vr.right, vr.bottom});
                hit_zones_.push_back({HitZone::Kind::EditorActionBtn, vr.left, vr.top, 124.0f, 28.0f, 0,
                                      std::string("ad_variant_") + variant_ids[vi], false, 0});
                vx += 132.0f;
            }

            // Right column: what this does + save
            const float rx = px + 260.0f;
            float ry = py + 100.0f + 20.0f;
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "W H A T   T H I S   D O E S",
                           {rx, ry, rx + 300.0f, ry + 15.0f});
            ry += 21.0f;
            const char* help_lines[] = {
                "The built-in Adaptive theme is generated from",
                "one seed color via perceptual OKLCH math —",
                "every surface, accent, selection and border",
                "re-derives so the palette always harmonizes.",
                "",
                "Drag the square to pick saturation & value,",
                "the strip for hue, or type a HEX like #3B82F6",
                "(or R/G/B 59/130/246). Press Enter or drag —",
                "the whole app repaints live. Nothing persists",
                "until you press Save Adaptive Theme.",
            };
            for (const char* line : help_lines) {
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, line,
                               {rx, ry, rx + pw - rx - 16.0f, ry + 16.0f});
                ry += 16.5f;
            }
            ry += 14.0f;
            const D2D1_RECT_F save_ad{rx, ry, rx + 240.0f, ry + 36.0f};
            draw_rect_themed(rt_, br, th, save_ad, 5.0f, th.colors.accent);
            draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Save Adaptive Theme",
                           {save_ad.left + 22.0f, save_ad.top, save_ad.right, save_ad.bottom});
            hit_zones_.push_back({HitZone::Kind::EditorActionBtn, save_ad.left, save_ad.top, 240.0f, 36.0f, 0, "ad_save", false, 0});
            ry += 46.0f;
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                           "Saves adaptiveSeedHex / adaptivePreset into settings.json —",
                           {rx, ry, rx + pw - rx - 16.0f, ry + 16.0f});
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                           "applied on every launch, before your per-theme overrides.",
                           {rx, ry + 15.0f, rx + pw - rx - 16.0f, ry + 31.0f});
        } else if (!te.advanced) {
            // ================= SIMPLE MODE =================
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "PALETTE SEED  ( OKLCH )",
                           {px + 20.0f, cy, px + 300.0f, cy + 15.0f});
            cy += 17.0f;
            // Quick-pick seed swatches — one click derives the palette instantly
            float sx = px + 20.0f;
            for (int i = 0; i < static_cast<int>(kThemeSeedPresets.size()); ++i) {
                core::RgbaColor pc{217, 119, 6, 255};
                core::RgbaColor::parse_hex(kThemeSeedPresets[i], pc);
                const D2D1_RECT_F sw{sx, cy, sx + 30.0f, cy + 30.0f};
                draw_rect_themed(rt_, br, th, sw, 5.0f, pc);
                core::RgbaColor cur_seed{217, 119, 6, 255};
                if (core::RgbaColor::parse_hex(te.seed_buffer, cur_seed) &&
                    cur_seed.r == pc.r && cur_seed.g == pc.g && cur_seed.b == pc.b) {
                    draw_rect_themed(rt_, br, th, {sw.left - 2.0f, sw.top - 2.0f, sw.right + 2.0f, sw.bottom + 2.0f}, 6.0f,
                                     core::RgbaColor{0,0,0,0}, &th.colors.accent);
                }
                hit_zones_.push_back({HitZone::Kind::EditorActionBtn, sw.left - 2.0f, sw.top - 2.0f, sw.right - sw.left + 4.0f, sw.bottom - sw.top + 4.0f,
                                      static_cast<size_t>(i), "te_seed_preset", false, 0});
                sx += 38.0f;
            }
            cy += 40.0f;
            // Seed hex input + variant pills
            const D2D1_RECT_F seed_row{px + 20.0f, cy, px + 20.0f + 264.0f, cy + 34.0f};
            draw_rect_themed(rt_, br, th, seed_row, 4.0f, th.colors.input_bg, te.seed_editing ? &th.colors.accent : &th.colors.border);
            core::RgbaColor seed_col{217, 119, 6, 255};
            core::RgbaColor::parse_hex(te.seed_buffer, seed_col);
            draw_rect_themed(rt_, br, th, {seed_row.left + 7.0f, seed_row.top + 6.0f, seed_row.left + 27.0f, seed_row.bottom - 6.0f}, 3.0f, seed_col);
            const std::string seed_txt = te.seed_editing ? (te.seed_buffer + "|") : te.seed_buffer;
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, seed_txt,
                           {seed_row.left + 36.0f, seed_row.top, seed_row.right - 8.0f, seed_row.bottom});
            hit_zones_.push_back({HitZone::Kind::EditorActionBtn, seed_row.left, seed_row.top, seed_row.right - seed_row.left, 34.0f, 0, "te_seed_edit", false, 0});

            for (int vi = 0; vi < 2; ++vi) {
                const bool want_light = (vi == 1);
                const bool sel = (te.simple_variant == (want_light ? "light" : "dark"));
                const D2D1_RECT_F vr{px + 296.0f + vi * 92.0f, cy, px + 296.0f + vi * 92.0f + 84.0f, cy + 34.0f};
                draw_rect_themed(rt_, br, th, vr, 4.0f, sel ? th.colors.selection_bg : th.colors.surface_alt, sel ? &th.colors.accent : &th.colors.border);
                draw_utf8_text(rt_, sel ? fmt_bold_ : fmt_body_, br, sel ? th.colors.accent : th.colors.text_primary,
                               want_light ? "Light" : "Dark",
                               {vr.left + 16.0f, vr.top, vr.right, vr.bottom});
                hit_zones_.push_back({HitZone::Kind::EditorActionBtn, vr.left, vr.top, vr.right - vr.left, 34.0f, 0,
                                      want_light ? "te_variant_light" : "te_variant_dark", false, 0});
            }
            cy += 46.0f;
            // Derive button + Enter hint
            const D2D1_RECT_F derive_btn{px + 20.0f, cy, px + 190.0f, cy + 32.0f};
            draw_rect_themed(rt_, br, th, derive_btn, 5.0f, th.colors.accent);
            draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Derive Palette",
                           {derive_btn.left + 22.0f, derive_btn.top, derive_btn.right, derive_btn.bottom});
            hit_zones_.push_back({HitZone::Kind::EditorActionBtn, derive_btn.left, derive_btn.top, 170.0f, 32.0f, 0, "te_derive", false, 0});
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "or press Enter in the seed field",
                           {derive_btn.right + 10.0f, cy, derive_btn.right + 320.0f, cy + 32.0f});
            cy += 40.0f;
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                           "One seed drives the whole palette — Dark and Light variants are always generated together (OKLCH harmony).",
                           {px + 20.0f, cy, px + pw - 20.0f, cy + 17.0f});
            cy += 20.0f;
        } else {
            // ================= ADVANCED MODE — scrollable list + live picker =================
            const float list_x = px + 20.0f;
            const float list_w = 330.0f;
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "P A L E T T E   T O K E N S",
                           {list_x, cy, list_x + 240.0f, cy + 15.0f});
            cy += 17.0f;
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                           "Click a token, then drag the picker or type hex / R G B. Enter applies. Mouse wheel scrolls.",
                           {list_x, cy, list_x + list_w + 40.0f, cy + 16.0f});
            cy += 22.0f;
            const auto& tokens = vm::theme_token_table();
            const float row_h = 26.0f;
            const float list_top = cy;
            const float list_bottom = py + ph - 168.0f;   // leave room for pinned footer + preview strip
            const float list_h = std::max(120.0f, list_bottom - list_top);
            const size_t total = tokens.size();
            const size_t visible = static_cast<size_t>(std::max(1.0f, std::floor(list_h / row_h)));
            const int max_scroll = static_cast<int>(total > visible ? total - visible : 0);
            te.token_scroll = std::clamp(te.token_scroll, 0, max_scroll);
            te_token_list_rect_ = D2D1_RECT_F{list_x, list_top, list_x + list_w, list_top + visible * row_h};

            const D2D1_RECT_F list_box{list_x, list_top, list_x + list_w, list_top + visible * row_h};
            rt_->PushAxisAlignedClip(list_box, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (size_t i = static_cast<size_t>(te.token_scroll); i < total; ++i) {
                const size_t row = i - static_cast<size_t>(te.token_scroll);
                if (row >= visible) break;
                const float ty = list_top + static_cast<float>(row) * row_h;
                const bool sel = (te.focused_token == static_cast<int>(i));
                const D2D1_RECT_F tr{list_x, ty, list_x + list_w - 10.0f, ty + row_h - 2.0f};
                if (sel) draw_rect_themed(rt_, br, th, tr, 3.0f, th.colors.selection_bg);
                core::RgbaColor tc{128, 128, 128, 255};
                core::RgbaColor::parse_hex(vm::theme_token_hex(d, i), tc);
                draw_rect_themed(rt_, br, th, {tr.left + 4.0f, tr.top + 4.0f, tr.left + 20.0f, tr.bottom - 4.0f}, 3.0f, tc, &th.colors.border);
                draw_utf8_text(rt_, sel ? fmt_bold_ : fmt_small_, br, sel ? th.colors.accent : th.colors.text_primary,
                               tokens[i].label, {tr.left + 27.0f, tr.top, tr.right, tr.bottom});
                hit_zones_.push_back({HitZone::Kind::EditorActionBtn, tr.left, tr.top, tr.right - tr.left, tr.bottom - tr.top,
                                      i, "te_token", false, 0});
            }
            rt_->PopAxisAlignedClip();
            // slim scrollbar
            const float sb_x = list_box.right - 5.0f;
            br->SetColor(to_d2d(th.colors.surface_alt));
            rt_->FillRectangle({sb_x, list_top, sb_x + 3.0f, list_box.bottom}, br);
            if (total > visible) {
                const float thumb_h = std::max(18.0f, list_h * (static_cast<float>(visible) / static_cast<float>(total)));
                const float frac = max_scroll == 0 ? 0.0f : (static_cast<float>(te.token_scroll) / static_cast<float>(max_scroll));
                const float thumb_y = list_top + frac * (list_h - thumb_h);
                br->SetColor(to_d2d(th.colors.accent));
                rt_->FillRectangle({sb_x, thumb_y, sb_x + 3.0f, thumb_y + thumb_h}, br);
            }
            cy = list_box.bottom + 8.0f;

            // ---- Right column: the color picker (SV square + hue strip + hex/RGB) ----
            const float rx = px + 392.0f;
            const float rw = pw - 392.0f - 20.0f;
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "C O L O R",
                           {rx, list_top - 17.0f + 17.0f - 17.0f, rx + 200.0f, list_top}); // keep label aligned with the list's top row area
            const float np_top = list_top;
            const D2D1_RECT_F sv{rx, np_top, rx + 200.0f, np_top + 200.0f};
            draw_sv_square(rt_, sv, te.picker_h, te.picker_s, te.picker_v);
            te_sv_rect_ = sv;
            hit_zones_.push_back({HitZone::Kind::ThemePickerSV, sv.left, sv.top, sv.right - sv.left, sv.bottom - sv.top, 0, {}, false, 0});
            const D2D1_RECT_F hue{rx, np_top + 208.0f, rx + 200.0f, np_top + 224.0f};
            draw_hue_strip(rt_, hue, te.picker_h);
            te_hue_rect_ = hue;
            hit_zones_.push_back({HitZone::Kind::ThemePickerHue, hue.left, hue.top, hue.right - hue.left, hue.bottom - hue.top, 0, {}, false, 0});

            // hex field
            const D2D1_RECT_F hex_f{rx, np_top + 236.0f, rx + 200.0f, np_top + 268.0f};
            const bool hex_sel = (te.editing_field == 0);
            draw_rect_themed(rt_, br, th, hex_f, 4.0f, th.colors.input_bg, hex_sel ? &th.colors.accent : &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "#", {hex_f.left + 8.0f, hex_f.top, hex_f.left + 22.0f, hex_f.bottom});
            const std::string hex_shown = hex_sel
                ? ((te.focused_token >= 0) ? te.token_hex_buffer + "|" : "select a token…")
                : ((te.focused_token >= 0) ? vm::theme_token_hex(d, static_cast<size_t>(te.focused_token)) : std::string("select a token…"));
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, hex_shown,
                           {hex_f.left + 22.0f, hex_f.top, hex_f.right - 6.0f, hex_f.bottom});
            hit_zones_.push_back({HitZone::Kind::EditorActionBtn, hex_f.left, hex_f.top, hex_f.right - hex_f.left, 32.0f, 0, "te_hex_field", false, 0});

            // R G B fields
            for (int ch = 0; ch < 3; ++ch) {
                const D2D1_RECT_F rf{rx + ch * 68.0f, np_top + 276.0f, rx + ch * 68.0f + 62.0f, np_top + 320.0f};
                const bool ch_sel = (te.editing_field == ch + 1);
                draw_rect_themed(rt_, br, th, rf, 4.0f, th.colors.input_bg, ch_sel ? &th.colors.accent : &th.colors.border);
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, (ch == 0 ? "R" : (ch == 1 ? "G" : "B")),
                               {rf.left + 6.0f, rf.top + 2.0f, rf.right - 6.0f, rf.top + 16.0f});
                std::string chval;
                if (te.focused_token < 0) chval = "—";
                else if (ch_sel) chval = te.rgb_buffer + "|";
                else chval = vm_.theme_editor_channel(ch);
                draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, chval,
                               {rf.left + 6.0f, rf.top + 13.0f, rf.right - 4.0f, rf.bottom - 2.0f});
                hit_zones_.push_back({HitZone::Kind::EditorActionBtn, rf.left, rf.top, 62.0f, 44.0f,
                                      static_cast<size_t>(ch), "te_rgb_channel", false, 0});
            }
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                           "Tab cycles hex → R → G → B · drag the picker for instant updates",
                           {rx, np_top + 330.0f, rx + rw, np_top + 348.0f});
            cy = std::max(cy, np_top + 352.0f);
        }

        // ---- Live preview strip (draft palette applied to mini chrome) ----
        const float fy_pin = py + ph - 62.0f;
        const float pv_top = fy_pin - 84.0f;
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "L I V E   P R E V I E W",
                       {px + 20.0f, pv_top - 16.0f, px + 200.0f, pv_top - 2.0f});
        {
            const D2D1_RECT_F pv{px + 20.0f, pv_top, px + pw - 20.0f, pv_top + 74.0f};
            auto fill_solid = [&](const D2D1_RECT_F& r, const core::RgbaColor& c) {
                ID2D1SolidColorBrush* b = nullptr;
                rt_->CreateSolidColorBrush(to_d2d(c), &b);
                if (b) { rt_->FillRectangle(r, b); b->Release(); }
            };
            auto fill_ellipse = [&](float cx, float cy2, float rr, const core::RgbaColor& c) {
                ID2D1SolidColorBrush* b = nullptr;
                rt_->CreateSolidColorBrush(to_d2d(c), &b);
                if (b) {
                    D2D1_ELLIPSE e{{cx, cy2}, rr, rr};
                    rt_->FillEllipse(e, b);
                    b->Release();
                }
            };
            draw_rect_themed(rt_, br, th, pv, 6.0f, dc.background, &dc.border);
            // Chrome bar with traffic dots + theme name
            fill_solid({pv.left + 2.0f, pv.top + 2.0f, pv.right - 2.0f, pv.top + 17.0f}, dc.chrome_bg);
            fill_ellipse(pv.left + 10.0f, pv.top + 9.5f, 3.0f, dc.danger);
            fill_ellipse(pv.left + 20.0f, pv.top + 9.5f, 3.0f, dc.warning);
            fill_ellipse(pv.left + 30.0f, pv.top + 9.5f, 3.0f, dc.success);
            draw_utf8_text(rt_, fmt_small_, br, dc.chrome_text, d.name,
                           {pv.left + 40.0f, pv.top + 2.0f, pv.left + 260.0f, pv.top + 17.0f});
            // Sidebar rail
            fill_solid({pv.left + 2.0f, pv.top + 17.0f, pv.left + 92.0f, pv.bottom - 2.0f}, dc.sidebar);
            // Content surface + two file rows (one selected, one hover)
            fill_solid({pv.left + 96.0f, pv.top + 21.0f, pv.right - 2.0f, pv.bottom - 2.0f}, dc.surface);
            fill_solid({pv.left + 102.0f, pv.top + 27.0f, pv.right - 8.0f, pv.top + 41.0f}, dc.selection_bg);
            fill_solid({pv.left + 102.0f, pv.top + 45.0f, pv.right - 8.0f, pv.top + 59.0f}, dc.hover_bg);
            fill_solid({pv.left + 108.0f, pv.top + 32.0f, pv.left + 132.0f, pv.top + 37.0f}, dc.accent);
            fill_solid({pv.left + 138.0f, pv.top + 32.5f, pv.left + 260.0f, pv.top + 36.5f}, dc.text_secondary);
            fill_solid({pv.left + 108.0f, pv.top + 50.0f, pv.left + 132.0f, pv.top + 55.0f}, dc.text_muted);
            fill_solid({pv.left + 138.0f, pv.top + 50.5f, pv.left + 240.0f, pv.top + 54.5f}, dc.text_muted);
            // Accent action button
            const D2D1_RECT_F ab{pv.right - 88.0f, pv.bottom - 15.0f, pv.right - 10.0f, pv.bottom - 4.0f};
            fill_solid(ab, dc.accent);
            draw_utf8_text(rt_, fmt_small_, br, {255,255,255,255}, "Open", {ab.left + 26.0f, ab.top - 2.0f, ab.right, ab.bottom});
            // Palette swatch strip
            const core::RgbaColor swatches[] = {dc.accent, dc.accent_hover, dc.text_primary, dc.text_secondary, dc.border, dc.danger, dc.success};
            float swx = pv.left + 8.0f;
            for (const auto& c : swatches) {
                fill_solid({swx, pv.bottom - 8.0f, swx + 18.0f, pv.bottom - 3.0f}, c);
                swx += 23.0f;
            }
        }

        // ---- Pinned footer: folder actions left, save right (adaptive: single Save button) ----
        const float fy = fy_pin;
        if (te.adaptive) {
            const D2D1_RECT_F ad_save_btn{px + 20.0f, fy, px + 20.0f + 220.0f, fy + 30.0f};
            draw_rect_themed(rt_, br, th, ad_save_btn, 5.0f, th.colors.accent);
            draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Save Adaptive Theme",
                           {ad_save_btn.left + 20.0f, ad_save_btn.top, ad_save_btn.right, ad_save_btn.bottom});
            hit_zones_.push_back({HitZone::Kind::EditorActionBtn, ad_save_btn.left, ad_save_btn.top, 220.0f, 30.0f, 0, "ad_save", false, 0});
            const D2D1_RECT_F status_rc{px + 254.0f, fy + 1.0f, px + pw - 20.0f, fy + 29.0f};
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                           "Unsaved — only this window repaints. Save commits adaptiveSeedHex/adaptivePreset to settings.json.", status_rc);
            if (!te.status.empty()) {
                const D2D1_RECT_F sr{px + 20.0f, py + ph - 28.0f, px + pw - 20.0f, py + ph - 8.0f};
                draw_utf8_text(rt_, fmt_small_, br, th.colors.success, te.status, sr);
            }
            goto theme_editor_footer_done;
        }
        {
        const D2D1_RECT_F refresh_btn{px + 20.0f, fy, px + 20.0f + 158.0f, fy + 26.0f};
        draw_rect_themed(rt_, br, th, refresh_btn, 4.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, "Refresh Themes Folder",
                       {refresh_btn.left + 8.0f, refresh_btn.top, refresh_btn.right, refresh_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::EditorActionBtn, refresh_btn.left, refresh_btn.top, 158.0f, 26.0f, 0, "te_refresh", false, 0});

        const D2D1_RECT_F folder_btn{px + 186.0f, fy, px + 186.0f + 150.0f, fy + 26.0f};
        draw_rect_themed(rt_, br, th, folder_btn, 4.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, "Open Themes Folder",
                       {folder_btn.left + 8.0f, folder_btn.top, folder_btn.right, folder_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::EditorActionBtn, folder_btn.left, folder_btn.top, 150.0f, 26.0f, 0, "open_themes_dir", false, 0});

        const D2D1_RECT_F save_btn{px + pw - 268.0f, fy, px + pw - 148.0f, fy + 26.0f};
        draw_rect_themed(rt_, br, th, save_btn, 4.0f, th.colors.surface_alt, &th.colors.accent);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Save Theme",
                       {save_btn.left + 18.0f, save_btn.top, save_btn.right, save_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::EditorActionBtn, save_btn.left, save_btn.top, 120.0f, 26.0f, 0, "te_save", false, 0});

        const D2D1_RECT_F save_apply_btn{px + pw - 140.0f, fy, px + pw - 20.0f, fy + 26.0f};
        draw_rect_themed(rt_, br, th, save_apply_btn, 4.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Save & Apply",
                       {save_apply_btn.left + 14.0f, save_apply_btn.top, save_apply_btn.right, save_apply_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::EditorActionBtn, save_apply_btn.left, save_apply_btn.top, 120.0f, 26.0f, 0, "te_save_apply", false, 0});

        // Status line (feedback + storage hint)
        const D2D1_RECT_F status_rc{px + 20.0f, py + ph - 28.0f, px + pw - 20.0f, py + ph - 8.0f};
        if (!te.status.empty()) {
            draw_utf8_text(rt_, fmt_small_, br, th.colors.success, te.status, status_rc);
        } else {
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                           "Saves write to expstrap/data/themes/<id>.json — built-in themes are never clobbered.", status_rc);
        }
        }
        theme_editor_footer_done:;
    } else if (ov == vm::ActiveOverlay::HomeCustomize) {
        // §16 (v0.0.7): customize the Home page — pin/unpin cards, reorder them. Persists immediately.
        const auto& cards = vm_.full_home_cards();
        const auto& s = vm_.env().settings();
        const float pw = 540.0f;
        const float row_h = 44.0f;
        const float ph = std::min(560.0f, 150.0f + static_cast<float>(cards.size()) * row_h);
        const float px = (win_w - pw) * 0.5f, py = (win_h - ph) * 0.5f;
        draw_rect_themed(rt_, br, th, {px, py, px + pw, py + ph}, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.border);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "H O M E   P A G E",
                       {px + 20.0f, py + 14.0f, px + 300.0f, py + 30.0f});
        draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, "Customize Home",
                       {px + 20.0f, py + 26.0f, px + 400.0f, py + 56.0f});
        const D2D1_RECT_F x_btn{px + pw - 46.0f, py + 18.0f, px + pw - 14.0f, py + 44.0f};
        draw_rect_themed(rt_, br, th, x_btn, 4.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "X", {x_btn.left, x_btn.top, x_btn.right, x_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, x_btn.left, x_btn.top, 32.0f, 26.0f, 0, {}, false, 0});

        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                       "Tick a card to show it on Home; untick to hide. Arrows reorder.",
                       {px + 20.0f, py + 58.0f, px + pw - 20.0f, py + 76.0f});

        float ry = py + 82.0f;
        const auto is_hidden = [&s](const std::string& p2) {
            return std::find(s.home_hidden_cards.begin(), s.home_hidden_cards.end(), p2) != s.home_hidden_cards.end();
        };
        for (size_t i = 0; i < cards.size(); ++i) {
            const auto& q = cards[i];
            const bool hidden = is_hidden(q.target_path);
            const D2D1_RECT_F row{px + 16.0f, ry, px + pw - 16.0f, ry + row_h - 6.0f};
            draw_rect_themed(rt_, br, th, row, 5.0f, hidden ? th.colors.surface_alt : th.colors.surface, &th.colors.border);
            // show/hide checkbox
            const D2D1_RECT_F cb{row.left + 10.0f, row.top + (row.bottom - row.top - 20.0f) * 0.5f,
                                 row.left + 30.0f, row.top + (row.bottom - row.top + 20.0f) * 0.5f};
            draw_rect_themed(rt_, br, th, cb, 4.0f, hidden ? th.colors.input_bg : th.colors.accent,
                             hidden ? &th.colors.border : nullptr);
            if (!hidden) {
                br->SetColor(to_d2d(core::RgbaColor{255, 255, 255, 255}));
                rt_->DrawLine({cb.left + 4.0f, (cb.top + cb.bottom) * 0.5f}, {cb.left + 9.0f, cb.bottom - 5.0f}, br, 2.0f);
                rt_->DrawLine({cb.left + 9.0f, cb.bottom - 5.0f}, {cb.right - 4.0f, cb.top + 5.0f}, br, 2.0f);
            }
            hit_zones_.push_back({HitZone::Kind::HomeCustomizeToggle, cb.left, cb.top, 24.0f, 22.0f, 0, q.target_path, false, 0});
            draw_vector_icon(br, q.icon, row.left + 40.0f, row.top + 8.0f, 18.0f, hidden ? th.colors.text_muted : file_icon_tint(th.colors.accent));
            draw_utf8_text(rt_, fmt_body_, br, hidden ? th.colors.text_muted : th.colors.text_primary, q.label,
                           {row.left + 66.0f, row.top + 2.0f, row.right - 130.0f, row.top + 18.0f});
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, hidden ? "Hidden from Home" : "Shown on Home",
                           {row.left + 66.0f, row.top + 18.0f, row.right - 130.0f, row.bottom});
            // reorder arrows
            const D2D1_RECT_F up_b{row.right - 96.0f, row.top + 5.0f, row.right - 52.0f, row.bottom - 5.0f};
            const D2D1_RECT_F dn_b{row.right - 48.0f, row.top + 5.0f, row.right - 4.0f, row.bottom - 5.0f};
            draw_rect_themed(rt_, br, th, up_b, 4.0f, th.colors.surface_alt, &th.colors.border);
            draw_rect_themed(rt_, br, th, dn_b, 4.0f, th.colors.surface_alt, &th.colors.border);
            const float ucx = (up_b.left + up_b.right) * 0.5f, ucy = (up_b.top + up_b.bottom) * 0.5f;
            const float dcx = (dn_b.left + dn_b.right) * 0.5f, dcy = (dn_b.top + dn_b.bottom) * 0.5f;
            br->SetColor(to_d2d(th.colors.text_primary));
            rt_->DrawLine({ucx - 6.0f, ucy + 3.0f}, {ucx, ucy - 4.0f}, br, 2.0f);
            rt_->DrawLine({ucx, ucy - 4.0f}, {ucx + 6.0f, ucy + 3.0f}, br, 2.0f);
            rt_->DrawLine({dcx - 6.0f, dcy - 3.0f}, {dcx, dcy + 4.0f}, br, 2.0f);
            rt_->DrawLine({dcx, dcy + 4.0f}, {dcx + 6.0f, dcy - 3.0f}, br, 2.0f);
            hit_zones_.push_back({HitZone::Kind::HomeCustomizeUp, up_b.left, up_b.top, 44.0f, up_b.bottom - up_b.top, 0, q.target_path, false, 0});
            hit_zones_.push_back({HitZone::Kind::HomeCustomizeDown, dn_b.left, dn_b.top, 44.0f, dn_b.bottom - dn_b.top, 0, q.target_path, false, 0});
            ry += row_h;
        }

        const float fy = py + ph - 46.0f;
        const D2D1_RECT_F reset_btn{px + 20.0f, fy, px + 20.0f + 170.0f, fy + 30.0f};
        draw_rect_themed(rt_, br, th, reset_btn, 4.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, "Reset to default",
                       {reset_btn.left + 12.0f, reset_btn.top, reset_btn.right, reset_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::HomeCustomizeReset, reset_btn.left, reset_btn.top, 170.0f, 30.0f, 0, {}, false, 0});
        const D2D1_RECT_F done_btn{px + pw - 140.0f, fy, px + pw - 20.0f, fy + 30.0f};
        draw_rect_themed(rt_, br, th, done_btn, 4.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255, 255, 255, 255}, "Done",
                       {done_btn.left + 34.0f, done_btn.top, done_btn.right, done_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, done_btn.left, done_btn.top, 120.0f, 30.0f, 0, {}, false, 0});
    } else if (ov == vm::ActiveOverlay::CustomSidebarGroups) {
        // §10 (v0.0.7): manage user-created sidebar groups — rename, icon, pinned paths, order, delete.
        const auto& cgs = vm_.env().settings().custom_sidebar_groups;
        const float pw = 600.0f;
        float content_h = 0.0f;
        for (const auto& g : cgs) content_h += 46.0f + static_cast<float>(g.paths.size()) * 21.0f;
        const float ph = std::clamp(152.0f + content_h, 236.0f, std::min(620.0f, win_h - 36.0f));
        const float px = (win_w - pw) * 0.5f, py = (win_h - ph) * 0.5f;
        draw_rect_themed(rt_, br, th, {px, py, px + pw, py + ph}, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.border);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "S I D E B A R",
                       {px + 20.0f, py + 12.0f, px + 300.0f, py + 28.0f});
        draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, "Custom Groups",
                       {px + 20.0f, py + 24.0f, px + 400.0f, py + 54.0f});
        const D2D1_RECT_F x_btn{px + pw - 44.0f, py + 18.0f, px + pw - 14.0f, py + 44.0f};
        draw_rect_themed(rt_, br, th, x_btn, 4.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "X", {x_btn.left, x_btn.top, x_btn.right, x_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, x_btn.left, x_btn.top, 30.0f, 26.0f, 0, {}, false, 0});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                       "One icon per group · click the icon to cycle · click the title to rename · saved instantly",
                       {px + 20.0f, py + 56.0f, px + pw - 20.0f, py + 74.0f});

        const float body_bottom = py + ph - 52.0f;
        const D2D1_RECT_F rows_clip{px, py + 76.0f, px + pw, body_bottom};
        rt_->PushAxisAlignedClip(rows_clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        float ry = py + 82.0f;
        for (size_t i = 0; i < cgs.size() && ry < body_bottom; ++i) {
            const auto& g = cgs[i];
            const bool editing = (vm_.custom_group_edit_id() == g.id);
            // icon cycle button
            const D2D1_RECT_F icon_b{px + 16.0f, ry + 2.0f, px + 16.0f + 30.0f, ry + 32.0f};
            draw_rect_themed(rt_, br, th, icon_b, 4.0f, th.colors.input_bg, &th.colors.border);
            if (!g.icon.empty()) draw_vector_icon(br, g.icon, icon_b.left + 6.0f, icon_b.top + 5.0f, 18.0f, th.colors.accent);
            else draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "—", {icon_b.left, icon_b.top, icon_b.right, icon_b.bottom});
            hit_zones_.push_back({HitZone::Kind::CustomGroupIconCycle, icon_b.left, icon_b.top, 30.0f, 30.0f, 0, g.id, false, 0});
            // title field (click to rename inline)
            const D2D1_RECT_F title_b{icon_b.right + 8.0f, ry + 2.0f, icon_b.right + 8.0f + 214.0f, ry + 32.0f};
            draw_rect_themed(rt_, br, th, title_b, 4.0f, th.colors.input_bg, editing ? &th.colors.accent : &th.colors.border);
            const std::string shown = editing ? (vm_.custom_group_edit_buffer() + "|") : g.title;
            draw_utf8_text(rt_, editing ? fmt_bold_ : fmt_body_, br, th.colors.text_primary, shown,
                           {title_b.left + 10.0f, title_b.top, title_b.right - 6.0f, title_b.bottom});
            hit_zones_.push_back({HitZone::Kind::CustomGroupTitleEdit, title_b.left, title_b.top, title_b.right - title_b.left, 30.0f, 0, g.id, false, 0});
            // add-folder button
            const D2D1_RECT_F addf_b{title_b.right + 8.0f, ry + 2.0f, title_b.right + 8.0f + 96.0f, ry + 32.0f};
            draw_rect_themed(rt_, br, th, addf_b, 4.0f, th.colors.surface_alt, &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, "+ Folder",
                           {addf_b.left + 16.0f, addf_b.top, addf_b.right, addf_b.bottom});
            hit_zones_.push_back({HitZone::Kind::CustomGroupAddFolder, addf_b.left, addf_b.top, 96.0f, 30.0f, 0, g.id, false, 0});
            // order + delete
            const float bx = addf_b.right + 10.0f;
            const D2D1_RECT_F up_b{bx, ry + 2.0f, bx + 26.0f, ry + 32.0f};
            const D2D1_RECT_F dn_b{bx + 30.0f, ry + 2.0f, bx + 56.0f, ry + 32.0f};
            const D2D1_RECT_F del_b{bx + 60.0f, ry + 2.0f, bx + 86.0f, ry + 32.0f};
            const core::RgbaColor danger_tint{200, 80, 80, 255};
            draw_rect_themed(rt_, br, th, up_b, 4.0f, th.colors.surface_alt, &th.colors.border);
            draw_rect_themed(rt_, br, th, dn_b, 4.0f, th.colors.surface_alt, &th.colors.border);
            draw_rect_themed(rt_, br, th, del_b, 4.0f, th.colors.surface_alt, &danger_tint);
            br->SetColor(to_d2d(th.colors.text_primary));
            const float ucy = (up_b.top + up_b.bottom) * 0.5f, dcx = (dn_b.left + dn_b.right) * 0.5f;
            rt_->DrawLine({up_b.left + 6.0f, ucy + 3.0f}, {(up_b.left + up_b.right) * 0.5f, ucy - 4.0f}, br, 1.8f);
            rt_->DrawLine({(up_b.left + up_b.right) * 0.5f, ucy - 4.0f}, {up_b.right - 6.0f, ucy + 3.0f}, br, 1.8f);
            rt_->DrawLine({dn_b.left + 6.0f, ucy - 3.0f}, {dcx, ucy + 4.0f}, br, 1.8f);
            rt_->DrawLine({dcx, ucy + 4.0f}, {dn_b.right - 6.0f, ucy - 3.0f}, br, 1.8f);
            draw_utf8_text(rt_, fmt_small_, br, core::RgbaColor{225, 110, 110, 255}, "X", del_b);
            hit_zones_.push_back({HitZone::Kind::CustomGroupUp, up_b.left, up_b.top, 26.0f, 30.0f, 0, g.id, false, 0});
            hit_zones_.push_back({HitZone::Kind::CustomGroupDown, dn_b.left, dn_b.top, 26.0f, 30.0f, 0, g.id, false, 0});
            hit_zones_.push_back({HitZone::Kind::CustomGroupDelete, del_b.left, del_b.top, 26.0f, 30.0f, 0, g.id, false, 0});
            ry += 40.0f;
            // pinned path sub-rows
            for (size_t pi = 0; pi < g.paths.size() && ry + 20.0f <= body_bottom; ++pi) {
                const std::string& pth = g.paths[pi];
                const D2D1_RECT_F pr{px + 54.0f, ry, px + pw - 16.0f, ry + 19.0f};
                draw_vector_icon(br, "folder", pr.left, pr.top + 2.0f, 13.0f, th.colors.text_muted);
                std::string disp = pth;
                if (disp.size() > 52) disp = "..." + disp.substr(disp.size() - 49);
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, disp,
                               {pr.left + 20.0f, pr.top, pr.right - 30.0f, pr.bottom});
                const D2D1_RECT_F rm_b{pr.right - 22.0f, pr.top, pr.right, pr.bottom};
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "x", rm_b);
                hit_zones_.push_back({HitZone::Kind::CustomGroupRemovePath, rm_b.left, rm_b.top, 22.0f, 19.0f, pi, g.id, false, 0});
                ry += 21.0f;
            }
            ry += 6.0f;
        }
        rt_->PopAxisAlignedClip();

        const float fy = py + ph - 44.0f;
        const D2D1_RECT_F new_b{px + 20.0f, fy, px + 20.0f + 170.0f, fy + 30.0f};
        draw_rect_themed(rt_, br, th, new_b, 4.0f, th.colors.surface_alt, &th.colors.accent);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "+ New Group",
                       {new_b.left + 14.0f, new_b.top, new_b.right, new_b.bottom});
        hit_zones_.push_back({HitZone::Kind::CustomGroupAdd, new_b.left, new_b.top, 170.0f, 30.0f, 0, {}, false, 0});
        const D2D1_RECT_F done_b{px + pw - 140.0f, fy, px + pw - 20.0f, fy + 30.0f};
        draw_rect_themed(rt_, br, th, done_b, 4.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255, 255, 255, 255}, "Done",
                       {done_b.left + 36.0f, done_b.top, done_b.right, done_b.bottom});
        hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, done_b.left, done_b.top, 120.0f, 30.0f, 0, {}, false, 0});
    } else if (ov == vm::ActiveOverlay::ContextMenuEditor) {
        const float pw = 660.0f, ph = 440.0f;
        const float px = (win_w - pw) * 0.5f, py = (win_h - ph) * 0.5f;
        draw_rect_themed(rt_, br, th, {px, py, px + pw, py + ph}, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.border);
        draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, "Custom Context Menu Editor",
                       {px + 20.0f, py + 14.0f, px + 520.0f, py + 44.0f});

        float cy = py + 54.0f;
        // §context-menu-fix: surface contextmenu.json parse problems instead of silently
        // falling back to built-in items (this is why custom entries "didn't appear").
        if (!vm_.env().context_menu_parse_error().empty()) {
            const D2D1_RECT_F warn{px + 20.0f, cy, px + pw - 20.0f, cy + 40.0f};
            const core::RgbaColor warn_border{214, 158, 46, 255};
            draw_rect_themed(rt_, br, th, warn, 4.0f, core::RgbaColor{214, 158, 46, 28}, &warn_border);
            draw_utf8_text(rt_, fmt_small_, br, core::RgbaColor{240, 200, 110, 255},
                           "contextmenu.json issue: " + vm_.env().context_menu_parse_error().substr(0, 130),
                           {warn.left + 10.0f, warn.top + 2.0f, warn.right - 10.0f, warn.bottom - 2.0f});
            cy += 46.0f;
        }
        for (size_t i = 0; i < vm_.env().context_menu().items.size() && cy + 28.0f < py + ph - 90.0f; ++i) {
            const auto& ci = vm_.env().context_menu().items[i];
            const D2D1_RECT_F r{px + 20.0f, cy, px + pw - 20.0f, cy + 26.0f};
            draw_rect_themed(rt_, br, th, r, 4.0f, th.colors.surface_alt, &th.colors.border);
            const std::string sub_note = !ci.items.empty() ? ("  [" + std::to_string(ci.items.size()) + " submenu items]") : ("   ->   " + ci.command);
            const std::string row_txt = std::string(ci.enabled ? "[x] " : "[ ] ") + ci.label + sub_note + "  (" + ci.match + ")";
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, row_txt,
                           {r.left + 10.0f, r.top, r.right - 10.0f, r.bottom});
            hit_zones_.push_back({HitZone::Kind::EditorActionBtn, r.left, r.top, r.right - r.left, 26.0f, i, "toggle_menu_item", false, 0});
            cy += 30.0f;
        }

        const D2D1_RECT_F add_btn{px + 20.0f, py + ph - 48.0f, px + 210.0f, py + ph - 16.0f};
        draw_rect_themed(rt_, br, th, add_btn, 5.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "+ Add PowerShell Item",
                       {add_btn.left + 12.0f, add_btn.top, add_btn.right, add_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::EditorActionBtn, add_btn.left, add_btn.top, 190.0f, 32.0f, 0, "add_ps_item", false, 0});

        const D2D1_RECT_F json_btn{px + 220.0f, py + ph - 48.0f, px + 410.0f, py + ph - 16.0f};
        draw_rect_themed(rt_, br, th, json_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Edit contextmenu.json",
                       {json_btn.left + 14.0f, json_btn.top, json_btn.right, json_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::EditorActionBtn, json_btn.left, json_btn.top, 190.0f, 32.0f, 0, "open_menu_json", false, 0});

        const D2D1_RECT_F close_btn{px + pw - 110.0f, py + ph - 48.0f, px + pw - 20.0f, py + ph - 16.0f};
        draw_rect_themed(rt_, br, th, close_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Close",
                       {close_btn.left + 24.0f, close_btn.top, close_btn.right, close_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, close_btn.left, close_btn.top, 90.0f, 32.0f, 0, {}, false, 0});
    } else if (ov == vm::ActiveOverlay::ConfirmPermanentDelete) {
        // §permanent-delete: explicit danger confirmation (paths list + danger/cancel)
        const auto& paths = vm_.pending_permanent_delete();
        const float dw = 520.0f, dh = 210.0f;
        const float dx = (win_w - dw) * 0.5f, dy = (win_h - dh) * 0.5f;
        const core::RgbaColor danger_border{200, 60, 60, 255};
        draw_rect_themed(rt_, br, th, {dx, dy, dx + dw, dy + dh}, th.metrics.corner_radius + 2.0f, th.colors.surface, &danger_border);

        draw_vector_icon(br, "file", dx + 22.0f, dy + 20.0f, 26.0f, core::RgbaColor{225, 80, 80, 255});
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Delete permanently?",
                       {dx + 58.0f, dy + 16.0f, dx + dw - 20.0f, dy + 42.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                       std::to_string(paths.size()) + " item(s) will be permanently deleted (Shift+Delete). This action cannot be undone.",
                       {dx + 58.0f, dy + 42.0f, dx + dw - 20.0f, dy + 66.0f});
        std::string list;
        const size_t show = std::min<size_t>(4, paths.size());
        for (size_t i = 0; i < show; ++i) {
            list += "  - " + core::PathUtils::file_name(paths[i]) + "\n";
        }
        if (paths.size() > show) list += "  ... and " + std::to_string(paths.size() - show) + " more";
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, list,
                       {dx + 24.0f, dy + 72.0f, dx + dw - 24.0f, dy + 130.0f});

        const D2D1_RECT_F cancel_btn{dx + dw - 300.0f, dy + dh - 46.0f, dx + dw - 156.0f, dy + dh - 12.0f};
        draw_rect_themed(rt_, br, th, cancel_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Cancel",
                       {cancel_btn.left + 26.0f, cancel_btn.top, cancel_btn.right, cancel_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::ConfirmDeleteNo, cancel_btn.left, cancel_btn.top, cancel_btn.right - cancel_btn.left, 34.0f, 0, {}, false, 0});

        const D2D1_RECT_F danger_btn{dx + dw - 148.0f, dy + dh - 46.0f, dx + dw - 16.0f, dy + dh - 12.0f};
        draw_rect_themed(rt_, br, th, danger_btn, 5.0f, core::RgbaColor{200, 60, 60, 255});
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Delete",
                       {danger_btn.left + 30.0f, danger_btn.top, danger_btn.right, danger_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::ConfirmDeleteYes, danger_btn.left, danger_btn.top, danger_btn.right - danger_btn.left, 34.0f, 0, {}, false, 0});
    } else if (ov == vm::ActiveOverlay::FileOpErrorDialog) {
        // §4: our own themed file-op error dialog (was previously unreachable — VM-only overlay)
        const auto& fo = vm_.file_op_dialog();
        const float fw = 560.0f, fh = 300.0f;
        const float fx = (win_w - fw) * 0.5f, fy = (win_h - fh) * 0.5f;
        draw_rect_themed(rt_, br, th, {fx, fy, fx + fw, fy + fh}, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.border);

        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, fo.error_title.empty() ? "File operation failed" : fo.error_title,
                       {fx + 22.0f, fy + 16.0f, fx + fw - 22.0f, fy + 44.0f});
        // §9 (v0.0.6): multi-line detail — word-wrapped onto up to 6 lines so the exact reason is readable.
        {
            const std::string detail = fo.error_detail.empty() ? std::string("One or more items could not be processed.") : fo.error_detail;
            float dy = fy + 48.0f;
            size_t start = 0;
            int lines_drawn = 0;
            while (start < detail.size() && lines_drawn < 6) {
                size_t nl = detail.find('\n', start);
                std::string line;
                if (nl == std::string::npos) { line = detail.substr(start); start = detail.size(); }
                else { line = detail.substr(start, nl - start); start = nl + 1; }
                // hard-clip overly long lines by pixel width
                while (!line.empty() && measure_text_width(fmt_small_, line) > fw - 44.0f) {
                    size_t cut = line.size();
                    while (cut > 0 && measure_text_width(fmt_small_, line.substr(0, cut)) > fw - 44.0f) cut -= std::max<size_t>(1, cut / 16);
                    draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, line.substr(0, cut),
                                   {fx + 22.0f, dy, fx + fw - 22.0f, dy + 20.0f});
                    dy += 18.0f;
                    line.erase(0, cut);
                    if (++lines_drawn >= 6) break;
                }
                if (lines_drawn < 6) {
                    draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, line,
                                   {fx + 22.0f, dy, fx + fw - 22.0f, dy + 20.0f});
                    dy += 18.0f;
                    ++lines_drawn;
                }
            }
        }

        float fy2 = fy + 192.0f;
        if (fo.total_items > 0) {
            char prog[96];
            std::snprintf(prog, sizeof(prog), "Completed %zu / %zu%s", fo.completed_items, fo.total_items,
                          fo.speed_mbps > 0.0 ? "  -  " : "");
            std::string prog_txt = prog;
            if (fo.speed_mbps > 0.0) {
                char speed[32];
                std::snprintf(speed, sizeof(speed), "%.1f MB/s", fo.speed_mbps);
                prog_txt += speed;
            }
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, prog_txt,
                           {fx + 22.0f, fy2, fx + fw - 22.0f, fy2 + 20.0f});
            fy2 += 22.0f;
        }
        if (!fo.current_item.empty()) {
            draw_utf8_text(rt_, fmt_mono_, br, th.colors.text_muted, core::PathUtils::file_name(fo.current_item),
                           {fx + 22.0f, fy2, fx + fw - 22.0f, fy2 + 20.0f});
        }

        const D2D1_RECT_F admin_btn{fx + fw - 372.0f, fy + fh - 52.0f, fx + fw - 216.0f, fy + fh - 14.0f};
        draw_rect_themed(rt_, br, th, admin_btn, 5.0f, th.colors.surface_alt, &th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Retry as Admin",
                       {admin_btn.left + 14.0f, admin_btn.top, admin_btn.right, admin_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::FileOpErrorRetryAdmin, admin_btn.left, admin_btn.top, admin_btn.right - admin_btn.left, 38.0f, 0, {}, false, 0});

        const D2D1_RECT_F retry_btn{fx + fw - 208.0f, fy + fh - 52.0f, fx + fw - 128.0f, fy + fh - 14.0f};
        draw_rect_themed(rt_, br, th, retry_btn, 5.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Retry",
                       {retry_btn.left + 14.0f, retry_btn.top, retry_btn.right, retry_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::FileOpErrorRetry, retry_btn.left, retry_btn.top, retry_btn.right - retry_btn.left, 38.0f, 0, {}, false, 0});

        const D2D1_RECT_F close_btn{fx + fw - 120.0f, fy + fh - 52.0f, fx + fw - 18.0f, fy + fh - 14.0f};
        draw_rect_themed(rt_, br, th, close_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Close",
                       {close_btn.left + 26.0f, close_btn.top, close_btn.right, close_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::FileOpErrorClose, close_btn.left, close_btn.top, 102.0f, 38.0f, 0, {}, false, 0});
    } else if (ov == vm::ActiveOverlay::UntrustedCommandPrompt) {
        // §4: themed confirmation for user-authored context menu commands flagged as untrusted
        const auto& up = vm_.untrusted_prompt();
        const float uw = 540.0f, uh = 250.0f;
        const float ux = (win_w - uw) * 0.5f, uy = (win_h - uh) * 0.5f;
        const core::RgbaColor amber_border{214, 158, 46, 255};
        draw_rect_themed(rt_, br, th, {ux, uy, ux + uw, uy + uh}, th.metrics.corner_radius + 2.0f, th.colors.surface, &amber_border);

        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Run this command?",
                       {ux + 22.0f, uy + 16.0f, ux + uw - 22.0f, uy + 44.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                       "This context menu action was created from a command you (or a previous session) added. Run it only if you trust it.",
                       {ux + 22.0f, uy + 46.0f, ux + uw - 22.0f, uy + 84.0f});
        const std::string cmdline = up.expanded.executable + (up.expanded.arguments.empty() ? "" : (" " + up.expanded.arguments));
        draw_rect_themed(rt_, br, th, {ux + 16.0f, uy + 88.0f, ux + uw - 16.0f, uy + 130.0f}, 4.0f, th.colors.background, &th.colors.border);
        draw_utf8_text(rt_, fmt_mono_, br, th.colors.text_primary, cmdline.substr(0, 220),
                       {ux + 24.0f, uy + 94.0f, ux + uw - 24.0f, uy + 126.0f});

        const D2D1_RECT_F once_btn{ux + 16.0f, uy + uh - 48.0f, ux + 160.0f, uy + uh - 12.0f};
        draw_rect_themed(rt_, br, th, once_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Run once",
                       {once_btn.left + 28.0f, once_btn.top, once_btn.right, once_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::UntrustedRunOnce, once_btn.left, once_btn.top, 144.0f, 36.0f, 0, {}, false, 0});

        const D2D1_RECT_F trust_btn{ux + 172.0f, uy + uh - 48.0f, ux + 344.0f, uy + uh - 12.0f};
        draw_rect_themed(rt_, br, th, trust_btn, 5.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Always trust",
                       {trust_btn.left + 24.0f, trust_btn.top, trust_btn.right, trust_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::UntrustedTrust, trust_btn.left, trust_btn.top, 172.0f, 36.0f, 0, {}, false, 0});

        const D2D1_RECT_F cancel_btn{ux + 356.0f, uy + uh - 48.0f, ux + uw - 16.0f, uy + uh - 12.0f};
        draw_rect_themed(rt_, br, th, cancel_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Cancel",
                       {cancel_btn.left + 24.0f, cancel_btn.top, cancel_btn.right, cancel_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::UntrustedCancel, cancel_btn.left, cancel_btn.top, cancel_btn.right - cancel_btn.left, 36.0f, 0, {}, false, 0});
    } else if (ov == vm::ActiveOverlay::PropertiesDialog) {
        const float pw = 480.0f, ph = 320.0f;
        const float px = (win_w - pw) * 0.5f, py = (win_h - ph) * 0.5f;
        draw_rect_themed(rt_, br, th, {px, py, px + pw, py + ph}, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.border);

        const auto sel = vm_.selected_paths();
        const std::string target = sel.empty() ? vm_.focused_pane().current_path : sel.front();
        draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, "Properties", {px + 20.0f, py + 14.0f, px + 360.0f, py + 44.0f});
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, core::PathUtils::file_name(target),
                       {px + 20.0f, py + 54.0f, px + pw - 20.0f, py + 78.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, "Location: " + target,
                       {px + 20.0f, py + 84.0f, px + pw - 20.0f, py + 106.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary,
                       "Selected Size: " + core::FileEntry::format_bytes(vm_.selected_total_bytes()),
                       {px + 20.0f, py + 112.0f, px + pw - 20.0f, py + 134.0f});

        const D2D1_RECT_F sys_btn{px + 20.0f, py + ph - 48.0f, px + 240.0f, py + ph - 16.0f};
        draw_rect_themed(rt_, br, th, sys_btn, 5.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Open System Properties...",
                       {sys_btn.left + 14.0f, sys_btn.top, sys_btn.right, sys_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::EditorActionBtn, sys_btn.left, sys_btn.top, 220.0f, 32.0f, 0, "sys_props:" + target, false, 0});

        const D2D1_RECT_F close_btn{px + pw - 110.0f, py + ph - 48.0f, px + pw - 20.0f, py + ph - 16.0f};
        draw_rect_themed(rt_, br, th, close_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Close",
                       {close_btn.left + 24.0f, close_btn.top, close_btn.right, close_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, close_btn.left, close_btn.top, 90.0f, 32.0f, 0, {}, false, 0});
    }

    br->Release();
}

void MainWindow::on_middle_click(float px, float py) {
    for (auto it = hit_zones_.rbegin(); it != hit_zones_.rend(); ++it) {
        if (zone_index_of(hit_zones_, it) < overlay_zone_base_) continue; // modal up: background inert
        if (!it->contains(px, py)) continue;
        if (it->kind == HitZone::Kind::TabSelect) {
            vm_.close_tab(it->index);
            return;
        }
        if (it->kind == HitZone::Kind::FileRow) {
            // §4 (0.0.5): middle-click preview removed — middle-click on a file only selects it.
            // Spacebar toggles the right Info/Preview pane (see behavior.space_action).
            vm_.set_right_pane_focused(it->right_pane);
            vm_.select_single(it->index, false, false);
            return;
        }
    }
}

void MainWindow::apply_picker_drag(float px, float py) {
    auto& te = vm_.theme_editor_ui();
    if (te.picker_drag_sv && te_sv_rect_.right > te_sv_rect_.left) {
        const float w = te_sv_rect_.right - te_sv_rect_.left;
        const float h = te_sv_rect_.bottom - te_sv_rect_.top;
        te.picker_s = std::clamp((px - te_sv_rect_.left) / w, 0.0f, 1.0f);
        te.picker_v = 1.0f - std::clamp((py - te_sv_rect_.top) / h, 0.0f, 1.0f);
        vm_.theme_editor_apply_picker_hsv();
        return;
    }
    if (te.picker_drag_hue && te_hue_rect_.right > te_hue_rect_.left) {
        const float w = te_hue_rect_.right - te_hue_rect_.left;
        te.picker_h = std::clamp((px - te_hue_rect_.left) / w, 0.0f, 1.0f) * 360.0f;
        vm_.theme_editor_apply_picker_hsv();
    }
}

void MainWindow::on_left_click(float px, float py, bool double_click, bool ctrl, bool shift) {
    // §2 (v0.0.6): click inside the inline rename editor places the caret at the clicked codepoint;
    // a click anywhere else commits the rename exactly once (letting the rest of the click behave normally).
    if (vm_.focused_pane().is_renaming) {
        const D2D1_RECT_F rc{rename_cell_rect_.left, rename_cell_rect_.top, rename_cell_rect_.right, rename_cell_rect_.bottom};
        if (px >= rc.left - 4.0f && px <= rc.right && py >= rc.top && py <= rc.bottom) {
            const std::string& buf = vm_.focused_pane().rename_buffer;
            size_t best = 0;
            float best_d = std::fabs(px - rc.left);
            size_t b = 0;
            while (b < buf.size()) {
                size_t bl = 1;
                const unsigned char c = static_cast<unsigned char>(buf[b]);
                if ((c & 0x80) == 0) bl = 1;
                else if ((c & 0xE0) == 0xC0) bl = 2;
                else if ((c & 0xF0) == 0xE0) bl = 3;
                else if ((c & 0xF8) == 0xF0) bl = 4;
                b = std::min(buf.size(), b + bl);
                const float w = measure_text_width(fmt_body_, std::string_view(buf).substr(0, b));
                const float d = std::fabs(px - (rc.left + w));
                if (d < best_d) { best_d = d; best = b; }
            }
            vm_.rename_set_cursor(best, shift);
            return;
        }
        vm_.commit_inline_rename();
        // fall through — Explorer applies the outside click normally after committing
    }

    search_focused_ = false;
    search_backspace_latch_ = false;
    vm_.settings_ui().search_focused = false;

    // §17 (v0.0.6): mouse-down inside the Quick View text stage starts a text selection.
    const auto pv_type_now = vm_.current_preview().type;
    if (pv_type_now == core::PreviewType::Text || pv_type_now == core::PreviewType::LyricsLrc) {
        if (auto pos = qv_text_hit_at(px, py)) {
            auto& qv = vm_.quick_view();
            qv.text_sel_anchor = *pos;
            qv.text_sel_cursor = *pos;
            qv_text_selecting_ = true;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
    }

    // §1.5: committing an inline text edit on blur (click anywhere: other control, empty space, overlay chrome).
    if (vm_.settings_ui().editing_text_setting) {
        auto& sui = vm_.settings_ui();
        const bool keep_editing = [&]() {
            for (auto it = hit_zones_.rbegin(); it != hit_zones_.rend(); ++it) {
                if (zone_index_of(hit_zones_, it) < overlay_zone_base_) continue;
                if (!it->contains(px, py)) continue;
                return it->kind == HitZone::Kind::SettingsCycleControl && it->payload == sui.editing_setting_id;
            }
            return false;
        }();
        if (!keep_editing) {
            std::string v = sui.editing_buffer;
            const size_t b = v.find_first_not_of(" \t");
            const size_t e = v.find_last_not_of(" \t");
            v = (b == std::string::npos) ? std::string() : v.substr(b, e - b + 1);
            const std::string id = sui.editing_setting_id;
            sui.editing_text_setting = false;
            sui.editing_setting_id.clear();
            sui.editing_buffer.clear();
            vm_.apply_setting_value(id, v);
            rebuild_text_formats();
        }
    }

    for (auto it = hit_zones_.rbegin(); it != hit_zones_.rend(); ++it) {
        if (zone_index_of(hit_zones_, it) < overlay_zone_base_) continue; // modal up: background inert
        if (!it->contains(px, py)) continue;

        switch (it->kind) {
            case HitZone::Kind::ChromeMinimize: ShowWindow(hwnd_, SW_MINIMIZE); return;
            case HitZone::Kind::ChromeMaximize: ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE); return;
            case HitZone::Kind::ChromeClose:    PostMessageW(hwnd_, WM_CLOSE, 0, 0); return;
            case HitZone::Kind::ContextMenuItem: {
                const size_t d = static_cast<size_t>(it->menu_depth);
                // §7 (v0.0.6): a lazy native submenu may not be expanded yet — expand it first so a single
                // click on "7-Zip"/"Send To" opens the submenu instead of invoking a bogus command.
                std::vector<size_t> click_path(open_submenu_path_.begin(),
                                               open_submenu_path_.begin() + std::min(d, open_submenu_path_.size()));
                click_path.push_back(it->index);
                vm_.expand_context_menu_submenu(click_path);
                const auto* list_ptr = &vm_.open_context_menu_model().items;
                if (d > 0) {
                    const auto* par = resolve_submenu_parent(*list_ptr, open_submenu_path_, d - 1);
                    list_ptr = par ? &par->children : nullptr;
                }
                if (list_ptr && it->index < list_ptr->size()) {
                    const auto& target_item = (*list_ptr)[it->index];
                    if (!target_item.children.empty()) {
                        // Click opens submenu immediately (§2.6)
                        open_submenu_path_.resize(d);
                        open_submenu_path_.push_back(it->index);
                        return;
                    }
                    POINT spt{static_cast<LONG>(px), static_cast<LONG>(py)};
                    ClientToScreen(hwnd_, &spt);
                    const auto copy_item = target_item;
                    open_submenu_path_.clear();
                    vm_.invoke_context_menu_entry(copy_item, spt.x, spt.y);
                }
                return;
            }
            case HitZone::Kind::PreviewZoomIn:
                vm_.quick_view().image_zoom = std::clamp(vm_.quick_view().image_zoom + 0.25f, 0.25f, 5.0f);
                return;
            case HitZone::Kind::PreviewZoomOut:
                vm_.quick_view().image_zoom = std::clamp(vm_.quick_view().image_zoom - 0.25f, 0.25f, 5.0f);
                return;
            case HitZone::Kind::SidebarGroupToggleVis: {
                auto& scfg = vm_.env().sidebar();
                if (it->index < scfg.groups.size()) {
                    scfg.groups[it->index].visible = !scfg.groups[it->index].visible;
                    vm_.env().save_sidebar();
                    vm_.rebuild_sidebar();
                }
                return;
            }
            case HitZone::Kind::SidebarGroupMoveUp: {
                auto& scfg = vm_.env().sidebar();
                if (it->index < scfg.groups.size() && it->index > 0) {
                    std::swap(scfg.groups[it->index], scfg.groups[it->index - 1]);
                    vm_.env().save_sidebar();
                    vm_.rebuild_sidebar();
                }
                return;
            }
            case HitZone::Kind::SidebarGroupMoveDown: {
                auto& scfg = vm_.env().sidebar();
                if (it->index + 1 < scfg.groups.size()) {
                    std::swap(scfg.groups[it->index], scfg.groups[it->index + 1]);
                    vm_.env().save_sidebar();
                    vm_.rebuild_sidebar();
                }
                return;
            }
            case HitZone::Kind::OpenArchiveBtn: {
                const std::string target = vm_.preview_target_path();
                if (!target.empty()) vm_.open_archive_path(target);
                return;
            }
            case HitZone::Kind::UpdateToastDismiss:
                vm_.dismiss_update_toast();
                return;
            case HitZone::Kind::UpdateToast:
                vm_.dismiss_update_toast();
                vm_.set_overlay(vm::ActiveOverlay::SettingsWindow);
                {
                    const auto secs = core::SettingsCatalog::sections();
                    for (size_t i = 0; i < secs.size(); ++i) {
                        if (secs[i] == "About") { vm_.settings_ui().section_index = i; break; }
                    }
                    vm_.settings_ui().search_query.clear();
                    vm_.settings_ui().scroll_y = 0.0f;
                    vm_.settings_ui().search_focused = false;
                }
                return;
            case HitZone::Kind::PreviewPlayPause: {
                // §19: open (or toggle) the panel's audio in the shared MCI engine — no separate popup needed
                const std::string ppath = vm_.preview_target_path();
                if (ppath.empty()) return;
                if (quickview_media_.is_open() && panel_media_path_ == ppath) {
                    quickview_media_.toggle();
                    return;
                }
                quickview_media_.close();
                auto& qv = vm_.quick_view();
                if (qv.media_volume <= 0.0f) qv.media_volume = 0.85f;
                const bool is_video = vm_.current_preview().type == core::PreviewType::AudioVideo;
                if (quickview_media_.open(ppath, is_video, hwnd_, 0, 0, 0, 0)) {
                    panel_media_path_ = ppath;
                    quickview_media_.set_volume(static_cast<int>(qv.media_volume * 1000.0f));
                    quickview_media_.set_mute(qv.media_muted);
                } else {
                    panel_media_path_.clear();
                    vm_.env().logger().log("WARN", "PreviewPane", "MCI could not open audio: " + ppath);
                }
                return;
            }
            case HitZone::Kind::PreviewVolDown:
            case HitZone::Kind::PreviewVolUp: {
                auto& qv = vm_.quick_view();
                if (qv.media_volume <= 0.0f) qv.media_volume = 0.85f;
                qv.media_volume = std::clamp(qv.media_volume + (it->kind == HitZone::Kind::PreviewVolUp ? 0.1f : -0.1f), 0.0f, 1.0f);
                if (quickview_media_.is_open()) quickview_media_.set_volume(static_cast<int>(qv.media_volume * 1000.0f));
                return;
            }
            case HitZone::Kind::PreviewMuteToggle: {
                auto& qv = vm_.quick_view();
                qv.media_muted = !qv.media_muted;
                if (quickview_media_.is_open()) quickview_media_.set_mute(qv.media_muted);
                return;
            }

            case HitZone::Kind::PreviewScrubBar: {
                auto& qv = vm_.quick_view();
                const float ratio = std::clamp((px - it->x) / std::max(1.0f, it->w), 0.0f, 1.0f);
                qv.video_scrub_ratio = ratio;
                if (quickview_media_.is_open()) {
                    const uint64_t len = quickview_media_.duration_ms();
                    if (len > 0) quickview_media_.seek_ms(static_cast<uint64_t>(ratio * static_cast<double>(len)));
                }
                return;
            }
            case HitZone::Kind::PreviewPaneClose:
                vm_.set_right_panel_visible(false);
                return;
            case HitZone::Kind::PreviewOpenExternal:
                shell::ShellContextMenuExtractor::execute_shell_command(hwnd_, it->payload, "", "", false);
                return;
            case HitZone::Kind::CustomizeZoneTarget:
                vm_.toggle_customize_mode();
                if (it->payload == "settings:appearance") vm_.open_settings(1);
                else if (it->payload == "settings:general") vm_.open_settings(0);
                else if (it->payload == "settings:behavior") vm_.open_settings(2);
                else if (it->payload == "edit:context_menu") vm_.set_overlay(vm::ActiveOverlay::ContextMenuEditor);
                return;
            case HitZone::Kind::SettingsSectionTab:
                vm_.settings_ui().search_query.clear();
                vm_.settings_ui().scroll_y = 0.0f;
                vm_.settings_ui().section_index = it->index;
                return;
            case HitZone::Kind::SettingsSearchField:
                vm_.settings_ui().search_focused = true;
                return;
            case HitZone::Kind::SettingsCycleControl: {
                // §1.5: Choice settings open an inline dropdown menu (no more blind click-cycling).
                const core::SettingDescriptor* desc = nullptr;
                for (const auto& d : core::SettingsCatalog::all_descriptors()) {
                    if (d.id == it->payload) { desc = &d; break; }
                }
                if (desc && desc->kind == core::SettingControlKind::Choice && !desc->choices.empty()) {
                    auto& sui = vm_.settings_ui();
                    sui.open_choice_setting_id = (sui.open_choice_setting_id == it->payload) ? std::string() : it->payload;
                    return;
                }
                if (desc && desc->kind == core::SettingControlKind::Text) {
                    // §1.5: free-text setting (e.g. Custom Icon Color) — enter inline edit mode.
                    auto& sui = vm_.settings_ui();
                    sui.editing_text_setting = true;
                    sui.editing_setting_id = it->payload;
                    sui.editing_buffer = core::SettingsCatalog::format_value(vm_.env().settings(), it->payload);
                    if (it->payload == "appearance.icon_color_hex" && sui.editing_buffer == "theme accent") {
                        sui.editing_buffer.clear(); // empty = theme accent
                    }
                    sui.open_choice_setting_id.clear();
                    return;
                }
                vm_.apply_setting_mutation(it->payload);
                vm_.thumbnails().set_out_of_proc_enabled(vm_.env().settings().run_shell_extensions_out_of_proc);
                rebuild_text_formats();
                update_tray_and_win_e_hook();
                return;
            }
            case HitZone::Kind::FilterDropdownBtn:
                filter_dropdown_open_ = !filter_dropdown_open_;
                return;
            case HitZone::Kind::SortMenuBtn:
                sort_menu_open_ = !sort_menu_open_;
                filter_dropdown_open_ = false;
                view_dropdown_open_ = false;
                return;
            case HitZone::Kind::SortMenuOption:
                vm_.toggle_sort_column(it->payload);
                return;
            case HitZone::Kind::ColumnToggleOption:
                vm_.toggle_column_visibility(it->payload);
                return;
            case HitZone::Kind::FolderSizesMenuOption:
                vm_.toggle_folder_sizes_view();
                return;
            case HitZone::Kind::FilterDropdownOption:
                vm_.set_active_filter(it->payload);
                filter_dropdown_open_ = false;
                return;
            case HitZone::Kind::SettingsDropdownOption: {
                const core::SettingDescriptor* desc = nullptr;
                for (const auto& d : core::SettingsCatalog::all_descriptors()) {
                    if (d.id == it->payload) { desc = &d; break; }
                }
                if (desc && it->index < desc->choices.size()) {
                    vm_.apply_setting_value(it->payload, desc->choices[it->index]);
                }
                vm_.settings_ui().open_choice_setting_id.clear();
                vm_.thumbnails().set_out_of_proc_enabled(vm_.env().settings().run_shell_extensions_out_of_proc);
                rebuild_text_formats();
                update_tray_and_win_e_hook();
                return;
            }
            case HitZone::Kind::SettingsToggleControl:
                vm_.apply_setting_mutation(it->payload);
                vm_.thumbnails().set_out_of_proc_enabled(vm_.env().settings().run_shell_extensions_out_of_proc);
                rebuild_text_formats();
                update_tray_and_win_e_hook();
                return;
            case HitZone::Kind::SettingsResetControl:
                vm_.apply_setting_reset(it->payload);
                vm_.thumbnails().set_out_of_proc_enabled(vm_.env().settings().run_shell_extensions_out_of_proc);
                rebuild_text_formats();
                update_tray_and_win_e_hook();
                return;
            case HitZone::Kind::SettingsActionBtn:
                if (it->payload == "toggle_hkcu") {
                    const bool cur_active = vm_.settings_ui().integration_status.folder_double_click_active ||
                                            vm_.settings_ui().integration_status.folder_context_open_active;
                    vm_.toggle_explorer_integration(!cur_active);
                } else if (it->payload == "restore_win_defaults") {
                    vm_.restore_windows_explorer_defaults();
                    update_tray_and_win_e_hook();
                } else if (it->payload == "open_data_dir") {
                    vm_.set_overlay(vm::ActiveOverlay::None);
                    vm_.navigate_to(core::PathUtils::to_utf8(vm_.env().data_dir()), true);
                } else if (it->payload == "jump_integration") {
                    // §8: hero "Configure Replacement ->" actually jumps to the Integration section.
                    const auto secs = core::SettingsCatalog::sections();
                    for (size_t i = 0; i < secs.size(); ++i) {
                        if (secs[i] == "Integration") {
                            vm_.settings_ui().section_index = i;
                            break;
                        }
                    }
                    vm_.settings_ui().search_query.clear();
                    vm_.settings_ui().scroll_y = 0.0f;
                    vm_.settings_ui().search_focused = false;
                } else if (it->payload == "toggle_ifeo") {
                    // §8: the "Intercept explorer.exe (UAC)" button was unwired — it now works.
                    vm_.toggle_system_ifeo_redirect(!vm_.settings_ui().integration_status.system_wide_ifeo_active);
                } else if (it->payload == "open_theme_editor") {
                    vm_.open_theme_editor(); // draft from the active theme; reloads the themes folder first
                } else if (it->payload == "open_adaptive_studio") {
                    vm_.open_theme_editor();        // reloads themes folder first
                    vm_.theme_editor_focus_tab(2);  // jump straight into the Adaptive Studio tab
                } else if (it->payload == "appearance_refresh_themes") {
                    // §8 (v0.0.6): reload expstrap/data/themes/*.json so user-imported themes appear.
                    vm_.theme_editor_refresh_themes();
                    vm_.settings_ui().banner_note = vm_.theme_editor_ui().status;
                    vm_.set_status_message("Themes folder reloaded");
                } else if (it->payload == "adaptive_auto" || it->payload == "adaptive_light" || it->payload == "adaptive_dark") {
                    // §6: single Adaptive theme; Light/Dark/Auto all derive from the user's seed color.
                    vm_.env().settings().adaptive_preset =
                        (it->payload == "adaptive_dark") ? "dark" : (it->payload == "adaptive_light" ? "light" : "auto");
                    vm_.env().set_active_theme("adaptive");
                    vm_.env().save_settings();
                    rebuild_text_formats();
                } else if (it->payload == "update_channel_stable" || it->payload == "update_channel_prerelease") {
                    // §8 (v0.0.6): switch the update channel, persist, and re-check against it immediately.
                    vm_.apply_setting_value("updates.channel",
                                            it->payload == "update_channel_prerelease" ? "prerelease" : "stable");
                    vm_.update_ui().phase = vm::UpdateUiState::Phase::Idle;
                    vm_.start_update_check(/*user_initiated=*/true);
                } else if (it->payload == "download_update") {
                    vm_.start_update_download();
                } else if (it->payload == "restart_update") {
                    vm_.restart_to_apply_update();
                } else if (it->payload == "update_release_notes") {
                    const std::string url = vm_.update_ui().release_url.empty()
                        ? std::string(shell::kReleasesPage)
                        : vm_.update_ui().release_url;
#if defined(_WIN32)
                    const std::wstring wurl = core::PathUtils::from_utf8(url);
                    ShellExecuteW(hwnd_, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
                    (void)url;
#endif
                }
                return;
            case HitZone::Kind::MultiRenameField:
                vm_.multi_rename().active_field = static_cast<int>(it->index);
                return;
            case HitZone::Kind::MultiRenameToggle: {
                auto& mr = vm_.multi_rename();
                if (it->payload == "regex") mr.spec.use_regex = !mr.spec.use_regex;
                else if (it->payload == "ins_counter") mr.spec.replace_template += "_{counter:03}";
                else if (it->payload == "ins_date")    mr.spec.replace_template += "_{date:YYYY-MM-DD}";
                else if (it->payload == "cycle_case") {
                    mr.spec.case_mode = static_cast<core::rename::CaseTransform>((static_cast<int>(mr.spec.case_mode) + 1) % 6);
                }
                vm_.rebuild_multi_rename_plan();
                return;
            }
            case HitZone::Kind::MultiRenameApply:
                vm_.apply_multi_rename();
                return;
            case HitZone::Kind::TabSelect:
                vm_.close_context_menu();
                vm_.select_tab(it->index);
                return;
            case HitZone::Kind::TabClose:
                vm_.close_context_menu();
                vm_.close_tab(it->index);
                return;
            case HitZone::Kind::NewTabBtn:
                vm_.close_context_menu();
                vm_.new_tab("shell:Home");
                return;
            case HitZone::Kind::NavBack:    vm_.close_context_menu(); vm_.go_back(); return;
            case HitZone::Kind::NavForward: vm_.close_context_menu(); vm_.go_forward(); return;
            case HitZone::Kind::NavUp:      vm_.close_context_menu(); vm_.go_up(); return;
            case HitZone::Kind::NavRefresh: vm_.close_context_menu(); vm_.refresh_current(); return;
            case HitZone::Kind::NavHome:    vm_.close_context_menu(); vm_.go_home(); return;
            case HitZone::Kind::BreadcrumbSegment:
                vm_.close_context_menu();
                vm_.navigate_to(it->payload, true);
                return;
            case HitZone::Kind::AddressBarField:
                vm_.close_context_menu();
                vm_.set_address_edit_mode(true);
                return;
            case HitZone::Kind::SearchField:
                vm_.close_context_menu();
                vm_.set_address_edit_mode(false);
                search_focused_ = true;
                return;
            case HitZone::Kind::ViewMenuBtn:
                view_dropdown_open_ = !view_dropdown_open_;
                return;
            case HitZone::Kind::ViewMenuOption: {
                auto& p = vm_.focused_pane();
                if (it->index < 4) {
                    p.view_mode = static_cast<core::ViewMode>(it->index);
                    vm_.remember_current_folder_state();
                }
                view_dropdown_open_ = false;
                return;
            }
            case HitZone::Kind::DualPaneButton:
                vm_.toggle_dual_pane();
                return;
            case HitZone::Kind::SizesToggleBtn:
                vm_.execute_command_by_id("view:folder_sizes");
                return;
            case HitZone::Kind::PanelToggleBtn:
                vm_.toggle_right_panel();
                return;
            case HitZone::Kind::SettingsButton:
                vm_.open_settings(0);
                return;
            case HitZone::Kind::SidebarGroupToggle:
                vm_.toggle_sidebar_group(it->index); // §11: persist to sidebar.json so it survives rebuilds
                return;
            case HitZone::Kind::SidebarNode:
            case HitZone::Kind::HomeCard:
                vm_.close_context_menu();
                vm_.navigate_to(it->payload, true);
                return;
            case HitZone::Kind::HomeCustomizeBtn:
                vm_.set_overlay(vm::ActiveOverlay::HomeCustomize);
                return;
            case HitZone::Kind::HomeCustomizeToggle:
                vm_.toggle_home_card(it->payload);
                return;
            case HitZone::Kind::HomeCustomizeUp:
                vm_.move_home_card(it->payload, -1);
                return;
            case HitZone::Kind::HomeCustomizeDown:
                vm_.move_home_card(it->payload, +1);
                return;
            case HitZone::Kind::HomeCustomizeReset:
                vm_.reset_home_cards();
                return;
            case HitZone::Kind::CustomGroupManage:
                vm_.set_overlay(vm::ActiveOverlay::CustomSidebarGroups);
                return;
            case HitZone::Kind::CustomGroupVis:
                vm_.custom_group_toggle_visible(it->payload);
                return;
            case HitZone::Kind::CustomGroupTitleEdit:
                if (vm_.custom_group_edit_id() == it->payload) vm_.custom_group_end_edit(true);
                else vm_.custom_group_begin_edit(it->payload);
                return;
            case HitZone::Kind::CustomGroupIconCycle:
                vm_.custom_group_end_edit(false);
                vm_.custom_group_cycle_icon(it->payload);
                return;
            case HitZone::Kind::CustomGroupUp:
                vm_.custom_group_move(it->payload, -1);
                return;
            case HitZone::Kind::CustomGroupDown:
                vm_.custom_group_move(it->payload, +1);
                return;
            case HitZone::Kind::CustomGroupDelete:
                vm_.custom_group_end_edit(false);
                vm_.custom_group_remove(it->payload);
                return;
            case HitZone::Kind::CustomGroupAdd:
                vm_.custom_group_end_edit(false);
                vm_.custom_group_add();
                return;
            case HitZone::Kind::CustomGroupAddFolder: {
                const std::string gid = it->payload;
                IFileOpenDialog* dlg = nullptr;
                if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg))) && dlg) {
                    DWORD opts = 0;
                    dlg->GetOptions(&opts);
                    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                    if (SUCCEEDED(dlg->Show(hwnd_))) {
                        IShellItem* res_item = nullptr;
                        if (SUCCEEDED(dlg->GetResult(&res_item)) && res_item) {
                            PWSTR fpath = nullptr;
                            if (SUCCEEDED(res_item->GetDisplayName(SIGDN_FILESYSPATH, &fpath)) && fpath) {
                                vm_.custom_group_add_path(gid, win::wide_to_utf8(fpath));
                                CoTaskMemFree(fpath);
                            }
                            res_item->Release();
                        }
                    }
                    dlg->Release();
                }
                return;
            }
            case HitZone::Kind::CustomGroupRemovePath:
                vm_.custom_group_remove_path(it->payload, it->index);
                return;
            case HitZone::Kind::HomeOpenFolderBtn: {
                IFileOpenDialog* dlg = nullptr;
                if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg))) && dlg) {
                    DWORD opts = 0;
                    dlg->GetOptions(&opts);
                    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                    if (SUCCEEDED(dlg->Show(hwnd_))) {
                        IShellItem* res_item = nullptr;
                        if (SUCCEEDED(dlg->GetResult(&res_item)) && res_item) {
                            PWSTR fpath = nullptr;
                            if (SUCCEEDED(res_item->GetDisplayName(SIGDN_FILESYSPATH, &fpath)) && fpath) {
                                vm_.navigate_to(win::wide_to_utf8(fpath), true);
                                CoTaskMemFree(fpath);
                            }
                            res_item->Release();
                        }
                    }
                    dlg->Release();
                }
                return;
            }
            case HitZone::Kind::ColumnHeader:
                vm_.set_right_pane_focused(it->right_pane);
                vm_.toggle_sort_column(it->payload);
                return;
            case HitZone::Kind::ScrollThumb: {
                const size_t pi = it->index;
                scrollbar_drag_ = true;
                scrollbar_drag_pane_ = pi;
                scrollbar_grab_off_ = std::max(0.0f, py - it->y);
                return;
            }
            case HitZone::Kind::ScrollTrackBtn: {
                const size_t pi = it->index;
                auto& spane = (pi == 1) ? vm_.right_pane() : vm_.active_tab();
                const auto& m = scroll_metrics_[pi];
                const float page = std::max(40.0f, m.list_h * 0.9f);
                spane.scroll_y = std::max(0.0f, spane.scroll_y + ((it->payload == "up") ? -page : page));
                return;
            }
            case HitZone::Kind::FileRow:
                vm_.close_context_menu();
                vm_.set_right_pane_focused(it->right_pane);
                if (double_click || vm_.env().settings().single_click_to_open) {
                    KillTimer(hwnd_, TIMER_PREVIEW_DEBOUNCE);
                    vm_.activate_item(it->index, ctrl);
                } else {
                    vm_.select_single(it->index, shift, ctrl, true);
                    SetTimer(hwnd_, TIMER_PREVIEW_DEBOUNCE, 35, nullptr);
                    // §24: remember this press so WM_MOUSEMOVE can turn it into an OLE drag-out
                    if (!shift && !ctrl) {
                        file_drag_maybe_ = true;
                        file_drag_start_ = POINT{static_cast<LONG>(px), static_cast<LONG>(py)};
                        file_drag_index_ = it->index;
                    }
                }
                return;
            case HitZone::Kind::PaletteRow:
                vm_.execute_command_by_id(it->payload);
                return;
            case HitZone::Kind::SetupThemeChip:
                vm_.env().set_active_theme(it->payload);
                vm_.env().save_settings();
                rebuild_text_formats();
                return;
            case HitZone::Kind::SetupStartFolderChip:
                vm_.env().settings().default_start_folder = it->payload;
                vm_.env().save_settings();
                return;
            case HitZone::Kind::SetupIntegrationToggle: {
                const bool cur = vm_.env().settings().default_file_manager_per_user;
                vm_.toggle_explorer_integration(!cur);
                return;
            }
            case HitZone::Kind::SetupShellToggle:
                vm_.env().settings().enable_native_shell_menu = !vm_.env().settings().enable_native_shell_menu;
                vm_.env().save_settings();
                return;
            case HitZone::Kind::SetupFinishBtn:
                vm_.env().settings().first_run_completed = true;
                vm_.env().save_settings();
                vm_.set_overlay(vm::ActiveOverlay::None);
                return;
            case HitZone::Kind::ThemePickerSV: {
                auto& te = vm_.theme_editor_ui();
                te.picker_drag_sv = true;
                te.picker_drag_hue = false;
                apply_picker_drag(px, py);
                return;
            }
            case HitZone::Kind::ThemePickerHue: {
                auto& te = vm_.theme_editor_ui();
                te.picker_drag_hue = true;
                te.picker_drag_sv = false;
                apply_picker_drag(px, py);
                return;
            }
            case HitZone::Kind::EditorActionBtn: {
                if (it->payload == "open_themes_dir") {
                    vm_.set_overlay(vm::ActiveOverlay::None);
                    vm_.navigate_to(core::PathUtils::to_utf8(vm_.env().themes_dir()), true);
                } else if (it->payload == "open_menu_json") {
                    shell::ShellContextMenuExtractor::execute_shell_command(
                        hwnd_, "notepad.exe", "\"" + core::PathUtils::to_utf8(vm_.env().context_menu_file()) + "\"", "", false);
                } else if (it->payload == "add_ps_item") {
                    core::CustomMenuItem ps;
                    ps.id = "powershell_" + std::to_string(vm_.env().context_menu().items.size() + 1);
                    ps.label = draft_menu_label_;
                    ps.icon = "terminal";
                    ps.command = draft_menu_cmd_;
                    ps.args = draft_menu_args_;
                    ps.working_dir = "{dir}";
                    ps.match = "folder;background";
                    vm_.env().context_menu().items.push_back(std::move(ps));
                    vm_.env().save_context_menu();
                } else if (it->payload == "toggle_menu_item" && it->index < vm_.env().context_menu().items.size()) {
                    auto& item = vm_.env().context_menu().items[it->index];
                    item.enabled = !item.enabled;
                    vm_.env().save_context_menu();
                } else if (it->payload.rfind("sys_props:", 0) == 0) {
                    shell::Win32ShellFileOperation::show_system_properties(hwnd_, it->payload.substr(10));
                } else if (it->payload == "te_tab_simple") {
                    vm_.theme_editor_focus_tab(0);
                } else if (it->payload == "te_tab_advanced") {
                    vm_.theme_editor_focus_tab(1);
                } else if (it->payload == "te_tab_adaptive") {
                    vm_.theme_editor_focus_tab(2);
                } else if (it->payload == "te_hex_field") {
                    auto& te = vm_.theme_editor_ui();
                    te.editing_field = 0;
                    te.name_editing = false;
                    te.seed_editing = false;
                    if (te.adaptive) te.token_hex_buffer = te.adaptive_seed_buffer;
                } else if (it->payload == "te_rgb_channel" && it->index < 3) {
                    auto& te = vm_.theme_editor_ui();
                    te.editing_field = static_cast<int>(it->index) + 1;
                    te.rgb_buffer = vm_.theme_editor_channel(static_cast<int>(it->index));
                    te.name_editing = false;
                    te.seed_editing = false;
                } else if (it->payload == "ad_variant_auto" || it->payload == "ad_variant_dark" || it->payload == "ad_variant_light") {
                    auto& te = vm_.theme_editor_ui();
                    te.adaptive_variant = (it->payload == "ad_variant_dark") ? "dark" : (it->payload == "ad_variant_light") ? "light" : "auto";
                    vm_.theme_editor_adaptive_regenerate();
                } else if (it->payload == "ad_save") {
                    vm_.theme_editor_adaptive_save();
                } else if (it->payload == "te_name_edit") {
                    auto& te = vm_.theme_editor_ui();
                    te.name_editing = !te.name_editing;
                    if (te.name_editing) { te.name_buffer = te.draft.name; te.seed_editing = false; te.focused_token = -1; te.editing_field = -1; }
                } else if (it->payload == "te_seed_edit") {
                    auto& te = vm_.theme_editor_ui();
                    te.seed_editing = !te.seed_editing;
                    if (te.seed_editing) { te.seed_buffer = te.draft.colors.accent.to_hex(); te.name_editing = false; te.focused_token = -1; te.editing_field = -1; }
                } else if (it->payload == "te_variant_dark" || it->payload == "te_variant_light") {
                    auto& te = vm_.theme_editor_ui();
                    te.simple_variant = (it->payload == "te_variant_light") ? "light" : "dark";
                } else if (it->payload == "te_seed_preset" && it->index < kThemeSeedPresets.size()) {
                    // §8: one-click seed — derive the full OKLCH palette from a curated swatch.
                    auto& te = vm_.theme_editor_ui();
                    te.seed_buffer = kThemeSeedPresets[it->index];
                    te.name_editing = false;
                    te.seed_editing = false;
                    te.focused_token = -1;
                    vm_.theme_editor_derive_simple();
                } else if (it->payload == "te_token") {
                    vm_.theme_editor_focus_token(static_cast<int>(it->index));
                } else if (it->payload == "te_token_field") {
                    // re-focus the hex field; the token selection already holds the buffer
                    if (vm_.theme_editor_ui().focused_token < 0) vm_.theme_editor_ui().status = "Pick a token row first.";
                } else if (it->payload == "te_save") {
                    vm_.theme_editor_save(/*apply=*/false);
                } else if (it->payload == "te_save_apply") {
                    vm_.theme_editor_save(/*apply=*/true);
                    rebuild_text_formats();
                }
                return;
            }
            case HitZone::Kind::OverlayCloseBtn:
                vm_.set_overlay(vm::ActiveOverlay::None);
                return;
            case HitZone::Kind::FileOpErrorRetry:
                vm_.retry_failed_file_op();
                return;
            case HitZone::Kind::FileOpErrorRetryAdmin:
                vm_.retry_failed_file_op_elevated();
                return;
            case HitZone::Kind::FileOpErrorClose:
                vm_.file_op_dialog().retry_sources.clear();
                vm_.set_overlay(vm::ActiveOverlay::None);
                return;
            case HitZone::Kind::UntrustedRunOnce:
                vm_.confirm_untrusted_command(false);
                return;
            case HitZone::Kind::UntrustedTrust:
                vm_.confirm_untrusted_command(true);
                return;
            case HitZone::Kind::UntrustedCancel:
                vm_.set_overlay(vm::ActiveOverlay::None);
                return;
            case HitZone::Kind::ConfirmDeleteYes:
                vm_.confirm_pending_permanent_delete(true);
                return;
            case HitZone::Kind::ConfirmDeleteNo:
                vm_.confirm_pending_permanent_delete(false);
                return;
            case HitZone::Kind::GenericOverlayClose:
                vm_.set_overlay(vm::ActiveOverlay::None);
                return;
            default:
                break;
        }
    }

    vm_.settings_ui().open_choice_setting_id.clear(); // §1.5: click anywhere else closes the dropdown
    filter_dropdown_open_ = false; // §12: click anywhere else closes the filter dropdown
    view_dropdown_open_ = false;   // §13: and the view picker
    sort_menu_open_ = false;       // §7 (v0.0.6): and the sort/columns menu
    open_submenu_path_.clear();
    vm_.close_context_menu();
    vm_.set_address_edit_mode(false);
    vm_.clear_selection();
}

void MainWindow::on_right_click(float px, float py) {
    if (vm_.active_overlay() != vm::ActiveOverlay::None) {
        // Modal up: right-clicks act on the modal (or nothing) — never open a context menu over it.
        return;
    }
    open_submenu_path_.clear();
    bool hit_row = false;
    for (auto it = hit_zones_.rbegin(); it != hit_zones_.rend(); ++it) {
        if (zone_index_of(hit_zones_, it) < overlay_zone_base_) continue; // modal up: rows inert
        if (it->kind == HitZone::Kind::FileRow && it->contains(px, py)) {
            vm_.set_right_pane_focused(it->right_pane);
            if (vm_.focused_pane().selected_indices.count(it->index) == 0) {
                vm_.select_single(it->index, false, false);
            }
            hit_row = true;
            break;
        }
    }
    vm_.open_context_menu_at(static_cast<int>(px), static_cast<int>(py), !hit_row);
}

namespace {
/// Build the canonical "Ctrl+Shift+T"-style chord for a virtual key, matching the
/// serialization used by KeybindingSpec::default_keybindings() and keybindings.json.
std::string chord_key_name(WPARAM vk) {
    if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(vk));
    if (vk >= '0' && vk <= '9') return std::string(1, static_cast<char>(vk)); // VK_0..VK_9 == ASCII
    if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(static_cast<int>(vk - VK_F1) + 1);
    switch (vk) {
        case VK_SPACE:      return "Space";
        case VK_RETURN:     return "Enter";
        case VK_BACK:       return "Backspace";
        case VK_ESCAPE:     return "Esc";
        case VK_TAB:        return "Tab";
        case VK_DELETE:     return "Delete";
        case VK_OEM_COMMA:  return ",";
        case VK_OEM_PERIOD: return ".";
        case VK_OEM_MINUS:  return "-";
        case VK_OEM_PLUS:   return "=";   // the +/= key
        case VK_OEM_1:      return ";";
        case VK_OEM_2:      return "/";
        case VK_OEM_3:      return "`";
        case VK_OEM_4:      return "[";
        case VK_OEM_5:      return "\\";
        case VK_OEM_6:      return "]";
        case VK_OEM_7:      return "'";
        default:            return {};
    }
}

std::string build_chord(WPARAM vk, bool ctrl, bool shift, bool alt) {
    const std::string key = chord_key_name(vk);
    if (key.empty()) return {};
    std::string out;
    if (ctrl)  out += "Ctrl+";
    if (shift) out += "Shift+";
    if (alt)   out += "Alt+";
    out += key;
    return out;
}
} // namespace

void MainWindow::on_key_down(WPARAM vk, bool ctrl, bool shift, bool alt) {
    if (vm_.active_overlay() == vm::ActiveOverlay::SettingsWindow && vm_.settings_ui().editing_text_setting) {
        // §1.5: single-line editor for Text settings — Enter commits, Esc cancels.
        auto& sui = vm_.settings_ui();
        if (vk == VK_ESCAPE) {
            sui.editing_text_setting = false;
            sui.editing_setting_id.clear();
            sui.editing_buffer.clear();
            return;
        }
        if (vk == VK_RETURN) {
            std::string v = sui.editing_buffer;
            const size_t b = v.find_first_not_of(" \t");
            const size_t e = v.find_last_not_of(" \t");
            v = (b == std::string::npos) ? std::string() : v.substr(b, e - b + 1);
            const std::string id = sui.editing_setting_id;
            sui.editing_text_setting = false;
            sui.editing_setting_id.clear();
            sui.editing_buffer.clear();
            vm_.apply_setting_value(id, v);
            vm_.thumbnails().advance_viewport_epoch();
            rebuild_text_formats();
            return;
        }
        if (vk == VK_BACK && !sui.editing_buffer.empty()) {
            size_t i = sui.editing_buffer.size() - 1;
            while (i > 0 && (static_cast<unsigned char>(sui.editing_buffer[i]) & 0xC0) == 0x80) --i; // UTF-8 boundary
            sui.editing_buffer.erase(i);
            return;
        }
        return; // swallow everything else (arrows, F-keys, ...) while the editor is open
    }

    if (vk == VK_ESCAPE) {
        if (view_dropdown_open_) { view_dropdown_open_ = false; return; }
        if (filter_dropdown_open_) { filter_dropdown_open_ = false; return; }
        if (sort_menu_open_) { sort_menu_open_ = false; return; }
        if (vm_.is_context_menu_open()) {
            if (!open_submenu_path_.empty()) { open_submenu_path_.pop_back(); return; }
            vm_.close_context_menu();
            return;
        }
        if (vm_.is_customize_mode()) { vm_.toggle_customize_mode(); return; }
        if (vm_.active_overlay() == vm::ActiveOverlay::ConfirmPermanentDelete) { vm_.confirm_pending_permanent_delete(false); return; }
        if (vm_.active_overlay() == vm::ActiveOverlay::FileOpErrorDialog) { vm_.set_overlay(vm::ActiveOverlay::None); return; }
        if (vm_.active_overlay() == vm::ActiveOverlay::UntrustedCommandPrompt) { vm_.set_overlay(vm::ActiveOverlay::None); return; }
        if (vm_.active_overlay() != vm::ActiveOverlay::None) { vm_.set_overlay(vm::ActiveOverlay::None); return; }
        if (vm_.address_edit_mode()) { vm_.set_address_edit_mode(false); return; }
        if (vm_.focused_pane().is_renaming) { vm_.cancel_inline_rename(); return; }
        if (vm_.focused_pane().type_to_search_active) { vm_.clear_search_bar(); search_backspace_latch_ = false; search_input_.clear(); return; }
        if (search_focused_) { search_focused_ = false; search_backspace_latch_ = false; return; }
        vm_.clear_selection();
        return;
    }

    // Submenu Left/Right arrow navigation (§2.6)
    if (vm_.is_context_menu_open()) {
        if (vk == VK_LEFT && !open_submenu_path_.empty()) {
            open_submenu_path_.pop_back();
            return;
        }
        if (vk == VK_RIGHT && pending_hover_depth_ >= 0) {
            open_submenu_path_.resize(static_cast<size_t>(pending_hover_depth_));
            open_submenu_path_.push_back(pending_hover_idx_);
            return;
        }
    }

    // Settings Window (`Ctrl+,`) and Multi-Rename (`Ctrl+Shift+R`) are bound via keybindings.json (edit:settings / edit:multi_rename).
    if (ctrl && shift && vk == 'M')   { vm_.toggle_customize_mode(); return; }

    // Command Palette: Ctrl+K is bound via keybindings.json (edit:palette); Ctrl+Shift+P stays a built-in bonus chord.
    if (ctrl && shift && vk == 'P') {
        vm_.set_overlay(vm::ActiveOverlay::CommandPalette);
        return;
    }
    if (vm_.active_overlay() == vm::ActiveOverlay::ConfirmPermanentDelete) {
        if (vk == VK_RETURN) vm_.confirm_pending_permanent_delete(true);
        else if (vk == VK_ESCAPE) vm_.confirm_pending_permanent_delete(false);
        return;
    }
    if (vm_.active_overlay() == vm::ActiveOverlay::UntrustedCommandPrompt) {
        if (vk == VK_RETURN) vm_.confirm_untrusted_command(false); // Run once (least privilege by default)
        else if (vk == VK_ESCAPE) vm_.set_overlay(vm::ActiveOverlay::None);
        return;
    }
    if (vm_.active_overlay() == vm::ActiveOverlay::FileOpErrorDialog) {
        if (vk == VK_RETURN) vm_.retry_failed_file_op();
        else if (vk == VK_ESCAPE) vm_.set_overlay(vm::ActiveOverlay::None);
        return;
    }

    if (vm_.active_overlay() == vm::ActiveOverlay::SettingsWindow && vm_.settings_ui().search_focused) {
        if (vk == VK_BACK && !vm_.settings_ui().search_query.empty()) {
            utf8_pop_back(vm_.settings_ui().search_query);
        }
        return;
    }

    if (vm_.active_overlay() == vm::ActiveOverlay::MultiRenameDialog) {
        auto& mr = vm_.multi_rename();
        if (vk == VK_TAB) { mr.active_field = 1 - mr.active_field; return; }
        if (vk == VK_RETURN) { vm_.apply_multi_rename(); return; }
        if (vk == VK_BACK) {
            std::string& fld = (mr.active_field == 0) ? mr.spec.find_pattern : mr.spec.replace_template;
            if (!fld.empty()) { utf8_pop_back(fld); vm_.rebuild_multi_rename_plan(); }
            return;
        }
        return;
    }

    if (vm_.active_overlay() == vm::ActiveOverlay::CommandPalette) {
        if (vk == VK_DOWN && !vm_.palette_results().empty()) {
            vm_.set_palette_selected((vm_.palette_selected() + 1) % vm_.palette_results().size());
            return;
        }
        if (vk == VK_UP && !vm_.palette_results().empty()) {
            const size_t n = vm_.palette_results().size();
            vm_.set_palette_selected((vm_.palette_selected() + n - 1) % n);
            return;
        }
        if (vk == VK_RETURN && vm_.palette_selected() < vm_.palette_results().size()) {
            vm_.execute_command_by_id(vm_.palette_results()[vm_.palette_selected()].item.id);
            return;
        }
        if (vk == VK_BACK && !vm_.palette_query().empty()) {
            utf8_pop_back(vm_.palette_query());
            vm_.update_palette_results();
            return;
        }
        return;
    }

    if (vm_.active_overlay() == vm::ActiveOverlay::CustomSidebarGroups) {
        if (vk == VK_ESCAPE) {
            if (!vm_.custom_group_edit_id().empty()) vm_.custom_group_end_edit(false);
            else vm_.set_overlay(vm::ActiveOverlay::None);
            return;
        }
        if (vk == VK_RETURN) { vm_.custom_group_end_edit(true); return; }
        if (vk == VK_BACK) {
            if (!vm_.custom_group_edit_id().empty()) {
                auto& buf = vm_.custom_group_edit_buffer();
                if (!buf.empty()) utf8_pop_back(buf);
            }
            return;
        }
        return;
    }

    if (vm_.active_overlay() == vm::ActiveOverlay::ThemeEditor) {
        auto& te = vm_.theme_editor_ui();
        if (vk == VK_ESCAPE) {
            if (te.name_editing || te.seed_editing || te.focused_token >= 0 || te.editing_field >= 0) {
                te.name_editing = false; te.seed_editing = false; te.focused_token = -1; te.editing_field = -1;
                return;
            }
            vm_.set_overlay(vm::ActiveOverlay::None);
            return;
        }
        if (vk == VK_BACK) {
            if (te.name_editing && !te.name_buffer.empty()) utf8_pop_back(te.name_buffer);
            else if (te.seed_editing && !te.seed_buffer.empty()) utf8_pop_back(te.seed_buffer);
            else if (te.editing_field == 0 && !te.token_hex_buffer.empty()) utf8_pop_back(te.token_hex_buffer);
            else if (te.editing_field >= 1 && te.editing_field <= 3 && !te.rgb_buffer.empty()) utf8_pop_back(te.rgb_buffer);
            else if (te.focused_token >= 0 && !te.token_hex_buffer.empty()) utf8_pop_back(te.token_hex_buffer);
            return;
        }
        if (vk == VK_RETURN) {
            if (te.name_editing) { te.name_editing = false; }
            else if (te.seed_editing) { vm_.theme_editor_derive_simple(); }
            else if (te.editing_field == 0) { vm_.theme_editor_apply_token_hex(); rebuild_text_formats(); }
            else if (te.editing_field >= 1 && te.editing_field <= 3) { vm_.theme_editor_apply_rgb_field(); rebuild_text_formats(); }
            else if (te.focused_token >= 0) { vm_.theme_editor_apply_token_hex(); rebuild_text_formats(); }
            else if (te.adaptive) { vm_.theme_editor_adaptive_save(); }
            return;
        }
        if (vk == VK_TAB && (te.focused_token >= 0 || te.adaptive || te.editing_field >= 0)) {
            if (te.editing_field == 0) {
                te.editing_field = 1;
                te.rgb_buffer = vm_.theme_editor_channel(0);
            } else if (te.editing_field >= 1 && te.editing_field <= 2) {
                ++te.editing_field;
                te.rgb_buffer = vm_.theme_editor_channel(te.editing_field - 1);
            } else if (te.editing_field == 3) {
                te.editing_field = 0;
                if (te.adaptive) te.token_hex_buffer = te.adaptive_seed_buffer;
            } else {
                // no field focused yet — start with hex
                te.editing_field = 0;
                if (te.adaptive) te.token_hex_buffer = te.adaptive_seed_buffer;
            }
            return;
        }
        return;
    }

    if (vm_.address_edit_mode()) {
        if (vk == VK_RETURN) vm_.navigate_to(vm_.address_buffer(), true);
        else if (vk == VK_BACK && !vm_.address_buffer().empty()) {
            utf8_pop_back(vm_.address_buffer());
            vm_.update_autocomplete();
        } else if (vk == VK_TAB && !vm_.autocomplete_items().empty()) {
            vm_.address_buffer() = vm_.autocomplete_items().front();
        }
        return;
    }

    if (search_focused_) {
        if (vk == VK_RETURN) { vm_.run_search(search_input_); search_focused_ = false; search_backspace_latch_ = false; }
        else if (vk == VK_BACK) { if (!search_input_.empty()) { utf8_pop_back(search_input_); vm_.run_search(search_input_); } search_backspace_latch_ = true; }
        return; // swallowed like before — the box keeps keyboard focus
    }

    // §17 (v0.0.6): Quick View text selection (Ctrl+C copy) — the preview pane owns the keyboard only for this chord.
    if (ctrl && (vk == 'C' || vk == 'c')) {
        const std::string sel = vm_.preview_text_selected_text();   // non-empty only when a preview text selection exists
        if (!sel.empty()) { shell::Win32ShellFileOperation::clipboard_set_text(hwnd_, sel); return; }
    }

    if (vm_.focused_pane().is_renaming) {
        const bool ctrl_r = ctrl;
        if (vk == VK_RETURN) { vm_.commit_inline_rename(); return; }
        if (vk == VK_ESCAPE) { vm_.cancel_inline_rename(); return; }
        if (vk == VK_BACK)   { if (ctrl_r) { /* Ctrl+Backspace: delete to start of word */ vm_.rename_home_end(true, false); vm_.rename_delete_forward(); } else vm_.rename_backspace(); return; }
        if (vk == VK_DELETE) { vm_.rename_delete_forward(); return; }
        if (vk == VK_LEFT)   { vm_.rename_move_cursor(true, shift); return; }
        if (vk == VK_RIGHT)  { vm_.rename_move_cursor(false, shift); return; }
        if (vk == VK_HOME)   { vm_.rename_home_end(true, shift); return; }
        if (vk == VK_END)    { vm_.rename_home_end(false, shift); return; }
        if (ctrl_r && (vk == 'A' || vk == 'a')) { vm_.rename_select_all(); return; }
        if (ctrl_r && (vk == 'C' || vk == 'c')) {
            const std::string sel = vm_.rename_selected_text();
            if (!sel.empty()) shell::Win32ShellFileOperation::clipboard_set_text(hwnd_, sel);
            return;
        }
        if (ctrl_r && (vk == 'X' || vk == 'x')) {
            const std::string sel = vm_.rename_selected_text();
            if (!sel.empty()) { shell::Win32ShellFileOperation::clipboard_set_text(hwnd_, sel); vm_.rename_delete_selection(); }
            return;
        }
        if (ctrl_r && (vk == 'V' || vk == 'v')) {
            std::string text;
            if (shell::Win32ShellFileOperation::clipboard_get_text(hwnd_, text)) vm_.rename_text_input(text);
            return;
        }
        return; // every other chord is inert while renaming (no more leaked shortcuts)
    }

    if (vk == VK_BACK && (vm_.focused_pane().type_to_search_active || search_backspace_latch_)) {
        if (vm_.focused_pane().type_to_search_active) {
            vm_.backspace_type_to_search();
            search_input_ = vm_.focused_pane().search_query_text;   // mirror into the box (same look as focused search)
            search_focused_ = true;                                 // keep the caret in the box — focus ring moves, the mouse does not
            return;
        }
        if (!search_input_.empty()) { utf8_pop_back(search_input_); vm_.run_search(search_input_); }
        search_focused_ = true; // stay in search context; swallow — never ascend folders
        return;
    }
    // Type-to-search / an active folder filter are typing contexts for Space: the keystroke must
    // reach WM_CHAR (which appends to the filter query), never a shortcut or keybinding.
    if (vk == VK_SPACE && !ctrl && !alt
        && (vm_.focused_pane().type_to_search_active || !vm_.focused_pane().search_query_text.empty())) {
        return;
    }

    // Rebindable chords from keybindings.json take precedence over the built-in shortcuts below.
    // Everything above already returned for modals/text fields, so typed characters are never stolen.
    {
        const std::string chord = build_chord(vk, ctrl, shift, alt);
        if (!chord.empty()) {
            const std::string chord_lc = core::UnicodeText::fold_case(chord);
            for (const auto& kb : vm_.env().keybindings()) {
                if (core::UnicodeText::fold_case(kb.chord) == chord_lc && !kb.command_id.empty()) {
                    vm_.execute_command_by_id(kb.command_id);
                    return;
                }
            }
        }
    }

    if (ctrl && vk >= '1' && vk <= '9') { vm_.select_tab(static_cast<size_t>(vk - '1')); return; } // §11: Ctrl+1..9 jump to tab N
    if (ctrl && vk == VK_TAB)        { vm_.cycle_tab(!shift); return; }
    if (ctrl && alt && vk == 'T')    { vm_.duplicate_tab(vm_.active_tab_index()); return; } // §20: duplicate current tab into a new tab
    if (ctrl && vk == 'R')           { vm_.refresh_current(); return; } // §21: Ctrl+R refresh
    if (ctrl && vk == 'L')           { vm_.set_address_edit_mode(true); return; }
    if (ctrl && vk == 'F')           { search_focused_ = true; return; }
    if (ctrl && vk == 'N' && shift)  { vm_.cmd_new_folder(); return; }
    if (ctrl && vk == 'N' && !shift) { vm_.execute_command_by_id("win:new_window"); return; }
    if (ctrl && vk == 'A')           { vm_.select_all(); return; }
    if (ctrl && vk == 'C' && shift)  { vm_.cmd_copy_path(false, false); return; }
    if (ctrl && vk == 'C')           { vm_.cmd_copy_selection(false); return; }
    if (ctrl && vk == 'X')           { vm_.cmd_copy_selection(true); return; }
    if (ctrl && vk == 'V')           { vm_.cmd_paste(); return; }
    if (ctrl && vk == 'Z')           { vm_.cmd_undo(); return; }
    if (ctrl && vk == 'Y')           { vm_.cmd_redo(); return; }

    if (vk == VK_F10 && shift) {
        // §21: Shift+F10 (menu key) opens the context menu for the keyboard-focused item
        const auto& pane2 = vm_.focused_pane();
        if (pane2.is_home() || (pane2.items.empty() && pane2.all_items.empty())) return;
        auto& pane3 = vm_.focused_pane();
        if (pane3.items.empty()) return;
        // Approximate the row's screen position: body starts below tabs+toolbar; rows are row_height apart.
        const float row_h = ui_theme().metrics.row_height * density_scale();
        const float body_top = ui_theme().metrics.titlebar_height + 44.0f * density_scale();
        const bool sidebar_left = vm_.env().settings().sidebar_position != "right";
        const float sidebar_w = (vm_.env().settings().show_sidebar && sidebar_left) ? static_cast<float>(vm_.env().settings().sidebar_width_px) : 0.0f;
        const float y = body_top + pane3.focused_index * row_h - pane3.scroll_y + row_h;
        const float x = sidebar_w + 40.0f;
        vm_.set_right_pane_focused(false);
        if (pane3.selected_indices.empty()) vm_.select_single(pane3.focused_index, false, false);
        vm_.open_context_menu_at(static_cast<int>(x), static_cast<int>(y), false);
        return;
    }
    if (vk == VK_F2)     { vm_.begin_inline_rename(); return; }
    if (vk == VK_F4)     { vm_.set_address_edit_mode(!vm_.address_edit_mode()); return; }
    if (vk == VK_F5)     { vm_.refresh_current(); return; }
    if (vk == VK_DELETE) { vm_.cmd_delete_selection(shift); return; }

    if (alt && vk == VK_RETURN) { vm_.cmd_open_properties(); return; }
    if (alt && vk == VK_UP)     { vm_.go_up(); return; }
    if (alt && vk == VK_LEFT)   { vm_.go_back(); return; }
    if (alt && vk == VK_RIGHT)  { vm_.go_forward(); return; }
    if (alt && vk == VK_HOME)   { vm_.go_home(); return; }
    if (alt && vk == 'P')       { vm_.toggle_right_panel(); return; }
    if (ctrl && vk == 'H')      { vm_.execute_command_by_id("view:hidden"); return; }
    if (vk == VK_BACK)          { vm_.go_up(); return; } // (type-to-search backspace handled above)

    auto& pane = vm_.focused_pane();
    if (vk == VK_RETURN && !pane.selected_indices.empty()) {
        search_backspace_latch_ = false;
        vm_.activate_item(pane.focused_index, ctrl);
        return;
    }
    if (vk == VK_DOWN && !pane.items.empty()) {
        const size_t next = std::min(pane.items.size() - 1, pane.focused_index + 1);
        vm_.select_single(next, shift, false);
    } else if (vk == VK_UP && !pane.items.empty()) {
        const size_t prev = pane.focused_index > 0 ? (pane.focused_index - 1) : 0;
        vm_.select_single(prev, shift, false);
    }
}

void MainWindow::on_char_input(wchar_t ch) {
    if (ch < 32) return;
    const std::string utf8 = win::wide_to_utf8(std::wstring_view(&ch, 1));

    if (vm_.active_overlay() == vm::ActiveOverlay::SettingsWindow && vm_.settings_ui().editing_text_setting) {
        vm_.settings_ui().editing_buffer += utf8;
    } else if (vm_.active_overlay() == vm::ActiveOverlay::SettingsWindow && vm_.settings_ui().search_focused) {
        vm_.settings_ui().search_query += utf8;
    } else if (vm_.active_overlay() == vm::ActiveOverlay::CustomSidebarGroups) {
        if (!vm_.custom_group_edit_id().empty()) vm_.custom_group_edit_buffer() += utf8;
    } else if (vm_.active_overlay() == vm::ActiveOverlay::ThemeEditor) {
        auto& te = vm_.theme_editor_ui();
        if (te.name_editing) te.name_buffer += utf8;
        else if (te.seed_editing) te.seed_buffer += utf8;
        else if (te.editing_field == 0) te.token_hex_buffer += utf8;
        else if (te.editing_field >= 1 && te.editing_field <= 3) te.rgb_buffer += utf8;
        else if (te.focused_token >= 0) te.token_hex_buffer += utf8;
    } else if (vm_.active_overlay() == vm::ActiveOverlay::MultiRenameDialog) {
        auto& mr = vm_.multi_rename();
        if (mr.active_field == 0) mr.spec.find_pattern += utf8;
        else                      mr.spec.replace_template += utf8;
        vm_.rebuild_multi_rename_plan();
    } else if (vm_.active_overlay() == vm::ActiveOverlay::CommandPalette) {
        vm_.palette_query() += utf8;
        vm_.update_palette_results();
    } else if (vm_.address_edit_mode()) {
        vm_.address_buffer() += utf8;
        vm_.update_autocomplete();
    } else if (search_focused_) {
        search_input_ += utf8;
        search_backspace_latch_ = true;
        vm_.run_search(search_input_); // §10: live results as you type, no Enter required
    } else if (vm_.focused_pane().is_renaming) {
        vm_.rename_text_input(utf8);
    } else if (vm_.active_overlay() == vm::ActiveOverlay::None && !vm_.is_context_menu_open()
               && !vm_.is_customize_mode() && !vm_.focused_pane().is_home()) {
        // §1 type-to-search: typing in the file list filters it instantly (like Explorer's incremental search).
        // §5 (v0.0.6): keep the toolbar search box in sync — same look (accent ring + caret), focus moves there, the mouse stays put.
        vm_.append_type_to_search_utf8(utf8);
        search_input_ = vm_.focused_pane().search_query_text;
        search_backspace_latch_ = true;
        search_focused_ = true;
        return;
    }
}

#endif

} // namespace expstrap::views
