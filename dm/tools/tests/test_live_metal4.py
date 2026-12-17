"""Check independent iOS framework selection without launching the library."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'scripts'))
import build_tonton_compatible_framework as builder
sys.path.pop(0)


class LiveMetal4(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.engine = Path(temp.name)
        self.front = self.engine / 'dm/ios/Sources/front_ios.m'
        self.front.parent.mkdir(parents=True)
        self.front.write_text('dm_tonton_shell_return_handler(); dm_host_teardown_for_shell();\n'
                              'tt_fg_supported(); tt_fx_supported();\n')

    def test_classic_engine_keeps_its_own_lifecycle(self):
        self.assertFalse(builder.live_metal4(self.engine, 'legacy'))

    def test_no_return_contract(self):
        self.front.write_text('dm_host_shutdown("quit");')
        self.assertFalse(builder.live_metal4(self.engine, 'metal4'))

    def test_incomplete_engine_cannot_publish_the_return_contract(self):
        with self.assertRaisesRegex(ValueError, 'hle_lifecycle'):
            builder.live_metal4(self.engine, 'metal4')
        host = self.engine / 'dm/host/hle_lifecycle.c'
        host.parent.mkdir()
        host.write_text('void dm_host_teardown_for_shell(void) { stop(); }')
        with self.assertRaisesRegex(ValueError, 'nvn_mtl'):
            builder.live_metal4(self.engine, 'metal4')
        renderer = self.engine / 'dm/gfx/nvn/nvn_mtl.m'
        renderer.parent.mkdir(parents=True)
        renderer.write_text('void mtl_set_framegen(int); void mtl_set_present_upscale(int);\n'
                            'void tt_frame_counts(void); tt_apply_fg();')
        with self.assertRaisesRegex(ValueError, 'nvn_teardown'):
            builder.live_metal4(self.engine, 'metal4')
        reset = renderer.with_name('nvn_teardown.inc')
        reset.write_text('tt_fg_request = tt_fx_request = -1;')
        self.assertTrue(builder.live_metal4(self.engine, 'metal4'))


class PhoneBuild(unittest.TestCase):
    def test_phone_profile_requires_matching_renderer_package_and_all_modules(self):
        from unittest.mock import patch

        with tempfile.TemporaryDirectory() as tmp, patch.object(builder, 'live_metal4', return_value=True) as live:
            root = Path(tmp)
            header = root / 'dm/gfx/nvn/dmsh_chain.h'
            header.parent.mkdir(parents=True)
            header.write_text('#define DMSH_CHAIN "3001f6435277"\n')
            for module, value in builder.OOT_MODULES.items():
                (root / f'{module}.fixups.tsv').write_text(f'# BUILD_ID\t{value}\n')

            def selected(title=builder.OOT_TITLE, minimum='26.0', package='v131072', modules=builder.OOT_MODULES):
                return builder.ocarina_phone(root, root, title, modules, minimum, package)

            self.assertTrue(selected())
            self.assertFalse(selected(title=builder.ARCEUS_TITLE))
            self.assertFalse(selected(minimum='17.0'))
            self.assertFalse(selected(package='v262144'))
            self.assertFalse(selected(modules=['main', 'sdk']))
            live.return_value = False
            self.assertFalse(selected())
            live.return_value = True
            header.write_text('#define DMSH_CHAIN "834363068ced"\n')
            self.assertFalse(selected())
            header.write_text('#define DMSH_CHAIN "3001f6435277"\n')
            for module in builder.OOT_MODULES:
                table = root / f'{module}.fixups.tsv'
                before = table.read_text()
                table.write_text(before.rstrip() + '0\n')
                self.assertFalse(selected(), module)
                table.write_text(before)

    def test_defaults_leave_explicit_choices_and_the_clock_alone(self):
        import shutil
        import subprocess
        if not shutil.which('cc'):
            self.skipTest('C compiler unavailable')
        profile = builder.REPO / 'dm/games' / builder.OOT_TITLE
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'defaults'
            subprocess.run(['cc', '-I', str(profile), '-x', 'c', '-', '-o', str(exe)],
                           text=True, check=True, input=r"""
#include <assert.h>
#include <string.h>
#include "tonton-phone.h"
int main(void) {
    tonton_phone_defaults();
    assert(!strcmp(getenv("DM_FPS_TARGET"), "60"));
    assert(!strcmp(getenv("DM_RENDER_SCALE"), "0.75"));
    assert(!strcmp(getenv("DM_UPSCALER"), "metalfx"));
    assert(!strcmp(getenv("DM_FRAMEGEN_SCALE"), "0.625"));
    assert(!strcmp(getenv("DM_FRAMEGEN"), "off"));
    assert(!strcmp(getenv("DM_SHOW_FPS"), "1"));
    assert(!getenv("DM_FPS_HOLD") && !getenv("DM_FRAME_LIMIT"));
    setenv("DM_FPS_TARGET", "30", 1);
    setenv("DM_RENDER_SCALE", "0.9", 1);
    setenv("DM_UPSCALER", "game", 1);
    setenv("DM_FRAMEGEN_SCALE", "0.8", 1);
    setenv("DM_FRAMEGEN", "1", 1);
    setenv("DM_SHOW_FPS", "0", 1);
    tonton_phone_defaults();
    assert(!strcmp(getenv("DM_FPS_TARGET"), "30"));
    assert(!strcmp(getenv("DM_RENDER_SCALE"), "0.9"));
    assert(!strcmp(getenv("DM_UPSCALER"), "game"));
    assert(!strcmp(getenv("DM_FRAMEGEN_SCALE"), "0.8"));
    assert(!strcmp(getenv("DM_FRAMEGEN"), "1"));
    assert(!strcmp(getenv("DM_SHOW_FPS"), "0"));
    unsetenv("DM_RENDER_SCALE");
    setenv("DM_DYNAMIC_RESOLUTION", "1", 1);
    tonton_phone_defaults();
    assert(!getenv("DM_RENDER_SCALE"));
}
""")
            subprocess.run([str(exe)], check=True, env={})
