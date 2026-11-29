// Hash-bound companions for frozen compute libraries exceeding device-local
// threadgroup memory. Each workgroup receives its own device-memory slice.
#pragma once
static id<MTLLibrary> legacy_threadgroup_spill_library(NSString *key,
        id<MTLLibrary> original, uint32_t *bytes, NSError **error) {
    NSString *root = [g_msl_dir stringByAppendingPathComponent:@"tg-spill-v1"];
    NSData *data = [NSData dataWithContentsOfFile:[root stringByAppendingPathComponent:@"manifest.json"]];
    NSDictionary *manifest = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
    NSDictionary *record = manifest[@"shaders"][key];
    if (!record) return original;
    NSData *base = [NSData dataWithContentsOfFile:[g_msl_dir stringByAppendingPathComponent:[key stringByAppendingString:@".metallib"]] options:NSDataReadingMappedIfSafe error:nil];
    NSString *path = [root stringByAppendingPathComponent:[key stringByAppendingString:@".metallib"]];
    NSData *variant = [NSData dataWithContentsOfFile:path options:NSDataReadingMappedIfSafe error:nil];
    uint64_t size = [record[@"bytes_per_group"] unsignedLongLongValue];
    BOOL valid = [manifest[@"schema"] isEqual:@1] &&
        [manifest[@"chain"] isEqual:@(TONTON_SHADER_CHAIN)] &&
        [manifest[@"kind"] isEqual:@"unique-workgroup-device-scratch-v1"] &&
        [record[@"buffer_index"] isEqual:@30] && size && size <= UINT32_MAX && !(size & 15) &&
        [record[@"original_library_sha256"] isEqual:nonpoint_digest(base)] &&
        [record[@"variant_library_sha256"] isEqual:nonpoint_digest(variant)];
    if (!valid) {
        if (error) *error = [NSError errorWithDomain:@"NVNThreadgroupSpill" code:1
            userInfo:@{NSLocalizedDescriptionKey:@"Mismatched threadgroup scratch companion or base library"}];
        return nil;
    }
    if (size <= g_dev.maxThreadgroupMemoryLength) return original;
    id<MTLLibrary> library = lib_from_file(path, error);
    if (library) *bytes = (uint32_t)size;
    return library;
}

static size_t legacy_threadgroup_spill_size(uint32_t bytes, int x, int y, int z, NSUInteger limit) {
    if (x <= 0 || y <= 0 || z <= 0) return 0;
    uint64_t xy = (uint64_t)(unsigned)x * (unsigned)y;
    if (!bytes || xy > UINT64_MAX / (unsigned)z || xy * (unsigned)z > SIZE_MAX / bytes)
        MDIE("[RED] Threadgroup scratch dispatch size overflows");
    size_t size = (size_t)(xy * (unsigned)z) * bytes;
    if (size > limit) MDIE("[RED] Threadgroup scratch dispatch needs %zu bytes, exceeding device buffer limit %lu", size, (unsigned long)limit);
    return size;
}
