#!/usr/bin/env python3
"""Link a TonTon independent engine with its own profile and shader ABI."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import runpy
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile

from build_tonton_ios import REPO, binary_minima, version
from tonton_phone_cloud import framework_inputs

MARKER = 'dm_game_image_marker'
EXPORTS = (MARKER, *('dm_glue_' + s for s in (
    'version', 'start_game', 'present_game', 'focus_event', 'set_catalog', 'shader_chain')))
ABI = 'tonton-independent-host-v1'
SHELF_EXPORTS = ('dm_glue_shell_lifecycle', 'dm_glue_set_return')
KART_TITLE = '0400C3F00006E000'
KART_CONTRACT = 'b88c9e5f457cf0954b7b52ccc4b72b0259da903c8d2cab782b0e5ff99d49d35d'
KART_CHAIN = 'b-' + KART_CONTRACT[:12]
KART_MODULES = dict(main='9e244438c3d8ef1c703a6a85ef99c4f0', subsdk0='d39a7a3d44530bb61b35690e5b0383d5',
                    sdk='90ebba182862b9ecdc21fcb87b999012')
OOT_TITLE = '0400486024DEC000'
OOT_CHAIN = 'b-70fa6008c58d'
OOT_PHONE_CHAIN = 'b-3001f6435277'
OOT_BUILD = 'v131072'
OOT_MODULES = {
    'main': 'e0f3ccfaf50065ae4ea01eb5aeb13b1a',
    'subsdk0': 'b0110087a7b339ef74588d3bd0b4dd5d',
    'sdk': '1643a838814f9c10c696f930ed681e7f',
}
ARCEUS_TITLE = '01001F5010DFA000'
ARCEUS_CHAIN = 'b-ea90ed511690'
ARCEUS_HOST_SYMBOLS = frozenset(('_front_cloudkit_fetch', '_front_cloudkit_store',
                                 '_save_sync_mount_user', '_save_sync_stop_for_shell'))
ARCEUS_MODULES = {
    'main': 'aee8f150dda1b5a838806e1a5ea6827a',
    'subsdk1': '4dd097b435891c5e0e15a65dbe47124f',
    'sdk': 'b39add63421be525d352e576dab438d3',
}
LINK_TITLE = '010051400B17A000'
ZA_TITLE = '0100F43008C44000'
VIOLET_TITLE = '01008F6008C5E000'
CRISIS_TITLE = '0100D09016C6A000'
INDEPENDENT_INPUTS = frozenset((ZA_TITLE, LINK_TITLE, CRISIS_TITLE, '010053E002EA2000',
                                '010029B0118E8000', '0100E67012924000', '0400A3A01EE4C000'))
# Original program metadata, then the independently verified 16.1 input set.
# A GL-only title has no NVN input stamp. Keep the checkout's native chain.
RETAINED_PROFILES = {
    ZA_TITLE: ('b-38be749279d0', '393216', 'v393216', 'b-38be749279d0', 'bbc470421a6e'),
    LINK_TITLE: ('b-a3a5cfdab59c', 'v131072', 'v131072', 'b-a3a5cfdab59c', '00d2f1dbe3c7'),
    '010053E002EA2000': ('b-38be749279d0', 'v0', 'v0', 'b-38be749279d0', 'cdbefaeb4021'),
    '010029B0118E8000': ('b-a3a5cfdab59c', '', 'v196608', 'b-a3a5cfdab59c', '792e6d71b578'),
    '0100E67012924000': ('b-a3a5cfdab59c', '', 'v262144', 'b-a3a5cfdab59c', 'eddb645ae72c'),
    '0100F2C0115B6000': ('b-a3a5cfdab59c', '', 'v720896', 'b-a3a5cfdab59c', 'ed3afea18bbf'),
    '0100B8E016F76000': ('b-a3a5cfdab59c', 'v131072', 'v131072', 'b-a3a5cfdab59c', 'a6da443cc3aa'),
    '0100B3F000BE2000': ('b-a3a5cfdab59c', '', 'v458752', 'b-a3a5cfdab59c', '630f2eae8c73'),
    '01006F8002326000': ('b-a3a5cfdab59c', '', 'v2228224', 'b-a3a5cfdab59c', '6aba4fa56189'),
    '01008F6008C5E000': ('b-a3a5cfdab59c', '', 'v1', 'b-a3a5cfdab59c', '8f96464ead24'),
    '0100B0701AA78000': ('b-a3a5cfdab59c', '', 'v851968', 'b-a3a5cfdab59c', '27b06696f9dc'),
    '0100D09016C6A000': ('b-a3a5cfdab59c', 'v1', 'v1', 'b-a3a5cfdab59c', '258a7e38fc37'),
    '0400A3A01EE4C000': ('b-a432daafc3d0', 'v327680', 'v327680', 'b-a432daafc3d0', '91a561148e19'),
    '01005E6010114000': ('b-11f9fb19e60d', 'v262144', 'v262144', ARCEUS_CHAIN, '3383c2a0ed7c'),
    '010020100CF62000': ('b-a3a5cfdab59c', '', 'v1', 'b-a3a5cfdab59c', '0a9000489410'),
    '010070E022546000': ('b-a3a5cfdab59c', '', 'v262144', 'b-c6c6ac82aed1', None),
    '010023301E41C000': ('b-a3a5cfdab59c', '', 'v655360', 'b-c6c6ac82aed1', None),
}
TABLE_SUFFIXES = ('fixups.tsv', 'gates.tsv', 'obs.tsv', 'cuts.tsv')


def retained_ocarina_frame_ratio(engine, reference, work, fixups):
    """Connect the retained v131072 ratio to the host's gameplay clock."""
    sys.path[:0] = [str(REPO / 'dm/ios/tools'), str(engine / 'dm/tools')]
    from build_game_framework import host_sections
    from nso_asm import ADRP, B

    fields = dict(line[2:].split('\t', 1) for line in fixups.splitlines() if line.startswith('# ') and '\t' in line)
    site, cave = 0x6E6CC4, 0x5101800
    sections = host_sections(reference)
    text = sections.get(('__TEXT', '__dmmainimg'))
    if text is None and fields.get('FRAME_STEP_120') == '1' and ('__TEXT', '__dmmainx0') in sections:
        return reference, False
    if text is None:
        raise ValueError('Retained Ocarina is missing the expected frame-ratio text section')
    offset, length = text
    with reference.open('rb') as stream:
        stream.seek(offset + site)
        instruction, = struct.unpack('<I', stream.read(4))
        if fields.get('FRAME_STEP_120') == '1' and instruction >> 26 == 5:
            return reference, False
        if fields.get('FPS_STATE_OFF') != '0x4ea4000' or length != 0x5104000:
            raise ValueError('Retained Ocarina is missing its verified frame-step page or text layout')
        state = int(fields['FPS_STATE_OFF'], 0)
        patches = runpy.run_path(str(engine / 'dm/games' / OOT_TITLE / 'patches.py'))
        ratio = patches['frame_ratio']

        def assemble(elapsed):
            words = [ADRP(16, cave, state)]
            if elapsed:
                words.extend(patches['frame_elapsed_read'])
                words.append(ADRP(17, cave + 4 * len(words), state))
                words.extend(patches['frame_elapsed_apply'])
                words.append(B(cave + 4 * len(words), site + 4))
            words.extend(ratio[:7])
            words.append(ADRP(17, cave + 4 * len(words), state))
            words.extend(ratio[7:14])
            words.extend((B(cave + 4 * len(words), site + 4), ratio[14]))
            words.append(B(cave + 4 * len(words), site + 4))
            return struct.pack(f'<{len(words)}I', *words)

        stub = assemble(elapsed=True)
        stream.seek(offset + cave)
        existing_stub = stream.read(len(stub))
        branch = B(site, cave)
        function_start = 0x6E6BE0
        stream.seek(offset + function_start)
        function = bytearray(stream.read(0x9B4))
        div = site - function_start
        struct.pack_into('<I', function, div, ratio[14])
        if hashlib.sha256(function).hexdigest() != '085caa04d331da8f92dcbc78c0abeef974ba9d8c7667618b213aa5eafbb80474':
            raise ValueError('Retained Ocarina frame-ratio function differs from the v131072 reference')
        if instruction == branch and existing_stub == stub:
            return reference, True
        prior = assemble(elapsed=False)
        original = instruction == ratio[14] and not any(existing_stub)
        has_vsync_stub = instruction == branch and existing_stub == prior.ljust(len(stub), b'\0')
        if not original and not has_vsync_stub:
            raise ValueError('Retained Ocarina frame-ratio preimage differs from the v131072 reference')

    patched = work / 'ocarina-frame-ratio-reference'
    if subprocess.run(['/bin/cp', '-c', str(reference), str(patched)], capture_output=True).returncode:
        shutil.copyfile(reference, patched)
    with patched.open('r+b') as stream:
        stream.seek(offset + site)
        stream.write(struct.pack('<I', branch))
        stream.seek(offset + cave)
        stream.write(stub)
    return patched, True


def check_arceus_host(executable, env=None):
    # The old standalone host could export the shell ABI yet omit save sync.
    # Inspect the final linked definitions, including private (hidden) symbols.
    defined = subprocess.check_output(['xcrun', 'nm', '-Uj', str(executable)], env=env, text=True)
    missing = ARCEUS_HOST_SYMBOLS.difference(defined.splitlines())
    if missing:
        raise ValueError('Retained host lacks iCloud save support: ' + ', '.join(sorted(missing)))


def build_retained_arceus(engine, source, work, modules, minimum, name, display_version, jobs, env,
                           package_version, manifest):
    """Build the current iOS host and renderer against the verified v262144 resource set."""
    original = (manifest.get('loader') == 'FR' and manifest.get('tonton_host_abi') == 'tonton-signed-text-v1'
                and manifest.get('package_version') in ('', package_version))
    updated = (manifest.get('loader') == 'FH' and manifest.get('tonton_host_abi') == ABI
               and manifest.get('package_version') == package_version)
    if (minimum != '16.1' or package_version != 'v262144' or list(modules) != list(ARCEUS_MODULES)
            or not (original or updated) or manifest.get('image_marker') != MARKER
            or manifest.get('framework') != f'DmGame{ARCEUS_TITLE}.framework'
            or manifest.get('min_os') != minimum or manifest.get('unbound_resource_tables')
            or manifest.get('chain') != ARCEUS_CHAIN):
        raise ValueError('Arceus requires the iOS 16.1 v262144 signed cartridge with its original shader chain')
    tables = source / 'dm'
    fixups = {}
    for mod, expected in ARCEUS_MODULES.items():
        fixups[mod] = (tables / (mod + '.fixups.tsv')).read_text()
        if ('# BUILD_ID\t' + expected) not in fixups[mod].splitlines():
            raise ValueError('Unexpected Arceus build for ' + mod)
    if work.resolve().is_relative_to((engine / 'dm').resolve()):
        raise ValueError('Keep build outputs outside dm')
    return _build_framework(engine, tables, work.resolve(), ARCEUS_TITLE, modules, minimum, name,
                            display_version, jobs, env, package_version, True, ARCEUS_CHAIN,
                            (source / 'DmGame').resolve(strict=True), fixups)


def retained_profile_inputs(title, source, manifest, modules, version, minimum, env):
    old_chain, old_version, package, chain, stamp = RETAINED_PROFILES[title]
    if stamp is None and manifest.get('graphics_api') != 'gl':
        raise ValueError('Missing retained GL resource identity')
    # LINK and Z-A shipped with independent modules and a legacy host.
    loader, abi = ('FH', ABI) if title in INDEPENDENT_INPUTS else ('FR', 'tonton-signed-text-v1')
    # Our previous independent update normalizes the package prefix and
    # records the selected runtime chain. Accept that exact tuple on repeat
    # updates, with the same build and gate checks as the original input.
    refreshed = (manifest.get('loader') == 'FH' and manifest.get('tonton_host_abi') == ABI
                 and manifest.get('package_version') == package and manifest.get('chain') == chain)
    original = (manifest.get('loader') == loader and manifest.get('tonton_host_abi') == abi
                and manifest.get('package_version') == old_version and manifest.get('chain') == old_chain)
    if (minimum != '16.1' or version != package or not (original or refreshed)
            or manifest.get('min_os') != minimum or manifest.get('unbound_resource_tables')
            or manifest.get('image_marker') != MARKER or manifest.get('framework') != source.name):
        raise ValueError('Incompatible retained program or resource metadata')
    profiles = (env or os.environ).get('DM_GAMES_DIR', '').split(os.pathsep)
    paths = [Path(root) / title / 'game.tsv' for root in profiles if root]
    if len(paths) != 1 or not paths[0].is_file():
        raise ValueError('Pass one DM_GAMES_DIR containing the original game profile')
    rows = [line.split('\t') for line in paths[0].read_text().splitlines()]
    builds = [row for row in rows if row[:2] == ['build', package]]
    if (len(builds) != 1 or ['title_id', title] not in rows or ['program_id', title] not in rows
            or ['modules', ' '.join(modules)] not in rows or ['package', package] not in rows):
        raise ValueError('Retained title profile mismatch')
    ids = dict(item.split('=', 1) for item in builds[0][3:])
    if title == ZA_TITLE and (list(modules) != ['main', 'sdk'] or ids != {
            'main': 'b1f12fd919eae86ab8a978317677e64b', 'sdk': 'df7a3960c74c3a4803f826c587153252'}
            or manifest.get('display_version') != '2.0.2' or builds[0][2] != '2.0.2'):
        raise ValueError('Unsupported Z-A build')
    if title == LINK_TITLE and (list(modules) != ['main', 'sdk'] or ids != {
            'main': 'c8b28801a4f97a6bc1cf169c759a144b', 'sdk': '0bce43d102a52d02033ca5e145d4be53'}):
        raise ValueError('Unsupported EXTELLA LINK build')
    if title == ZA_TITLE:
        # These legacy IDs overlap unrelated allocation observers in today's host.
        rows = (source / 'dm/main.gates.tsv').read_text().splitlines()
        observed = [line.split() for line in rows if line.split()[1:2] == ['obs']]
        if observed != [
                ['0x628ed70', 'obs', '26', '0x1b292dc'],
                ['0x628ed9c', 'obs', '27', '0x1b296f0'],
                ['0x628edc8', 'obs', '28', '0x425c70'],
                ['0x628edf4', 'obs', '29', '0x2b7bfbc'],
                ['0x628ee20', 'obs', '30', '0x1802f50']]:
            raise ValueError('Unexpected Z-A 2.0.2 observation gates')
    if title in (VIOLET_TITLE, CRISIS_TITLE):
        expected_id, expected = {
            VIOLET_TITLE: ('709bfd66115298640155fcc4979dba15', [(26, 0x2b7a784), (27, 0x2b7a868),
                                                               (33, 0xcf11ec), (34, 0x192bd30)]),
            CRISIS_TITLE: ('4710b51eb3a3c05cbba60fe43d921d2f', [(21, 0xdb6680), (293, 0xdb6038)]),
        }[title]
        gates = (source / 'dm/main.gates.tsv').read_text().splitlines()
        observed = [(int(row[2]), int(row[3], 0)) for row in map(str.split, gates) if row[1:2] == ['obs']]
        if ids.get('main') != expected_id or observed != expected:
            raise ValueError('Unexpected retained observation gates')
    fixups = {m: (source / 'dm' / (m + '.fixups.tsv')).read_text() for m in modules}
    for m, data in fixups.items():
        if not re.fullmatch('[a-f0-9]{32}', ids.get(m, '')) or '# BUILD_ID\t' + ids[m] not in data.splitlines():
            raise ValueError('Retained module build mismatch: ' + m)
    return chain, fixups


def retained_memory_profile(title, fixups, work, env):
    """Apply the measured heap split only to the provisional Storm 4 profile."""
    if title != '010020100CF62000':
        return env
    if '# BUILD_ID\td3016fc0c0402dfb70fba6b826ea772f' not in fixups['main'].splitlines():
        raise ValueError('Unknown Storm 4 memory profile')
    source = Path(env['DM_GAMES_DIR']) / title / 'game.tsv'
    text = source.read_text()
    values = dict(row.split('\t', 1) for row in text.splitlines() if row.startswith('mem_'))
    cap = (int(values['mem_reserve'], 0) - int(values['mem_alias'], 0)
           - int(values['mem_stack'], 0) - 0x10000000)
    if cap >= 0x81e00000:
        return env
    # v1's first SetHeapSize request is 2078 MiB. Use the upstream heap
    # check rounding and leave the original module metadata untouched.
    if (cap != 0x8000000 or int(values['mem_reserve'], 0) != 0x140000000
            or int(values['mem_stack'], 0) != 0x10000000):
        raise ValueError('Unexpected Storm 4 heap layout')
    dest = work / 'profile' / title
    dest.mkdir(parents=True, exist_ok=True)
    if source.resolve() == (dest / 'game.tsv').resolve():
        raise ValueError('Keep the original profile outside the generated profile directory')
    # profile_guess.heap_signals rounds the heap up to 0x88000000.
    result, count = re.subn(r'^mem_alias\t[^\n]+', 'mem_alias\t0x98000000', text, flags=re.M)
    if count != 1:
        raise ValueError('Ambiguous Storm 4 alias size')
    (dest / 'game.tsv').write_text(result)
    return dict(env, DM_GAMES_DIR=str(dest.parent))


def retained_front_assembly(engine, tables, reference, assembly, modules, fixups, env):
    """Feed verified original sections into the regular signed-front packer."""
    from build_game_framework import host_sections, verify_reference_mod0
    sections = host_sections(reference)
    with reference.open('rb') as src:
        for module in modules:
            fields = dict(row[2:].split('\t', 1) for row in fixups[module].splitlines()
                          if row.startswith('# ') and '\t' in row)
            text_end = int(fields['TEXT_END'], 0)
            split = int(fields['PATCH_OFF'], 0) < 0
            far = sections.get(('__TEXT', '__dm' + module + 'far')) if split else None
            if far:
                # A previously rebuilt signed-front cartridge combines the
                # two read-only pieces. Validate its layout before splitting.
                front = -int(fields['PATCH_OFF'], 0)
                plen = sections.get(('__DATA_CONST', '__dm' + module + 'plen'))
                if not plen or plen[1] != 8 or far[1] != front + int(fields['IMAGE_SIZE'], 0):
                    raise ValueError('Inconsistent signed-front sections')
                src.seek(plen[0])
                size, = struct.unpack('<Q', src.read(8))
                if not 0 < size <= front or size % 16384 or front % 16384:
                    raise ValueError('Invalid signed-front length')
                text = (far[0] + front, (text_end + 16383) & ~16383)
                patch_section = (far[0], size)
            else:
                text = sections['__TEXT', '__dm' + module + ('x0' if split else 'img')]
                if split:
                    patch_section = sections['__TEXT', '__dm' + module + 'x1']
            data = sections['__DM' + module + 'W', '__img']
            verify_reference_mod0(reference, module, text, data, text_end, split)
            if split:
                if int(fields.get('BACK_LEN', '0'), 0) or text[1] + data[1] != int(fields['FILE_IMAGE_LEN'], 0):
                    raise ValueError('Unsupported retained front layout')
                parts = [text, data, patch_section]
            else:
                boundary = (text_end + 16383) & ~16383
                patch = int(fields['PATCH_OFF'], 0)
                if patch != boundary + data[1] or text[1] <= patch:
                    raise ValueError('Inconsistent embedded data boundary')
                parts = [(text[0], boundary), data, (text[0] + patch, text[1] - patch)]
            (assembly.parent / (module + '.fixups.tsv')).write_text(fixups[module])
            with (assembly.parent / (module + '.patched.bin')).open('wb') as dst:
                for start, length in parts:
                    src.seek(start)
                    payload = src.read(length)
                    if len(payload) != length:
                        raise ValueError('Truncated retained module')
                    dst.write(payload)
    tool = engine / 'dm/ios/tools/gen_embed.py'
    return shlex.split(subprocess.check_output(
        [sys.executable, str(tool), str(assembly.parent), str(assembly), *modules],
        env=dict(env, DM_IOS_SIGNED_FRONT='1'), text=True))


def ocarina_phone(engine, patched, title, modules, minimum, package_version):
    """Only the tested Metal 4 phone module uses this renderer backport."""
    if (title != OOT_TITLE or minimum != '26.0' or package_version != OOT_BUILD
            or set(modules) != OOT_MODULES.keys() or not live_metal4(engine, 'metal4')):
        return False
    header = engine / 'dm/gfx/nvn/dmsh_chain.h'
    if f'#define DMSH_CHAIN "{OOT_PHONE_CHAIN[2:]}"' not in header.read_text().splitlines():
        return False
    return all(f'# BUILD_ID\t{build}' in (patched / f'{mod}.fixups.tsv').read_text().splitlines()
               for mod, build in OOT_MODULES.items())


def apply_phone_patch(stage, name):
    patch = REPO / 'dm/ios/Engines/NxNative' / name
    git_env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
    git_env['GIT_CEILING_DIRECTORIES'] = str(stage.parent)
    cmd = ['git', 'apply', '--whitespace=error', str(patch)]
    subprocess.run(cmd, cwd=stage, env=git_env, check=True)


def stage_phone_menu(source, build_dir, title=None):
    """Use the engine's existing button, menu actions and touch hit testing."""
    with tempfile.TemporaryDirectory(prefix='phone-pad-', dir=build_dir.resolve()) as tmp:
        stage = Path(tmp)
        shutil.copyfile(source, stage / source.name)
        apply_phone_patch(stage, 'metal4-phone-menu.patch')
        if title in ('0100F43008C44000', '0400F43008C44001'):
            apply_phone_patch(stage, 'metal4-za-touch.patch')
            shutil.copyfile(REPO / 'dm/ios/Sources/DmFaceLayout.h', build_dir / 'DmFaceLayout.h')
        dest = build_dir / source.name
        if 'TonTon.GameMenu' not in (stage / source.name).read_text():
            raise ValueError('TonTon phone menu patch was not applied')
        (stage / source.name).replace(dest)
        return dest


def stage_phone_viewport(source, build_dir):
    """Stage the iPhone layout in the per-title directory, leaving the engine unchanged."""
    with tempfile.TemporaryDirectory(prefix='phone-view-', dir=build_dir.resolve()) as tmp:
        stage = Path(tmp)
        shutil.copyfile(source, stage / source.name)
        apply_phone_patch(stage, 'metal4-phone-viewport.patch')
        dest = build_dir / source.name
        (stage / source.name).replace(dest)
        return dest


def stage_ocarina_phone(engine, stage):
    # Keep relative includes intact and never patch another queue worker's tree.
    shutil.copytree(engine / 'dm', stage / 'dm', symlinks=True,
                    ignore=shutil.ignore_patterns('gen', 'build', '__pycache__', '.DS_Store'))
    apply_phone_patch(stage, 'metal4-ocarina.patch')
    if 'tt_take_gap_us' not in (stage / 'dm/ios/Sources/front_ios.m').read_text():
        raise ValueError('Ocarina renderer patch was not applied')


def build_framework(engine, patched, work, title, modules, minimum, name, display_version, jobs=2, env=None,
                    package_version='', classic_shelf=False, shader_chain=None, retained_framework=None):
    if not re.fullmatch(r'[0-9A-F]{16}', title) or not modules or len(set(modules)) != len(modules) or any(
            not re.fullmatch(r'[a-zA-Z][a-zA-Z0-9_]*', mod) for mod in modules):
        raise ValueError('Invalid title or module list')
    if minimum not in ('16.1', '17.0', '26.0'):
        raise ValueError('Expected an iOS 16.1, 17.0 or 26.0 build')
    reference = None
    if retained_framework is not None:
        retained_framework = retained_framework.resolve()
        framework = f'DmGame{title}.framework'
        outputs = (work / framework, work / ('.' + framework), work / 'objects/gen')
        if any(retained_framework.is_relative_to(path.resolve()) for path in outputs):
            raise ValueError('Choose a build work directory that preserves the retained input framework')
        manifest = json.loads((retained_framework / 'game.manifest.json').read_text())
        required = dict(schema=1, title_id=title, package_version=package_version, modules=list(modules),
                        framework_executable='DmGame', loader='FH', tonton_host_abi=ABI, nro_count=0)
        if title in RETAINED_PROFILES:
            if (patched is not None or classic_shelf or not isinstance(manifest, dict)
                    or any(manifest.get(k) != required[k] for k in
                           ('schema', 'title_id', 'modules', 'framework_executable', 'nro_count'))
                    or shader_chain not in (None, RETAINED_PROFILES[title][3])):
                raise ValueError('Expected original retained framework')
            chain, tables = retained_profile_inputs(title, retained_framework, manifest, modules,
                                                     package_version, minimum, env)
            if work.resolve().is_relative_to((engine / 'dm').resolve()):
                raise ValueError('Keep build outputs outside dm')
            prepared = retained_memory_profile(title, tables, work.resolve(), dict(env or os.environ, DM_GAMES_FIRST='1'))
            return _build_framework(engine, retained_framework / 'dm', work.resolve(), title, modules,
                                    minimum, name, display_version, jobs, prepared,
                                    package_version, True, chain, (retained_framework / 'DmGame').resolve(strict=True),
                                    tables)
        if title == ARCEUS_TITLE:
            if (patched is not None or classic_shelf or shader_chain not in (None, ARCEUS_CHAIN)
                    or not isinstance(manifest, dict)
                    or any(manifest.get(k) != required[k] for k in
                           ('schema', 'title_id', 'modules', 'framework_executable', 'nro_count'))):
                raise ValueError('Expected a matching retained Arceus cartridge')
            return build_retained_arceus(engine, retained_framework, work, modules, minimum, name, display_version,
                                          jobs, env, package_version, manifest)
        kart = title == KART_TITLE
        expected_chain = KART_CHAIN if kart else OOT_CHAIN
        if kart and manifest.get('loader') == 'FH':
            # A second update starts from the independent host. Its fixed
            # chain and module IDs must still match the v0 game exactly.
            required.update(framework=framework, min_os='16.1', image_marker=MARKER)
            if 'shader_contract_sha256' in manifest:
                required['shader_contract_sha256'] = KART_CONTRACT
        elif kart:
            required.update(loader='FR', tonton_host_abi='tonton-signed-text-v1', min_os='16.1',
                            shader_contract_sha256=KART_CONTRACT, framework=framework)
        if (patched is not None or any(manifest.get(k) != v for k, v in required.items())
                or manifest.get('chain') != expected_chain or shader_chain not in (None, expected_chain)):
            if kart:
                raise ValueError('Expected the retained Kart v0 game framework')
            raise ValueError('Expected a matching retained Ocarina independent game framework')
        reference = (retained_framework / 'DmGame').resolve(strict=True)
        patched = retained_framework / 'dm'
        shader_chain = expected_chain
    kart = title == KART_TITLE and reference is not None
    if not kart and shader_chain != OOT_CHAIN:
        if ocarina_phone(engine, patched, title, modules, minimum, package_version):
            if work.resolve().is_relative_to((engine / 'dm').resolve()):
                raise ValueError('Keep build outputs outside dm')
            work.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(prefix='oot-phone-', dir=work.resolve()) as tmp:
                stage = Path(tmp)
                stage_ocarina_phone(engine, stage)
                return _build_framework(stage, patched, work, title, modules, minimum, name, display_version,
                                        jobs, env, package_version, classic_shelf, shader_chain,
                                        phone_defaults=REPO / 'dm/games' / title / 'tonton-phone.h')
        return _build_framework(engine, patched, work, title, modules, minimum, name, display_version,
                                jobs, env, package_version, classic_shelf, shader_chain)
    if kart:
        if package_version != 'v0' or list(modules) != list(KART_MODULES) or minimum != '16.1':
            raise ValueError('Expected Kart v0 and the iPadOS 16.1 host')
    elif (title != OOT_TITLE or package_version != OOT_BUILD or set(modules) != OOT_MODULES.keys()
            or minimum == '26.0'):
        raise ValueError('The retained Ocarina chain requires v131072 and the iOS 16.1/17 independent host')
    # The 16.1 presenter has a joinable worker. The 17 display-link owner
    # has a different lifecycle and must not advertise that capability.
    if classic_shelf and minimum != '16.1':
        raise ValueError('Ocarina library return requires the iOS 16.1 presenter')
    classic_shelf = minimum == '16.1'
    fixups = {module: (patched / f'{module}.fixups.tsv').read_text() for module in modules}
    for module, build_id in (KART_MODULES if kart else OOT_MODULES).items():
        if f'# BUILD_ID\t{build_id}' not in fixups[module].splitlines():
            raise ValueError(f'{module}: unsupported retained guest build')
    component = engine / 'dm/gfx/nvn/oot16'
    if not (component / 'nvn_mtl_legacy.inc').is_file():
        raise ValueError('Build the retained Ocarina chain with the current engine checkout')
    work = work.resolve()
    if work.is_relative_to((engine / 'dm').resolve()):
        raise ValueError('Build work must be outside the engine source directory')
    work.mkdir(parents=True, exist_ok=True)
    # These units use relative includes shared with the host. Assemble a private
    # source tree so they can keep those includes and generated headers are local.
    with tempfile.TemporaryDirectory(prefix='oot16-source-', dir=work) as tmp:
        stage = Path(tmp)
        elapsed_ocarina = False
        if reference and not kart:
            reference, elapsed_ocarina = retained_ocarina_frame_ratio(engine, reference, stage, fixups['main'])
        shutil.copytree(engine / 'dm', stage / 'dm', symlinks=True,
                        ignore=shutil.ignore_patterns('gen', 'build', '__pycache__', '.DS_Store'))
        nvn = stage / 'dm/gfx/nvn'
        for source in (nvn / 'oot16').iterdir():
            if source.suffix in {'.c', '.h', '.S', '.m', '.inc'}:
                target = nvn / source.name
                target.unlink(missing_ok=True)
                shutil.copyfile(source, target)
        for source in (nvn / 'oot16/tex').iterdir():
            target = nvn.parent / 'tex' / source.name
            target.unlink()
            shutil.copyfile(source, target)
        shutil.copyfile(nvn / 'dmsh_chain.h', nvn / 'legacy/dmsh_chain.h')
        profile = stage / 'dm/games' / title / 'game.tsv'
        override_rows = profile.with_name('ios16-memory.tsv').read_text().splitlines()
        overrides = dict(row.split() for row in override_rows if row and not row.startswith('#'))
        rows = profile.read_text().splitlines(keepends=True)
        for i, row in enumerate(rows):
            key = row.split('\t', 1)[0]
            if key in overrides:
                rows[i] = f'{key}\t{overrides[key]}\n'
        profile.write_text(''.join(rows))
        shutil.rmtree(nvn / 'oot16')
        return _build_framework(stage, patched, work, title, modules, minimum, name, display_version,
                                jobs, env, package_version, classic_shelf, shader_chain, reference, fixups,
                                elapsed_ocarina)


def live_metal4(engine, renderer):
    """The linked engine, never the title ID, selects the independent shell ABI."""
    if renderer != 'metal4':
        return False
    front = engine / 'dm/ios/Sources/front_ios.m'
    if not front.is_file() or 'dm_tonton_shell_return_handler();' not in front.read_text():
        return False
    checks = {
        'dm/host/hle_lifecycle.c': ('void dm_host_teardown_for_shell(void) {',),
        'dm/gfx/nvn/nvn_mtl.m': ('void mtl_set_framegen(', 'void mtl_set_present_upscale(',
                                'tt_apply_fg();', 'void tt_frame_counts('),
        'dm/gfx/nvn/nvn_teardown.inc': ('tt_fg_request', 'tt_fx_request'),
        'dm/ios/Sources/front_ios.m': ('dm_host_teardown_for_shell();', 'tt_fg_supported()', 'tt_fx_supported()'),
    }
    for rel, markers in checks.items():
        source = engine / rel
        text = source.read_text() if source.is_file() else ''
        if not all(marker in text for marker in markers):
            raise ValueError(f'Incomplete TonTon Metal 4 engine in {rel}')
    return True


def _build_framework(engine, patched, work, title, modules, minimum, name, display_version, jobs, env,
                     package_version, classic_shelf, shader_chain, reference=None, fixups=None,
                     elapsed_ocarina=False, phone_defaults=None):
    nro = patched / 'nro.tsv'
    if nro.is_file() and any(line and not line.startswith(('#', 'refused\t')) for line in nro.read_text().splitlines()):
        raise ValueError('This version of the shared loader cannot validate additional NRO modules')
    renderer = 'metal4' if minimum == '26.0' else 'legacy'
    if classic_shelf and renderer != 'legacy':
        raise ValueError('Classic shelf lifecycle requires the legacy renderer')
    live = live_metal4(engine, renderer)
    exports = (*EXPORTS, *SHELF_EXPORTS) if classic_shelf or live else EXPORTS
    env = dict(env or os.environ, GAME=title, DM_IOS_RENDERER=renderer, DM_IOS_DEPLOYMENT_TARGET=minimum)
    ios = engine / 'dm/ios'
    host = engine / 'dm/host'
    abi = REPO / 'dm/ios/LibraryApp/Sources'
    header = engine / 'dm/gfx/nvn/dmsh_chain.h'
    classic_header = header.parent / 'legacy' / header.name
    if renderer == 'legacy' and classic_header.is_file():
        header = classic_header
    chain_match = re.search(r'^#define DMSH_CHAIN "([0-9a-f]+)"', header.read_text(), re.M)
    if not chain_match:
        raise ValueError(f'{header}: missing DMSH_CHAIN')
    chain = 'b-' + chain_match[1]
    # The shader input set is independent of the running host version.
    # Pin the compatible reader as well as the original game and inputs.
    retained_arceus = title == ARCEUS_TITLE and reference is not None and shader_chain == ARCEUS_CHAIN
    retained_profile = title in RETAINED_PROFILES and reference is not None
    if retained_arceus or retained_profile:
        if minimum != '16.1' or not classic_header.is_file() or chain != 'b-c6c6ac82aed1':
            raise ValueError('Build retained titles with the merged iOS 16.1 engine checkout')
        chain = ARCEUS_CHAIN if retained_arceus else RETAINED_PROFILES[title][3]
    retained_kart = title == KART_TITLE and reference is not None and chain == OOT_CHAIN
    if retained_kart:
        chain = KART_CHAIN
    if shader_chain is not None and shader_chain != chain:
        raise ValueError(f'Requested shader chain {shader_chain} does not match {chain}')
    build_dir = work / 'objects'
    build_dir.mkdir(parents=True, exist_ok=True)
    # gen_build derives this from the game-specific Makefile inputs. Run under
    # the classic engine lock if sharing that snapshot with another build.
    gen = build_dir / 'gen'
    if gen.exists():
        shutil.rmtree(gen)
    config = subprocess.check_output([sys.executable, str(ios / 'tools/gen_build.py'), str(host), str(gen)],
                                     env=env, text=True)
    settings = dict(line.split(' = ', 1) for line in config.splitlines() if ' = ' in line)

    def flags(key):
        return [x for x in shlex.split(settings[key]) if x != '$(inherited)']

    srcdir = ios / 'Sources'
    srcs = [(p.resolve(), p.name) for p in sorted((gen / 'src').iterdir())]
    if live:
        srcs = framework_inputs(srcs, host)
    for p in sorted(srcdir.glob('*.m')):
        if p.name != 'main.m':
            source = stage_phone_menu(p, build_dir, title) if live and p.name == 'DmGamepad.m' else p
            if live and p.name == 'front_ios.m':
                source = stage_phone_viewport(p, build_dir)
            srcs.append((source, p.name))
    srcs.append((gen / 'main/main.c', 'dm_main.c'))
    # Objective-C class registration is process-global even with RTLD_LOCAL.
    class_sources = {p for p, _ in srcs if p.suffix == '.m'}
    # Some translation units define Objective-C classes in included sources.
    # They also need a private name when two engines are resident.
    class_sources.update(p for p in srcdir.glob('*_legacy.inc'))
    gfx = host.parent / 'gfx'
    for suffix in ('*.inc', '*.h'):
        class_sources.update(p for p in gfx.rglob(suffix) if 'oot16' not in p.relative_to(gfx).parts)
    classes = {c for p in class_sources for c in
               re.findall(r'^\s*@interface\s+(\w+)\s*:', p.read_text(), re.M)}
    glue = build_dir / 'IndependentGameGlue.m'
    if live:
        # This glue already defines the image marker and requires real teardown.
        glue.write_text((abi / 'IndependentGameShellGlue.m').read_text())
    else:
        glue.write_text((abi / glue.name).read_text() +
                        '\nDM_EXPORT const unsigned char dm_game_image_marker = 1;\n')
    srcs.append((glue, glue.name))
    cc = ['xcrun', '--sdk', 'iphoneos', 'clang', '-target', f'arm64-apple-ios{minimum}']
    cpu_flags = [] if renderer == 'metal4' else ['-mcpu=apple-a10']
    common = [*cpu_flags, '-O2', '-fvisibility=hidden',
              *('-I' + d for d in flags('HEADER_SEARCH_PATHS')),
              *('-I' + str(d) for d in (srcdir, abi, host)), *flags('OTHER_CFLAGS'),
              *(f'-D{c}=TT_{title}_{c}' for c in sorted(classes)),
              f'-DDM_INDEPENDENT_GAME_TITLE="{title}"']
    if renderer == 'metal4':
        common.append('-DDM_TONTON_MODERN_GAME')
        if live:
            common.extend(['-DDM_TONTON_LIVE_METAL4=1', '-DDM_NVN_MODERN_RENDERER=1', '-mcpu=apple-a18'])
    if phone_defaults:
        shutil.copyfile(phone_defaults, build_dir / 'tonton-phone.h')
        common.append('-DDM_TONTON_PHONE_DEFAULTS=1')
    if classic_shelf:
        common.append('-DDM_CLASSIC_SHELF_LIFECYCLE=1')
    # Glue normally sees the modern header in the include path. Report the
    # exact chain selected by the renderer, including frozen classic trees.
    common.append(f'-DDM_INDEPENDENT_SHADER_CHAIN="{chain[2:]}"')

    if retained_arceus or retained_profile:
        common.append('-DDM_RETAINED_CURRENT_HOST=1')
        stamp = 'e654725b39b5' if retained_arceus else RETAINED_PROFILES[title][4]
        if stamp:
            common.append(f'-DDM_RETAINED_INPUT_STAMP="{stamp}"')
        # Additional, independently built Metal 3 images. The original signed
        # cartridge and its mandatory input stamp remain the fallback.
        rebuilt = env.get('TONTON_CLASSIC_SHADER_BUILD')
        if rebuilt:
            expected = {
                ARCEUS_TITLE: ('v262144', '5e2fef7b936c'),
                VIOLET_TITLE: ('v1', '8f96464ead24'),
                '0100E67012924000': ('v262144', 'eddb645ae72c'),
            }.get(title)
            if rebuilt != 'f949c23087c4' or not expected or expected[0] != package_version:
                raise ValueError('Unsupported classic shader build or game version')
            common += [f'-DDM_REBUILT_CHAIN="{rebuilt}"', f'-DDM_REBUILT_INPUTS="{expected[1]}"']
    if retained_profile and title == ZA_TITLE:
        common.append('-DDM_ZA_RETAINED_202_INPUTS=1')
    elif retained_arceus or (retained_profile and RETAINED_PROFILES[title][4] is not None):
        common.append('-DDM_CLASSIC_FRAMEGEN=1')
        if title == VIOLET_TITLE:
            common.append('-DDM_VIOLET_RETAINED_400=1')
        elif title == CRISIS_TITLE:
            common.append('-DDM_CRISIS_RETAINED_104=1')
    if retained_arceus:
        common.append('-DDM_ARCEUS_V262144_INPUTS=1')
    if retained_kart:
        common += ['-DDM_RETAINED_CURRENT_HOST=1', '-DDM_RETAINED_INPUT_STAMP="acf8841f2327"',
                   '-DDM_CLASSIC_FRAMEGEN=1']
    if chain == OOT_CHAIN or retained_kart:
        common += ['-DDM_OOT_LEGACY_RENDERER=1', f'-DDM_OOT_DYNAMIC_RAW_CHAIN="{chain[2:]}"']
        if elapsed_ocarina:
            common.append('-DDM_OOT_ELAPSED_GAMEPLAY=1')

    def call_logged(cmd, logfile):
        with logfile.open('w') as log:
            status = subprocess.run(cmd, env=env, stdout=log, stderr=log)
        if status.returncode:
            raise RuntimeError(f'{logfile}:\n' + '\n'.join(logfile.read_text(errors='replace').splitlines()[-24:]))

    def compile_unit(item):
        source, base = item
        obj = build_dir / (base + '.o')
        if source.suffix in ('.cpp', '.cc', '.cxx'):
            opts = ['-std=c++17', '-stdlib=libc++']
        elif source.suffix == '.mm':
            opts = ['-std=c++17', '-stdlib=libc++', '-fobjc-arc', '-fblocks']
        elif source.suffix == '.m':
            opts = ['-std=gnu11', '-fobjc-arc', '-fblocks']
        elif source.suffix == '.c':
            opts = ['-std=gnu11']
        else:
            opts = []
        if base == 'dm_main.c':
            opts += ['-Dmain=dm_main']
        call_logged(cc + common + opts + ['-c', str(source), '-o', str(obj)], build_dir / (base + '.log'))
        return obj

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        objects = list(pool.map(compile_unit, srcs))
    assembly = build_dir / 'embed.S'
    if reference is None:
        linkflags = shlex.split(subprocess.check_output(
            [sys.executable, str(ios / 'tools/gen_embed.py'), str(patched), str(assembly), *modules],
            env=env, text=True))
    else:
        sys.path.insert(0, str(REPO / 'dm/ios/tools'))
        from build_game_framework import reference_assembly
        if fixups is None:
            raise ValueError('Reference assembly requires module fixups')
        text_ends = {}
        for module, table in fixups.items():
            match = re.search(r'^# TEXT_END\s+(0x[0-9a-f]+)$', table, re.M)
            if match is None:
                raise ValueError(f'{module}: missing TEXT_END in fixups')
            text_ends[module] = int(match[1], 16)
        if retained_profile and any('# PATCH_OFF\t-' in data for data in fixups.values()):
            linkflags = retained_front_assembly(engine, patched, reference, assembly, modules, fixups, env)
        else:
            linkflags, _ = reference_assembly(reference, '', modules, assembly, text_ends)
    listing = build_dir / 'objects.LinkFileList'
    listing.write_text(''.join(f'{obj}\n' for obj in objects))
    framework = f'DmGame{title}.framework'
    executable = build_dir / 'DmGame'
    link = cc + ['-dynamiclib', '-fobjc-link-runtime', '-filelist', str(listing), str(assembly),
                 '-Wl,-dead_strip', f'-Wl,-install_name,@rpath/{framework}/DmGame',
                 *(f'-Wl,-exported_symbol,_{s}' for s in exports),
                 *linkflags, *flags('DM_FRAMEWORKS'),
                 *(['-framework', 'CloudKit'] if live and 'CloudKit' not in flags('DM_FRAMEWORKS') else []),
                 *[arg for f in ('UIKit', 'Foundation', 'AVFoundation', 'CoreMotion', 'CoreGraphics', 'CoreText',
                                 'QuartzCore', 'GameController', 'AudioToolbox', 'VideoToolbox', 'CoreMedia',
                                 'CoreVideo', 'Metal', 'MetalKit', 'MetalFX',
                                 'UserNotifications', 'Photos', 'ImageIO', 'UniformTypeIdentifiers') for arg in ('-framework', f)],
                 '-lz', '-lc++', '-o', str(executable)]
    call_logged(link, build_dir / 'link.log')
    subprocess.run([sys.executable, str(ios / 'tools/set_text_maxprot.py'), str(executable)],
                   env=env, check=True)
    exported = subprocess.check_output(['xcrun', 'nm', '-gUj', str(executable)], env=env, text=True).splitlines()
    if any('_' + symbol not in exported for symbol in exports):
        raise ValueError('Framework is missing required independent-host exports')
    if retained_arceus or retained_profile:
        check_arceus_host(executable, env)
    with executable.open('rb') as stream:
        if [version(v) for v in binary_minima(stream)] != [version(minimum)]:
            raise ValueError('Framework does not have the selected iOS deployment target')
    staged = work / ('.' + framework)
    if staged.exists():
        shutil.rmtree(staged)
    (staged / 'dm').mkdir(parents=True)
    # Large signed-front layouts contain reserved space. Keep just one
    # copy in the work directory while packaging these retained titles.
    if retained_profile:
        executable.replace(staged / 'DmGame')
    else:
        shutil.copy2(executable, staged / 'DmGame')
    for module in modules:
        for extension in TABLE_SUFFIXES:
            filename = f'{module}.{extension}'
            shutil.copyfile(patched / filename, staged / 'dm' / filename)
    (staged / 'Info.plist').write_bytes(plistlib.dumps(dict(
        CFBundleIdentifier='org.nxnative.cartridge.' + title.lower(), CFBundleName='DmGame',
        CFBundleExecutable='DmGame', CFBundlePackageType='FMWK', CFBundleVersion='1',
        CFBundleShortVersionString=display_version, MinimumOSVersion=minimum, CFBundleSupportedPlatforms=['iPhoneOS'])))
    manifest = dict(schema=1, title_id=title, name=name, display_version=display_version,
                    package_version=package_version, modules=modules,
                    framework=framework, framework_executable='DmGame', min_os=minimum, loader='FH',
                    tonton_host_abi=ABI, chain=chain, image_marker=MARKER, nro_count=0)
    if retained_profile and RETAINED_PROFILES[title][4] is None:
        # Without this field the shelf tries to find an NVN shader map in
        # the GL-only delivery, which has a source hash table instead.
        manifest['graphics_api'] = 'gl'
    (staged / 'game.manifest.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + '\n')
    final = work / framework
    if final.exists():
        shutil.rmtree(final)
    staged.rename(final)
    return final


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--engine', type=Path, required=True)
    inputs = p.add_mutually_exclusive_group(required=True)
    inputs.add_argument('--patched', type=Path)
    inputs.add_argument('--retained-framework', type=Path, help='Reuse the verified local guest image and tables')
    p.add_argument('--shader-chain', help='Select the shader ABI for rewritten module inputs')
    p.add_argument('--work', type=Path, required=True)
    p.add_argument('--title', required=True)
    p.add_argument('--modules', nargs='+', required=True)
    p.add_argument('--min-ios', required=True)
    p.add_argument('--name', required=True)
    p.add_argument('--version', required=True)
    p.add_argument('--package-version', default='')
    p.add_argument('--jobs', type=int, default=2)
    p.add_argument('--classic-shelf', action='store_true')
    a = p.parse_args()
    print(build_framework(a.engine.resolve(), a.patched and a.patched.resolve(), a.work.resolve(), a.title.upper(),
                          a.modules, a.min_ios, a.name, a.version, a.jobs, package_version=a.package_version,
                          classic_shelf=a.classic_shelf, shader_chain=a.shader_chain,
                          retained_framework=a.retained_framework and a.retained_framework.resolve()))
