"""Verify byte-identical normalized Acer IPC3 evidence (DMA pointer removed)."""
import hashlib
import pathlib
import re
import struct
import unittest

class AcerProfile(unittest.TestCase):
    def test_normalized_capture_digest(self):
        path = pathlib.Path(__file__).resolve().parents[1] / "kext/TGLDmic/AcerDmicProfile.hpp"
        data = path.read_text()
        arrays = re.findall(r"static const uint32_t msg(\d+)\[\] = \{([^}]+)\}", data)
        self.assertEqual(len(arrays), 31)
        words = []
        for index, (number, row) in enumerate(arrays):
            self.assertEqual(int(number), index)
            msg = [int(x.strip(), 16) for x in row.split(",")]
            self.assertEqual(msg[0], len(msg)*4)
            if msg[1] == 0x60010000:
                self.assertEqual(msg[8], 0)
                self.assertEqual(msg[18], 0x20001)
            words.extend(msg)
        self.assertEqual(len(words), 416)
        self.assertEqual(hashlib.sha256(struct.pack("<" + "I"*len(words), *words)).hexdigest(),
            "50ea7e22e2033c6ddf25bc561972e2497854476281c6b9af63599cf013355527")

if __name__ == "__main__":
    unittest.main()
