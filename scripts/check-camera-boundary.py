#!/usr/bin/env python3
"""Reject camera capture classes, authorization selectors, CMIO/ContinuityCapture
patterns and CoreMediaIO links in the Rack plugin and bundled frame-sharing framework."""

from pathlib import Path
import subprocess
import sys
import tempfile

FORBIDDEN_BYTES = (
    b"AVCapture",
    b"requestAccessForMediaType:",
    b"authorizationStatusForMediaType:",
    b"CMIO",
    b"CoreMediaIO",
    b"ContinuityCapture",
    b"responsibility_get_pid_responsible_for_pid",
)

MACHO_MAGICS = (
    b"\xcf\xfa\xed\xfe",  # MH_MAGIC_64
    b"\xce\xfa\xed\xfe",  # MH_MAGIC
    b"\xca\xfe\xba\xbe",  # FAT_MAGIC
    b"\xbe\xba\xfe\xca",  # FAT_CIGAM
)


def check_binary(binary: Path) -> str | None:
    if not binary.is_file():
        return f"{binary}: file not found"
    data = binary.read_bytes()
    for symbol in FORBIDDEN_BYTES:
        if symbol in data:
            return f"{binary}: forbidden camera API pattern: {symbol.decode()}"
    if data[:4] in MACHO_MAGICS:
        proc = subprocess.run(["otool", "-L", str(binary)], capture_output=True, text=True)
        if proc.returncode != 0:
            return f"{binary}: otool -L failed: {proc.stderr.strip()}"
        if "CoreMediaIO" in proc.stdout:
            return f"{binary}: forbidden CoreMediaIO library link"
    return None


def self_test() -> None:
    with tempfile.TemporaryDirectory(prefix="vru-boundary-selftest-") as tmp:
        clean = Path(tmp) / "clean.bin"
        clean.write_bytes(b"Video Research Unit plugin test bytes")
        err = check_binary(clean)
        if err is not None:
            sys.exit(f"boundary self-test failed on clean fixture: {err}")
        for pattern in FORBIDDEN_BYTES:
            fixture = Path(tmp) / f"bad-{pattern.decode().replace(':', '')}.bin"
            fixture.write_bytes(b"prefix " + pattern + b" suffix")
            if check_binary(fixture) is None:
                sys.exit(f"boundary self-test failed to reject pattern: {pattern.decode()}")
    print("check-camera-boundary.py: self-test passed")


def main(argv: list[str]) -> None:
    args = argv[1:]
    if not args:
        sys.exit("Usage: check-camera-boundary.py [--self-test] <binary> [<binary> ...]")
    if "--self-test" in args:
        self_test()
        args = [a for a in args if a != "--self-test"]
    for raw in args:
        binary = Path(raw)
        err = check_binary(binary)
        if err is not None:
            sys.exit(err)
        print(f"{binary}: no forbidden camera APIs or CoreMediaIO link")


if __name__ == "__main__":
    main(sys.argv)
