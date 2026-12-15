// clang -fobjc-arc -framework Foundation -framework Metal t_shared_upload.m -o /tmp/t_shared_upload
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <assert.h>
#include <stdatomic.h>
static id<MTLDevice> g_dev;
static _Atomic int g_up_alloc_busy[3];
static unsigned g_up_cur_slot;
static NSMutableArray *g_up_keep;
static int added, removed;
#define MLOG(...) ((void)0)
static void res_add(id<MTLBuffer> b) { assert(b); added++; }
static void res_remove(id<MTLBuffer> b) { assert(b); removed++; }
#include "../nvn/nvn_shared_upload.inc"

int main(void) { @autoreleasepool {
    g_dev = MTLCreateSystemDefaultDevice();
    if (!g_dev) return 77;
    id<MTLCommandQueue> queue = [g_dev newCommandQueue];
    id<MTLBuffer> result = [g_dev newBufferWithLength:48 * 256 options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> owners[3] = {};
    g_up_keep = [NSMutableArray array];
    for (unsigned i = 0; i < 48; ++i) {
        unsigned s = g_up_cur_slot = i % 3;
        [owners[s] waitUntilCompleted];
        if (owners[s]) assert(owners[s].status == MTLCommandBufferStatusCompleted);
        assert(!atomic_exchange(&g_up_alloc_busy[s], 1));
        g_cpu_upload_taken = false;
        id<MTLBuffer> a = up_cpu_stage(i < 6 ? 256 : 512, 1);
        id<MTLBuffer> b = up_cpu_stage(256, 1);
        assert(a && a != b && [g_up_keep containsObject:b]);
        assert(a == g_cpu_upload[s] && a != g_cpu_upload[(s + 1) % 3]);
        memset(a.contents, i + 1, 256);
        memset(b.contents, 0xff, 256);
        id<MTLCommandBuffer> cb = owners[s] = [queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        [blit copyFromBuffer:a sourceOffset:0 toBuffer:result destinationOffset:i * 256 size:256];
        [blit endEncoding];
        [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
            atomic_store(&g_up_alloc_busy[s], 0);
        }];
        [cb commit];
        [g_up_keep removeAllObjects];
    }
    for (int i = 0; i < 3; i++) [owners[i] waitUntilCompleted];
    for (int i = 0; i < 48 * 256; ++i) assert(((uint8_t *)result.contents)[i] == i / 256 + 1);
    assert(g_cpu_upload_hits == 42 && added == 54 && removed == 3);
    g_cpu_upload_taken = false;
    assert(up_cpu_stage(256, 0) != g_cpu_upload[g_up_cur_slot]);
    assert(up_cpu_stage(4194305, 1) != g_cpu_upload[g_up_cur_slot]);
    assert(!g_cpu_upload_taken);
    up_cpu_drop();
    assert(!g_cpu_upload[0] && !g_cpu_upload[1] && !g_cpu_upload[2]);
    puts("48 uploads, 42 reuses, slot isolation, growth, overflow and teardown passed");
    return 0;
} }
