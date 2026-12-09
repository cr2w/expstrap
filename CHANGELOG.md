# Changelog

All notable changes to `expstrap` will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.0.7] - 2026-12-09

Stable release. The 0.0.6 feedback batch continued and closed out: Adaptive Studio (live whole-app theme from any seed), the remade Advanced token editor, per-folder memory of sort/filter/view, custom sidebar groups, Home-page customization, and the final removal of the floating Quick View window. Windows runtime behavior is not fully smoke-tested — items marked “implemented” ship without manual verification.

### Added
- **Adaptive Studio (Appearance → Adaptive Theme + Theme Editor → Adaptive):** pick any seed color (swatches, SV-square + hue strip, or typed hex/RGB) and every open window repaints live as you drag. Variant chips (Auto / Light / Dark) select the preset; Save commits `adaptiveSeedHex` / `adaptivePreset` to `settings.json`. Adaptive derives the full palette with OKLCH and ships as its own Appearance section.
- **Per-folder memory (§3.8):** the sort column + direction, quick filter and view mode (details/list/grid/tiles) are remembered per folder and restored on re-entry. LRU-capped at 200 folders in `settings.json` (`folderMemory`); the legacy `perFolderFilters` map migrates automatically on first load. `behavior.remember_filter` renamed semantically to *Remember Folder State* (same setting key).
- **Custom sidebar groups (Settings → Appearance → Custom Groups):** create your own sidebar groups — rename inline, cycle a built-in vector icon (or none — no external image files), pin any folders via the folder picker, reorder, hide/show (Appearance), delete. The Manage panel (`Custom Groups → Manage…`) does everything in place; collapse state, visibility, icon and pinned paths persist in `settings.json` (`customSidebarGroups`).
- **Home page customize:** a `Customize` button on the Home page opens the card customizer — tick to show/hide quick-access cards, arrows reorder them, `Reset to default` restores the factory layout. Order + hidden set persist in `settings.json` (`homeCardOrder` / `homeHiddenCards`).
- **Advanced Theme Editor remake:** HSV picker (SV-square + hue strip), hex and per-channel R/G/B fields with Tab cycling (hex → R → G → B), and a scrollable, clipped token list (mouse wheel) instead of the unscrollable 2-column grid.
- **Theme gallery cards:** each saved theme renders its live sample with its own font (semi-bold cache) and button radius / border width / bevel from the palette’s metrics.
- **Type-to-search / Backspace latch:** plain-printable characters start incremental search only when nothing else claims them; after any search activity, Backspace deletes search text (never ascends the folder) until you leave the search box.

### Changed
- **Quick View window removed for good:** the floating preview window is deleted — the right-hand Info/Preview panel IS the preview (folder tree, scrollable/selectable/copyable text, zoomable images, audio/video transport). `Space` toggles the panel; `view:quick_view` / `file:quick_view` command ids remain as deprecated aliases that pin and open the panel.
- **Sort menu write-through:** choosing a sort column/direction from the toolbar menu or `view:details|list|grid|tiles` commands now counts as a per-folder memory touch (along with folder-size sort).
- **IFEO toggle (Integration → system-wide explorer redirect):** the UAC consent prompt now appears only when the HKLM state actually has to change; enabling/disabling when the registry already agrees is a no-op with an explanation in the banner. (IFEO is machine-wide by Windows design — the admin helper and UAC stay.)
- **Dwell-to-navigate:** hold ≥880 ms shows the "Open …" label; auto-entry fires at 1100 ms (was 750 ms).
- **Version strings & packaging:** `0.0.7` everywhere (CMake project, resources, `--version`, About descriptor, portable packaging, README, CI fallback).

### Fixed
- **Theme Editor → Advanced:** token rows painted underneath the pinned Live Preview strip because the 2-column grid overflowed its bounds — the list is now clipped to its own scroll viewport.
- **Press-feedback flash:** accent fill blooms and fades (0.34·k alpha, k = clamp(1 − t/0.28)); no border ring.
- **Stale Quick View declaration** in `MainWindow.hpp` (`render_quick_view_popup`) removed — the window does not exist anymore.

### Notes
- **Real screenshots** for the README are still pending (no capture environment in the build sandbox).
- Windows runtime is not fully smoke-tested; the file-op error handoff (§9), submenu expansion (§19), drag & drop visuals (§5), IFEO elevation flow and the new Custom Groups / Home Customize panels in particular need a real-machine pass.
- Stable channel (`releases/latest`) points at this release; the pre-release channel remains separate.

## [0.0.6] - 2026-12-09

The 18-point feedback batch (plus the context-menu submenu regression fix). Rename editor, type-to-search, drag & drop, filter persistence, sorting, Theme Editor remake with icon recoloring, exact file-op errors, native shell verbs in the menu, Quick View upgrades, pinned-folder shortcuts, and the updater temp-dir cleanup. Windows runtime behavior is not fully smoke-tested — items marked “implemented” ship without manual verification.

### Added
- **Inline rename editor v2:** proper one-time rename flow — a small in-place input with real caret movement, mouse-drag text selection, double-click word select, codepoint-safe Backspace (Cyrillic/CJK safe), and no more “deletes half a letter”.
- **Type-to-search rule:** plain Space no longer starts search (Space opens Quick View as documented); any other character — letters, digits, symbols — begins incremental search.
- **Visible drag & drop:** reworked drag visuals (ghost tile + drop-target highlight + target-folder badge) and dwell-to-navigate — hovering a folder row (or Home card) for ~750 ms while dragging descends into it.
- **Per-folder filter persistence:** the active filter is remembered per folder and restored on re-entry (`behavior.remember_filter`).
- **Sort menu:** the bar-chart button opens a file-sorting dropdown with matching icons; optional toggleable column headers.
- **Recolorable icons (Appearance):** new toggle to paint file/folder/archive/drive/sidebar glyphs with one color — either derived from the active theme accent or a custom hex (inline free-text editor). New settings: `appearance.icon_recolor`, `appearance.icon_color_src`, `appearance.icon_color_hex`.
- **Themes folder refresh button (Appearance + Theme Editor):** picks up user-imported `*.json` themes dropped into `expstrap/data/themes/` without restarting.
- **Inline free-text setting editor (§1.5):** Text-kind settings (e.g. Custom Icon Color) are now genuinely editable — click the field, type, Enter commits, Esc cancels, click-away commits. (Previously the control was inert — a dead click.)
- **In-App Theme Editor remake:** segmented Simple/Advanced control, quick-pick OKLCH seed swatches (one click derives the full palette), per-token color swatches in Advanced mode, richer live-preview mini chrome (traffic dots, selected/hover rows, swatch strip), accent brand stripe.
- **Quick View — folders:** the preview pane renders a real file tree of the folder's contents.
- **Quick View — text files:** right pane is scrollable; text is selectable and copyable (Ctrl+C).
- **Pin your own folders:** drag a folder onto the Pinned sidebar group, or right-click → Pin to Quick Access (folders only).
- **Context menu — native verbs surfaced:** when the out-of-process extractor can't provide a verb, expstrap merges the user's registered shell verbs (Run as administrator, 7-Zip, Open as administrator, …) instead of shadowing them. Exact command lines are shown before activation when a verb looks untrusted.
- **File-operation failure reasons (§9):** every failure now carries the real underlying reason from the shell/COM/Win32 layer; when the reason is genuinely unknown, expstrap says the app is unstable for that operation and offers to hand the operation off to the default Windows GUI (IFileOperation) instead of failing silently.
- **Update channels (About tab):** the in-app updater is now split into **Stable** (GitHub `releases/latest` — never a pre-release) and **Pre-release** (newest non-draft release, unstable builds included). The About tab shows both as a segmented control with a warning line on the pre-release channel; switching re-checks immediately and persists (`updateChannel` in settings.json).

### Fixed
- **Context-menu submenus (7-Zip, Send To) never opened:** lazy submenus were harvested but `expand_lazy_submenu` was never called — submenus now expand on hover dwell and before click-through decisions.
- **Cancelled drag / drop-back created “Copy of …”:** same-folder drops are now a no-op.
- **Scrollbar couldn't be dragged:** the right-side scrollbar thumb now supports press-and-drag (mouse capture until release).
- **Update flow temp litter:** after an in-app update completes, the temp download folder is cleaned up.
- **Backspace split multi-byte UTF-8** in the search box, settings search, palette, address bar, multi-rename fields, and the Theme Editor (name/seed/token) — all now codepoint-safe.
- **Theme Editor status/save clobbering:** refresh in the editor now reports the loaded theme count; Save never overwrites built-in theme ids.
- **Settings audit:** fixed the Text-kind control dead-click; `appearance.icon_color_hex` and siblings now round-trip (catalog ↔ AppSettings ↔ JSON) and reset cleanly.
- **Theme Gallery count** is no longer hardcoded (shows the actual number of loaded themes).

### Changed
- **Version strings & packaging:** `0.0.6` everywhere (CMake project, resources, `--version`, About descriptor, portable packaging, README, CI fallback).
- **Appearance section:** card layout polish, refresh-themes action, inline text editing for free-text settings.

### Notes
- **Real screenshots** for the README are pending (no capture environment in the build sandbox) — README body remake ships with the next release once captures are available.
- Windows runtime is not fully smoke-tested; file-op error handoff (§9), submenu expansion (§19) and drag & drop visuals (§5) in particular need a real-machine pass.

## [0.0.5.5] - 2026-12-08

Bundles every pending post-0.0.5 change; published as the **Latest** release (not flagged pre-release — GitHub reserves the Latest badge for non-prereleases) to validate the in-app updater end-to-end. Windows runtime behavior is not fully smoke-tested.

### Added
- **Single instance:** relaunching `expstrap.exe` (or `Win+E` / the `explorer.exe` shim) forwards the requested folder to the already-running instance via `WM_COPYDATA` instead of stacking a second tray icon.
- **Toolbar filter menu:** the third toolbar button now opens a funnel-glyph filter menu for the active view.
- **Retry as Administrator** on file-op failures (drag & drop, deletes, moves): UAC-elevated `SHFileOperationW` recycle-bin delete / coordinator copy & move (120 s wait, not undoable). External drops show a target badge with the destination folder.
- **Type-to-search parity:** typing in the file list now routes through the same three-tier recursive search (live walk / Everything / Windows index) as the Search box — same scope, result cap, and settings.
- **In-app Theme Editor:** Simple mode (one seed color → OKLCH-derived Light/Dark palettes) and Advanced mode (2-column grid of every palette token) with live status, Save / Save & Apply into `expstrap/data/themes/`, and themes-folder refresh (`Refresh Themes Folder`).
- **Adaptive is a single submenu** (Auto / Light / Dark from your seed) — one Adaptive entry, no preset pairs.

### Fixed
- **Settings modal blocker:** overlay input gating so hover/clicks can't leak through Settings (or any overlay) into the file list behind it.
- **IFEO UAC decline:** cancelling or timing out (30 s) on the Administrator prompt no longer stamps settings/registry values — the IFEO toggle no longer reverts on next launch.
- **Settings is density-aware:** the Settings window honors `appearance.density` (compact / cozy / spacious) — rail rows, descriptor rows, and control insets scale with the preset.
- **Search results location column:** results show the containing folder.

### Changed
- **Version strings & packaging:** `0.0.5.5` everywhere (CMake project, resources, `--version`, About descriptor, portable packaging, README).

### Notes
- The **Latest release** pointer (`releases/latest`) was moved to `v0.0.5.5`, so the in-app updater offers the update from `v0.0.5`. Update from Settings → About or the startup toast.

## [0.0.5] - 2026-12-07

"Finish the job." Update system, file-dialog reliability, first-run rework, and the 0.0.4 polish backlog. **Windows runtime is verified by CI build + portable packaging only — manual smoke test still owed** (file-dialog delivery and DirectUI InvokePattern paths in particular need real-world testing on Windows 10 & 11).

### Added
- **GitHub update check + in-app updater (§3):** one-time background check for a new GitHub release on startup (`updates.auto_check`, Settings → General, on by default); About section shows the live version and an update card (release notes excerpt, **Download Update**, **Restart to apply**); snooze/dismiss toast (bottom-right, one-time per tag, suppressed while modal overlays are open); portable zip downloads straight from the release assets (WinHTTP), swaps `expstrap.exe`, and relaunches. `Ctrl+Shift+A` is now **Always-on-Top** and `Ctrl+Shift+T` reopens the last closed tab (the chord used to be documented for both — ambiguous). The seeded `keybindings.json` now also binds `Ctrl+Shift+A`, `Ctrl+Shift+T`, `Ctrl+Shift+B`, `F6`, `Alt+Space`.
- **Archive previews:** `.zip` / `.7z` / `.tar` / `.tar.gz` / `.rar` now show their table-of-contents in the Info Panel (format, entry count, uncompressed size, first 40 entries, `[dir]` markers) plus the double-click-to-browse hint — instead of a hex dump.
- **Application previews:** `.exe` / `.dll` / `.msi` / `.lnk` now show version info pulled via `GetFileVersionInfo` (File Version, Description, Product, Company, Copyright) plus type/size/location — instead of a hex dump.
- **"All Settings" page (§16):** Settings now opens with a synthetic **All Settings** tab listing every setting from every section (the search placeholder and rail hint count real sections); search and per-section filtering bypass it. Layout/rail/scroll math updated for 13 rail entries.
- **Preview-pane audio transport:** audio files in the Info Panel get play/pause + mute + volume wired to the same MCI engine as Quick View; the panel reads the target file path for media playback.
- **Adaptive theme variants (`appearance.adaptive_preset`):** `"auto"` (default) now derives light or dark from the Windows `AppsUseLightTheme` personalization setting at theme-build time; both variants are generated from the same seed color. New values: `auto`, `dark`, `light`, `high-contrast`.
- **First-Run Quick Setup reworked:** 500×430 themed card; header shows the running version (`EXPSTRAP_VERSION`) with a "zero telemetry · everything stays in `data/` next to expstrap.exe" line; section 1 theme chips (Ember / Deep Sea / Paper / Nord / Win XP / Adaptive); section 2 start-location chips (Home / Downloads / Documents / C:\); section 3 per-user **Explorer Replacement** master toggle (HKCU-only, no admin — drives `default_file_manager_per_user` + Win+E / folder double-click / verb, same as Settings) plus the Native Shell Extensions toggle; footer points to `Ctrl+,` for everything else.
- **View picker (item 13):** the two top-right "View" buttons are now ONE View button whose icon reflects the active pane's view mode; it opens an anchored picker menu (Details / List / Grid / Tiles) with vector glyphs and accent highlighting of the current mode. Closes on outside click or `Esc`.
- **Dual-pane focus UX (item 20):** the focused pane now draws a 2px accent outline (unfocused panes draw a 1px border) when dual-pane is on; `F6` switches pane focus; `view:focus_pane` command in the Command Palette; documented in `docs/keybindings.md`.
- **Press feedback (item 21):** while a mouse button is held over any control, it paints a translucent darken + accent stroke so every button confirms the press (hold-to-show, released on `WM_LBUTTONUP`).
- **Permanent-delete confirmation is a dedicated overlay (§confirm):** `ConfirmPermanentDelete` — themed dialog listing the exact paths; Esc/Enter, drawn by the app instead of a VM-only stub. Honors `behavior.confirm_perm_del` and `behavior.multi_del_thresh`.
- **`keybindings.json` is honored (was write-only before):** the file is loaded at startup and every chord in it dispatches to its `commandId` (user rebinds actually work now). Seeded chords are the entries of `KeybindingSpec::default_keybindings()` — tabs (`Ctrl+T`/`Ctrl+W`/`Ctrl+D`/`Ctrl+Shift+T`), `F3`/`F6`, `Space`, `Alt+Space`, `Ctrl+Shift+B`, `Ctrl+Shift+A`, `Ctrl+K`, `Ctrl+,`, `Ctrl+Shift+R`, `Ctrl+Shift+I`, `Ctrl+Shift+N`, `Ctrl+Shift+C`, `Alt+Enter`. `Ctrl+Shift+P`, `Ctrl+Tab`, `Ctrl+1..9` and the rest stay hard-wired. Chords bound in the file shadow the built-in for that chord; removing a chord from the file unbinds it (built-ins that are never in the file — `F2/F4/F5/Delete/Ctrl+R/Ctrl+F`, arrow navigation — are unaffected); text fields and modals are never captured. Command-id aliases (`view:toggle_info`, `view:quick_view`, `edit:palette`, …) route to the real implementations — including `handle_spacebar_shortcut`, so the Space chord respects `behavior.space_action`. `Alt+Space` (Quick View) and `Alt+Home`, `Alt+P` (Preview Panel), `Ctrl+H` (hidden files) now work; the latter three were documented but unwired.

### Fixed
- **Settings never saved on some installs ("settings reset on every launch"):** the portable data directory is now picked dynamically — `expstrap/data/` next to `expstrap.exe` when writable, otherwise `%LOCALAPPDATA%\expstrap\data`. Failed settings writes now log an `ERROR` instead of vanishing silently.
- **Settings controls with side effects did nothing:** Integration toggles (explorer replacement, file-dialog interception, IFEO, Always-on-Top), theme changes and icon-set changes now route through the ViewModel's `apply_setting_*` paths, so the actual registry/theme/preview side effects run — previously only the catalog value was written.
- **Open/Save dialog interception (Method 1) — delivery overhaul (item 8):**
  - **Modern DirectUI common-item dialogs have no reachable IDOK descendant**, so Open/Save was misclassified as Open (Save dialogs launched the Open picker; the `save-only` scope filtered saves out entirely). Classification now falls back to the dialog **title** ("Save As" / "Відкрити" / "Speichern" …) when the button is unreachable, then to the filter line; button captions are still preferred for classic comdlg32 dialogs.
  - **Confirm was never delivered to modern dialogs:** after UIA `ValuePattern::SetValue` wrote the filename, the code pressed `WM_COMMAND IDOK` — which DirectUI dialogs ignore, leaving the hidden native dialog stuck (host blocked forever, exit code `42` reported anyway). The picker now presses OK via UI Automation **`InvokePattern`** on the Button whose name matches the action (falling back to the single non-Cancel button). If the button can't be invoked, the native dialog is un-hidden and exit `44` is reported instead of confirming nothing.
  - **Cancel stranded modern dialogs the same way** (`WM_CLOSE` is ignored): Cancel is now delivered via UIA `InvokePattern` on the Cancel-named button; on failure the native dialog is un-hidden and `44` is reported. Classic dialogs keep `WM_COMMAND IDCANCEL`.
  - `classify_dialog_kind` (title/caption/filter combined classifier) is unit-tested. See [`docs/file-picker.md`](docs/file-picker.md) for the updated delivery model.
- **Space bar behavior:** Space toggles the right Info/Preview panel by default (respecting search focus / rename / `behavior.space_action`); typing a literal space while a search box has focus is unaffected. **Middle-click Quick View removed** — middle-click on a file row now only selects it (the `behavior.middle_quick_view` setting is gone); the Info Panel empty-state hint reflects `behavior.space_action` instead of claiming "Space = Quick View".
- **Search box:** top search searches live on every keystroke/backspace (Enter still forces a search + unfocuses); it no longer renders a stray `?` prefix — shows the actual query with a caret.
- **Sidebar section collapse** (chevron) persists via `sidebar.json` `toggle_group_collapsed` (creates the group entry when missing) and is re-merged on every rebuild — sections no longer spring back open.
- **Dead code removed (item 2/15):** unreachable Themes-button dispatch and dead `ThemeButton` / `ChromeSystemMenu` / `ViewGridBtn` / `DualIconBtn` / `SettingsGearBtn` enum entries; View "cycle" button replaced by the View picker; dead `_wgetenv_s` fragment; `Expstrap.Shell.Tests` covers the new dialog classifier (13 sections in the Settings rail, "All Settings" filter behavior).
- **Version strings & packaging:** `0.0.5` everywhere (CMake project, resources, `--version`, About descriptor, portable packaging + README).

### Notes
- The Open/Save dialog interception remains **EXPERIMENTAL and off by default**. The delivery rewrite (UIA `InvokePattern`) is unverifiable outside a Windows runtime — please smoke-test on Windows 10 & 11 (see the manual verification matrix in [`docs/file-picker.md`](docs/file-picker.md)) before daily-driving it. Elevated (admin) hosts are still not interceptable via Method 1 (UIPI); Method 2 (injection) remains available for those — elevated apps simply get native dialogs.
- Method 2 (`expstrap-fdt.dll`) is unchanged by this release.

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
