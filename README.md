# expstrap

fast, lightweight, portable windows explorer replacement (`0.0.1-alpha`).

![expstrap cold start](docs/screenshots/cold-start.gif)

---

## what it is

`expstrap` is a native, zero-bloat file manager for windows 10 and windows 11 (`x64` / `arm64`). it opens straight to your home page in under 50 ms, renders 10,000+ file folders instantly with hardware-accelerated virtualization, shows your real windows shell context menu alongside your own custom commands in under 30 ms, and never writes to the registry or asks for admin rights.

- **tabs + dual-pane** (`ctrl+t`, `ctrl+w`, `ctrl+tab`, `f3`)
- **address bar** with breadcrumbs, editable path (`f4` / `ctrl+l`), `%env%`, `shell:`, and autocomplete
- **real windows context menu + custom json layer** (`expstrap/data/contextmenu.json`)
- **safe native file operations** via `ifileoperation` with progress, conflict resolution, `\\?\` long paths, zip/unzip, sha256, and undo (`ctrl+z`)
- **instant search + live preview pane** (images, text, audio/video metadata, markdown via plugin, folder sizes)
- **13 built-in themes** (`default`, `amoled`, `windows-xp`, `windows-98`, `windows-7-aero`, `macos-like`, `cyberpunk`, `crt-terminal`, `paper`, `nord`, `gruvbox`, `ember`, `deep sea`)
- **plugin system + command palette** (`ctrl+k` / `ctrl+shift+p`)

---

## run portable

1. download `expstrap-0.0.1-alpha-win-x64.zip` from [releases](https://github.com/cr2w/expstrap/releases).
2. extract anywhere (usb stick, user folder, secondary drive — no installer, no admin).
3. double-click `expstrap.exe`.

all settings, themes, custom context menu items, cache, plugins, and rotating logs stay inside `expstrap/data/` right next to `expstrap.exe`.

---

## build from source

requires cmake 3.24+, ninja, and a c++20 windows toolchain (msvc 2022+ or clang/zig targeting `x86_64-windows`).

```powershell
python scripts/build.py --release --package
```

see [`docs/decisions/0001-tech-stack.md`](docs/decisions/0001-tech-stack.md) and [`docs/perf.md`](docs/perf.md) for architecture and benchmark details.

---

## themes

drop any `.json` theme file into `expstrap/data/themes/` or use the built-in theme editor (`ctrl+k` -> `theme: open theme editor`). changes apply live across tabs, sidebar, file list, dialogs, and context menus. full schema in [`docs/themes.md`](docs/themes.md).

---

## custom context menu & plugins

- **context menu:** edit `expstrap/data/contextmenu.json` or open `edit context menu...` from any right-click menu. supports `{path}`, `{paths}`, `{dir}`, `{name}`, `{ext}`, `{selection_count}`, globs, and `run_as_admin`. details in [`docs/contextmenu.md`](docs/contextmenu.md).
- **plugins:** place `<name>/plugin.json` + `<name>.dll` into `expstrap/data/plugins/`. start from `samples/plugins/template/` and read [`docs/plugins.md`](docs/plugins.md).

---

## roadmap

- [x] `0.0.1-alpha` — core shell, tabs, dual-pane, `ifileoperation`, two-layer context menu, 13 themes, search, preview pane, plugins, portable release
- [ ] `0.0.2-alpha` — batch multi-rename regex tool, archive browsing without extraction, sftp/mtp virtual folders
- [ ] `0.1.0-beta` — optional arm64 binary in release matrix, customizable toolbar buttons, per-folder view templates

---

## license

mit — see the `license` file in the repository root.
