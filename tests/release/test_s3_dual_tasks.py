"""Offline checks for the S3 pilot. No SDK invocation, real PoP or target keys."""
import copy
import hashlib
import json
import re
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/release")]
import build_s3_dual_tasks as pilot
from test_cloud_task_profile import payload
from test_cloud_wifi_profile import preprocessor

# SHA256 of the existing public 2G test point's DER SubjectPublicKeyInfo.
FIXTURE_PIN = "dc0ce633dbcc913dafafa4b89ac44d8ce683fdfc3f60c8bdf21213b9f2b534ba"
POP = "synthetic-only-01"


def fixture():
    config = payload()
    config["control"]["host"] = "test-host.example.org"
    config["firmware_version"] = "s3-test-build"
    return config


class PilotInputs(unittest.TestCase):
    def test_approved_pin_cannot_be_selected_by_json(self):
        with self.assertRaisesRegex(ValueError, "wrong company signer"):
            pilot.profile_for_pilot(fixture())
        with self.assertRaises(ValueError):
            pilot.profile_for_pilot(dict(fixture(), spki_sha256=FIXTURE_PIN))

    @patch.object(pilot, "SPKI", FIXTURE_PIN)
    def test_same_public_material_without_manual_graph(self):
        source = fixture()
        p = pilot.profile_for_pilot(source)
        self.assertIsNone(p.task_profile)
        self.assertEqual(p.control_host, source["control"]["host"])
        self.assertEqual(p.p256_keys[0].public_key.hex(), source["server_keys"]["p256"][0]["public_key"])
        headers = pilot.render_headers(p)
        self.assertEqual(set(headers), set(pilot.recipe.HEADERS))
        for header in headers.values():
            self.assertIn(b"BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS", header)
            self.assertNotIn(pilot.release.cloud_task_guard().encode(), header)
            self.assertNotIn(POP.encode(), header)
        self.assertIn(b"P256ServerPublicKey(1U", headers["Esp32ServerKeys.h"])
        self.assertIn(b"serverSigningKeys = nullptr", headers["PortableServerKeys.h"])

    @patch.object(pilot, "SPKI", FIXTURE_PIN)
    def test_reject_incompatible_profile_and_extra_data(self):
        changes = [
            lambda p: p.update(schema=True), lambda p: p.update(allow_plain_storage=False),
            lambda p: p.update(channel="production"), lambda p: p.update(device_key="extra"),
            lambda p: p["control"].update(host="bad.invalid"), lambda p: p["control"].update(port=80),
            lambda p: p["control"].update(mqtt_tls=False), lambda p: p["control"].update(cloud_session_tls=False),
            lambda p: p["control"].update(mqtt_ca_pem=p["control"]["mqtt_ca_pem"] + "\nextra"),
            lambda p: p["control"].update(cloud_session_ca_pem="-----BEGIN CERTIFICATE-----\nX\n-----END CERTIFICATE-----"),
            lambda p: p["server_keys"]["p256"][0].update(id=2),
            lambda p: p["server_keys"]["p256"][0].update(public_key="04" + "00" * 64),
            lambda p: p["server_keys"]["p256"][0].update(private_key="extra"),
        ]
        for i, change in enumerate(changes):
            config = fixture()
            change(config)
            with self.subTest(case=i), self.assertRaises(ValueError):
                pilot.profile_for_pilot(config)

    def test_pop_explicit_no_extra_fields_or_conflicting_json(self):
        self.assertEqual(pilot.provisioning({"pop": POP}), POP)
        self.assertEqual(pilot.provisioning({"pop": "X" * 64}), "X" * 64)
        for invalid in [None, {}, [], {"pop": POP, "ssid": "example"}, {"pop": POP, "password": "example"},
                        *({"pop": v} for v in [None, 5, "x" * 15, "x" * 65, "LABTEST000000001",
                                              POP + "\0", POP + "\n", POP + " "])]:
            with self.assertRaises(ValueError):
                pilot.provisioning(invalid)
        with self.assertRaises(ValueError):
            json.loads('{"pop":"first","pop":"second"}', object_pairs_hook=pilot.unique_object)
        with self.assertRaises(ValueError):
            pilot.external(Path(__file__), 65536)

    @patch.object(pilot, "SPKI", FIXTURE_PIN)
    def test_no_old_image_or_mismatched_embedded_inputs(self):
        p = pilot.profile_for_pilot(fixture())
        parts = [p.p256_keys[0].public_key] + [v.encode() + b"\x00" for v in
            (p.control_host, p.firmware_version, p.cloud_session_ca_pem, p.mqtt_ca_pem, POP, *pilot.PANEL_KEYS)]
        parts = list(dict.fromkeys(parts))
        image = b"".join(parts)
        pilot.embedded(image, p, POP)
        for part in parts:
            with self.assertRaises(ValueError):
                pilot.embedded(image.replace(part, b""), p, POP)
        for marker in (b"LABTEST000000001", b"LAB3S327"):
            with self.assertRaises(ValueError):
                pilot.embedded(image + marker, p, POP)

    @patch.object(pilot, "SPKI", FIXTURE_PIN)
    def test_display_is_opt_in_and_both_keys_and_choices_must_link(self):
        p = pilot.profile_for_pilot(fixture())
        prefix = p.p256_keys[0].public_key + b"".join(v.encode() + b"\x00" for v in
            (p.control_host, p.firmware_version, p.cloud_session_ca_pem, p.mqtt_ca_pem, POP, *pilot.PANEL_KEYS))
        suffix = [s.encode() + b"\x00" for s in ("displayMode", "displayLine", "概览", "亮度", "计数")]
        image = prefix + b"".join(suffix)
        pilot.embedded(image, p, POP, display=True)
        with self.assertRaisesRegex(ValueError, "wrong display option"):
            pilot.embedded(image, p, POP)
        for entry in suffix:
            with self.assertRaises(ValueError):
                pilot.embedded(image.replace(entry, b""), p, POP, display=True)


class PilotBuild(unittest.TestCase):
    def test_compile_only_and_isolated_from_ota_fixture(self):
        self.assertEqual(pilot.recipe.FLAGS, [*pilot.recipe.DUAL_FLAGS, "S3_OTA_LINK_TEST=1"])
        cmd = pilot.recipe.compile_command("cli", "config", Path("out"), pilot.FLAGS)
        self.assertEqual(cmd[1], "compile")
        self.assertNotIn("upload", cmd)
        self.assertNotIn("--port", cmd)
        self.assertIn("FlashSize=16M,PartitionScheme=custom,PSRAM=disabled", pilot.recipe.FQBN)
        self.assertIn("EraseFlash=none", pilot.recipe.FQBN)
        self.assertIn("upload.maximum_size=3145728", cmd)
        for item in ("esp_partition_erase_range", "protocomm_security1", "protocomm_req_handle"):
            self.assertIn("--wrap=" + item, " ".join(map(str, cmd)))
        for flag in ("ESP32_PROVISIONING_DUAL", "INTERNAL_PROVISION_MODE_MAINTENANCE",
                     "ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF", "ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS",
                     "ENABLE_ADMIN_BLE_TASK_MANAGEMENT", "ENABLE_TASK_LIST", "ENABLE_TASKS"):
            self.assertIn(flag + "=1", pilot.FLAGS)
        self.assertIn("TASK_CAPACITY=4", pilot.FLAGS)
        self.assertNotIn("S3_OTA_LINK_TEST=1", pilot.FLAGS)
        sketch = pilot.sketch_files()
        source = sketch[pilot.NAME + ".ino"].decode()
        for bad in ("BlinkerWiFiOTA.h", ".arm(", "digitalWrite(", "pinMode(", "analogWrite(",
                    "WiFi.begin(", "requestInitialProvisioningWindow(", "ESP.restart("):
            self.assertNotIn(bad, source)
        # An update of the original card must not silently remove fields that
        # are already used by saved layouts, rules and the history picker.
        panel = sketch.get("PilotPanel.h", b"").decode()
        wiring = source + panel
        fields = re.findall(r"BLINKER_(?:PROPERTY|ACTION)\((\w+)", wiring)
        expected = ["power", "level", "count", "temperature", "preciseValue", "statusText", "refresh", "uptimeSeconds"]
        self.assertEqual(list(pilot.PANEL_KEYS), expected)
        self.assertEqual(fields, expected)
        self.assertEqual(re.findall(r"Blinker\.enableTasks\(([^)]+)\)", wiring), ["power"])
        self.assertEqual([field.strip() for field in re.search(r"Blinker\.begin\(([^)]+)\)", wiring)[1].split(",")], expected)
        self.assertIn("temperature.onSample(", wiring)
        self.assertIn("uptimeSeconds.onSample(", wiring)
        for bad in ("BlinkerWiFiOTA.h", ".arm(", "digitalWrite(", "pinMode(", "analogWrite(",
                    "WiFi.begin(", "requestInitialProvisioningWindow(", "ESP.restart("):
            self.assertNotIn(bad, panel)
        self.assertIn(b"BlinkerEsp32OtaNvsPreservation.h", sketch["NvsPreservation.cpp"])

    def test_display_flag_only_adds_the_software_readout_and_selector(self):
        default, display = pilot.sketch_files(), pilot.sketch_files(display=True)
        self.assertNotIn(pilot.DISPLAY_FLAG, pilot.FLAGS)
        header = display.pop("PilotDisplay.h").decode()
        self.assertEqual(default, display)
        self.assertEqual(re.findall(r"BLINKER_PROPERTY\((\w+)", header), ["displayMode", "displayLine"])
        self.assertIn("enumTextProperty(", header)
        self.assertNotRegex(header, r"pinMode|digitalWrite|analogWrite|enableTasks|ESP\.restart|WiFi\.|\.arm\(")
        begins = re.findall(r"Blinker\.begin\(([^)]+)\)", default["PilotPanel.h"].decode())
        self.assertEqual([[k.strip() for k in entry.split(",")] for entry in begins],
                         [list(pilot.PANEL_KEYS), [*pilot.PANEL_KEYS, "displayMode", "displayLine"]])

    def test_layout_and_sector_rounding(self):
        entries = [(1, 2, 0x9000, 0x5000, b"nvs"), (1, 0, 0xe000, 0x2000, b"otadata"),
                   (0, 0x10, 0x10000, 0x300000, b"app0"), (1, 0x82, 0x310000, 0xe0000, b"spiffs"),
                   (1, 3, 0x3f0000, 0x10000, b"coredump"), (0, 0x11, 0x400000, 0x300000, b"app1")]
        table = b"".join(struct.pack("<HBBII16sI", 0x50aa, *part, 0) for part in entries)
        table += b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(table, usedforsecurity=False).digest()
        table = table.ljust(0xc00, b"\xff")
        image = bytearray(4097)
        image[0], image[3], image[12] = 0xe9, 0x40, 9
        report = pilot.audit.capacity(table, image)
        self.assertEqual(report["slots"], [(0x10000, 0x300000), (0x400000, 0x300000)])
        self.assertEqual(report["freeAfterRounding"], 0x300000 - 8192)
        with self.assertRaisesRegex(ValueError, "partition"):
            pilot.audit.capacity(table.replace(b"nvs", b"bad"), image)
        with self.assertRaisesRegex(ValueError, "exceeds"):
            pilot.audit.capacity(table, image.ljust(0x300001, b"\xff"))
        image[12] = 5
        with self.assertRaisesRegex(ValueError, "S3"):
            pilot.audit.capacity(table, image)

    @patch.object(pilot, "SPKI", FIXTURE_PIN)
    def test_failed_compile_preserves_private_output_and_no_success_receipt(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            out, config = root / "fresh", root / "config"
            (root / ".arduino-data/packages/esp32/tools/esp-x32/2601/bin").mkdir(parents=True)
            config.touch()
            (root / "public.json").write_text(json.dumps(fixture()))
            (root / "provision.json").write_text(json.dumps({"pop": POP}))
            args = ["builder", "--cli", sys.executable, "--config", config, "--profile", root / "public.json",
                    "--provisioning", root / "provision.json", "--output", out]
            for enabled in (False, True):
                dest = root / "display" if enabled else out
                argv = [*args[:-1], dest] + (["--display-mode"] if enabled else [])
                with self.subTest(enabled=enabled), patch.object(sys, "argv", list(map(str, argv))), \
                        patch.object(pilot.recipe, "tracked_library", return_value={}), \
                        patch.object(subprocess, "check_output", return_value="host-test"), \
                        patch.object(subprocess, "run", return_value=subprocess.CompletedProcess([], 1)) as run:
                    with self.assertRaisesRegex(SystemExit, "Compilation failed"):
                        pilot.main()
                    self.assertNotIn(POP, repr(run.call_args))
                    inputs = (dest / "inputs.json").read_text()
                    self.assertNotIn(POP, inputs)
                    self.assertEqual(json.loads(inputs)["flags"], pilot.FLAGS + ([pilot.DISPLAY_FLAG] if enabled else []))
                    self.assertEqual((dest / pilot.NAME / "PilotDisplay.h").exists(), enabled)
                    self.assertEqual(pilot.DISPLAY_FLAG in repr(run.call_args), enabled)
                    self.assertFalse((dest / "verification.json").exists())
                    with self.assertRaisesRegex(ValueError, "new"):
                        pilot.main()
                    run.assert_called_once()

    @patch.object(pilot, "SPKI", FIXTURE_PIN)
    def test_actual_task_config_preprocessor(self):
        compiler = preprocessor()
        if not compiler:
            self.skipTest("No host C++ preprocessor")
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "graph.cpp"
            header = pilot.render_headers(pilot.profile_for_pilot(fixture()))["OfficialConfig.h"]
            path.write_bytes(header + b'\n#include <BlinkerV2/arduino/config/TaskConfig.h>\n')
            command = [compiler, "-E", "-x", "c++", "-I", str(ROOT / "src"), "-DARDUINO_ARCH_ESP32=1"]
            command += ["-DBLINKER_" + s for s in pilot.FLAGS]
            for extra in ([], ["-DBLINKER_ESP32_PROVISIONING_BLE=1"],
                          ["-DBLINKER_ESP32_PROVISIONING_SOFTAP=1"], ["-DBLINKER_TASK_CAPACITY=5"],
                          ["-DBLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF=0"]):
                result = subprocess.run(command + extra + [str(path)], capture_output=True, timeout=20)
                with self.subTest(extra=extra):
                    self.assertEqual(result.returncode == 0, not extra, result.stderr[:400])


class PilotSignedReceiver(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name) / "update.der"
        self.key = ec.generate_private_key(ec.SECP256R1()).public_key().public_bytes(
            serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
        self.path.write_bytes(self.key)

    def test_disabled_by_default_and_does_not_remove_existing_controls(self):
        self.assertIsNone(pilot.ota_policy(None, None))
        self.assertNotIn(pilot.OTA_FLAG, pilot.FLAGS)
        for display in (False, True):
            default = pilot.sketch_files(display)
            opt_in = pilot.sketch_files(display, (self.key, 23))
            self.assertEqual(set(opt_in) - set(default),
                             {"S3LocalConsole.h", "S3BootEvidence.h", "PilotOta.h", "LocalOtaPolicy.h"})
            self.assertTrue(all(opt_in[k] == v for k, v in default.items()))
            self.assertNotIn("PilotOta.h", default)
            self.assertNotIn(b"ESP.restart", opt_in["PilotOta.h"])

    def test_bad_sequence_or_missing_input(self):
        for path, seq in [(None, "1"), (self.path, None)] + [
                (self.path, s) for s in ("0", "-1", "03", "1.5", " 10", "4294967295", "4294967296")]:
            with self.subTest(seq=seq), self.assertRaises(ValueError):
                pilot.ota_policy(path, seq)
        self.assertEqual(pilot.ota_policy(self.path, "4294967294"), (self.key, 0xfffffffe))

    def test_watchdog_requires_explicit_signed_profile(self):
        self.assertNotIn(pilot.WATCHDOG_FLAG, pilot.FLAGS)
        with self.assertRaisesRegex(ValueError, "signed OTA"):
            pilot.sketch_files(watchdog=True)
        with patch.object(sys, "argv", ["builder", "--trial-watchdog", "--cli", "unused",
                "--output", "unused", "--config", "unused", "--profile", "unused",
                "--provisioning", "unused"]), self.assertRaisesRegex(ValueError, "signed OTA"):
            pilot.main()
        for display in (False, True):
            ordinary = pilot.sketch_files(display, (self.key, 23))
            guarded = pilot.sketch_files(display, (self.key, 23), watchdog=True)
            self.assertNotIn("S3TrialWatchdog.h", ordinary)
            self.assertTrue(guarded.pop("S3TrialWatchdog.h"))
            self.assertEqual(ordinary, guarded)
            self.assertIn(pilot.WATCHDOG_TASK.encode(), guarded["PilotOta.h"])
            self.assertIn(b"120000U", guarded[pilot.NAME + ".ino"])
        command = pilot.recipe.compile_command("cli", "config", Path("out"),
                                               pilot.FLAGS + [pilot.OTA_FLAG, pilot.WATCHDOG_FLAG])
        self.assertIn("-DBLINKER_" + pilot.WATCHDOG_FLAG, " ".join(map(str, command)))

    def test_local_maintenance_must_use_native_usb_not_uart(self):
        for signed in (False, True):
            flags = pilot.FLAGS + ([pilot.OTA_FLAG] if signed else [])
            cmd = pilot.recipe.compile_command("cli", "config", Path("out"), flags)
            board = cmd[cmd.index("--fqbn") + 1]
            self.assertIn("USBMode=hwcdc,", board)
            self.assertIn("CDCOnBoot=cdc," if signed else "CDCOnBoot=default,", board)
            if not signed:
                self.assertEqual(board, pilot.recipe.FQBN)

    def test_dedicated_public_key_only(self):
        with patch.object(pilot, "SPKI", pilot.digest(self.key)), self.assertRaises(ValueError):
            pilot.ota_policy(self.path, "23")
        for data in [bytes(91), self.key + b"\0", self.key[:-1], b"not a public key"]:
            self.path.write_bytes(data)
            with self.assertRaises(ValueError):
                pilot.ota_policy(self.path, "23")

    def test_policy_matches_official_cli(self):
        dest = self.path.with_suffix(".h")
        subprocess.run(["node", pilot.ROOT / "tools/signed-ota.cjs", "policy",
                        "--public", self.path, "--marker", pilot.OTA_MARKER, "--sequence", "23",
                        "--out", dest], check=True, capture_output=True, timeout=15)
        self.assertEqual(pilot.policy_header((self.key, 23)), dest.read_bytes())

    def test_policy_must_match_image_and_be_unique(self):
        policy = (self.key, 23)
        marker = pilot.OTA_MARKER.encode() + bytes(4)
        packed = marker + struct.pack("<I", 23) + self.key
        features = b"S3OTA/1 open\0S3OTA/1 refused\0S3BOOT/1 check="
        pilot.verify_ota(features + packed, policy)
        pilot.verify_ota(b"plain image", None)
        for image in (packed, features, features + packed + packed, features + packed[:-1],
                      features + marker + struct.pack("<I", 24) + self.key,
                      features + marker + struct.pack("<I", 23) + bytes(91)):
            with self.assertRaises(ValueError):
                pilot.verify_ota(image, policy)
            with self.assertRaises(ValueError):
                pilot.verify_ota(image, None)


if __name__ == "__main__":
    unittest.main()
