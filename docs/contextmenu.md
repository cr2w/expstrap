# Custom Context Menu (`contextmenu.json`)

`expstrap` renders a fast (<30 ms typical) two-layer custom Direct2D context menu:

1. **Layer A — Native Windows Shell Items:** Real Explorer entries queried via `IShellFolder::GetUIObjectOf` -> `IContextMenu::QueryContextMenu` (`IContextMenu2` / `IContextMenu3`), with automatic fallback to `HKCR\*\shell`, `HKCR\Directory\shell`, and `HKCR\Directory\Background\shell` (supporting `MUIVerb`, `Icon`, `ExtendedSubCommandsKey`, and `DelegateExecute`). Shell extensions such as 7-Zip, Git, TortoiseGit, and Notepad++ appear automatically.
2. **Layer B — User Custom Items:** Read live from `expstrap/data/contextmenu.json` without rebuilding `expstrap.exe`.

You can edit items via the built-in GUI (**Right-click anywhere -> `Edit Context Menu...`**) or edit `expstrap/data/contextmenu.json` directly in any text editor.

---

## File Location

```text
expstrap.exe
expstrap/
└─ data/
   └─ contextmenu.json
```

---

## JSON Schema (`schemaVersion: 1`)

```json
{
  "schemaVersion": 1,
  "items": [
    {
      "id": "open_vscode",
      "label": "Open in VS Code",
      "icon": "code",
      "command": "code",
      "args": "\"{path}\"",
      "workingDir": "{dir}",
      "match": "file;folder;background",
      "detectPath": "",
      "runAsAdmin": false,
      "enabled": true,
      "separatorAfter": true
    },
    {
      "id": "run_ps_script",
      "label": "Run PowerShell Script (Admin)",
      "icon": "terminal",
      "command": "powershell.exe",
      "args": "-ExecutionPolicy Bypass -File \"{path}\"",
      "workingDir": "{dir}",
      "match": "*.ps1",
      "runAsAdmin": true,
      "enabled": true,
      "separatorAfter": false
    }
  ]
}
```

### Item Properties

| Property | Type | Required | Description |
|---|---|---|---|
| `id` | `string` | No | Unique identifier (also exposed in `Ctrl+K` Command Palette as `custom:<id>`). |
| `label` | `string` | **Yes** | Menu label displayed in the UI. |
| `icon` | `string` | No | Built-in icon glyph (`edit`, `terminal`, `code`, `hash`, `copy`, `folder`) or path to an `.ico`/`.exe`. |
| `command` | `string` | **Yes** | Executable path, `PATH` binary, `%ENV%` expression, or `builtin:*` action (`builtin:copy_sha256`, `builtin:copy_path`, `builtin:edit_menu`). |
| `args` | `string` | No | Command-line arguments with placeholder expansion. |
| `workingDir` | `string` | No | Working directory (defaults to `{dir}`). |
| `match` | `string` | No | Semicolon-separated target rules: `file`, `folder`, `background`, `*`, or filename globs (`*.ps1;*.cs`). |
| `detectPath` | `string` | No | Optional path checked before showing the item; auto-hides the item if the tool is not installed. |
| `runAsAdmin` | `boolean` | No | Invokes `ShellExecuteExW` with the `"runas"` UAC elevation verb when `true`. |
| `enabled` | `boolean` | No | Toggles visibility without deleting the definition (`true` by default). |
| `separatorAfter` | `boolean` | No | Draws a themed horizontal divider after this item. |

---

## Supported Placeholders

All placeholders work inside `command`, `args`, and `workingDir`, alongside `%ENV%` variables (such as `%LOCALAPPDATA%`):

| Placeholder | Expansion |
|---|---|
| `{path}` | Full normalized path of the primary selected item (or active folder on background right-click). |
| `{paths}` | Space-separated, auto-quoted list of all selected item paths. |
| `{dir}` | Active directory path containing the selection. |
| `{name}` | Leaf filename including extension (e.g. `script.ps1`). |
| `{ext}` | Lowercased file extension including dot (e.g. `.ps1`), or empty for folders. |
| `{selectionCount}` / `{selection_count}` | Integer number of selected items (`0` on folder background). |

---

## Seeded Defaults

On first launch, `expstrap` seeds `contextmenu.json` with:

1. **Edit with Notepad++** (auto-hidden when `C:\Program Files\Notepad++\notepad++.exe` is absent)
2. **Open in Terminal Here** (`wt.exe -d "{dir}"`)
3. **Open in VS Code** (`code "{path}"`)
4. **Copy SHA-256** (`builtin:copy_sha256`)
5. **Copy Path** (`builtin:copy_path`)
6. **Open in Windows Explorer** (`explorer.exe /select,"{path}"`)
