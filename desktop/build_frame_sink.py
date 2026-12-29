#!/usr/bin/env python3
"""Build the standalone ESP32 frame transport helper with PyInstaller."""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "desktop" / "esp32_serial_frame_sink.py"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output-dir", type=Path, default=ROOT / "build" / "desktop")
    parser.add_argument("--name", default="esp32-frame-sink")
    args = parser.parse_args()

    if not SOURCE.exists():
        raise SystemExit(f"Missing source file: {SOURCE}")
    if shutil.which("pyinstaller") is None:
        try:
            subprocess.run([sys.executable, "-m", "PyInstaller", "--version"], check=True)
        except (OSError, subprocess.CalledProcessError):
            raise SystemExit(
                "PyInstaller is required. Install desktop/requirements-build.txt first."
            )

    output_dir = args.output_dir.expanduser().resolve()
    work_dir = ROOT / "build" / "pyinstaller-work"
    spec_dir = ROOT / "build" / "pyinstaller-spec"
    output_dir.mkdir(parents=True, exist_ok=True)
    work_dir.mkdir(parents=True, exist_ok=True)
    spec_dir.mkdir(parents=True, exist_ok=True)

    command = [
        sys.executable,
        "-m",
        "PyInstaller",
        "--clean",
        "--noconfirm",
        "--onefile",
        "--name",
        args.name,
        "--distpath",
        str(output_dir),
        "--workpath",
        str(work_dir),
        "--specpath",
        str(spec_dir),
        str(SOURCE),
    ]
    subprocess.run(command, check=True, cwd=ROOT)

    suffix = ".exe" if os.name == "nt" else ""
    result = output_dir / f"{args.name}{suffix}"
    if not result.exists():
        raise SystemExit(f"PyInstaller did not produce {result}")
    print(result)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
