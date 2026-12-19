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
from build import CLASSIC_FLAGS, check_profile
from factory_probe import compile_command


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
    def test_factory_keeps_all_profile_flags_writes_nothing_to_the_board(self):
        args = compile_command(Path("cli"), Path("config"), Path("out"))
        self.assertEqual(args[1], "compile")
        self.assertNotIn("--upload", args)
        self.assertNotIn("--port", args)
        self.assertIn("FlashSize=2M,PartitionScheme=custom", args[args.index("--fqbn") + 1])
        self.assertIn("upload.maximum_size=1966080", args)
        for lang in ("S", "c", "cpp"):
            options = next(arg for arg in args if str(arg).startswith(f"compiler.{lang}.extra_flags="))
            check_profile(options.split("=", 1)[1].replace("-DBLINKER_OTA_OFFLINE_REFERENCE=1", ""))

    def test_matching_flag_count_is_not_a_matching_dual_task_profile(self):
        raw = " ".join(sorted(CLASSIC_FLAGS))
        self.assertEqual(len(CLASSIC_FLAGS), 29)
        check_profile("-Og " + raw)
        for name in ("ESP32_PROVISIONING_DUAL=1", "TASK_CAPACITY=4", "ENABLE_TASK_LIST=1",
                     "ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF=1", "OFFICIAL_MQTT_TLS=1"):
            with self.subTest(name=name), self.assertRaisesRegex(RuntimeError, "classic dual Tasks4"):
                check_profile(raw.replace("-DBLINKER_" + name, "-DBLINKER_" + name[:-1] + "0"))
        for extra in ("-DBLINKER_TASK_CAPACITY=4", "-UBLINKER_TASK_CAPACITY", "-D BLINKER_ENABLE_TASKS=0"):
            with self.subTest(extra=extra), self.assertRaisesRegex(RuntimeError, "classic dual Tasks4"):
                check_profile(raw + " " + extra)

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
