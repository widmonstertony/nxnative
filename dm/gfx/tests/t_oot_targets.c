// Exercise the classic command-list lookahead with the recorded ABI.
#include <assert.h>
#include <stdio.h>
#include "../nvn/oot16/nvn_obj.h"

// The caller supplies its existing target identity test. Use exact bytes
// here to distinguish a changed view as well as an unrelated attachment.
static int rt_same(const p_set_rt *a, const p_set_rt *b) {
    return !memcmp(a, b, sizeof *a);
}
#include "../nvn/oot16/nvn_oot_targets.h"

int main(void) {
    assert(oot_handheld_scene(960, 540) && oot_handheld_scene(1152, 648));
    assert(oot_scene_size(1440, 810) && !oot_handheld_scene(1440, 810));
    assert(!oot_scene_size(1152, 540) && !oot_scene_size(960, 648));
    struct { op_hdr state, bind; p_set_rt target; } list = {
        {OP_SCISSOR, sizeof(op_hdr)}, {OP_SET_RT, sizeof(op_hdr) + sizeof(p_set_rt)}, {0}
    };
    tex_t texture = {0};
    p_set_rt active = {.n = 1, .color = {&texture}}, empty = {0};
    list.target = active;
    const uint8_t *next = (const uint8_t *)&list;
    assert(oot_rebinds_current(&active, &empty, next));
    assert(!oot_rebinds_current(&active, &active, next));
    list.target.has_cview[0] = 1;
    assert(!oot_rebinds_current(&active, &empty, next));
    list.target = active;
    list.bind.size = sizeof(op_hdr);
    assert(!oot_rebinds_current(&active, &empty, next));
    list.bind.size += sizeof(p_set_rt);
    const unsigned ends[] = {OP_END, OP_JUMP, OP_CALL, OP_CLEAR_COLOR, OP_CLEAR_DS,
        OP_BARRIER, OP_DRAW, OP_DISPATCH, OP_COPY_T2T, OP_UPDATE_UB, OP_FENCE_SYNC};
    for (unsigned i = 0; i < sizeof ends / sizeof *ends; ++i) {
        list.state.op = ends[i];
        assert(!oot_rebinds_current(&active, &empty, next));
    }
    op_hdr limit[64];
    for (unsigned i = 0; i < 64; ++i) limit[i] = (op_hdr){OP_BIND_PROGRAM, sizeof(op_hdr)};
    assert(!oot_rebinds_current(&active, &empty, (const uint8_t *)limit));
    puts("Ocarina handheld sizes and target continuation: OK");
}
