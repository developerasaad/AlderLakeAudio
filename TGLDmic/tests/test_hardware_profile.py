# Copyright (c) 2026 Asaad Khan.
# All rights reserved.
# Part of AlderLakeAudio. See LICENSE and NOTICE at the repository root.
"""IPC3 capture script: the arrays in DmicHardwareProfile.hpp
hash to the converter's normalized_sha256 and carry the DAI/stream values of
the Linux trace recorded on the MSI Modern 14 C12MO."""
import hashlib
import pathlib
import re
import struct
import unittest

PROFILE = pathlib.Path(__file__).resolve().parents[1] / "kext/TGLDmic/DmicHardwareProfile.hpp"
NORMALIZED_SHA256 = "50ea7e22e2033c6ddf25bc561972e2497854476281c6b9af63599cf013355527"


def arrays(text):
    rows = re.findall(r"static const uint32_t msg(\d+)\[\] = \{([^}]+)\}", text)
    return [(int(n), [int(x.strip(), 16) for x in row.split(",")]) for n, row in rows]


class HardwareProfile(unittest.TestCase):
    def setUp(self):
        self.text = PROFILE.read_text()
        self.msgs = arrays(self.text)

    def test_normalized_trace_digest(self):
        self.assertEqual(len(self.msgs), 31)
        words = []
        for index, (number, msg) in enumerate(self.msgs):
            self.assertEqual(number, index)
            self.assertEqual(msg[0], len(msg) * 4)
            words.extend(msg)
        self.assertEqual(len(words), 416)
        digest = hashlib.sha256(struct.pack("<%dI" % len(words), *words)).hexdigest()
        self.assertEqual(digest, NORMALIZED_SHA256)
        self.assertIn(NORMALIZED_SHA256, self.text)          # recorded in the provenance comment
        self.assertIn("421c22726783c9623517d18a08ab93a8b613dce22493a14c5a75d855d8fb5165", self.text)

    def test_dai_and_stream_values(self):
        by_cmd = {}
        for _, msg in self.msgs:
            by_cmd.setdefault(msg[1], []).append(msg)
        dai = by_cmd[0x80010000][0]
        self.assertEqual((dai[0], dai[2], dai[21]), (216, 2, 1))   # 216 B, DMIC, num_pdm_active 1
        self.assertEqual((dai[15], dai[16], dai[17], dai[24]), (2400000, 4800000, 48000, 200))
        pcm = by_cmd[0x60010000][0]
        self.assertEqual(pcm[8], 0)                                # DMA address zeroed
        self.assertEqual((pcm[15], pcm[17], pcm[18] >> 16, pcm[10], pcm[20]), (2, 48000, 2, 65536, 16384))
        self.assertIn("constexpr bool ipc3ScriptAvailable = true;", self.text)
        self.assertIn("constexpr uint16_t hdaFormat = 0x0041;", self.text)


if __name__ == "__main__":
    unittest.main()
