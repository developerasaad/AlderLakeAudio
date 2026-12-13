#!/usr/bin/env python3
"""Verify or fetch the pinned Intel-signed SOF 2.2 ADL IPC3 candidate. No hardware access."""
import argparse
import hashlib
import pathlib
import struct
import urllib.request

SHA256 = "294e5a51b1d3fc4ceda57780927c2a2ec95bb5d23477f879a9fb648c6c01cb30"
SIZE = 525056
URL = "https://raw.githubusercontent.com/thesofproject/sof-bin/68300546a0279f7b244c223606bfcf760c00136f/v2.2.x/sof-v2.2/intel-signed/sof-adl.ri"
LICENSE_URL = "https://raw.githubusercontent.com/thesofproject/sof-bin/68300546a0279f7b244c223606bfcf760c00136f/LICENCE.Intel"


def validate(data):
    if len(data) != SIZE or hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError("ADL firmware size or SHA-256 mismatch")
    if data[:4] != b"XMan":
        raise ValueError("missing XMan")
    offset = struct.unpack_from("<I", data, 4)[0]
    if offset != 768 or data[offset:offset + 4] != b"$CPD":
        raise ValueError("invalid extended manifest / CPD")
    return offset


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("path", type=pathlib.Path)
    parser.add_argument("--fetch", action="store_true")
    args = parser.parse_args()
    if args.fetch:
        with urllib.request.urlopen(URL, timeout=30) as response:
            data = response.read(SIZE + 1)
        validate(data)
        args.path.parent.mkdir(parents=True, exist_ok=True)
        args.path.write_bytes(data)
    else:
        data = args.path.read_bytes()
    print(f"SOF ADL candidate verified: {len(data)} bytes, payload offset {validate(data)}, SHA256 {SHA256}")


if __name__ == "__main__":
    main()
