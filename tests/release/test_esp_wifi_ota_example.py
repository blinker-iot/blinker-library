"""Keep the physical opt-in example portable and its user's files out of releases."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import build_arduino_release as release


EXAMPLE = Path("examples/EspWiFiOtaQuickStart")


class EspWiFiOtaExampleTests(unittest.TestCase):
    def test_public_content_and_selector_are_explicit(self):
        properties, files = release.validate()
        relative = {file.relative_to(ROOT) for file in files}
        self.assertEqual(properties["architectures"], "esp32,renesas_uno,samd")
        self.assertEqual(properties["includes"], "Blinker.h")
        self.assertEqual({p.name for p in relative if EXAMPLE in p.parents}, {
            "EspWiFiOtaQuickStart.ino", "OtaButton.h", "UserConfig.h", "README.md",
        })
        for include in ("BlinkerWiFiOTA.h", "BlinkerOTA.h"):
            self.assertIn(Path("src") / include, relative)
        sketch = (ROOT / EXAMPLE / "EspWiFiOtaQuickStart.ino").read_text(encoding="utf8")
        self.assertIn('#if __has_include("LocalOtaPolicy.h")\n#include <BlinkerWiFiOTA.h>', sketch)
        self.assertIn("if (otaButton.request(pressed, enabled, now)) ota.arm(otaPolicy, now);", sketch)
        self.assertEqual(sketch.count("ota.arm("), 1)
        self.assertNotIn("BLINKER_OTA_ONCE_AT_CONNECT", sketch)
        self.assertNotIn("ESP.restart(", sketch)
        self.assertIn("Blinker.run();", sketch)
        self.assertIn("ota.poll(now);", sketch)

    def test_private_example_changes_are_not_distributable(self):
        _, files = release.validate()
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            release.stage(base, files)
            with patch.object(release, "REPOSITORY", base):
                config = base / EXAMPLE / "UserConfig.h"
                original = config.read_text(encoding="utf8")
                for value in ("REPLACE_WITH_DEVICE_KEY", "YOUR_WIFI_SSID", "YOUR_WIFI_PASSWORD", "(-1)"):
                    with self.subTest(value=value):
                        config.write_text(original.replace(value, "RENDERED"), encoding="utf8")
                        with self.assertRaisesRegex(ValueError, "public placeholders"):
                            release.validate()
                config.write_text(original, encoding="utf8")
                for extra in (EXAMPLE / "LocalOtaPolicy.h", EXAMPLE / "Extra.h",
                              Path("src/localOTApolicy.h"), Path("examples/WiFiQuickStart/LocalOtaPolicy.h")):
                    with self.subTest(extra=extra):
                        target = base / extra
                        target.write_text("// generated", encoding="utf8")
                        with self.assertRaisesRegex(ValueError, "ESP WiFi OTA example|local OTA policy"):
                            release.validate()
                        target.unlink()
                release.validate()


if __name__ == "__main__":
    unittest.main()
