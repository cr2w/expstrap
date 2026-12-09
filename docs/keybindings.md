# Keyboard Shortcuts (`docs/keybindings.md`)

`expstrap` matches standard Windows Explorer shortcuts while adding power-user navigation and tab controls.

Chords listed here are the defaults. The ones seeded into `expstrap/data/keybindings.json` (tabs, sidebar, dual-pane, always-on-top, quick view, settings, multi-rename, palette) are rebindable there — the window loads the file at startup and a matching chord executes the command (conflicts are detectable with `KeybindingSpec::find_conflicts`). Everything else is built-in. Note: there is no in-app keybinding editor UI yet — edit the JSON by hand; there is no UI-driven conflict check, so don't bind the same chord twice.

| Shortcut | Action |
|---|---|
| `Ctrl+T` | Open new tab |
| `Ctrl+W` | Close active tab |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Cycle next / previous tab |
| `Ctrl+D` | Duplicate current tab |
| `Ctrl+N` | Open new `expstrap` window |
| `F3` | Toggle Dual-Pane split view |
| `F6` | Switch focus between the two dual-pane panes (accent outline marks the focused pane) |
| `F4` / `Ctrl+L` | Toggle Address Bar between Breadcrumbs and Editable Path mode |
| `Tab` *(in Address Bar)* | Accept top path / history autocomplete suggestion |
| `Ctrl+F` | Focus per-tab Search bar (`*.png size:>1mb modified:today`) |
| `Ctrl+K` / `Ctrl+Shift+P` | Open fuzzy Command Palette |
| `Alt+Left` | Navigate Back |
| `Alt+Right` | Navigate Forward |
| `Alt+Up` / `Backspace` | Go up to parent directory |
| `Alt+Home` | Go to Home page |
| `Enter` | Open selected file or enter selected folder |
| `Ctrl+Enter` | Open selected folder in a new tab |
| `F2` | Inline rename selected item |
| `F5` | Refresh current folder & drive space indicators |
| `Ctrl+C` | Copy selected items to clipboard (`CF_HDROP`) |
| `Ctrl+X` | Cut selected items to clipboard |
| `Ctrl+V` | Paste items from clipboard via `IFileOperation` |
| `Ctrl+Shift+C` | Copy full path(s) as text |
| `Ctrl+Shift+N` | Create new folder |
| `Delete` | Move selected items to Recycle Bin |
| `Shift+Delete` | Permanently delete selected items |
| `Ctrl+Z` / `Ctrl+Y` | Undo / Redo last file operation |
| `Ctrl+A` | Select all items in active pane |
| `Alt+Enter` | Open Properties dialog (with native System Properties button) |
| `Alt+P` | Toggle right-hand Preview Pane |
| `Ctrl+Shift+B` | Toggle left Sidebar tree |
| `Ctrl+H` | Toggle hidden files visibility |
| `Alt+Space` | Toggle the right Info/Preview panel for the selection (same as Space by default) |
| `Ctrl+Shift+A` | Toggle Always-on-Top window pin |
| `Ctrl+Shift+T` | Reopen closed tab |
| `Win+Shift+E` *(optional)* | Global summon hotkey (off by default; toggle in `settings.json`) |
| `Esc` | Dismiss open context menu, overlay, inline rename, or clear selection |
