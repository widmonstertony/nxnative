#!/usr/bin/env python3
"""Keep old-GPU layered compatibility from dropping ordinary shader entries."""
from pathlib import Path
import sys
import unittest


ROOT = Path(__file__).resolve().parents[2]
HEADER = ROOT / "gfx/nvn/nvn_layered_slices.h"
sys.path.insert(0, str(ROOT / "ios/tools"))

from export_layered_sources import lower


class LayeredShaderInputTests(unittest.TestCase):
    source = """
struct Input { float4 position [[attribute(0)]]; };
struct Output {
    float4 gl_Position [[position]];
    uint gl_Layer [[render_target_array_index]];
};
vertex Output main0(Input in [[stage_in]], uint gl_InstanceIndex [[instance_id]]) {
    Output out;
    out.gl_Position = in.position;
    out.gl_Layer = uint(gl_InstanceIndex);
    return out;
}
"""
    metadata = {"stage": "vs", "entry": "main0", "vertex_inputs": [{"location": 0}]}

    def test_preserves_vertex_inputs_that_do_not_select_the_layer(self):
        result = lower(self.source, self.metadata)
        self.assertIn("Input in [[stage_in]]", result)
        self.assertIn("out.gl_Position = in.position;", result)
        self.assertIn("dm_slice_layer = uint(gl_InstanceIndex);", result)
        self.assertNotIn("render_target_array_index", result)

    def test_refuses_vertex_inputs_in_the_layer_expression(self):
        source = self.source.replace("uint(gl_InstanceIndex);", "uint(in.position.x);")
        with self.assertRaisesRegex(ValueError, "Unproven layer dependency"):
            lower(source, self.metadata)


class LayeredShaderFallbackTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = HEADER.read_text()

    def test_unproven_companion_can_only_fall_back_to_a_split_base_entry(self):
        self.assertIn('meta[@"entry_layer"]', self.source)
        self.assertIn('![entry isEqualToString:layered]', self.source)
        self.assertIn('if (split && exact)', self.source)
        self.assertIn('return original;', self.source)

    def test_fallback_requires_exact_library_and_reflection_hashes(self):
        self.assertIn('[record[@"library_sha256"] isEqual:nonpoint_digest(base)]', self.source)
        self.assertIn('[record[@"reflection_sha256"] isEqual:nonpoint_digest(reflection)]', self.source)

    def test_unsplit_unproven_shader_still_fails_closed(self):
        fallback = self.source.index('if (split && exact)')
        rejection = self.source.index('reason = [@"Unproven per-slice shader:', fallback)
        self.assertGreater(rejection, fallback)


if __name__ == "__main__":
    unittest.main()
