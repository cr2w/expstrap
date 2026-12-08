<p align="center">
  <img src="docs/assets/expstrap-logo.png" width="96" height="96" alt="expstrap — orange folder logo" />
</p>

<h1 align="center">expstrap</h1>

<p align="center">fast, lightweight, portable windows explorer replacement (`0.0.5.5`).</p>

## what it is

`expstrap` is a native, zero-bloat file manager for windows 10 and 11 (`x64` and `arm64`). it opens straight to your home page in under 50 ms, renders huge folders instantly with hardware-accelerated direct2d virtualization, isolates thumbnails and third-party shell codecs inside `expstrap-thumbsvc.exe`, and stores everything portably inside `expstrap/data/` — zero mandatory registry writes.

## features

- **borderless window chrome** — unified tab bar, aero snap, windows 11 snap layouts, per-monitor dpi v2, optional mica/acrylic backdrop
- **out-of-process crash isolation** — shell extensions and codecs run inside `expstrap-thumbsvc.exe` over named pipes (3 s timeout, exponential backoff)
- **cascading multi-level submenus** — real windows shell extensions plus recursive `"items"` in `expstrap/data/contextmenu.json`
- **full settings window (`ctrl+,`)** — 100+ searchable settings across 12 sections, rebindable chords via `keybindings.json` (conflict detection built in), opt-in reversible explorer replacement (`hkcu` + one-click restore)
- **batch multi-rename (`ctrl+shift+r`)** — live preview, regex capture groups, conflict guard, full `ctrl+z` undo
- **virtual archive & remote browsing** — open `.zip`, `.7z`, `.tar`, `.tar.gz`, `.rar` inline; `sftp://` and `mtp://` device folders
- **rich preview & quick view (`spacebar`)** — playing audio/video via windows mci, zoomable images, audio waveform, pdf, fonts, archives
- **16 hand-crafted themes + adaptive oklch theme** — ember, deep-sea, paper, terminal, windows-xp, windows-98, windows-7-aero, macos-classic, nord, gruvbox-dark, catppuccin-mocha, solarized-dark, tokyonight, amoled, workbench, dusk — plus a one-color oklch adaptive theme and an in-app theme editor
- **drag & drop both ways** — drop files into the open folder (hdrop + cid@7-zip/shell pidl arrays), drag files out to explorer/7-zip/browsers
- **type-to-search** — just start typing in the file list to filter instantly

## run portable

1. download `expstrap-0.0.5.5-win-x64.zip` or `expstrap-0.0.5.5-win-arm64.zip` from [releases](https://github.com/shipri/expstrap/releases).
2. extract anywhere — no installer, no admin.
3. double-click `expstrap.exe`.

settings, themes, keybindings, folder templates, custom context menu items, cache, plugins, and logs stay inside `expstrap/data/` next to `expstrap.exe`.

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
- [`docs/crash-recovery.md`](docs/crash-recovery.md) and [`docs/perf.md`](docs/perf.md)

## customize

- **themes** — drop any `.json` theme into `expstrap/data/themes/`, or open `settings -> appearance` (`ctrl+,`). gallery: [`docs/themes.md`](docs/themes.md).
- **context menu** — edit `expstrap/data/contextmenu.json` (nested `"items"`, `{path}`, `{paths}`, `{dir}`, `{name}`, `{ext}`, globs, `run_as_admin`). details: [`docs/contextmenu.md`](docs/contextmenu.md).
- **plugins** — place `<name>/plugin.json` + `<name>.dll` into `expstrap/data/plugins/`. details: [`docs/plugins.md`](docs/plugins.md).

## roadmap

- [x] `0.0.1-alpha` — core shell, tabs, dual-pane, `ifileoperation`, two-layer context menu, search, plugins, portable release
- [x] `0.0.2-alpha` — `expstrap-thumbsvc.exe` crash isolation, hardened previews, cascading submenus, borderless chrome, settings window, 14 themes, multi-rename, archive/remote browsing, `x64` + `arm64` portable releases
- [x] `0.0.5` — GitHub update check + in-app auto-update, preview pane audio transport, archive/app previews, single-view picker, reworked first-run setup
- [x] `0.0.4` — stable: experimental open/save dialog interception (ui automation, win10+11), zero-startup-index search, known-folder quick access, folder-view stability fixes
- [ ] `0.1.0-beta` — indexed content search, cloud provider status badges, multi-tab workspace profiles

## license

mit — see the `license` file in the repository root.
