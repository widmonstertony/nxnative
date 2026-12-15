#!/usr/bin/env python3
"""Stage an unsigned 60 Hz Animal Crossing module and its four matching data files.

Only the verified split RX/RW layout of the existing iOS 16.1 FR module is
supported. The patch comes from a separate tmouh/acnh-60fps bf461498 checkout
(CC BY-NC 4.0). Keep this game-derived output local and outside source control.
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import prepare_acnh_60 as ac
sys.path.insert(0, str(ac.TOOLS.parent / 'ios/tools'))
from build_game_framework import host_sections, verify_reference_mod0


def apply_records(image, text, writable, boundary, original, segments, patch):
    edits = []
    for offset, data in ac.records(patch, b'IPS32', b'EEOF'):
        offset -= 0x100
        end = offset + len(data)
        if (not data or offset % 4 or len(data) % 4 or
                not any(start <= offset < end <= start + size for start, size in segments)):
            raise ValueError('Out-of-segment or unaligned SpeedFix record')
        if end <= boundary:
            pos = text[0] + offset
        elif boundary <= offset and end <= boundary + writable[1]:
            pos = writable[0] + offset - boundary
        else:
            raise ValueError('SpeedFix record crosses the guest section boundary')
        if image[pos:pos + len(data)] != original[offset:end]:
            raise ValueError(f'SpeedFix conflicts with a retained rewrite at {offset:#x}')
        edits.append((pos, data))
    for pos, data in edits:
        image[pos:pos + len(data)] = data
    if not edits or any(image[p:p + len(v)] != v for p, v in edits):
        raise ValueError('Empty or conflicting SpeedFix patch')
    return len(edits)


def stage(framework, original, fixups, pack, speedfix, output):
    if output.exists():
        raise FileExistsError(output)
    manifest = json.loads((framework / 'game.manifest.json').read_bytes())
    if (manifest['title_id'], manifest['loader'], manifest['tonton_host_abi']) != (
            ac.GAME, 'FR', 'tonton-signed-text-v1'):
        raise ValueError('Not a retained Animal Crossing module')
    source = framework / 'DmGame'
    module = ac.nso.load(original.read_bytes(), str(original))
    patch = ac.speedfix_patch(module, speedfix)
    overlay = ac.timing_overlay(pack, speedfix)
    fields = dict(line[2:].split('\t', 1) for line in fixups.read_text().splitlines()
                  if line.startswith('# ') and '\t' in line)
    if module.build_id[:16].hex() != fields['BUILD_ID'].lower():
        raise ValueError('Different main build')
    sections = host_sections(source)
    text, rw = sections['__TEXT', '__dmmainimg'], sections['__DMmainW', '__img']
    end = int(fields['TEXT_END'], 0)
    boundary = (end + 16383) & ~16383
    if end != sum(module.segments[0]) or boundary + rw[1] != int(fields['PATCH_OFF'], 0) or text[1] <= boundary + rw[1]:
        raise ValueError('Inconsistent retained section layout')
    verify_reference_mod0(source, 'main', text, rw, end, False)
    image = bytearray(source.read_bytes())
    proof = manifest['reference_code_sections']
    if not {('__TEXT', '__dmmainimg'), ('__DMmainW', '__img')} <= {(r['segment'], r['section']) for r in proof}:
        raise ValueError('Missing main section proof')
    for row in proof:
        start, length = sections[row['segment'], row['section']]
        if length != row['bytes'] or sha256(image[start:start + length]).hexdigest() != row['sha256']:
            raise ValueError('Retained section hash mismatch')
    count = apply_records(image, text, rw, boundary, module.image, module.segments, patch)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        dest = Path(tmp) / framework.name
        shutil.copytree(framework, dest, ignore=shutil.ignore_patterns('_CodeSignature'))
        exe = dest / 'DmGame'
        exe.write_bytes(image)
        subprocess.run(['codesign', '--remove-signature', exe], check=True)
        if host_sections(exe) != sections:
            raise ValueError('Section layout changed while staging')
        with exe.open('rb') as f:
            for row in proof:
                start, length = sections[row['segment'], row['section']]
                f.seek(start)
                if f.read(length) != image[start:start + length]:
                    raise ValueError('Staging changed the embedded image')
                row['sha256'] = sha256(image[start:start + length]).hexdigest()
        manifest.pop('wrapper_rebuild_proof', None)
        manifest['corrected_image_proof'] = 'Retained sections checked before SpeedFix and rehashed after staging'
        manifest['speedfix'] = dict(source='https://github.com/tmouh/acnh-60fps/tree/bf461498',
                                    license='CC BY-NC 4.0', records=count, overlay_sha256={
                                        n: sha256(v).hexdigest() for n, v in overlay.items()})
        (dest / 'game.manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
        for name, data in overlay.items():
            path = Path(tmp) / 'romfs-overlay' / name
            path.parent.mkdir(exist_ok=True, parents=True)
            path.write_bytes(data)
        env = dict(ac.PACING, DM_FRAME_LIMIT='game', DM_DISPLAY_HZ=60)
        (Path(tmp) / 'pacing.env').write_text(''.join(f'{k}={v}\n' for k, v in env.items()))
        Path(tmp).rename(output)
    return count


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('framework', 'original', 'fixups', 'pack', 'speedfix', 'output'):
        parser.add_argument(name, type=Path)
    print('Verified SpeedFix records:', stage(**vars(parser.parse_args())))
