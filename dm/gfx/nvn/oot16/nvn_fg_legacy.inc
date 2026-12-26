// ---------- Classic Metal 3 Frame Generation (DM_FRAMEGEN) for iPadOS 16.1+ ----------
// Synthesizes a halfway frame between consecutive 30 fps presents using upstream's fgwarp.metal
// (5-level quarter-res luma pyramid, coarse-to-fine block matching with still-HUD pinning, 2x2
// motion selection, 3-frame pixel-still HUD preservation, Catmull-Rom bidirectional warp + detail
// transfer) on classic MTLComputeCommandEncoder, then presents the halfway frame and the real
// frame back-to-back with presentAfterMinimumDuration (~16 ms each) for smooth 60 fps pacing.
//
// Shared by the oot16 and retained Z-A presenters immediately before present_now().

#define OOT_FG_RING 3
#define OOT_FG_LEVELS 5

typedef struct { int32_t R, coarse, patch, sub; float lambda, zbias; int32_t gx, gy; } oot_fgw_params;
enum { OOT_FGW_LUMA0, OOT_FGW_DOWN2, OOT_FGW_SEARCH, OOT_FGW_MEDIAN, OOT_FGW_CONF, OOT_FGW_PIN, OOT_FGW_PICK, OOT_FGW_INTERP };

#if defined(DM_ZA_RETAINED_202_INPUTS) || defined(DM_CLASSIC_FRAMEGEN)
#if defined(DM_ZA_RETAINED_202_INPUTS)
int dm_za_framegen_ready(void);
int dm_za_framegen_timing(int enable);
static int classic_fg_ready(void) { return dm_za_framegen_ready(); }
static int classic_fg_timing(int enable) { return dm_za_framegen_timing(enable); }
#else
int front_screen_max_fps(void);
static int classic_fg_ready(void) { return front_screen_max_fps() >= 60; }
// Other titles own their simulation clocks. Never force the Z-A interval
// or halve their game speed to produce a higher displayed count.
static int classic_fg_timing(int enable) { return !enable || classic_fg_ready(); }
#endif
// Z-A starts at dynamic60. Only the validated live control can change
// the clock. Keep pipeline creation and all history mutation off UIKit.
static _Atomic int g_oot_fg_mode, g_classic_fg_request, g_classic_fg_failed;
#else
static _Atomic int g_oot_fg_mode = -1;
#endif
static _Atomic int g_oot_fg_reset_req = 0;

static int oot_fg_on(void) {
    int v = atomic_load_explicit(&g_oot_fg_mode, memory_order_relaxed);
    if (v >= 0) return v;
    const char *e = getenv("DM_FRAMEGEN");
    v = (e && (atoi(e) > 0 || !strcmp(e, "opticalflow"))) ? 1 : 0;
    atomic_store_explicit(&g_oot_fg_mode, v, memory_order_relaxed);
    if (v) MLOG("frame generation (DM_FRAMEGEN=1, classic Metal 3): synthesizes halfway 60 fps frames via fgwarp.metal");
    return v;
}

static void oot_fg_apply(int on) {
    int v = on ? 1 : 0;
    int prev = atomic_exchange_explicit(&g_oot_fg_mode, v, memory_order_relaxed);
    if (prev != v) {
        atomic_store_explicit(&g_oot_fg_reset_req, 1, memory_order_relaxed);
        MLOG("frame generation (classic Metal 3): %s (live toggle)", v ? "on" : "off");
    }
}

void mtl_set_framegen(int on) {
#if defined(DM_ZA_RETAINED_202_INPUTS) || defined(DM_CLASSIC_FRAMEGEN)
    atomic_store(&g_classic_fg_request, on && classic_fg_ready() && !atomic_load(&g_classic_fg_failed));
#else
    oot_fg_apply(on);
#endif
}

int mtl_get_framegen(void) {
    return oot_fg_on();
}

static int oot_fg_write_fmt(MTLPixelFormat f) {
    return f == MTLPixelFormatRGBA8Unorm || f == MTLPixelFormatBGRA8Unorm || f == MTLPixelFormatRGBA16Float ||
           f == MTLPixelFormatRGB10A2Unorm || f == MTLPixelFormatBGR10A2Unorm || f == MTLPixelFormatRG11B10Float ||
           f == MTLPixelFormatRGBA32Float;
}

static id<MTLComputePipelineState> g_oot_fgw_ps[8];
static int g_oot_fgw_ok = -1;
static NSUInteger g_oot_fgw_key[3], g_oot_fgw_lw[OOT_FG_LEVELS], g_oot_fgw_lh[OOT_FG_LEVELS];
static id<MTLTexture> g_oot_fgw_mv[OOT_FG_LEVELS], g_oot_fgw_mvt, g_oot_fgw_mvf, g_oot_fgw_conf, g_oot_fgw_mvp, g_oot_fgw_msel;

typedef struct {
    id<MTLTexture> tex;
    id<MTLTexture> pyr[OOT_FG_LEVELS];
    id<MTLTexture> gen;
    id<MTLBuffer> params;
    NSUInteger fmt, w, h;
    uint64_t seq;
} oot_fg_slot;

static oot_fg_slot g_oot_fg_ring[OOT_FG_RING];
static uint64_t g_oot_fg_seq = 0;
static double g_oot_fg_last_ts = 0;
static _Atomic uint64_t g_oot_fg_displayed;
static _Atomic uint64_t g_oot_fg_slot_done[OOT_FG_RING];
static uint64_t g_oot_fg_slot_submitted[OOT_FG_RING];
static pthread_mutex_t g_oot_fg_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_oot_fg_cv = PTHREAD_COND_INITIALIZER;

static void oot_fg_gpu_note(double sec, NSUInteger w, NSUInteger h) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    static double v[300];
    static int n = 0;
    if (!(sec > 0 && sec < 1.0)) return;
    pthread_mutex_lock(&mu);
    v[n++] = sec * 1e3;
    if (n == 300) {
        for (int i = 1; i < 300; i++) {
            double x = v[i]; int j = i - 1;
            while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; j--; }
            v[j + 1] = x;
        }
        MLOG("frame generation (classic Metal 3): GPU time over 300 generated frames: p50 %.3f ms, p95 %.3f ms, max %.3f ms (%lux%lu)",
             v[149], v[284], v[299], (unsigned long)w, (unsigned long)h);
        n = 0;
    }
    pthread_mutex_unlock(&mu);
}

static id<MTLTexture> oot_fgw_tex(MTLPixelFormat f, NSUInteger w, NSUInteger h) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:w height:h mipmapped:NO];
    d.storageMode = MTLStorageModePrivate;
    d.hazardTrackingMode = MTLHazardTrackingModeTracked;
    d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    return [g_dev newTextureWithDescriptor:d];
}

static int oot_fgw_init(void) {
    if (g_oot_fgw_ok >= 0) return g_oot_fgw_ok;
    NSError *err = nil;
    id<MTLLibrary> lib = host_msl_lib(g_dev, nil, "fgwarp", &err);
    static const char *const fn[8] = {
        "fgw_luma0", "fgw_down2", "fgw_search", "fgw_median",
        "fgw_conf", "fgw_pin", "fgw_pick", "fgw_interp"
    };
    for (int i = 0; i < 8; i++) {
        id<MTLFunction> f = lib ? [lib newFunctionWithName:@(fn[i])] : nil;
        g_oot_fgw_ps[i] = f ? [g_dev newComputePipelineStateWithFunction:f error:&err] : nil;
        if (!g_oot_fgw_ps[i]) {
            MLOG("[RED] frame generation (classic Metal 3): missing %s pipeline (%s)",
                 fn[i], err ? err.localizedDescription.UTF8String : "no fgwarp lib");
            return g_oot_fgw_ok = 0;
        }
    }
    for (int i = 0; i < OOT_FG_RING; i++) {
        g_oot_fg_ring[i].params = [g_dev newBufferWithLength:sizeof(oot_fgw_params) * 8 options:MTLResourceStorageModeShared];
        if (!g_oot_fg_ring[i].params) return g_oot_fgw_ok = 0;
    }
    return g_oot_fgw_ok = 1;
}

static int oot_fgw_prepare(MTLPixelFormat fmt, NSUInteger w, NSUInteger h) {
    if (!oot_fgw_init()) return 0;
    if (!oot_fg_write_fmt(fmt) || w < 32 || h < 32) return 0;
    NSUInteger key[3] = {fmt, w, h};
    if (!memcmp(key, g_oot_fgw_key, sizeof key)) return g_oot_fgw_msel != nil;
    memcpy(g_oot_fgw_key, key, sizeof key);
    g_oot_fgw_msel = nil;
    uint64_t t0 = now_ns();
    NSUInteger lw = MAX((w + 3) / 4, 1), lh = MAX((h + 3) / 4, 1);
    for (int l = 0; l < OOT_FG_LEVELS; l++) {
        g_oot_fgw_lw[l] = lw;
        g_oot_fgw_lh[l] = lh;
        g_oot_fgw_mv[l] = oot_fgw_tex(MTLPixelFormatRG16Float, lw, lh);
        if (!g_oot_fgw_mv[l]) return 0;
        lw = MAX((lw + 1) / 2, 1);
        lh = MAX((lh + 1) / 2, 1);
    }
    int top = 0;
    while (top + 1 < OOT_FG_LEVELS && g_oot_fgw_lw[top + 1] >= 12 && g_oot_fgw_lh[top + 1] >= 8) top++;
    g_oot_fgw_mvt = oot_fgw_tex(MTLPixelFormatRG16Float, g_oot_fgw_lw[top], g_oot_fgw_lh[top]);
    g_oot_fgw_mvf = oot_fgw_tex(MTLPixelFormatRG16Float, g_oot_fgw_lw[0], g_oot_fgw_lh[0]);
    g_oot_fgw_mvp = oot_fgw_tex(MTLPixelFormatRG16Float, g_oot_fgw_lw[0], g_oot_fgw_lh[0]);
    g_oot_fgw_conf = oot_fgw_tex(MTLPixelFormatR16Float, g_oot_fgw_lw[0], g_oot_fgw_lh[0]);
    g_oot_fgw_msel = oot_fgw_tex(MTLPixelFormatRGBA32Float, MAX((w + 1) / 2, 1), MAX((h + 1) / 2, 1));
    if (!g_oot_fgw_mvt || !g_oot_fgw_mvf || !g_oot_fgw_mvp || !g_oot_fgw_conf || !g_oot_fgw_msel) {
        g_oot_fgw_msel = nil;
        return 0;
    }
    MLOG("frame generation (classic Metal 3): synthesizer %lux%lu fmt %lu (motion %lux%lu, pick %lux%lu) ready in %.1f ms",
         (unsigned long)w, (unsigned long)h, (unsigned long)fmt,
         (unsigned long)g_oot_fgw_lw[0], (unsigned long)g_oot_fgw_lh[0],
         (unsigned long)g_oot_fgw_msel.width, (unsigned long)g_oot_fgw_msel.height,
         (now_ns() - t0) / 1e6);
    return 1;
}

static void oot_fgw_disp(id<MTLComputeCommandEncoder> ce, int ps,
                         id<MTLTexture> t0, id<MTLTexture> t1, id<MTLTexture> t2,
                         id<MTLTexture> t3, id<MTLTexture> t4,
                         id<MTLBuffer> pbuf, int pi, NSUInteger w, NSUInteger h) {
    [ce setComputePipelineState:g_oot_fgw_ps[ps]];
    if (t0) [ce setTexture:t0 atIndex:0];
    if (t1) [ce setTexture:t1 atIndex:1];
    if (t2) [ce setTexture:t2 atIndex:2];
    if (t3) [ce setTexture:t3 atIndex:3];
    if (t4) [ce setTexture:t4 atIndex:4];
    if (pi >= 0 && pbuf) [ce setBuffer:pbuf offset:sizeof(oot_fgw_params) * (NSUInteger)pi atIndex:0];
    [ce dispatchThreads:MTLSizeMake(w, h, 1) threadsPerThreadgroup:MTLSizeMake(16, 8, 1)];
}

#if defined(DM_ZA_RETAINED_202_INPUTS) || defined(DM_CLASSIC_FRAMEGEN)
static void classic_fg_disable(int failed) {
    if (failed) {
        atomic_store(&g_classic_fg_failed, 1);
        atomic_store(&g_classic_fg_request, 0);
    }
    oot_fg_apply(0);
    if (!classic_fg_timing(0)) MLOG("[RED] frame generation: could not restore previous timing");
}

// Called after draining the classic command queue and drawable callbacks.
static void oot_fg_release(void) {
    for (int i = 0; i < OOT_FG_RING; i++) {
        oot_fg_slot *s = &g_oot_fg_ring[i];
        s->tex = s->gen = nil; s->params = nil; s->seq = 0;
        for (int j = 0; j < OOT_FG_LEVELS; j++) s->pyr[j] = nil;
    }
    for (int j = 0; j < OOT_FG_LEVELS; j++) g_oot_fgw_mv[j] = nil;
    for (int j = 0; j < 8; j++) g_oot_fgw_ps[j] = nil;
    g_oot_fgw_mvt = g_oot_fgw_mvf = g_oot_fgw_conf = g_oot_fgw_mvp = g_oot_fgw_msel = nil;
}
#endif

// Synthesize and present the halfway frame (N-0.5) before the real frame (N).
// Returns 1 if a halfway frame was scheduled on the layer (caller should present real frame with half_period),
// or 0 if no halfway frame was presented (warmup, pause/stall, or disabled).
static int oot_fg_present_halfway(CAMetalLayer *layer, id<MTLTexture> src, const int crop[4], double period, double *out_half_period) {
#if defined(DM_ZA_RETAINED_202_INPUTS) || defined(DM_CLASSIC_FRAMEGEN)
    static int waiting, without_display;
    static uint64_t last_displayed;
    if (atomic_load(&g_classic_fg_failed) || !atomic_load(&g_classic_fg_request)) {
        if (oot_fg_on()) classic_fg_disable(0);
        return 0;
    }
    if (!oot_fg_on()) {
        // The retained iOS package can have source-only host shaders. Keep
        // presenting at the old rate while the 8 pipelines compile. The
        // normal classic shutdown fence waits for this worker as well.
        static _Atomic int preparation;
        int status = atomic_load(&preparation);
        if (status == 0) {
            atomic_store(&preparation, 1);
            if (!classic_compile_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                @autoreleasepool { atomic_store(&preparation, oot_fgw_init() ? 2 : -1); }
            })) atomic_store(&preparation, -1);
            return 0;
        }
        if (status == 1) return 0;
        if (status < 0 || !classic_fg_timing(1)) { classic_fg_disable(1); return 0; }
        oot_fg_apply(1);
        waiting = 0;
        without_display = 0;
        last_displayed = atomic_load(&g_oot_fg_displayed);
    }
    int eligible = period >= 0.031 && period <= 0.035;
#if defined(DM_CLASSIC_FRAMEGEN) && !defined(DM_ZA_RETAINED_202_INPUTS)
    // Use the panel's actual limit. The game keeps its requested cadence.
    if (period >= 0.0155 && period <= 0.0175 && front_screen_max_fps() >= 120)
        eligible = 1;
#endif
    if (!eligible) {
        atomic_store(&g_oot_fg_reset_req, 1);
        if (++waiting >= 30) {
            MLOG("frame generation: unsupported source/display cadence, restoring original timing");
            atomic_store(&g_classic_fg_request, 0);
            classic_fg_disable(0);
        }
        return 0;
    }
    waiting = 0;
    // Count delivered midpoints, not just successful encodes. Revert when
    // the device cannot sustain any additional presentation at all.
    uint64_t displayed = atomic_load(&g_oot_fg_displayed);
    if (displayed != last_displayed || atomic_load(&g_oot_fg_reset_req)) without_display = 0;
    last_displayed = displayed;
    if (++without_display > 30) {
        MLOG("frame generation: no midpoint displayed, restoring original clock");
        classic_fg_disable(1);
        return 0;
    }
#endif
    if (!oot_fg_on() || !layer || !src
#ifndef DM_CLASSIC_FRAMEGEN
        || period <= 0.025
#endif
        ) {
        if (atomic_exchange_explicit(&g_oot_fg_reset_req, 0, memory_order_relaxed)) {
            g_oot_fg_last_ts = 0;
        }
        return 0;
    }
    if (atomic_exchange_explicit(&g_oot_fg_reset_req, 0, memory_order_relaxed)) {
        g_oot_fg_last_ts = 0;
        for (int i = 0; i < OOT_FG_RING; i++) g_oot_fg_ring[i].seq = 0;
    }
    NSUInteger cx = 0, cy = 0, cw = src.width, ch = src.height;
    if (crop && (crop[2] || crop[3])) {
        if (crop[0] < 0 || crop[1] < 0 || crop[2] <= 0 || crop[3] <= 0 ||
            (uint64_t)crop[0] + crop[2] > src.width || (uint64_t)crop[1] + crop[3] > src.height) return 0;
        cx = (NSUInteger)crop[0]; cy = (NSUInteger)crop[1]; cw = (NSUInteger)crop[2]; ch = (NSUInteger)crop[3];
    }
    id<MTLTexture> raw = present_raw_src(src);
    if (!raw || !oot_fgw_prepare(raw.pixelFormat, cw, ch)) {
#if defined(DM_ZA_RETAINED_202_INPUTS) || defined(DM_CLASSIC_FRAMEGEN)
        classic_fg_disable(1);
#endif
        return 0;
    }

    uint64_t seq = ++g_oot_fg_seq;
    int k = (int)(seq % OOT_FG_RING);
    int pk = (int)((seq + OOT_FG_RING - 1) % OOT_FG_RING);
    int p2k = (int)((seq + OOT_FG_RING - 2) % OOT_FG_RING);

    // Ensure previous GPU work using slot k's parameter buffer/textures has completed.
    if (g_oot_fg_slot_submitted[k]) {
        uint64_t want = g_oot_fg_slot_submitted[k];
        if (atomic_load_explicit(&g_oot_fg_slot_done[k], memory_order_acquire) < want) {
#if defined(DM_ZA_RETAINED_202_INPUTS) || defined(DM_CLASSIC_FRAMEGEN)
            // An optional midpoint must never hold up a real picture.
            atomic_store(&g_oot_fg_reset_req, 1);
            return 0;
#else
            pthread_mutex_lock(&g_oot_fg_mu);
            while (atomic_load_explicit(&g_oot_fg_slot_done[k], memory_order_acquire) < want)
                pthread_cond_wait(&g_oot_fg_cv, &g_oot_fg_mu);
            pthread_mutex_unlock(&g_oot_fg_mu);
#endif
        }
    }

    oot_fg_slot *cur = &g_oot_fg_ring[k];
    cur->seq = 0;   // A failed allocation or encoder must not become history.
    if (!cur->tex || cur->fmt != raw.pixelFormat || cur->w != cw || cur->h != ch) {
        cur->tex = oot_fgw_tex(raw.pixelFormat, cw, ch);
        cur->gen = oot_fgw_tex(raw.pixelFormat, cw, ch);
        for (int l = 0; l < OOT_FG_LEVELS; l++) cur->pyr[l] = oot_fgw_tex(MTLPixelFormatR16Float, g_oot_fgw_lw[l], g_oot_fgw_lh[l]);
        cur->fmt = raw.pixelFormat; cur->w = cw; cur->h = ch;
        for (int l = 0; l < OOT_FG_LEVELS; l++) {
            if (!cur->gen || !cur->pyr[l]) { cur->tex = nil; return 0; }
        }
        if (!cur->tex) return 0;
    }

    double now_ts = CACurrentMediaTime();
    double dt = g_oot_fg_last_ts > 0 ? (now_ts - g_oot_fg_last_ts) : 0;
    g_oot_fg_last_ts = now_ts;

    oot_fg_slot *prev = &g_oot_fg_ring[pk];
    oot_fg_slot *prev2 = &g_oot_fg_ring[p2k];
    int can_gen = (prev->seq && prev->seq + 1 == seq && prev->tex && prev->pyr[0] &&
                   prev->fmt == raw.pixelFormat && prev->w == cw && prev->h == ch &&
                   dt > 0.004 && dt < 0.120);

    id<MTLCommandBuffer> fcb = [g_q commandBuffer];
    if (!fcb) return 0;

    // 1. Copy cropped game frame into slot k's private texture
    id<MTLBlitCommandEncoder> blit = [fcb blitCommandEncoder];
    if (!blit) return 0;
    [blit copyFromTexture:raw sourceSlice:0 sourceLevel:0
             sourceOrigin:MTLOriginMake(cx, cy, 0) sourceSize:MTLSizeMake(cw, ch, 1)
                toTexture:cur->tex destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
    [blit endEncoding];

    // 2. Build 5-level luma pyramid + optional halfway frame synthesis in one compute encoder
    id<MTLComputeCommandEncoder> ce = [fcb computeCommandEncoder];
    if (!ce) return 0;
    oot_fgw_disp(ce, OOT_FGW_LUMA0, cur->tex, cur->pyr[0], nil, nil, nil, nil, -1, g_oot_fgw_lw[0], g_oot_fgw_lh[0]);
    for (int l = 1; l < OOT_FG_LEVELS; l++) {
        oot_fgw_disp(ce, OOT_FGW_DOWN2, cur->pyr[l - 1], cur->pyr[l], nil, nil, nil, nil, -1, g_oot_fgw_lw[l], g_oot_fgw_lh[l]);
    }

    int did_gen = 0;
    id<CAMetalDrawable> dr_gen = nil;
    if (can_gen) {
        int top = 0;
        while (top + 1 < OOT_FG_LEVELS && g_oot_fgw_lw[top + 1] >= 12 && g_oot_fgw_lh[top + 1] >= 8) top++;
        int r_top = (int)MIN(4, MAX((int)g_oot_fgw_lw[top] / 4, 2));
        oot_fgw_params *pp = cur->params.contents;
        for (int l = top; l >= 0; l--) {
            pp[l] = (oot_fgw_params){
                .R = l == top ? r_top : 1, .coarse = l != top, .patch = 1, .sub = l == 0,
                .lambda = 0.02f, .zbias = l == top ? 0.025f : 0.005f, .gx = 0, .gy = 0
            };
        }
        pp[6] = (oot_fgw_params){.R = 0, .coarse = 0, .patch = 0, .sub = 30, .lambda = 0.6f, .zbias = 1.2f, .gx = 0, .gy = 0};

        for (int l = top; l >= 0; l--) {
            id<MTLTexture> ctex = (l == top || l == top - 1) ? g_oot_fgw_mvt : g_oot_fgw_mv[l + 1];
            oot_fgw_disp(ce, OOT_FGW_SEARCH, cur->pyr[l], prev->pyr[l], ctex, g_oot_fgw_mv[l], nil, cur->params, l, g_oot_fgw_lw[l], g_oot_fgw_lh[l]);
            if (l == top && top > 0)
                oot_fgw_disp(ce, OOT_FGW_MEDIAN, g_oot_fgw_mv[l], g_oot_fgw_mvt, nil, nil, nil, nil, -1, g_oot_fgw_lw[l], g_oot_fgw_lh[l]);
        }
        oot_fgw_disp(ce, OOT_FGW_MEDIAN, g_oot_fgw_mv[0], g_oot_fgw_mvf, nil, nil, nil, nil, -1, g_oot_fgw_lw[0], g_oot_fgw_lh[0]);
        oot_fgw_disp(ce, OOT_FGW_CONF, cur->pyr[0], prev->pyr[0], g_oot_fgw_mvf, g_oot_fgw_conf, nil, cur->params, 6, g_oot_fgw_lw[0], g_oot_fgw_lh[0]);
        oot_fgw_disp(ce, OOT_FGW_PIN, g_oot_fgw_mvf, g_oot_fgw_conf, g_oot_fgw_mvp, nil, nil, nil, -1, g_oot_fgw_lw[0], g_oot_fgw_lh[0]);
        id<MTLTexture> p2_tex = (prev2->seq && prev2->seq + 2 == seq && prev2->tex && prev2->fmt == raw.pixelFormat && prev2->w == cw && prev2->h == ch) ? prev2->tex : prev->tex;
        oot_fgw_disp(ce, OOT_FGW_PICK, prev->tex, cur->tex, g_oot_fgw_mvp, g_oot_fgw_msel, nil, cur->params, 6, g_oot_fgw_msel.width, g_oot_fgw_msel.height);
        oot_fgw_disp(ce, OOT_FGW_INTERP, prev->tex, cur->tex, g_oot_fgw_msel, cur->gen, p2_tex, nil, -1, cw, ch);
        did_gen = 1;
    }
    [ce endEncoding];

    int presented = 0;
    double half_p = fmax(period * 0.5 - 0.001, 0.0150);
#ifdef DM_CLASSIC_FRAMEGEN
    if (period < 0.025) half_p = period * 0.5 - 0.0004;
#endif
    if (did_gen) {
        dr_gen = [layer nextDrawable];
        if (dr_gen && present_encode_m4(fcb, cur->gen, dr_gen.texture, NULL, 3 + k)) {
            presented = 1;
#if !TARGET_OS_SIMULATOR
            [dr_gen addPresentedHandler:classic_track_drawable(^(id<MTLDrawable> d) {
                if (d.presentedTime > 0) atomic_fetch_add(&g_oot_fg_displayed, 1);
            })];
#endif
            [fcb addScheduledHandler:classic_track_command(^(id<MTLCommandBuffer> scheduled) {
                (void)scheduled;
#if TARGET_OS_SIMULATOR
                [dr_gen present];
#else
                [dr_gen presentAfterMinimumDuration:half_p];
#endif
            })];
        }
    }

    int slot_idx = k;
    uint64_t done_seq = seq;
    NSUInteger log_w = cw, log_h = ch;
    int log_gen = presented;
    [fcb addCompletedHandler:classic_track_command(^(id<MTLCommandBuffer> c) {
#if defined(DM_ZA_RETAINED_202_INPUTS) || defined(DM_CLASSIC_FRAMEGEN)
        if (c.error) {
            MLOG("[RED] frame generation failed: %s", c.error.localizedDescription.UTF8String);
            atomic_store(&g_classic_fg_failed, 1);
        }
#endif
        if (log_gen && c.GPUEndTime > c.GPUStartTime) oot_fg_gpu_note(c.GPUEndTime - c.GPUStartTime, log_w, log_h);
        pthread_mutex_lock(&g_oot_fg_mu);
        atomic_store_explicit(&g_oot_fg_slot_done[slot_idx], done_seq, memory_order_release);
        pthread_cond_broadcast(&g_oot_fg_cv);
        pthread_mutex_unlock(&g_oot_fg_mu);
    })];
    g_oot_fg_slot_submitted[k] = seq;
    [fcb commit];
    cur->seq = seq;

    if (presented) {
        if (out_half_period) *out_half_period = half_p;
        return 1;
    }
    return 0;
}
