"""The offline dual-source entry must preserve normal MRT and fetch variants."""
from pathlib import Path
import sys
import unittest

TOOLS = Path(__file__).resolve().parents[2] / 'gfx/tools'
sys.path.insert(0, str(TOOLS))
import dmsh_entry, dmsh_fetch, dmsh_side

SOURCE = """#include <metal_stdlib>
using namespace metal;
struct main0_out
{
    float4 a [[color(0)]];
    float4 b [[color(1)]];
    float z [[depth(any)]];
};
fragment main0_out main0()
{
    main0_out out = {};
    out.a = float4(.1);
    out.b = float4(.6);
    out.z = .75;
    return out;
}
"""


class DualSource(unittest.TestCase):
    def typed(self, source):
        result = dmsh_entry.fs_uint(source)
        if result is None:
            self.fail('expected a typed entry point')
        return result

    def test_secondary_remap_preserves_values_and_depth(self):
        extra = self.typed(SOURCE)
        self.assertTrue(dmsh_entry.typed_ops(extra)['dual'])
        self.assertIn('float4 b_du [[color(0), index(1), function_constant(dm_du)]];', extra)
        self.assertIn('if (dm_du) r.b_du = out.b;', extra)
        self.assertIn('if (dm_wd) r.z = out.z;', extra)
        unit = dmsh_side.shared_body(SOURCE + extra)
        assert unit is not None
        self.assertIn('out.b = float4(.6);', unit)
        self.assertIn('float4 b [[color(1)]];', unit)
        self.assertEqual(unit.count('main0_out out = dm_body_main0();'), 2)

    def test_missing_or_mismatched_secondary_has_no_dual_output(self):
        for src in [SOURCE.replace('color(1)', 'color(2)'), SOURCE.replace('float4 b', 'float2 b')]:
            self.assertFalse(dmsh_entry.typed_ops(self.typed(src))['dual'])

    def test_integer_secondary_preserves_bits_for_the_float_output(self):
        extra = self.typed(SOURCE.replace('float4 b', 'uint4 b'))
        self.assertIn('if (dm_du) r.b_du = as_type<float4>(out.b);', extra)

    def test_fetch_generator_uses_only_original_entry(self):
        plain = SOURCE.replace('float z [[depth(any)]];','').replace('    out.z = .75;\n','').replace(' a ', ' m_0 ').replace(' b ', ' m_1 ').replace('out.a', 'out.m_0').replace('out.b', 'out.m_1')
        base, meta = dmsh_fetch.fold(plain, [], om_only_ok=True)
        with_dual, other = dmsh_fetch.fold(plain + self.typed(plain), [], om_only_ok=True)
        self.assertEqual(meta, other)
        assert base is not None and with_dual is not None
        entry = 'fragment main0_out_f main0_f('
        self.assertIn(entry, base)
        self.assertEqual(base[base.index(entry):], with_dual[with_dual.index(entry):])
        self.assertIn('function_constant(dm_du)', with_dual)


if __name__ == '__main__': unittest.main()
