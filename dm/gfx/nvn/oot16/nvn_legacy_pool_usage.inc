// A descriptor snapshot is immutable and the same indirect textures are used
// by every draw which binds it. Declare them once per encoder and stage.
typedef struct {
    const void *table;
    uint64_t epoch;
    MTLRenderStages stages;
} legacy_pool_declaration;
static legacy_pool_declaration legacy_declared_pools[1024];

static void legacy_declare_pool_batch(id<MTLCommandEncoder> encoder,
        const id<MTLResource> __unsafe_unretained *resources, NSUInteger count,
        bool compute, uint64_t access) {
    MTLResourceUsage usage = (uint32_t)access;
    if (!compute) oot_sample_heap_note_stages((MTLRenderStages)(access >> 32));
    if (compute) {
        [(id<MTLComputeCommandEncoder>)encoder useResources:resources count:count usage:usage];
    } else {
        [(id<MTLRenderCommandEncoder>)encoder useResources:resources count:count
            usage:usage stages:(MTLRenderStages)(access >> 32)];
    }
    g_legacy_use_calls += count;
}

static void legacy_use_pool_textures(id<MTLCommandEncoder> en, id table,
        NSArray<id<MTLTexture>> *textures, NSArray<id<MTLHeap>> *heaps,
        bool compute, MTLRenderStages stages) {
    if (!textures.count && !heaps.count) return;
    bool dedup = legacy_use_dedup_on();
    const void *identity = (__bridge void *)table;
    size_t index = (((uintptr_t)identity >> 4) ^ (size_t)stages) % 1024;
    legacy_pool_declaration *cached = &legacy_declared_pools[index];
    if (dedup && cached->epoch == g_legacy_use.epoch && cached->table == identity && cached->stages == stages)
        return;

    uint64_t started = oot_compat_begin();
    // This renderer orders neighboring encoders with a fence. Within the
    // encoder these packed assets have shader-read usage exclusively.
    for (id<MTLHeap> heap in heaps) {
        if (compute) [(id<MTLComputeCommandEncoder>)en useHeap:heap];
        else [(id<MTLRenderCommandEncoder>)en useHeap:heap stages:stages];
    }
    const uint64_t requested = MTLResourceUsageRead | ((uint64_t)stages << 32);
    id<MTLResource> __unsafe_unretained batch[128];
    uint64_t access = 0;
    NSUInteger count = 0;
    for (id<MTLTexture> texture in textures) {
        uint64_t combined;
        int skip;
        if (!oot_accumulate_usage(&g_legacy_use, oot_usage_slot(&g_legacy_use,(uintptr_t)(__bridge void *)texture,false), (uintptr_t)(__bridge void *)texture,
                                    requested | oot_heap_explicit_access(texture), dedup, &combined, &skip))
            MDIE("resource-usage union allocation failed for an indirect texture table");
        if (skip) { g_legacy_use_skipped++; continue; }
        // A previous draw can require more stages or write access. Keep the
        // scalar declaration's exact union when grouping consecutive resources.
        if (count && (access != combined || count == sizeof batch / sizeof *batch)) {
            legacy_declare_pool_batch(en, batch, count, compute, access);
            count = 0;
        }
        access = combined;
        batch[count++] = texture;
    }
    if (count) legacy_declare_pool_batch(en, batch, count, compute, access);
    oot_compat_end(OOT_RESOURCE_DECLARATIONS, started);
    *cached = (legacy_pool_declaration){identity, g_legacy_use.epoch, stages};
}
