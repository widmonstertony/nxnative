"""Index the embedded, signed native engines and locally provided Red Alert covers."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess


def finish(app, artwork):
    engines = {}
    for edition, name in [('ra2', 'RedAlertBase'), ('yr', 'RedAlertYR')]:
        framework = app / 'Frameworks' / (name + '.framework')
        subprocess.run(['codesign', '--verify', '--strict', framework], check=True)
        binary = framework / name
        engines[edition] = dict(bytes=binary.stat().st_size,
                                sha256=hashlib.sha256(binary.read_bytes()).hexdigest())
    for title in ('redalert2', 'yurisrevenge'):
        source = artwork / (title + '.jpg')
        if not source.is_file() or not source.stat().st_size:
            raise ValueError('Missing cover for ' + title)
        folder = app / 'GameResources' / title / 'Resources'
        folder.mkdir(exist_ok=True, parents=True)
        shutil.copyfile(source, folder / 'icon.jpg')
    (app / 'NativeEngines.json').write_text(json.dumps(engines, sort_keys=True) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('artwork', type=Path)
    finish(**vars(parser.parse_args()))
