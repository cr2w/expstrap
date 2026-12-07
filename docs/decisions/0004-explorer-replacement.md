# ADR 0004: Opt-In, Per-User, One-Click Reversible Explorer Replacement

- **Status:** Accepted (`v0.0.2-alpha`)
- **Date:** 2026-12-07

## Context

Power users want double-clicking desktop folders or browser "Show in folder" links to open in `expstrap`, yet aggressive Explorer hooks can break the Windows Taskbar, Desktop shell, or `shell:::{CLSID}` Control Panel applets if `explorer.exe` is blindly hijacked. Additionally, `expstrap`'s core portable guarantee forbids any silent registry mutations on startup.

## Decision

1. **Zero Registry Writes Unless Explicitly Toggled in `Settings -> Integration`:**
   - Launching `expstrap.exe` performs **zero** registry writes.
2. **Primary Safe Mode (`HKCU\Software\Classes\Directory\shell` & `Drive\shell`):**
   - Per-user (`HKCU` only, **no UAC / Administrator required**).
   - Registers `openinexpstrap` (`"Open in expstrap"`) and optionally sets the default verb on `Directory\shell` and `Drive\shell` while leaving `Folder` / desktop shell startup untouched.
3. **Advanced Opt-In IFEO Shim (`--ifeo-shim`):**
   - Explicitly gated behind an experimental warning and UAC prompt (`HKLM\...\Image File Execution Options\explorer.exe`).
   - `expstrap.exe --ifeo-shim` inspects command-line tokens: shell startup (no args), `/factory`, `/desktop`, or `::{CLSID}` special shell namespaces are **transparently forwarded to real `C:\Windows\explorer.exe`**, while filesystem directory paths open inside `expstrap`.
4. **Guaranteed One-Click Rollback (`Restore Windows Defaults`):**
   - `ExplorerReplacementManager::restore_windows_defaults()` deletes every `expstrap` key under `HKCU\Software\Classes\{Directory,Drive,Folder,*\shell\OpenWithExpstrap}` and verifies clean state in unit tests.

## Consequences

- Safe, transparent opt-in integration that never strands a user without a working Windows shell and uninstalls cleanly with one click.
