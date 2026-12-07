#!/usr/bin/env python3
"""
Stages and packages the self-contained portable expstrap distribution (v0.0.3-alpha):

expstrap-<version>-win-<arch>/
├─ expstrap.exe
├─ expstrap-thumbsvc.exe
├─ expstrap-fdt.dll   (EXPERIMENTAL dialog-injection payload; loaded only when the user enables
│                      Settings → Integration → "Replace Open/Save File Dialogs via Injection")
├─ expstrap/
│  └─ data/
│     ├─ contextmenu.json
│     ├─ themes/        (14 built-in hand-crafted JSON themes)
│     ├─ plugins/       (sample-columns, sample-preview)
│     └─ logs/
└─ README.txt

Produces:
- dist/expstrap-<version>-win-<arch>.zip
- dist/expstrap-<version>-win-<arch>.zip.sha256
- dist/expstrap-<version>-src.zip (+ .sha256 when --include-src is passed)
- dist/SHA256SUMS.txt
- dist/RELEASE_NOTES.md
"""

import argparse
import hashlib
import json
import shutil
import subprocess
import zipfile
from pathlib import Path


SEEDED_CONTEXT_MENU = {
    "schemaVersion": 1,
    "items": [
        {
            "id": "notepadpp",
            "label": "Edit with Notepad++",
            "icon": "edit",
            "command": "C:\\Program Files\\Notepad++\\notepad++.exe",
            "args": "\"{path}\"",
            "workingDir": "{dir}",
            "match": "file",
            "detectPath": "C:\\Program Files\\Notepad++\\notepad++.exe",
            "runAsAdmin": False,
            "enabled": True,
            "separatorAfter": False,
        },
        {
            "id": "open_terminal",
            "label": "Open in Terminal Here",
            "icon": "terminal",
            "command": "wt.exe",
            "args": "-d \"{dir}\"",
            "workingDir": "{dir}",
            "match": "folder;background",
            "runAsAdmin": False,
            "enabled": True,
            "separatorAfter": False,
        },
        {
            "id": "open_vscode",
            "label": "Open in VS Code",
            "icon": "code",
            "command": "code",
            "args": "\"{path}\"",
            "workingDir": "{dir}",
            "match": "file;folder;background",
            "runAsAdmin": False,
            "enabled": True,
            "separatorAfter": True,
        },
        {
            "id": "dev_tools",
            "label": "Developer & Checksums",
            "icon": "code",
            "match": "file;folder;background",
            "enabled": True,
            "separatorAfter": False,
            "items": [
                {
                    "id": "copy_sha256",
                    "label": "Copy SHA-256",
                    "icon": "hash",
                    "command": "builtin:copy_sha256",
                    "args": "{path}",
                    "workingDir": "{dir}",
                    "match": "file",
                    "runAsAdmin": False,
                    "enabled": True,
                    "separatorAfter": False,
                },
                {
                    "id": "copy_path",
                    "label": "Copy Full Path",
                    "icon": "copy",
                    "command": "builtin:copy_path",
                    "args": "{path}",
                    "workingDir": "{dir}",
                    "match": "file;folder;background",
                    "runAsAdmin": False,
                    "enabled": True,
                    "separatorAfter": False,
                },
                {
                    "id": "multi_rename_sel",
                    "label": "Batch Multi-Rename...",
                    "icon": "edit",
                    "command": "builtin:multi_rename",
                    "args": "{paths}",
                    "workingDir": "{dir}",
                    "match": "file;folder",
                    "runAsAdmin": False,
                    "enabled": True,
                    "separatorAfter": False,
                },
            ],
        },
        {
            "id": "open_in_explorer",
            "label": "Open in Windows Explorer",
            "icon": "folder",
            "command": "explorer.exe",
            "args": "/select,\"{path}\"",
            "workingDir": "{dir}",
            "match": "file;folder;background",
            "runAsAdmin": False,
            "enabled": True,
            "separatorAfter": False,
        },
    ],
}

PORTABLE_README_TXT = """expstrap 0.0.3-alpha (Portable Edition)
=======================================

Quick Start:
  1. Double-click expstrap.exe — the Home page opens immediately.
  2. expstrap-thumbsvc.exe runs automatically out-of-process to sandbox
     video codecs, thumbnails, and third-party shell extensions.
  3. No installer, no admin privileges, and zero mandatory Registry writes.
  4. All settings, 14 JSON themes, keybindings, folder templates, custom
     context menus, cache, and logs live inside expstrap/data/.
  5. expstrap-fdt.dll is shipped but INERT: it loads only if you opt into
     Settings -> Integration -> "Replace Open/Save File Dialogs via Injection"
     (EXPERIMENTAL, off by default). See docs/file-picker.md.

Key Shortcuts:
  Ctrl+,                Full Settings window (12 sections + search)
  Ctrl+Shift+R          Batch Multi-Rename (regex + tokens + preview + Undo)
  Spacebar              Floating Quick View (images, .lrc lyrics, .mp4, audio)
  Ctrl+T / Ctrl+W       New tab / Close tab
  F3                    Toggle Dual-Pane split view
  F4 / Ctrl+L           Editable address bar (%ENV%, shell:, zip://, sftp://)
  Ctrl+K / Ctrl+Shift+P Fuzzy Command Palette
  F2                    Inline rename
  Ctrl+Z / Ctrl+Y       Undo / Redo file & batch-rename operations

License: MIT — https://github.com/cr2w/expstrap
"""


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def zip_directory(folder: Path, out_zip: Path) -> None:
    parent = folder.parent
    with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for item in sorted(folder.rglob("*")):
            rel = item.relative_to(parent).as_posix()
            if item.is_dir():
                zf.writestr(rel + "/", "")
            else:
                zf.write(item, rel)


def find_artifact(bin_dir: Path, filename: str) -> Path:
    candidates = [
        bin_dir / filename,
        bin_dir / "Release" / filename,
        bin_dir / "plugins" / filename,
        bin_dir / "plugins" / "Release" / filename,
    ]
    for c in candidates:
        if c.exists():
            return c
    raise FileNotFoundError(f"Missing build artifact {filename} under {bin_dir}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Package portable expstrap release archive.")
    parser.add_argument("--build-dir", required=True, help="CMake build directory containing bin/expstrap.exe")
    parser.add_argument("--version", default="0.0.3-alpha", help="Release version (e.g. 0.0.3-alpha)")
    parser.add_argument("--arch", default="x64", help="Target architecture (x64 or arm64)")
    parser.add_argument("--out-dir", default="dist", help="Output directory for zip archives")
    parser.add_argument("--include-src", action="store_true", help="Also build expstrap-<version>-src.zip")
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    bin_dir = Path(args.build_dir).resolve() / "bin"
    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    pkg_name = f"expstrap-{args.version}-win-{args.arch}"
    stage_root = out_dir / pkg_name
    if stage_root.exists():
        shutil.rmtree(stage_root)

    data_dir = stage_root / "expstrap" / "data"
    themes_dir = data_dir / "themes"
    plugins_dir = data_dir / "plugins"
    logs_dir = data_dir / "logs"
    for d in (themes_dir, plugins_dir, logs_dir):
        d.mkdir(parents=True, exist_ok=True)

    # 1. Copy expstrap.exe + expstrap-thumbsvc.exe + expstrap-fdt.dll (EXPERIMENTAL payload, inert unless enabled)
    shutil.copy2(find_artifact(bin_dir, "expstrap.exe"), stage_root / "expstrap.exe")
    shutil.copy2(find_artifact(bin_dir, "expstrap-thumbsvc.exe"), stage_root / "expstrap-thumbsvc.exe")
    shutil.copy2(find_artifact(bin_dir, "expstrap-fdt.dll"), stage_root / "expstrap-fdt.dll")

    # 2. Seed contextmenu.json (including nested submenu example)
    (data_dir / "contextmenu.json").write_text(json.dumps(SEEDED_CONTEXT_MENU, indent=2) + "\n", encoding="utf-8")

    # 3. Copy all 14 built-in JSON themes
    theme_files = sorted((repo_root / "src" / "Expstrap" / "Themes").glob("*.json"))
    if len(theme_files) < 14:
        raise RuntimeError(f"Expected 14 theme JSON files, found {len(theme_files)}")
    for theme_json in theme_files:
        shutil.copy2(theme_json, themes_dir / theme_json.name)

    # 4. Stage sample-columns and sample-preview plugins
    for plug_name in ("sample-columns", "sample-preview"):
        dll_src = find_artifact(bin_dir, f"{plug_name}.dll")
        manifest_src = repo_root / "samples" / "plugins" / plug_name / "plugin.json"
        dst_pdir = plugins_dir / plug_name
        dst_pdir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(dll_src, dst_pdir / f"{plug_name}.dll")
        shutil.copy2(manifest_src, dst_pdir / "plugin.json")

    # 5. Write portable README.txt
    (stage_root / "README.txt").write_text(PORTABLE_README_TXT, encoding="utf-8")

    # 6. Zip portable directory + individual .sha256 file
    portable_zip = out_dir / f"{pkg_name}.zip"
    if portable_zip.exists():
        portable_zip.unlink()
    zip_directory(stage_root, portable_zip)
    portable_sha = sha256_file(portable_zip)
    (out_dir / f"{pkg_name}.zip.sha256").write_text(f"{portable_sha}  {portable_zip.name}\n", encoding="utf-8")

    sums_lines = [f"{portable_sha}  {portable_zip.name}"]
    src_zip = out_dir / f"expstrap-{args.version}-src.zip"

    if args.include_src:
        if src_zip.exists():
            src_zip.unlink()
        subprocess.run(
            [
                "git",
                "archive",
                "--format=zip",
                f"--prefix=expstrap-{args.version}-src/",
                "-o",
                str(src_zip),
                "HEAD",
            ],
            cwd=str(repo_root),
            check=True,
        )
        src_sha = sha256_file(src_zip)
        (out_dir / f"{src_zip.name}.sha256").write_text(f"{src_sha}  {src_zip.name}\n", encoding="utf-8")
        sums_lines.append(f"{src_sha}  {src_zip.name}")

    # Merge or write SHA256SUMS.txt
    sums_path = out_dir / "SHA256SUMS.txt"
    existing = {}
    if sums_path.exists():
        for line in sums_path.read_text(encoding="utf-8").splitlines():
            parts = line.strip().split(None, 1)
            if len(parts) == 2:
                existing[parts[1]] = parts[0]
    for line in sums_lines:
        hval, fname = line.split("  ", 1)
        existing[fname] = hval
    merged_sums = [f"{existing[k]}  {k}" for k in sorted(existing.keys())]
    sums_path.write_text("\n".join(merged_sums) + "\n", encoding="utf-8")

    notes = [
        f"## expstrap `{args.version}` (Portable Windows `x64` & `arm64`)",
        "",
        "Fast, lightweight, zero-bloat Windows Explorer replacement. Portable-only: extract anywhere and run `expstrap.exe` — no installer, no admin rights, and zero mandatory registry writes.",
        "",
        f"### Key Fixes & Highlights in `{args.version}`",
        "- **Eliminated Rapid-Click / Non-ASCII Filename Crashes (`0xE06D7363`):** Replaced all narrow ANSI (`CP_ACP`) `std::filesystem::path` conversions across preview, file operations, ZIP/Archive VFS, Multi-Rename, plugins, and shell bridges with explicit UTF-8 <-> UTF-16 (`PathUtils::from_utf8` / `PathUtils::to_utf8`), added `35 ms` `WM_TIMER` preview debouncing during rapid click/keyboard selection storms, and guarded `MainWindow::wnd_proc` + `refresh_preview()` against unhandled C++ exceptions.",
        "- **Fixed File, Folder, Drive, Grid & App Icons:** Upgraded `expstrap-thumbsvc` icon extraction to use Windows 11 `IShellItemImageFactory` (`SIIGBF_ICONONLY`) + 32-bit DIB `DrawIconEx` alpha rendering, separated per-path cache keys for `.exe`/`.lnk`/`.ico`/`.url`/drives from extension keys, added safe zero-I/O `SHGFI_USEFILEATTRIBUTES` fallback so transient worker timeouts never cache blank badges, rendered crisp Direct2D vector navigation glyphs, and embedded a multi-size `expstrap.ico` Win32 icon resource.",
        "- **First-Class Explorer Replacement (`Win+E`, Folders & `explorer.exe`) in Settings (`Ctrl+,`):** Added a prominent **Explorer Replacement** section + General quick-jump hero card with live status, zero-admin native Windows 10/11 `HKCU` `OpenNewWindow` CLSID `Win+E` override (works even when `expstrap.exe` is closed!), `Directory` + `Folder` + `Drive` shell verbs, optional UAC-elevated `explorer.exe` IFEO `--ifeo-shim` (`DEBUG_ONLY_THIS_PROCESS` shell pass-through), and 1-click **Restore Windows Defaults**.",
        "- **Out-of-Process Crash Isolation, Cascading Submenus, Multi-Rename (`Ctrl+Shift+R`) & 14 Themes:** Sandboxed thumbnail/codec worker (`expstrap-thumbsvc.exe`), `<30 ms` cascading shell/JSON context menus, regex batch rename with `Ctrl+Z` Undo, inline `.zip`/`.7z`/`.tar`/`.rar` + `sftp://`/`mtp://` VFS, and 14 hand-crafted JSON themes.",
        "- **EXPERIMENTAL System-Wide Open/Save Dialog Replacement — two independent modes (`Ctrl+,` → Integration):** (1) `integration.file_dialogs` (Method 1): `SetWinEventHook`-based overlay, zero foreign-process code; (2) `integration.file_dialogs_injection` (NEW, Method 2): a global `WH_GETMESSAGE` hook loads `expstrap-fdt.dll` into GUI processes, answering `CoCreateInstance(CLSID_FileOpenDialog/FileSaveDialog)` and `comdlg32!GetOpenFileNameW/GetSaveFileNameW` with expstrap via IAT detours (no remote threads, no code relocation); scoped via `integration.file_dialog_scope` (`open-and-save`/`open-only`/`save-only`), fail-safe to native dialogs on any error, elevated apps never hooked (UIPI), works while expstrap runs (`expstrap --fdt-hook` for a headless hook). Both off by default; Windows 10 & 11 only.",
        "- **Video / Audio / Font Quick View & Preview Pane Upgrade:** the legacy catch-all `AudioVideo` preview type is now dispatched as three distinct first-class types — `Video` (out-of-proc poster frame + codec/resolution metadata), `Audio` (48-bar amplitude waveform visualizer), and `Font` (pangram specimen incl. a Cyrillic sample, rendered in the pane and in Quick View) — honoring the `previewVideo` / `previewAudioWaveform` / `previewFonts` settings, and the Quick View footer scrub bar now activates for all media kinds.",
        "",
        "### SHA-256 Checksums",
        "```text",
        *merged_sums,
        "```",
        "",
    ]
    (out_dir / "RELEASE_NOTES.md").write_text("\n".join(notes), encoding="utf-8")
    print(f"Packaged {portable_zip} ({portable_zip.stat().st_size:,} bytes) sha256={portable_sha}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
