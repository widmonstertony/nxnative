#!/usr/bin/env python3
"""Stage a reduced TonTon phone project, then deliver one signed build's MSL image separately."""
import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import tempfile
import time

import tonton_phone_cloud

SOURCES = Path(__file__).resolve().parents[1] / 'dm/ios/LibraryApp/Sources'
BUNDLE = 'com.tonytan.nxgamelibrary.paid'
SPEC = 'split-msl.json'


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def info(app):
    pl = plistlib.loads((app / 'Info.plist').read_bytes())
    require(pl['CFBundleIdentifier'] == BUNDLE and pl['CFBundleExecutable'] == 'NXGameLibrary',
            'Expected the TonTon phone library')
    return pl


def descriptor(full, title):
    require(re.fullmatch('[0-9a-f]{16}', title), 'Invalid title ID')
    root = full / 'PhoneGraphics' / title
    manifest = json.loads((root / 'engine.json').read_text())
    framework = full / 'Frameworks' / f'DmGame{title.upper()}.framework'
    require(manifest == json.loads((framework / 'game.manifest.json').read_text())
            and manifest['title_id'] == title.upper(), 'Engine identity mismatch')
    chain = manifest['chain']
    require(re.fullmatch('b-[0-9a-f]{12}', chain), 'Invalid chain')
    image = root / 'msl' / (chain + '.img')
    require(image.is_file() and image.resolve() == image and image.stat().st_size > 0
            and list(image.parent.iterdir()) == [image] and not (root / SPEC).exists(),
            'Expected exactly one packed image in the full app')
    seal = plistlib.loads((full / '_CodeSignature/CodeResources').read_bytes())['files2']
    digest = seal[str(image.relative_to(full))]['hash2']
    return image, dict(schema=1, title_id=title.upper(), chain=chain, bytes=image.stat().st_size,
                       sha256=digest.hex())


def adapt_host(out):
    # Older generated Air projects have their own readiness checks for GL and
    # embedded engines. Retain them and dispatch only titles with a descriptor.
    sources = out / 'engine/dm/ios/LibraryApp/Sources'
    shutil.copyfile(SOURCES / 'TonTonSplitGraphics.h', sources / 'TonTonSplitGraphics.h')
    header = sources / 'LibraryAvailability.h'
    text = header.read_text()
    if 'TonTonSplitReadiness(' not in text:
        entry = 'static NSDictionary *TonTonGameReadiness('
        marker = '        NSString *local = [[gamesRoot stringByAppendingPathComponent:title] stringByAppendingPathComponent:@"Resources"];'
        require(text.count(entry) == text.count(marker) == 1, 'Unknown phone readiness layout')
        text = text.replace(entry, '#import "TonTonSplitGraphics.h"\n' + entry)
        header.write_text(text.replace(marker, marker + """
        NSString *phone = [[NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"PhoneGraphics"]
                           stringByAppendingPathComponent:title];
        NSDictionary *split = TonTonSplitReadiness(title, chain, local, phone);
        if (split) return split;"""))
    scene = out / 'Gamebox/LibraryScene.m'
    text = scene.read_text()
    old = '@"DM_MSL_DIR":[res stringByAppendingPathComponent:@"msl"]'
    new = '@"DM_MSL_DIR":[(check[@"mslRoot"] ?: res) stringByAppendingPathComponent:@"msl"]'
    require(text.count(old) + text.count(new) == 1 and 'check[@"retail"]' in text,
            'Expected the independent PhoneGraphics scene')
    scene.write_text(text.replace(old, new))


def prepare(host, full, title, out, version):
    require(re.fullmatch(r'[0-9]+([.][0-9]+){0,2}', version)
            and version != info(full)['CFBundleVersion'], 'Use a new numeric bundle version')
    image, spec = descriptor(full, title)
    require(not out.is_relative_to(host) and not out.is_relative_to(full), 'Use a separate output directory')
    out.mkdir()
    def clone(src, dst):
        subprocess.run(['cp', '-Rc', src, dst], check=True)
    for item in ('engine', 'Gamebox', 'ra2', 'project-live.json'):
        clone(host / item, out / item)
    project = json.loads((out / 'project-live.json').read_text())
    deps = project['targets']['NXGameLibrary']['dependencies']
    for entry in deps:
        path = Path(entry['framework'])
        require(path.parent in (Path('FullScreenFrameworks'), Path('ra2')), 'Unexpected framework group')
        if path.parent == Path('FullScreenFrameworks'):
            (out / path.parent).mkdir(exist_ok=True)
            clone(full / 'Frameworks' / path.name, out / path)
    dst = out / 'PhoneGraphics'
    dst.mkdir()
    for folder in (full / 'PhoneGraphics').iterdir():
        if folder.name != title:
            clone(folder, dst / folder.name)
            continue
        slot = dst / title
        slot.mkdir()
        for item in folder.iterdir():
            if item != image.parent:
                clone(item, slot / item.name)
        (slot / SPEC).write_text(json.dumps(spec, sort_keys=True) + '\n')
    adapt_host(out)
    path = out / 'Gamebox/Info.plist'
    pl = plistlib.loads(path.read_bytes())
    if pl.get('DMCloudSaveContainer'):
        tonton_phone_cloud.prepare(out / 'project-live.json')
    pl['CFBundleVersion'] = version
    path.write_bytes(plistlib.dumps(pl))
    print('Staged', out, 'separate image bytes', spec['bytes'])


def verify(full, split, title):
    image, spec = descriptor(full, title)
    package = info(split)
    require(package['CFBundleVersion'] != info(full)['CFBundleVersion'], 'Split build needs its own version')
    for app in (full, split):
        subprocess.run(['codesign', '--verify', '--strict', app], check=True)
    def entitlements(app):
        return plistlib.loads(subprocess.check_output(['codesign', '-d', '--entitlements', ':-', app]))
    require(entitlements(full) == entitlements(split), 'Application entitlements changed')
    def seal(app):
        return plistlib.loads((app / '_CodeSignature/CodeResources').read_bytes())['files2']
    before, after = seal(full), seal(split)
    relative = str(image.relative_to(full))
    marker = f'PhoneGraphics/{title}/{SPEC}'
    require(before.keys() - after.keys() == {relative} and after.keys() - before.keys() == {marker},
            'Unexpected resource additions or omissions')
    require(json.loads((split / marker).read_text()) == spec, 'Descriptor mismatch')
    for name in before.keys() & after.keys():
        if before[name] == after[name]:
            continue
        parts = name.split('/')
        if name == 'NativeEngines.json':
            index = json.loads((split / name).read_text())
            for key, fw in [('ra2', 'RedAlertBase'), ('yr', 'RedAlertYR')]:
                binary = split / 'Frameworks' / (fw + '.framework') / fw
                require(index[key] == dict(bytes=binary.stat().st_size, sha256=sha256(binary)),
                        'Embedded engine manifest mismatch')
            continue
        require(len(parts) == 3 and parts[0] == 'Frameworks' and parts[1].endswith('.framework')
                and parts[2] == plistlib.loads((full / 'Frameworks' / parts[1] / 'Info.plist').read_bytes())['CFBundleExecutable'],
                f'Unexpected resource change: {name}')
        def cdhash(app, name=name):
            report = subprocess.check_output(['codesign', '-dvvv', app / name], stderr=subprocess.STDOUT, text=True)
            return next(line for line in report.splitlines() if line.startswith('CDHash='))
        require(cdhash(full) == cdhash(split), f'Engine changed: {name}')
    require(sha256(image) == spec['sha256'], 'Source image does not match the signed original')
    return image, package['CFBundleVersion']


def sha256(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


class Device:
    def __init__(self, identifier):
        self.identifier = identifier

    def __call__(self, command, *args, timeout=60):
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp) / 'result.json'
            cmd = ['xcrun', 'devicectl', 'device', *command.split(), '--device', self.identifier,
                   '--quiet', '--timeout', str(timeout), '--json-output', output, *args]
            subprocess.run(cmd, check=True, timeout=timeout + 30)
            result = json.loads(output.read_text())['result']
            if command != 'install app':
                require(result['deviceIdentifier'].lower() == self.identifier.lower(), 'Unexpected device')
            return result


def deliver(device, split, image, title, previous, target, wait):
    """Re-query installation and transfer state after every operation, including timeouts."""
    require(previous != target, 'Old and new versions must differ')
    require(re.fullmatch('[0-9a-f]{16}', title) and re.fullmatch(r'b-[0-9a-f]{12}\.img', image.name),
            'Invalid graphics path')
    folder = f'Documents/Games/{title}/Resources/msl'
    domain = ['--domain-type', 'appDataContainer', '--domain-identifier', BUNDLE]
    expected = image.stat().st_size
    deadline = time.monotonic() + wait
    installed = False
    attempts = 0
    while True:
        try:
            apps = device('info apps', '--bundle-id', BUNDLE)['apps']
            require(len(apps) == 1 and apps[0]['bundleIdentifier'] == BUNDLE and apps[0]['builtByDeveloper'],
                    'Expected an existing development install')
            current = apps[0]['bundleVersion']
            require(current == target or (current == previous and not installed), 'Unexpected installed version')
            installed = current == target
            entries = device('info files', *domain, '--subdirectory', folder, '--no-recurse')['files']
            found = [x for x in entries if x['relativePath'] == image.name]
            require(len(found) <= 1, 'Ambiguous image')
            if found:
                row = found[0]
                require(installed and not row['resources']['isSymbolicLink'] and not row['resources']['isDirectory'],
                        'Refusing to replace an existing library or link')
                size = row['metadata']['size']
                require(0 <= size <= expected, 'Unexpected image size')
                if size == expected:
                    print('Verified app version and image size:', current, size, flush=True)
                    return
            if not device('info processes', '--search', 'NXGameLibrary')['runningProcesses']:
                require(attempts < 6, 'Repeated interruptions. Check the connection and storage.')
                attempts += 1
                if installed:
                    print('Transferring', image.name, expected, 'bytes', flush=True)
                    device('copy to', *domain, '--source', str(image), '--destination', folder + '/' + image.name,
                           '--remove-existing-content', 'false', timeout=14400)
                else:
                    print('Installing in place:', target, flush=True)
                    device('install app', str(split), timeout=14400)
                continue
            print('Waiting for the library to close', flush=True)
        except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
            print('Device operation interrupted, checking again:', exc, flush=True)
        if time.monotonic() >= deadline:
            raise TimeoutError('Rerun install to continue after reconnecting or unlocking the phone')
        time.sleep(30)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    stage = commands.add_parser('prepare')
    install = commands.add_parser('install')
    for cmd in (stage, install):
        cmd.add_argument('--full', type=Path, required=True, help='Full signed PhoneGraphics .app')
        cmd.add_argument('--title', required=True)
    stage.add_argument('--host', type=Path, required=True, help='Generated full-screen phone project')
    stage.add_argument('--out', type=Path, required=True)
    stage.add_argument('--version', required=True)
    install.add_argument('--split', type=Path, required=True)
    install.add_argument('--device', required=True, help='CoreDevice identifier from devicectl list devices')
    install.add_argument('--previous', required=True, help='Installed CFBundleVersion before this update')
    install.add_argument('--wait', type=int, default=0, help='Seconds to wait for reconnection or app exit')
    args = parser.parse_args()
    title = args.title.lower()
    full = args.full.resolve()
    if args.command == 'prepare':
        prepare(args.host.resolve(), full, title, args.out.resolve(), args.version)
    else:
        require(re.fullmatch('[0-9a-fA-F]{8}(-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}', args.device),
                'Use the CoreDevice UUID, not a display name')
        image, target = verify(full, args.split, title)
        deliver(Device(args.device), args.split, image, title, args.previous, target, args.wait)


if __name__ == '__main__':
    main()
