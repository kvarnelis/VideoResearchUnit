"""An old patch can be opened with wider panels without losing any data."""
import io
import json
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "space-vru-panels.py"
update = runpy.run_path(str(SCRIPT))["update"]


class PanelSpacing(unittest.TestCase):
    def setUp(self):
        placements = [
            ("ScanProcessor", 4, 0), ("Display", 17, 0), ("DeflectionYoke", 47, 0), ("Display", 68, 0),
            ("ScanProcessor", -50, 1), ("Display", 10, 1), ("DeflectionYoke", 0, 2), ("Display", 20, 2)]
        self.patch = {"modules": [{"plugin": "VideoResearchUnit", "model": name, "id": i, "pos": [x, y],
                                   "data": {"text": "Keep this – and π"}} for i, (name, x, y) in enumerate(placements)],
                      "cables": [{"id": 13, "outputModuleId": 0, "inputModuleId": 1}]}
        self.patch["modules"][6]["plugin"] = "Other"
        self.original = json.dumps(self.patch).encode()

    def check_patch(self, raw):
        expected = json.loads(self.original)
        for module, x in zip(expected["modules"], [4, 43, 73, 110, -50, 10, 0, 20]):
            module["pos"][0] = x
        self.assertEqual(json.loads(raw), expected)

    def test_json(self):
        raw, moved = update(self.original)
        self.assertEqual(moved, 3)
        self.check_patch(raw)
        self.assertEqual(update(raw), (raw, 0))

    @unittest.skipUnless(shutil.which("zstd"), "zstd needed for compressed patches")
    def test_archive(self):
        buf = io.BytesIO()
        members = {"./patch.json": self.original, "modules/20/picture.bin": bytes(range(256))}
        with tarfile.open(fileobj=buf, mode="w") as archive:
            for name, content in members.items():
                info = tarfile.TarInfo(name)
                info.size = len(content)
                archive.addfile(info, io.BytesIO(content))
        data = subprocess.check_output(["zstd", "-qc"], input=buf.getvalue())
        raw, moved = update(data)
        self.assertEqual(moved, 3)
        self.assertEqual(update(raw), (raw, 0))
        body = subprocess.check_output(["zstd", "-qdc"], input=raw)
        with tarfile.open(fileobj=io.BytesIO(body)) as result:
            self.assertEqual(result.getnames(), list(members))
            self.check_patch(result.extractfile("./patch.json").read())
            self.assertEqual(result.extractfile("modules/20/picture.bin").read(), bytes(range(256)))

    def test_original_untouched(self):
        with tempfile.TemporaryDirectory() as folder:
            source, dest = Path(folder) / "old.vcv", Path(folder) / "new.vcv"
            source.write_bytes(self.original)
            command = [sys.executable, str(SCRIPT), str(source)]
            self.assertIn(b"would move", subprocess.check_output(command))
            self.assertNotEqual(subprocess.run(command + [str(source)], capture_output=True).returncode, 0)
            self.assertEqual(source.read_bytes(), self.original)
            subprocess.check_output(command + [str(dest)])
            self.check_patch(dest.read_bytes())
            self.assertEqual(source.read_bytes(), self.original)


if __name__ == "__main__":
    unittest.main()
