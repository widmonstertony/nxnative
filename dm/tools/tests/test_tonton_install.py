"""Compatibility updates retain usable shader paths after a container rename."""
import io
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import Mock, patch
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'scripts'))
from tonton_compatible_install import (gl_entries, relocated_shader_env, seed_extella_link,
                                      seed_retained_link, stage_gl_extension,
                                      verify_bundled_gl, verify_link_resources)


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


class ExtellaPrewarm(unittest.TestCase):
    def test_only_seed_the_matching_empty_classic_profile(self):
        manifest = dict(title_id='010051400B17A000', package_version='v131072',
                        chain='b-a3a5cfdab59c', min_os='16.1')
        stamp = ['game\t010051400B17A000', 'inputs\t00d2f1dbe3c7']
        with TemporaryDirectory() as directory:
            folder = Path(directory)
            seed = folder / 'pso_manifest.tsv'
            seed.write_bytes(b'# empty profile\n')
            (folder / 'shader_map.tsv').write_bytes(b'different map')
            self.assertFalse(seed_extella_link(folder, manifest, stamp))
            digest = '3337d72f8d665d0df8c249de5cfac7da88218d5a1afd1c2e087d4c1cd5aea74e'
            with patch('tonton_compatible_install.sha', return_value=digest):
                self.assertFalse(seed_extella_link(folder, manifest, stamp[:1]))
                self.assertFalse(seed_extella_link(folder, dict(manifest, min_os='26.0'), stamp))
                self.assertTrue(seed_extella_link(folder, manifest, stamp))
                rows = [r for r in seed.read_text().splitlines() if not r.startswith('#')]
                self.assertEqual(len(rows), 304)
                self.assertEqual(len(set(rows)), len(rows))
                for row in rows:
                    self.assertRegex(row, r'^R\t[0-9a-f]{896}$')
                    state = bytes.fromhex(row[2:])
                    self.assertFalse(any(state[50:104]) or any(state[432:440]))
                self.assertEqual(bytes.fromhex(rows[0][2:])[:18], b'af5cf7cfb6f63620_b')
                seed.write_bytes(b'custom capture\n')
                self.assertFalse(seed_extella_link(folder, manifest, stamp))
                self.assertEqual(seed.read_bytes(), b'custom capture\n')

    def test_retained_link_preserves_custom_manifest(self):
        bridge = Mock()
        bridge.run.return_value = ''
        self.assertFalse(seed_retained_link(bridge, '/app'))
        bridge.send.assert_not_called()
        bridge.run.return_value = '1:2:240133:3:501:501:644'
        bridge.send.return_value = '/cache/test.part'
        previous = '138d0f4d07d46c3d3c017e2dba2c309af29866af7a831c80325d8f18cceb2c1c'
        with patch('tonton_compatible_install.link_file_digest', return_value='custom'):
            self.assertFalse(seed_retained_link(bridge, '/app'))
            bridge.send.assert_not_called()
        with patch('tonton_compatible_install.link_file_digest') as read:
            from tonton_compatible_install import link_prewarm
            digest = hashlib.sha256(link_prewarm()).hexdigest()
            read.side_effect = [previous, digest, 'modified']
            with self.assertRaisesRegex(ValueError, 'changed during staging'):
                seed_retained_link(bridge, '/app')
            self.assertNotIn('mv --', bridge.run.call_args.args[0])
            read.side_effect = [previous, digest, previous, digest]
            self.assertTrue(seed_retained_link(bridge, '/app'))
        command, = bridge.run.call_args.args
        self.assertIn('1:2:240133:3:501:501:644', command)
        self.assertIn('/app/dm/pso_manifest.tsv', command)
        self.assertNotIn('pso_user', command)

    def test_retained_za_requires_correct_tables_and_shader_image(self):
        from tonton_compatible_install import verify_za_resources, ZA_TABLES
        manifest = dict(title_id='0100F43008C44000', min_os='16.1', package_version='v393216',
                        display_version='2.0.2', modules=['main', 'sdk'], chain='b-38be749279d0',
                        framework='DmGame0100F43008C44000.framework')
        stamp = 'game\t0100F43008C44000\ninputs\tbbc470421a6e'
        bridge = Mock()
        table = hashlib.sha256(b'table').hexdigest()
        with TemporaryDirectory() as directory, patch('tonton_compatible_install.link_file_digest') as read:
            fw = Path(directory)
            (fw / 'dm').mkdir()
            for module in manifest['modules']:
                for name in ('fixups', 'gates', 'obs', 'cuts'):
                    (fw / 'dm' / f'{module}.{name}.tsv').write_bytes(b'table')
            bridge.run.side_effect = [stamp, '2226846259'] * 2 + [stamp, '99', 'unmatched']
            read.side_effect = lambda b, path: ZA_TABLES.get(Path(path).name, table)
            verify_za_resources(bridge, '/app', manifest, fw)
            self.assertEqual(read.call_count, 11)
            (fw / 'dm/main.gates.tsv').write_bytes(b'different')
            with self.assertRaisesRegex(ValueError, 'main.gates.tsv'):
                verify_za_resources(bridge, '/app', manifest, fw)
            with self.assertRaisesRegex(ValueError, 'image mismatch'):
                verify_za_resources(bridge, '/app', manifest, fw)
            with self.assertRaisesRegex(ValueError, 'input mismatch'):
                verify_za_resources(bridge, '/app', manifest, fw)
            with self.assertRaisesRegex(ValueError, 'Unexpected Z-A build'):
                verify_za_resources(bridge, '/app', dict(manifest, chain='b-other'), fw)

    def test_retained_link_checks_each_resource_against_the_device(self):
        manifest = dict(title_id='010051400B17A000', min_os='16.1', package_version='v131072',
                        chain='b-a3a5cfdab59c', framework='DmGame010051400B17A000.framework',
                        modules=['main', 'sdk'])
        bridge = Mock(base='http://device')
        stamp = 'game\t010051400B17A000\ninputs\t00d2f1dbe3c7'
        bridge.run.return_value = stamp
        with TemporaryDirectory() as directory:
            fw = Path(directory)
            (fw / 'dm').mkdir()
            for module in manifest['modules']:
                for name in ('fixups', 'gates', 'obs', 'cuts'):
                    (fw / 'dm' / f'{module}.{name}.tsv').write_bytes(b'table')
            with patch('tonton_compatible_install.LINK_MAP', hashlib.sha256(b'table').hexdigest()), \
                    patch('urllib.request.urlopen', side_effect=lambda *a, **kw: io.BytesIO(b'table')) as read:
                verify_link_resources(bridge, '/app', manifest, fw)
                self.assertEqual(read.call_count, 9)
                (fw / 'dm' / 'sdk.obs.tsv').write_bytes(b'different')
                with self.assertRaisesRegex(ValueError, 'sdk.obs.tsv'):
                    verify_link_resources(bridge, '/app', manifest, fw)
                bridge.run.return_value = stamp[:-1]
                with self.assertRaisesRegex(ValueError, 'shader input mismatch'):
                    verify_link_resources(bridge, '/app', manifest, fw)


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
