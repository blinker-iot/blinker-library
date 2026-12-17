"""Negative controls on the offline plan. Never alter an existing build."""
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check

out = Path(sys.argv.pop(1)).resolve() if __name__ == '__main__' and len(sys.argv) > 1 else None


@unittest.skipUnless(out, 'supply the path to an offline S3 build')
class S3ProductChecks(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        global image, table, signature
        image = (out / 'target' / (check.NAME + '.bin')).read_bytes()
        table = (out / 'target' / (check.NAME + '.partitions.bin')).read_bytes()
        signature = json.loads((out / 'signature.json').read_text())

    def test_original(self):
        self.assertGreater(check.capacity(table, image)['freeAfterRounding'], 0)
        check.check_policy(image, signature)

    def test_linked_application(self):
        elf = (out / 'target' / (check.NAME + '.elf')).read_bytes()
        result = check.linked_application(elf, image)
        self.assertEqual(set(result['executableFunctions']), set(check.FUNCTIONS))
        other = bytearray(image)
        other[176] ^= 1
        with self.assertRaisesRegex(ValueError, 'ELF digest'):
            check.linked_application(elf, other)

    def test_trial_calls_require_each_destination(self):
        # Symbol presence alone must not count as a trial, and a call seen
        # outside the caller's address range must not satisfy the check.
        names = sorted(set(check.CALLS).union(*check.CALLS.values()))
        addresses = {name: 0x1000 + 0x200 * i for i, name in enumerate(names)}
        nm = '\n'.join(f'{addr:x} 00000100 T {name}' for name, addr in addresses.items())
        omitted = None

        def inspect(tool, *args):
            if tool == 'nm':
                return nm
            caller = args[-1].split('=')[1]
            lines = []
            for i, name in enumerate(check.CALLS[caller]):
                addr = addresses[caller] + 4 * i
                if omitted == (caller, name):
                    addr = addresses[caller] + 0x100
                lines.append(f'{addr:x}: 123456 call8 {addresses[name]:x} <{name}>')
            return '\n'.join(lines)

        observed = check.trial_calls(inspect)
        for source, callees in check.CALLS.items():
            for target in callees:
                with self.subTest(source=source, target=target):
                    self.assertIn([source, target], observed)
                    omitted = (source, target)
                    with self.assertRaisesRegex(ValueError, 'missing call'):
                        check.trial_calls(inspect)

    def test_wrong_layout(self):
        other = bytearray(table)
        other[4] ^= 1
        with self.assertRaisesRegex(ValueError, 'partition table'):
            check.capacity(other, image)

    def test_oversize(self):
        with self.assertRaisesRegex(ValueError, 'exceeds'):
            check.capacity(table, image.ljust(0x300001, b'\xff'))

    def test_different_chip_or_flash(self):
        for index in (3, 12):
            other = bytearray(image)
            other[index] ^= 0x10
            with self.assertRaisesRegex(ValueError, '16 MiB S3'):
                check.capacity(table, other)

    def test_old_image(self):
        with self.assertRaisesRegex(ValueError, 'receipt mismatch'):
            check.check_policy(image, dict(signature, sha256='0' * 64))

    def test_relabelled_policy(self):
        for relative in (0, 12, 16):
            other = bytearray(image)
            other[image.index(b'LAB3S327') + relative] ^= 1
            with self.assertRaisesRegex(ValueError, 'embedded'):
                check.check_policy(other, dict(signature, sha256=check.digest(other)))


if __name__ == '__main__':
    unittest.main()
