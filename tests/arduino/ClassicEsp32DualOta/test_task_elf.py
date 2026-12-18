"""Host-only ELF regression checks for the two Xtensa task profiles."""
import hashlib
import importlib.util
from pathlib import Path
import struct
import sys
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from check import REQUIRED, verify_application, verify_elf
from test_check import app, table
from xtensa_elf import functions

spec = importlib.util.spec_from_file_location("setup8266", HERE.parent / "Esp8266SetupTasks/compile.py")
setup8266 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(setup8266)


def fixture(names, *, info=0x12, section=1, flags=6, address=0x40000000, length=1):
    """Small ELF32 with a single code section, .symtab and its own .strtab."""
    symbols, strings = bytearray(16), bytearray(1)
    for name in names:
        symbols += struct.pack("<IIIBBH", len(strings), address, length, info, 0, section)
        strings += name.encode("ascii") + b"\0"
    offset = 52 + 4 * 40
    header = struct.pack("<16sHHIIIIIHHHHHH", b"\x7fELF\x01\x01\x01", 2, 94, 1,
                         0, 0, 52, 0, 52, 0, 0, 40, 4, 0)
    code = struct.pack("<10I", 0, 1, flags, 0x40000000, offset, 4, 0, 0, 4, 0)
    table = struct.pack("<10I", 0, 2, 0, 0, offset + 4, len(symbols), 3, 1, 4, 16)
    names = struct.pack("<10I", 0, 3, 0, 0, offset + 4 + len(symbols), len(strings), 0, 0, 1, 0)
    return header + bytes(40) + code + table + names + bytes(4) + symbols + strings


def symbols(required):
    return {key: value if isinstance(value, str) else value[0] for key, value in required.items()}


class TaskSymbols(unittest.TestCase):
    def test_definition_requires_executable_function_and_address(self):
        names = ["blinkerOtaVerifyP256"]
        self.assertEqual(functions(fixture(names)), set(names))
        for opts in ({"section": 0}, {"section": 0xfff1}, {"info": 0x11},
                     {"flags": 2}, {"flags": 4}, {"length": 0}, {"length": 5},
                     {"address": 0x3fffffff}, {"address": 0x40000004}):
            with self.subTest(opts=opts):
                self.assertFalse(functions(fixture(names, **opts)))

    def test_malformed_or_wrong_target(self):
        elf = fixture(["TaskEngine"])
        for bad in (b"", elf[:-1], elf.replace(b"ELF", b"cof"), elf[:18] + b"\x28\0" + elf[20:],
                    elf[:16] + b"\x01\0" + elf[18:], elf[:32] + b"\xff" * 4 + elf[36:]):
            with self.assertRaises(ValueError):
                functions(bad)

    def require_paths(self, required, verify, core):
        names = symbols(required)
        result = verify(fixture(names.values()))
        self.assertTrue(set(core).issubset(result["executableFunctions"]))
        # Replace just one defined function. A similarly named function and
        # an extra copy in trailing debug text must not rescue the missing path.
        for label, old in names.items():
            with self.subTest(path=label):
                changed = {**names, label: old + "_unused"}
                bad = fixture(changed.values()) + old.encode("ascii") + b"\0"
                with self.assertRaises(ValueError) as caught:
                    verify(bad)
                self.assertIn(label, str(caught.exception))

    def test_classic(self):
        self.require_paths(REQUIRED, verify_elf, (
            "TaskEngine::runOne", "TaskEngine::persist", "TaskSnapshotStore::load", "TaskSnapshotStore::replace",
            "Esp32NvsAtomicBlobStore::load", "Esp32NvsAtomicBlobStore::replace", "nvs_commit",
            "SignedReceiver::authorize", "mbedtls_pk_verify", "mbedtls_ecdsa_verify"))

    def test_classic_image_and_linked_code_must_match(self):
        elf = fixture(symbols(REQUIRED).values())
        image = app(0x150000)
        image[23] = 1
        image[0xb0:0xd0] = hashlib.sha256(elf).digest()
        image[-32:] = hashlib.sha256(image[:-32]).digest()
        result = verify_application(table(), image, elf)
        self.assertEqual(result["imageBytes"], len(image))
        self.assertFalse(result["installable"])
        # A second valid ELF with the same required functions must not qualify.
        other = fixture([*symbols(REQUIRED).values(), "other_function"])
        with self.assertRaisesRegex(ValueError, "ELF digest"):
            verify_application(table(), image, other)
        image[512] ^= 1
        with self.assertRaisesRegex(ValueError, "image digest"):
            verify_application(table(), image, elf)
        image[23] = 0
        image[-32:] = hashlib.sha256(image[:-32]).digest()
        with self.assertRaisesRegex(ValueError, "image digest"):
            verify_application(table(), image, elf)

    def test_esp8266(self):
        for atomic, commissioned in [(False, False), (True, False), (True, True)]:
            core = ["TaskEngine::runOne", "TaskEngine::persist", "TaskSnapshotStore::load",
                    "TaskSnapshotStore::replace", "Esp8266TaskSnapshotBlobStore::commit",
                    "Esp8266TaskFlash::read", "Esp8266TaskFlash::write"]
            if atomic:
                core.extend(["Esp8266AtomicBank::load", "Esp8266AtomicBank::commit",
                             "SignedReceiver::authorize", "blinkerOtaVerifyP256", "thunk_blinkerOtaVerifyP256"])
            with self.subTest(atomic=atomic, commissioned=commissioned):
                self.require_paths(setup8266.required_functions(atomic, commissioned),
                                   lambda data: setup8266.verify_elf(data, atomic, commissioned), core)

    def test_profile_mix(self):
        with self.assertRaises(ValueError):
            setup8266.required_functions(False, True)
        for atomic, commissioned, extra in [(False, False, setup8266.ATOMIC_STORAGE),
                                             (True, True, setup8266.STAGE_FIRST),
                                             (True, True, setup8266.SETUP[0])]:
            names = symbols(setup8266.required_functions(atomic, commissioned))
            with self.assertRaisesRegex(ValueError, "Unexpected executable"):
                setup8266.verify_elf(fixture([*names.values(), extra]), atomic, commissioned)


if __name__ == "__main__":
    unittest.main()
