"""Offline tests for the staged phone shell and its embedded game engines."""

import json
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
TESTS = ROOT / 'dm/ios/tests'
HOST = ROOT / 'dm/host'
LIB = ROOT / 'dm/ios/LibraryApp/PhoneCloud'
sys.path.insert(0, str(ROOT / 'scripts'))
import tonton_phone_cloud as cloud  # noqa: E402


class Staging(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.box = self.root / 'Gamebox'
        self.box.mkdir()
        self.scene = self.box / 'LibraryScene.m'
        self.scene.write_text('    TonTonApplyGlobalSettings(title);\nif(active.focus)active.focus(1);')
        self.project = self.root / 'project.json'
        self.ent = self.box / 'Gamebox.entitlements'
        self.ent.write_bytes(
            plistlib.dumps(
                {
                    'com.apple.developer.icloud-container-identifiers': [cloud.CONTAINER],
                    'com.apple.developer.icloud-services': ['CloudKit'],
                }
            )
        )
        (self.box / 'Info.plist').write_bytes(plistlib.dumps({'DMCloudSaveContainer': cloud.CONTAINER}))
        ra = 'engine/dm/ios/Engines/TonTonRedAlert.m'
        (self.root / ra).parent.mkdir(parents=True)
        settings = {
            'PRODUCT_BUNDLE_IDENTIFIER': cloud.TARGET,
            'CODE_SIGN_ENTITLEMENTS': 'Gamebox/Gamebox.entitlements',
            'GCC_PREPROCESSOR_DEFINITIONS': '$(inherited)',
            'OTHER_LDFLAGS': '$(inherited)',
            'HEADER_SEARCH_PATHS': [],
        }
        target = {'sources': [ra, 'Gamebox/LibraryScene.m'], 'settings': {'base': settings}}
        self.project.write_text(json.dumps({'targets': {'NXGameLibrary': target}}))

    def test_stage_twice(self):
        cloud.prepare(self.project)
        staged = {p: p.read_bytes() for p in self.root.rglob('*') if p.is_file()}
        cloud.prepare(self.project)
        self.assertEqual(staged, {p: p.read_bytes() for p in self.root.rglob('*') if p.is_file()})
        self.assertEqual(self.scene.read_text().count('setenv("DM_SAVE_SYNC_CHOICE","ask",1);'), 1)
        self.assertEqual(self.scene.read_text().count('TTNativeCloudBackground();'), 1)
        target = json.loads(self.project.read_text())['targets']['NXGameLibrary']
        self.assertIn('-framework CloudKit', target['settings']['base']['OTHER_LDFLAGS'])
        for name in cloud.SOURCES:
            self.assertEqual(target['sources'].count('Gamebox/Cloud/' + name), 1)

    def test_air_native_events_and_unsupported_layout(self):
        text = self.scene.read_text() + """
// TonTonGTAEmbeddedEntry
                UIViewController *game=((UIViewController
slot,mode,@{},^{owner.window.rootViewController=shelf;}
else [owner notice:@"无法打开 GTA，请核对现有游戏资源。"];
"""
        updated = cloud.scene_with_cloud(text)
        self.assertEqual(updated.count('TTNativeCloudBegin(@"gta5"'), 1)
        self.assertEqual(updated.count('TTNativeCloudEnd();'), 2)
        self.assertEqual(cloud.scene_with_cloud(updated), updated)
        with self.assertRaises(ValueError):
            cloud.scene_with_cloud(text.replace("slot,mode", "slot,unknown"))
        with self.assertRaises(ValueError):
            cloud.scene_with_cloud(updated.replace('TTNativeCloudBackground();', ''))

    def test_wrong_container_or_environment_leaves_inputs_intact(self):
        original = plistlib.loads(self.ent.read_bytes())
        for change in [
            {'com.apple.developer.icloud-container-environment': 'Production'},
            {'com.apple.developer.icloud-container-identifiers': ['unrelated']},
        ]:
            self.ent.write_bytes(plistlib.dumps(original | change))
            before = [p.read_bytes() for p in (self.ent, self.project, self.scene)]
            with self.assertRaises(ValueError):
                cloud.prepare(self.project)
            self.assertEqual(before, [p.read_bytes() for p in (self.ent, self.project, self.scene)])
            self.assertFalse((self.box / 'Cloud').exists())

    def test_legacy_and_current_lifecycle(self):
        lifecycle = self.root / 'hle_lifecycle.c'
        srcs = [(Path('existing'), 'host__save_sync.c')]
        lifecycle.write_text('dm_save_sync_stop();')
        with self.assertRaises(ValueError):
            cloud.framework_inputs([], self.root)
        files = cloud.framework_inputs(srcs, self.root)
        self.assertEqual(files, cloud.framework_inputs(files, self.root))
        self.assertEqual([p.name for p, _ in files], ['TonTonSessionSync.c', 'save_cloudkit.m'])
        lifecycle.write_text('save_sync_stop_for_shell(1000);')
        self.assertEqual(cloud.framework_inputs(srcs, self.root), srcs)


@unittest.skipUnless(sys.platform == 'darwin', 'requires the macOS SDK')
class OfflineSync(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.temp = Path(tmp.name).resolve()
        self.env = dict(
            os.environ, TMPDIR=str(self.temp), HOME=str(self.temp), TONTON_TEST_ROOT=str(self.temp / 'session')
        )

    def run_fixture(self, src, *args):
        exe = self.temp / src.stem
        subprocess.run(
            ['xcrun', '--sdk', 'macosx', 'clang', '-O1', '-I', HOST, '-I', LIB, src, *args, '-o', exe],
            cwd=self.temp,
            env=self.env,
            check=True,
        )
        run = subprocess.run([exe], cwd=self.temp, env=self.env, text=True, capture_output=True, timeout=120)
        self.assertEqual(run.returncode, 0, run.stdout[-2000:] + run.stderr[-2000:])
        print((run.stdout or run.stderr).strip().splitlines()[-1])

    def test_native_slots(self):
        self.run_fixture(
            TESTS / 't_native_cloud.m', '-fobjc-arc', '-fblocks', HOST / 'save_sync.c', '-framework', 'Foundation'
        )

    def test_reopen_after_commit_conflict_and_offline(self):
        games = ROOT / 'dm/games'
        title = '0100F43008C44000'
        subprocess.run(
            [sys.executable, games / 'game.py', 'header', title, self.temp / 'game_profile.h'],
            cwd=HOST,
            env=self.env,
            check=True,
        )
        self.run_fixture(
            TESTS / 't_session_sync.c',
            '-I',
            self.temp,
            '-I',
            HOST / 'tests',
            '-I',
            games / title,
            HOST / 'tests/t_fs_stub.c',
            HOST / 'hle_bigstack.c',
            LIB / 'TonTonSessionSync.c',
            HOST / 'hle_account_users.c',
            HOST / 'hle_profile.c',
        )


if __name__ == '__main__':
    unittest.main()
