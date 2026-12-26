#include <TargetConditionals.h>
#include "nvn_present_aspect.h"
#include "nvn_mtl_legacy.inc"

// The legacy path copies each feedback snapshot; it has no valid-content
// snapshot reuse or tile-reading feedback pipelines. Expose its existing
// snapshot counter to the shared power logger, with zero events for those
// absent optimisations. Texture allocation pooling is not content reuse.
void mtl_fb_stats(uint64_t *snaps, uint64_t *reused, uint64_t *tile, uint64_t *wait) {
    *snaps = g_fb_count;
    *reused = 0;
    *tile = 0;
    *wait = 0;
}

// The host-facing NVN layer follows current upstream and therefore expects a
// few entry points added with the Metal 4 renderer. Keep the legacy renderer
// honest at that boundary: adapt operations it already supports, and report
// zero only for Metal-4-only diagnostics/optimisations which are not present
// on this path.
// Queue bindings are persistent NVN state. Keep one legacy S/R snapshot per
// queue just like the current renderer, so destroying a launcher's queue cannot
// leave its program bindings in the game queue (FFX/X-2), and alternating queues
// retain their own bindings (Three Houses).
typedef struct legacy_queue_state {
    uint64_t serial;
    typeof(S) s;
    typeof(R) r;
    int render_disabled;
    prog_t programs[6];
    tex_t targets[9];
    uint64_t pinned[9];
    vis_slot *visibility;
    int visibility_count, visibility_capacity, visibility_on, visibility_counting;
    uint64_t visibility_completed_samples;
    struct legacy_queue_state *next;
} legacy_queue_state;
static legacy_queue_state *g_legacy_queue_states, *g_legacy_active_queue;

static void oot_visibility_fold_inactive_queues(id<MTLBuffer> buffer) {
    // A queue can keep its cumulative counter while another queue reuses
    // a completed Metal buffer. Move the parked counts before overwriting it.
    for (legacy_queue_state *queue = g_legacy_queue_states; queue; queue = queue->next) {
        if (queue == g_legacy_active_queue || !queue->visibility_count) continue;
        queue->visibility_count = vis_fold_slots(buffer, queue->visibility, queue->visibility_count,
                                                  &queue->visibility_completed_samples);
    }
}
extern void oot_queue_copy_program(prog_t *,const prog_t *);
extern void oot_queue_drop_program(const prog_t *);

__attribute__((visibility("hidden")))
void mtl_oot_queue_seal(void) {
    legacy_queue_state *q = g_legacy_active_queue;
    if (!q || !legacy_oot_queue_waits()) return;
    for (int st=0;st<6;st++) {
        const prog_t *src=st == 5 ? S.cprog : S.bst[st];
        if (!src || src == &q->programs[st]) continue;
        oot_queue_copy_program(&q->programs[st],src);
        if (st==5) S.cprog=&q->programs[st]; else S.bst[st]=&q->programs[st];
    }
    S.prog = bind_stages(NULL,0);
    for (int slot=0;slot<9;slot++) {
        const tex_t **bound = slot==8 ? &R.rt.depth : &R.rt.color[slot];
        const tex_t *src = R.has_rt && (slot==8 || slot < R.rt.n) ? *bound : NULL;
        uint64_t next = src ? src->serial : 0;
        if (next!=q->pinned[slot]) {
            mtl_tex_pin(next);
            mtl_tex_unpin(q->pinned[slot]);
            q->pinned[slot]=next;
        }
        if (src && src!=&q->targets[slot]) q->targets[slot]=*src;
        *bound=src ? &q->targets[slot] : NULL;
    }
}

static void oot_take_queue_visibility(legacy_queue_state *q, bool save) {
    if (!legacy_oot_queue_waits()) return;
    if (save) {
        q->visibility = g_vs; q->visibility_count = g_nvs; q->visibility_capacity = g_vscap;
        q->visibility_on = g_vis_on; q->visibility_counting = g_vis_counting;
        q->visibility_completed_samples = g_vis_completed_samples;
        g_vs = NULL; g_nvs = g_vscap = g_vis_on = g_vis_counting = 0;
        g_vis_completed_samples = 0;
    } else {
        g_vs = q->visibility; g_nvs = q->visibility_count; g_vscap = q->visibility_capacity;
        g_vis_on = q->visibility_on; g_vis_counting = q->visibility_counting;
        g_vis_completed_samples = q->visibility_completed_samples;
        q->visibility = NULL; q->visibility_count = q->visibility_capacity = 0;
    }
    g_vis_cur = -1;
}

void mtl_queue_activate(uint64_t serial) {
    if (g_legacy_active_queue && g_legacy_active_queue->serial == serial) return;
    if (g_legacy_active_queue) {
        g_legacy_active_queue->s = S;
        g_legacy_active_queue->r = R;
        g_legacy_active_queue->render_disabled = g_rc_skip;
        oot_take_queue_visibility(g_legacy_active_queue,true);
    }
    legacy_queue_state *q = g_legacy_queue_states;
    while (q && q->serial != serial) q = q->next;
    if (q) {
        S = q->s;
        R = q->r;
        g_rc_skip = q->render_disabled;
        const prog_t *program = bind_stages(NULL, 0);
        if (program != S.prog) S.prog = program;
    } else {
        q = calloc(1, sizeof *q);
        if (!q) MDIE("queue state allocation failed");
        q->serial = serial;
        q->next = g_legacy_queue_states;
        g_legacy_queue_states = q;
        state_reset();
        memset(&R, 0, sizeof R);
        g_rc_skip = 0;
    }
    g_legacy_active_queue = q;
    oot_take_queue_visibility(q,false);
    g_pso_dirty = g_dss_dirty = 1;
    args_dirty_all();
}

void mtl_queue_forget(uint64_t serial) {
    legacy_queue_state **p = &g_legacy_queue_states;
    while (*p && (*p)->serial != serial) p = &(*p)->next;
    if (!*p) return;
    legacy_queue_state *q = *p;
    *p = q->next;
    if (g_legacy_active_queue == q) {
        oot_take_queue_visibility(q,true);
        g_legacy_active_queue = NULL;
        g_rc_skip = 0;
        state_reset();
        memset(&R, 0, sizeof R);
        args_dirty_all();
    }
    if (legacy_oot_queue_waits()) {
        for (int i=0;i<6;i++) oot_queue_drop_program(&q->programs[i]);
        for (int i=0;i<9;i++) mtl_tex_unpin(q->pinned[i]);
        for (int i=0;i<q->visibility_count;i++) CFRelease(q->visibility[i].buf);
        free(q->visibility);
    }
    free(q);
}

// Preparation uses the legacy map/prewarm path before replay. Program creation
// keeps its existing synchronous library load: the Metal 4 background cache is
// not shared with this renderer and cannot safely publish into its shader map.
void mtl_prepare(void) { mtl_init(); shmap_load(); }
void mtl_prog_prefetch(const prog_t *p) { (void)p; }
void mtl_geomesh_stats(uint64_t *draws, uint64_t *waits) { *draws = *waits = 0; }
void mtl_geohoist_stats(uint64_t *moved, uint64_t *runs, uint64_t *stops) {
    *moved = *runs = 0; memset(stops, 0, 6 * sizeof *stops);
}
// Upstream capture serializes Metal 4 registries, which have a different layout.
// Reject that optional diagnostic explicitly rather than writing a bogus replay.
static void legacy_capture_check(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const char *e = getenv("DM_NVN_CAPTURE");
        if (e && *e) MLOG("[RED] DM_NVN_CAPTURE requires the Metal 4 renderer; legacy pass/texture diagnostics remain available");
    });
}
void nvn_cap_submit(int n, const uint64_t *handles) { (void)n; (void)handles; legacy_capture_check(); }
void nvn_cap_present(const tex_t *t, const int crop[4]) { (void)t; (void)crop; legacy_capture_check(); }

void *mtl_device_classic(void) { return mtl_device(); }
#ifdef DM_CLASSIC_FRAMEGEN
int mtl_framegen_supported(void) { return classic_fg_ready() && !atomic_load(&g_classic_fg_failed); }
#else
int mtl_framegen_supported(void) { return 1; }
#endif
void mtl_framegen_counts(uint64_t *engine, uint64_t *shown, uint64_t *real) {
    pthread_mutex_lock(&g_pq_mu);
    *engine = g_pq_in;
    pthread_mutex_unlock(&g_pq_mu);
    *real = mtl_present_count();
    *shown = *real + atomic_load(&g_oot_fg_displayed);
}
int mtl_pso_prebuild_tool(void) { return 0; }
int mtl_wait_acq(uint64_t fence, uint64_t timeout_ns) { return mtl_wait(fence, timeout_ns); }

unsigned mtl_cpu_tex_count(void) {
    pthread_mutex_lock(&g_cpu_tex_mu);
    unsigned count = g_cpu_tex ? (unsigned)CFSetGetCount(g_cpu_tex) : 0;
    pthread_mutex_unlock(&g_cpu_tex_mu);
    return count;
}

int mtl_tex_gpu_owned(uint64_t serial) { return gpu_tex_written(serial); }

uint64_t mtl_pkg_edge_skips(void) { return 0; }

void mtl_reg_image(int tid, const tex_t *t, const view_t *v) {
    if (!t) { mtl_reg_tex(tid, NULL, v); return; }
    tex_t image = *t;
    image.d.flags |= NVN_TEXTURE_FLAGS_IMAGE;
    mtl_reg_tex(tid, &image, v);
}

int mtl_link_rate(void) { return g_link_mode == 3 ? 30 : g_link_mode == 2 ? 120 : 60; }
int mtl_link_stalled(void) { return __atomic_load_n(&g_stall_t0, __ATOMIC_RELAXED) != 0; }

int mtl_link_wait_ticks(int ticks, uint64_t timeout_ns) {
    if (!mtl_link_active()) return 0;
    if (ticks < 1) ticks = 1;
    static uint64_t started_tick;
    pthread_mutex_lock(&g_link_mu);
    if (g_link_tick_n >= started_tick + (uint64_t)ticks) {
        started_tick = g_link_tick_n;
        pthread_mutex_unlock(&g_link_mu);
        return 1;
    }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ns / 1000000000ull;
    ts.tv_nsec += timeout_ns % 1000000000ull;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    while (g_link_tick_n < started_tick + (uint64_t)ticks) {
        if (pthread_cond_timedwait(&g_link_cv, &g_link_mu, &ts) == ETIMEDOUT) {
            pthread_mutex_unlock(&g_link_mu);
            return 0;
        }
    }
    started_tick = g_link_tick_n;
    pthread_mutex_unlock(&g_link_mu);
    return 1;
}

int mtl_snap_on(void) { return 0; }
uint64_t mtl_snap_acquire_wait(void) { return 0; }
void mtl_sm_stats(uint64_t *passes, uint64_t *continued, uint64_t *waited) { *passes = *continued = *waited = 0; }
void mtl_cshoist_stats(uint64_t *moved, uint64_t *depth, uint64_t *stops) { *moved = *depth = 0; memset(stops, 0, 8 * sizeof *stops); }
void mtl_hybrid_stats(uint64_t *draws, uint64_t *made, uint64_t *none) { *draws = *made = *none = 0; }
void mtl_pso_line(char *out, size_t size) { if (size) snprintf(out, size, "legacy renderer (Metal 4 pipeline archive unavailable)"); }
void mtl_ab_gpu(uint64_t frame, double gpu_ms, double frame_ms) { (void)frame; (void)gpu_ms; (void)frame_ms; }
int mtl_link_tick(uint64_t n, double *target, double *lead_ms, int *ticks, double *gap_ms) {
    (void)n; (void)target; (void)lead_ms; (void)ticks; (void)gap_ms;
    return 0;   // The legacy display-link path does not retain per-present tick diagnostics.
}
