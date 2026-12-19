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
from factory_probe import FACTORY_SIZE, verify_factory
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
            "TaskCommandAdapter::receive", "TaskCommandAdapter::serviceConfirmation",
            "verifyTypedTaskManagementGrant", "UpdateClass::end", "esp_ota_get_next_update_partition",
            "esp_partition_write",
            "SignedReceiver::authorize", "mbedtls_pk_verify", "mbedtls_ecdsa_verify"))

    def test_classic_does_not_substitute_radio_or_common_manager_for_dual_handoff(self):
        names = symbols(REQUIRED)
        for path in ("protocomm_ble_start", "protocomm_ble_stop",
                     "protocomm_httpd_start", "protocomm_httpd_stop",
                     "ProvisioningModeMaintenance::poll", "Esp32WifiBleProduct<4>::switchProvisioning",
                     "buildTaskListPage"):
            with self.subTest(path=path):
                # Keep classic radio + manager symbols, and even the generic
                # lifecycle's fallback switch. None is the actual missing path.
                partial = [value for label, value in names.items() if label != path]
                partial.append("_ZN7blinker17IProductLifecycle18switchProvisioningENS_21ProvisioningTransportE")
                self.assertIn("ble_gap_adv_start", partial)
                self.assertIn("network_prov_mgr_start_provisioning", partial)
                with self.assertRaises(ValueError) as caught:
                    verify_elf(fixture(partial))
                self.assertIn(path, str(caught.exception))

    def test_only_precise_historical_and_current_maintenance_signatures_are_accepted(self):
        names = symbols(REQUIRED)
        for sig in ("Ev", "EPFNS_6ResultEPvNS_21ProvisioningTransportEEb", "Eb"):
            with self.subTest(signature=sig):
                names["ProvisioningModeMaintenance::poll"] = "_ZN7blinker27ProvisioningModeMaintenance4poll" + sig
                if sig == "Eb":
                    with self.assertRaisesRegex(ValueError, "Maintenance::poll"):
                        verify_elf(fixture(names.values()))
                else:
                    verify_elf(fixture(names.values()))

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

    def test_factory_probe_does_not_use_size_as_a_substitute_for_target_or_ota_support(self):
        rows = b"".join(struct.pack("<HBBII16sI", 0x50AA, *row, 0) for row in [
            (1, 2, 0x9000, 0x5000, b"nvs"),
            (0, 0, 0x10000, 0x1E0000, b"factory"),
            (1, 3, 0x1F0000, 0x10000, b"coredump"),
        ])
        footer = b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(rows, usedforsecurity=False).digest()
        factory = (rows + footer).ljust(0xC00, b"\xff")
        elf = fixture(symbols(REQUIRED).values())
        image = app(FACTORY_SIZE - 1)
        image[23] = 1
        image[0xb0:0xd0] = hashlib.sha256(elf).digest()
        image[-32:] = hashlib.sha256(image[:-32]).digest()
        for header in (b"\x02\x20", b"\x00\x10", b"\x02\x1f"):
            image[2:4] = header
            image[-32:] = hashlib.sha256(image[:-32]).digest()
            with self.assertRaisesRegex(RuntimeError, "2 MiB"):
                verify_factory(factory, image, elf)
        image[2:4] = b"\x02\x10"
        image[-32:] = hashlib.sha256(image[:-32]).digest()
        for bad in (table(), factory[:-1], factory[:-1] + b"\x00"):
            with self.assertRaisesRegex(RuntimeError, "partition binary"):
                verify_factory(bad, image, elf)
        result = verify_factory(factory, image, elf)
        self.assertEqual(result["sectorFreeBytes"], 0)
        self.assertEqual(result["factoryBytes"], FACTORY_SIZE)
        self.assertEqual(result["freeBytes"], FACTORY_SIZE - len(image))
        self.assertEqual(result["twoSlotCeilingBytes"], 0xF0000)
        self.assertEqual(result["twoSlotExcessBytes"], len(image) - 0xF0000)
        self.assertEqual(result["otaSlots"], 0)
        self.assertFalse(result["installable"])
        with self.assertRaisesRegex(RuntimeError, "ELF digest"):
            verify_factory(factory, image, elf + b"other")
        with self.assertRaisesRegex(RuntimeError, "exceeds factory"):
            verify_factory(factory, image + b"xx", elf)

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
