# expstrap

fast, lightweight, portable windows explorer replacement (`0.0.3`).

![expstrap cold start](docs/screenshots/cold-start.gif)

---

## what it is

`expstrap` is a native, zero-bloat file manager for windows 10 and windows 11 (`x64` and `arm64`). it opens straight to your home page in under 50 ms, renders 10,000+ file folders instantly with hardware-accelerated direct2d virtualization, isolates thumbnails and third-party shell codecs inside `expstrap-thumbsvc.exe` so broken `.mp4` or `.lrc` handlers never crash your session, and stores everything portably inside `expstrap/data/` with zero mandatory registry writes.

- **custom borderless window chrome** (`wm_nccalcsize` + `wm_nchittest`) with unified tab bar, aero snap, windows 11 snap layouts, per-monitor dpi v2, and optional mica/acrylic backdrop
- **out-of-process crash isolation (`expstrap-thumbsvc.exe`)** over named pipes (3 s timeout + exponential backoff) plus shell-free `.lrc` synchronized lyric reader and single-instance `crash-*.log` diagnostics
- **cascading multi-level submenus** (<30 ms) for both real windows shell extensions (7-zip, git, tortoisesvn, `icontextmenu3`, `extendedsubcommandskey`) and recursive `"items"` in `expstrap/data/contextmenu.json`
- **full settings window (`ctrl+,`)** with 72+ searchable settings across 12 sections, customizable toolbar, keybinding editor with conflict detection (`keybindings.json`), and opt-in reversible explorer replacement (`hkcu` + one-click restore)
- **batch multi-rename (`ctrl+shift+r`)** with live preview, regex capture groups (`$1`, `${name}`), `{counter:03}`, `{date:yyyy-mm-dd}`, `{parent}`, case transforms, conflict guard, and full `ctrl+z` undo
- **virtual archive & remote browsing** — open `.zip`, `.7z`, `.tar`, `.tar.gz`, and `.rar` inline without extracting, plus `sftp://` and `mtp://` (`wpd`) device folders
- **rich preview & quick view (`spacebar` / middle-click)** — zoomable images, `.lrc` lyrics, `.mp4`/`.mkv`/`.webm` video frame + scrubber, 48-bar audio waveform, pdf, fonts, and archives
- **14 hand-crafted themes** (`ember`, `deep-sea`, `paper`, `terminal`, `windows-xp`, `windows-98`, `windows-7-aero`, `macos-classic`, `nord`, `gruvbox-dark`, `catppuccin-mocha`, `solarized-dark`, `tokyonight`, `amoled`)

---

## run portable

1. download `expstrap-0.0.3-win-x64.zip` or `expstrap-0.0.3-win-arm64.zip` from [releases](https://github.com/cr2w/expstrap/releases).
2. extract anywhere (usb stick, user folder, secondary drive — no installer, no admin).
3. double-click `expstrap.exe`.

all settings, themes, keybindings, folder templates, custom context menu items, cache, plugins, and rotating logs stay inside `expstrap/data/` right next to `expstrap.exe`.

---

## build from source

requires cmake 3.24+, ninja, and a c++20 windows toolchain (msvc 2022+ or clang/zig targeting `x86_64-windows` or `aarch64-windows`).

```powershell
python scripts/build.py --release --package
pwsh scripts/verify-no-mojibake.ps1
```

architecture decisions and benchmarks:
- [`docs/decisions/0001-tech-stack.md`](docs/decisions/0001-tech-stack.md) — native c++20 + direct2d stack
- [`docs/decisions/0002-out-of-proc-thumbnails.md`](docs/decisions/0002-out-of-proc-thumbnails.md) — `expstrap-thumbsvc.exe` named-pipe isolation
- [`docs/decisions/0003-custom-chrome.md`](docs/decisions/0003-custom-chrome.md) — borderless win32 chrome & snap layouts
- [`docs/decisions/0004-explorer-replacement.md`](docs/decisions/0004-explorer-replacement.md) — opt-in `hkcu` explorer replacement & rollback
- [`docs/decisions/0005-file-dialog-interception.md`](docs/decisions/0005-file-dialog-interception.md) — EXPERIMENTAL Open/Save dialog interception (no injection)
- [`docs/file-picker.md`](docs/file-picker.md) — file-dialog interception setup, safety model & verification matrix
- [`docs/crash-recovery.md`](docs/crash-recovery.md) and [`docs/perf.md`](docs/perf.md)

---

## themes, context menus & plugins

- **themes:** drop any `.json` theme into `expstrap/data/themes/` or open `settings -> appearance` (`ctrl+,`). full gallery in [`docs/themes.md`](docs/themes.md).
- **context menu:** edit `expstrap/data/contextmenu.json` (supports arbitrary nested `"items"` submenus, `{path}`, `{paths}`, `{dir}`, `{name}`, `{ext}`, `{selection_count}`, globs, and `run_as_admin`). details in [`docs/contextmenu.md`](docs/contextmenu.md).
- **plugins:** place `<name>/plugin.json` + `<name>.dll` into `expstrap/data/plugins/`. details in [`docs/plugins.md`](docs/plugins.md).

---

## roadmap

- [x] `0.0.1-alpha` — core shell, tabs, dual-pane, `ifileoperation`, two-layer context menu, search, plugins, portable release
- [x] `0.0.2-alpha` — `expstrap-thumbsvc.exe` crash isolation, `.lrc`/`.mp4` hardened previews, cascading submenus, custom borderless chrome, full `ctrl+,` settings, 14 hand-crafted themes, regex multi-rename, `.zip`/`.7z`/`.tar` + `sftp://`/`mtp://` virtual folders, `x64` + `arm64` portable releases
- [x] `0.0.3` — stable release: EXPERIMENTAL Open/Save file-dialog interception with UI Automation delivery for modern dialogs (`settings -> integration`, Windows 10+11, restores instantly on disable), standalone `--picker-hook` mode, crash-fail-safe hidden-dialog watchdog, zero-startup-index search, race-free lazy folder sizes, known-folder-aware Quick Access
- [ ] `0.1.0-beta` — indexed content search, cloud provider status badges, multi-tab workspace profiles

---

## license

mit — see the `license` file in the repository root.
