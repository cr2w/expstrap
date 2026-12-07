# Changelog

All notable changes to `expstrap` will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.0.2-alpha] - 2026-12-07

### Added
- **Out-of-Process Crash Isolation (`expstrap-thumbsvc.exe`):** Dedicated Named-Pipe (`"EXTH"` framing) worker binary that sandboxes `IShellItemImageFactory`, `IThumbnailProvider`, WIC/Media Foundation `.mp4` frame & codec extraction, PDF/font previews, and third-party shell extensions with a 3-second per-call timeout and bounded exponential restart backoff (`1s -> 2s -> 5s -> 10s -> 30s`).
- **Atomic Single-Instance Crash Coordinator (`CrashGuard`):** Eliminates cascading error dialog storms via a lock-free `std::atomic_flag` latch, writes structured `expstrap/data/logs/crash-YYYYMMDD-HHMMSS.log` reports (OS build, fault module, stack frames, last 200 log lines), and offers **Restart** / **Open Logs Folder** actions.
- **Cascading Multi-Level Submenus:** Full hover (`150 ms` delay + diagonal grace triangle) and keyboard (`Right`/`Left`/`Up`/`Down`/`Enter`/`Esc`) cascading popup engine for real Windows shell submenus (7-Zip, Git, TortoiseSVN, Open With, Send To, `IContextMenu2`/`3` & `ExtendedSubCommandsKey`) and arbitrary-depth recursive `"items"` in `expstrap/data/contextmenu.json`.
- **Custom Borderless Win32 Window Chrome:** Unified Direct2D tab-strip + caption bar (`WM_NCCALCSIZE` + `WM_NCHITTEST` with `HTMAXBUTTON` for Windows 11 Snap Layouts), Aero Snap, Per-Monitor DPI v2, DWM rounded corners, and Solid/Mica/Acrylic backdrop support.
- **Full Settings Window (`Ctrl+,`):** 12-section searchable Settings dialog (`General`, `Appearance`, `Behavior`, `File operations`, `Context menu`, `Preview`, `Search`, `Performance`, `Plugins`, `Integration`, `Advanced`, `About`) with 72+ live-bound settings, per-setting reset, customizable toolbar (`toolbar` array in `settings.json`), and Keybinding Editor (`keybindings.json`) with conflict detection.
- **Opt-In Reversible Explorer Replacement (`Settings -> Integration`):** Zero registry writes unless toggled; per-user `HKCU` Directory/Drive registration (no admin required), optional advanced `--ifeo-shim` forwarding special `::{CLSID}` / desktop calls to `C:\Windows\explorer.exe`, and guaranteed 1-click `Restore Windows Defaults`.
- **Batch Multi-Rename (`Ctrl+Shift+R`):** Live Old -> New diff table with ECMAScript regex + named capture groups (`(?<name>...)` -> `$1` / `${name}`), `{name}`, `{ext}`, `{counter:03}`, `{date:yyyy-MM-dd}`, `{parent}`, case transforms (`lower`, `UPPER`, `Title Case`, `camelCase`, `snake_case`, `kebab-case`), collision blocking, and atomic `Ctrl+Z` Undo.
- **Archive & Remote Virtual Folders:** Browse `.zip`, `.7z`, `.tar`, `.tar.gz`, and `.rar` (with transparent UnRAR licensing banner) inline as virtual directories with single-file cache extraction, plus `sftp://` (OpenSSH batch client) and `mtp://` (Windows Portable Devices COM) virtual folders.
- **Upgraded Preview Pane & Quick View (`Spacebar` / Middle-Click):** Zoomable/pannable images, shell-free `.lrc` synchronized lyric timestamp view, `.mp4`/`.mkv`/`.webm` video frame + timeline scrubber, 48-bar audio amplitude waveform, PDF/font specimen views, and Per-Folder View Templates (`folder-templates.json`).
- **14 Rebuilt Hand-Crafted Themes:** `ember` (default), `deep-sea`, `paper`, `terminal` (scanlines OFF by default), `windows-xp`, `windows-98`, `windows-7-aero`, `macos-classic`, `nord`, `gruvbox-dark`, `catppuccin-mocha`, `solarized-dark`, `tokyonight`, and `amoled`, with automatic Schema v1 -> v2 theme ID migration.
- **Native Windows `arm64` Portable Release:** Automated CI matrix now builds, tests, and publishes both `win-x64` and `win-arm64` portable `.zip` + `.sha256` artifacts alongside `scripts/verify-no-mojibake.ps1`.

### Fixed
- Fixed crash when clicking or previewing `.lrc` lyric files (including odd-byte UTF-16 LE/BE and unpaired surrogates) by blocklisting shell thumbnail/preview handlers on text-like extensions and reading bytes directly.
- Fixed crash when clicking `.mp4` files with missing or corrupt third-party codecs by moving container/frame inspection out-of-process and bounding ISO-BMFF box traversal.
- Fixed cascading multiple crash popups when background worker threads faulted simultaneously.
- Fixed Windows-1252 UTF-8 em-dash mojibake (`0xC3 0xA2 ...`) in crash dialog title by using explicit wide literal `L"expstrap \u2014 Unexpected Error"` and adding a CI UTF-8 mojibake gate.
- Fixed custom window vector icon (`expstrap.ico` + `IDI_APP_ICON` Win32 resource) across taskbar, Alt+Tab, and window chrome.

## [0.0.1-alpha] - 2026-12-07

### Added
- Initial native C++20 Win32 + Direct2D/DirectWrite portable Windows Explorer replacement (`expstrap.exe`) with tabs, dual-pane (`F3`), breadcrumb/editable address bar, `IFileOperation` undo/redo, Windows Search index + fallback, two-layer context menu, JSON themes, and C ABI plugin host.
