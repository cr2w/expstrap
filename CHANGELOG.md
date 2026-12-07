# Changelog

All notable changes to `expstrap` will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.0.3-alpha] - 2026-12-07

### Added
- **EXPERIMENTAL: Open/Save File Dialog Interception (`Settings -> Integration -> Replace Open/Save File Dialogs`):** Re-opens system file pickers (browsers, Office, desktop apps, `GetOpenFileNameW` / modern `DirectUIHWND` dialogs) in expstrap via `SetWinEventHook(EVENT_OBJECT_CREATE..SHOW)` + `SW_HIDE` on the native dialog — **no DLL injection, no API hooks, no vtable detouring**. A hidden dialog's filename edit is populated with the chosen path and its default Open/Save button is pressed via `WM_SETTEXT` + `WM_COMMAND IDOK`; cancel sends `WM_CLOSE`. Works on Windows 10 and 11; unhooks and restores every hidden dialog instantly when toggled off or when **Restore Windows Defaults** runs. Scope selector: `open-and-save` (default), `open-only`, `save-only`. Best-effort filter detection and Open/Save classification (EN/UK/RU captions). Elevated (admin) hosts cannot receive a result while expstrap runs unelevated (UIPI) — documented limitation. Full design & fail-safes: [`docs/file-picker.md`](docs/file-picker.md), [ADR 0005](docs/decisions/0005-file-dialog-interception.md).
- **File picker window (`expstrap.exe --picker-mode`):** Compact DPI-aware Win32 ListView picker with quick-places sidebar (Home/Desktop/Downloads/Documents/Pictures/Music/Videos/drives), path bar with env-var expansion, Back/Forward/Up history (`Alt+←/→/↑`, `Backspace`), sortable Details view (Name/Size/Type/Modified), kind-detected filter seeded from the intercepted dialog's own filter, multi-select in Open mode (quoted paths delivered exactly as typed), New Folder, and save-overwrite confirmation. `Enter` = Open/Save, `Esc` = Cancel.
- **Hook-only background mode (`expstrap.exe --picker-hook`):** Runs the interceptor standalone so pickers are replaced even while the main expstrap window is closed. A `Local\expstrap-file-dialog-hook-v1` named mutex guarantees a single machine-wide hook owner.
- **Crash fail-safe for interrupted pickers:** An interceptor watchdog thread polls hidden dialogs whose picker process died abnormally (crash / task kill) and restores them (`SW_SHOW`, ~200 ms granularity). Picker exit codes `42` (result delivered) / `43` (cancel delivered) suppress restoration.
- **`expstrap.exe --picker-mode` CLI flags:** `--mode=open|save`, `--parent-hwnd=<hwnd>`, `--origin=x,y,w,h`, `--initial-dir=`, `--filter=`, `--default-name=`, `--title=` — used by the interceptor, also handy for testing.

### Fixed
- Message routing in the picker now uses `IsDialogMessageW` (Enter → default Open/Save button, Esc → Cancel, Tab cycles controls) with a pre-pass for path-bar navigation and filter apply; the ListView owns Backspace/Alt-arrows via a `SetWindowSubclass` procedure. Previously Enter/Esc were swallowed by focused child controls.
- Sort in the picker no longer mutates the `entries` vector (an index vector preserves stable `lParam` keys across re-sorts, icons stay consistent with rows).

## [0.0.2] - 2026-12-07

### Fixed
- **Rapid-Click & Unicode Filename Crashes (`0xE06D7363`):** Eliminated all narrow `CP_ACP` `std::filesystem::path` conversions across `PreviewDetector`, `FileOperations`, `ZipArchive`, `ArchiveVfs`, `MultiRename`, `RemoteVfs`, `PluginHost`, `ExplorerState`, `MainWindow`, and sample plugins via `PathUtils::from_utf8` / `PathUtils::to_utf8` (`CP_UTF8`), added `35 ms` `WM_TIMER` preview debouncing on rapid click/arrow selection, and wrapped `MainWindow::wnd_proc` + `refresh_preview()` in C++ exception guards.
- **File, Folder, Drive, Grid & Window Icons Not Loading:** Fixed `expstrap-thumbsvc` shell icon extraction using Windows 11 `IShellItemImageFactory` (`SIIGBF_ICONONLY`) + 32-bit top-down ARGB `CreateDIBSection` / `DrawIconEx` rendering (fixing transparent/blank `ii.hbmColor` `GetDIBits`), separated per-path cache keys for `.exe`/`.lnk`/`.ico`/`.url`/drives from extension keys, added safe zero-I/O `SHGFI_USEFILEATTRIBUTES` fallback without poisoning disk cache on transient worker timeouts, added large-icon fallback in Grid/Tiles view, replaced ASCII toolbar letters with crisp Direct2D vector glyphs, and embedded multi-size `expstrap.ico` (`IDI_ICON` 101).
- **Explorer Replacement (`Win+E` & `explorer.exe`) in Settings (`Ctrl+,`):** Renamed and highlighted **Explorer Replacement** in the Settings navigation rail with a prominent quick-jump card in General, fixed `"ON"` toggle state highlighting and live registry binding on all `integration.*` controls, added zero-admin Windows 10/11 per-user `HKCU\Software\Classes\CLSID\{52205fd8-5dfb-447d-801a-d0b52f2e83e1}\shell\opennewwindow\command` `Win+E` override (works even when `expstrap.exe` is closed), registered `Folder\shell` alongside `Directory\shell` + `Drive\shell`, and wired UAC-elevated `--apply-ifeo` / `--remove-ifeo` + `DEBUG_ONLY_THIS_PROCESS` shell pass-through for `explorer.exe` redirection with 1-click **Restore Windows Defaults**.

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
