# File Dialog Interception (EXPERIMENTAL) — `integration.file_dialogs`

> **Status:** experimental, **off by default**, Windows 10 & 11. This re-opens system **Open / Save As** file pickers
> in expstrap instead of in the calling application's native UI. It performs **no DLL injection**, **no vtable hooks**,
> and writes **zero registry values**. Disable it and the hook disappears instantly.

## Why this exists

Windows has no registry switch that redirects `IFileOpenDialog` / `IFileSaveDialog` / `GetOpenFileNameW` /
`GetSaveFileNameW` globally, because the dialog runs **in-process inside the calling application** (hosted by
`shell32.dll` / `comdlg32.dll`). Third-party file managers solve this in one of two ways:

| Method | How it works | Trade-offs |
|---|---|---|
| **Method 1 — Overlay / Wrapper (what expstrap does)** | A `SetWinEventHook(EVENT_OBJECT_CREATE..EVENT_OBJECT_SHOW)` listener detects the native picker window, hides it off-screen, and re-opens the selection in expstrap (`expstrap.exe --picker-mode`). The result is written back into the hidden dialog's filename edit (`ComboBoxEx32 → Edit`) and its default **Open/Save** button is pressed — the host application completes its native call untouched. | Zero memory injection into foreign processes; crashes impossible from our side; works on both Win10 & Win11; a foreign dialog is only *hidden*, never owned. |
| Method 2 — Global API hooking (in-process DLL injection / Detours / Windhawk) | Inject a 32/64-bit DLL into every desktop process, hook `GetOpenFileNameW`/`CoCreateInstance(CLSID_FileOpenDialog)`, and substitute a custom COM implementation. | True seamless in-proc replacement, but injects into everything (anti-cheat, sandboxed browsers, elevated processes), needs code signing, and can crash hosts. **Deliberately not implemented.** |

## How to enable it

Settings (`ctrl+,`) → **Integration** section:

1. `integration.file_dialogs` — **Replace Open/Save File Dialogs (EXPERIMENTAL)** — master toggle.
2. `integration.file_dialog_scope` — intercept **Open and Save** (`open-and-save`, default), **open-only**, or **save-only**.

The interceptor runs inside `expstrap.exe` itself: while expstrap is running **and the setting is enabled**, any
`#32770` dialog with a `DirectUIHWND` view (modern shell pickers) or a legacy `ComboBoxEx32` (comdlg32 pickers) is
re-opened in expstrap. Toggling the setting off (or using **Restore Windows File Explorer defaults** in Settings)
unhooks immediately — no restart required.

### Intercepting pickers while expstrap is not open

Run a hook-only background process:

```powershell
expstrap.exe --picker-hook
```

It installs the same `SetWinEventHook`, prints a confirmation line, and intercepts until killed. A per-machine
named mutex (`Local\expstrap-file-dialog-hook-v1`) guarantees only one hook owner at a time — extra instances log
and stand down instead of double-hiding dialogs.

## What the picker does

The `--picker-mode` window is a compact, DPI-aware Win32 ListView picker (no D2D startup cost):

- Quick places sidebar (Home / Desktop / Downloads / Documents / Pictures / Music / Videos / drives)
- Path bar (type an absolute or env-var path, `Enter` to go), Back/Forward/Up history (`Alt+←` / `Alt+→` / `Alt+↑`)
- Details list: **Name, Size, Type, Date modified**, sortable columns, system small icons, folder-first ordering
- `Files of type:` filter seeded from the intercepted dialog's own filter (best effort; falls back to `All files (*.*)`)
- Multi-select in **Open** mode (`Ctrl`/`Shift`) — the host receives a quoted list, exactly as if typed into the native edit
- `New Folder` button, `Enter` = Open/Save, `Esc` = Cancel, `Backspace` = Up
- Save mode asks before overwriting an existing file

On **confirm**, the selected path(s) are written into the intercepted dialog's filename edit and its default push
button is clicked, so the host app returns from its native call with a perfectly normal `IFileOpenDialog::GetResult`
/ `GetOpenFileNameW` result. On **cancel** (or closing the picker), `WM_CLOSE` is sent to the hidden dialog.

## Safety model & limitations (read this)

- **No API hooks, no injection.** Detection is purely window-event based; unhooking is instant.
- **Crash fail-safe.** Every intercepted dialog is watched with its picker process. If the picker is killed or
  crashes without delivering a result or a cancel, the hidden native dialog is restored (`SW_SHOW`) automatically.
  Exit codes `42` (result delivered) and `43` (cancel delivered) mean "hands off".
- **Dialog restoration.** If launching the picker fails (e.g., `expstrap.exe` was moved), the native dialog is
  un-hidden (`SW_SHOW`) — you never lose a dialog to a failed hand-off.
- **Foreign processes we never touch:** our own process (hook uses `WINEVENT_SKIPOWNPROCESS`), elevated processes
  when we are not elevated (UIPI blocks cross-process messages — result delivery silently degrades instead of crashing).
- **Filter detection is best effort.** The "Files of type" combo is read heuristically from descendant `ComboBox`
  controls; if nothing matches, `All files (*.*)` is used and no filtering is lost.
- **Open vs Save classification** uses the default push button caption (EN/UK/RU). Unknown captions default to
  "Open". You can restrict the interception scope with `integration.file_dialog_scope`.
- **Initial directory** cannot be read reliably from `DirectUIHWND`, so the picker opens at the desktop/profile
  folder (or where you last navigated). This mirrors what overlay tools can see.
- **Windows 10 & 11.** Dialog shapes (`#32770` + `DirectUIHWND` / `ComboBoxEx32`) are stable across both, but
  third-party replacements for the native dialog (some browsers/games ship their own WinUI/XAML dialogs with the
  same class) may be intercepted too — that is usually the desired behavior, and disabling the setting reverts everything.

## Manual verification matrix

1. Win11: browser (Edge/Chrome) file upload → picker appears instead of native dialog → confirm → upload proceeds.
2. Win10: Notepad → Save As (`ctrl+s`) → picker appears → type new name → save → file written.
3. Office → Open → select file → confirm → document opens.
4. Toggle the setting off → repeat 1–3 → native dialogs return immediately.
5. Elevated app (e.g., as admin) while expstrap runs unelevated → picker may not be able to deliver the result
   (UIPI). Expect: native dialog remains hidden and the host stays blocked — **do not use this setting with
   elevated/admin apps**; it is documented as a hard limitation.
6. Multi-select open in a Win32 app (e.g., `mspaint` open, or WinRAR add) → both files delivered.
7. `expstrap.exe --picker-hook` in a console → close all expstrap windows → pickers still intercepted → kill the hook.

## Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Picker never appears | expstrap is not running — start it, or run `expstrap --picker-hook`. Confirm `integration.file_dialogs` is ON. |
| Native dialog left hidden (host stuck) | Force-quit the picker process — the interceptor watchdog restores the hidden dialog automatically (within ~1 s) and `expstrap` unhooks it too. Restart the host app if it still shows nothing. |
| Result not delivered (beep on confirm) | Intercepted dialog belonged to an elevated process (UIPI). Disable the experimental toggle for that app. |
| Wrong filter list | Filter not detectable in that app — picker shows `All files (*.*)`; type a glob into the path bar or pick files normally. |
| Two pickers appear | Another hook already ran — `Local\expstrap-file-dialog-hook-v1` mutex prevents duplicate hijacking; only one intercepts. |
