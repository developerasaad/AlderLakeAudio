#!/usr/bin/env python3
"""Read ACPI NHLT endpoints and declared PCM formats; no hardware writes."""
import argparse
import json
import pathlib
import struct


def parse(data):
    if len(data) < 37 or data[:4] != b"NHLT":
        raise ValueError("not an NHLT table")
    size = struct.unpack_from("<I", data, 4)[0]
    if size != len(data) or sum(data) % 256:
        raise ValueError("invalid NHLT length/checksum")
    pos = 37
    endpoints = []
    for _ in range(data[36]):
        if pos + 23 > size:
            raise ValueError("truncated endpoint")
        length, link, instance, vendor, device, revision, subsystem, dtype, direction, bus = struct.unpack_from("<IBBHHHIBBB", data, pos)
        end = pos + length
        if length < 24 or end > size:
            raise ValueError("invalid endpoint length")
        off = pos + 19
        caps = struct.unpack_from("<I", data, off)[0]
        off += 4
        if caps >= end - off:
            raise ValueError("invalid endpoint capabilities")
        config = data[off:off + caps]
        off += caps
        count = data[off]
        off += 1
        formats = []
        for _ in range(count):
            if off + 44 > end:
                raise ValueError("truncated format")
            tag, channels, rate, avg, align, bits, extra, valid, mask = struct.unpack_from("<HHIIHHHHI", data, off)
            fmtcaps = struct.unpack_from("<I", data, off + 40)[0]
            off += 44
            if fmtcaps > end - off:
                raise ValueError("invalid format capabilities")
            formats.append(dict(channels=channels, rate=rate, bits=bits, valid_bits=valid, channel_mask=mask,
                                format_tag=tag, block_align=align, capability_bytes=fmtcaps))
            off += fmtcaps
        entry = dict(link_type=link, vendor=f"{vendor:04x}", device=f"{device:04x}",
                     subsystem=f"{subsystem:08x}", direction=direction, bus=bus, formats=formats,
                     pdm=link == 2, device_config_hex=config.hex())
        if link == 2 and len(config) >= 3 and config[1] == 1:
            entry["array_type"] = config[2]
        endpoints.append(entry)
        pos = end
    return endpoints


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("nhlt", type=pathlib.Path)
    args = parser.parse_args()
    print(json.dumps(parse(args.nhlt.read_bytes()), indent=2))
