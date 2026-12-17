"""Exercise the phone update protocol without invoking devicectl or opening an app."""
from pathlib import Path
import json
import plistlib
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'scripts'))
import tonton_phone_split as split
sys.path.pop(0)

TITLE = '040000000000abcd'
CHAIN = 'b-123456abcdef'


class PhoneSplit(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.image = self.root / 'PhoneGraphics' / TITLE / 'msl' / (CHAIN + '.img')
        self.image.parent.mkdir(parents=True)
        self.image.write_bytes(b'test image')
        self.current = '1'
        self.size = None
        self.actions = []
        self.link = False

    def test_identity_and_sealed_size(self):
        framework = self.root / 'Frameworks' / f'DmGame{TITLE.upper()}.framework'
        framework.mkdir(parents=True)
        manifest = json.dumps(dict(title_id=TITLE.upper(), chain=CHAIN))
        (framework / 'game.manifest.json').write_text(manifest)
        engine = self.image.parents[1] / 'engine.json'
        engine.write_text(manifest)
        seal = self.root / '_CodeSignature/CodeResources'
        seal.parent.mkdir()
        key = str(self.image.relative_to(self.root))
        seal.write_bytes(plistlib.dumps(dict(files2={key: dict(hash2=bytes.fromhex(split.sha256(self.image)))})))
        image, spec = split.descriptor(self.root, TITLE)
        self.assertEqual(image, self.image)
        self.assertEqual(spec['bytes'], 10)
        self.assertEqual(spec['sha256'], split.sha256(image))
        engine.write_text('{}')
        with self.assertRaises(ValueError):
            split.descriptor(self.root, TITLE)

    def test_busy_library_does_not_start_install_or_transfer(self):
        def busy(command, *args, **kwargs):
            if command == 'info processes':
                return dict(runningProcesses=[{'name': 'NXGameLibrary'}])
            return self.device(command, *args, **kwargs)
        for self.current in ('1', '2'):
            with self.assertRaises(TimeoutError):
                split.deliver(busy, self.root, self.image, TITLE, '1', '2', 0)
        self.assertFalse(self.actions)

    def test_signed_resource_delta_must_only_exchange_image_for_descriptor(self):
        staged = self.root / 'split.app'
        marker = self.image.parents[1].relative_to(self.root) / split.SPEC
        (staged / marker.parent).mkdir(parents=True)
        spec = dict(sha256=split.sha256(self.image))
        (staged / marker).write_text(json.dumps(spec))
        for app, version, unique in [(self.root, '1', self.image.relative_to(self.root)), (staged, '2', marker)]:
            (app / '_CodeSignature').mkdir()
            (app / 'Info.plist').write_bytes(plistlib.dumps(dict(
                CFBundleIdentifier=split.BUNDLE, CFBundleExecutable='NXGameLibrary', CFBundleVersion=version)))
            (app / '_CodeSignature/CodeResources').write_bytes(plistlib.dumps(
                dict(files2={str(unique): {}, 'other.img': {}})))
        with patch.object(split, 'descriptor', return_value=(self.image, spec)), \
                patch.object(subprocess, 'run'), patch.object(subprocess, 'check_output', return_value=plistlib.dumps({})):
            self.assertEqual(split.verify(self.root, staged, TITLE), (self.image, '2'))
            self.image.write_bytes(b'corruption')
            with self.assertRaisesRegex(ValueError, 'Source image'):
                split.verify(self.root, staged, TITLE)
            (staged / '_CodeSignature/CodeResources').write_bytes(plistlib.dumps(dict(files2={str(marker): {}})))
            with self.assertRaisesRegex(ValueError, 'omissions'):
                split.verify(self.root, staged, TITLE)

    def device(self, command, *args, timeout=None):
        if command == 'info apps':
            return dict(apps=[dict(bundleIdentifier=split.BUNDLE, builtByDeveloper=True, bundleVersion=self.current)])
        if command == 'info processes':
            return dict(runningProcesses=[])
        if command == 'info files':
            self.assertEqual(args[args.index('--subdirectory') + 1], f'Documents/Games/{TITLE}/Resources/msl')
            return dict(files=[] if self.size is None else [
                dict(relativePath=self.image.name, metadata=dict(size=self.size),
                     resources=dict(isSymbolicLink=self.link, isDirectory=False))])
        self.actions.append(command)
        if command == 'install app':
            self.current = '2'
            # Timeout after iOS actually completed installation.
            raise subprocess.TimeoutExpired(command, 1)
        self.assertEqual(command, 'copy to')
        self.assertEqual(args[args.index('--destination') + 1],
                         f'Documents/Games/{TITLE}/Resources/msl/{self.image.name}')
        self.assertEqual(args[args.index('--remove-existing-content') + 1], 'false')
        if self.size is None:
            self.size = 3
            raise subprocess.CalledProcessError(1, command)
        self.size = self.image.stat().st_size
        return {}

    def deliver(self):
        with patch.object(split.time, 'sleep'):
            split.deliver(self.device, self.root, self.image, TITLE, '1', '2', 90)

    def test_install_timeout_partial_copy_and_idempotence(self):
        self.deliver()
        self.deliver()
        self.assertEqual(self.actions, ['install app', 'copy to', 'copy to'])

    def test_other_build_existing_library_oversize_and_links_block_writes(self):
        for self.current, self.size, self.link in [('3', None, False), ('1', 2, False),
                                                  ('2', 11, False), ('2', 3, True)]:
            with self.assertRaises(ValueError):
                self.deliver()
        self.assertFalse(self.actions)
