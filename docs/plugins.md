# Plugin System & ABI Reference (`docs/plugins.md`)

`expstrap` exposes a clean, stable C ABI (`EXPSTRAP_PLUGIN_ABI_VERSION = 1`) and header-only C++20 helpers in [`src/Expstrap.Plugin.Abstractions/include/expstrap_plugin.h`](../src/Expstrap.Plugin.Abstractions/include/expstrap_plugin.h). Because the boundary is pure C structs and function pointers, plugins can be written in **C++**, **C**, **Rust** (`cdylib`), or **C# NativeAOT** (`[UnmanagedCallersOnly]`).

---

## Plugin Folder Layout

Place each plugin inside `expstrap/data/plugins/<plugin-id>/`:

```text
expstrap/data/plugins/
├─ sample-columns/
│  ├─ plugin.json
│  └─ sample-columns.dll
└─ sample-preview/
   ├─ plugin.json
   └─ sample-preview.dll
```

### `plugin.json` Manifest

```json
{
  "id": "sample-columns",
  "name": "Line Count Column & Menu",
  "version": "0.0.1",
  "author": "expstrap",
  "description": "Adds a 'Lines' column for text/source files and a 'Copy Line Count' context menu action.",
  "assembly": "sample-columns.dll",
  "enabled": true
}
```

---

## Hook Points (`v0.0.1-alpha`)

Every plugin DLL exports a single symbol:

```c
EXPSTRAP_PLUGIN_API const ExpstrapPluginDescriptor* expstrap_plugin_query_v1(void);
```

`ExpstrapPluginDescriptor` supports six optional hook surfaces (set unused function pointers to `NULL`):

1. **Lifecycle (`on_startup` / `on_shutdown`):** Receives `const ExpstrapHostApi*` with callbacks for structured logging (`log`), clipboard access (`set_clipboard_text`), pane navigation (`navigate_to`), and theme registration (`register_theme_json`).
2. **Context Menu Contributions (`query_context_menu` / `invoke_context_menu`):** Inspects `ExpstrapSelectionContext` (`current_directory`, `selected_paths`, `selected_count`, `target_flags`) and appends custom menu actions.
3. **Custom Column Providers (`query_columns` / `compute_column_value`):** Adds sortable/toggleable columns to Details view (e.g., `Lines` in `sample-columns`).
4. **Custom Preview Handlers (`can_preview` / `render_preview`):** Renders custom previews in the right-hand Preview Pane by extension or path (e.g., formatted `.md` preview in `sample-preview`). Supports `EXPSTRAP_PREVIEW_PLAIN`, `EXPSTRAP_PREVIEW_MARKDOWN`, and `EXPSTRAP_PREVIEW_KEY_VALUE`.
5. **Command Palette / Toolbar Commands (`query_commands` / `invoke_command`):** Registers fuzzy-searchable commands in `Ctrl+K` / `Ctrl+Shift+P`.
6. **Theme Contributions:** Call `host->register_theme_json(host->host_handle, plugin_id, json_utf8)` during `on_startup` to ship custom themes inside a plugin.

---

## Fault Isolation & Menu Timeout Guarantee

- All plugin callbacks run inside `try` / `catch` guards so an unhandled exception inside a plugin logs an error to `expstrap/data/logs/expstrap.log` and marks only that plugin unhealthy rather than crashing `expstrap.exe`.
- `PluginHost::query_menu_items` enforces a strict **15 ms per-plugin timeout**. Any plugin exceeding its menu budget is automatically quarantined for the remainder of the session so context menus always open in `< 30 ms`.

---

## Shipped Sample Plugins

- [`samples/plugins/template/`](../samples/plugins/template/) — Minimal starter plugin registering a Command Palette action.
- [`samples/plugins/sample-columns/`](../samples/plugins/sample-columns/) — Computes line counts for text/code files in a `Lines` column and adds `Copy Line Count` to the context menu.
- [`samples/plugins/sample-preview/`](../samples/plugins/sample-preview/) — Renders formatted Markdown headings and lists in the Preview Pane for `.md` / `.markdown` files.
