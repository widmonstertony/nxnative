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

MARKER = 'dm_game_image_marker'
EXPORTS = (MARKER, *('dm_glue_' + s for s in (
    'version', 'start_game', 'present_game', 'focus_event', 'set_catalog', 'shader_chain')))
ABI = 'tonton-independent-host-v1'
SHELF_EXPORTS = ('dm_glue_shell_lifecycle', 'dm_glue_set_return')
OOT_TITLE = '0400486024DEC000'
OOT_CHAIN = 'b-70fa6008c58d'
OOT_BUILD = 'v131072'
OOT_MODULES = {
    'main': 'e0f3ccfaf50065ae4ea01eb5aeb13b1a',
    'subsdk0': 'b0110087a7b339ef74588d3bd0b4dd5d',
    'sdk': '1643a838814f9c10c696f930ed681e7f',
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
        if (patched is not None or any(manifest.get(k) != v for k, v in required.items())
                or manifest.get('chain') != OOT_CHAIN or shader_chain not in (None, OOT_CHAIN)):
            raise ValueError('Expected a matching retained Ocarina independent game framework')
        reference = (retained_framework / 'DmGame').resolve(strict=True)
        patched = retained_framework / 'dm'
        shader_chain = OOT_CHAIN
    if shader_chain != OOT_CHAIN:
        return _build_framework(engine, patched, work, title, modules, minimum, name, display_version,
                                jobs, env, package_version, classic_shelf, shader_chain)
    if (title != OOT_TITLE or package_version != OOT_BUILD or set(modules) != OOT_MODULES.keys()
            or minimum == '26.0'):
        raise ValueError('The retained Ocarina chain requires v131072 and the iOS 16.1/17 independent host')
    # The 16.1 presenter has a joinable worker. The 17 display-link owner
    # has a different lifecycle and must not advertise that capability.
    if classic_shelf and minimum != '16.1':
        raise ValueError('Ocarina library return requires the iOS 16.1 presenter')
    classic_shelf = minimum == '16.1'
    fixups = {module: (patched / f'{module}.fixups.tsv').read_text() for module in modules}
    for module, build_id in OOT_MODULES.items():
        if f'# BUILD_ID\t{build_id}' not in fixups[module].splitlines():
            raise ValueError(f'{module}: unsupported Ocarina guest build')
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
        if reference:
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


def _build_framework(engine, patched, work, title, modules, minimum, name, display_version, jobs, env,
                     package_version, classic_shelf, shader_chain, reference=None, fixups=None,
                     elapsed_ocarina=False):
    nro = patched / 'nro.tsv'
    if nro.is_file() and any(line and not line.startswith(('#', 'refused\t')) for line in nro.read_text().splitlines()):
        raise ValueError('This version of the shared loader cannot validate additional NRO modules')
    renderer = 'metal4' if minimum == '26.0' else 'legacy'
    if classic_shelf and renderer != 'legacy':
        raise ValueError('Classic shelf lifecycle requires the legacy renderer')
    exports = (*EXPORTS, *SHELF_EXPORTS) if classic_shelf else EXPORTS
    env = dict(env or os.environ, GAME=title, DM_IOS_RENDERER=renderer, DM_IOS_DEPLOYMENT_TARGET=minimum)
    ios = engine / 'dm/ios'
    host = engine / 'dm/host'
    abi = REPO / 'dm/ios/LibraryApp/Sources'
    header = engine / 'dm/gfx/nvn/dmsh_chain.h'
    classic_header = header.parent / 'legacy' / header.name
    if renderer == 'legacy' and classic_header.is_file():
        header = classic_header
    chain = 'b-' + re.search(r'^#define DMSH_CHAIN "([0-9a-f]+)"', header.read_text(), re.M)[1]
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
    srcs += [(p, p.name) for p in sorted(srcdir.glob('*.m')) if p.name != 'main.m']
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
    if classic_shelf:
        common.append('-DDM_CLASSIC_SHELF_LIFECYCLE=1')
    # Glue normally sees the modern header in the include path. Report the
    # exact chain selected by the renderer, including frozen classic trees.
    common.append(f'-DDM_INDEPENDENT_SHADER_CHAIN="{chain[2:]}"')

    if chain == OOT_CHAIN:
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
        text_ends = {}
        for module, table in fixups.items():
            match = re.search(r'^# TEXT_END\s+(0x[0-9a-f]+)$', table, re.M)
            if match is None:
                raise ValueError(f'{module}: missing TEXT_END in fixups')
            text_ends[module] = int(match[1], 16)
        linkflags, _ = reference_assembly(reference, '', modules, assembly, text_ends)
    listing = build_dir / 'objects.LinkFileList'
    listing.write_text(''.join(f'{obj}\n' for obj in objects))
    framework = f'DmGame{title}.framework'
    executable = build_dir / 'DmGame'
    link = cc + ['-dynamiclib', '-fobjc-link-runtime', '-filelist', str(listing), str(assembly),
                 '-Wl,-dead_strip', f'-Wl,-install_name,@rpath/{framework}/DmGame',
                 *(f'-Wl,-exported_symbol,_{s}' for s in exports),
                 *linkflags, *flags('DM_FRAMEWORKS'),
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
    with executable.open('rb') as stream:
        if [version(v) for v in binary_minima(stream)] != [version(minimum)]:
            raise ValueError('Framework does not have the selected iOS deployment target')
    staged = work / ('.' + framework)
    if staged.exists():
        shutil.rmtree(staged)
    (staged / 'dm').mkdir(parents=True)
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
    inputs.add_argument('--retained-framework', type=Path, help='Reuse the local Ocarina guest image and tables')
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
