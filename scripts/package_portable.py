#!/usr/bin/env python3
"""
Stages and packages the self-contained portable expstrap distribution:

expstrap-<version>-win-<arch>/
├─ expstrap.exe
├─ expstrap/
│  └─ data/
│     ├─ contextmenu.json
│     ├─ themes/        (13 built-in JSON themes)
│     ├─ plugins/       (sample-columns, sample-preview)
│     └─ logs/
└─ README.txt

Produces:
- dist/expstrap-<version>-win-<arch>.zip
- dist/expstrap-<version>-src.zip (when --include-src is passed)
- dist/SHA256SUMS.txt
- dist/RELEASE_NOTES.md
"""

import argparse
import hashlib
import json
import os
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
            "label": "Copy Path",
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

PORTABLE_README_TXT = """expstrap 0.0.1-alpha (Portable Edition)
=======================================

Quick Start:
  1. Double-click expstrap.exe — the Home page opens immediately.
  2. No installer, no admin privileges, and no Windows Registry writes.
  3. All settings, themes, custom context menu commands, cache, and logs
     live right next to the binary inside expstrap/data/.

Useful Shortcuts:
  Ctrl+T / Ctrl+W       New tab / Close tab
  Ctrl+Tab              Cycle tabs
  F3                    Toggle Dual-Pane split view
  F4 / Ctrl+L           Toggle editable address bar (%ENV%, shell:, autocomplete)
  Ctrl+K / Ctrl+Shift+P Open fuzzy Command Palette
  F2                    Inline rename
  Alt+Enter             Properties dialog
  Ctrl+Z / Ctrl+Y       Undo / Redo file operations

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
    parser.add_argument("--version", default="0.0.1-alpha", help="Release version (e.g. 0.0.1-alpha)")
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

    # 1. Copy expstrap.exe
    exe_src = find_artifact(bin_dir, "expstrap.exe")
    shutil.copy2(exe_src, stage_root / "expstrap.exe")

    # 2. Seed contextmenu.json
    (data_dir / "contextmenu.json").write_text(json.dumps(SEEDED_CONTEXT_MENU, indent=2) + "\n", encoding="utf-8")

    # 3. Copy all built-in JSON themes
    for theme_json in sorted((repo_root / "src" / "Expstrap" / "Themes").glob("*.json")):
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

    # 6. Zip portable directory
    portable_zip = out_dir / f"{pkg_name}.zip"
    if portable_zip.exists():
        portable_zip.unlink()
    zip_directory(stage_root, portable_zip)
    portable_sha = sha256_file(portable_zip)

    sums_lines = [f"{portable_sha}  {portable_zip.name}"]
    src_sha = ""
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
        sums_lines.append(f"{src_sha}  {src_zip.name}")

    (out_dir / "SHA256SUMS.txt").write_text("\n".join(sums_lines) + "\n", encoding="utf-8")

    notes = [
        f"## expstrap `{args.version}` (Portable Windows {args.arch})",
        "",
        "Fast, lightweight, zero-bloat Windows Explorer replacement. Portable-only: extract anywhere and run `expstrap.exe` — no installer, no admin rights, and no registry writes.",
        "",
        "### Highlights",
        "- **Instant Cold Start:** Native C++20 + Direct2D/DirectWrite single-file `expstrap.exe` (~1.5 MB) opens directly to the Home page with a non-blocking first-run setup card.",
        "- **Two-Layer Fast Context Menu (<30 ms):** Real Windows Shell `IContextMenu` items + user-editable `expstrap/data/contextmenu.json` + built-in GUI editor.",
        "- **Full Explorer Parity + Power Tools:** Tabs, Dual-Pane (`F3`), hybrid Breadcrumb/Editable Address Bar (`%ENV%`, `shell:`, autocomplete), `IFileOperation` copy/move/delete/rename with undo (`Ctrl+Z`), built-in ZIP/Unzip, `BCrypt` SHA-256, Windows Search index + fallback, and live Preview Pane.",
        "- **13 Shipped JSON Themes:** `default`, `amoled`, `windows-xp`, `windows-98`, `windows-7-aero`, `macos-like`, `cyberpunk`, `crt-terminal`, `paper`, `nord`, `gruvbox`, `expstrap-original-1` (Ember), and `expstrap-original-2` (Deep Sea).",
        "- **Plugin System:** Includes `sample-columns` (line counts) and `sample-preview` (Markdown preview).",
        "",
        "### SHA-256 Checksums",
        "```text",
        *sums_lines,
        "```",
    ]
    (out_dir / "RELEASE_NOTES.md").write_text("\n".join(notes) + "\n", encoding="utf-8")

    print(f"Packaged {portable_zip} ({portable_zip.stat().st_size / 1024:.1f} KB) SHA256={portable_sha}")
    if src_sha:
        print(f"Packaged {src_zip} ({src_zip.stat().st_size / 1024:.1f} KB) SHA256={src_sha}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
