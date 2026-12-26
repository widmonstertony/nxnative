"""Guard the retained iPadOS 16.1 Kart shader and guest pairing."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'scripts'))
import build_tonton_compatible_framework as builder
sys.path.pop(0)


class RetainedKart(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        work = Path(tmp.name)
        title = builder.KART_TITLE
        self.fw = work / f'DmGame{title}.framework'
        (self.fw / 'dm').mkdir(parents=True)
        (self.fw / 'DmGame').touch()
        for module, ident in builder.KART_MODULES.items():
            (self.fw / 'dm' / f'{module}.fixups.tsv').write_text(f'# BUILD_ID\t{ident}\n')
        self.manifest = dict(schema=1, title_id=title, framework=self.fw.name, framework_executable='DmGame',
                             modules=list(builder.KART_MODULES), chain=builder.KART_CHAIN, loader='FR',
                             tonton_host_abi='tonton-signed-text-v1', min_os='16.1', package_version='v0',
                             shader_contract_sha256=builder.KART_CONTRACT, nro_count=0)
        self.engine = work / 'engine'
        self.output = work / 'out'

    def build(self, *, minimum='16.1', shader_chain=None, package_version='v0', modules=None):
        (self.fw / 'game.manifest.json').write_text(json.dumps(self.manifest))
        return builder.build_framework(engine=self.engine, patched=None, work=self.output, title=builder.KART_TITLE,
                                       modules=list(builder.KART_MODULES) if modules is None else modules,
                                       minimum=minimum, name='Mario Kart World', display_version='1.0',
                                       package_version=package_version, retained_framework=self.fw, shader_chain=shader_chain)

    def test_wrong_inputs(self):
        with self.assertRaises(ValueError):
            self.build(minimum='17.0')
        with self.assertRaises(ValueError):
            self.build(shader_chain=builder.OOT_CHAIN)
        with self.assertRaises(ValueError):
            self.build(package_version='v917504')
        with self.assertRaises(ValueError):
            self.build(modules=['main', 'sdk'])
        self.manifest['shader_contract_sha256'] = 'a' * 64
        with self.assertRaisesRegex(ValueError, 'Kart'):
            self.build()

    def test_wrong_module(self):
        (self.fw / 'dm/sdk.fixups.tsv').write_text('# BUILD_ID\tunknown\n')
        with self.assertRaisesRegex(ValueError, 'sdk'):
            self.build()

    def test_isolated_layout(self):
        dm = self.engine / 'dm'
        nvn = dm / 'gfx/nvn'
        (nvn / 'oot16/tex').mkdir(parents=True)
        (nvn / 'legacy').mkdir()
        (nvn / 'oot16/nvn_mtl_legacy.inc').touch()
        (nvn / 'oot16/dmsh_chain.h').touch()
        profile = dm / 'games' / builder.KART_TITLE
        profile.mkdir(parents=True)
        original = 'mem_reserve\t0x320000000\nmem_alias\t0x100000000\n'
        (profile / 'game.tsv').write_text(original)
        (profile / 'ios16-memory.tsv').write_text('mem_alias\t0xb0000000\n')
        def inspect(stage, tables, work, title, modules, version, name, display, jobs, env,
                    package, shelf, chain, reference, fixups, elapsed):
            self.assertIn('mem_alias\t0xb0000000', (stage / 'dm/games' / title / 'game.tsv').read_text())
            self.assertTrue(shelf)
            self.assertFalse(elapsed)
            self.assertEqual(chain, builder.KART_CHAIN)
            self.assertEqual(reference, (self.fw / 'DmGame').resolve())
        with patch.object(builder, '_build_framework', side_effect=inspect) as link:
            self.build()
            link.assert_called_once()
            self.manifest.update(loader='FH', tonton_host_abi=builder.ABI, image_marker=builder.MARKER)
            del self.manifest['shader_contract_sha256']
            self.build()
            self.assertEqual(link.call_count, 2)
            for key, bad in [('image_marker', 'wrong'), ('chain', builder.OOT_CHAIN),
                             ('tonton_host_abi', 'tonton-signed-text-v1')]:
                with self.subTest(key=key), patch.dict(self.manifest, {key: bad}):
                    with self.assertRaisesRegex(ValueError, 'Kart'):
                        self.build()
            self.assertEqual(link.call_count, 2)
        self.assertEqual((profile / 'game.tsv').read_text(), original)
