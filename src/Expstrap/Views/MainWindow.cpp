#include "MainWindow.hpp"
#include "../Shell/WinUtils.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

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
constexpr int  HOTKEY_GLOBAL_SUMMON   = 0xE570;

D2D1_COLOR_F to_d2d(const core::RgbaColor& c) noexcept {
    return D2D1::ColorF(c.rf(), c.gf(), c.bf(), c.af());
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
        D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

} // namespace
#endif

MainWindow::MainWindow(vm::MainViewModel& view_model) : vm_(view_model) {}

MainWindow::~MainWindow() {
#if defined(_WIN32)
    discard_device_resources();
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
    wc.hIcon         = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"ExpstrapMainWindowClass";
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        wc.lpszClassName,
        L"expstrap",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1280, 780,
        nullptr, nullptr, wc.hInstance, this);
    if (!hwnd_) return false;

    vm_.set_window_handle(hwnd_, [this]() {
        if (hwnd_) PostMessageW(hwnd_, WM_EXPSTRAP_FS_CHANGED, 0, 0);
    });

    if (vm_.env().settings().always_on_top) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    }
    if (vm_.env().settings().enable_global_hotkey) {
        RegisterHotKey(hwnd_, HOTKEY_GLOBAL_SUMMON, MOD_WIN | MOD_SHIFT | MOD_NOREPEAT, 'E');
    }

    apply_dwm_frame_theme();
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
    if (self) return self->handle_message(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void MainWindow::apply_dwm_frame_theme() {
    if (!hwnd_) return;
    const BOOL dark = vm_.env().active_theme().is_dark ? TRUE : FALSE;
    // DWMWA_USE_IMMERSIVE_DARK_MODE = 20
    DwmSetWindowAttribute(hwnd_, 20, &dark, sizeof(dark));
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
    // Force 96-DPI logical coordinates matching mouse client pixels cleanly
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
    const auto& th = vm_.env().active_theme();
    const std::string key = th.font_family + "|" + th.mono_font + "|" + std::to_string(static_cast<int>(th.metrics.font_size * 10));
    if (key == cached_font_key_ && fmt_body_) return;
    cached_font_key_ = key;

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

    make_fmt(wfont, th.metrics.font_size, DWRITE_FONT_WEIGHT_NORMAL, &fmt_body_);
    make_fmt(wfont, th.metrics.font_size, DWRITE_FONT_WEIGHT_SEMI_BOLD, &fmt_bold_);
    make_fmt(wfont, th.metrics.font_size - 1.5f, DWRITE_FONT_WEIGHT_NORMAL, &fmt_small_);
    make_fmt(wfont, th.metrics.font_size + 5.0f, DWRITE_FONT_WEIGHT_BOLD, &fmt_title_);
    make_fmt(wmono, th.metrics.mono_font_size, DWRITE_FONT_WEIGHT_NORMAL, &fmt_mono_, true);
    apply_dwm_frame_theme();
}

LRESULT MainWindow::handle_message(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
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
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const short delta = GET_WHEEL_DELTA_WPARAM(wp);
            auto& pane = vm_.focused_pane();
            pane.scroll_y = std::max(0.0f, pane.scroll_y - static_cast<float>(delta) * 0.6f);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            SetFocus(hwnd_);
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
            vm_.refresh_current();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case WM_HOTKEY: {
            if (wp == HOTKEY_GLOBAL_SUMMON) {
                ShowWindow(hwnd_, SW_RESTORE);
                SetForegroundWindow(hwnd_);
            }
            return 0;
        }
        case WM_DESTROY: {
            UnregisterHotKey(hwnd_, HOTKEY_GLOBAL_SUMMON);
            vm_.persist_session();
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

void MainWindow::render_frame() {
    if (!ensure_device_resources()) return;
    hit_zones_.clear();

    const auto& th = vm_.env().active_theme();
    const D2D1_SIZE_F sz = rt_->GetSize();

    rt_->BeginDraw();
    rt_->Clear(to_d2d(th.colors.background));

    constexpr float kTabBarH    = 36.0f;
    constexpr float kToolbarH   = 44.0f;
    constexpr float kStatusBarH = 26.0f;

    render_tab_bar(sz.width, 0.0f, kTabBarH);
    render_nav_toolbar(sz.width, kTabBarH, kToolbarH);

    const float body_y = kTabBarH + kToolbarH;
    const float body_h = std::max(0.0f, sz.height - body_y - kStatusBarH);

    float content_x = 0.0f;
    float content_w = sz.width;

    if (vm_.env().settings().show_sidebar) {
        const float sb_w = th.metrics.sidebar_width;
        render_sidebar(0.0f, body_y, sb_w, body_h);
        content_x += sb_w;
        content_w = std::max(0.0f, content_w - sb_w);
    }

    if (vm_.env().settings().show_preview_pane && !vm_.active_tab().is_home()) {
        const float pv_w = th.metrics.preview_width;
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

    render_status_bar(sz.width, sz.height - kStatusBarH, kStatusBarH);

    // Optional CRT / Cyberpunk scanline post-effect
    if (th.effects.scanlines) {
        ID2D1SolidColorBrush* br = nullptr;
        rt_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.16f), &br);
        if (br) {
            for (float sy = 0.0f; sy < sz.height; sy += 3.0f) {
                rt_->DrawLine({0.0f, sy}, {sz.width, sy}, br, 1.0f);
            }
            br->Release();
        }
    }

    if (vm_.is_context_menu_open()) {
        render_context_menu(sz.width, sz.height);
    }
    if (vm_.active_overlay() != vm::ActiveOverlay::None) {
        render_active_overlay(sz.width, sz.height);
    }

    if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) {
        discard_device_resources();
    }
}

void MainWindow::render_tab_bar(float width, float y, float h) {
    const auto& th = vm_.env().active_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.tab_inactive), &br);
    if (!br) return;

    rt_->FillRectangle({0, y, width, y + h}, br);

    float tx = 10.0f;
    if (th.effects.traffic_lights) {
        // macOS-like decorative traffic light dots
        const core::RgbaColor dots[3] = {{255, 95, 86, 255}, {255, 189, 46, 255}, {39, 201, 63, 255}};
        for (int i = 0; i < 3; ++i) {
            br->SetColor(to_d2d(dots[i]));
            rt_->FillEllipse(D2D1::Ellipse({tx + 8.0f + i * 18.0f, y + h * 0.5f}, 5.5f, 5.5f), br);
        }
        tx += 62.0f;
    }

    const auto& tabs = vm_.tabs();
    for (size_t i = 0; i < tabs.size(); ++i) {
        const float tw = 178.0f;
        const bool is_act = (i == vm_.active_tab_index());
        const D2D1_RECT_F trect{tx, y + 4.0f, tx + tw, y + h};
        draw_rect_themed(
            rt_, br, th, trect, th.metrics.corner_radius,
            is_act ? th.colors.tab_active : th.colors.tab_inactive,
            is_act ? &th.colors.border : nullptr);

        if (is_act) {
            br->SetColor(to_d2d(th.colors.accent));
            rt_->FillRectangle({tx + 8.0f, y + 4.0f, tx + tw - 8.0f, y + 6.5f}, br);
        }

        draw_utf8_text(rt_, is_act ? fmt_bold_ : fmt_body_, br,
                       is_act ? th.colors.text_primary : th.colors.text_secondary,
                       tabs[i].title, {tx + 12.0f, y + 4.0f, tx + tw - 28.0f, y + h});

        // Close button '×'
        const D2D1_RECT_F crect{tx + tw - 24.0f, y + 8.0f, tx + tw - 6.0f, y + h - 4.0f};
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_muted, "×", crect);

        hit_zones_.push_back({HitZone::Kind::TabClose, crect.left, crect.top, 18.0f, h - 12.0f, i, {}, false});
        hit_zones_.push_back({HitZone::Kind::TabSelect, trect.left, trect.top, tw - 26.0f, h - 4.0f, i, {}, false});
        tx += tw + 4.0f;
    }

    // '+' New Tab button
    const D2D1_RECT_F plus_r{tx + 2.0f, y + 6.0f, tx + 30.0f, y + h - 4.0f};
    draw_rect_themed(rt_, br, th, plus_r, th.metrics.button_radius, th.colors.surface, &th.colors.border);
    draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, " +", plus_r);
    hit_zones_.push_back({HitZone::Kind::NewTabBtn, plus_r.left, plus_r.top, 28.0f, h - 10.0f, 0, {}, false});

    br->Release();
}

void MainWindow::render_nav_toolbar(float width, float y, float h) {
    const auto& th = vm_.env().active_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.toolbar), &br);
    if (!br) return;

    rt_->FillRectangle({0, y, width, y + h}, br);
    br->SetColor(to_d2d(th.colors.border));
    rt_->DrawLine({0, y + h - 1}, {width, y + h - 1}, br, 1.0f);

    struct BtnSpec { const char* glyph; HitZone::Kind kind; };
    const BtnSpec nav_btns[] = {
        {"←", HitZone::Kind::NavBack},
        {"→", HitZone::Kind::NavForward},
        {"↑", HitZone::Kind::NavUp},
        {"↻", HitZone::Kind::NavRefresh},
        {"⌂", HitZone::Kind::NavHome},
    };

    float x = 8.0f;
    for (const auto& nb : nav_btns) {
        const D2D1_RECT_F r{x, y + 6.0f, x + 32.0f, y + h - 6.0f};
        const bool hov = (mouse_x_ >= r.left && mouse_x_ <= r.right && mouse_y_ >= r.top && mouse_y_ <= r.bottom);
        draw_rect_themed(rt_, br, th, r, th.metrics.button_radius,
                         hov ? th.colors.surface_alt : th.colors.surface, &th.colors.border);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, nb.glyph, {r.left + 9.0f, r.top, r.right, r.bottom});
        hit_zones_.push_back({nb.kind, r.left, r.top, 32.0f, h - 12.0f, 0, {}, false});
        x += 36.0f;
    }

    // Right-side utility buttons: View, Dual-Pane, Theme, Search
    const float search_w = 210.0f;
    const float right_btns_w = 230.0f;
    const float addr_w = std::max(140.0f, width - x - search_w - right_btns_w - 20.0f);

    // Hybrid Breadcrumb / Editable Address Bar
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
            const float seg_w = std::min(160.0f, static_cast<float>(crumbs[i].label.size()) * 7.8f + 16.0f);
            if (cx + seg_w > addr_r.right - 12.0f) break;
            const D2D1_RECT_F cr{cx, addr_r.top + 3.0f, cx + seg_w, addr_r.bottom - 3.0f};
            const bool chov = (mouse_x_ >= cr.left && mouse_x_ <= cr.right && mouse_y_ >= cr.top && mouse_y_ <= cr.bottom);
            if (chov) draw_rect_themed(rt_, br, th, cr, 4.0f, th.colors.hover_bg);
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, crumbs[i].label,
                           {cr.left + 6.0f, cr.top, cr.right, cr.bottom});
            hit_zones_.push_back({HitZone::Kind::BreadcrumbSegment, cr.left, cr.top, seg_w, cr.bottom - cr.top, i, crumbs[i].full_path, false});
            cx += seg_w;
            if (i + 1 < crumbs.size()) {
                draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "›", {cx, addr_r.top, cx + 12.0f, addr_r.bottom});
                cx += 12.0f;
            }
        }
        // Clicking empty tail of address bar switches to editable mode (same as F4 / Ctrl+L)
        hit_zones_.push_back({HitZone::Kind::AddressBarField, cx, addr_r.top, std::max(12.0f, addr_r.right - cx), addr_r.bottom - addr_r.top, 0, {}, false});
    }

    // Search input box
    const float sx = addr_r.right + 8.0f;
    const D2D1_RECT_F sr{sx, y + 6.0f, sx + search_w, y + h - 6.0f};
    draw_rect_themed(rt_, br, th, sr, th.metrics.button_radius, th.colors.background,
                     search_focused_ ? &th.colors.accent : &th.colors.border);
    const std::string disp_search = search_focused_
        ? ("⌕ " + search_input_ + "|")
        : (search_input_.empty() ? "⌕ Search (*.png size:>1mb)" : ("⌕ " + search_input_));
    draw_utf8_text(rt_, fmt_small_, br,
                   search_input_.empty() && !search_focused_ ? th.colors.text_muted : th.colors.text_primary,
                   disp_search, {sr.left + 8.0f, sr.top, sr.right - 6.0f, sr.bottom});
    hit_zones_.push_back({HitZone::Kind::SearchField, sr.left, sr.top, search_w, sr.bottom - sr.top, 0, {}, false});

    // View mode, Dual-Pane (F3), and Theme buttons
    float ux = sr.right + 8.0f;
    auto draw_pill = [&](const char* txt, float w, HitZone::Kind kind) {
        const D2D1_RECT_F r{ux, y + 6.0f, ux + w, y + h - 6.0f};
        draw_rect_themed(rt_, br, th, r, th.metrics.button_radius, th.colors.surface, &th.colors.border);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, txt, {r.left + 8.0f, r.top, r.right - 4.0f, r.bottom});
        hit_zones_.push_back({kind, r.left, r.top, w, r.bottom - r.top, 0, {}, false});
        ux += w + 6.0f;
    };
    draw_pill("View", 54.0f, HitZone::Kind::ViewModeCycle);
    draw_pill(vm_.is_dual_pane() ? "Dual ✓" : "Dual", 64.0f, HitZone::Kind::DualPaneButton);
    draw_pill("Themes", 72.0f, HitZone::Kind::ThemeButton);

    br->Release();
}

void MainWindow::render_sidebar(float x, float y, float w, float h) {
    const auto& th = vm_.env().active_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.sidebar), &br);
    if (!br) return;

    rt_->FillRectangle({x, y, x + w, y + h}, br);
    br->SetColor(to_d2d(th.colors.border));
    rt_->DrawLine({x + w - 1, y}, {x + w - 1, y + h}, br, 1.0f);

    float cy = y + 10.0f;
    const auto& groups = vm_.sidebar_groups();
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const auto& grp = groups[gi];
        if (cy + 24.0f > y + h) break;

        const std::string hdr = (grp.collapsed ? "▸ " : "▾ ") + grp.title;
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_muted, hdr, {x + 12.0f, cy, x + w - 8.0f, cy + 22.0f});
        hit_zones_.push_back({HitZone::Kind::SidebarGroupToggle, x, cy, w, 22.0f, gi, {}, false});
        cy += 24.0f;

        if (grp.collapsed) continue;
        for (const auto& node : grp.nodes) {
            const float row_h = (node.used_ratio >= 0.0) ? 42.0f : 28.0f;
            if (cy + row_h > y + h) break;

            const bool active = (vm_.focused_pane().current_path == node.target_path);
            const D2D1_RECT_F nr{x + 6.0f, cy, x + w - 8.0f, cy + row_h - 2.0f};
            if (active) {
                draw_rect_themed(rt_, br, th, nr, th.metrics.button_radius, th.colors.selection_bg, &th.colors.accent);
            } else if (mouse_x_ >= nr.left && mouse_x_ <= nr.right && mouse_y_ >= nr.top && mouse_y_ <= nr.bottom) {
                draw_rect_themed(rt_, br, th, nr, th.metrics.button_radius, th.colors.hover_bg);
            }

            draw_utf8_text(rt_, active ? fmt_bold_ : fmt_body_, br, th.colors.text_primary,
                           node.label, {nr.left + 10.0f, nr.top + 2.0f, nr.right - 8.0f, nr.top + 24.0f});

            if (node.used_ratio >= 0.0) {
                // Drive free-space bar
                const D2D1_RECT_F track{nr.left + 10.0f, nr.top + 26.0f, nr.right - 10.0f, nr.top + 32.0f};
                draw_rect_themed(rt_, br, th, track, 3.0f, th.colors.surface_alt);
                const float fill_w = (track.right - track.left) * static_cast<float>(std::clamp(node.used_ratio, 0.0, 1.0));
                const core::RgbaColor bar_col = (node.used_ratio > 0.9) ? th.colors.danger : th.colors.accent;
                draw_rect_themed(rt_, br, th, {track.left, track.top, track.left + fill_w, track.bottom}, 3.0f, bar_col);
            }

            hit_zones_.push_back({HitZone::Kind::SidebarNode, nr.left, nr.top, nr.right - nr.left, row_h, 0, node.target_path, false});
            cy += row_h;
        }
        cy += 8.0f;
    }

    br->Release();
}

void MainWindow::render_home_view(float x, float y, float w, float h) {
    const auto& th = vm_.env().active_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.background), &br);
    if (!br) return;

    rt_->PushAxisAlignedClip({x, y, x + w, y + h}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float cy = y + 20.0f;
    draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, "Home", {x + 24.0f, cy, x + 360.0f, cy + 32.0f});

    // "Open Folder..." action button
    const D2D1_RECT_F open_btn{x + w - 164.0f, cy + 2.0f, x + w - 24.0f, cy + 32.0f};
    draw_rect_themed(rt_, br, th, open_btn, th.metrics.button_radius, th.colors.accent);
    draw_utf8_text(rt_, fmt_bold_, br, {255, 255, 255, 255}, "Open Folder...", {open_btn.left + 18.0f, open_btn.top, open_btn.right, open_btn.bottom});
    hit_zones_.push_back({HitZone::Kind::HomeOpenFolderBtn, open_btn.left, open_btn.top, 140.0f, 30.0f, 0, {}, false});
    cy += 44.0f;

    // Quick Access Grid
    draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_secondary, "Quick Access", {x + 24.0f, cy, x + w, cy + 24.0f});
    cy += 28.0f;

    float cx = x + 24.0f;
    for (const auto& q : vm_.quick_links()) {
        if (q.target_path == "shell:Home") continue;
        const float cw = 152.0f, ch = 54.0f;
        if (cx + cw > x + w - 20.0f) {
            cx = x + 24.0f;
            cy += ch + 10.0f;
        }
        const D2D1_RECT_F card{cx, cy, cx + cw, cy + ch};
        draw_rect_themed(rt_, br, th, card, th.metrics.corner_radius, th.colors.surface, &th.colors.border);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, q.label, {card.left + 14.0f, card.top + 8.0f, card.right - 8.0f, card.top + 30.0f});
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, "Quick Link", {card.left + 14.0f, card.top + 28.0f, card.right - 8.0f, card.bottom - 4.0f});
        hit_zones_.push_back({HitZone::Kind::HomeCard, card.left, card.top, cw, ch, 0, q.target_path, false});
        cx += cw + 12.0f;
    }
    cy += 72.0f;

    // Drives & Storage section
    draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_secondary, "Devices and Drives", {x + 24.0f, cy, x + w, cy + 24.0f});
    cy += 28.0f;
    cx = x + 24.0f;
    for (const auto& d : vm_.drives()) {
        const float cw = 235.0f, ch = 68.0f;
        if (cx + cw > x + w - 20.0f) {
            cx = x + 24.0f;
            cy += ch + 10.0f;
        }
        const D2D1_RECT_F card{cx, cy, cx + cw, cy + ch};
        draw_rect_themed(rt_, br, th, card, th.metrics.corner_radius, th.colors.surface, &th.colors.border);
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, d.label, {card.left + 14.0f, card.top + 6.0f, card.right - 10.0f, card.top + 26.0f});

        const D2D1_RECT_F bar{card.left + 14.0f, card.top + 32.0f, card.right - 14.0f, card.top + 40.0f};
        draw_rect_themed(rt_, br, th, bar, 4.0f, th.colors.surface_alt);
        const float fw = (bar.right - bar.left) * static_cast<float>(std::clamp(d.used_ratio(), 0.0, 1.0));
        draw_rect_themed(rt_, br, th, {bar.left, bar.top, bar.left + fw, bar.bottom}, 4.0f, th.colors.accent);

        const std::string sub = core::FileEntry::format_bytes(d.free_bytes) + " free of " + core::FileEntry::format_bytes(d.total_bytes);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, sub, {card.left + 14.0f, card.top + 43.0f, card.right - 10.0f, card.bottom - 4.0f});
        hit_zones_.push_back({HitZone::Kind::HomeCard, card.left, card.top, cw, ch, 0, d.root_path, false});
        cx += cw + 12.0f;
    }
    cy += 84.0f;

    // Recent Folders
    if (!vm_.env().settings().recent_folders.empty()) {
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_secondary, "Recent Folders", {x + 24.0f, cy, x + w, cy + 24.0f});
        cy += 26.0f;
        for (size_t i = 0; i < std::min<size_t>(6, vm_.env().settings().recent_folders.size()); ++i) {
            if (cy + 28.0f > y + h) break;
            const auto& rf = vm_.env().settings().recent_folders[i];
            const D2D1_RECT_F rr{x + 24.0f, cy, x + w - 24.0f, cy + 26.0f};
            draw_rect_themed(rt_, br, th, rr, 4.0f, th.colors.surface);
            draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, rf, {rr.left + 12.0f, rr.top, rr.right - 12.0f, rr.bottom});
            hit_zones_.push_back({HitZone::Kind::HomeCard, rr.left, rr.top, rr.right - rr.left, 26.0f, i, rf, false});
            cy += 30.0f;
        }
    }

    rt_->PopAxisAlignedClip();
    br->Release();
}

void MainWindow::render_pane(vm::TabState& pane, bool is_right_pane, float x, float y, float w, float h) {
    const auto& th = vm_.env().active_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.background), &br);
    if (!br) return;

    rt_->PushAxisAlignedClip({x, y, x + w, y + h}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float list_y = y;
    float list_h = h;

    // Column Header in Details mode
    if (pane.view_mode == core::ViewMode::Details) {
        const float hdr_h = 28.0f;
        draw_rect_themed(rt_, br, th, {x, y, x + w, y + hdr_h}, 0.0f, th.colors.surface, &th.colors.border);
        float col_x = x + 12.0f;
        for (size_t ci = 0; ci < pane.columns.size(); ++ci) {
            const auto& col = pane.columns[ci];
            if (!col.visible) continue;
            std::string title = col.title;
            if (pane.sort_spec.column_id == col.id) {
                title += pane.sort_spec.ascending ? " ▲" : " ▼";
            }
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_secondary, title,
                           {col_x, y, col_x + col.width - 6.0f, y + hdr_h});
            hit_zones_.push_back({HitZone::Kind::ColumnHeader, col_x, y, static_cast<float>(col.width), hdr_h, ci, col.id, is_right_pane});
            col_x += col.width;
        }
        list_y += hdr_h;
        list_h = std::max(0.0f, list_h - hdr_h);
    }

    // Virtualized File Slice (handles 10,000+ items in <1 ms paint time)
    const bool is_grid = (pane.view_mode == core::ViewMode::Grid || pane.view_mode == core::ViewMode::Tiles);
    const float cell_w = (pane.view_mode == core::ViewMode::Grid) ? 132.0f : 230.0f;
    const size_t cols_per_row = is_grid ? std::max<size_t>(1, static_cast<size_t>(std::floor((w - 16.0f) / cell_w))) : 1;
    const float row_h = is_grid ? 96.0f : th.metrics.row_height;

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
        const bool hovered  = (mouse_x_ >= rrect.left && mouse_x_ <= rrect.right && mouse_y_ >= rrect.top && mouse_y_ <= rrect.bottom);

        if (selected) {
            draw_rect_themed(rt_, br, th, rrect, th.metrics.button_radius, th.colors.selection_bg, &th.colors.accent);
        } else if (hovered) {
            draw_rect_themed(rt_, br, th, rrect, th.metrics.button_radius, th.colors.hover_bg);
        }

        const std::string icon_prefix = entry.is_directory ? "📁 " : "📄 ";
        if (is_grid) {
            draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary,
                           icon_prefix + entry.name,
                           {rrect.left + 8.0f, rrect.top + 8.0f, rrect.right - 8.0f, rrect.top + 42.0f});
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted,
                           entry.is_directory ? "Folder" : entry.formatted_size(),
                           {rrect.left + 8.0f, rrect.top + 46.0f, rrect.right - 8.0f, rrect.bottom - 6.0f});
        } else {
            float col_x = x + 12.0f;
            for (const auto& col : pane.columns) {
                if (!col.visible) continue;
                std::string cell;
                if (col.id == "name") {
                    cell = (pane.is_renaming && pane.rename_index == idx)
                        ? ("✎ " + pane.rename_buffer + "|")
                        : (icon_prefix + entry.name);
                } else if (col.id == "size") cell = entry.formatted_size();
                else if (col.id == "type") cell = entry.type_label;
                else if (col.id == "modified") cell = entry.formatted_modified();
                else if (col.id == "created") cell = entry.formatted_created();
                else if (col.id == "attributes") cell = entry.formatted_attributes();
                else if (col.id == "extension") cell = entry.extension;
                else if (col.id == "path") cell = entry.full_path;
                else {
                    cell = vm_.plugin_host().compute_column_cell(col.id, entry.full_path, entry.is_directory);
                }

                draw_utf8_text(
                    rt_, (col.id == "name") ? fmt_body_ : fmt_small_, br,
                    (col.id == "name") ? th.colors.text_primary : th.colors.text_secondary,
                    cell, {col_x, rrect.top, col_x + col.width - 8.0f, rrect.bottom});
                col_x += col.width;
                if (pane.view_mode == core::ViewMode::List) break; // List view renders Name column only
            }
        }

        hit_zones_.push_back({HitZone::Kind::FileRow, rrect.left, rrect.top, rw, row_h, idx, {}, is_right_pane});
    }

    // Proportional scrollbar thumb
    if (slice.total_content_height_px > list_h && list_h > 20.0f) {
        const float ratio = list_h / slice.total_content_height_px;
        const float thumb_h = std::max(24.0f, list_h * ratio);
        const float max_scroll = slice.total_content_height_px - list_h;
        const float thumb_y = list_y + (pane.scroll_y / max_scroll) * (list_h - thumb_h);
        draw_rect_themed(rt_, br, th, {x + w - 7.0f, thumb_y, x + w - 2.0f, thumb_y + thumb_h}, 3.0f, th.colors.text_muted);
    }

    rt_->PopAxisAlignedClip();
    br->Release();
}

void MainWindow::render_preview_pane(float x, float y, float w, float h) {
    const auto& th = vm_.env().active_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.surface), &br);
    if (!br) return;

    rt_->FillRectangle({x, y, x + w, y + h}, br);
    br->SetColor(to_d2d(th.colors.border));
    rt_->DrawLine({x, y}, {x, y + h}, br, 1.0f);

    const auto& pv = vm_.current_preview();
    if (pv.type == core::PreviewType::None) {
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_muted, "Select a file to preview",
                       {x + 20.0f, y + 24.0f, x + w - 16.0f, y + 56.0f});
        br->Release();
        return;
    }

    float cy = y + 14.0f;
    draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, pv.title, {x + 14.0f, cy, x + w - 14.0f, cy + 24.0f});
    cy += 24.0f;
    draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, pv.subtitle, {x + 14.0f, cy, x + w - 14.0f, cy + 20.0f});
    cy += 26.0f;

    if (pv.type == core::PreviewType::Image && !pv.image_path.empty()) {
        shell::RgbaIconBitmap bmp;
        if (vm_.thumbnails().load_image_thumbnail(pv.image_path, 256, bmp) && bmp.width > 0 && bmp.height > 0) {
            D2D1_BITMAP_PROPERTIES bprops = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            ID2D1Bitmap* d2d_bmp = nullptr;
            if (SUCCEEDED(rt_->CreateBitmap(
                    D2D1::SizeU(static_cast<UINT32>(bmp.width), static_cast<UINT32>(bmp.height)),
                    bmp.bgra_pixels.data(),
                    static_cast<UINT32>(bmp.width * 4),
                    &bprops,
                    &d2d_bmp)) && d2d_bmp) {
                const float max_w = w - 28.0f;
                const float scale = std::min(1.0f, max_w / static_cast<float>(bmp.width));
                const float dw = bmp.width * scale;
                const float dh = bmp.height * scale;
                rt_->DrawBitmap(d2d_bmp, {x + 14.0f, cy, x + 14.0f + dw, cy + dh});
                cy += dh + 12.0f;
                d2d_bmp->Release();
            }
        }
    }

    for (const auto& [k, v] : pv.metadata_kv) {
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, k + ": " + v,
                       {x + 14.0f, cy, x + w - 14.0f, cy + 18.0f});
        cy += 20.0f;
    }

    if (!pv.text_body.empty() && cy + 40.0f < y + h) {
        const D2D1_RECT_F box{x + 12.0f, cy + 6.0f, x + w - 12.0f, y + h - 12.0f};
        draw_rect_themed(rt_, br, th, box, 4.0f, th.colors.background, &th.colors.border);
        draw_utf8_text(rt_, fmt_mono_, br, th.colors.text_primary,
                       pv.text_body.substr(0, 2400),
                       {box.left + 8.0f, box.top + 6.0f, box.right - 8.0f, box.bottom - 6.0f});
    }

    br->Release();
}

void MainWindow::render_status_bar(float width, float y, float h) {
    const auto& th = vm_.env().active_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.toolbar), &br);
    if (!br) return;

    rt_->FillRectangle({0, y, width, y + h}, br);
    br->SetColor(to_d2d(th.colors.border));
    rt_->DrawLine({0, y}, {width, y}, br, 1.0f);

    const auto& pane = vm_.focused_pane();
    std::string left = std::to_string(pane.items.size()) + " items";
    if (!pane.selected_indices.empty()) {
        left += "  •  " + std::to_string(pane.selected_indices.size()) + " selected (" +
                core::FileEntry::format_bytes(vm_.selected_total_bytes()) + ")";
    }
    left += "  •  " + vm_.status_message();
    draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, left, {12.0f, y, width - 240.0f, y + h});

    const std::string right = "Free: " + core::FileEntry::format_bytes(vm_.current_drive_free_bytes()) +
                              "  •  " + th.name;
    draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, right, {width - 260.0f, y, width - 10.0f, y + h});

    br->Release();
}

void MainWindow::render_context_menu(float win_w, float win_h) {
    const auto& th = vm_.env().active_theme();
    const auto& menu = vm_.open_context_menu_model();
    if (menu.items.empty()) return;

    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(to_d2d(th.colors.menu_bg), &br);
    if (!br) return;

    const float mw = 276.0f;
    float mh = 12.0f;
    for (const auto& it : menu.items) {
        mh += (it.origin == shell::MenuEntryOrigin::Separator) ? 9.0f : 27.0f;
    }
    mh = std::min(mh, win_h - 16.0f);

    const float mx = std::clamp(static_cast<float>(vm_.context_menu_x()), 6.0f, std::max(6.0f, win_w - mw - 6.0f));
    const float my = std::clamp(static_cast<float>(vm_.context_menu_y()), 6.0f, std::max(6.0f, win_h - mh - 6.0f));

    draw_rect_themed(rt_, br, th, {mx, my, mx + mw, my + mh}, th.metrics.menu_radius, th.colors.menu_bg, &th.colors.border);

    float iy = my + 6.0f;
    for (size_t i = 0; i < menu.items.size(); ++i) {
        const auto& it = menu.items[i];
        if (iy + 24.0f > my + mh) break;

        if (it.origin == shell::MenuEntryOrigin::Separator) {
            br->SetColor(to_d2d(th.colors.border));
            rt_->DrawLine({mx + 10.0f, iy + 4.0f}, {mx + mw - 10.0f, iy + 4.0f}, br, 1.0f);
            iy += 9.0f;
            continue;
        }

        const D2D1_RECT_F ir{mx + 5.0f, iy, mx + mw - 5.0f, iy + 26.0f};
        const bool hov = (mouse_x_ >= ir.left && mouse_x_ <= ir.right && mouse_y_ >= ir.top && mouse_y_ <= ir.bottom);
        if (hov && !it.disabled) {
            draw_rect_themed(rt_, br, th, ir, th.metrics.button_radius, th.colors.menu_hover);
        }

        draw_utf8_text(rt_, it.is_default ? fmt_bold_ : fmt_body_, br,
                       it.disabled ? th.colors.text_muted : th.colors.text_primary,
                       it.label, {ir.left + 12.0f, ir.top, ir.right - 74.0f, ir.bottom});

        if (!it.shortcut_hint.empty()) {
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_muted, it.shortcut_hint,
                           {ir.right - 72.0f, ir.top, ir.right - 8.0f, ir.bottom});
        }

        hit_zones_.push_back({HitZone::Kind::ContextMenuItem, ir.left, ir.top, ir.right - ir.left, 26.0f, i, {}, false});
        iy += 27.0f;
    }

    br->Release();
}

void MainWindow::render_active_overlay(float win_w, float win_h) {
    const auto& th = vm_.env().active_theme();
    ID2D1SolidColorBrush* br = nullptr;
    rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.35f), &br);
    if (!br) return;

    const auto ov = vm_.active_overlay();

    // First-run mini-setup overlay on Home page (non-blocking floating card on bottom-right)
    if (ov == vm::ActiveOverlay::FirstRunSetup) {
        const float cw = 460.0f, ch = 310.0f;
        const D2D1_RECT_F card{win_w - cw - 24.0f, win_h - ch - 42.0f, win_w - 24.0f, win_h - 42.0f};
        draw_rect_themed(rt_, br, th, card, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.accent);

        float cy = card.top + 14.0f;
        draw_utf8_text(rt_, fmt_bold_, br, th.colors.text_primary, "Welcome to expstrap — Quick Setup",
                       {card.left + 16.0f, cy, card.right - 16.0f, cy + 24.0f});
        cy += 28.0f;
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, "1. Pick Theme (live preview):",
                       {card.left + 16.0f, cy, card.right - 16.0f, cy + 20.0f});
        cy += 22.0f;

        const char* quick_themes[][2] = {
            {"default", "Default"}, {"amoled", "AMOLED"}, {"expstrap-original-1", "Ember"},
            {"windows-xp", "Win XP"}, {"crt-terminal", "CRT"}
        };
        float cx = card.left + 16.0f;
        for (const auto& qt : quick_themes) {
            const D2D1_RECT_F chip{cx, cy, cx + 80.0f, cy + 26.0f};
            const bool sel = (vm_.env().active_theme().id == qt[0]);
            draw_rect_themed(rt_, br, th, chip, 4.0f, sel ? th.colors.accent : th.colors.surface_alt, &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, sel ? core::RgbaColor{255,255,255,255} : th.colors.text_primary,
                           qt[1], {chip.left + 8.0f, chip.top, chip.right, chip.bottom});
            hit_zones_.push_back({HitZone::Kind::SetupThemeChip, chip.left, chip.top, 80.0f, 26.0f, 0, qt[0], false});
            cx += 85.0f;
        }
        cy += 36.0f;

        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_secondary, "2. Default Start Location:",
                       {card.left + 16.0f, cy, card.right - 16.0f, cy + 20.0f});
        cy += 22.0f;
        const char* starts[][2] = {{"shell:Home", "Home Page"}, {"shell:Downloads", "Downloads"}, {"C:\\", "Local Disk C:"}};
        cx = card.left + 16.0f;
        for (const auto& st : starts) {
            const D2D1_RECT_F chip{cx, cy, cx + 130.0f, cy + 26.0f};
            const bool sel = (vm_.env().settings().default_start_folder == st[0]);
            draw_rect_themed(rt_, br, th, chip, 4.0f, sel ? th.colors.accent : th.colors.surface_alt, &th.colors.border);
            draw_utf8_text(rt_, fmt_small_, br, sel ? core::RgbaColor{255,255,255,255} : th.colors.text_primary,
                           st[1], {chip.left + 10.0f, chip.top, chip.right, chip.bottom});
            hit_zones_.push_back({HitZone::Kind::SetupStartFolderChip, chip.left, chip.top, 130.0f, 26.0f, 0, st[0], false});
            cx += 138.0f;
        }
        cy += 38.0f;

        const bool nat_on = vm_.env().settings().enable_native_shell_menu;
        const D2D1_RECT_F tog{card.left + 16.0f, cy, card.right - 16.0f, cy + 28.0f};
        draw_rect_themed(rt_, br, th, tog, 4.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary,
                       std::string(nat_on ? "[✓] " : "[ ] ") + "Enable Native Windows Shell Extensions in Context Menu  •  Language: English",
                       {tog.left + 10.0f, tog.top, tog.right - 8.0f, tog.bottom});
        hit_zones_.push_back({HitZone::Kind::SetupShellToggle, tog.left, tog.top, tog.right - tog.left, 28.0f, 0, {}, false});
        cy += 40.0f;

        const D2D1_RECT_F done{card.right - 130.0f, cy, card.right - 16.0f, cy + 32.0f};
        draw_rect_themed(rt_, br, th, done, th.metrics.button_radius, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255, 255, 255, 255}, "Start Exploring",
                       {done.left + 10.0f, done.top, done.right, done.bottom});
        hit_zones_.push_back({HitZone::Kind::SetupFinishBtn, done.left, done.top, 114.0f, 32.0f, 0, {}, false});
        br->Release();
        return;
    }

    // Dim backdrop for centered overlays (Command Palette, Theme Editor, Context Menu Editor, Properties)
    rt_->FillRectangle({0, 0, win_w, win_h}, br);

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
            hit_zones_.push_back({HitZone::Kind::PaletteRow, rr.left, rr.top, rr.right - rr.left, 28.0f, i, results[i].item.id, false});
            ry += 29.0f;
        }
    } else if (ov == vm::ActiveOverlay::ThemeEditor) {
        const float pw = 620.0f, ph = 450.0f;
        const float px = (win_w - pw) * 0.5f, py = (win_h - ph) * 0.5f;
        draw_rect_themed(rt_, br, th, {px, py, px + pw, py + ph}, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.border);
        draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, "Theme Switcher & Editor",
                       {px + 20.0f, py + 14.0f, px + 420.0f, py + 44.0f});

        float cx = px + 20.0f, cy = py + 54.0f;
        for (const auto& t : vm_.env().themes()) {
            const D2D1_RECT_F chip{cx, cy, cx + 182.0f, cy + 36.0f};
            const bool act = (t.id == th.id);
            draw_rect_themed(rt_, br, th, chip, 5.0f, act ? th.colors.selection_bg : th.colors.surface_alt,
                             act ? &th.colors.accent : &th.colors.border);
            draw_utf8_text(rt_, act ? fmt_bold_ : fmt_body_, br, th.colors.text_primary, t.name,
                           {chip.left + 10.0f, chip.top, chip.right - 6.0f, chip.bottom});
            hit_zones_.push_back({HitZone::Kind::SetupThemeChip, chip.left, chip.top, 182.0f, 36.0f, 0, t.id, false});
            cx += 192.0f;
            if (cx + 182.0f > px + pw) { cx = px + 20.0f; cy += 44.0f; }
        }

        const D2D1_RECT_F open_dir_btn{px + 20.0f, py + ph - 48.0f, px + 210.0f, py + ph - 16.0f};
        draw_rect_themed(rt_, br, th, open_dir_btn, 5.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "Open Themes Folder",
                       {open_dir_btn.left + 16.0f, open_dir_btn.top, open_dir_btn.right, open_dir_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::EditorActionBtn, open_dir_btn.left, open_dir_btn.top, 190.0f, 32.0f, 0, "open_themes_dir", false});

        const D2D1_RECT_F close_btn{px + pw - 110.0f, py + ph - 48.0f, px + pw - 20.0f, py + ph - 16.0f};
        draw_rect_themed(rt_, br, th, close_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Close",
                       {close_btn.left + 24.0f, close_btn.top, close_btn.right, close_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, close_btn.left, close_btn.top, 90.0f, 32.0f, 0, {}, false});
    } else if (ov == vm::ActiveOverlay::ContextMenuEditor) {
        const float pw = 660.0f, ph = 440.0f;
        const float px = (win_w - pw) * 0.5f, py = (win_h - ph) * 0.5f;
        draw_rect_themed(rt_, br, th, {px, py, px + pw, py + ph}, th.metrics.corner_radius + 2.0f, th.colors.surface, &th.colors.border);
        draw_utf8_text(rt_, fmt_title_, br, th.colors.text_primary, "Custom Context Menu Editor",
                       {px + 20.0f, py + 14.0f, px + 520.0f, py + 44.0f});

        float cy = py + 54.0f;
        for (size_t i = 0; i < vm_.env().context_menu().items.size() && cy + 28.0f < py + ph - 90.0f; ++i) {
            const auto& ci = vm_.env().context_menu().items[i];
            const D2D1_RECT_F r{px + 20.0f, cy, px + pw - 20.0f, cy + 26.0f};
            draw_rect_themed(rt_, br, th, r, 4.0f, th.colors.surface_alt, &th.colors.border);
            const std::string row_txt = std::string(ci.enabled ? "[✓] " : "[ ] ") + ci.label +
                                        "   →   " + ci.command + " " + ci.args + "  (" + ci.match + ")";
            draw_utf8_text(rt_, fmt_small_, br, th.colors.text_primary, row_txt,
                           {r.left + 10.0f, r.top, r.right - 10.0f, r.bottom});
            hit_zones_.push_back({HitZone::Kind::EditorActionBtn, r.left, r.top, r.right - r.left, 26.0f, i, "toggle_menu_item", false});
            cy += 30.0f;
        }

        const D2D1_RECT_F add_btn{px + 20.0f, py + ph - 48.0f, px + 210.0f, py + ph - 16.0f};
        draw_rect_themed(rt_, br, th, add_btn, 5.0f, th.colors.accent);
        draw_utf8_text(rt_, fmt_bold_, br, {255,255,255,255}, "+ Add PowerShell Item",
                       {add_btn.left + 12.0f, add_btn.top, add_btn.right, add_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::EditorActionBtn, add_btn.left, add_btn.top, 190.0f, 32.0f, 0, "add_ps_item", false});

        const D2D1_RECT_F json_btn{px + 220.0f, py + ph - 48.0f, px + 410.0f, py + ph - 16.0f};
        draw_rect_themed(rt_, br, th, json_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Edit contextmenu.json",
                       {json_btn.left + 14.0f, json_btn.top, json_btn.right, json_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::EditorActionBtn, json_btn.left, json_btn.top, 190.0f, 32.0f, 0, "open_menu_json", false});

        const D2D1_RECT_F close_btn{px + pw - 110.0f, py + ph - 48.0f, px + pw - 20.0f, py + ph - 16.0f};
        draw_rect_themed(rt_, br, th, close_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Close",
                       {close_btn.left + 24.0f, close_btn.top, close_btn.right, close_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, close_btn.left, close_btn.top, 90.0f, 32.0f, 0, {}, false});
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
        hit_zones_.push_back({HitZone::Kind::EditorActionBtn, sys_btn.left, sys_btn.top, 220.0f, 32.0f, 0, "sys_props:" + target, false});

        const D2D1_RECT_F close_btn{px + pw - 110.0f, py + ph - 48.0f, px + pw - 20.0f, py + ph - 16.0f};
        draw_rect_themed(rt_, br, th, close_btn, 5.0f, th.colors.surface_alt, &th.colors.border);
        draw_utf8_text(rt_, fmt_body_, br, th.colors.text_primary, "Close",
                       {close_btn.left + 24.0f, close_btn.top, close_btn.right, close_btn.bottom});
        hit_zones_.push_back({HitZone::Kind::OverlayCloseBtn, close_btn.left, close_btn.top, 90.0f, 32.0f, 0, {}, false});
    }

    br->Release();
}

void MainWindow::on_left_click(float px, float py, bool double_click, bool ctrl, bool shift) {
    search_focused_ = false;

    // Iterate reverse so topmost overlays / context menu capture clicks first
    for (auto it = hit_zones_.rbegin(); it != hit_zones_.rend(); ++it) {
        if (!it->contains(px, py)) continue;

        switch (it->kind) {
            case HitZone::Kind::ContextMenuItem: {
                const auto& items = vm_.open_context_menu_model().items;
                if (it->index < items.size()) {
                    POINT spt{static_cast<LONG>(px), static_cast<LONG>(py)};
                    ClientToScreen(hwnd_, &spt);
                    const auto copy_item = items[it->index];
                    vm_.invoke_context_menu_entry(copy_item, spt.x, spt.y);
                }
                return;
            }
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
            case HitZone::Kind::ViewModeCycle: {
                auto& p = vm_.focused_pane();
                p.view_mode = static_cast<core::ViewMode>((static_cast<int>(p.view_mode) + 1) % 4);
                return;
            }
            case HitZone::Kind::DualPaneButton:
                vm_.toggle_dual_pane();
                return;
            case HitZone::Kind::ThemeButton:
                vm_.set_overlay(vm::ActiveOverlay::ThemeEditor);
                return;
            case HitZone::Kind::SidebarNode:
            case HitZone::Kind::HomeCard:
                vm_.close_context_menu();
                vm_.navigate_to(it->payload, true);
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
            case HitZone::Kind::FileRow:
                vm_.close_context_menu();
                vm_.set_right_pane_focused(it->right_pane);
                if (double_click) {
                    vm_.activate_item(it->index, ctrl);
                } else {
                    vm_.select_single(it->index, shift, ctrl);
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
            case HitZone::Kind::SetupShellToggle:
                vm_.env().settings().enable_native_shell_menu = !vm_.env().settings().enable_native_shell_menu;
                vm_.env().save_settings();
                return;
            case HitZone::Kind::SetupFinishBtn:
                vm_.env().settings().first_run_completed = true;
                vm_.env().save_settings();
                vm_.set_overlay(vm::ActiveOverlay::None);
                return;
            case HitZone::Kind::EditorActionBtn: {
                if (it->payload == "open_themes_dir") {
                    vm_.set_overlay(vm::ActiveOverlay::None);
                    vm_.navigate_to(vm_.env().themes_dir().string(), true);
                } else if (it->payload == "open_menu_json") {
                    shell::ShellContextMenuExtractor::execute_shell_command(
                        hwnd_, "notepad.exe", "\"" + vm_.env().context_menu_file().string() + "\"", "", false);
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
                }
                return;
            }
            case HitZone::Kind::OverlayCloseBtn:
                vm_.set_overlay(vm::ActiveOverlay::None);
                return;
            default:
                break;
        }
    }

    vm_.close_context_menu();
    vm_.set_address_edit_mode(false);
    vm_.clear_selection();
}

void MainWindow::on_right_click(float px, float py) {
    bool hit_row = false;
    for (auto it = hit_zones_.rbegin(); it != hit_zones_.rend(); ++it) {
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

void MainWindow::on_key_down(WPARAM vk, bool ctrl, bool shift, bool alt) {
    if (vk == VK_ESCAPE) {
        if (vm_.is_context_menu_open()) { vm_.close_context_menu(); return; }
        if (vm_.active_overlay() != vm::ActiveOverlay::None) { vm_.set_overlay(vm::ActiveOverlay::None); return; }
        if (vm_.address_edit_mode()) { vm_.set_address_edit_mode(false); return; }
        if (vm_.focused_pane().is_renaming) { vm_.cancel_inline_rename(); return; }
        if (search_focused_) { search_focused_ = false; return; }
        vm_.clear_selection();
        return;
    }

    // Command Palette shortcuts: Ctrl+K or Ctrl+Shift+P
    if ((ctrl && vk == 'K') || (ctrl && shift && vk == 'P')) {
        vm_.set_overlay(vm::ActiveOverlay::CommandPalette);
        return;
    }

    if (vm_.active_overlay() == vm::ActiveOverlay::CommandPalette) {
        if (vk == VK_DOWN) {
            if (!vm_.palette_results().empty()) {
                vm_.set_palette_selected((vm_.palette_selected() + 1) % vm_.palette_results().size());
            }
            return;
        }
        if (vk == VK_UP) {
            if (!vm_.palette_results().empty()) {
                const size_t n = vm_.palette_results().size();
                vm_.set_palette_selected((vm_.palette_selected() + n - 1) % n);
            }
            return;
        }
        if (vk == VK_RETURN) {
            if (vm_.palette_selected() < vm_.palette_results().size()) {
                const std::string cid = vm_.palette_results()[vm_.palette_selected()].item.id;
                vm_.execute_command_by_id(cid);
            }
            return;
        }
        if (vk == VK_BACK && !vm_.palette_query().empty()) {
            vm_.palette_query().pop_back();
            vm_.update_palette_results();
            return;
        }
        return;
    }

    if (vm_.address_edit_mode()) {
        if (vk == VK_RETURN) {
            const std::string target = vm_.address_buffer();
            vm_.navigate_to(target, true);
        } else if (vk == VK_BACK && !vm_.address_buffer().empty()) {
            vm_.address_buffer().pop_back();
            vm_.update_autocomplete();
        } else if (vk == VK_TAB && !vm_.autocomplete_items().empty()) {
            vm_.address_buffer() = vm_.autocomplete_items().front();
        }
        return;
    }

    if (search_focused_) {
        if (vk == VK_RETURN) {
            vm_.run_search(search_input_);
            search_focused_ = false;
        } else if (vk == VK_BACK && !search_input_.empty()) {
            search_input_.pop_back();
        }
        return;
    }

    if (vm_.focused_pane().is_renaming) {
        if (vk == VK_RETURN) vm_.commit_inline_rename();
        else if (vk == VK_BACK && !vm_.focused_pane().rename_buffer.empty()) {
            vm_.focused_pane().rename_buffer.pop_back();
        }
        return;
    }

    // Global Explorer shortcuts
    if (ctrl && vk == 'T' && !shift) { vm_.new_tab("shell:Home"); return; }
    if (ctrl && vk == 'W')           { vm_.close_tab(vm_.active_tab_index()); return; }
    if (ctrl && vk == VK_TAB)        { vm_.cycle_tab(!shift); return; }
    if (ctrl && vk == 'D')           { vm_.duplicate_tab(vm_.active_tab_index()); return; }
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

    if (vk == VK_F2)     { vm_.begin_inline_rename(); return; }
    if (vk == VK_F3)     { vm_.toggle_dual_pane(); return; }
    if (vk == VK_F4)     { vm_.set_address_edit_mode(!vm_.address_edit_mode()); return; }
    if (vk == VK_F5)     { vm_.refresh_current(); return; }
    if (vk == VK_DELETE) { vm_.cmd_delete_selection(shift); return; }

    if (alt && vk == VK_RETURN) { vm_.cmd_open_properties(); return; }
    if (alt && vk == VK_UP)     { vm_.go_up(); return; }
    if (alt && vk == VK_LEFT)   { vm_.go_back(); return; }
    if (alt && vk == VK_RIGHT)  { vm_.go_forward(); return; }
    if (vk == VK_BACK)          { vm_.go_up(); return; }

    auto& pane = vm_.focused_pane();
    if (vk == VK_RETURN && !pane.selected_indices.empty()) {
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
    if (ch < 32) return; // control chars handled in WM_KEYDOWN
    const std::string utf8 = win::wide_to_utf8(std::wstring_view(&ch, 1));

    if (vm_.active_overlay() == vm::ActiveOverlay::CommandPalette) {
        vm_.palette_query() += utf8;
        vm_.update_palette_results();
    } else if (vm_.address_edit_mode()) {
        vm_.address_buffer() += utf8;
        vm_.update_autocomplete();
    } else if (search_focused_) {
        search_input_ += utf8;
    } else if (vm_.focused_pane().is_renaming) {
        vm_.focused_pane().rename_buffer += utf8;
    }
}

#endif

} // namespace expstrap::views
