#include "nvn_oot_replay_operation_probe.h"

static _Thread_local bool g_oot_operation_probe;
static _Thread_local uint64_t g_oot_operation_ns[OOT_OP_PHASES];
typedef struct {
    uint64_t start;
    oot_replay_operation phase;
} oot_operation_scope;

void mtl_oot_operation_probe(bool enable, uint64_t totals[OOT_OP_PHASES]) {
    if (enable) memset(g_oot_operation_ns, 0, sizeof g_oot_operation_ns);
    if (totals) memcpy(totals, g_oot_operation_ns, sizeof g_oot_operation_ns);
    g_oot_operation_probe = enable;
}

static inline oot_operation_scope oot_operation_begin(oot_replay_operation phase) {
    const uint64_t start = g_oot_operation_probe && phase < OOT_OP_PHASES ?
        clock_gettime_nsec_np(CLOCK_UPTIME_RAW) : 0;
    return (oot_operation_scope){start, phase};
}

static inline void oot_operation_end(oot_operation_scope *scope) {
    if (scope->start)
        g_oot_operation_ns[scope->phase] += clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - scope->start;
}

#define OOT_OPERATION_SCOPE(phase) \
    oot_operation_scope oot_operation __attribute__((cleanup(oot_operation_end))) = oot_operation_begin(phase)

// Opt-in CPU instrumentation for the older Metal replay. All counters belong
// to the serialized render/submit path and store no guest memory or input.
enum oot_compat_phase { OOT_TABLE, OOT_RESOURCE_DECLARATIONS, OOT_PREPARE_TEXTURES, OOT_ENCODE_ARGUMENTS, OOT_RAW_MAP_DECLARATIONS, OOT_INDIRECT_MESH_WAIT, OOT_FOLIAGE_DEPTH_WAIT, OOT_FOLIAGE_COLOR_WAIT, OOT_COMPAT_PHASES };
static struct {
    uint64_t frame, runs[OOT_COMPAT_PHASES], elapsed[OOT_COMPAT_PHASES];
    uint64_t table_misses;
} g_oot_compat_profile;

static bool oot_compat_profile_on(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *value = getenv("DM_NVN_OOT_COMPAT_PROFILE");
        enabled = value && !strcmp(value, "1");
    }
    return enabled;
}

static _Thread_local bool g_oot_receipt_probe;
static _Thread_local uint64_t g_oot_receipt_probe_ns[OOT_COMPAT_PHASES];

__attribute__((visibility("hidden")))
void mtl_oot_queue_phase_probe(bool enable, uint64_t *totals) {
    if (enable) memset(g_oot_receipt_probe_ns, 0, sizeof g_oot_receipt_probe_ns);
    if (totals) memcpy(totals, g_oot_receipt_probe_ns, sizeof g_oot_receipt_probe_ns);
    g_oot_receipt_probe = enable;
}

static uint64_t oot_compat_begin(void) {
    return g_oot_receipt_probe || oot_compat_profile_on() ? clock_gettime_nsec_np(CLOCK_UPTIME_RAW) : 0;
}

static void oot_compat_end(enum oot_compat_phase phase, uint64_t start) {
    if (!start) return;
    uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    if (g_oot_receipt_probe) g_oot_receipt_probe_ns[phase] += now - start;
    if (oot_compat_profile_on()) {
        g_oot_compat_profile.runs[phase]++;
        g_oot_compat_profile.elapsed[phase] += now - start;
    }
}

static void oot_compat_profile_present(void) {
    if (!oot_compat_profile_on()) return;
    uint64_t frame = ++g_oot_compat_profile.frame;
    if (g_oot_compat_profile.elapsed[OOT_PREPARE_TEXTURES] + g_oot_compat_profile.elapsed[OOT_ENCODE_ARGUMENTS] > 50000000 ||
        (frame % 300 == 0 && g_oot_compat_profile.runs[OOT_TABLE])) {
        static unsigned lines;
        if (lines++ < 80 || frame % 60 == 0) {
            const uint64_t *count = g_oot_compat_profile.runs, *ns = g_oot_compat_profile.elapsed;
            MLOG("Ocarina CPU replay frame %llu: texture prep %.1f ms/%llu draws, table %.1f ms/%llu misses of %llu, args %.1f ms/%llu binds, texture residency %.1f ms/%llu, raw map %.1f ms/%llu, indirect mesh GPU wait %.1f ms/%llu (foliage depth %.1f ms, color %.1f ms)",
                (unsigned long long)frame,
                ns[OOT_PREPARE_TEXTURES] / 1e6, (unsigned long long)count[OOT_PREPARE_TEXTURES],
                ns[OOT_TABLE] / 1e6, (unsigned long long)g_oot_compat_profile.table_misses, (unsigned long long)count[OOT_TABLE],
                ns[OOT_ENCODE_ARGUMENTS] / 1e6, (unsigned long long)count[OOT_ENCODE_ARGUMENTS],
                ns[OOT_RESOURCE_DECLARATIONS] / 1e6, (unsigned long long)count[OOT_RESOURCE_DECLARATIONS],
                ns[OOT_RAW_MAP_DECLARATIONS] / 1e6, (unsigned long long)count[OOT_RAW_MAP_DECLARATIONS],
                (ns[OOT_INDIRECT_MESH_WAIT] + ns[OOT_FOLIAGE_DEPTH_WAIT] + ns[OOT_FOLIAGE_COLOR_WAIT]) / 1e6,
                (unsigned long long)(count[OOT_INDIRECT_MESH_WAIT] + count[OOT_FOLIAGE_DEPTH_WAIT] + count[OOT_FOLIAGE_COLOR_WAIT]),
                ns[OOT_FOLIAGE_DEPTH_WAIT] / 1e6, ns[OOT_FOLIAGE_COLOR_WAIT] / 1e6);
        }
    }
    if (frame % 300 == 0) {
        const typeof(g_oot_material_read_counts) *reads = &g_oot_material_read_counts;
        if (reads->no_checkpoint || reads->pending_uniform || reads->pending_gpu ||
            reads->retired_gpu || reads->material_ready || reads->shadow_ready || reads->prior_checkpoint_ready)
            MLOG("Ocarina texture reads frame %llu: no checkpoint %u, pending uniform %u, pending GPU %u, retired GPU %u, material %u, shadow %u, prior checkpoint %u",
                 (unsigned long long)frame, reads->no_checkpoint, reads->pending_uniform,
                 reads->pending_gpu, reads->retired_gpu, reads->material_ready, reads->shadow_ready,
                 reads->prior_checkpoint_ready);
    }
    memset(&g_oot_material_read_counts, 0, sizeof g_oot_material_read_counts);
    g_oot_compat_profile.table_misses = 0;
    memset(&g_oot_compat_profile.runs, 0, sizeof(g_oot_compat_profile.runs));
    memset(&g_oot_compat_profile.elapsed, 0, sizeof(g_oot_compat_profile.elapsed));
}
