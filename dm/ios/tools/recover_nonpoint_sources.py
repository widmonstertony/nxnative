#!/usr/bin/env python3
"""Recover missing non-point sources from verified exports without replacing any libraries.

Pass b-<chain>.img (or its unpacked directory), a new output directory,
and one or more b-<chain>/nonpoint-v1 directories. Only a byte-identical
base library for the same game/profile can reuse a compiler input.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import romfs
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'gfx/tools'))
import dmsh_wide


def digest(data):
    return hashlib.sha256(data).hexdigest()


def rebuild_wide(source, library, key, tmp):
    """Replay the wide-load pass only when its result reproduces the binary."""
    rewritten = dmsh_wide.wide_loads(source.decode()).encode()
    if rewritten == source:
        return None
    with tempfile.TemporaryDirectory(dir=tmp) as work:
        path = Path(work) / (key + '.metal')
        path.write_bytes(rewritten)
        air, lib = path.with_suffix('.air'), path.with_suffix('.metallib')
        sdk = ['xcrun', '-sdk', 'iphoneos']
        subprocess.run(sdk + ['metal', '-c', '-mios-version-min=16.1', '-fmetal-math-mode=relaxed',
                              '-fpreserve-invariance', '-fmodules-cache-path=' + str(tmp / 'modules'),
                              '-Wno-unused-variable', '-Wno-unused-function', path, '-o', air], check=True)
        subprocess.run(sdk + ['metallib', air, '-o', lib], check=True)
        return rewritten if lib.read_bytes() == library else None


def recover(base, output, archives, wide=False):
    match = re.fullmatch(r'b-([a-f0-9]{12})(?:\.img)?', base.name)
    if not match or output.exists():
        raise ValueError('Expected a versioned base and an unused output path')
    chain = match[1]
    target = romfs.Path(base)
    inputs = (target / 'inputs.tsv').read_bytes()
    if not (re.search(rb'^game\t[0-9a-fA-F]{16}$', inputs, re.M)
            and re.search(rb'^inputs\t[0-9a-f]{12}$', inputs, re.M)):
        raise ValueError('Incomplete input identity')
    records = {}
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp, romfs.reuse_descriptors([base]):
        with tempfile.TemporaryDirectory(dir=tmp) as scratch:
            work = Path(scratch)
            for archive in archives:
                collect(target, inputs, archive, chain, records, Path(tmp), wide, work)
        if not records:
            raise ValueError('No matching libraries')
        out = dict(schema=1, chain=chain, shaders=records)
        (Path(tmp) / 'manifest.json').write_text(json.dumps(out, separators=(',', ':')) + '\n')
        Path(tmp).rename(output)
    return len(records)


def collect(target, inputs, archive, chain, records, output, wide, work):
    manifest = json.loads((archive / 'manifest.json').read_bytes())
    origin = manifest['chain']
    if (manifest['schema'] != 1 or archive.parent.name != 'b-' + origin
            or (archive.parent / 'inputs.tsv').read_bytes() != inputs):
        raise ValueError(f'Unrelated source archive: {archive}')
    for key, row in manifest['shaders'].items():
        if not re.fullmatch('[a-f0-9]{16}_b', key):
            raise ValueError(f'Invalid shader key: {key}')
        lib = target / (key + '.metallib')
        if not lib.is_file():
            continue
        binary = lib.read_bytes()
        rebuild = digest(binary) != row['library_sha256']
        if rebuild and not wide:
            continue
        meta = json.loads((target / (key + '.json')).read_bytes())
        if (meta['chain'], meta['key'], meta['stage']) != (chain, key, 'vs'):
            raise ValueError(f'Unexpected reflection: {key}')
        src = (archive / (key + '.metal')).read_bytes()
        if digest(src) != row['source_sha256'] or b'[[point_size]]' not in src:
            raise ValueError(f'Invalid archived source: {key}')
        if rebuild:
            src = rebuild_wide(src, binary, key, work)
            if src is None:
                continue
        if key in records and records[key]['source_sha256'] != digest(src):
            raise ValueError(f'Conflicting source: {key}')
        records[key] = dict(source_sha256=digest(src), library_sha256=digest(binary),
                            source_chain=origin)
        if rebuild:
            records[key].update(transform='wide_loads', original_source_sha256=row['source_sha256'])
        (output / (key + '.metal')).write_bytes(src)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('archives', nargs='+', type=Path)
    parser.add_argument('--wide', action='store_true', help='try rebuilding split storage reads with Xcode')
    print('Verified non-point sources:', recover(**vars(parser.parse_args())))
