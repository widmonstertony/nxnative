#pragma once

// The two handheld graphics tiers share the same attachment contract.
static inline int oot_handheld_scene(unsigned w, unsigned h) {
    return (w == 960 && h == 540) || (w == 1152 && h == 648);
}
static inline int oot_scene_size(unsigned w, unsigned h) {
    return oot_handheld_scene(w, h) || (w == 1440 && h == 810);
}

// Based on upstream d6b5fc1b0. Classic replay has separate batch and
// target lookaheads. Only elide an unbind proven redundant in this list,
// so neither a pending binding nor a pointer can escape a list boundary.
static int oot_draw_binding_op(uint32_t op) {   // changes draw state without accessing guest buffer data
    switch (op) {
        case OP_VIEWPORTS: case OP_SCISSOR: case OP_DEPTH_RANGE: case OP_BIND_PROGRAM: case OP_BIND_STATE: case OP_BIND_VATTR: case OP_BIND_VSTREAM: case OP_BIND_VBUF: case OP_BIND_VBUF1:
        case OP_BIND_UBO: case OP_BIND_UBO_SMALL: case OP_BIND_SSBO: case OP_BIND_TEX: case OP_BIND_TEX1: case OP_BIND_SAMP: case OP_BIND_IMG: case OP_STENCIL: case OP_POLY_OFFSET: case OP_BLEND_COLOR:
        case OP_ALPHA_REF: case OP_PUSH_CONST: case OP_DEPTH_CLAMP: case OP_VP_SWIZZLE: case OP_PRIM_RESTART: case OP_RAST_DISCARD: return 1;
        default: return 0;
    }
}

static inline int oot_rebinds_current(const p_set_rt *active, const p_set_rt *empty, const uint8_t *next) {
    if (empty->depth || (unsigned)empty->n > 8) return 0;
    for (int i = 0; i < empty->n; ++i) if (empty->color[i]) return 0;
    if (!active->depth && !active->n) return 0;
    for (unsigned n = 0; n < 64; ++n) {
        op_hdr h;
        memcpy(&h, next, sizeof h);
        if (h.size < sizeof h) return 0;
        if (h.op == OP_SET_RT) {
            if (h.size < sizeof h + sizeof(p_set_rt)) return 0;
            return rt_same(active, (const p_set_rt *)(next + sizeof h));
        }
        if (!oot_draw_binding_op(h.op) && h.op != OP_SET_TEX_POOL && h.op != OP_SET_SAMP_POOL) return 0;
        next += h.size;
    }
    return 0;
}
