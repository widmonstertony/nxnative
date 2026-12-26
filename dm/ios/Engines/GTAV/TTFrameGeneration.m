// Embedded GTA runs on a separate Metal queue. The renderer thread calls
// TTGMidpoint after submitting the source and before taking the real drawable.
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <stdatomic.h>
#include <pthread.h>
#include <stdio.h>

static id<MTLDevice> g_dev;
static id<MTLCommandQueue> g_q;
static id<MTLRenderPipelineState> blit;
static _Atomic int refresh;
static int front_screen_max_fps(void) { return atomic_load(&refresh); }
static uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static int classic_compile_async(dispatch_queue_t queue, dispatch_block_t work) {
    dispatch_async(queue, work);
    return 1;
}
static id<MTLLibrary> host_msl_lib(id<MTLDevice> dev, id unused, const char *name, NSError **err) {
    NSString *code =
#include "TTFrameWarp.inc"
    ;
    return [dev newLibraryWithSource:code options:nil error:err];
}
static id<MTLTexture> present_raw_src(id<MTLTexture> src) { return src; }
static int present_encode_m4(id<MTLCommandBuffer> cb, id<MTLTexture> src, id<MTLTexture> target,
                             const int *crop, int slot) {
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = target;
    rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
    if (!e) return 0;
    [e setRenderPipelineState:blit];
    [e setFragmentTexture:src atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
    return 1;
}

#define DM_CLASSIC_FRAMEGEN 1
#define MLOG(...) fprintf(stderr, __VA_ARGS__), fputc('\n', stderr)
#define classic_track_command(b) (b)
// Report actual display times to the port's existing on-glass FPS counter.
// The simulation counter continues to count just the original frames.
extern void TTGNoteShown(double at);
static MTLDrawablePresentedHandler TTGTrackDrawable(MTLDrawablePresentedHandler handler) {
    return ^(id<MTLDrawable> drawable) {
        handler(drawable);
        TTGNoteShown(drawable.presentedTime);
    };
}
#define classic_track_drawable(b) TTGTrackDrawable(b)
#define mtl_set_framegen TTGRequestFrame
#define mtl_get_framegen TTGActiveFrame
#include "TTFrameSynthesis.inc"

// This host has its own simulation clock. Only interpolate its explicit
// 30 fps mode. A 40 fps or unlimited session must keep its own pacing.
void TTGSetFrameGeneration(int enabled, int hz) {
    atomic_store(&refresh, hz);
    mtl_set_framegen(enabled);
}
int TTGWantsFrame(void) {
    return atomic_load(&g_classic_fg_request) || oot_fg_on();
}
int TTGFrameAvailable(void) { return !atomic_load(&g_classic_fg_failed); }
double TTGMidpoint(id<MTLCommandQueue> queue, id<MTLRenderPipelineState> pipeline,
                   CAMetalLayer *layer, id<MTLTexture> picture) {
    if (!queue || !pipeline || !picture || !layer || (g_q && queue != g_q)) return 0;
    if (!g_q) { g_q = queue; g_dev = queue.device; }
    blit = pipeline;
    double half = 0;
    // Screen-size MetalFX outputs can be much larger than the source.
    // Keep the three history slots within the budget of a 1080p source.
    if (picture.width * picture.height > 1920u * 1080u || picture.sampleCount != 1 ||
        picture.textureType != MTLTextureType2D || picture.framebufferOnly) {
        classic_fg_disable(1);
        return 0;
    }
    return oot_fg_present_halfway(layer, picture, NULL, 1.0/30.0, &half) ? half : 0;
}
