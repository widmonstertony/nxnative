import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from build_nonpoint_metal3 import selection


class VariantSelection(unittest.TestCase):
    def test_keep_seed_and_combine_runs(self):
        with tempfile.TemporaryDirectory() as tmp:
            seed, menu, race = [Path(tmp) / name for name in ('keys', 'menu', 'race')]
            keys = [f'{i:016x}_b' for i in range(4)]
            seed.write_text(keys[0])
            menu.write_text(f'[dm] Non-point vertex variant {keys[1]} loaded precompiled Metal 3; original point/TF entry retained\n')
            race.write_text(f'Non-point vertex variant {keys[2]} entry=main0 compiled in 815.2ms; original point/TF entry retained\n'
                            f'Non-point vertex variant {keys[3]} failed: missing library\n')
            self.assertEqual(selection(seed, [race, menu, race], dict.fromkeys(keys)), keys[:3])
            self.assertEqual(selection(seed, [], dict.fromkeys(keys)), keys[:1])
            with self.assertRaisesRegex(ValueError, 'Unrecognized'):
                selection(None, [race], dict.fromkeys(keys[:2]))
            with self.assertRaisesRegex(ValueError, 'nonempty'):
                selection(None, [], {})

    def test_full_manifest(self):
        keys = [f'{i:016x}_b' for i in range(7)]
        records = dict.fromkeys(reversed(keys))
        self.assertEqual(selection(None, [], records, all_variants=True), keys)
        with self.assertRaisesRegex(ValueError, 'combined'):
            selection(None, [Path('log')], records, all_variants=True)
        with self.assertRaisesRegex(ValueError, 'combined'):
            selection(Path('keys'), [], records, all_variants=True)
        with self.assertRaisesRegex(ValueError, 'nonempty'):
            selection(None, [], {'../bad': {}}, all_variants=True)
