# ADR 0005: Overlay-Based File Dialog Interception (No Injection)

- **Status:** Accepted (`v0.0.3-alpha`, EXPERIMENTAL)
- **Date:** 2026-12-07

## Context

Many users asked for the classic expstrap behavior — pressing "Open…" in an application should present expstrap's
file picker instead of the Windows system dialog. Windows provides **no registry switch** for this: `IFileOpenDialog` /
`IFileSaveDialog` / `GetOpenFileNameW` execute in-process inside the calling application, and the modern pickers
(`DirectUIHWND`) ship no supported API for third-party redirection. Two known approaches exist:

| Approach | Description | Decision |
|---|---|---|
| **Global DLL injection** (Detours / Windhawk-style vtable hooks of `IFileDialog`) | A signed 32/64-bit DLL injected into every desktop process hooks `CoCreateInstance`/`GetOpenFileNameW` and substitutes a custom COM implementation. | **Rejected.** Violates expstrap's crash-isolation posture (one injected DLL can crash every desktop process), breaks on anti-cheat and sandboxed browsers, requires signing infrastructure, and permanently taints the portable guarantee (a stray DLL would live inside foreign processes). |
| **Overlay "Method 1"** | A `SetWinEventHook` listener inside `expstrap.exe` detects the native dialog window, hides it, and re-poses the request in `expstrap.exe --picker-mode`. On confirm, the result is written into the hidden dialog's filename edit and its default button (`WM_COMMAND IDOK`) is pressed; on cancel, `WM_CLOSE` is sent. No code ever runs inside the host process. | **Accepted** (below). |

## Decision

1. **Method 1 only, shipped EXPERIMENTAL and OFF by default** behind `integration.file_dialogs` (scope:
   `integration.file_dialog_scope` = `open-and-save` | `open-only` | `save-only`, default `open-and-save`).
2. **Detection is class-based**: `#32770` dialog hosting a `DirectUIHWND` descendant (Windows 10 & 11 modern
   pickers) or a `ComboBoxEx32` descendant (legacy `comdlg32` `GetOpenFileNameW`). Own-process dialogs are ignored
   (`WINEVENT_SKIPOWNPROCESS`).
3. **Hand-off contract** between hidden dialog and picker is purely WM_ messages:
   `WM_SETTEXT` (path) → `WM_COMMAND IDOK` (confirm) or `WM_CLOSE` (cancel). Multi-select Open delivers quoted,
   space-separated paths exactly as a user would type them.
4. **Fail-safes** (in order of severity):
   - Picker launch failure → hidden dialog is un-hidden (`SW_SHOW`).
   - Picker crash/kill without outcome → interceptor watchdog restores the hidden dialog (~1 s, polling thread;
     picker exit code `42` = result delivered, `43` = cancel).
   - Toggling the setting off / "Restore Windows File Explorer defaults" → hook is unhooked and every still-hidden
     dialog is restored immediately.
   - `Local\expstrap-file-dialog-hook-v1` named mutex → only one hook owner machine-wide; duplicate pickers stand down.
   - `SW_HIDE` is used — the native dialog is never destroyed, so the host's `GetOpenFileName` call always completes.
5. **Keyboard/control routing**: `IsDialogMessageW` at the message loop level (Enter = default Open/Save button,
   Esc = Cancel, Tab cycles controls); `Enter` in the path combo navigates; `Enter` in the filter combo applies the
   filter; ListView owns Backspace (Up) and Alt+arrows (go back/forward/up) via a `SetWindowSubclass` procedure.

## Consequences

- Zero risk to the host process beyond `ShowWindow`/`WM_SETTEXT`/`WM_COMMAND`/`WM_CLOSE` — the same messages the
  dialog itself handles natively.
- Filter detection and Open-vs-Save classification are **best effort** (caption heuristics EN/UK/RU, descendant
  `ComboBox` scan); misclassification only affects labeling/scope filtering — an "Open" caption always confirms with
  the default button regardless.
- Elevated (admin) host processes cannot be delivered a result while expstrap runs unelevated (UIPI). Documented
  as a hard limitation; the fail-safe opens nothing new but the user is expected to keep the experimental toggle off
  for elevated work.
- Cannot be unit-tested off Windows (`_WIN32`-gated); verified via CI (Windows x64 + arm64 build) and a manual
  matrix in `docs/file-picker.md`. Users on real Windows 10/11 must smoke-test before relying on it.
