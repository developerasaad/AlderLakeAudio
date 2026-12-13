# Derived from TGLDmic: Copyright (c) 2026, Konstantinos (labrouss) and
# TGLDmic contributors. BSD-3-Clause; see TGLDmic/LICENSE.
# Modifications: Copyright (c) 2026 Asaad Khan. All rights reserved.
# See LICENSE and NOTICE at the repository root.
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

    def test_generator_requires_the_pinned_image(self):
        with tempfile.TemporaryDirectory() as tmp:
            dest = pathlib.Path(tmp) / "Firmware.c"
            cmd = [sys.executable, str(ROOT / "tools/gen-fw.py"), "-o", str(dest)]
            # No image: refused, nothing written.
            self.assertNotEqual(subprocess.run(cmd, capture_output=True).returncode, 0)
            self.assertFalse(dest.exists())
            bad = pathlib.Path(tmp) / "bad.ri"
            bad.write_bytes(b"XMan")
            self.assertNotEqual(subprocess.run(cmd + ["--adl", str(bad)], capture_output=True).returncode, 0)
            subprocess.run(cmd + ["--adl", str(ROOT / "firmware/intel/sof-adl.ri")], check=True)
            text = dest.read_text()
            self.assertIn("kSofAdlRiSize = 525056", text)
            self.assertNotIn("kSofTglRi", text)
            self.assertNotIn("kSofCmlRi", text)
if __name__ == "__main__":
    unittest.main()
