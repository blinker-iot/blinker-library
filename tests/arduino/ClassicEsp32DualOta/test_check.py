"""Host-only layout regression tests. No SDK, keys, network or board required."""
import csv
import hashlib
from pathlib import Path
import struct
import sys
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from check import capacity


def table(**override):
    types = {"data": 1, "app": 0}
    subtypes = {"ota_0": 16, "ota_1": 17, "nvs": 2, "ota": 0, "spiffs": 130, "coredump": 3}
    rows = bytearray()
    with (HERE / "partitions.csv").open(newline="") as f:
        for name, kind, sub, start, size, flags in csv.reader(s for s in f if not s.startswith("#")):
            offset, length = override.get(name, (int(start, 0), int(size, 0)))
            rows += struct.pack("<HBBII16sI", 0x50AA, types[kind], subtypes[sub],
                                offset, length, name.encode(), int(flags or "0", 0))
    checksum = hashlib.md5(rows, usedforsecurity=False).digest()
    return (rows + b"\xeb\xeb" + b"\xff" * 14 + checksum).ljust(3072, b"\xff")


def app(length):
    image = bytearray(length)
    image[0] = 0xE9
    image[2:4] = b"\x02\x20"
    image[32:36] = b"\x32\x54\xcd\xab"
    return image


class Layout(unittest.TestCase):
    def test_sector_rounding_and_legacy_overflow(self):
        size = capacity(table(), app(0x140001))
        self.assertEqual(size["legacyFreeBytes"], -1)
        self.assertEqual(size["sectorFreeBytes"], 0x6F000)
        self.assertEqual(size["appSlotBytes"], [0x1B0000] * 2)

    def test_exact_fit_and_one_extra_byte(self):
        self.assertEqual(capacity(table(), app(0x1B0000))["freeBytes"], 0)
        with self.assertRaises(ValueError):
            capacity(table(), app(0x1B0001))

    def test_reject_wrong_geometry_even_with_valid_checksum(self):
        for delta in [{"app1": (0x1C0000, 0x140000)}, {"app1": (0x150000, 0x1B0000)},
                      {"nvs": (0x9000, 0x4000)}, {"otadata": (0xE000, 0x1000)},
                      {"spiffs": (0x370000, 0x90000)}]:
            with self.subTest(delta=delta), self.assertRaises(ValueError):
                capacity(table(**delta), app(0x150000))

    def test_reject_corrupt_table(self):
        t = table()
        t[210] ^= 1
        with self.assertRaises(ValueError):
            capacity(t, app(0x150000))

    def test_reject_wrong_target_or_flash(self):
        for index in [0, 2, 3, 12, 32]:
            image = app(0x150000)
            image[index] ^= 1
            with self.subTest(offset=index), self.assertRaises(ValueError):
                capacity(table(), image)


if __name__ == "__main__":
    unittest.main()
