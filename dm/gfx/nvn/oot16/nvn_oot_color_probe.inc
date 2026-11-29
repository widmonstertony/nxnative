// An opt-in sample records the linear scene entering the guest upscale and
// the color returned before the HUD. The images themselves stay unmodified.
static int oot_color_probe_enabled(void) {
    static int enabled = -1;
    if (enabled < 0) enabled = oot_raw_game() && getenv("DM_NVN_OOT_COLOR_PROBE") != NULL;
    return enabled;
}

static uint64_t g_oot_color_probe_frame;

static void oot_color_probe(id<MTLTexture> texture, const char *phase) {
    if (!texture || texture.textureType != MTLTextureType2D || texture.sampleCount != 1 ||
        texture.pixelFormat != MTLPixelFormatRG11B10Float || !g_commit_blocks)
        return;

    static id<MTLComputePipelineState> pipeline;
    if (!pipeline) {
        NSString *metal = @"#include <metal_stdlib>\nusing namespace metal;\n"
            "kernel void oot_color(texture2d<float,access::read> tex [[texture(0)]], "
            "device float* result [[buffer(0)]], uint2 xy [[thread_position_in_grid]]) {"
            " uint2 pos=(2u*xy+1u)*uint2(tex.get_width(),tex.get_height())/16u;"
            " float3 rgb=tex.read(pos).rgb;"
            " result[xy.y*8u+xy.x]=max(rgb.r,max(rgb.g,rgb.b)); }";
        NSError *error = nil;
        id<MTLLibrary> lib = [g_dev newLibraryWithSource:metal options:nil error:&error];
        id<MTLFunction> function = [lib newFunctionWithName:@"oot_color"];
        if (function) pipeline = [g_dev newComputePipelineStateWithFunction:function error:&error];
        if (!pipeline) MDIE("Ocarina color probe pipeline: %s", error.localizedDescription.UTF8String);
    }

    rp_end();
    if (g_blit) { enc_b_end(g_blit); g_blit = nil; }
    id<MTLBuffer> result = [g_dev newBufferWithLength:64*sizeof(float) options:MTLResourceStorageModeShared];
    if (!result) return;
    id<MTLComputeCommandEncoder> encoder = pg_compute();
    encoder.label = @"Ocarina color probe";
    enc_c_pso(encoder, pipeline);
    [encoder setBuffer:result offset:0 atIndex:0];
    [encoder setTexture:texture atIndex:0];
    enc_c_dispatch(encoder, MTLSizeMake(1,1,1), MTLSizeMake(8,8,1));
    enc_c_end(encoder);
    uint64_t frame = atomic_load(&g_cur_frame);
    NSUInteger width = texture.width, height = texture.height;
    [g_commit_blocks addObject:^{
        const float *samples = result.contents;
        float maximum = 0, mean = 0;
        unsigned finite = 0, colored = 0;
        for (unsigned i = 0; i < 64; i++) {
            float value = samples[i];
            if (!isfinite(value)) continue;
            finite++;
            colored += value > 0.002f;
            mean += value;
            maximum = fmaxf(maximum, value);
        }
        MLOG("Ocarina %s probe frame %llu, %lux%lu: %u/64 finite, %u colored, mean %.5f, peak %.5f",
             phase, (unsigned long long)frame, (unsigned long)width, (unsigned long)height,
             finite, colored, finite ? mean / finite : 0, maximum);
    }];
}
