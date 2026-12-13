#!/usr/bin/env python3
# Derived from TGLDmic: Copyright (c) 2026, Konstantinos (labrouss) and
# TGLDmic contributors. BSD-3-Clause; see TGLDmic/LICENSE.
# Modifications: Copyright (c) 2026 Asaad Khan. All rights reserved.
# See LICENSE and NOTICE at the repository root.
"""Embed the pinned Intel-signed Alder Lake SOF firmware in TGLDmic."""

import argparse
import hashlib
import struct

ADL_SHA256 = "294e5a51b1d3fc4ceda57780927c2a2ec95bb5d23477f879a9fb648c6c01cb30"
ADL_SIZE = 525056


def write_array(destination, name, data, filename):
    destination.write("// Embedded unmodified Intel-signed SOF firmware; see LICENSES.\n")
    destination.write("// Generated from %s (%d bytes).\n" % (filename, len(data)))
    destination.write("__attribute__((aligned(16))) const unsigned char %s[] = {\n" % name)
    for offset in range(0, len(data), 24):
        destination.write(",".join("0x%02x" % byte for byte in data[offset:offset + 24]) + ",\n")
    destination.write("};\nconst unsigned int %sSize = %d;\n\n" % (name, len(data)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--adl", help="Pinned Intel-signed Alder Lake SOF firmware")
    parser.add_argument("-o", "--output", required=True, help="Generated C source path")
    args = parser.parse_args()

    data = b""
    if args.adl:
        data = open(args.adl, "rb").read()
        if len(data) != ADL_SIZE or hashlib.sha256(data).hexdigest() != ADL_SHA256:
            raise ValueError("unverified Alder Lake firmware")
        if data[:4] != b"XMan" or struct.unpack_from("<I", data, 4)[0] != 768 or data[768:772] != b"$CPD":
            raise ValueError("invalid Alder Lake firmware manifest")

    with open(args.output, "w") as destination:
        destination.write("// Copyright (c) 2026 Asaad Khan.\n")
        destination.write("// All rights reserved.\n")
        destination.write("// Auto-generated firmware table for TGLDmic.\n\n")
        # Unsupported legacy firmware symbols remain zero-valued so the imported
        # driver code cannot select an image outside the supported hardware gate.
        destination.write("const unsigned char kSofTglRi[] = {0};\nconst unsigned int kSofTglRiSize = 0;\n\n")
        destination.write("const unsigned char kSofCmlRi[] = {0};\nconst unsigned int kSofCmlRiSize = 0;\n\n")
        if data:
            write_array(destination, "kSofAdlRi", data, args.adl)
        else:
            destination.write("const unsigned char kSofAdlRi[] = {0};\nconst unsigned int kSofAdlRiSize = 0;\n\n")
        digest = hashlib.sha256(data).hexdigest() if data else ""
        destination.write('const char kSofAdlRiSha256[] = "%s";\n' % digest)
        destination.write("const unsigned int kSofAdlRiPinnedSize = %d;\n" % len(data))


if __name__ == "__main__":
    main()
