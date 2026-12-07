# Changelog

All notable changes to `expstrap` will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.0.1-alpha] - 2026-12-07

### Added
- Native C++20 Win32 + Direct2D/DirectWrite + WIC single-binary Windows Explorer replacement (`expstrap.exe`) with zero external runtime dependencies.
- Immediate-open Home page (<50 ms cold start) with quick access, drives with free-space bars, pinned favorites, recent folders, and non-blocking first-run setup overlay.
- Tabbed browsing (`Ctrl+T`, `Ctrl+W`, `Ctrl+Tab`, drag-reorder, duplicate tab) and dual-pane split toggle (`F3`).
- Hybrid breadcrumb + editable path address bar (`F4` / `Ctrl+L`) with `%ENV%` expansion, `shell:` / `::{CLSID}` resolution, history, and filesystem autocomplete.
- Collapsible left sidebar tree with Quick Access, Pinned Folders, Drives (with free-space indicators), Network Locations, and Recycle Bin.
- Virtualized file listing supporting Details, List, Grid, and Tiles views with configurable/persisted columns, multi-column sorting, folders-first toggle, box-select, keyboard navigation, inline `F2` rename, `FileSystemWatcher` (`ReadDirectoryChangesW`) live refresh, and lazy disk-cached WIC thumbnails.
- Full `IFileOperation` COM file operations (copy, move, delete to Recycle Bin or permanent `Shift+Delete`, rename, new folder/file) with custom themed progress dialog, conflict handling, undo stack (`Ctrl+Z` / `Ctrl+Y`), `\\?\` long-path support, OLE drag-and-drop, `CF_HDROP` clipboard, built-in ZIP compress/extract, lightweight Properties dialog with native fallback, and `BCrypt` SHA-256 checksum calculation.
- Search bar per tab backed by the Windows Search index (OLE DB `SystemIndex`) with automatic background recursive enumeration fallback and filter query syntax (`*.ext`, `size:>1mb`, `modified:today`, `kind:image`).
- Live Preview pane for images (PNG, JPG, GIF, WebP, SVG, BMP, ICO, TIFF), text with encoding detection, audio/video metadata, async folder item/size summary, and plugin-contributed previews.
- Two-layer fast custom context menu (<15 ms typical):
  - Layer A: real Windows shell menu extraction via `IShellFolder::GetUIObjectOf` -> `IContextMenu` (`IContextMenu2`/`IContextMenu3`) with registry static-verb fallback (`HKCR\*\shell`, `Directory\shell`, `Directory\Background\shell`) and shell icons.
  - Layer B: user-editable `expstrap/data/contextmenu.json` with placeholders (`{path}`, `{paths}`, `{dir}`, `{name}`, `{ext}`, `{selectionCount}`), glob/target matching, `runAsAdmin`, auto-detected defaults (Notepad++, Windows Terminal, VS Code, Copy SHA-256, Open in Explorer, Copy Path), and built-in GUI Context Menu Editor.
- JSON theme engine with live preview, built-in Theme Editor, and 13 shipped themes: `default`, `amoled`, `windows-xp`, `windows-98`, `windows-7-aero`, `macos-like`, `cyberpunk`, `crt-terminal`, `paper`, `nord`, `gruvbox`, `expstrap-original-1` ("Ember"), and `expstrap-original-2` ("Deep Sea").
- Stable C ABI + C++ wrapper plugin architecture (`Expstrap.Plugin.Abstractions`) with fault isolation and per-call menu timeouts, plus `template`, `sample-columns` (line count), and `sample-preview` (Markdown preview) sample plugins.
- Fuzzy Command Palette (`Ctrl+K` / `Ctrl+Shift+P`), multi-window (`Ctrl+N`), always-on-top toggle, optional global summon hotkey, rotating structured logs (`expstrap/data/logs/`), and crash-safe unhandled exception recovery dialog.
