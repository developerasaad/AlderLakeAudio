#!/usr/bin/env python3
# Derived from TGLDmic: Copyright (c) 2026, Konstantinos (labrouss) and
# TGLDmic contributors. BSD-3-Clause; see TGLDmic/LICENSE.
# Modifications: Copyright (c) 2026 Asaad Khan. All rights reserved.
# See LICENSE and NOTICE at the repository root.
"""Verify or fetch the pinned Intel-signed SOF 2.2 ADL IPC3 candidate, or verify
the firmware embedded in a generated kext source file. No hardware access.

Modes:
  verify-adl-firmware.py <sof-adl.ri>              verify a firmware image file
  verify-adl-firmware.py <dest> --fetch            download + verify into <dest>
  verify-adl-firmware.py <Firmware.c> --embedded   verify the embedded C array
                                                   (kSofAdlRi[]) hashes to the
                                                   pinned/manifest SHA-256
  ... [--manifest <manifest.json>]                 compare against a manifest's
                                                   sof-adl.ri sha256 instead of
                                                   the built-in pinned constant
"""
import argparse
import hashlib
import json
import pathlib
import re
import struct
import urllib.request

SHA256 = "294e5a51b1d3fc4ceda57780927c2a2ec95bb5d23477f879a9fb648c6c01cb30"
SIZE = 525056
URL = "https://raw.githubusercontent.com/thesofproject/sof-bin/68300546a0279f7b244c223606bfcf760c00136f/v2.2.x/sof-v2.2/intel-signed/sof-adl.ri"
LICENSE_URL = "https://raw.githubusercontent.com/thesofproject/sof-bin/68300546a0279f7b244c223606bfcf760c00136f/LICENCE.Intel"


def validate(data, expected_sha=SHA256, expected_size=SIZE):
    if len(data) != expected_size or hashlib.sha256(data).hexdigest() != expected_sha:
        raise ValueError("ADL firmware size or SHA-256 mismatch")
    if data[:4] != b"XMan":
        raise ValueError("missing XMan")
    offset = struct.unpack_from("<I", data, 4)[0]
    if offset != 768 or data[offset:offset + 4] != b"$CPD":
        raise ValueError("invalid extended manifest / CPD")
    return offset


def manifest_sha(manifest_path):
    """Return the pinned sof-adl.ri sha256/size from a firmware manifest.json."""
    doc = json.loads(pathlib.Path(manifest_path).read_text())
    for entry in doc.get("files", []):
        if entry.get("filename") == "sof-adl.ri":
            return entry["sha256"], int(entry["size"])
    raise ValueError("sof-adl.ri not found in manifest")


def parse_embedded(c_source):
    """Extract (bytes, emitted_sha256, emitted_size) for kSofAdlRi from a
    gen-fw.py generated C source file."""
    m = re.search(r"kSofAdlRi\[\]\s*=\s*\{(.*?)\};", c_source, re.S)
    if not m:
        raise ValueError("kSofAdlRi[] array not found")
    body = m.group(1)
    data = bytes(int(tok, 16) for tok in re.findall(r"0x[0-9a-fA-F]{1,2}", body))
    size_m = re.search(r"kSofAdlRiSize\s*=\s*(\d+)", c_source)
    sha_m = re.search(r'kSofAdlRiSha256\[\]\s*=\s*"([0-9a-fA-F]*)"', c_source)
    emitted_size = int(size_m.group(1)) if size_m else None
    emitted_sha = sha_m.group(1) if sha_m else None
    return data, emitted_sha, emitted_size


def verify_embedded(path, expected_sha, expected_size):
    data, emitted_sha, emitted_size = parse_embedded(pathlib.Path(path).read_text())
    computed = hashlib.sha256(data).hexdigest()
    if len(data) != expected_size:
        raise ValueError(f"embedded array size {len(data)} != pinned {expected_size}")
    if computed != expected_sha:
        raise ValueError(f"embedded array SHA-256 {computed} != pinned {expected_sha}")
    if emitted_sha is not None and emitted_sha.lower() != expected_sha:
        raise ValueError(f"emitted kSofAdlRiSha256 {emitted_sha} != pinned {expected_sha}")
    if emitted_size is not None and emitted_size != expected_size:
        raise ValueError(f"emitted kSofAdlRiSize {emitted_size} != pinned {expected_size}")
    # The embedded array is the raw .ri image, so the manifest structure holds too.
    validate(data, expected_sha, expected_size)
    return computed


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("path", type=pathlib.Path)
    parser.add_argument("--fetch", action="store_true")
    parser.add_argument("--embedded", action="store_true",
                        help="verify the embedded kSofAdlRi[] array in a generated C source")
    parser.add_argument("--manifest", type=pathlib.Path,
                        help="compare against a firmware manifest.json instead of the pinned constant")
    args = parser.parse_args()

    expected_sha, expected_size = SHA256, SIZE
    if args.manifest:
        expected_sha, expected_size = manifest_sha(args.manifest)

    if args.embedded:
        digest = verify_embedded(args.path, expected_sha, expected_size)
        print(f"Embedded ADL array verified: {expected_size} bytes, SHA256 {digest}")
        return

    if args.fetch:
        with urllib.request.urlopen(URL, timeout=30) as response:
            data = response.read(expected_size + 1)
        validate(data, expected_sha, expected_size)
        args.path.parent.mkdir(parents=True, exist_ok=True)
        args.path.write_bytes(data)
    else:
        data = args.path.read_bytes()
    print(f"SOF ADL candidate verified: {len(data)} bytes, payload offset {validate(data, expected_sha, expected_size)}, SHA256 {expected_sha}")


if __name__ == "__main__":
    main()
