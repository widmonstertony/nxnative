"""Keep the iOS 16.1 game data and the linked host independently verifiable."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'scripts'))
import build_tonton_compatible_framework as builder
sys.path.pop(0)


class RetainedZA(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'requires a C compiler')
    def test_legacy_observer_dispatch(self):
        host = Path(__file__).resolve().parents[2] / 'host'
        source = (host / 'loader_legacy.inc').read_text()
        start = source.index('static void register_gates(')
        register = source[start:source.index('\n}', start) + 2]
        header = (host / 'dm.h').read_text()
        start = header.index('enum { OBS_')
        observers = header[start:header.index('};', start) + 2]
        harness = """
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define LOG(...) ((void)0)
#define die(...) exit(2)
typedef struct { char *name; uint64_t base; } module_t;
static void gate_register(uint64_t pc, char *kind, int arg, unsigned long orig) {
    printf("%d ", arg);
}
""" + observers + '\n' + register + """
int main(void) {
    module_t main_module = {"main", 0}, sdk = {"sdk", 0};
    register_gates(&main_module, ".");
    register_gates(&sdk, ".");
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as folder:
            work = Path(folder)
            main = work / 'main.gates.tsv'
            main.write_text(''.join(f'{n} obs {n} 0\n' for n in range(26, 31)) + '50 svc 26 0\n')
            (work / 'sdk.gates.tsv').write_text('10 obs 26 0\n20 obs 65558 0\n')
            for flags, expected in [([], [26, 27, 28, 29, 30]),
                                    (['-DDM_ZA_RETAINED_202_INPUTS=1'], [30, 31, 32, 33, 34])]:
                subprocess.run(['cc', *flags, '-x', 'c', '-', '-o', 'dispatch'],
                               cwd=work, input=harness, text=True, check=True)
                args = subprocess.check_output(['./dispatch'], cwd=work, text=True)
                self.assertEqual(list(map(int, args.split())), expected + [26, 26, 65558])
            main.write_text('10 obs 31 0\n')
            self.assertEqual(subprocess.run(['./dispatch'], cwd=work).returncode, 2)


class RetainedArceus(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.source = self.root / f'DmGame{builder.ARCEUS_TITLE}.framework'
        tables = self.source / 'dm'
        tables.mkdir(parents=True)
        (self.source / 'DmGame').touch()
        for name, ident in builder.ARCEUS_MODULES.items():
            (tables / (name + '.fixups.tsv')).write_text('# BUILD_ID\t' + ident + '\n')
        self.manifest = dict(schema=1, title_id=builder.ARCEUS_TITLE, modules=list(builder.ARCEUS_MODULES),
                             framework_executable='DmGame', framework=self.source.name, image_marker=builder.MARKER,
                             package_version='', min_os='16.1', nro_count=0, chain=builder.ARCEUS_CHAIN,
                             loader='FR', tonton_host_abi='tonton-signed-text-v1')

    def build(self, **changes):
        data = dict(self.manifest, **changes)
        (self.source / 'game.manifest.json').write_text(json.dumps(data))
        return builder.build_framework(self.root, None, self.root / 'output', builder.ARCEUS_TITLE,
                                       list(builder.ARCEUS_MODULES), '16.1', 'Game', '1.1.1',
                                       retained_framework=self.source, package_version='v262144')

    def test_first_and_subsequent_updates_use_the_same_reader(self):
        with patch.object(builder, '_build_framework') as link:
            self.build()
            initial = link.call_args
            self.build(loader='FH', tonton_host_abi=builder.ABI, package_version='v262144')
            self.assertEqual(initial, link.call_args)
            self.assertIn(builder.ARCEUS_CHAIN, initial.args)
            self.assertIn((self.source / 'DmGame').resolve(), initial.args)

    def test_bad_data_is_rejected_before_linking(self):
        with patch.object(builder, '_build_framework') as link:
            for change in (dict(loader='FH'), dict(tonton_host_abi=builder.ABI), dict(package_version='v1'),
                           dict(chain='b-c6c6ac82aed1'), dict(unbound_resource_tables=True), dict(min_os='17.0')):
                with self.subTest(change=change), self.assertRaises(ValueError):
                    self.build(**change)
            (self.source / 'dm/sdk.fixups.tsv').write_text('# BUILD_ID\tunrelated\n')
            with self.assertRaisesRegex(ValueError, 'sdk'):
                self.build()
            link.assert_not_called()

    def test_shell_exports_alone_do_not_guarantee_cloud_saves(self):
        with patch.object(builder.subprocess, 'check_output') as nm:
            nm.return_value = '_dm_glue_shell_lifecycle\n'
            with self.assertRaisesRegex(ValueError, 'iCloud'):
                builder.check_arceus_host('DmGame')
            nm.return_value += ('_front_cloudkit_fetch\n_front_cloudkit_store\n'
                                '_save_sync_mount_user\n_save_sync_stop_for_shell\n')
            builder.check_arceus_host('DmGame')
            self.assertIn('-Uj', nm.call_args.args[0])


class RetainedProfiles(unittest.TestCase):
    def test_storm_heap_split_is_isolated_and_matches_the_heap_check(self):
        import runpy
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            title = '010020100CF62000'
            src = root / title / 'game.tsv'
            src.parent.mkdir()
            original = ('mem_reserve\t0x140000000\nmem_alias\t0x118000000\n'
                        'mem_stack\t0x10000000\napp_pool\t0xCD500000\n')
            src.write_text(original)
            env = {'DM_GAMES_DIR': temp}
            fixups = {'main': '# BUILD_ID\td3016fc0c0402dfb70fba6b826ea772f\n'}
            prepared = builder.retained_memory_profile(title, fixups, root / 'work', env)
            out = Path(prepared['DM_GAMES_DIR']) / title / 'game.tsv'
            signal = runpy.run_path(str(builder.REPO / 'dm/games/profile_guess.py'))['heap_signals']
            values = {key: value for key, value in (row.split('\t', 1) for row in original.splitlines())}
            measured = signal('SetHeapSize OOM: req 0x81e00000 > cap 0x8000000', values)
            self.assertEqual(out.read_text(), original.replace('0x118000000', measured['mem_alias'][0]))
            self.assertEqual(src.read_text(), original)
            self.assertIs(builder.retained_memory_profile(title, fixups, root / 'other', prepared), prepared)
            self.assertIs(builder.retained_memory_profile('01005E6010114000', {}, root, env), env)
            with self.assertRaisesRegex(ValueError, 'Unknown Storm'):
                builder.retained_memory_profile(title, {'main': ''}, root, env)

    def test_original_profile_and_module_identity_are_required(self):
        for title, (old, version, package, target, stamp) in builder.RETAINED_PROFILES.items():
            with self.subTest(title=title), tempfile.TemporaryDirectory() as temp:
                base = Path(temp)
                src = base / f'DmGame{title}.framework'
                (src / 'dm').mkdir(parents=True)
                (base / title).mkdir()
                profile = base / title / 'game.tsv'
                link = title == builder.LINK_TITLE
                za = title == builder.ZA_TITLE
                independent = title in builder.INDEPENDENT_INPUTS
                display = '2.0.2' if za else '1'
                ids = (dict(main='c8b28801a4f97a6bc1cf169c759a144b', sdk='0bce43d102a52d02033ca5e145d4be53')
                       if link else dict(main='a' * 32))
                if title in (builder.VIOLET_TITLE, builder.CRISIS_TITLE):
                    violet = title == builder.VIOLET_TITLE
                    ids = dict(main='709bfd66115298640155fcc4979dba15' if violet else '4710b51eb3a3c05cbba60fe43d921d2f')
                    (src / 'dm/main.gates.tsv').write_text(
                        '1 obs 26 0x2b7a784\n2 obs 27 0x2b7a868\n3 obs 33 0xcf11ec\n4 obs 34 0x192bd30\n'
                        if violet else '1 obs 21 0xdb6680\n2 obs 293 0xdb6038\n')
                if za:
                    ids = dict(main='b1f12fd919eae86ab8a978317677e64b', sdk='df7a3960c74c3a4803f826c587153252')
                    gates = src / 'dm/main.gates.tsv'
                    gates.write_text('0x628ed70\tobs\t26\t0x1b292dc\n'
                                     '0x628ed9c\tobs\t27\t0x1b296f0\n'
                                     '0x628edc8\tobs\t28\t0x425c70\n'
                                     '0x628edf4\tobs\t29\t0x2b7bfbc\n'
                                     '0x628ee20\tobs\t30\t0x1802f50\n')
                builds = '\t'.join(f'{key}={value}' for key, value in ids.items())
                profile.write_text(f'title_id\t{title}\nprogram_id\t{title}\nmodules\t{" ".join(ids)}\n'
                                   f'package\t{package}\nbuild\t{package}\t{display}\t{builds}\n')
                expected = {module: f'# BUILD_ID\t{value}\n' for module, value in ids.items()}
                for module, data in expected.items():
                    (src / 'dm' / (module + '.fixups.tsv')).write_text(data)
                fixups = src / 'dm/main.fixups.tsv'
                row = dict(loader='FH' if independent else 'FR', display_version=display, chain=old, package_version=version, min_os='16.1',
                           graphics_api='gl' if stamp is None else 'nvn',
                           tonton_host_abi=builder.ABI if independent else 'tonton-signed-text-v1',
                           framework=src.name, image_marker=builder.MARKER)

                def validate(title=title, src=src, row=row, ids=ids, package=package, **changes):
                    return builder.retained_profile_inputs(title, src, dict(row, **changes), list(ids),
                                                           package, '16.1', {'DM_GAMES_DIR': temp})

                self.assertEqual(validate(), (target, expected))
                self.assertEqual(validate(loader='FH', tonton_host_abi=builder.ABI,
                                          chain=target, package_version=package), (target, expected))
                with self.assertRaises(ValueError):
                    validate(loader='FH', tonton_host_abi=builder.ABI, chain=target, package_version='v999999')
                if za:
                    with self.assertRaisesRegex(ValueError, 'Unsupported Z-A'):
                        validate(display_version='2.0.1')
                    original_gates = gates.read_text()
                    gates.write_text(original_gates.replace('\t27\t', '\t31\t'))
                    with self.assertRaisesRegex(ValueError, 'observation gates'):
                        validate()
                    gates.write_text(original_gates)
                if independent:
                    with self.assertRaisesRegex(ValueError, 'Incompatible'):
                        validate(loader='FR', tonton_host_abi='tonton-signed-text-v1')
                    original = profile.read_text()
                    profile.write_text(original.replace(ids['main'], '0' * 32))
                    reason = {builder.ZA_TITLE: 'Unsupported Z-A', builder.LINK_TITLE: 'Unsupported EXTELLA LINK',
                              builder.CRISIS_TITLE: 'Unexpected retained observation gates'}
                    with self.assertRaisesRegex(ValueError, reason.get(title, 'module build mismatch')):
                        validate()
                    profile.write_text(original)
                if title in (builder.VIOLET_TITLE, builder.CRISIS_TITLE):
                    gates = src / 'dm/main.gates.tsv'
                    original = gates.read_text()
                    gates.write_text(original + '5 obs 0 0x100\n')
                    with self.assertRaisesRegex(ValueError, 'observation gates'):
                        validate()
                    gates.write_text(original)
                if stamp is None:
                    with self.assertRaisesRegex(ValueError, 'GL'):
                        validate(graphics_api='nvn')
                with self.assertRaises(ValueError):
                    validate(chain='b-ffffffffffff')
                with self.assertRaises(ValueError):
                    validate(unbound_resource_tables=True)
                fixups.write_text('# BUILD_ID\t' + 'b' * 32 + '\n')
                with self.assertRaisesRegex(ValueError, 'module build mismatch'):
                    validate()

    def test_signed_front_keeps_the_original_section_order(self):
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            src = work / 'reference'
            src.write_bytes(b'front.text.data')
            sections = {('__TEXT', '__dmmainx1'): (0, 5), ('__TEXT', '__dmmainx0'): (6, 4),
                        ('__DMmainW', '__img'): (11, 4)}
            metadata = '# TEXT_END\t4\n# PATCH_OFF\t-32\n# FILE_IMAGE_LEN\t8\n'
            tools = str(builder.REPO / 'dm/ios/tools')
            with patch.object(sys, 'path', [tools, *sys.path]), \
                    patch('build_game_framework.host_sections', return_value=sections), \
                    patch('build_game_framework.verify_reference_mod0') as verify, \
                    patch.object(builder.subprocess, 'check_output', return_value='') as embed:
                def assemble(data):
                    builder.retained_front_assembly(work, work, src, work / 'output.s', ['main'],
                                                    {'main': data}, {})
                assemble(metadata)
                verify.assert_called_once_with(src, 'main', (6, 4), (11, 4), 4, True)
                self.assertEqual((work / 'main.patched.bin').read_bytes(), b'textdatafront')
                self.assertEqual(embed.call_args.kwargs['env']['DM_IOS_SIGNED_FRONT'], '1')
                with self.assertRaisesRegex(ValueError, 'front layout'):
                    assemble(metadata + '# BACK_LEN\t1\n')
                embed.assert_called_once()
