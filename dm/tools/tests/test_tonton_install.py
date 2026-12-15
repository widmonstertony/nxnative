"""Compatibility updates retain usable shader paths after a container rename."""
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import Mock
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'scripts'))
from tonton_compatible_install import (gl_entries, relocated_shader_env, stage_gl_extension,
                                      verify_bundled_gl)


class RelocatedShaderEnvironment(unittest.TestCase):
    def test_repair_is_scoped_to_default_paths(self):
        old = '/var/mobile/Containers/Data/Application/AAAAAAAA-AAAA-AAAA-AAAA-AAAAAAAAAAAA'
        new = '/var/mobile/Containers/Data/Application/BBBBBBBB-BBBB-BBBB-BBBB-BBBBBBBBBBBB'
        title = '010029b0118e8000'
        resources = f'{old}/Documents/Games/{title}/Resources'.encode()
        repair = (b'DM_ROMFS_OVERLAY=' + resources + b'/romfs-overlay\r\n'
                  b' DM_MSL_DIR=' + resources + b'/msl\r\n'
                  b'DM_NVN_SHMAP=' + resources + b'/dm/shader_map.tsv\n')
        retain = (b'# DM_MSL_DIR=' + resources + b'/msl\n'
                  b'DM_ROMFS_OVERLAY=' + resources + b'/romfs-overlay:/other\n'
                  b'DM_ROMFS_OVERLAY=' + resources + b'/romfs-overlay-custom\n'
                  b'DM_SAVE=' + resources + b'/save\n'
                  b'DM_MSL_DIR=' + resources + b'/msl-custom\n'
                  b'DM_NVN_SHMAP=' + resources.replace(title.encode(), b'010029b0118e8010') + b'/dm/shader_map.tsv')
        expected = repair.replace(old.encode(), new.encode()) + retain
        self.assertEqual(relocated_shader_env(repair + retain, title, old, new), expected)
        self.assertEqual(relocated_shader_env(expected, title, old, new), expected)


class RetainedGL(unittest.TestCase):
    title = '010020100CF62000'
    row = b'0123456789abcdef\tvert\ta:pos=1:vec4\t/old.vert\n'
    extra = b'2222222222222222\tfrag\tb:1:48\t/new.frag\n'
    lib = b'MTLBgl_0123456789abcdef_v\0'
    extended = lib + b'gl_2222222222222222_f\0'

    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.dest = self.root / 'GameResources' / self.title.lower() / 'Resources/msl/gl'
        self.dest.mkdir(parents=True)
        self.table = self.dest / 'gl_shaders.tsv'
        self.library = self.dest / 'gl_shaders.metallib'
        self.table.write_bytes(self.row)
        self.library.write_bytes(self.lib)
        (self.root / self.table.name).write_bytes(self.row + self.extra)
        (self.root / self.library.name).write_bytes(self.extended)

    def test_additive_pair(self):
        self.assertEqual(stage_gl_extension(self.root, self.title, self.root), (self.table, self.library))
        self.assertEqual(self.library.read_bytes(), self.extended)
        self.assertEqual(self.table.read_bytes(), self.row + self.extra)

    def test_reject_changed_binding_and_invalid_export(self):
        for table, library in ((self.row.replace(b'pos=1', b'pos=0') + self.extra, self.extended),
                               (self.row + self.extra, self.lib),
                               (self.row + self.extra, self.extended.replace(b'_f', b'_v')),
                               (self.extra, self.extended)):
            with self.subTest(table=table, library=library):
                (self.root / self.table.name).write_bytes(table)
                (self.root / self.library.name).write_bytes(library)
                with self.assertRaises(ValueError):
                    stage_gl_extension(self.root, self.title, self.root)
                self.assertEqual(self.table.read_bytes(), self.row)
                self.assertEqual(self.library.read_bytes(), self.lib)

    def test_refuse_duplicate_key_and_stamped_extension(self):
        with self.assertRaises(ValueError):
            gl_entries(self.row * 2)
        (self.dest / 'gl_build.json').write_text('{}')
        with self.assertRaises(ValueError):
            stage_gl_extension(self.root, self.title, self.root)

    def test_gl_only_stamp(self):
        manifest = dict(title_id=self.title, graphics_api='gl')
        stamp = dict(game_id=self.title, graphics_api='gl', shader_count=1, unresolved_source_count=0,
                     table_sha256=hashlib.sha256(self.row).hexdigest(),
                     library_sha256=hashlib.sha256(self.lib).hexdigest())
        archive = Mock()
        archive.read.side_effect = lambda name: (json.dumps(stamp) if name.endswith('.json')
                                                  else (self.root / name).read_bytes())
        verify_bundled_gl(archive, '', manifest)
        for key, bad in [('game_id', '0' * 16), ('unresolved_source_count', 1),
                         ('shader_count', 2), ('library_sha256', '0' * 64)]:
            before = stamp[key]
            stamp[key] = bad
            with self.assertRaises(ValueError):
                verify_bundled_gl(archive, '', manifest)
            stamp[key] = before
