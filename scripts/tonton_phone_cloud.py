"""Attach the original private CloudKit transport to a staged TonTon phone shell.

The generated Gamebox scene lives alongside the project, outside nxnative.
Run this on a staging copy before generating the Xcode project. No device,
CloudKit account, signing key or player files are used.
"""

import argparse
import json
import plistlib
import shutil
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
CONTAINER = 'iCloud.com.tonytan.tonton.saves'
TARGET = 'com.tonytan.nxgamelibrary.paid'
SOURCES = ('TonTonNativeCloud.m', 'save_sync.c', 'save_cloudkit.m')


def framework_inputs(srcs, host):
    """Use exactly one sender and one transport on pre-CloudKit Metal 4 engines."""
    if 'dm_save_sync_stop();' not in (host / 'hle_lifecycle.c').read_text():
        return srcs
    sync = 'host__save_sync.c'
    adapter = 'host__save_cloudkit.m'
    if sum(name == sync for _, name in srcs) != 1:
        raise ValueError('Expected one save_sync translation unit in the embedded engine')
    session = REPO / 'dm/ios/LibraryApp/PhoneCloud/TonTonSessionSync.c'
    return [(session if name == sync else path, name) for path, name in srcs if name != adapter] + [
        (REPO / 'dm/host/save_cloudkit.m', adapter)
    ]


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'Unknown phone scene layout at {old!r}')
    return text.replace(old, new)


def scene_with_cloud(text):
    header = '#import "TonTonNativeCloud.h"'
    gta = 'TonTonGTAEmbeddedEntry' in text
    if header in text:
        if not all(
            token in text
            for token in (
                'TTNativeCloudBackground();',
                'setenv("DM_SAVE_SYNC","cloudkit",1);',
                'setenv("DM_SAVE_SYNC_CHOICE","ask",1);',
            )
        ) or (gta and 'TTNativeCloudBegin(@"gta5"' not in text):
            raise ValueError('Incomplete TonTon cloud scene')
        return text
    text = header + '\n' + text
    text = once(
        text,
        '    TonTonApplyGlobalSettings(title);',
        """    TonTonApplyGlobalSettings(title);
    if ([NSBundle.mainBundle objectForInfoDictionaryKey:@"DMCloudSaveContainer"]) {
        setenv("DM_SAVE_SYNC_CHOICE","ask",1);
        setenv("DM_SAVE_SYNC","cloudkit",1);
    }""",
    )
    text = once(
        text, 'if(active.focus)active.focus(1);', 'TTNativeCloudBackground(); if(active.focus)active.focus(1);'
    )
    if gta:
        start = '                UIViewController *game=((UIViewController'
        text = once(
            text,
            start,
            """                NSString *user=[slot stringByAppendingPathComponent:@"UserData"];
                NSString *suffix=@"userdata/Documents/Rockstar Games/GTA V/Default";
                NSString *engine=[user stringByAppendingPathComponent:@"EngineFiles"];
                NSString *path=[engine stringByAppendingPathComponent:suffix];
                NSString *other=[user stringByAppendingPathComponent:suffix];
                if(![NSFileManager.defaultManager fileExistsAtPath:path] && [NSFileManager.defaultManager fileExistsAtPath:other])path=other;
                if(![NSFileManager.defaultManager fileExistsAtPath:path] &&
                   [engine.stringByResolvingSymlinksInPath isEqual:engine.stringByStandardizingPath])
                    [NSFileManager.defaultManager createDirectoryAtPath:path withIntermediateDirectories:YES attributes:nil error:nil];
                shelf.view.userInteractionEnabled=NO;
                TTNativeCloudBegin(@"gta5",path,^{
                shelf.view.userInteractionEnabled=YES;
"""
            + start,
        )
        text = once(
            text,
            'slot,mode,@{},^{owner.window.rootViewController=shelf;}',
            'slot,mode,@{},^{TTNativeCloudEnd();owner.window.rootViewController=shelf;}',
        )
        failure = '[owner notice:@"无法打开 GTA，请核对现有游戏资源。"];'
        text = once(text, 'else ' + failure, 'else {TTNativeCloudEnd(); ' + failure + '}\n                });')
    return text


def prepare(project):
    root = project.parent
    spec = json.loads(project.read_text())
    target = spec['targets']['NXGameLibrary']
    settings = target['settings']['base']
    ent_path = root / 'Gamebox/Gamebox.entitlements'
    ent = plistlib.loads(ent_path.read_bytes())
    info = plistlib.loads((root / 'Gamebox/Info.plist').read_bytes())
    environment = 'com.apple.developer.icloud-container-environment'
    if (
        settings.get('PRODUCT_BUNDLE_IDENTIFIER') != TARGET
        or settings.get('CODE_SIGN_ENTITLEMENTS') != 'Gamebox/Gamebox.entitlements'
        or info.get('DMCloudSaveContainer') != CONTAINER
        or ent.get('com.apple.developer.icloud-container-identifiers') != [CONTAINER]
        or 'CloudKit' not in ent.get('com.apple.developer.icloud-services', [])
        or ent.get(environment, 'Development') != 'Development'
    ):
        raise ValueError('Expected the original Development container and paid TonTon app')
    ent[environment] = 'Development'
    scene = root / 'Gamebox/LibraryScene.m'
    updated = scene_with_cloud(scene.read_text())
    ra = Path('engine/dm/ios/Engines/TonTonRedAlert.m')
    if str(ra) not in target['sources'] or 'Gamebox/LibraryScene.m' not in target['sources']:
        raise ValueError('Missing the native launch adapters')
    for key, flag in [
        ('OTHER_LDFLAGS', '-framework CloudKit'),
        ('GCC_PREPROCESSOR_DEFINITIONS', 'DM_TONTON_PHONE_CLOUD=1'),
    ]:
        if flag not in settings[key]:
            settings[key] += ' ' + flag
    headers = '$(SRCROOT)/Gamebox/Cloud'
    if headers not in settings['HEADER_SEARCH_PATHS']:
        settings['HEADER_SEARCH_PATHS'].insert(0, headers)
    dest = root / 'Gamebox/Cloud'
    dest.mkdir(exist_ok=True)
    for name in (*SOURCES, 'TonTonNativeCloud.h', 'save_sync.h'):
        folder = 'dm/ios/LibraryApp/PhoneCloud' if name.startswith('TonTon') else 'dm/host'
        shutil.copyfile(REPO / folder / name, dest / name)
        relative = str((dest / name).relative_to(root))
        if name in SOURCES and relative not in target['sources']:
            target['sources'].append(relative)
    shutil.copyfile(REPO / 'dm/ios/Engines/TonTonRedAlert.m', root / ra)
    scene.write_text(updated)
    ent_path.write_bytes(plistlib.dumps(ent))
    project.write_text(json.dumps(spec, ensure_ascii=False, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('project', type=Path, help='staging project.json or project-live.json')
    prepare(parser.parse_args().project)
