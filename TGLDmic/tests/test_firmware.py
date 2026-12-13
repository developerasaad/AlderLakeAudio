import importlib.util
import pathlib
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("firmware", ROOT / "tools/verify-adl-firmware.py")
fw = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fw)

class FirmwareTests(unittest.TestCase):
    def test_rejects_bad_firmware(self):
        for data in (b"", b"XMan" + bytes(525052)):
            with self.assertRaises(ValueError):
                fw.validate(data)

    def test_generator_default_and_reject(self):
        with tempfile.TemporaryDirectory() as tmp:
            dest = pathlib.Path(tmp) / "Firmware.c"
            cmd = [sys.executable, str(ROOT / "tools/gen-fw.py"), "-o", str(dest)]
            subprocess.run(cmd, check=True)
            self.assertIn("kSofAdlRiSize = 0", dest.read_text())
            bad = pathlib.Path(tmp) / "bad.ri"
            bad.write_bytes(b"XMan")
            self.assertNotEqual(subprocess.run(cmd + ["--adl", str(bad)], capture_output=True).returncode, 0)

if __name__ == "__main__":
    unittest.main()
