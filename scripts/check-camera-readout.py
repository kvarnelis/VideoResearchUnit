#!/usr/bin/env python3
"""Verify every Camera status readout string fits whole inside kCameraReadout
using Rack's real Nunito-Bold font metrics."""

from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
FONT = "/Applications/VCV Rack 2 Pro.app/Contents/Resources/res/fonts/Nunito-Bold.ttf"
EM = 1.255
PX_PER_MM = 75.0 / 25.4  # Rack mm2px factor
PADDING_PX = 6.0         # box.size.x - 6.f in CameraReadout::draw

REQUIRED_STATUSES = (
    "LIVE",
    "WAITING",
    "NO CAMERA",
    "NO PERMISSION",
    "NO PICTURE",
    "NO FREE SLOT",
    "HELPER FAILED",
)


def measure_mm(text: str, size_mm: float) -> float:
    out = subprocess.run(
        ["magick", "-font", FONT, "-pointsize", "100", "label:" + text, "-format", "%w", "info:"],
        capture_output=True, text=True, check=True,
    )
    return float(out.stdout) / 100.0 * size_mm / EM


def main() -> None:
    layout = (ROOT / "src/camera_layout.hpp").read_text()
    client = (ROOT / "src/camera_client.hpp").read_text()

    m_box = re.search(r"kCameraReadout\[4\]\s*=\s*\{([^}]+)\}", layout)
    m_size = re.search(r"kCameraStatusTextMm\s*=\s*([\d.]+)f", layout)
    if not m_box or not m_size:
        sys.exit("Could not read kCameraReadout or kCameraStatusTextMm from src/camera_layout.hpp")

    box_w_mm = float(m_box.group(1).split(",")[2].strip().rstrip("f"))
    text_mm = float(m_size.group(1))
    usable_mm = box_w_mm - PADDING_PX / PX_PER_MM

    m_fn = re.search(r"statusText\(Status\s+status\)\s*\{(.*?)\n\}", client, re.S)
    if not m_fn:
        sys.exit("Could not parse statusText() in src/camera_client.hpp")
    found = re.findall(r'case\s+Status::\w+:\s*return\s+"([^"]+)";', m_fn.group(1))
    for required in REQUIRED_STATUSES:
        if required not in found:
            sys.exit(f"Missing expected Camera status string in statusText(): {required}")

    failures = []
    for label in found:
        w = measure_mm(label, text_mm)
        if w > usable_mm:
            failures.append(f"'{label}' is {w:.2f} mm at {text_mm} mm font (max {usable_mm:.2f} mm)")

    if failures:
        sys.exit("Camera readout overflow:\n  " + "\n  ".join(failures))
    print(f"Camera readout: all {len(found)} status strings fit within {usable_mm:.2f} mm at {text_mm} mm font")


if __name__ == "__main__":
    main()
