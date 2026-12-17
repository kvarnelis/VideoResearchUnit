#!/usr/bin/env python3
"""Make room for the wider VRU panels in a copy of a Rack patch.

python3 scripts/space-vru-panels.py Original.vcv
python3 scripts/space-vru-panels.py Original.vcv "Roomier copy.vcv"

The first form reports changes only. The second requires a new filename.
Plain JSON and Rack's zstd tar archives are supported. Nothing is extracted.
"""
import argparse
import io
import json
from pathlib import Path
import subprocess
import tarfile

WIDTHS = {"DeflectionYoke": 37, "ScanProcessor": 39}
ZSTD = b"\x28\xb5\x2f\xfd"


def space_panels(patch):
    rows = {}
    for module in patch["modules"]:
        rows.setdefault(module["pos"][1], []).append(module)
    moved = 0
    for row in rows.values():
        shift = 0
        right = None
        for module in sorted(row, key=lambda item: item["pos"][0]):
            x = module["pos"][0]
            if right is not None:
                # Shift every remaining neighbour together. Their mutual gaps
                # survive even if the patch uses other plugins or expanders.
                shift = max(shift, right - x)
            if shift:
                module["pos"][0] = x + shift
                moved += 1
            width = WIDTHS.get(module["model"]) if module["plugin"] == "VideoResearchUnit" else None
            right = x + shift + width if width else None
    return moved


def update_json(data):
    patch = json.loads(data)
    moved = space_panels(patch)
    if not moved:
        return data, 0
    result = (json.dumps(patch, indent=2, ensure_ascii=False, allow_nan=False) + "\n").encode()
    if json.loads(result) != patch:
        raise ValueError("Could not round-trip the patch data")
    return result, moved


def update(data):
    if not data.startswith(ZSTD):
        return update_json(data)
    raw = subprocess.run(["zstd", "-qdc"], input=data, stdout=subprocess.PIPE, check=True).stdout
    with tarfile.open(fileobj=io.BytesIO(raw), mode="r:") as source:
        candidates = [m for m in source if m.isfile() and m.name in ("patch.json", "./patch.json")]
        if len(candidates) != 1:
            raise ValueError("Expected one patch.json at the top of the archive")
        target = candidates[0]
        content, moved = update_json(source.extractfile(target).read())
        if not moved:
            return data, 0
        out = io.BytesIO()
        with tarfile.open(fileobj=out, mode="w") as dest:
            for item in source.getmembers():
                if item is target:
                    item.size = len(content)
                    item.pax_headers.pop("size", None)
                    dest.addfile(item, io.BytesIO(content))
                else:
                    dest.addfile(item, source.extractfile(item) if item.isfile() else None)
    result = subprocess.run(["zstd", "-qc"], input=out.getvalue(), stdout=subprocess.PIPE, check=True)
    return result.stdout, moved


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path, nargs="?", help="new file, never overwritten")
    args = parser.parse_args()
    try:
        result, count = update(args.source.read_bytes())
        if args.output is None:
            print(f"{count} module(s) would move. The original is unchanged.")
        else:
            with args.output.open("xb") as dest:
                dest.write(result)
            print(f"Saved {args.output} with {count} module(s) moved.")
    except (OSError, KeyError, ValueError, TypeError, IndexError, tarfile.TarError, subprocess.CalledProcessError) as e:
        parser.error(str(e))


if __name__ == "__main__":
    main()
