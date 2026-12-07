#!/usr/bin/env python3
"""
Cross-platform build helper for expstrap.
Supports native Windows (MSVC / Clang) as well as cross-compiling to win-x64 using Zig C++.
"""

import argparse
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path


def run(cmd: list[str], cwd: Path) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, cwd=str(cwd), check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description="Build expstrap, run unit tests, and optionally package portable zip.")
    parser.add_argument("--build-dir", default="build", help="CMake build directory")
    parser.add_argument("--release", action="store_true", default=True, help="Build in Release mode")
    parser.add_argument("--package", action="store_true", help="Package portable release zip into dist/")
    parser.add_argument("--version", default="0.0.1-alpha", help="Release version string")
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    build_dir = repo_root / args.build_dir
    cfg = "Release" if args.release else "Debug"

    cmake_cmd = ["cmake", "-B", str(build_dir), "-G", "Ninja", f"-DCMAKE_BUILD_TYPE={cfg}"]
    run(cmake_cmd, repo_root)
    run(["cmake", "--build", str(build_dir), "--config", cfg, "--parallel"], repo_root)
    run(["ctest", "--test-dir", str(build_dir), "--output-on-failure"], repo_root)

    if args.package and platform.system() == "Windows":
        run(
            [
                sys.executable,
                str(repo_root / "scripts" / "package_portable.py"),
                "--build-dir",
                str(build_dir),
                "--version",
                args.version,
                "--arch",
                "x64",
                "--out-dir",
                str(repo_root / "dist"),
                "--include-src",
            ],
            repo_root,
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
