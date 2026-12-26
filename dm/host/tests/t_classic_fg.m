// Offscreen regression for the two classic Metal presenters. Build once with
// DM_ZA_RETAINED_202_INPUTS and once with DM_CLASSIC_FRAMEGEN. Link host_msl.m
// with the matching generated host_msl_gen.h and Metal, QuartzCore, Foundation.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <stdatomic.h>
#include <assert.h>
#include <pthread.h>
#include "host_msl.h"

#define MLOG(...) fprintf(stderr, __VA_ARGS__), fputc('\n', stderr)
#define classic_track_command(b) (b)
#define classic_track_drawable(b) (b)
static id<MTLDevice> g_dev;
static id<MTLCommandQueue> g_q;
static dispatch_group_t group;
static uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static id<MTLTexture> present_raw_src(id<MTLTexture> src) { return src; }
static int present_encode_m4(id<MTLCommandBuffer> cb, id<MTLTexture> src, id<MTLTexture> dst, const int *crop, int slot) {
    abort();  // The test layer intentionally supplies no drawable.
}
static int classic_compile_async(dispatch_queue_t q, dispatch_block_t work) {
    dispatch_group_async(group, q, work);
    return 1;
}
static int timing, maximum = 60;
int front_screen_max_fps(void) { return maximum; }
int dm_za_framegen_ready(void) { return 1; }
int dm_za_framegen_timing(int on) { timing = on; return 1; }
@interface NoDrawable : NSObject
@end
@implementation NoDrawable
- (id<CAMetalDrawable>)nextDrawable { return nil; }
@end
#include "oot16/nvn_fg_legacy.inc"

enum { W = 1280, H = 720, SW = 1920, SH = 1080 };
static uint32_t pixels[SH][SW];
static void finish(id<MTLCommandBuffer> cb) {
    [cb commit];
    [cb waitUntilCompleted];
    assert(!cb.error && !atomic_load(&g_classic_fg_failed));
}

int main(void) {
    @autoreleasepool {
        group = dispatch_group_create();
        g_dev = MTLCreateSystemDefaultDevice();
        if (!g_dev) return 77;
        g_q = [g_dev newCommandQueue];
        CAMetalLayer *layer = (id)[NoDrawable new];
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                    width:SW height:SH mipmapped:NO];
        d.storageMode = MTLStorageModeShared;
        id<MTLTexture> src = [g_dev newTextureWithDescriptor:d];
        id<MTLBuffer> out = [g_dev newBufferWithLength:W*H*4 options:MTLResourceStorageModeShared];
        int crop[4] = {0, 0, W, H};
        double half = 0;
        mtl_set_framegen(1);
        oot_fg_present_halfway(layer, src, crop, 1./60, &half);
        assert(!timing && !g_oot_fg_seq);
        assert(dispatch_group_wait(group, dispatch_time(DISPATCH_TIME_NOW, 5*NSEC_PER_SEC)) == 0);
        oot_fg_present_halfway(layer, src, crop, 1./60, &half);
        assert(mtl_get_framegen() && !g_oot_fg_seq);
#ifdef DM_ZA_RETAINED_202_INPUTS
        assert(timing);
        const double period = 1./30;
#else
        assert(!timing);
        maximum = 120;
        const double period = 1./60;
#endif
        // One moving square and one stationary HUD element. Check six
        // midpoints so all three history slots are reused at least once.
        for (int i = 0; i < 7; i++) @autoreleasepool {
            int x0 = 200 + i*16;
            for (int y = 288; y < 352; y++) for (int x = 0; x < W; x++)
                pixels[y][x] = ((x >= x0 && x < x0+64) || (x >= 920 && x < 984)) ? 0xffffffff : 0xff000000;
            [src replaceRegion:MTLRegionMake2D(0, 0, SW, SH) mipmapLevel:0 withBytes:pixels bytesPerRow:SW*4];
            if (i) g_oot_fg_last_ts = CACurrentMediaTime() - period;
            oot_fg_present_halfway(layer, src, crop, period, &half);
            assert(g_oot_fg_seq == i+1);
            oot_fg_slot *slot = &g_oot_fg_ring[g_oot_fg_seq % OOT_FG_RING];
            assert(slot->w == W && slot->h == H);
            id<MTLCommandBuffer> cb = [g_q commandBuffer];
            if (!i) { finish(cb); continue; }
            id<MTLBlitCommandEncoder> enc = [cb blitCommandEncoder];
            [enc copyFromTexture:slot->gen sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                      sourceSize:MTLSizeMake(W,H,1) toBuffer:out destinationOffset:0
                      destinationBytesPerRow:W*4 destinationBytesPerImage:W*H*4];
            [enc endEncoding];
            finish(cb);
            uint32_t *px = out.contents;
            double sum[2] = {0}, weight[2] = {0};
            for (int y = 292; y < 348; y++) for (int x = 0; x < W; x++) {
                int k = x >= 600;
                double v = px[y*W+x] & 255;
                weight[k] += v;
                sum[k] += v*x;
            }
            assert(weight[0] && weight[1]);
            assert(fabs(sum[0]/weight[0] - x0 - 23.5) < 2.0);
            assert(fabs(sum[1]/weight[1] - 951.5) < 0.5);
        }
        mtl_set_framegen(0);
        oot_fg_present_halfway(layer, src, crop, period, &half);
        assert(!timing && !mtl_get_framegen());
        maximum = 60;
        mtl_set_framegen(1);
        for (int j = 0; j < 30; j++) oot_fg_present_halfway(layer, src, crop, 1./60, &half);
        assert(!timing && !mtl_get_framegen());
        mtl_set_framegen(1);
        for (int j = 0; j < 31; j++) {
            oot_fg_present_halfway(layer, src, crop, 1./30, &half);
            id<MTLCommandBuffer> cb = [g_q commandBuffer];
            [cb commit];
            [cb waitUntilCompleted];
        }
        assert(!timing && !mtl_get_framegen() && atomic_load(&g_classic_fg_failed));
        oot_fg_release();
    }
    return 0;
}
