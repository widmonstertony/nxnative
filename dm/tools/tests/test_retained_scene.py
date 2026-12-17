"""The retained scene companion must refuse differently laid out games."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'scripts'))
import tonton_retained_scene as scene


class SceneStage(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.src = self.root / 'source'
        self.dest = self.root / 'output'
        (self.src / 'dm').mkdir(parents=True)
        self.modules = ['main', 'subsdk0', 'sdk']
        self.manifest = dict(title_id=scene.TITLE, framework='DmGame' + scene.TITLE + '.framework',
                             modules=self.modules, min_os='16.1', loader='FR',
                             chain='b-a3a5cfdab59c', tonton_host_abi='tonton-signed-text-v1',
                             reference_code_sections=[{'sha256': 'bad'}])
        self.fields = dict(TEXT_END='0x2bb9c00', BUILD_ID='277178b7dba1b6d4949a84778d4abc58',
                           FPS_STATE_OFF='0x3ae4000', RENDER_SCALE='1', PATCH_OFF='0x3af0000')

    def write(self):
        (self.src / 'game.manifest.json').write_text(json.dumps(self.manifest))
        for name in self.modules:
            (self.src / 'dm' / (name + '.fixups.tsv')).write_text(
                ''.join(f'# {key}\t{value}\n' for key, value in self.fields.items()))

    def test_mismatched_chain(self):
        self.manifest['chain'] = 'other'
        self.write()
        with self.assertRaisesRegex(ValueError, '16.1 FR'):
            scene.stage(self.src, self.dest)
        self.assertFalse(self.dest.exists())

    def test_mismatched_frame_page(self):
        for field in ('BUILD_ID', 'FPS_STATE_OFF', 'RENDER_SCALE', 'PATCH_OFF'):
            with self.subTest(field=field), patch.dict(self.fields, {field: '0'}):
                self.write()
                with self.assertRaisesRegex(ValueError, 'ABI'):
                    scene.stage(self.src, self.dest)
                self.assertFalse(self.dest.exists())

    def test_matching_manifest_alone_does_not_authorize_another_image(self):
        self.write()
        with patch.object(scene, 'reference_assembly', return_value=([], self.manifest['reference_code_sections'])):
            with self.assertRaisesRegex(ValueError, 'identity'):
                scene.stage(self.src, self.dest)
        self.assertFalse(self.dest.exists())
