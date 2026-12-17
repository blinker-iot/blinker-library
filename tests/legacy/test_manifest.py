"""Tests for the opt-in single-sketch manifest generator."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import legacy_manifest as manifest
sys.path.pop(0)


def fields(source, *specs):
    header = manifest.generate(source, specs)
    return re.findall(r'X\("([^"]+)", (\w+)\)', header)


class LegacyManifestTests(unittest.TestCase):
    def test_branch_uses_values_not_variable_names(self):
        sketch = """
        int probe = 11;
        void loop() {
          if (active) { int other = 22; Blinker.print("value", other); }
          else { Blinker.print("value", probe); }
        }
        """
        self.assertEqual(fields(sketch), [("value", "Int")])
        self.assertNotIn("probe", manifest.generate(sketch))

    def test_stable_key_order_and_nondefault_revision(self):
        a = 'Blinker.print("on", true);'
        b = 'Blinker.print("answer", -2.5);'
        output = manifest.generate(a + b, revision=7)
        self.assertEqual(output, manifest.generate(b + a, revision=7))
        self.assertEqual(output, '#define BLINKER_LEGACY_REVISION 7U\n'
                         '#define BLINKER_LEGACY_FIELDS(X) \\\n'
                         '    X("answer", Real) \\\n'
                         '    X("on", Bool)\n')

    def test_object_macros_and_strings(self):
        sketch = r'''
        #define PANEL "power"
        #define BTN PANEL
        #define LABEL ("msg")
        #define IGNORE(a) Blinker.print("unused",a)
        BlinkerButton b(BTN);
        BlinkerText t{LABEL};
        BlinkerNumber n("num-1");
        BlinkerSlider s("s");
        BUILTIN_SWITCH.attach(handler);
        Blinker.attachData(dataRead);
        '''
        self.assertEqual(fields(sketch), [
            ("legacyInput", "Input"), ("msg", "Text"), ("num-1", "Real"),
            ("power", "Button"), ("s", "Slider"), ("switch", "Button")])

    def test_typed_parameters_and_block_scope(self):
        sketch = """
        void read(const String& item) { Blinker.print("msg",item); }
        void sample(uint32_t item) { Blinker.print("counter",item); }
        void loop() {
            unsigned long ms = millis(); Blinker.print("ms",ms);
            bool a = true;
            { float a = 5.2f; Blinker.print("number", a); }
            Blinker.print("ok", a);
        }"""
        self.assertEqual(fields(sketch), [
            ("counter", "UInt"), ("ms", "UInt"), ("msg", "Text"),
            ("number", "Real"), ("ok", "Bool")])

    def test_scalar_literals_and_calls(self):
        sketch = """
        #define S_IN 10UL
        Blinker.print("a", 1.4f);
        Blinker.print("b", "hello");
        Blinker.print("c", millis());
        Blinker.print("d", random(1, 2));
        Blinker.print("e", S_IN);
        Blinker.print("f", -12);
        Blinker.print("g", int32_t(n));
        Blinker.print("h", false);
        """
        self.assertEqual([v for _, v in fields(sketch)],
                         ["Real", "Text", "UInt", "Int", "UInt", "Int", "Int", "Bool"])

    def test_comments_literals_and_private_values(self):
        sketch = r'''
        // Blinker.print("secret",1);
        /* Blinker.attachData(ignored); BlinkerButton b("secret"); */
        const char* pwd = "secret";
        String f = "Blinker.print(\"secret\",true)";
        auto r = R"BLINK(Blinker.print("secret",1))BLINK";
        Blinker.begin(auth, ssid, pwd);
        Blinker.print("note", "secret, /* text */ and // text");
        '''
        self.assertEqual(fields(sketch), [("note", "Text")])
        self.assertNotIn("secret", manifest.generate(sketch))

    def test_dynamic_key_needs_whitelist(self):
        sketch = 'Blinker.print(prefix + String(index), readSensor());'
        with self.assertRaisesRegex(manifest.ManifestError, "dynamic key"):
            fields(sketch)
        self.assertEqual(fields(sketch, "sensor2=Int", "sensor1=Int"),
                         [("sensor1", "Int"), ("sensor2", "Int")])

    def test_conflicts_and_unknown_values_are_explicit(self):
        sketch = 'if(c)Blinker.print("v", 1);else Blinker.print("v", 2.0);'
        with self.assertRaisesRegex(manifest.ManifestError, "conflicting"):
            fields(sketch)
        self.assertEqual(fields(sketch, "v=Real"), [("v", "Real")])
        sketch = 'Blinker.print("v", weird(1, other(2,3)));'
        with self.assertRaisesRegex(manifest.ManifestError, "unknown value"):
            fields(sketch)
        self.assertEqual(fields(sketch, "v=text"), [("v", "Text")])

    def test_ambiguous_destinations_fail(self):
        for source in ('Blinker.print("legacyInput", "value");',
                       'BlinkerButton b("shared"); BlinkerText t("shared");',
                       'Blinker.print(1);', 'Blinker.print("key", 1, 2);',
                       'Blinker.print("key", 5;', '/* no end', 'Blinker.run();'):
            with self.subTest(source=source), self.assertRaises(manifest.ManifestError):
                fields(source)
        with self.assertRaises(manifest.ManifestError):
            fields('BlinkerButton b("a");', "a=Text")

    def test_byte_limit_and_escaping(self):
        self.assertEqual(fields('Blinker.print("温度",3);'), [("温度", "Int")])
        self.assertEqual(fields('', "x" * 64 + "=UInt"), [("x" * 64, "UInt")])
        self.assertIn(r'X("a\"b\\c", Text)', manifest.generate('', ['a"b\\c=Text']))
        for spec in ("温" * 22 + "=Int", "=Float", "a\nb=Text", "a=Unknown", "x=Input"):
            with self.subTest(spec=spec), self.assertRaises(manifest.ManifestError):
                fields("", spec)
        for value in (-1, 0, 2**32):
            with self.assertRaises(manifest.ManifestError):
                manifest.generate("BUILTIN_SWITCH.print();", revision=value)

    def test_cli_does_not_change_source_or_expose_private_arguments(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            sketch, out = root / "Measure.ino", root / "Generated.h"
            data = b'\xef\xbb\xbfBlinker.print(key, "private-value");\r\n'
            sketch.write_bytes(data)
            command = [sys.executable, "-I", "-B", str(ROOT / "tools/legacy_manifest.py"),
                       str(sketch), "--output"]
            run = lambda *args: subprocess.run(command + list(args), capture_output=True)
            self.assertEqual(run(str(out), "--field", "one=Text", "--field", "two=Text",
                                 "--revision", "2").returncode, 0)
            original = out.read_bytes()
            self.assertIn(b"REVISION 2U", original)
            self.assertNotIn(b"private-value", original)
            result = run(str(out))
            self.assertNotEqual(result.returncode, 0)
            self.assertNotIn(b"private-value", result.stdout + result.stderr)
            self.assertEqual(out.read_bytes(), original)
            self.assertNotEqual(run(str(sketch), "--field", "one=Text").returncode, 0)
            self.assertEqual(sketch.read_bytes(), data)

    @unittest.skipUnless(os.environ.get("BLINKER_LEGACY_042"),
                         "set BLINKER_LEGACY_042 to test the original external 0.4.2 sketches")
    def test_reference_sketches(self):
        root = Path(os.environ["BLINKER_LEGACY_042"]) / "examples"
        common = [("legacyInput", "Input"), ("millis", "UInt")]
        expected = {
            "Hello": [("btn-abc", "Button"), ("legacyInput", "Input"), ("num-abc", "Real")],
            "Print": common,
            "Button": [("ButtonKey", "Button")] + common,
            "Number": [("NUMKey", "Real")] + common,
            "TEXT": [("TextKey", "Text")] + common,
            "Slider": [("SliderKey", "Slider")] + common,
            "Switch": [("switch", "Button")],
        }
        for name, wanted in expected.items():
            with self.subTest(name=name):
                base = root / "Blinker_Hello" if name == "Hello" else root / "Blinker_Widgets" / f"Blinker_{name}"
                path = base / f"{name}_WiFi" / f"{name}_WiFi.ino"
                self.assertEqual(fields(path.read_text(encoding="utf-8-sig")), wanted)


if __name__ == "__main__":
    unittest.main()
