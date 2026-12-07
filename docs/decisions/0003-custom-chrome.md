# ADR 0003: Custom Borderless Win32 Window Chrome (`WM_NCCALCSIZE` + `WM_NCHITTEST`)

- **Status:** Accepted (`v0.0.2-alpha`)
- **Date:** 2026-12-07

## Context

Standard Win32 title bars (`WS_CAPTION`) render an unthemed OS title strip above the tab bar, wasting 32 px of vertical space and clashing visually with dark, retro (`windows-xp`, `windows-98`, `macos-classic`), and editorial (`ember`, `paper`, `deep-sea`) themes. However, naive borderless windows on Windows 10/11 often break Aero Snap, Win+Arrow tiling, Windows 11 Snap Layouts flyouts on the Maximize button, or multi-monitor Per-Monitor DPI v2 scaling.

## Decision

1. **Keep Native Frame Styles (`WS_THICKFRAME | WS_CAPTION | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU`)** while intercepting `WM_NCCALCSIZE` (`wParam == TRUE`) to collapse the standard top caption area and paint our unified tab-strip + window-controls bar in Direct2D.
2. **Compensate Maximized Frame Overhang:** When `IsZoomed(hwnd)` is true, inset the client rect by `GetSystemMetricsForDpi(SM_CXSIZEFRAME) + SM_CXPADDEDBORDER` so tabs and caption buttons never clip off-screen.
3. **Full `WM_NCHITTEST` Hit-Testing:**
   - Return `HTLEFT`, `HTRIGHT`, `HTTOP`, `HTTOPLEFT`, `HTTOPRIGHT`, `HTBOTTOM`, `HTBOTTOMLEFT`, `HTBOTTOMRIGHT` along DPI-scaled resize borders.
   - Return `HTMAXBUTTON` over the custom Maximize glyph so **Windows 11 Snap Layouts** natively appear on hover!
   - Return `HTCAPTION` on empty tab-strip space for native dragging, Aero Shake, double-click maximize, and `Alt+Space` system menu.
4. **DWM Integration:** Apply `DWMWA_WINDOW_CORNER_PREFERENCE` (`DWMWCP_ROUND` on Windows 11, squared for `windows-98`) and optional `DWMWA_SYSTEMBACKDROP_TYPE` (Solid / Mica / Acrylic).

## Consequences

- Saves a full row of vertical height while preserving 100% native Windows 10/11 window management semantics and theme-accurate window controls (including left-aligned traffic lights in `macos-classic` and raisedLuna/3D bevels in `windows-xp` / `windows-98`).
