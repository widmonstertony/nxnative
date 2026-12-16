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
