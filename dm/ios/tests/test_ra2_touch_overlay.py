"""Exercise the shared recognizer and compile the UIKit adapter without game assets."""

import hashlib
import importlib.util
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[3]
RA = ROOT / 'dm/ios/RA2Native'
spec = importlib.util.spec_from_file_location('overlay', RA / 'prepare_touch_overlay.py')
overlay = importlib.util.module_from_spec(spec)
spec.loader.exec_module(overlay)


class TouchOverlay(unittest.TestCase):
    @unittest.skipUnless(shutil.which('clang'), 'needs clang')
    def test_phone_navigation(self):
        with tempfile.TemporaryDirectory() as d:
            binary = Path(d) / 'phone'
            subprocess.run(['clang', '-std=c11', '-Wall', '-Wextra', '-Werror', '-I', RA,
                            Path(__file__).with_name('ra2_phone_test.c'), '-lm', '-o', binary], check=True)
            subprocess.run([binary], check=True)

    @unittest.skipUnless(shutil.which('xcrun'), 'needs macOS Foundation')
    def test_existing_workspace(self):
        with tempfile.TemporaryDirectory() as d:
            binary = Path(d) / 'workspace'
            subprocess.run(['xcrun', '--sdk', 'macosx', 'clang', '-fobjc-arc', '-Wall',
                            '-Wextra', '-Werror', '-I', RA, '-framework', 'Foundation',
                            Path(__file__).with_name('ra2_workspace_test.m'), '-o', binary], check=True)
            subprocess.run([binary, d], check=True)

    def test_source_guard(self):
        with self.assertRaisesRegex(ValueError, 'reviewed SDL view'):
            overlay.make_overlay(b'unreviewed')

    @unittest.skipUnless(shutil.which('clang'), 'needs clang')
    def test_recognizer(self):
        with tempfile.TemporaryDirectory() as d:
            binary = Path(d) / 'gestures'
            subprocess.run(['clang', '-std=c11', '-Wall', '-Wextra', '-Werror',
                            ROOT / 'contrib/tonton/redalert2/test.c', '-o', binary], check=True)
            subprocess.run([binary], check=True)

    @unittest.skipUnless(shutil.which('xcrun'), 'needs the iOS SDK')
    def test_ios_adapter(self):
        # Only test the API surface used by the generated adapter. The production
        # generator verifies the entire real source file before rewriting it.
        view = '''#import <UIKit/UIKit.h>
#include "SDL_uikitwindow.h"
typedef struct { int w, h; } SDL_Window;
enum { SDL_TOUCH_MOUSEID, SDL_PRESSED, SDL_RELEASED, SDL_BUTTON_RIGHT, SDL_BUTTON_LEFT };
#define SDL_clamp(x, a, b) MIN(MAX((x), (a)), (b))
void SDL_SendMouseMotion(SDL_Window *, int, int, int, int);
void SDL_SendMouseButton(SDL_Window *, int, int, int);
@interface SDL_uikitview : UIView
@end
@implementation SDL_uikitview {
    SDL_Window *sdlwindow;
}
- (void)detach {
    /* Remove ourself from the old window. */
}
'''
        for phase in ('Began', 'Moved', 'Ended'):
            view += '- (void)touches' + phase + ''':(NSSet *)touches withEvent:(UIEvent *)event
{
    for (UITouch *touch in touches) {
        (void)touch;
    }
}
'''
        view += '''- (void)touchesCancelled:(NSSet *)touches withEvent:(UIEvent *)event
{
    [self touchesEnded:touches withEvent:event];
}
@end
'''
        raw = view.encode()
        with patch.object(overlay, 'VIEW_SHA256', hashlib.sha256(raw).hexdigest()):
            generated = overlay.make_overlay(raw)
        self.assertEqual(generated.count('raHandleDirectTouch:touch phase:'), 4)
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / 'SDL_uikitwindow.h').touch()
            subprocess.run(['xcrun', '--sdk', 'iphoneos', 'clang', '-target', 'arm64-apple-ios16.1',
                            '-fsyntax-only', '-fobjc-arc', '-Werror', '-I', d, '-I', RA,
                            '-x', 'objective-c', '-'], input=generated, text=True, check=True)
