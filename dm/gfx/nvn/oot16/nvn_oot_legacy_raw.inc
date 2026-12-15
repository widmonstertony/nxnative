// Ocarina-only iOS 16 Metal 3 raw bindings. A dynamic chain can be selected
// only when the rebuilt producer and verified package have an exact ID.
#include "nvn_oot_raw_index.h"

static int oot_raw_game(void) { return DM_GAME_PROGRAM_ID == 0x0400486024DEC000ull; }

static int oot_raw_dynamic_chain(void) {
#ifdef DM_OOT_DYNAMIC_RAW_CHAIN
    return strcmp(DM_OOT_DYNAMIC_RAW_CHAIN, "e862bcbf1314") &&
           !strcmp(TONTON_SHADER_CHAIN, DM_OOT_DYNAMIC_RAW_CHAIN);
#else
    return 0;
#endif
}

static bool oot_indexed_raw_companions_on(void) {
    static uint64_t checked_frame = UINT64_MAX;
    static bool enabled;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (checked_frame != frame) {
        const char *setting = getenv("DM_NVN_OOT_RAW_INDEX_COMPANIONS");
        enabled = setting && !strcmp(setting, "1") && oot_raw_dynamic_chain();
        checked_frame = frame;
    }
    return enabled;
}

static int oot_raw_reflection(NvShader *sh) {
    if (!oot_raw_game()) return 0;
    const unsigned maps = sh->raw_map_count, logs = sh->raw_log_count, writable = sh->raw_write_count;
    if (!maps && !logs) return 0;
    if (sh->rf.chain_v2) {
        if (!g_legacy_direct_arguments || maps != 1 || logs || writable || !sh->ae || !g_commit_blocks)
            MDIE("[RED] Ocarina v2 raw ABI incompatible: shader=%s map=%u write=%u log=%u",
                 sh->key, maps, writable, logs);
        return 1;
    }
    // Do not let a producer use a table built for a different ABI.
    if (!g_legacy_direct_arguments ||
        (strcmp(TONTON_SHADER_CHAIN, "e862bcbf1314") && !oot_raw_dynamic_chain()) ||
        maps != 1 || logs != writable || !sh->ae || !g_commit_blocks)
        MDIE("[RED] Ocarina raw ABI incompatible: shader=%s chain=%s Tier2/direct=%d map=%u write=%u log=%u",
             sh->key, TONTON_SHADER_CHAIN, g_legacy_direct_arguments, maps, writable, logs);
    return 1;
}

static void oot_raw_use(id<MTLCommandEncoder> enc,
                        const id<MTLResource> __unsafe_unretained *resources,
                        NSUInteger n, MTLResourceUsage usage, int stage, int metal_vertex) {
    if (!n) return;
    if (stage == 5 || stage == 2 || metal_vertex == -1)
        [(id<MTLComputeCommandEncoder>)enc useResources:resources count:n usage:usage];
    else {
        MTLRenderStages stages = stage == 3 ? MTLRenderStageObject : stage == 4 ? MTLRenderStageMesh :
                                 metal_vertex ? MTLRenderStageVertex : MTLRenderStageFragment;
        [(id<MTLRenderCommandEncoder>)enc useResources:resources count:n usage:usage stages:stages];
    }
}

// Count the physical buffer spans that could share an existing VM
// mapping without making new holes resident. This collects aggregate
// counts only and does not change the map or the declared resources.
static void oot_raw_pool_layout(id<MTLBuffer> map, size_t used) {
    static uint64_t checked_frame = UINT64_MAX;
    static bool reported;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (checked_frame == frame) return;
    checked_frame = frame;
    const char *setting = getenv("DM_NVN_OOT_RAW_POOL_LAYOUT");
    if (!setting || strcmp(setting, "1")) { reported = false; return; }
    if (reported) return;
    reported = true;

    const oot_raw_range *table = map.contents;
    const uint64_t page = (uint64_t)getpagesize();
    const uint64_t max_group = 16u << 20;
    uint64_t vm_start = 0, vm_end = 0, group_start = 0, group_end = 0;
    size_t groups = 0, unverified = 0, combined = 0;
    for (size_t i = 1; i < used; ++i) {
        const uint64_t lo = table[i].lo & ~(page - 1);
        const uint64_t hi = (table[i].hi + page - 1) & ~(page - 1);
        if (lo < vm_start || hi > vm_end) {
            vm_address_t base = lo;
            vm_size_t size = 0;
            vm_region_submap_info_data_64_t info;
            natural_t depth = 0;
            kern_return_t status;
            for (;;) {
                mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
                status = vm_region_recurse_64(mach_task_self(), &base, &size, &depth,
                                            (vm_region_recurse_info_t)&info, &count);
                if (status != KERN_SUCCESS || !info.is_submap) break;
                ++depth;
            }
            vm_start = base;
            vm_end = status == KERN_SUCCESS && base <= UINT64_MAX - size &&
                (info.protection & VM_PROT_READ) ? base + size : 0;
        }
        if (lo < vm_start || hi > vm_end || hi <= lo) {
            ++unverified;
            group_end = 0;
            continue;
        }
        if (group_end && group_start >= vm_start && lo <= group_end &&
            MAX(hi, group_end) - group_start <= max_group) {
            ++combined;
            group_end = MAX(group_end, hi);
        } else {
            ++groups;
            group_start = lo;
            group_end = hi;
        }
    }
    MLOG("Ocarina raw pool layout frame %llu: %zu ranges, %zu contiguous groups, %zu shareable rows, %zu outside one verified VM mapping",
         (unsigned long long)frame, used - 1, groups, combined, unverified);
}

static size_t g_oot_raw_rows;
static NSData *g_oot_raw_row_buffers;
static void oot_raw_map_snapshot(void) {
    uint64_t gen = atomic_load_explicit(&g_pool_gen, memory_order_acquire);
    if (g_oot_raw_map && g_oot_raw_gen == gen) {
        oot_raw_pool_layout(g_oot_raw_map, g_oot_raw_rows);
        return;
    }
    NSMutableArray<id<MTLResource>> *pools = [NSMutableArray array];
    NSHashTable<id<MTLResource>> *declared = oot_shared_pool_buffers_on() ?
        [NSHashTable hashTableWithOptions:NSPointerFunctionsStrongMemory |
                                          NSPointerFunctionsObjectPointerPersonality] : nil;
    size_t n = 1;
    int dynamic = oot_raw_dynamic_chain();
    pthread_mutex_lock(&g_mu);
    gen = atomic_load_explicit(&g_pool_gen, memory_order_relaxed);
    size_t cap = oot_raw_table_capacity((size_t)g_npool, dynamic);
    if (!cap) MDIE("[RED] Ocarina raw map has too many live pools (%d)", g_npool);
    const size_t map_bytes = cap * DMSH_GMEM_MAP_ENTRY + (dynamic ? OOT_RAW_INDEX_BYTES : 0);
    id<MTLBuffer> map = [g_dev newBufferWithLength:map_bytes
                                          options:MTLResourceStorageModeShared];
    const uint64_t gpu = map ? legacy_buffer_gpu(map) : 0;
    if (!gpu) MDIE("[RED] Ocarina raw map allocation failed (%zu entries)", cap);
    oot_raw_range *table = map.contents;
    NSMutableData *row_buffers = [NSMutableData dataWithLength:cap * sizeof(id<MTLResource>)];
    id<MTLResource> __unsafe_unretained *owners =
        (id<MTLResource> __unsafe_unretained *)row_buffers.mutableBytes;
    oot_raw_table_init(table, cap, dynamic);
    pidx_sort();
    for (int i = 0; i < g_npool; ++i) {
        const int index = g_pidx[i];
        const pool_ent *p = &g_pools[index];
        if (!oot_address_meets(p->lo, p->hi)) continue;
        pool_require_buffer(index);
        const size_t first_row = n;
        int result = oot_raw_table_add(table, cap, &n, p->lo, p->hi, p->base, p->gpu, p->buf.length);
        if (owners)
            for (size_t row = first_row; row < n; ++row) owners[row] = p->buf;
        if (result < 0)
            MDIE("[RED] Ocarina raw map cannot encode live pool %d/%d (%zu ranges, chain=%s limit=%zu); no draw submitted",
                 i + 1, g_npool, n - 1, TONTON_SHADER_CHAIN, cap - 1);
        if (result > 0 && (!p->shared_buffer || ![declared containsObject:p->buf])) {
            if (p->shared_buffer) [declared addObject:p->buf];
            [pools addObject:p->buf];
        }
    }
    if (dynamic) oot_raw_index_append(table, cap, n);
    int registered = g_npool;
    pthread_mutex_unlock(&g_mu);
    oot_raw_pool_layout(map, n);
    NSMutableData *vector = [NSMutableData dataWithLength:pools.count * sizeof(id<MTLResource>)];
    if (pools.count) {
        id<MTLResource> __unsafe_unretained *objects = (id<MTLResource> __unsafe_unretained *)vector.mutableBytes;
        [pools getObjects:objects range:NSMakeRange(0, pools.count)];
    }
    g_oot_raw_map = map;
    g_oot_raw_map_gpu = gpu;
    g_oot_raw_pools = pools;
    g_oot_raw_pool_vector = vector;
    g_oot_raw_gen = gen;
    g_oot_raw_rows = n;
    g_oot_raw_row_buffers = row_buffers;
    static size_t reported_saved;
    const size_t saved = n > pools.count ? n - 1 - pools.count : 0;
    static unsigned group_reports;
    if (declared && (group_reports < 3 || saved >= reported_saved + 32)) {
        ++group_reports;
        reported_saved = MAX(reported_saved, saved);
        MLOG("Ocarina shared raw pools: %zu logical ranges, %lu Metal buffers, %zu declarations avoided per encoder",
             n - 1, (unsigned long)pools.count, saved);
    }
    static int reports;
    if (reports++ < 4)
        MLOG("Ocarina raw map: %zu ranges / %d registered pools, capacity %zu, %s (generation %llu)",
             n - 1, registered, cap, dynamic ? "dynamic" : "fixed", (unsigned long long)gen);
}

enum { OOT_FOLIAGE_GPU_TASKS = 4096, OOT_FOLIAGE_GPU_MIN_CHUNK = 1024,
       OOT_FOLIAGE_GPU_TASK_BYTES = 3200 };
static uint64_t oot_foliage_working_bytes(unsigned chunk) {
    const uint64_t mesh_groups = chunk * 16u;
    return (uint64_t)OOT_FOLIAGE_GPU_TASKS * (OOT_FOLIAGE_GPU_TASK_BYTES + sizeof(uint32_t)) +
        mesh_groups * 96u * (128u + sizeof(uint32_t)) + chunk * sizeof(uint32_t);
}

@interface OotFoliageCompleteMap : NSObject {
@public
    uint64_t generation, gpu;
    unsigned task_chunk;
    id<MTLBuffer> table;
    NSArray<id<MTLResource>> *resources, *all_owners;
    NSData *vector;
}
@end
@implementation OotFoliageCompleteMap
@end
static OotFoliageCompleteMap *g_oot_foliage_complete_map, *g_oot_foliage_encoding_map;

typedef struct { uint64_t lo, hi; } oot_foliage_backing_range;

static int oot_foliage_backing_compare(const void *first, const void *second) {
    const oot_foliage_backing_range *a = first, *b = second;
    return (a->lo > b->lo) - (a->lo < b->lo);
}

static uint64_t oot_foliage_backing_bytes(oot_foliage_backing_range *ranges, size_t count) {
    qsort(ranges, count, sizeof *ranges, oot_foliage_backing_compare);
    uint64_t total = 0, covered = 0;
    for (size_t i = 0; i < count; ++i) {
        if (ranges[i].hi <= covered) continue;
        total += ranges[i].hi - MAX(covered, ranges[i].lo);
        covered = ranges[i].hi;
    }
    return total;
}

static bool oot_foliage_backing_range_for_buffer(id<MTLBuffer> buffer, oot_foliage_backing_range *range) {
    const uint64_t start = (uintptr_t)buffer.contents;
    const uint64_t length = buffer.length;
    if (buffer.storageMode != MTLStorageModeShared || !start || !length || length > UINT64_MAX - start)
        return false;
    *range = (oot_foliage_backing_range){start, start + length};
    return true;
}

static OotFoliageCompleteMap *oot_foliage_complete_map(void) {
    enum { minimum_headroom = 1536u << 20 };
    uint64_t available = UINT64_MAX;
#if TARGET_OS_IPHONE
    available = os_proc_available_memory();
#endif
    const uint64_t extra_limit = available > minimum_headroom ? available - minimum_headroom : 0;
    const uint64_t generation = atomic_load_explicit(&g_pool_gen, memory_order_acquire);
    if (g_oot_foliage_complete_map && g_oot_foliage_complete_map->generation == generation)
        return g_oot_foliage_complete_map;
    static uint64_t rejected_generation;
    static unsigned reports;
    if (generation == rejected_generation || nvn_sparse_alias(0, UINT64_MAX)) return nil;
    // Include only backing the normal raw map actually exposes in the
    // baseline. Its descriptor objects remain alive across this snapshot.
    oot_raw_map_snapshot();
    const NSArray<id<MTLResource>> *ordinary = g_oot_raw_pools;
    const size_t page = (size_t)getpagesize();
    pthread_mutex_lock(&g_mu);
    const uint64_t locked_generation = atomic_load_explicit(&g_pool_gen, memory_order_relaxed);
    const size_t capacity = oot_raw_table_capacity((size_t)g_npool, true);
    uint64_t extra = 0, complete_bytes = 0, ordinary_bytes = 0;
    unsigned task_chunk = OOT_FOLIAGE_GPU_TASKS;
    const char *failure = NULL;
    if (locked_generation != generation || g_oot_raw_gen != generation || !capacity || capacity > 8192 ||
        !oot_raw_dynamic_chain() || !ordinary)
        failure = "pool generation or table capacity";
    oot_foliage_backing_range *complete = !failure ? malloc((size_t)g_npool * sizeof *complete) : NULL;
    oot_foliage_backing_range *baseline = !failure ? malloc(MAX(ordinary.count, 1) * sizeof *baseline) : NULL;
    if (!failure && (!complete || !baseline)) failure = "backing range allocation";
    size_t baseline_count = 0;
    for (id<MTLResource> resource in ordinary) {
        if (failure) break;
        if (!oot_foliage_backing_range_for_buffer((id<MTLBuffer>)resource, &baseline[baseline_count]))
            failure = "ordinary shared backing range";
        else ++baseline_count;
    }
    for (int i = 0; i < g_npool && !failure; ++i) {
        const pool_ent *pool = &g_pools[i];
        if (pool->buf) {
            if (!oot_foliage_backing_range_for_buffer(pool->buf, &complete[i]))
                failure = "complete shared backing range";
            continue;
        }
        if (pool->hi < pool->lo || pool->hi > UINT64_MAX - (page - 1) || !pool->base ||
            pool->lo < pool->base || (pool->base & (page - 1))) {
            failure = "pool span";
            break;
        }
        const uint64_t end = (pool->hi + page - 1) & ~(page - 1);
        complete[i] = (oot_foliage_backing_range){pool->base, end};
    }
    if (!failure) {
        // Metal can wrap the same host pages in several distinct no-copy
        // buffers. Count the union of those physical backing intervals.
        complete_bytes = oot_foliage_backing_bytes(complete, (size_t)g_npool);
        ordinary_bytes = oot_foliage_backing_bytes(baseline, baseline_count);
        if (complete_bytes < ordinary_bytes) failure = "inconsistent backing coverage";
        else {
            extra = complete_bytes - ordinary_bytes;
            if (extra > extra_limit) failure = "additional physical backing budget";
            else {
                const uint64_t scratch_budget = extra_limit - extra;
                while (task_chunk > OOT_FOLIAGE_GPU_MIN_CHUNK && oot_foliage_working_bytes(task_chunk) > scratch_budget)
                    task_chunk /= 2;
                if (oot_foliage_working_bytes(task_chunk) > scratch_budget)
                    failure = "indirect working storage budget";
            }
        }
    }
    free(baseline);
    free(complete);
    NSHashTable<id<MTLResource>> *seen = [NSHashTable hashTableWithOptions:
        NSPointerFunctionsStrongMemory | NSPointerFunctionsObjectPointerPersonality];
    if (!failure && !seen) failure = "resource identity table";
    id<MTLBuffer> table = !failure ? [g_dev newBufferWithLength:capacity * DMSH_GMEM_MAP_ENTRY + OOT_RAW_INDEX_BYTES
        options:MTLResourceStorageModeShared] : nil;
    NSMutableArray<id<MTLResource>> *resources = table ? [NSMutableArray array] : nil;
    oot_raw_range *ranges = table.contents;
    if (!failure && (!ranges || !resources)) failure = "address table allocation";
    [seen removeAllObjects];
    size_t rows = 1;
    if (!failure) {
        oot_raw_table_init(ranges, capacity, true);
        pidx_sort();
    }
    for (int i = 0; i < g_npool && !failure; ++i) {
        const pool_ent *pool = &g_pools[g_pidx[i]];
        id<MTLBuffer> buffer = pool->buf;
        if (!buffer && pool->base && !(pool->base & (page - 1)) && pool->hi >= pool->base &&
            pool->hi <= UINT64_MAX - (page - 1)) {
            const size_t bytes = ((pool->hi + page - 1) & ~(page - 1)) - pool->base;
            if (bytes) buffer = [g_dev newBufferWithBytesNoCopy:(void *)pool->base length:bytes
                options:MTLResourceStorageModeShared deallocator:nil];
        }
        const uint64_t gpu = buffer ? legacy_buffer_gpu(buffer) : 0;
        const int added = gpu ? oot_raw_table_add(ranges, capacity, &rows, pool->lo, pool->hi,
            pool->base, gpu, buffer.length) : -1;
        if (added < 0) {
            failure = gpu ? "raw range encoding" : "pool buffer allocation";
            break;
        }
        if (added && ![seen containsObject:buffer]) {
            [seen addObject:buffer];
            [resources addObject:buffer];
        }
    }
    pthread_mutex_unlock(&g_mu);
    if (!failure && !oot_raw_index_append(ranges, capacity, rows)) failure = "raw range index";
    if (failure) {
        rejected_generation = generation;
        if (reports++ < 8) MLOG("Ocarina full foliage address map unavailable: reason=%s encoded=%zu extra=%llu MB ordinary=%llu MB complete=%llu MB headroom=%llu MB",
            failure, rows - 1, (unsigned long long)(extra >> 20), (unsigned long long)(ordinary_bytes >> 20),
            (unsigned long long)(complete_bytes >> 20), (unsigned long long)(available >> 20));
        return nil;
    }
    NSMutableData *vector = [NSMutableData dataWithLength:resources.count * sizeof(id<MTLResource>)];
    if (!vector || !legacy_buffer_gpu(table) || nvn_sparse_alias(0, UINT64_MAX) ||
        generation != atomic_load_explicit(&g_pool_gen, memory_order_acquire)) return nil;
    if (resources.count) {
        id<MTLResource> __unsafe_unretained *objects = (id<MTLResource> __unsafe_unretained *)vector.mutableBytes;
        [resources getObjects:objects range:NSMakeRange(0, resources.count)];
    }
    OotFoliageCompleteMap *result = [OotFoliageCompleteMap new];
    result->generation = generation;
    result->task_chunk = task_chunk;
    result->gpu = legacy_buffer_gpu(table);
    result->table = table;
    result->resources = resources;
    result->vector = vector;
    g_oot_foliage_complete_map = result;
    if (reports++ < 8) MLOG("Ocarina full foliage address map: %zu ranges / %lu buffers, extra=%llu MB scratch=%llu MB chunk=%u",
        rows - 1, (unsigned long)resources.count, (unsigned long long)(extra >> 20),
        (unsigned long long)(oot_foliage_working_bytes(task_chunk) >> 20), task_chunk);
    return result;
}

static OotFoliageCompleteMap *g_oot_resident_map;
static OotFoliageCompleteMap *oot_foliage_resident_map(uint64_t target) {
    // The slow path already admits an unseen base. Here the original
    // address map and the proven pointer must share a pool generation.
    if (!target || target > UINT64_MAX - 8) return nil;
    oot_raw_map_snapshot();
    const oot_raw_range *table = g_oot_raw_map.contents;
    if (!table || !g_oot_raw_rows) return nil;
    size_t low = 1, high = g_oot_raw_rows;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (table[mid].lo <= target) low = mid + 1;
        else high = mid;
    }
    if (low == 1 || table[low - 1].hi < target + 8) return nil;

    if (g_oot_resident_map && g_oot_resident_map->table == g_oot_raw_map) return g_oot_resident_map;
    enum { keep_available = 1536u << 20 };
    if ((uint64_t)os_proc_available_memory() < keep_available + oot_foliage_working_bytes(OOT_FOLIAGE_GPU_TASKS))
        return nil;
    g_oot_resident_map = [OotFoliageCompleteMap new];
    g_oot_resident_map->table = g_oot_raw_map;
    g_oot_resident_map->gpu = g_oot_raw_map_gpu;
    g_oot_resident_map->generation = g_oot_raw_gen;
    g_oot_resident_map->task_chunk = OOT_FOLIAGE_GPU_TASKS;
    g_oot_resident_map->resources = g_oot_raw_pools;
    g_oot_resident_map->vector = g_oot_raw_pool_vector;
    return g_oot_resident_map;
}

enum { OOT_FOLIAGE_COLOR_WINDOWS = 6 };

static struct {
    id<MTLBuffer> source;
    OotFoliageCompleteMap *map;
    oot_foliage_write_range bounds[OOT_FOLIAGE_COLOR_WINDOWS];
    unsigned count;
} g_oot_map_windows[4];

static OotFoliageCompleteMap *oot_foliage_address_windows(OotFoliageCompleteMap *map,
        const oot_foliage_write_range *bounds, unsigned count) {
    if (!count || count > OOT_FOLIAGE_COLOR_WINDOWS || map->table != g_oot_raw_map ||
        !g_oot_raw_row_buffers || !g_oot_raw_rows) return nil;
    static unsigned next;
    for (unsigned i = 0; i < sizeof g_oot_map_windows / sizeof *g_oot_map_windows; ++i) {
        if (!g_oot_map_windows[i].source) continue;
        if (g_oot_map_windows[i].source != map->table) {
            g_oot_map_windows[i].source = nil;
            g_oot_map_windows[i].map = nil;
            continue;
        }
        if (g_oot_map_windows[i].count == count && !memcmp(g_oot_map_windows[i].bounds, bounds, count * sizeof *bounds))
            return g_oot_map_windows[i].map;
    }

    const oot_raw_range *rows = map->table.contents;
    const id<MTLResource> __unsafe_unretained *owners =
        (const id<MTLResource> __unsafe_unretained *)g_oot_raw_row_buffers.bytes;
    if (!rows || !owners) return nil;
    uint64_t upper = 0;
    for (unsigned i = 0; i < count; ++i) upper = MAX(upper, bounds[i].hi);
    NSMutableArray<id<MTLResource>> *reachable = [NSMutableArray array];
    NSHashTable<id<MTLResource>> *seen = [NSHashTable hashTableWithOptions:NSPointerFunctionsObjectPointerPersonality];
    for (size_t row = 1; row < g_oot_raw_rows; ++row) {
        if (rows[row].lo >= upper) break;
        bool overlaps = false;
        for (unsigned i = 0; i < count; ++i)
            overlaps |= rows[row].lo < bounds[i].hi && bounds[i].lo < rows[row].hi;
        if (!overlaps) continue;
        id<MTLResource> owner = owners[row];
        if (!owner) return nil;
        if ([seen containsObject:owner]) continue;
        [seen addObject:owner];
        [reachable addObject:owner];
    }
    const unsigned slot = next++ % (sizeof g_oot_map_windows / sizeof *g_oot_map_windows);
    g_oot_map_windows[slot].source = map->table;
    g_oot_map_windows[slot].map = nil;
    g_oot_map_windows[slot].count = count;
    memcpy(g_oot_map_windows[slot].bounds, bounds, count * sizeof *bounds);
    if (!reachable.count || reachable.count >= map->resources.count) return nil;
    NSMutableData *vector = [NSMutableData dataWithLength:reachable.count * sizeof(id<MTLResource>)];
    if (!vector.mutableBytes) return nil;
    [reachable getObjects:(id<MTLResource> __unsafe_unretained *)vector.mutableBytes range:NSMakeRange(0, reachable.count)];

    OotFoliageCompleteMap *window = [OotFoliageCompleteMap new];
    window->generation = map->generation;
    window->gpu = map->gpu;
    window->task_chunk = map->task_chunk;
    window->table = map->table;
    window->resources = reachable;
    window->all_owners = map->resources;
    window->vector = vector;
    g_oot_map_windows[slot].map = window;

    static unsigned reports;
    if (count == 1 && reports++ < 6)
        MLOG("Ocarina GPU foliage address window: %lu of %lu resources",
             (unsigned long)reachable.count, (unsigned long)map->resources.count);
    return window;
}

static OotFoliageCompleteMap *oot_foliage_address_window(OotFoliageCompleteMap *map, uint64_t target) {
    // The verified task and depth kernels add four times an unsigned
    // 32-bit index with a 64-bit carry. Preserve the original address table.
    const uint64_t span = UINT64_C(4) * UINT32_MAX + 256;
    if (target > UINT64_MAX - span) return nil;
    const oot_foliage_write_range range = {target & ~UINT64_C(15), target + span};
    return oot_foliage_address_windows(map, &range, 1);
}

static uint64_t oot_foliage_bind_complete_map(id<MTLCommandEncoder> encoder, int stage, int metal_vertex,
                                              OotFoliageCompleteMap *map) {
    id<MTLResource> __unsafe_unretained table = map->table;
    legacy_hold_descriptor_table(map->table, map->all_owners ?: map->resources, nil);
    oot_raw_use(encoder, &table, 1, MTLResourceUsageRead, stage, metal_vertex);
    const id<MTLResource> __unsafe_unretained *resources =
        (const id<MTLResource> __unsafe_unretained *)map->vector.bytes;
    oot_raw_use(encoder, resources, map->resources.count, MTLResourceUsageRead, stage, metal_vertex);
    return map->gpu;
}

static bool oot_raw_map_dedup_on(void) {
    static int dedup = -1;
    if (dedup < 0) {
        const char *value = getenv("DM_NVN_OOT_RAW_MAP_DEDUP");
        dedup = value && !strcmp(value, "1");
    }
    return dedup;
}

static void oot_foliage_watch_raw_ranges(id<MTLBuffer> map, size_t rows,
        const oot_foliage_write_range *bounds, unsigned count) {
    if (!g_oot_foliage_watch_count) return;
    const uintptr_t page_mask = (uintptr_t)getpagesize() - 1;
    const oot_raw_range *table = map.contents;
    for (unsigned i = 0; i < g_oot_foliage_watch_count; ++i) {
        oot_foliage_watch *watch = &g_oot_foliage_watches[i];
        if (watch->raw_write) continue;
        if (bounds) {
            for (unsigned span = 0; span < count; ++span) {
                if (watch->address < bounds[span].hi && watch->address + 8 > bounds[span].lo) {
                    watch->raw_write = true;
                    break;
                }
            }
            continue;
        }
        if (!table || !rows || watch->address > UINT64_MAX - 8 - page_mask) {
            watch->raw_write = true;
            continue;
        }
        const uint64_t lo = watch->address & ~page_mask;
        const uint64_t hi = (watch->address + 8 + page_mask) & ~page_mask;
        for (size_t row = 1; row < rows; ++row) {
            if (table[row].lo >= hi) break;
            if (table[row].hi > lo) {
                watch->raw_write = true;
                break;
            }
        }
    }
}

static uint64_t oot_raw_map_bind(id<MTLCommandEncoder> enc, int stage, int metal_vertex, int writes,
        const oot_foliage_write_range *bounds, unsigned range_count) {
    if (!writes && g_oot_foliage_encoding_map)
        return oot_foliage_bind_complete_map(enc, stage, metal_vertex, g_oot_foliage_encoding_map);
    if (writes && g_rc_collect) ++g_rc_write_epoch;
    uint64_t started = oot_compat_begin();
    oot_raw_map_snapshot();
    if (writes) {
        if (g_oot_foliage_raw_history) ++g_oot_foliage_raw_history->mapped;
        oot_foliage_watch_raw_ranges(g_oot_raw_map, g_oot_raw_rows, bounds, range_count);
    }
    id<MTLResource> __unsafe_unretained map = g_oot_raw_map;
    static struct {
        uint64_t encoder_epoch, map_generation;
        unsigned read_lanes, write_lanes;
    } declared;
    enum { compute_lane, vertex_lane, fragment_lane, object_lane, mesh_lane };
    unsigned lane_index = stage == 5 || stage == 2 || metal_vertex == -1 ? compute_lane :
                          stage == 3 ? object_lane : stage == 4 ? mesh_lane :
                          metal_vertex ? vertex_lane : fragment_lane;
    unsigned lane = 1u << lane_index;
    if (declared.encoder_epoch != g_legacy_use.epoch || declared.map_generation != g_oot_raw_gen) {
        declared.encoder_epoch = g_legacy_use.epoch;
        declared.map_generation = g_oot_raw_gen;
        declared.read_lanes = declared.write_lanes = 0;
    }
    const bool dedup = oot_raw_map_dedup_on();
    bool first_read = !dedup || !(declared.read_lanes & lane);
    bool first_write = writes && (!dedup || !(declared.write_lanes & lane));
    if (!first_read && !first_write) {
        oot_compat_end(OOT_RAW_MAP_DECLARATIONS, started);
        return g_oot_raw_map_gpu;
    }
    if (first_read) {
        // A foliage or upload checkpoint can split the submission. Retain
        // the map and exactly its reachable buffers on each real command.
        legacy_hold_descriptor_table(g_oot_raw_map, g_oot_raw_pools, nil);
        oot_raw_use(enc, &map, 1, MTLResourceUsageRead, stage, metal_vertex);
    }
    const id<MTLResource> __unsafe_unretained *resources = (const id<MTLResource> __unsafe_unretained *)g_oot_raw_pool_vector.bytes;
    oot_raw_use(enc, resources, g_oot_raw_pools.count,
        MTLResourceUsageRead | (writes ? MTLResourceUsageWrite : 0), stage, metal_vertex);
    declared.read_lanes |= lane;
    if (writes) declared.write_lanes |= lane;
    oot_compat_end(OOT_RAW_MAP_DECLARATIONS, started);
    return g_oot_raw_map_gpu;
}

enum { oot_raw_log_slots = 1 << DMSH_GMEM_LOG_LOG2,
       oot_raw_log_bytes = sizeof(uint32_t) * (1 + oot_raw_log_slots) };
static pthread_mutex_t oot_raw_log_free_lock = PTHREAD_MUTEX_INITIALIZER;
static NSMutableArray<id<MTLBuffer>> *oot_raw_log_free;

typedef struct {
    uint64_t address[OOT_FOLIAGE_WATCH_LIMIT];
    unsigned used;
} oot_foliage_watched_words;

static unsigned oot_foliage_log_hits(const uint32_t *words, const oot_raw_range *ranges,
                                     size_t rows, oot_foliage_watched_words watched) {
    const unsigned all = (1u << watched.used) - 1;
    if (!words || !ranges || !rows || rows > oot_raw_log_bytes * 8u) return all;
    unsigned touched = 0;
    for (size_t word = 0; word < (rows + 31) / 32; ++word) {
        for (uint32_t bits = words[word]; bits; bits &= bits - 1) {
            const size_t row = word * 32 + __builtin_ctz(bits);
            if (!row || row >= rows) return all;
            const oot_raw_range *range = &ranges[row];
            if (range->hi < range->lo || range->hi > UINT64_MAX - 16) return all;
            for (unsigned i = 0; i < watched.used; ++i)
                if (range->lo < watched.address[i] + 8 && watched.address[i] < range->hi + 16)
                    touched |= 1u << i;
        }
    }
    return touched;
}

static id<MTLBuffer> oot_foliage_raw_log(OotFoliageRawHistory *history, const char *shader,
                                       id<MTLBuffer> map, size_t rows) {
    if (!history || !g_oot_foliage_watch_count) return nil;
    history->last_pass = g_stat_pass;
    history->last_command = g_cb;
    memcpy(history->last_shader, shader, 16);
    // This library's inspected Metal code records a bitmap of raw map
    // entries. An unknown writer or a missing map keeps the ordered path.
    if (!map || !rows || strcmp(TONTON_SHADER_CHAIN, "70fa6008c58d") ||
        memcmp(shader, "5a2e37058f21c8a5", 16)) {
        atomic_store_explicit(&history->touched, UINT_MAX, memory_order_release);
        return nil;
    }
    pthread_mutex_lock(&oot_raw_log_free_lock);
    id<MTLBuffer> log = oot_raw_log_free.lastObject;
    if (log) [oot_raw_log_free removeLastObject];
    pthread_mutex_unlock(&oot_raw_log_free_lock);
    if (!log) log = [g_dev newBufferWithLength:oot_raw_log_bytes options:MTLResourceStorageModeShared];
    if (!log || !g_cb) {
        atomic_store_explicit(&history->touched, UINT_MAX, memory_order_release);
        return nil;
    }
    oot_foliage_watched_words watched = {.used=g_oot_foliage_watch_count};
    for (unsigned i = 0; i < watched.used; ++i)
        watched.address[i] = g_oot_foliage_watches[i].address;
    atomic_fetch_add_explicit(&history->pending, 1, memory_order_acq_rel);
    [g_cb addCompletedHandler:classic_track_command(^(id<MTLCommandBuffer> command) {
        const uint32_t *values = command.status == MTLCommandBufferStatusCompleted ? log.contents : NULL;
        const unsigned hits = oot_foliage_log_hits(values, map.contents, rows, watched);
        if (hits) atomic_fetch_or_explicit(&history->touched, hits, memory_order_release);
        atomic_fetch_sub_explicit(&history->pending, 1, memory_order_acq_rel);
        pthread_mutex_lock(&oot_raw_log_free_lock);
        if (!oot_raw_log_free) oot_raw_log_free = [NSMutableArray array];
        if (oot_raw_log_free.count < 64) [oot_raw_log_free addObject:log];
        pthread_mutex_unlock(&oot_raw_log_free_lock);
    })];
    return log;
}

static uint64_t oot_raw_log_bind(id<MTLCommandEncoder> enc, int stage, int metal_vertex, const char *shader,
                                 id<MTLBuffer> map, size_t rows,
                                 const oot_foliage_write_range *bounds, unsigned count) {
    OotFoliageRawHistory *history = g_oot_foliage_raw_history;
    if (history) ++history->logged;
    id<MTLBuffer> buf = oot_foliage_raw_log(history, shader, map, rows);
    size_t off = 0;
    if (!buf) off = arena_alloc(oot_raw_log_bytes, &buf);
    memset((uint8_t *)buf.contents + off, 0, oot_raw_log_bytes);
    id<MTLResource> __unsafe_unretained resource = buf;
    oot_raw_use(enc, &resource, 1, MTLResourceUsageRead | MTLResourceUsageWrite, stage, metal_vertex);
    // Every dispatch/draw gets a fresh arena slice. Its result is unknown
    // when encoding the next call, so do not predict or trust CPU shadows.
    g_pend_over = 1;
    // Reflection requires one writable raw map for this log. Its binding
    // checks the actual map even on the encoder's resource-cache hit.
    if (bounds) {
        // The same certified spans used for the pointer watch must reach
        // the write journal. Marking the entire guest map here would make
        // the next dispatch's uniform proof depend on an avoidable wait.
        for (unsigned i = 0; i < count; ++i)
            gpu_write_note_kind(bounds[i].lo, bounds[i].hi - bounds[i].lo, true, __func__, shader);
    } else {
        gpu_write_note_kind(0, 0, true, __func__, shader);
    }
    if (!bounds && (g_oot_material_gpu_scope || g_oot_material_read_profile)) {
        const bool valid = map && rows && rows <= map.length / sizeof(oot_raw_range) &&
            g_oot_raw_gen == g_oot_material_checkpoint_generation;
        if (!valid || (g_oot_material_raw_map && (g_oot_material_raw_map != map ||
                                                 g_oot_material_raw_rows != rows))) {
            g_oot_material_raw_map_unknown = true;
        } else {
            g_oot_material_raw_map = map;
            g_oot_material_raw_rows = rows;
        }
        memcpy(g_oot_material_raw_shader, shader, 16);
        g_oot_material_raw_pass = g_stat_pass;
    }
    return legacy_buffer_gpu(buf) + off;
}

// 00210975976c v2 raw global memory pool table: 8192 entries x 32 bytes, 4 GiB boundary
// splitting with 32-bit span at +28 and 2 MiB chunk lookup hints at +24 (matches upstream nvn_mtl.m).
static id<MTLBuffer> g_oot_raw_v2_map;
static uint64_t g_oot_raw_v2_map_gpu, g_oot_raw_v2_gen;
static NSArray<id<MTLResource>> *g_oot_raw_v2_pools;
static NSData *g_oot_raw_v2_pool_vector;

static void oot_raw_map_snapshot_v2(void) {
    uint64_t gen = atomic_load_explicit(&g_pool_gen, memory_order_acquire);
    if (g_oot_raw_v2_map && g_oot_raw_v2_gen == gen) return;
    const size_t cap = DMSH_GMEM_MAP_ENTRIES_V2;
    id<MTLBuffer> map = [g_dev newBufferWithLength:cap * DMSH_GMEM_MAP_ENTRY
                                          options:MTLResourceStorageModeShared];
    const uint64_t gpu = map ? legacy_buffer_gpu(map) : 0;
    if (!gpu) MDIE("[RED] Ocarina v2 raw map allocation failed");
    uint8_t *t = (uint8_t *)map.contents;
    memset(t, 0, map.length);
    for (size_t k = 1; k < cap; ++k) memset(t + k * DMSH_GMEM_MAP_ENTRY, 0xff, 8);

    NSMutableArray<id<MTLResource>> *pools = [NSMutableArray array];
    NSHashTable<id<MTLResource>> *declared = oot_shared_pool_buffers_on() ?
        [NSHashTable hashTableWithOptions:NSPointerFunctionsStrongMemory |
                                          NSPointerFunctionsObjectPointerPersonality] : nil;
    size_t n = 1, over = 0;
    uint64_t end = 0;
    pthread_mutex_lock(&g_mu);
    gen = atomic_load_explicit(&g_pool_gen, memory_order_relaxed);
    pidx_sort();
    for (int i = 0; i < g_npool; ++i) {
        const int index = g_pidx[i];
        const pool_ent *p = &g_pools[index];
        if (!oot_address_meets(p->lo, p->hi)) continue;
        pool_require_buffer(index);
        uint64_t lo = MAX((uint64_t)p->lo, end), hi = p->hi;
        if (lo >= hi) continue;
        const uint64_t delta = p->gpu - p->base;
        bool added = false;
        while (lo < hi) {
            if (n == cap) { ++over; break; }
            uint64_t sub_hi = hi;
            uint64_t next4g = ((lo >> 32) + 1) << 32;
            if (next4g > lo && next4g < sub_hi) sub_hi = next4g;
            if (sub_hi - lo > UINT32_MAX) sub_hi = lo + (1ull << 31);
            uint8_t *entry = t + n++ * DMSH_GMEM_MAP_ENTRY;
            uint64_t e[3] = {lo, sub_hi, delta};
            memcpy(entry, e, sizeof e);
            uint32_t span = (uint32_t)(sub_hi - lo);
            memcpy(entry + 28, &span, sizeof span);
            lo = sub_hi;
            added = true;
        }
        if (lo > end) end = lo;
        if (added && (!p->shared_buffer || ![declared containsObject:p->buf])) {
            if (p->shared_buffer) [declared addObject:p->buf];
            [pools addObject:p->buf];
        }
    }
    int registered = g_npool;
    pthread_mutex_unlock(&g_mu);

    // 2 MiB chunk direct hints at offset +24 (exact upstream nvn_mtl.m layout).
    for (size_t k = 1; k < n; ++k) {
        const uint64_t *e = (const uint64_t *)(t + k * DMSH_GMEM_MAP_ENTRY);
        if (e[1] <= e[0]) continue;
        uint64_t c0 = e[0] >> DMSH_GMEM_HINT_SHIFT, c1 = (e[1] - 1) >> DMSH_GMEM_HINT_SHIFT;
        if (k > 1) {
            uint64_t prev_end;
            memcpy(&prev_end, t + (k - 1) * DMSH_GMEM_MAP_ENTRY + 8, sizeof prev_end);
            if (prev_end > (c0 << DMSH_GMEM_HINT_SHIFT)) c0++;
        }
        if (k + 1 < n) {
            uint64_t next_lo;
            memcpy(&next_lo, t + (k + 1) * DMSH_GMEM_MAP_ENTRY, sizeof next_lo);
            if (next_lo < ((c1 + 1) << DMSH_GMEM_HINT_SHIFT)) { if (c1 == 0) continue; c1--; }
        }
        for (uint64_t c = c0; c <= c1 && c < (1ull << (32 - 13)); ++c) {
            uint32_t hint = (uint32_t)((c << 13) | (unsigned)k);
            memcpy(t + (size_t)(c % cap) * DMSH_GMEM_MAP_ENTRY + 24, &hint, sizeof hint);
        }
    }
    if (over) MLOG("[RED] Ocarina v2 raw map overflowed (%zu pools dropped)", over);
    NSMutableData *vector = [NSMutableData dataWithLength:pools.count * sizeof(id<MTLResource>)];
    if (pools.count) {
        id<MTLResource> __unsafe_unretained *objects = (id<MTLResource> __unsafe_unretained *)vector.mutableBytes;
        [pools getObjects:objects range:NSMakeRange(0, pools.count)];
    }
    g_oot_raw_v2_map = map;
    g_oot_raw_v2_map_gpu = gpu;
    g_oot_raw_v2_pools = pools;
    g_oot_raw_v2_pool_vector = vector;
    g_oot_raw_v2_gen = gen;
    static int reports;
    if (reports++ < 4)
        MLOG("Ocarina v2 raw map: %zu ranges / %d registered pools, %lu buffers, 8192+2MiB-hints (gen %llu)",
             n - 1, registered, (unsigned long)pools.count, (unsigned long long)gen);
}

static uint64_t oot_raw_map_bind_v2(id<MTLCommandEncoder> enc, int stage, int metal_vertex, int writes) {
    oot_raw_map_snapshot_v2();
    id<MTLResource> __unsafe_unretained map = g_oot_raw_v2_map;
    static struct {
        uint64_t encoder_epoch, map_generation;
        unsigned read_lanes, write_lanes;
    } declared;
    enum { compute_lane, vertex_lane, fragment_lane, object_lane, mesh_lane };
    unsigned lane_index = stage == 5 || stage == 2 || metal_vertex == -1 ? compute_lane :
                          stage == 3 ? object_lane : stage == 4 ? mesh_lane :
                          metal_vertex ? vertex_lane : fragment_lane;
    unsigned lane = 1u << lane_index;
    if (declared.encoder_epoch != g_legacy_use.epoch || declared.map_generation != g_oot_raw_v2_gen) {
        declared.encoder_epoch = g_legacy_use.epoch;
        declared.map_generation = g_oot_raw_v2_gen;
        declared.read_lanes = declared.write_lanes = 0;
    }
    const bool dedup = oot_raw_map_dedup_on();
    bool first_read = !dedup || !(declared.read_lanes & lane);
    bool first_write = writes && (!dedup || !(declared.write_lanes & lane));
    if (!first_read && !first_write) return g_oot_raw_v2_map_gpu;
    if (first_read) {
        legacy_hold_descriptor_table(g_oot_raw_v2_map, g_oot_raw_v2_pools, nil);
        if (!writes && (lane_index == vertex_lane || lane_index == fragment_lane)) {
            [(id<MTLRenderCommandEncoder>)enc useResource:map usage:MTLResourceUsageRead
                                                   stages:MTLRenderStageVertex | MTLRenderStageFragment];
        } else {
            oot_raw_use(enc, &map, 1, MTLResourceUsageRead, stage, metal_vertex);
        }
    }
    const id<MTLResource> __unsafe_unretained *resources =
        (const id<MTLResource> __unsafe_unretained *)g_oot_raw_v2_pool_vector.bytes;
    if (!writes && (lane_index == vertex_lane || lane_index == fragment_lane)) {
        if (g_oot_raw_v2_pools.count)
            [(id<MTLRenderCommandEncoder>)enc useResources:resources count:g_oot_raw_v2_pools.count
                                                     usage:MTLResourceUsageRead
                                                    stages:MTLRenderStageVertex | MTLRenderStageFragment];
        declared.read_lanes |= (1u << vertex_lane) | (1u << fragment_lane);
    } else {
        oot_raw_use(enc, resources, g_oot_raw_v2_pools.count,
            MTLResourceUsageRead | (writes ? MTLResourceUsageWrite : 0), stage, metal_vertex);
        declared.read_lanes |= lane;
        if (writes) declared.write_lanes |= lane;
    }
    return g_oot_raw_v2_map_gpu;
}
