// Opt-in companion for the 1.4.3 FR module in the retained 60.577 host.
// Link only into that game. The native adaptive host controls its own page.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <CommonCrypto/CommonDigest.h>
#include <stdio.h>
#include <string.h>
#include "../../../gfx/nvn/legacy/nvn_scene_scale.h"

#ifndef TT_SCENE_OFFSET
#error "Use the verified frame-step layout from tonton_retained_scene.py"
#endif
extern unsigned char sceneImage[] __asm("section$start$__TEXT$__dmmainimg");
__attribute__((visibility("default"),used)) const unsigned char dm_game_image_marker = 1;

static NSString *gameRoot(void) {
    NSURL *docs = [NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory
                                                       inDomains:NSUserDomainMask].firstObject;
    return [docs.path stringByAppendingPathComponent:@"Games/0100f2c0115b6000"];
}

// Match the retained host's exact non-point transform and compiler options.
// Filling Metal's source cache here preserves the original point/TF program.
static void warmJump(NSString *root) {
    NSString *path = [root stringByAppendingPathComponent:
        @"Resources/msl/b-a3a5cfdab59c/nonpoint-v1/2ea963eaa70441f9_b.metal"];
    NSString *src = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:NULL];
    src = [src stringByReplacingOccurrencesOfString:@"[[point_size]]"
                                        withString:@"[[user(dm_unused_point_size)]]"];
    NSData *bytes = [src dataUsingEncoding:NSUTF8StringEncoding];
    if (!bytes.length || bytes.length > 1024 * 1024) return;
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(bytes.bytes, (CC_LONG)bytes.length, hash);
    if (memcmp(hash, TT_JUMP_DIGEST, sizeof hash)) return;
    MTLCompileOptions *opts = [MTLCompileOptions new];
    opts.languageVersion = MTLLanguageVersion3_0;
    opts.preserveInvariance = YES;
    opts.fastMathEnabled = NO;
    NSError *err = nil;
    static id<MTLLibrary> lib;
    lib = [MTLCreateSystemDefaultDevice() newLibraryWithSource:src options:opts error:&err];
    fprintf(stderr, "[scene] jump warm-up %s\n", lib ? "ready" : err.localizedDescription.UTF8String ?: "failed");
}

// This host reports GPU percentiles once per 300 presented frames. Consume
// only a fresh complete record. Do no per-draw work or synchronous GPU waits.
static BOOL sample(NSString *log, unsigned long long *last, double *p95) {
    FILE *f = fopen(log.fileSystemRepresentation, "r");
    if (!f) return NO;
    char tail[32769];
    if (fseek(f, 0, SEEK_END)) { fclose(f); return NO; }
    long end = ftell(f);
    if (end < 0 || fseek(f, end > 32768 ? end - 32768 : 0, SEEK_SET)) { fclose(f); return NO; }
    tail[fread(tail, 1, sizeof tail - 1, f)] = 0;
    fclose(f);
    BOOL fresh = NO;
    for (char *s = tail, *e; (e = strchr(s, '\n')); s = e + 1) {
        *e = 0;
        unsigned long long frame;
        if (sscanf(s, "[dm] [nvn] timing up to frame %llu:", &frame) != 1 || frame <= *last) continue;
        char *gpu = strstr(s, "GPU p50 ");
        double value;
        if (!gpu || sscanf(gpu, "GPU p50 %*f / p95 %lf", &value) != 1 || !(value > 0)) continue;
        *p95 = value;
        *last = frame;
        fresh = YES;
    }
    return fresh;
}

static void startPacing(NSString *root) {
    NSString *log = [root stringByAppendingPathComponent:@"UserData/log.txt"];
    uint8_t *page = sceneImage + TT_SCENE_OFFSET;
    __block unsigned long long last = 0;
    __block int level = 2, hot = 0, cool = 0;
    __block unsigned misses = 0;
    [NSTimer scheduledTimerWithTimeInterval:5 repeats:YES block:^(NSTimer *timer) {
        const char *opt = getenv("DM_TOTK_M2");
        if (!opt || strcmp(opt, "1")) { [timer invalidate]; return; }
        double gpu = 0;
        if (!sample(log, &last, &gpu)) {
            if (++misses > 24) [timer invalidate];
            return;
        }
        misses = 0;
        if (last < 1200 || __atomic_load_n((uint32_t *)(page + 4), __ATOMIC_RELAXED) ||
            __atomic_load_n((uint32_t *)(page + 0x24), __ATOMIC_RELAXED) ||
            !__atomic_load_n((uint64_t *)(page + 0x30), __ATOMIC_RELAXED)) return;
        float expected = nvn_scene_scale_value(level);
        uint32_t old;
        memcpy(&old, &expected, sizeof old);
        if (__atomic_load_n((uint32_t *)(page + 0x10), __ATOMIC_RELAXED) != old) {
            [timer invalidate]; return; // another profile owns the scene size
        }
        NSInteger heat = NSProcessInfo.processInfo.thermalState;
        int next = level;
        if (heat >= NSProcessInfoThermalStateSerious) next = 0;
        else if (heat || gpu > 16.67) {
            cool = 0;
            if (++hot >= (heat ? 2 : 4) && level > 0) next--;
        } else {
            hot = 0;
            if (gpu >= 13.5) cool = 0;
            else if (++cool >= 8 && level < 2) next++;
        }
        if (next == level) return;
        float value = nvn_scene_scale_value(next);
        uint32_t bits;
        memcpy(&bits, &value, sizeof bits);
        if (!__atomic_compare_exchange_n((uint32_t *)(page + 0x10), &old, bits, 0,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED)) { [timer invalidate]; return; }
        level = next;
        hot = cool = 0;
        fprintf(stderr, "[scene] frame %llu scale %.2f GPU p95 %.2f heat %ld\n",
                last, value, gpu, (long)heat);
    }];
}

__attribute__((constructor)) static void setupScene(void) {
    dispatch_async(dispatch_get_main_queue(), ^{
        const char *enabled = getenv("DM_TOTK_M2");
        const char *scale = getenv("DM_RENDER_SCALE");
        if (!enabled || strcmp(enabled, "1") || !scale || strcmp(scale, "0.72")) return;
        NSString *root = gameRoot();
        fprintf(stderr, "[scene] M2 retained controller active\n");
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ warmJump(root); });
        startPacing(root);
    });
}
