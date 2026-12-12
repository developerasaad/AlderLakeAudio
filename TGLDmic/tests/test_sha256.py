# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026, TGLDmic contributors.
# Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
"""Host test for the firmware integrity gate (task 8.4, Req 7.6/7.7/7.8):

1. Compiles tests/host_sha256.cpp (the kext's embedded Sha256.hpp) with the CLT
   compiler and runs the FIPS 180-4 known-answer self-check.
2. If the pinned sof-adl.ri is present, hashes it through the kernel code path
   and asserts it produces 294e5a51... (the hash the driver verifies at boot).
3. Confirms gen-fw.py embeds the pinned SHA-256/size and verify-adl-firmware.py
   --embedded accepts the generated array against the manifest hash.
"""
import hashlib
import importlib.util
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
WORKSPACE = ROOT.parents[1]            # .../Audio (fork is forks/TGLDmic)
PINNED_SHA = "294e5a51b1d3fc4ceda57780927c2a2ec95bb5d23477f879a9fb648c6c01cb30"
PINNED_SIZE = 525056

spec = importlib.util.spec_from_file_location("verifyadl", ROOT / "tools/verify-adl-firmware.py")
vfy = importlib.util.module_from_spec(spec)
spec.loader.exec_module(vfy)


def find_compiler():
    for name in ("c++", "clang++", "g++"):
        if shutil.which(name):
            return name
    return None


def find_sof_adl():
    for cand in (
        WORKSPACE / "firmware/sof-adl.ri",
        ROOT / "firmware/sof-adl.ri",
        ROOT / "firmware/intel/sof-adl.ri",
    ):
        if cand.is_file():
            return cand
    return None


def find_manifest():
    for cand in (WORKSPACE / "firmware/manifest.json", ROOT / "firmware/manifest.json"):
        if cand.is_file():
            return cand
    return None


class Sha256HostTests(unittest.TestCase):
    def test_kernel_sha256_against_firmware(self):
        cxx = find_compiler()
        if not cxx:
            self.skipTest("no C++ compiler available")
        with tempfile.TemporaryDirectory() as tmp:
            binp = pathlib.Path(tmp) / "host_sha256"
            subprocess.run(
                [cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                 "-I", str(ROOT / "kext/TGLDmic"),
                 str(ROOT / "tests/host_sha256.cpp"), "-o", str(binp)],
                check=True)
            # Known-answer self-check (no args).
            out = subprocess.run([str(binp)], check=True, capture_output=True, text=True).stdout
            self.assertIn("known-answer vectors: OK", out)

            # Hash the real pinned firmware through the kernel code and assert it
            # matches the hash the driver verifies at boot.
            sof = find_sof_adl()
            if sof:
                res = subprocess.run([str(binp), str(sof), PINNED_SHA],
                                     capture_output=True, text=True)
                self.assertEqual(res.returncode, 0, res.stderr)
                self.assertIn(PINNED_SHA, res.stdout)
                self.assertIn("matches MSI profile pinned firmware identity: yes", res.stdout)
                # Cross-check against Python's hashlib on the same bytes.
                self.assertEqual(hashlib.sha256(sof.read_bytes()).hexdigest(), PINNED_SHA)

    def test_gen_fw_embeds_pinned_hash_and_verify_embedded(self):
        sof = find_sof_adl()
        if not sof:
            self.skipTest("pinned sof-adl.ri not present")
        with tempfile.TemporaryDirectory() as tmp:
            out_c = pathlib.Path(tmp) / "Firmware.c"
            subprocess.run([sys.executable, str(ROOT / "tools/gen-fw.py"),
                            "--adl", str(sof), "-o", str(out_c)], check=True)
            text = out_c.read_text()
            self.assertIn(f'kSofAdlRiSha256[] = "{PINNED_SHA}"', text)
            self.assertIn(f"kSofAdlRiPinnedSize = {PINNED_SIZE}", text)

            # verify-adl-firmware.py --embedded against the built-in pinned hash...
            digest = vfy.verify_embedded(out_c, PINNED_SHA, PINNED_SIZE)
            self.assertEqual(digest, PINNED_SHA)

            # ...and against the firmware manifest.json if present.
            man = find_manifest()
            if man:
                sha, size = vfy.manifest_sha(man)
                self.assertEqual(sha, PINNED_SHA)
                self.assertEqual(size, PINNED_SIZE)
                self.assertEqual(vfy.verify_embedded(out_c, sha, size), sha)

    def test_verify_embedded_rejects_tampered_array(self):
        sof = find_sof_adl()
        if not sof:
            self.skipTest("pinned sof-adl.ri not present")
        with tempfile.TemporaryDirectory() as tmp:
            out_c = pathlib.Path(tmp) / "Firmware.c"
            subprocess.run([sys.executable, str(ROOT / "tools/gen-fw.py"),
                            "--adl", str(sof), "-o", str(out_c)], check=True)
            # Flip one byte in the embedded array; the recomputed hash must fail.
            text = out_c.read_text().replace("0x58,", "0x59,", 1)
            tampered = pathlib.Path(tmp) / "Tampered.c"
            tampered.write_text(text)
            with self.assertRaises(ValueError):
                vfy.verify_embedded(tampered, PINNED_SHA, PINNED_SIZE)


if __name__ == "__main__":
    unittest.main()
