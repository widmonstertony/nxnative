"""The optional Metal 3 image must be usable as one matching set."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]


@unittest.skipUnless(sys.platform == 'darwin', 'requires Foundation')
class RebuiltImage(unittest.TestCase):
    def test_select_only_complete_matching_image(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / 'loader.m'
            exe = root / 'loader'
            source.write_text(r'''
#import <Foundation/Foundation.h>
#define DM_REBUILT_CHAIN "123456789abc"
#define DM_REBUILT_INPUTS "abcdef012345"
#define DM_INDEPENDENT_GAME_TITLE "0123456789ABCDEF"
#include "gfx/nvn/legacy/nvn_shader_image.h"
int main(int argc, char **argv) {
    @autoreleasepool {
        NSString *folder = @(argv[1]);
        NSData *map = [@"original" dataUsingEncoding:NSUTF8StringEncoding];
        if (!nvn_open_rebuilt_image(folder, map)) return nvn_shader_image ? 2 : 1;
        NSString *path = [folder stringByAppendingPathComponent:@"0123456789abcdef_b.metallib"];
        NSData *lib = nvn_shader_data(folder, path);
        romfs_image_close(nvn_shader_image);
        return [lib isEqualToData:[@"compiled" dataUsingEncoding:NSUTF8StringEncoding]] ? 0 : 3;
    }
}
''')
            subprocess.run(['clang', '-I', str(TOOLS.parent), '-fobjc-arc', '-fblocks',
                            '-framework', 'Foundation', str(source), '-o', str(exe)], check=True)
            folder = root / 'b-123456789abc'
            folder.mkdir()
            stamp = 'game\t0123456789ABCDEF\ninputs\tabcdef012345\n'
            header = '# chain b-123456789abc inputs abcdef012345 test\n'
            files = {'inputs.tsv': stamp, 'shader_map.tsv': 'original',
                     'c1_full.tsv': header, 'cb_extent.tsv': header,
                     'nonpoint-v1/manifest.json': '{"chain":"123456789abc","schema":1}'}
            for name, text in files.items():
                path = folder / name
                path.parent.mkdir(exist_ok=True)
                path.write_text(text)

            def check(expected):
                self.assertEqual(subprocess.run([str(exe), str(folder)]).returncode, expected)

            check(1)
            lib = folder / '0123456789abcdef_b.metallib'
            lib.write_bytes(b'compiled')
            image = folder.with_suffix('.img')
            subprocess.run([sys.executable, str(TOOLS / 'pack_nvn_shader_image.py'),
                            str(folder), '--output', str(image)], check=True, capture_output=True)
            lib.unlink()
            check(0)
            for name, text in files.items():
                with self.subTest(name=name):
                    path = folder / name
                    path.unlink()
                    check(1)
                    path.write_text(text)
            for name, bad in [('shader_map.tsv', 'other'), ('inputs.tsv', stamp + '# changed\n'),
                              ('c1_full.tsv', header.replace('abcde', 'fffff')),
                              ('cb_extent.tsv', header.replace('12345', 'fffff'))]:
                with self.subTest(mismatch=name):
                    (folder / name).write_text(bad)
                    check(1)
                    (folder / name).write_text(files[name])
            image.write_bytes(image.read_bytes()[:-1])
            check(1)
