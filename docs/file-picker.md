# File Dialog Interception (EXPERIMENTAL) — `integration.file_dialogs` / `integration.file_dialogs_injection`

> **Status:** experimental, **off by default**, Windows 10 & 11. These re-open system **Open / Save As** file pickers
> in expstrap instead of in the calling application's native UI. Two independent interception methods are offered —
> pick one (enabling both is pointless):
>
> - **Method 1 — Overlay / Wrapper** (`integration.file_dialogs`): no DLL injection, no vtable hooks, zero registry writes.
> - **Method 2 — Injection** (`integration.file_dialogs_injection`): a global `WH_GETMESSAGE` hook loads `expstrap-fdt.dll`
>   into GUI processes; the DLL interposes dialog creation with **IAT detours** (no remote threads, no code relocation).

## Why this exists

Windows has no registry switch that redirects `IFileOpenDialog` / `IFileSaveDialog` / `GetOpenFileNameW` /
`GetSaveFileNameW` globally, because the dialog runs **in-process inside the calling application** (hosted by
`shell32.dll` / `comdlg32.dll`). Third-party file managers solve this in one of two ways:

| Method | How it works | Trade-offs |
|---|---|---|
| **Method 1 — Overlay / Wrapper** | A `SetWinEventHook(EVENT_OBJECT_CREATE..EVENT_OBJECT_SHOW)` listener detects the native picker window, hides it off-screen, and re-opens the selection in expstrap (`expstrap.exe --picker-mode`). The result is written back into the hidden dialog: classic `ComboBoxEx32 → Edit` via `WM_SETTEXT`, or — for modern common-item dialogs whose filename box is a DirectUI control — via UI Automation (`IUIAutomationValuePattern::SetValue` on the dialog's `Edit`/`ComboBox` element). The default **Open/Save** button is then pressed — the host application completes its native call untouched. If no text control can be reached by either route, the native dialog is un-hidden and left untouched (exit code `44`) instead of confirming an empty filename. | Zero memory surgery on foreign processes; works on both Win10 & Win11; a foreign dialog is only *hidden*, never owned; the native dialog machinery still runs (double window flash avoided by hiding pre-show). |
| **Method 2 — In-process interposition (`expstrap-fdt.dll`)** | `expstrap.exe` registers a **global** `WH_GETMESSAGE` hook with `expstrap-fdt.dll`; the OS itself loads the DLL into GUI processes. `DllMain` defers real work to the first hook callback, then the DLL patches each module's **Import Address Table** in that process: `comdlg32!GetOpenFileNameW` / `GetSaveFileNameW`, and `combase/ole32!CoCreateInstance` (filtered to `CLSID_FileOpenDialog` / `CLSID_FileSaveDialog`). COM callers get an `IFileDialog` **forwarding proxy** — every call is forwarded to a real, never-shown dialog, except `Show()`/`GetResult()`/`GetResults()`/`GetCurrentSelection()`, which are answered from the expstrap picker. Classic callers get their `OPENFILENAMEW` answered by the picker directly. | True seamless in-proc replacement; no remote threads, no instruction relocation, no Detours-style trampolines. But it **is** code running inside foreign processes — with the usual caveats (integrity levels, anti-cheat, AV reputation). **EXPERIMENTAL and off by default.** |

Both methods re-open the selection in the same compact, DPI-aware ListView picker and both write the result back through the host's own API surface, so the calling application completes its native call with a perfectly normal result.

## How to enable it

Settings (`ctrl+,`) → **Integration** section:

1. `integration.file_dialogs` — **Replace Open/Save File Dialogs (EXPERIMENTAL)** — Method 1 master toggle.
2. `integration.file_dialog_scope` — intercept **Open and Save** (`open-and-save`, default), **open-only**, or **save-only**. Honored by **both** methods.
3. `integration.file_dialogs_injection` — **Replace Open/Save File Dialogs via Injection (EXPERIMENTAL)** — Method 2 master toggle.

Toggle either off (or use **Restore Windows File Explorer defaults** in Settings) and the corresponding interception stops immediately — no restart required.

### Method 1 (default)

The interceptor runs inside `expstrap.exe` itself: while expstrap is running **and the setting is enabled**, any
`#32770` dialog with a `DirectUIHWND` view (modern shell pickers) or a legacy `ComboBoxEx32` (comdlg32 pickers) is
re-opened in expstrap. Unhooking is instant on disable.

### Method 2 (injection)

While expstrap is running **and the setting is enabled**, GUI processes created or reactivated afterwards minimize
their file dialogs through the proxy. Notes specific to Method 2:

- **Integrity levels.** The OS will not load a non-elevated hook DLL into elevated (admin) processes (UIPI). Elevated
  apps keep their native dialogs. expstrap itself is also excluded, as is Explorer and anything under `system32`.
- **Anti-cheat / sandboxed apps.** Apps with strict self-integrity checks may flag or refuse the hook. If a specific
  app misbehaves, disable the toggle; the process keeps the DLL mapped but fully inert (native path untouched — the
  DLL patches the IAT once per process, and rollback is to *never having been loaded*).
- **Fail-safe by construction.** If the picker cannot launch (e.g., the portable folder moved), the proxy transparently
  shows the real native dialog — COM callers see a perfectly normal `IFileOpenDialog`. Classic comdlg32 callers
  transparently get the stock `GetOpenFileNameW`. Any internal error (`VirtualProtect`, OOM, ...) leaves that module's
  IAT untouched.
- **Lifetime.** The hook lives exactly as long as the process that registered it. `expstrap.exe` unregisters it on exit
  (and on disable); the OS additionally drops hooks when the registering process terminates. Processes that were
  already injected keep a harmless reference to the DLL; its exports remain valid forever (never `FreeLibrary`'d).
- **Scope selector.** `integration.file_dialog_scope` is honored per *call* (cached ~2 s) by reading the portable
  `data/settings.json`, so toggling scope takes effect in already-running apps within seconds, without restarting them.

### Intercepting pickers while expstrap is not open

Method 1:

```powershell
expstrap.exe --picker-hook
```

Method 2:

```powershell
expstrap.exe --fdt-hook
```

Both print a confirmation line and intercept until killed (Ctrl+C). Both use a per-machine named mutex
(`Local\expstrap-file-dialog-hook-v1` / `Local\expstrap-fdt-hook-v1`) to guarantee a single hook owner — a second
instance detects the mutex, prints an error, and exits instead of double-hooking.

## What the picker does

The `--picker-mode` / `--fdt-pipe` window is a compact, DPI-aware Win32 ListView picker (no D2D startup cost):

- Quick places sidebar (Home / Desktop / Downloads / Documents / Pictures / Music / Videos / drives)
- Path bar (type an absolute or env-var path, `Enter` to go), Back/Forward/Up history (`Alt+←` / `Alt+→` / `Alt+↑`)
- Details list: **Name, Size, Type, Date modified**, sortable columns, system small icons, folder-first ordering
- `Files of type:` filter seeded from the intercepted dialog's own filter (best effort; falls back to `All files (*.*)`)
- Multi-select in **Open** mode (`Ctrl`/`Shift`) — the host receives a quoted list, exactly as if typed into the native edit
- `New Folder` button, `Enter` = Open/Save, `Esc` = Cancel, `Backspace` = Up
- Save mode asks before overwriting an existing file

On **confirm**, the selected path(s) are reported to the caller:

- Method 1: written into the hidden intercepted dialog's filename edit (classic `ComboBoxEx32 → Edit` via `WM_SETTEXT`, modern DirectUI via UI Automation `ValuePattern::SetValue`); the default push button is then pressed — classic dialogs via `WM_COMMAND IDOK`, modern DirectUI dialogs (which have no HWND for Open/Save/Cancel at all) via UI Automation `InvokePattern` on the Button whose name matches the action. If neither the text nor the button can be reached, the native dialog is un-hidden and exit code `44` is reported instead of confirming nothing.
- Method 2: returned in-band over the pipe to the DLL, which hands them to the calling process through COM
  (`GetResult`/`GetResults`/`GetCurrentSelection`) or through `OPENFILENAMEW.lpstrFile` (classic API).

On **cancel**, Method 1 presses Cancel — classic dialogs via `WM_COMMAND IDCANCEL`, modern DirectUI dialogs via UI Automation `InvokePattern` on the Cancel button; if the cancel can't be delivered the native dialog is un-hidden again (exit code `44`) so the host is never left blocked behind a hidden dialog. Method 2 reports `ERROR_CANCELLED`
(`HRESULT_FROM_WIN32(ERROR_CANCELLED)` / `FALSE`), the exact values the native APIs use.

## Method 2 internals (for reviewers)

`expstrap-fdt.dll` (source: `src/Expstrap/Fdt/fdt_main.cpp`, build target `expstrap-fdt`):

- **Entry.** `DllMain(DLL_PROCESS_ATTACH)` only stores the module handle — never touches the loader lock beyond
  `DisableThreadLibraryCalls`. All work happens on the first `WH_GETMESSAGE` `HC_ACTION`, where the first touch of
  `EnumProcessModules`/IAT patching is one-shot (`InterlockedCompareExchange`).
- **IAT-only patching.** For each loaded module (excluding `kernel32`, `ntdll`, `combase`, `ole32` themselves, the
  process is skipped), the import directory is walked and matching slots (`GetOpenFileNameW`, `GetSaveFileNameW`,
  `CoCreateInstance`) are repointed with `VirtualProtect(PAGE_READWRITE)` → swap → restore. No original bytes are
  modified outside the IAT; restoring the setting simply stops loading the DLL into new processes.
- **COM proxy.** For `CLSID_FileOpenDialog` / `CLSID_FileSaveDialog` the proxy holds a real `IFileOpenDialog` /
  `IFileSaveDialog` created up front. Every `IFileDialog`/`IFileOpenDialog`/`IFileSaveDialog` vtable slot is
  forwarded to that object except `Show`, `GetResult`, `GetResults`, `GetSelectedItems`, `GetCurrentSelection`,
  `GetFolder` — which answer from the picker outcome. QueryInterface for `IID_IFileOpenDialog`/`IFileSaveDialog`/
  `IFileDialog`/`IModalWindow`/`IUnknown` returns the proxy; anything else is forwarded to the real object's `QI`.
- **Pipe handshake.** `run_picker_ex()` creates an inheritable anonymous pipe, spawns
  `expstrap.exe --fdt-pipe=<handle> --mode=open|save --parent-hwnd=<hwnd> [--initial-dir=…] [--filter=…] [--default-name=…] [--title=…]`
  with handle inheritance, closes its own copy, and reads until EOF (blocking, modal semantics — the calling
  process waits exactly as it would on the native dialog). Protocol (UTF-8 lines):
  `OK\n<current_dir>\n<path1>\n…\n` or `CANCEL\n`. `expstrap.exe --fdt-pipe` runs the same ListView picker and
  reports back; unsafe characters in path lines are sanitized.
- **Setters are captured** (file types, filter index, folder, filename, options incl. `FOS_ALLOWMULTISELECT`,
  default extension, title, OK-button label) so `Show` can seed the picker and so the result mapping is consistent.
- **Safety.** `try/finally`-free, SEH-guarded module walk (`_MSC_VER` only; the same TU compiles as a normal
  no-SEH binary for cross-compilers). On *any* deviation the native path runs untouched.
- **Not emulated:** `CommDlgExtendedError()` (returns 0), non-W legacy APIs (`GetOpenFileNameA`), `IFileDialogCustomize`
  layout extensions are *forwarded to the real (hidden) dialog* — so custom controls added by apps are accepted but
  invisible. This is acceptable for v1 of the feature.

## Safety model & limitations (read this)

- **Crash fail-safe.** Every intercepted dialog is watched with its picker process. If the picker is killed or
  crashes without delivering a result or a cancel, the hidden native dialog is restored (`SW_SHOW`) automatically
  (Method 1), or the calling application sees a cancellation and stays alive (Method 2).
  Exit codes `42` (result delivered) and `43` (cancel delivered) mean "hands off"; `44` means "not delivered — restore the dialog" (the interceptor watchdog un-hides it, as with `42`/`43`-unknown codes).
- **Dialog restoration.** If launching the picker fails (e.g., `expstrap.exe` was moved), the native dialog is
  un-hidden (`SW_SHOW`) — you never lose a dialog to a failed hand-off. Method 2 additionally falls back to the
  fully native dialog whenever its own launch path fails.
- **Foreign processes we never touch:** our own process (name check), Session-0 services, Explorer, and a fixed
  name-based denylist of critical/shell/security processes (`dwm`, `winlogon`, `lsass`, `csrss`, `smss`, `services`,
  `fontdrvhost`, `sihost`, `msmpeng`, `searchindexer`, `startmenuexperiencehost`, `applicationframehost`, …).
  Notepad, mspaint, wordpad and other stock **apps** under `System32` *are* intercepted. Elevated apps are
  additionally unhookable by construction (UIPI: the OS will not map this DLL into a higher-integrity process).
- **Folder-picking dialogs stay native.** COM dialogs created with `FOS_PICKFOLDERS` (e.g. shell "Move To...")
  are always answered by the real native dialog until the picker supports folder selection.
- **Filter detection is best effort.** The "Files of type" combo is read heuristically from descendant `ComboBox`
  controls (Method 1) or from the captured `COMDLG_FILTERSPEC`/`OPENFILENAMEW` filter (Method 2); if nothing
  matches, `All files (*.*)` is used and no filtering is lost.
- **Open vs Save classification** uses the default push button caption (EN/UK/RU/DE/ES, classic dialogs), the dialog
  TITLE (modern DirectUI common-item dialogs have no reachable IDOK descendant — "Save As" is read from the title),
  and the filter line as a last resort. Unknown captions default to "Open". A modern SAVE dialog that would otherwise
  open in Open-mode picker is thus still classified correctly. You can restrict the interception scope with
  `integration.file_dialog_scope`.
- **Initial directory** cannot be read reliably from `DirectUIHWND` (Method 1), so the picker opens at the desktop/profile
  folder (or where you last navigated). Method 2 receives the app's actual initial folder and passes it to the picker.
- **Code signing.** `expstrap-fdt.dll` is loaded into foreign processes; like any hook DLL, security
  software may flag it until expstrap is broadly deployed and reputation accrues. Ship it signed when you can.
- **Windows 10 & 11.** Dialog shapes (`#32770` + `DirectUIHWND` / `ComboBoxEx32`) are stable across both, but
  third-party replacements for the native dialog (some browsers/games ship their own WinUI/XAML dialogs with the
  same class) may be intercepted too — that is usually the desired behavior, and disabling the setting reverts everything.

## Manual verification matrix

1. Win11: browser (Edge/Chrome) file upload → picker appears instead of native dialog → confirm → upload proceeds.
2. Win10: Notepad → Save As (`ctrl+s`) → picker appears → type new name → save → file written.
3. Office → Open → select file → confirm → document opens.
4. Toggle the setting off → repeat 1–3 → native dialogs return immediately.
5. Elevated app (e.g., as admin) while expstrap runs unelevated → Method 1: picker may not be able to deliver the
   result (UIPI). Expect: native dialog remains hidden and the host stays blocked — **do not use Method 1 with
   elevated/admin apps**. Method 2: elevated apps simply never load the DLL (UIPI) — native dialog appears normally.
6. Multi-select open in a Win32 app (e.g., `mspaint` open, or WinRAR add) → both files delivered.
7. `expstrap.exe --picker-hook` (Method 1) / `expstrap.exe --fdt-hook` (Method 2) in a console → close all expstrap
   windows → pickers still intercepted → kill the hook.
8. Method 2 specifics: Notepad → Open with Wordpad-style multi-file select; verify `FOS_ALLOWMULTISELECT` apps
   (e.g., Windows Photos) deliver `IShellItemArray` with all selected files; verify a COM-only app (e.g., a small
   test harness using `CoCreateInstance(CLSID_FileOpenDialog)`) shows the picker, not the native dialog.
9. Method 2 fail-safe: rename `expstrap-fdt.dll` → restart app → dialogs are native (hook can't load) → restore the DLL.

## Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Picker never appears | expstrap is not running — start it, or run `expstrap --picker-hook` (Method 1) / `expstrap --fdt-hook` (Method 2). Confirm the toggle is ON. |
| Native dialog left hidden (host stuck) | Force-quit the picker process — the interceptor watchdog restores the hidden dialog automatically (within ~1 s) and `expstrap` unhooks it too (Method 1). Restart the host app if it still shows nothing. |
| Result not delivered (beep on confirm) | Intercepted dialog belonged to an elevated process (UIPI, Method 1). Disable the experimental toggle for that app, or switch to Method 2 (elevated apps simply get native dialogs). If the picker cannot reach the dialog's controls at all, the native dialog is automatically un-hidden and left untouched (exit `44`) instead of confirming an empty filename. |
| Wrong filter list | Filter not detectable in that app — picker shows `All files (*.*)`; type a glob into the path bar or pick files normally. |
| Two pickers appear | Method 1: another hook already ran — `Local\expstrap-file-dialog-hook-v1` mutex prevents duplicate hijacking. Method 2: only one global hook can be owned; a second `--fdt-hook` instance exits with an error. |
| Antivirus flags `expstrap-fdt.dll` | Expected for a fresh hook DLL; add a false-positive report or use Method 1, which performs zero foreign-process work. |
| App crashes with Method 2 enabled | Likely an app with strict integrity checks. Disable the toggle; the app returns to 100% native behavior. Please report the app (see crash-recovery.md for log locations). |
