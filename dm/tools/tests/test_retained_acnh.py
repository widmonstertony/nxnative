"""Fixture-only checks for split guest code and writable data."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'scripts'))
from tonton_retained_acnh import apply_records


def patch(*offsets):
    return b'IPS32' + b''.join((0x100 + n).to_bytes(4, 'big') + b'\x00\x04test' for n in offsets) + b'EEOF'


class RetainedAcnh(unittest.TestCase):
    def setUp(self):
        self.image = bytearray(128)

    def apply(self, *offsets):
        return apply_records(self.image, (8, 64), (80, 16), 32, bytes(48),
                             ((0, 28), (32, 8), (40, 8)), patch(*offsets))

    def test_write_to_live_sections_only(self):
        self.assertEqual(self.apply(8, 36, 40), 3)
        self.assertEqual(self.image[16:20], b'test')
        self.assertEqual(self.image[84:92], b'testtest')
        self.assertEqual(self.image[40:56], bytes(16))

    def test_no_writes_on_rewrite_collision(self):
        self.image[84] = 1
        before = self.image[:]
        with self.assertRaisesRegex(ValueError, 'conflicts'):
            self.apply(8, 36)
        self.assertEqual(self.image, before)

    def test_reject_padding_unaligned_outside(self):
        for n in (28, 3, 48):
            with self.assertRaisesRegex(ValueError, 'unaligned'):
                self.apply(0, n)
            self.assertEqual(self.image, bytes(128))


if __name__ == '__main__':
    unittest.main()
