#!/usr/bin/env python3
"""Exercise real helper lifetimes without accessing a camera, with guaranteed cleanup
on timeouts and subprocess failures."""

import os
from pathlib import Path
import plistlib
import shutil
import signal
import subprocess
import sys
import tempfile
import time


def alive(pid: int) -> bool:
    if pid <= 1:
        return False
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def is_vru_camera_helper(pid: int, app_path: str) -> bool:
    if not alive(pid):
        return False
    proc = subprocess.run(["ps", "-p", str(pid), "-o", "args="], capture_output=True, text=True)
    if proc.returncode != 0:
        return False
    expected = str((Path(app_path) / "Contents/MacOS/VRU Camera").resolve())
    cmdline = proc.stdout.strip()
    return expected in cmdline or "VRU Camera.app/Contents/MacOS/VRU Camera" in cmdline


def cleanup_root(root: Path, app_path: str, extra_pids: list[int] | None = None) -> None:
    pids: set[int] = set(extra_pids or [])
    if root.is_dir():
        for status_file in root.rglob("status.plist"):
            try:
                (status_file.parent / "quit").touch()
            except OSError:
                pass
            try:
                with status_file.open("rb") as fh:
                    data = plistlib.load(fh)
                if isinstance(data, dict) and isinstance(data.get("pid"), int):
                    pids.add(data["pid"])
            except Exception:
                pass
    deadline = time.monotonic() + 1.5
    while any(is_vru_camera_helper(p, app_path) for p in pids) and time.monotonic() < deadline:
        time.sleep(0.02)
    for pid in pids:
        if is_vru_camera_helper(pid, app_path):
            try:
                os.kill(pid, signal.SIGTERM)
            except OSError:
                pass
    shutil.rmtree(root, ignore_errors=True)


def main() -> None:
    binary, app = [str(Path(name).resolve()) for name in sys.argv[1:3]]

    main_root = Path(tempfile.mkdtemp(prefix="vru-camera-main-"))
    os.chmod(main_root, 0o700)
    try:
        subprocess.run([binary, app, "--root", str(main_root)], check=True, timeout=90)
    finally:
        cleanup_root(main_root, app)

    parent_root = Path(tempfile.mkdtemp(prefix="vru-camera-parent-"))
    os.chmod(parent_root, 0o700)
    workers: list[int] = []
    try:
        completed = subprocess.run(
            [binary, app, "--root", str(parent_root), "--parent-exit"],
            check=True, capture_output=True, text=True, timeout=25,
        )
        lines = completed.stdout.splitlines()
        workers = [int(x) for x in lines[0].split()]
        until = time.monotonic() + 3.0
        while any(alive(p) for p in workers) and time.monotonic() < until:
            time.sleep(0.02)
        assert not any(alive(p) for p in workers), (
            "helper stayed alive after parent exited with current lease"
        )
        print("Catalog and capture helpers exited with live leases when the launcher exited")
    finally:
        cleanup_root(parent_root, app, workers)


if __name__ == "__main__":
    main()
