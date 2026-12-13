import importlib.util
import pathlib
import struct
import unittest

spec = importlib.util.spec_from_file_location("nhlt", pathlib.Path(__file__).resolve().parents[1] / "tools/parse-nhlt.py")
nhlt = importlib.util.module_from_spec(spec)
spec.loader.exec_module(nhlt)

def table(endpoint):
    data = bytearray(36) + bytes([1]) + endpoint
    data[:4] = b"NHLT"
    struct.pack_into("<I", data, 4, len(data))
    data[9] = (-sum(data)) % 256
    return data

class TestNHLT(unittest.TestCase):
    def test_one_pdm_endpoint(self):
        fmt = struct.pack("<HHIIHHHHI", 0xfffe, 2, 48000, 384000, 8, 32, 22, 24, 3) + bytes(16) + struct.pack("<I", 0)
        caps = bytes([0, 1, 10])
        endpoint = struct.pack("<IBBHHHIBBB", 19 + 4 + len(caps) + 1 + len(fmt), 2, 0, 0x8086, 0xae20, 0, 0x16161025, 0, 1, 0)
        result = nhlt.parse(table(endpoint + struct.pack("<I", len(caps)) + caps + bytes([1]) + fmt))[0]
        self.assertTrue(result["pdm"])
        self.assertEqual(result["formats"][0]["channels"], 2)
        self.assertEqual(result["formats"][0]["rate"], 48000)
        self.assertEqual(result["array_type"], 10)

    def test_invalid_table(self):
        for data in (b"", table(bytes(23)), table(bytes(1))):
            with self.assertRaises(ValueError):
                nhlt.parse(data)
