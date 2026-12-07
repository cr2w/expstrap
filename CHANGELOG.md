# Changelog

All notable changes to `expstrap` will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.0.4] - 2026-12-07

Stable release. "Make it fast, finish the job." Feature release focused on media playback, file drop/drag, dialog reliability, and first-run polish; **Windows runtime is verified by CI build + portable packaging only — manual smoke test still owed.**

### Added
- **In-App Theme Editor entry point in Settings (`Ctrl+,` → Appearance):** one-click hero card "Open Theme Editor" next to the Adaptive OKLCH theme card and the 16+1 theme gallery; themes moved out of the toolbar into Settings where they belong.
- **Adaptive theme exposed end-to-end:** `Appearance → Adaptive Theme Seed Color` + `Adaptive Theme Preset` (dark / light / high-contrast) plus a dedicated Adaptive card in the gallery; pick one seed color and the palette is derived via OKLCH.
- **Sidebar visibility & reorder UI (`Appearance` section):** show/hide the Pinned / System / Network groups and reorder them with up/down buttons; the `appearance.sidebar_system` / `appearance.sidebar_network` toggles now hard-override `sidebar.json` too. Tips + JSON escape hatch documented in the panel.
- **Filter dropdown (§12):** status bar gains a `Filter: <mode>` button that opens a proper dropdown menu (all/files/folders/images/videos/audio/documents/archives); `behavior.remember_filter` now never leaks the previous folder's filter when disabled; `behavior.default_filter` applies on navigation.
- **Quick View is real playback (§2.5):** `winmm` MCI-backed audio/video playback in Quick View — play/pause, time readout, seek bar, mute, volume; video paints into the popup's media stage (child HWND, `WS_DISABLED`, never swallows input); clean "codec unsupported" notice with Open App fallback when MCI can't handle the file. No new dependencies.
- **Drag & drop both ways (§24/§25):** drop from Windows Explorer **and 7-Zip** into the open folder — the raw `IDataObject` is handed to the shell copy engine (`SHCreateShellItemArrayFromDataObject` + `IFileOperation::CopyItems`, accepts `CF_HDROP` and CIDA PIDL arrays including virtual 7-Zip items), with a manual `CF_HDROP`/CIDA path copy as fallback; drag selected files out to any OLE drop target (Explorer, 7-Zip, browsers) via `SHCreateShellItemArray` + `SHDoDragDrop`.
- **Permanent-delete confirmation overlay:** Shift+Delete (or any delete when Recycle Bin delivery is off) now shows a themed confirmation dialog listing the paths; cancelling does nothing. `behavior.confirm_perm_del` and `behavior.multi_del_thresh` are honored.
- **Our own dialogs render now:** File Operation Error (retry/close), Untrusted Command Prompt (run once / always trust / cancel) and the permanent-delete confirmation are drawn by the app — previously these overlays were VM-only and invisible.
- **In-App context menu performance:** each menu column auto-sizes to its widest row measured with DirectWrite (capped by `context_menu_max_width_px`, default 480 px) — no more clipped "Open With…" text; long labels are clipped to the label zone so they can't bleed into the shortcut column.
- **`expstrap.ico` is a true multi-res icon (16/24/32/48/64/128/256)** with a minimalist orange folder on transparency (no square background); the same artwork is embedded in the README instead of a GIF.
- **New icons in the toolbar:** View (grid), Dual Pane, Folder Sizes, Info Panel (`Ctrl+P` / `Space`), Settings — neat monochrome vector glyphs replacing text pills; Themes button removed from the toolbar.
- **Window title shows the current path** when `behavior.full_path_title` is on (`<path> — expstrap`).

### Fixed
- **Quick View mouse-behind bug:** the floating popup swallowed nothing — clicks fell through to the file list behind it, changing selection and triggering file actions. Quick View now captures input over its entire rect; clicks outside fall through as before. The MCI video child window is disabled for input so it can't steal clicks either.
- **Fast-scroll video thumbnail flood:** scrolling quickly through video files enqueued one shell decode per video per flick; scrolling now bumps the viewport epoch so only in-view decode jobs run.
- **Configure replacement dead button (§8):** Settings → Integration "Configure Replacement →" now jumps to the Integration section and clears the settings search box; "Intercept explorer.exe (UAC)" is wired to the IFEO toggle.
- **Scroll past end of folder list:** content scroll is clamped to real content height every frame (overscroll used to blank the list).
- **Context menu custom entries silently missing (`Edit in Notepad++` etc.):** one malformed item in `contextmenu.json` used to fail the whole file and dump every custom item; the loader is now tolerant — valid items load, invalid ones are skipped with a visible warning banner in Settings → Context Menu Editor. Covered by new CoreTests.
- **Win+E opened a duplicate Home tab every press:** reuses the existing Home tab; `Ctrl+W` closes the focused tab, `Ctrl+1..9` jumps to tab N, `Ctrl+Alt+T` duplicates the current tab into a new tab, `Shift+F10` opens the context menu from the keyboard, `Ctrl+R` refreshes.
- **Space bar:** toggles the right Info/Preview pane (default) or Quick View per `behavior.space_action`; the Quick View footer advertises Middle-Click/`Space`.
- **Type-to-search:** typing in the file list filters it live (`behavior.type_to_search`); Backspace edits the query; `Esc` clears. Disabled while any overlay/menu/Quick View is open so modals can't leak into search.
- **Hover highlight under overlays:** file rows no longer light up while a right-click menu, overlay, customize mode, or Quick View is modal-open over them.
- **Default-filter leak:** with `behavior.remember_filter` off, the current folder no longer inherits the previous folder's filter — it uses `behavior.default_filter`.
- **`perf.startup_prewarm` actually gates pre-warming** of DirectWrite/shell verbs (it was ignored).
- **Settings window:** dynamic descriptor/section counts in the search placeholder, `Ctrl+,` unchanged; dropdown pickers for Choice settings (was click-cycling only); live preview width/`preview_width` and sidebar width settings now affect layout.
- **`show_toolbar` / `show_status_bar` are live** (they were ignored); `show_file_extensions` and `show_full_path_in_title` honored in the view and window title.

### Changed
- **Version bump to `0.0.4`** (installer, portable packaging, resources, `--version`, docs).
- **README:** new logo, 0.0.4 feature list (drag & drop, type-to-search, MCI media).

### Notes
- Windows runtime behavior (MCI playback, OLE drop of shell-PIDL arrays from 7-Zip, child-HWND stage) is **unverified outside CI build**; automated tests exercise the schema/loader layer on Linux only. Please smoke-test on Windows 10/11 before relying on 0.0.4 for daily driver work.

## [0.0.3] - 2026-12-07

Stable release superseding `0.0.3-alpha` (same date). Ships everything from `0.0.3-alpha` plus the stability, startup-weight, Quick Access and picker-delivery fixes below.

### Fixed
- **Startup weight (\"weighs a lot immediately\"):** expstrap no longer recursively indexes the entire user profile in a detached thread on first launch (and no longer loads a potentially stale `search.idx`). Searches stay fully functional via Tier 2 (Windows SystemIndex) / Tier 3 (on-demand indexing of the searched folder, cancellable) or the LiveWalk tier. The grid's `2×2` folder-composite thumbnails and all `Grid`/`Tiles`/`Details` icons are now decoded strictly off the UI thread (`Visible`-priority async jobs, cache-first); missing thumbnails paint a vector placeholder and repaint when ready — the UI never blocks on `IThumbnailProvider`/WIC or the thumb worker's named-pipe RPC (1500 ms / 450 ms timeouts) anymore.
- **Stability on every folder navigation (\"crashes / stops responding on every folder\"):** fixed a data race where the lazy folder-size background thread wrote directly into the unfiltered/visible item lists and panes (concurrent with UI-thread render); sizes now travel through a mutex-guarded pending map stamped on the UI thread. Background completions (thumbnails, folder sizes, checksums, duplicate scans, settings re-apply) now post a paint-only message instead of the `FS_CHANGED → refresh_current()` path that **re-enumerated the current directory on every single event** (search results were silently discarded the moment they arrived; 40 thumbnail completions = 40 full folder reloads). `WM_EXPSTRAP_FS_CHANGED` (real file-system events) now also drains pending folder sizes.
- **Quick Access used hardcoded `C:\Users\<user>\<Folder>` joins (broken for redirected/OneDrive-KFM/custom-drive/localized folders):** `resolve_shell_uri` now resolves `shell:Desktop|Downloads|Documents|Pictures|Music|Videos|Profile|AppData|LocalAppData|Startup` via `SHGetKnownFolderPath` with an `HKCU\...\User Shell Folders` registry fallback — the same known-folder logic Quick Access links already used — and `resolve_address_input` falls back to the real profile known folder instead of `C:\Users\Default`.
- **File picker: results are now delivered to modern common-item dialogs** — `WM_SETTEXT` cannot reach DirectUI filename controls, so delivery used to be a no-op (empty filename confirmed). The picker now sets the value via UI Automation (`IUIAutomationValuePattern::SetValue`, Edit then ComboBox→Edit) with the classic `ComboBoxEx32 → Edit` path kept for legacy dialogs; if neither works the native dialog is restored untouched (exit code `44`) instead of confirming an empty filename.
- **`expstrap-fdt.dll` (Method 2):** the IAT detour's chained originals (`GetOpenFileNameW` / `GetSaveFileNameW` / `CoCreateInstance`) are resolved via `GetProcAddress` **before** any module's IAT slot is repointed, eliminating the race where a detour could observe a null original and drop the call.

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
