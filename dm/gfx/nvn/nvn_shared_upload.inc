// CPU uploads need shared memory. Reuse the three upload completion gates,
// never the private deswizzle buffers. Only the first recurring transfer in
// each batch can take its slot. All other uploads retire on completion.
static id<MTLBuffer> g_cpu_upload[sizeof g_up_alloc_busy / sizeof g_up_alloc_busy[0]];
static bool g_cpu_upload_taken;
static uint64_t g_cpu_upload_hits, g_cpu_upload_bytes;

static id<MTLBuffer> up_cpu_stage(size_t bytes, int recurring) {
    const bool pool = recurring && !g_cpu_upload_taken && bytes <= 4u * 1024u * 1024u;
    id<MTLBuffer> old = pool ? g_cpu_upload[g_up_cur_slot] : nil;
    if (old && old.length >= bytes) {
        g_cpu_upload_taken = true;
        g_cpu_upload_bytes += bytes;
        if (++g_cpu_upload_hits == 1 || !(g_cpu_upload_hits % 2048))
            MLOG("shared upload reuse: %llu allocations, %llu MiB avoided",
                 (unsigned long long)g_cpu_upload_hits, (unsigned long long)(g_cpu_upload_bytes >> 20));
        return old;
    }
    id<MTLBuffer> buffer = [g_dev newBufferWithLength:bytes options:MTLResourceStorageModeShared];
    if (!buffer) return nil;
    res_add(buffer);
    if (pool) {
        // up_begin waited for completion before selecting g_up_cur_slot.
        // No earlier transfer in this batch can still refer to old.
        if (old) res_remove(old);
        g_cpu_upload_taken = true;
        g_cpu_upload[g_up_cur_slot] = buffer;
    } else [g_up_keep addObject:buffer];
    return buffer;
}

static void __attribute__((unused)) up_cpu_drop(void) {
    for (size_t i = 0; i < sizeof g_cpu_upload / sizeof g_cpu_upload[0]; ++i)
        g_cpu_upload[i] = nil;
    g_cpu_upload_hits = g_cpu_upload_bytes = 0;
    g_cpu_upload_taken = false;
}
