"""Apply after the two embedded v1.5.2 patches, before running XcodeGen."""
import argparse
import json
from pathlib import Path
import subprocess


def install(upstream, gfx):
    here = Path(__file__).resolve().parent
    patch = here / 'gta-v1.5.2-frame-generation.patch'
    source = upstream / 'app/Source'
    metal = (gfx / 'msl/fgwarp.metal').read_text()
    files = {
        'TTFrameGeneration.m': (here / 'TTFrameGeneration.m').read_text(),
        'TTFrameSynthesis.inc': (gfx / 'nvn/oot16/nvn_fg_legacy.inc').read_text(),
        'TTFrameWarp.inc': '@' + json.dumps(metal, ensure_ascii=False) + '\n',
    }
    for name, data in files.items():
        target = source / name
        if target.is_symlink() or (target.exists() and target.read_text() != data):
            raise ValueError(f'Refusing to overwrite {target}')
    git = ['git', '-C', str(upstream), 'apply']
    if subprocess.run([*git, '--reverse', '--check', str(patch)], stderr=subprocess.DEVNULL).returncode:
        subprocess.run([*git, '--check', str(patch)], check=True)
        subprocess.run([*git, str(patch)], check=True)
    for name, data in files.items():
        if not (source / name).exists():
            with (source / name).open('x') as out:
                out.write(data)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('upstream', type=Path)
    parser.add_argument('--gfx', type=Path, default=Path(__file__).resolve().parents[3] / 'gfx')
    args = parser.parse_args()
    install(args.upstream.resolve(), args.gfx.resolve())
