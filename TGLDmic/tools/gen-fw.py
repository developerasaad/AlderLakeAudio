#!/usr/bin/env python3
"""Embed SOF firmware images in the kext:
   gen-fw.py --tgl <sof-tgl.ri> --cml <sof-cml.ri> -o <out.c>
   or legacy: gen-fw.py <input.ri> <out.c>

For the pinned Intel-signed ADL image (--adl) the generator also emits the
pinned SHA-256 and size as C string/int constants next to the embedded array
(kSofAdlRiSha256 / kSofAdlRiPinnedSize). This keeps the compile-time integrity
constants in lock-step with firmware/manifest.json, and lets a host-side check
(tools/verify-adl-firmware.py --embedded) confirm the embedded array bytes hash
to the same value the driver verifies at boot (task 8.4, Req 7.6/7.7/7.8).
"""
import sys, argparse, hashlib, struct

# Pinned Intel-signed SOF 2.2 ADL firmware identity (firmware/manifest.json).
ADL_SHA256 = "294e5a51b1d3fc4ceda57780927c2a2ec95bb5d23477f879a9fb648c6c01cb30"
ADL_SIZE = 525056

def write_array(f, var_name, data, filename):
    f.write("// Generated from %s (%d bytes) - SOF firmware, BSD-3-Clause (thesofproject/sof-bin)\n"
            % (filename.split('/')[-1], len(data)))
    f.write("__attribute__((aligned(16))) const unsigned char %s[] = {\n" % var_name)
    for i in range(0, len(data), 24):
        f.write(",".join("0x%02x" % b for b in data[i:i + 24]) + ",\n")
    f.write("};\nconst unsigned int %sSize = %d;\n\n" % (var_name, len(data)))

def write_adl_pin(f, data):
    """Emit the pinned SHA-256 (as the actual array digest) and size constants."""
    digest = hashlib.sha256(data).hexdigest() if data else ""
    f.write("// Pinned integrity constants for the embedded ADL image (firmware/manifest.json).\n")
    f.write("// kSofAdlRiSha256 is the SHA-256 of the bytes embedded above; the driver\n")
    f.write("// (DspBoot.cpp) recomputes and compares against the profile-pinned hash.\n")
    f.write('const char kSofAdlRiSha256[] = "%s";\n' % digest)
    f.write("const unsigned int kSofAdlRiPinnedSize = %d;\n\n" % (len(data) if data else 0))

def main():
    if len(sys.argv) == 3 and not sys.argv[1].startswith("-"):
        # Legacy positional usage
        data = open(sys.argv[1], "rb").read()
        with open(sys.argv[2], "w") as f:
            write_array(f, "kSofTglRi", data, sys.argv[1])
            # If only 1 file provided in legacy mode, also provide kSofCmlRi as alias
            write_array(f, "kSofCmlRi", data, sys.argv[1])
        return

    parser = argparse.ArgumentParser()
    parser.add_argument("--tgl", required=False, help="Tiger Lake firmware image")
    parser.add_argument("--cml", required=False, help="Comet Lake / Cannon Lake firmware image")
    parser.add_argument("--adl", help="Pinned Intel-signed ADL firmware (optional; observer only)")
    parser.add_argument("-o", "--output", required=True, help="Output C source file")
    args = parser.parse_args()

    with open(args.output, "w") as f:
        f.write("// Auto-generated SOF firmware tables for TGLDmic\n\n")
        if args.tgl:
            data = open(args.tgl, "rb").read()
            write_array(f, "kSofTglRi", data, args.tgl)
        else:
            f.write("const unsigned char kSofTglRi[] = {0};\nconst unsigned int kSofTglRiSize = 0;\n\n")
        if args.cml:
            data = open(args.cml, "rb").read()
            write_array(f, "kSofCmlRi", data, args.cml)
        else:
            f.write("const unsigned char kSofCmlRi[] = {0};\nconst unsigned int kSofCmlRiSize = 0;\n\n")
        if args.adl:
            data = open(args.adl, "rb").read()
            if len(data) != ADL_SIZE or hashlib.sha256(data).hexdigest() != ADL_SHA256:
                raise ValueError("unverified ADL firmware")
            if data[:4] != b"XMan" or struct.unpack_from("<I", data, 4)[0] != 768 or data[768:772] != b"$CPD":
                raise ValueError("invalid ADL manifest")
            write_array(f, "kSofAdlRi", data, args.adl)
            write_adl_pin(f, data)
        else:
            f.write("const unsigned char kSofAdlRi[] = {0};\nconst unsigned int kSofAdlRiSize = 0;\n")
            write_adl_pin(f, b"")

if __name__ == "__main__":
    main()
