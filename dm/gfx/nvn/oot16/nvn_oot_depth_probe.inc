// Read a bounded set of samples from the depth copy and its first opaque use.
// Deliberately inactive unless the exact game opts into the capture.
static uint64_t g_oot_probe_copied_serial, g_oot_probe_copied_frame, g_oot_probe_finished_frame;
static unsigned g_oot_depth_probes;
static uint64_t g_oot_depth_from, g_oot_scene_color_frame = UINT64_MAX;
static uint64_t g_oot_scene_entered_frame = UINT64_MAX;

static bool oot_has_depth_probe(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *value = getenv("DM_NVN_OOT_DEPTH_PROBE");
        enabled = oot_raw_game() && value != NULL;
        const char *from = getenv("DM_NVN_OOT_DEPTH_FROM");
        g_oot_depth_from = from ? strtoull(from, NULL, 10) : 0;
    }
    return enabled;
}

static void oot_depth_probe(id<MTLTexture> texture, const char *phase, uint64_t serial,
                            bool pending_clear) {
    if (!texture || texture.textureType != MTLTextureType2D || texture.sampleCount != 1 ||
        texture.pixelFormat != MTLPixelFormatDepth32Float ||
        !(texture.usage & MTLTextureUsageShaderRead) || !g_commit_blocks)
        return;

    static id<MTLComputePipelineState> pipeline;
    static bool tried;
    if (!tried) {
        tried = true;
        NSString *metal = @"#include <metal_stdlib>\nusing namespace metal;\n"
            "kernel void oot_depth(depth2d<float,access::read> tex [[texture(0)]], "
            "device float *out [[buffer(0)]], uint2 xy [[thread_position_in_grid]]) {"
            " uint2 p=(2u*xy+1u)*uint2(tex.get_width(),tex.get_height())/16u;"
            " out[xy.y*8u+xy.x]=tex.read(p); }";
        MTLCompileOptions *options = [MTLCompileOptions new];
        options.languageVersion = MTLLanguageVersion3_0;
        NSError *error = nil;
        id<MTLLibrary> lib = [g_dev newLibraryWithSource:metal options:options error:&error];
        id<MTLFunction> function = [lib newFunctionWithName:@"oot_depth"];
        if (function) pipeline = [g_dev newComputePipelineStateWithFunction:function error:&error];
        if (!pipeline) MLOG("[RED] Could not build Ocarina depth probe: %s", error.localizedDescription.UTF8String);
    }
    if (!pipeline) return;

    rp_end();
    if (g_blit) { enc_b_end(g_blit); g_blit = nil; }
    id<MTLBuffer> result = [g_dev newBufferWithLength:64*sizeof(float) options:MTLResourceStorageModeShared];
    if (!result) return;
    for (unsigned i = 0; i < 64; ++i) ((float *)result.contents)[i] = -1.f;
    id<MTLComputeCommandEncoder> encoder = pg_compute();
    encoder.label = @"Ocarina depth probe";
    enc_c_pso(encoder, pipeline);
    [encoder setBuffer:result offset:0 atIndex:0];
    [encoder setTexture:texture atIndex:0];
    enc_c_dispatch(encoder, MTLSizeMake(1,1,1), MTLSizeMake(8,8,1));
    enc_c_end(encoder);
    uint64_t frame = atomic_load(&g_cur_frame), pass = g_stat_pass;
    [g_commit_blocks addObject:^{
        const float *samples = result.contents;
        float low = 1.f, high = 0.f;
        unsigned finite = 0, written = 0;
        for (unsigned i = 0; i < 64; ++i) {
            float value = samples[i];
            if (!(value >= 0.f && value <= 1.f)) continue;
            finite++;
            written += value < 0.99999f;
            low = fminf(low, value);
            high = fmaxf(high, value);
        }
        MLOG("Ocarina depth probe %s frame %llu pass %llu texture %llu pending-clear %d: %u/64 valid, %u drawn, min %.6f, max %.6f",
             phase, (unsigned long long)frame, (unsigned long long)pass, (unsigned long long)serial,
             pending_clear, finite, written, low, high);
    }];
}
