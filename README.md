<p align="center">
  <img src="docs/assets/expstrap-logo.png" width="96" height="96" alt="expstrap — orange folder logo" />
</p>

<h1 align="center">expstrap</h1>

<p align="center"><strong>fast, lightweight, portable windows explorer replacement</strong> · native c++20 + direct2d · zero telemetry · <code>0.0.7</code></p>

<p align="center">
  <img src="docs/screenshots/cold-start.gif" width="640" alt="expstrap cold start — opens to the home page in milliseconds (capture from an earlier build)" />
</p>

<p align="center"><sub>cold start, captured on an earlier build — the 0.0.7 ui adds Adaptive Studio, custom sidebar groups and Home-page customization described below</sub></p>

## why expstrap

`expstrap` is a native file manager for windows 10 and 11 (`x64` and `arm64`) that behaves like the shell you already know and removes everything that makes explorer slow: shell-extension crashes, telemetry, heavy web layers and forced installers. it opens straight to your home page, renders enormous folders with hardware-accelerated virtualization, keeps third-party thumbnail codecs inside a crash-proof helper process, and stores every setting inside `expstrap/data/` next to the exe — zero mandatory registry writes, no admin rights, no uninstaller.

## highlights

### everyday flow
- **inline rename done right** — one-click or `f2`, small in-place input, caret movement, mouse-drag selection, double-click word select, multi-byte (cyrillic/cjk) safe editing
- **type-to-search** — just start typing in the file list; `space` toggles the info/preview panel (`spacebar` action), every other printable character starts an incremental search
- **tabs, dual pane & sessions** — groups, colors, pinning, reopen-closed (`ctrl+shift+t`), `ctrl+1..9` jump, `f3` split, named sessions
- **info / preview panel** — the right-hand panel renders a live preview (images, audio/video, pdf, fonts, archives, lrc); on folders it shows a real file tree; text and lyrics previews are scrollable and selectable/copyable; `space` toggles it
- **pin your own folders** — drag a folder onto the pinned sidebar group, or right-click → pin

### files & drag & drop
- **real drag & drop both directions** — drop into folders (hdrop + cid@ pidl arrays from 7-zip/shell), drag out to explorer/browsers, visible drag ghost, drop-target highlight with destination badge
- **dwell-to-navigate** — hold a drag over a folder for ~750 ms and expstrap descends into it, like explorer
- **no phantom copies** — same-folder drag-back/cancel never creates `Copy of …`
- **honest failures** — every file-operation error carries the real underlying reason; when the reason is unknown expstrap says so and hands the operation off to the default windows gui instead of pretending

### window, tabs & chrome
- **borderless chrome** — unified tab/caption bar, aero snap, windows 11 snap layouts, per-monitor dpi v2, rounded corners, optional mica/acrylic
- **in-place theme editor** — one oklch seed color → light and dark palettes, or edit every palette token live with swatches; saves never clobber built-ins
- **16 hand-crafted themes + adaptive** — ember, deep-sea, paper, terminal, windows-xp, windows-98, windows-7-aero, macos-classic, nord, gruvbox-dark, catppuccin-mocha, solarized-dark, tokyonight, amoled, workbench, dusk — plus the one-color oklch adaptive theme
- **recolorable icons** — paint every file/folder/archive/drive/sidebar glyph with one color (theme accent or your custom hex), toggleable
- **drag-to-customize toolbar & sidebar**, per-folder filter persistence, sort menu with icons, toggleable column headers

### system integration
- **opt-in explorer replacement** — per-user `hkcu` win+e and folder-open interception with one-click restore; zero admin required
- **context menu that respects yours** — native shell verbs (7-zip, run as administrator, …) are merged, not shadowed; cascading submenus just work (hover to open)
- **out-of-process crash isolation** — thumbnails/codecs run inside `expstrap-thumbsvc.exe` with timeouts and backoff
- **single instance** — relaunching `expstrap.exe` forwards the folder to the running window (`wm_copydata`)

### search & filters
- **three tiers** — instant cached walk, everything (if installed), windows index — all live in one search box and in type-to-search
- **everything filters** — per-folder remembered filters, sort by name/date/size/type/extension/attributes with icons

## run portable

1. download `expstrap-0.0.7-win-x64.zip` or `expstrap-0.0.7-win-arm64.zip` from [releases](https://github.com/shipri/expstrap/releases).
2. extract anywhere — no installer, no admin.
3. double-click `expstrap.exe`.

settings, themes, keybindings, folder templates, custom context menu items, cache, plugins and logs stay inside `expstrap/data/` next to `expstrap.exe`. updates are in-app: settings → about (`ctrl+,`) — pick the **stable** channel (latest published release only) or **pre-release** (unstable builds, separate from stable) — and the app cleans up its download temp folder after a successful update.

## screenshots

> real captures of the app are tracked in `docs/screenshots/` — the gallery lands as soon as captures are taken on a windows machine. no mockups here; everything shown is the real thing.

## build from source

requires cmake 3.24+, ninja, and a c++20 windows toolchain (msvc 2022+ or clang/zig targeting `x86_64-windows` / `aarch64-windows`).

```powershell
python scripts/build.py --release --package
pwsh scripts/verify-no-mojibake.ps1
```

docs:

- [`docs/decisions/0001-tech-stack.md`](docs/decisions/0001-tech-stack.md) — native c++20 + direct2d stack
- [`docs/decisions/0002-out-of-proc-thumbnails.md`](docs/decisions/0002-out-of-proc-thumbnails.md) — `expstrap-thumbsvc.exe` crash isolation
- [`docs/decisions/0003-custom-chrome.md`](docs/decisions/0003-custom-chrome.md) — borderless win32 chrome & snap layouts
- [`docs/decisions/0004-explorer-replacement.md`](docs/decisions/0004-explorer-replacement.md) — opt-in `hkcu` explorer replacement & rollback
- [`docs/decisions/0005-file-dialog-interception.md`](docs/decisions/0005-file-dialog-interception.md) — experimental open/save dialog interception
- [`docs/file-picker.md`](docs/file-picker.md) — file-dialog interception setup & safety model
- [`docs/crash-recovery.md`](docs/crash-recovery.md) · [`docs/perf.md`](docs/perf.md) · [`docs/screenshots/`](docs/screenshots/)

## customize

- **themes** — drop any `.json` theme into `expstrap/data/themes/` (settings → appearance → refresh themes, or the theme editor's refresh button). gallery: [`docs/themes.md`](docs/themes.md).
- **context menu** — edit `expstrap/data/contextmenu.json` (nested `"items"`, `{path}`, `{paths}`, `{dir}`, `{name}`, `{ext}`, globs, `run_as_admin`). details: [`docs/contextmenu.md`](docs/contextmenu.md).
- **plugins** — place `<name>/plugin.json` + `<name>.dll` into `expstrap/data/plugins/`. details: [`docs/plugins.md`](docs/plugins.md).

## settings

120+ settings across 14 sections (plus a synthetic **All Settings** page), all searchable (`ctrl+,`): general, appearance (33), behavior, file operations, context menu, preview, search, performance, plugins, integration, advanced and about. multi-byte safe text fields, choice dropdowns, inline editors, per-folder persistence where it matters.

## roadmap

- [x] `0.0.1-alpha` — core shell, tabs, dual-pane, `ifileoperation`, two-layer context menu, search, plugins, portable release
- [x] `0.0.2-alpha` — `expstrap-thumbsvc.exe` crash isolation, hardened previews, cascading submenus, borderless chrome, settings window, themes, multi-rename, archive/remote browsing, `x64` + `arm64` portable releases
- [x] `0.0.4` — experimental open/save dialog interception (ui automation, win10+11), zero-startup-index search, known-folder quick access
- [x] `0.0.5` — GitHub update check + in-app auto-update, preview pane audio transport, archive/app previews, single-view picker, reworked first-run setup
- [x] `0.0.5.5` — single-instance `wm_copydata` forwarding, toolbar filter menu, retry-as-admin on file-op failures, type-to-search unification, adaptive single-submenu, in-app theme editor v1
- [x] `0.0.6` — rename editor v2, drag & drop visuals + dwell navigation, per-folder filters, sort icons menu, theme editor remake, icon recoloring, exact file-op errors + windows-gui handoff, native verb merging (run as administrator / 7-zip), folder trees in the info panel, pinned folders (drag or right-click), updater temp cleanup
- [x] `0.0.7` — adaptive studio (live OKLCH seed → whole-app repaint, saved into settings), remade advanced token editor (SV-square + hue picker, hex & R/G/B fields, scrollable token list), theme cards render each palette's own font & button style, per-folder sort/filter/view memory (LRU, 200 cap), Quick View window removed (right panel owns the preview), custom sidebar groups (settings.json), Home-page card customize, type-to-search/backspace latch fixes, dwell-to-navigate tuning
- [ ] `0.1.0-beta` — indexed content search, cloud provider status badges, multi-tab workspace profiles

see [`CHANGELOG.md`](CHANGELOG.md) for the full per-release history.

## license

mit — see the `license` file in the repository root.
