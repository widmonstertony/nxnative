#ifndef NVN_OOT_REPLAY_OPERATION_PROBE_H
#define NVN_OOT_REPLAY_OPERATION_PROBE_H

#include <stdbool.h>
#include <stdint.h>

// Rotate through the game's multi-frame render cycles. A 240-frame interval
// repeatedly selects the same phase of the alternating reflection updates.
enum { OOT_TRACE_FRAME_INTERVAL = 241 };

typedef enum {
    OOT_OP_DRAW, OOT_OP_COMPUTE, OOT_OP_BUFFER, OOT_OP_TEXTURE,
    OOT_OP_TARGET, OOT_OP_COUNTER, OOT_OP_STATE,
    OOT_OP_TEXTURE_PREPARE, OOT_OP_FEEDBACK, OOT_OP_RENDER_OPEN, OOT_OP_RENDER_CLOSE,
    OOT_OP_PIPELINE, OOT_OP_VERTEX_BINDINGS, OOT_OP_DRAW_TAIL,
    OOT_OP_MATERIAL_READ, OOT_OP_POOL_HEADER, OOT_OP_PHASES,
} oot_replay_operation;

__attribute__((visibility("hidden")))
void mtl_oot_operation_probe(bool enable, uint64_t totals[OOT_OP_PHASES]);

#endif
