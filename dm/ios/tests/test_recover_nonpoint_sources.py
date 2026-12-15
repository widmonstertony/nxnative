"""Only byte-matched shader companions can be reused on classic Metal."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import recover_nonpoint_sources as recovery
import romfs_image


class NonPointRecovery(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.output = root / 'recovered'
        self.base = root / 'b-123456789abc'
        self.base.mkdir()
        self.archive = root / 'b-abcdef123456/nonpoint-v1'
        self.archive.mkdir(parents=True)
        for folder in (self.base, self.archive.parent):
            (folder / 'inputs.tsv').write_text('game\t0100000000000000\ninputs\t123456789012\n')
        self.key = '0123456789abcdef_b'
        self.source = b'float size [[point_size]];'
        self.binary = self.base / (self.key + '.metallib')
        self.binary.write_bytes(b'original')
        self.meta = self.base / (self.key + '.json')
        self.meta.write_text(json.dumps(dict(key=self.key, stage='vs', chain='123456789abc')))
        (self.archive / (self.key + '.metal')).write_bytes(self.source)
        row = dict(source_sha256=recovery.digest(self.source), library_sha256=recovery.digest(b'original'))
        manifest = dict(schema=1, chain='abcdef123456', shaders={self.key: row})
        (self.archive / 'manifest.json').write_text(json.dumps(manifest))

    def test_packed_library_and_origin(self):
        image = self.base.with_suffix('.img')
        romfs_image.pack(self.base, image)
        self.assertEqual(recovery.recover(image, self.output, [self.archive]), 1)
        data = json.loads((self.output / 'manifest.json').read_text())
        self.assertEqual(data['chain'], '123456789abc')
        self.assertEqual(data['shaders'][self.key]['source_chain'], 'abcdef123456')
        self.assertEqual((self.output / (self.key + '.metal')).read_bytes(), self.source)
        with self.assertRaises(ValueError):
            recovery.recover(image, self.output, [self.archive])

    def test_reject_mismatch_without_partial_output(self):
        for path in (self.binary, self.archive / (self.key + '.metal'), self.archive.parent / 'inputs.tsv', self.meta):
            with self.subTest(path=path):
                original = path.read_bytes()
                path.write_bytes(original.replace(b'"vs"', b'"ps"') if path == self.meta else b'other')
                with self.assertRaises(ValueError):
                    recovery.recover(self.base, self.output, [self.archive])
                self.assertFalse(self.output.exists())
                path.write_bytes(original)

    def test_unstamped_translation_requires_binary_match(self):
        def mismatch(args, check):
            Path(args[-1]).write_bytes(b'wrong')
        with patch.object(recovery.subprocess, 'run', mismatch):
            with self.assertRaisesRegex(ValueError, 'No matching'):
                recovery.recover(self.base, self.output, [], source_dirs=[self.archive])
        self.assertFalse(self.output.exists())

        def match(args, check):
            Path(args[-1]).write_bytes(self.binary.read_bytes())
        with patch.object(recovery.subprocess, 'run', match):
            self.assertEqual(recovery.recover(self.base, self.output, [], source_dirs=[self.archive]), 1)
        row = json.loads((self.output / 'manifest.json').read_bytes())['shaders'][self.key]
        self.assertEqual(row['transform'], 'recompile')
        self.assertEqual(row['source_sha256'], recovery.digest(self.source))

    def test_wide_rebuild_requires_exact_compiler_output(self):
        self.binary.write_bytes(b'new')
        def compile_test(args, check):
            Path(args[-1]).write_bytes(b'wrong')
        with patch.object(recovery.dmsh_wide, 'wide_loads', lambda src: src + ' '), \
                patch.object(recovery.subprocess, 'run', compile_test):
            with self.assertRaisesRegex(ValueError, 'No matching'):
                recovery.recover(self.base, self.output, [self.archive], wide=True)
        self.assertFalse(self.output.exists())


if __name__ == '__main__':
    unittest.main()
