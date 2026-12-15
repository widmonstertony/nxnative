#!/usr/bin/env python3
"""Stage the unsigned 1.4.3 FR module with the M2 scene controller."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / 'dm/ios/tools'
sys.path.insert(0, str(TOOLS))
from build_game_framework import reference_assembly, host_sections

TITLE = '0100F2C0115B6000'
MAIN = '945cb459f5cbe49432e1ac1a707e8473f8527f64429db9ae37af20c99d545ad3'
EFFECTIVE = 'e42b2e6d8ba900ed3e18419b145ceab1ced33a569a75c5c863a2d52c7765f2ae'


def stage(source, output):
    manifest = json.loads((source / 'game.manifest.json').read_text())
    modules = ['main', 'subsdk0', 'sdk']
    name = f'DmGame{TITLE}.framework'
    expected = dict(title_id=TITLE, framework=name, modules=modules, min_os='16.1',
                    loader='FR', chain='b-a3a5cfdab59c', tonton_host_abi='tonton-signed-text-v1')
    if any(manifest.get(k) != v for k, v in expected.items()):
        raise ValueError('Expected the retained 16.1 FR module')
    if output.exists():
        raise FileExistsError(output)
    fields = {}
    for module in modules:
        metadata = source / 'dm' / (module + '.fixups.tsv')
        fields[module] = dict(line[2:].split('\t', 1) for line in metadata.read_text().splitlines()
                              if line.startswith('# ') and '\t' in line)
    main = fields['main']
    if (main['BUILD_ID'] != '277178b7dba1b6d4949a84778d4abc58' or
            main['RENDER_SCALE'] != '1' or int(main['FPS_STATE_OFF'], 0) != 0x3ae4000 or
            int(main['PATCH_OFF'], 0) != 0x3af0000):
        raise ValueError('Unexpected frame-step ABI')
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        work = Path(tmp)
        asm = work / 'embed.S'
        flags, proof = reference_assembly((source / 'DmGame').resolve(), '', modules, asm,
                                         {k: int(v['TEXT_END'], 0) for k, v in fields.items()})
        if proof != manifest['reference_code_sections'] or proof[0]['sha256'] != MAIN:
            raise ValueError('Retained section identity changed')
        dest = work / name
        dest.mkdir()
        shutil.copytree(source / 'dm', dest / 'dm')
        shutil.copyfile(source / 'Info.plist', dest / 'Info.plist')
        exe = dest / 'DmGame'
        literal = ''.join('\\x%02x' % b for b in bytes.fromhex(EFFECTIVE))
        subprocess.run(['xcrun', '--sdk', 'iphoneos', 'clang', '-target', 'arm64-apple-ios16.1',
                        '-dynamiclib', '-fobjc-arc', '-fblocks', '-O2', '-fvisibility=hidden',
                        '-Wall', '-Werror', '-framework', 'Foundation', '-framework', 'Metal',
                        '-Wl,-install_name,@rpath/' + name + '/DmGame', *flags,
                        '-DTT_SCENE_OFFSET=' + str(int(main['FPS_STATE_OFF'], 0)),
                        '-DTT_JUMP_DIGEST="' + literal + '"',
                        ROOT / 'dm/ios/LibraryApp/Retained/RetainedScenePacing.m', asm,
                        '-o', exe], check=True)
        subprocess.run([sys.executable, TOOLS / 'set_text_maxprot.py', exe], check=True)
        sections = host_sections(exe)
        with exe.open('rb') as f:
            for row in proof:
                start, size = sections[row['segment'], row['section']]
                f.seek(start)
                if size != row['bytes'] or sha256(f.read(size)).hexdigest() != row['sha256']:
                    raise ValueError('Guest section changed')
        manifest['wrapper_rebuild_proof'] = dict(guest_sections_byte_identical=True,
            source_executable_sha256=sha256((source / 'DmGame').read_bytes()).hexdigest(),
            target='arm64-apple-ios16.1', scene_pacing='DM_TOTK_M2')
        (dest / 'game.manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
        dest.rename(output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    stage(args.source, args.output)
