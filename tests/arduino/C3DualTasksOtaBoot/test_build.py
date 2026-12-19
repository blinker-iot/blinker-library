"""Host-only counterexamples for the C3 ELF and partition checks."""
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import unittest
from unittest.mock import Mock

spec = spec_from_file_location("c3_build", Path(__file__).with_name("build.py"))
build = module_from_spec(spec)
spec.loader.exec_module(build)


class FirmwareEvidence(unittest.TestCase):
    def test_call_needs_address_text_and_caller_extent(self):
        functions = {"entry": (0x42000010, 4), "target": (0x42000042, 2)}
        line = "42000010: 032000ef   jal 42000042 <target>"
        build.direct_calls(functions, line, "entry", ["target"])
        for bad in (line.replace("000042", "000044"), line.replace("000010", "000012"),
                    line.replace("target", "other"), line.replace("jal", "j")):
            with self.subTest(bad=bad), self.assertRaises(RuntimeError):
                build.direct_calls(functions, bad, "entry", ["target"])
        build.direct_calls(functions, line.replace("jal", "j"), "entry", ["target"], tail=True)

    def test_task_health_must_call_owner_and_manager(self):
        loop = "jal 01 <_ZN12_GLOBAL__N_117timerServiceReadyEv>"
        edges = ["17TaskRootOwnerGate10enterOwnerEv", "24AdminBleCurrentAuthority7currentEm",
                 "19taskManagementReadyEv", "17TaskRootOwnerGate10leaveOwnerEv"]
        check = "\n".join("jal 02 <_Z" + edge + ">" for edge in edges)
        build.verify_timer_trial(loop, check)
        for edge in edges:
            with self.subTest(edge=edge), self.assertRaises(RuntimeError):
                build.verify_timer_trial(loop, check.replace(edge, "missing"))

    def test_unverified_partition_file_rejected(self):
        table = Mock()
        table.read_bytes.return_value = b"\xff" * 0xc00
        with self.assertRaisesRegex(RuntimeError, "layout"):
            build.layout(table)


if __name__ == "__main__":
    unittest.main()
