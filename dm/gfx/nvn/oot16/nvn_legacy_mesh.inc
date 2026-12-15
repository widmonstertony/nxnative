// NVN2 task/mesh replay using Metal 3 encoders (iOS 16, Apple GPU family 7+).
// Adapted from seedds/nxnative 02c91cd4 nvn_geometry.inc, MIT.
// Pipeline construction is synchronous: no draw is silently omitted while a
// pipeline builds. Unsupported hardware and invalid ABI records fail explicitly.
static struct { int on; NvShader *ts, *ms; uint32_t first, count; } g_legacy_mesh;
static safe_indirect_draw g_legacy_mesh_indirect;
static id<MTLFunction> g_legacy_grid_object, g_legacy_grid_mesh;
static int legacy_grid_functions(NvShader *ms) {
    static NSMutableDictionary<NSString *, id> *cache;
    if (!cache) cache = [NSMutableDictionary dictionary];
    NSString *key = [NSString stringWithFormat:@"%.16s", ms->key];
    NSArray *functions = cache[key];
    if (!functions) {
        NSString *path = [NSString stringWithFormat:@"%@/%@_bg.metallib", g_msl_dir, key];
        NSError *error = nil;
        id<MTLLibrary> library = lib_from_file(path, &error);
        id<MTLFunction> object = [library newFunctionWithName:@"tt_mesh_grid"];
        id<MTLFunction> mesh = [library newFunctionWithName:@"main0"];
        if (!object || !mesh) {
            MLOG("[RED] Missing matching Metal 3 mesh grid companion %s: %s", ms->key, error.localizedDescription.UTF8String ?: "missing entry point");
            functions = @[];
        } else {
            functions = @[object, mesh];
        }
        cache[key] = functions;
    }
    if (functions.count != 2) return 0;
    g_legacy_grid_object = functions[0];
    g_legacy_grid_mesh = functions[1];
    return 1;
}
// The no-task grid companion accepts a one-word mesh payload. Resolve its
// two-word indirect record in the object stage, after the prior encoder.
// Each of the 64 possible blocks names at most 1024 actual mesh groups.
static id<MTLBuffer> oot_grid_record;
static NSUInteger oot_grid_offset;
static NSString *const oot_grid_source = @"#include <metal_stdlib>\n"
"using namespace metal;\n"
"struct tt_mesh_block { uint first; };\n"
"[[object]] void oot_record_grid(uint block [[threadgroup_position_in_grid]],\n"
"                               const device uint *record [[buffer(29)]],\n"
"                               object_data tt_mesh_block& payload [[payload]],\n"
"                               mesh_grid_properties grid) {\n"
"    uint count = record[0], first = record[1];\n"
"    if (count > 65535u || count > UINT_MAX - first) count = 0;\n"
"    uint start = block * 1024u;\n"
"    uint live = start < count ? min(count - start, 1024u) : 0u;\n"
"    payload.first = live ? first + start : 0u;\n"
"    grid.set_threadgroups_per_grid(uint3(live, 1, 1));\n"
"}\n";
static bool oot_bind_grid_record(const p_draw *command) {
    static int enabled = -1, attempted;
    static id<MTLFunction> object;
    if (enabled < 0) enabled = oot_raw_game() && getenv("DM_NVN_OOT_OBJECT_GRID") != NULL;
    if (!enabled || !command->ind || (command->ind & 3) || command->mdi_cnt) return false;
    if (!attempted) {
        attempted = 1;
        NSError *error = nil;
        id<MTLLibrary> lib = [g_dev newLibraryWithSource:oot_grid_source options:nil error:&error];
        object = [lib newFunctionWithName:@"oot_record_grid"];
        if (!object) MLOG("Ocarina record-grid compiler: %s", error.localizedDescription.UTF8String ?: "missing entry");
    }
    void *raw = NULL; uint64_t off = 0;
    if (!object || !mtl_addr(command->ind, 2 * sizeof(uint32_t), &raw, &off)) return false;
    id<MTLBuffer> record = (__bridge id<MTLBuffer>)raw;
    if ((off & 3) || off > record.length || record.length - off < 8) return false;
    // Match the converter's read ordering even when the previous render
    // pass wrote this record indirectly through a storage buffer.
    if (g_enc) rp_end();
    if (g_blit) { enc_b_end(g_blit); g_blit = nil; }
    oot_grid_record = record;
    oot_grid_offset = (NSUInteger)off;
    g_legacy_grid_object = object;
    static unsigned reports;
    if (reports++ < 8) MLOG("Ocarina bounded object grid read a no-task record in the draw");
    return true;
}

static bool oot_landed_no_task_grid(const p_draw *command, NvShader *mesh,
                                    uint32_t *count, uint32_t *first) {
    if (!g_oot_material_exact_posts || !oot_material_same_replay() ||
        !command->ind || (command->ind & 3) || command->mdi_cnt ||
        command->ind > UINT64_MAX - 2 * sizeof(uint32_t)) return false;

    // Read exactly the two words used by safe_args. The writer journal,
    // deferred uploads and report queue must all agree before using them.
    uint32_t record[2];
    const p_bind_buf binding = {.addr = command->ind, .size = sizeof record};
    if (rc_inflight_report(binding.addr) != LEGACY_REPORT_MEMORY ||
        rc_inflight_report(binding.addr + sizeof(uint32_t)) != LEGACY_REPORT_MEMORY ||
        !oot_read_material_words(&binding, 0, record, sizeof record, true) ||
        !oot_material_finish_read(true)) return false;

    // Use the same object/mesh companion and group bounds as the converter.
    // Its direct dispatch consumes {count, first} from an immutable arena slice.
    if (!legacy_grid_functions(mesh)) return false;
    *first = record[1];
    *count = record[0] <= 65535u && record[0] <= UINT32_MAX - *first ? record[0] : 0;
    return true;
}

static bool oot_landed_no_task_grid_on(void) {
    static uint64_t checked_frame = UINT64_MAX;
    static bool enabled;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (frame != checked_frame) {
        const char *value = getenv("DM_NVN_OOT_LANDED_MESH_RECORD");
        enabled = oot_raw_dynamic_chain() && !strcmp(TONTON_SHADER_CHAIN, "70fa6008c58d") &&
            (!value || !strcmp(value, "1"));
        checked_frame = frame;
    }
    return enabled;
}
static nvn_hmap g_legacy_mesh_pipelines = {.klen = sizeof(pso_key)};
static void draw(const p_draw *dw, const p_draw_idx *di);

static id<MTLFunction> oot_mtk_nop_fragment(void) {
    static id<MTLFunction> fn; static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSError *e = nil;
        id<MTLLibrary> l = [g_dev newLibraryWithSource:@"fragment void dm_mesh_nop() {}" options:nil error:&e];
        fn = [l newFunctionWithName:@"dm_mesh_nop"];
        if (!fn) MLOG("[RED] Ocarina empty mesh fragment function failed: %s", e.localizedDescription.UTF8String ?: "unknown");
    });
    return fn;
}

static id<MTLBuffer> oot_mesh_scratch(uint32_t **out_head) {
    static id<MTLBuffer> buf; static uint32_t *head; static dispatch_once_t once;
    dispatch_once(&once, ^{
        const unsigned n = 2048;
        buf = [g_dev newBufferWithLength:DMSH_MESH_SCRATCH_HEAD + (size_t)n * DMSH_MESH_SCRATCH_STRIDE
                                 options:MTLResourceStorageModeShared];
        if (!buf) MDIE("[RED] Failed to allocate Ocarina native mesh scratch buffer (%u slices)", n);
        head = (uint32_t *)buf.contents;
        memset(head, 0, DMSH_MESH_SCRATCH_HEAD);
        head[DMSH_MESH_SCRATCH_MASK] = n - 1;
        head[DMSH_MESH_SCRATCH_DONE] = (uint32_t)atomic_load_explicit(&g_done, memory_order_relaxed);
        res_add(buf); res_commit();
        atomic_store_explicit(&g_oot_mesh_scr, head, memory_order_release);
        MLOG("Ocarina native mesh scratch: %u slices of %u bytes (%.1f MiB)", n, DMSH_MESH_SCRATCH_STRIDE,
             (DMSH_MESH_SCRATCH_HEAD + (double)n * DMSH_MESH_SCRATCH_STRIDE) / (1024.0 * 1024.0));
    });
    if (out_head) *out_head = head;
    return buf;
}

static void oot_mesh_scratch_bind(id<MTLRenderCommandEncoder> encoder) {
    uint32_t *head = NULL;
    id<MTLBuffer> buf = oot_mesh_scratch(&head);
    uint32_t tag = (uint32_t)(g_fence + 1);
    if (!tag) tag = 1u;
    __atomic_store_n(head + DMSH_MESH_SCRATCH_TAG, tag, __ATOMIC_RELAXED);
    uint32_t over = __atomic_load_n(head + DMSH_MESH_SCRATCH_OVER, __ATOMIC_RELAXED);
    if (over) RED_ONCE(120, "Ocarina native mesh scratch overflow: %u groups found no free slice", over);
    [encoder useResource:buf usage:MTLResourceUsageRead | MTLResourceUsageWrite stages:MTLRenderStageMesh];
    [encoder setMeshBuffer:buf offset:0 atIndex:DMSH_MESH_SCRATCH_SLOT];
}

static id<MTLRenderPipelineState> legacy_mesh_pso(NvProg *program) {
    NvShader *ts = g_legacy_mesh.ts, *ms = g_legacy_mesh.ms, *fs = program->sh[1];
    const bool native = ms && ms->mesh_native;
    const bool tb = native && ts && ts->fn_border && oot_border_need(ts, 3);
    const bool mb = native && ms->fn_border && oot_border_need(ms, 4);
    const bool fb = fs && fs->rf.chain_v2 && fs->fn_border && oot_border_need(fs, 1);
    id<MTLFunction> obj_fn = native ? (ts ? (tb ? ts->fn_border : ts->fn) : ms->mesh_obj)
                                    : (ts ? ts->fn : g_legacy_grid_object);
    id<MTLFunction> mesh_fn = native ? (mb ? ms->fn_border : ms->fn) : (g_legacy_grid_mesh ?: ms->fn);
    pso_key key;
    pso_key_fill(&key, ms, fs, g_pass.cfmt, g_pass.dfmt, g_pass.sfmt, g_pass.samples, 0);
    memset(key.attr, 0, sizeof key.attr); memset(key.stream, 0, sizeof key.stream);
    key.fsfn = (__bridge void *)(obj_fn ?: mesh_fn);
    // Encode border specialization bits in attr[0] (unused for mesh pipelines)
    uint8_t mflags = (uint8_t)((tb ? 1u : 0u) | (mb ? 2u : 0u) | (fb ? 4u : 0u) | (native ? 8u : 0u));
    memcpy(&key.attr[0], &mflags, 1);
    id<MTLRenderPipelineState> cached = hm_get_id(&g_legacy_mesh_pipelines, &key);
    if (cached) return cached;
    MTLRenderPipelineDescriptor *raster = pso_desc(&key, ms, fs, fb ? fs->fn_border : nil, 0);
    if (!raster) MDIE("[RED] Mesh raster pipeline description rejected");
    MTLMeshRenderPipelineDescriptor *mesh = [MTLMeshRenderPipelineDescriptor new];
    mesh.meshFunction = mesh_fn;
    mesh.fragmentFunction = raster.fragmentFunction ?: (native ? oot_mtk_nop_fragment() : nil);
    mesh.maxTotalThreadsPerMeshThreadgroup = ms->mesh_threads;
    if (ts) {
        mesh.objectFunction = obj_fn;
        mesh.payloadMemoryLength = (ts->mesh_payload + 15u) & ~15u;
        mesh.maxTotalThreadsPerObjectThreadgroup = ts->mesh_threads;
    } else if (obj_fn) {
        mesh.objectFunction = obj_fn;
        mesh.payloadMemoryLength = 16;
        mesh.maxTotalThreadsPerObjectThreadgroup = 1;
    }
    mesh.rasterSampleCount = raster.rasterSampleCount;
    mesh.alphaToCoverageEnabled = raster.alphaToCoverageEnabled;
    mesh.depthAttachmentPixelFormat = raster.depthAttachmentPixelFormat;
    mesh.stencilAttachmentPixelFormat = raster.stencilAttachmentPixelFormat;
    for (int i = 0; i < 8; i++) mesh.colorAttachments[i] = raster.colorAttachments[i];
    NSError *error = nil;
    id<MTLRenderPipelineState> pipeline = [g_dev newRenderPipelineStateWithMeshDescriptor:mesh options:MTLPipelineOptionNone reflection:nil error:&error];
    if (!pipeline) MDIE("[RED] Task/mesh pipeline rejected task=%s mesh=%s fragment=%s: %s", ts ? ts->key : "-",ms->key,fs ? fs->key : "-",error.localizedDescription.UTF8String);
    if (ms->mesh_threads > pipeline.maxTotalThreadsPerMeshThreadgroup ||
        (ts && ts->mesh_threads > pipeline.maxTotalThreadsPerObjectThreadgroup))
        MDIE("[RED] Task/mesh workgroup exceeds pipeline thread limit");
    hm_put_id(&g_legacy_mesh_pipelines, &key, pipeline);
    return pipeline;
}
static void legacy_mesh_encode(id<MTLRenderCommandEncoder> encoder) {
    NvShader *ts = g_legacy_mesh.ts, *ms = g_legacy_mesh.ms;
    const safe_indirect_draw *indirect = &g_legacy_mesh_indirect;
    if (ms && ms->mesh_native) {
        if (ts) {
            g_args_dirty[3] = 1;
            if (!encode_args(encoder, ts, 3, 0)) MDIE("[RED] Native task argument binding failed");
        }
        g_args_dirty[4] = 1;
        if (!encode_args(encoder, ms, 4, 1)) MDIE("[RED] Native mesh argument binding failed");
        if (ms->rf.mesh_spill) oot_mesh_scratch_bind(encoder);
        MTLSize object_threads = MTLSizeMake(ts ? ts->mesh_threads : 1, 1, 1);
        MTLSize mesh_threads = MTLSizeMake(ms->mesh_threads, 1, 1);
        if (indirect->args) {
            [encoder useResource:indirect->args usage:MTLResourceUsageRead stages:MTLRenderStageObject | MTLRenderStageMesh];
            if (indirect->fence)
                [encoder waitForFence:indirect->fence beforeStages:MTLRenderStageObject];
            [encoder setObjectBuffer:indirect->args offset:indirect->args_off + 32 atIndex:DMSH_MESH_DRAW_SLOT];
            [encoder drawMeshThreadgroupsWithIndirectBuffer:indirect->args
                                       indirectBufferOffset:indirect->args_off + (ts ? 0u : 16u)
                                threadsPerObjectThreadgroup:object_threads
                                  threadsPerMeshThreadgroup:mesh_threads];
        } else {
            id<MTLBuffer> draw_buf = nil;
            size_t draw_off = arena_alloc(16, &draw_buf);
            const uint32_t draw_rec[4] = {g_legacy_mesh.count, g_legacy_mesh.first, 0, 0};
            memcpy((uint8_t *)draw_buf.contents + draw_off, draw_rec, sizeof draw_rec);
            [encoder setObjectBuffer:draw_buf offset:draw_off atIndex:DMSH_MESH_DRAW_SLOT];
            uint32_t og = ts ? g_legacy_mesh.count : (g_legacy_mesh.count + DMSH_MESH_GRID - 1u) / DMSH_MESH_GRID;
            if (og)
                [encoder drawMeshThreadgroups:MTLSizeMake(og, 1, 1)
                  threadsPerObjectThreadgroup:object_threads
                    threadsPerMeshThreadgroup:mesh_threads];
        }
        return;
    }
    id<MTLBuffer> first = indirect->args;
    size_t offset;
    if (oot_grid_record) {
        first = oot_grid_record;
        offset = oot_grid_offset;
    } else if (first) {
        offset = indirect->args_off + 16;
        MTLRenderStages stages = MTLRenderStageMesh | ((ts || g_legacy_grid_object) ? MTLRenderStageObject : 0);
        [encoder useResource:first usage:MTLResourceUsageRead stages:stages];
        if (indirect->fence)
            [encoder waitForFence:indirect->fence beforeStages:(ts || g_legacy_grid_object) ? MTLRenderStageObject : MTLRenderStageMesh];
    } else {
        offset = arena_alloc(16, &first);
        const uint32_t draw[4] = {
            g_legacy_grid_object ? g_legacy_mesh.count : g_legacy_mesh.first,
            g_legacy_grid_object ? g_legacy_mesh.first : 0, 0, 0
        };
        memcpy((uint8_t *)first.contents + offset, draw, sizeof draw);
    }
    if (ts) {
        g_args_dirty[3] = 1;
        if (!encode_args(encoder, ts, 3, 0)) MDIE("[RED] Task argument binding failed");
        [encoder setObjectBuffer:first offset:offset atIndex:29];
    }
    g_args_dirty[4] = 1;
    if (!encode_args(encoder, ms, 4, 1)) MDIE("[RED] Mesh argument binding failed");
    if (g_legacy_grid_object)
        [encoder setObjectBuffer:first offset:offset atIndex:29];
    else
        [encoder setMeshBuffer:first offset:offset atIndex:29];
    if (ms->checked_mesh) {
        id<MTLBuffer> events;
        size_t event_offset = arena_alloc(2 * sizeof(uint32_t), &events);
        memset((uint8_t *)events.contents + event_offset, 0, 2 * sizeof(uint32_t));
        [encoder setMeshBuffer:events offset:event_offset atIndex:27];
        NSString *stage = [NSString stringWithUTF8String:ms->key];
        uint64_t frame = atomic_load(&g_cur_frame), pass = g_stat_pass, draw = g_stat_draw + 1;
        uint32_t groups = g_legacy_mesh.count;
        if (g_commit_blocks) [g_commit_blocks addObject:^{
            const uint32_t *counts = (const uint32_t *)((const uint8_t *)events.contents + event_offset);
            MLOG("[mesh-check] F%llu pass=%llu draw=%llu mesh=%s groups=%u rejected-reads=%u invalid-triangles=%u",
                 (unsigned long long)frame, (unsigned long long)pass, (unsigned long long)draw,
                 stage.UTF8String, groups, counts[0], counts[1]);
        }];
    }
    MTLSize object_threads = MTLSizeMake(ts ? ts->mesh_threads : 1, 1, 1);
    MTLSize mesh_threads = MTLSizeMake(ms->mesh_threads, 1, 1);
    if (oot_grid_record)
        [encoder drawMeshThreadgroups:MTLSizeMake(64,1,1) threadsPerObjectThreadgroup:object_threads
            threadsPerMeshThreadgroup:mesh_threads];
    else if (indirect->args)
        [encoder drawMeshThreadgroupsWithIndirectBuffer:indirect->args
            indirectBufferOffset:indirect->args_off threadsPerObjectThreadgroup:object_threads
            threadsPerMeshThreadgroup:mesh_threads];
    else
        [encoder drawMeshThreadgroups:MTLSizeMake(g_legacy_grid_object ?
            (g_legacy_mesh.count + 1023u) / 1024u : g_legacy_mesh.count, 1, 1)
            threadsPerObjectThreadgroup:object_threads threadsPerMeshThreadgroup:mesh_threads];
}
static BOOL oot_foliage_compute_draw(const p_draw *command);
static BOOL oot_foliage_gpu_indirect(const p_draw *command, const p_bind_buf *input);
static BOOL oot_no_task_indirect_draw(const safe_indirect_draw *indirect, const p_draw *raw, NvProg *program);
static BOOL oot_task_compute_draw(const p_draw *command);
// Mode 1 compares the earlier inputs with the normal GPU checkpoint.
// Mode 2 can use matching inputs when no intervening commands can write them.
static bool g_oot_foliage_input_reuse_failed;
static int oot_foliage_checkpoint_mode(void) {
    static uint64_t last = UINT64_MAX;
    static int mode;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (last != frame) {
        const char *setting = getenv("DM_NVN_OOT_FOLIAGE_INPUT_AUDIT");
        mode = setting && !strcmp(setting, "2") ? 2 : setting && !strcmp(setting, "1") ? 1 : 0;
        last = frame;
    }
    return mode;
}

static bool oot_foliage_shared_words(uint64_t address, uint32_t words[2]) {
    void *resource;
    uint64_t offset = 0;
    if (!address || address > UINT64_MAX - 8 || !mtl_addr(address, 8, &resource, &offset)) return false;
    id<MTLBuffer> buffer = (__bridge id<MTLBuffer>)resource;
    if (buffer.storageMode != MTLStorageModeShared || offset > buffer.length || buffer.length - offset < 8)
        return false;
    const void *contents = buffer.contents;
    vm_size_t copied = 0;
    return contents && vm_read_overwrite(mach_task_self(),
        (vm_address_t)((const uint8_t *)contents + offset), 8, (vm_address_t)words, &copied) == KERN_SUCCESS && copied == 8;
}

static bool oot_foliage_early_compute_ready(uint32_t task_count);

static void oot_record_foliage_checkpoint(uint64_t frame, uint64_t record, const p_bind_buf *input) {
    if (!input->addr || input->size < 8 || record > UINT64_MAX - 8 || input->addr > UINT64_MAX - 8) return;
    g_oot_foliage_input_checkpoint.frame = frame;
    g_oot_foliage_input_checkpoint.replay_job = g_oot_foliage_replay_job;
    g_oot_foliage_input_checkpoint.record = record;
    g_oot_foliage_input_checkpoint.pointer = input->addr;
    g_oot_foliage_input_checkpoint.pool_generation = atomic_load_explicit(&g_pool_gen, memory_order_acquire);
    g_oot_foliage_input_checkpoint.written = false;
}

enum oot_foliage_watch_result {
    OOT_FOLIAGE_WATCH_READY, OOT_FOLIAGE_WATCH_UNAVAILABLE,
    OOT_FOLIAGE_WATCH_UNSEEN, OOT_FOLIAGE_WATCH_DIRECT, OOT_FOLIAGE_WATCH_RAW,
    OOT_FOLIAGE_WATCH_DEFERRED, OOT_FOLIAGE_WATCH_RAW_PENDING, OOT_FOLIAGE_WATCH_RAW_TOUCHED
};

static enum oot_foliage_watch_result oot_foliage_check_word(uint64_t address) {
    if (!g_oot_foliage_watch_active || g_oot_foliage_watch_pool !=
        atomic_load_explicit(&g_pool_gen, memory_order_acquire) ||
        g_oot_foliage_watch_sparse != nvn_sparse_gen()) return OOT_FOLIAGE_WATCH_UNAVAILABLE;
    for (unsigned i = 0; i < g_oot_foliage_watch_count; ++i) {
        const oot_foliage_watch *watch = &g_oot_foliage_watches[i];
        if (watch->address != address) continue;
        if (watch->regular_write) return OOT_FOLIAGE_WATCH_DIRECT;
        if (watch->raw_write) {
            const OotFoliageRawHistory *history = g_oot_foliage_raw_history;
            if (!history || !history->logged || history->logged != history->mapped)
                return OOT_FOLIAGE_WATCH_RAW;
            if (atomic_load_explicit(&history->pending, memory_order_acquire))
                return OOT_FOLIAGE_WATCH_RAW_PENDING;
            if (atomic_load_explicit(&history->touched, memory_order_acquire) & (1u << i))
                return OOT_FOLIAGE_WATCH_RAW_TOUCHED;
        }
        if (g_nubd && ubd_hits(address, address + 8)) return OOT_FOLIAGE_WATCH_DEFERRED;
        for (int j = 0; j < g_npost; ++j) {
            const post_op *post = &g_post[j];
            const uint64_t start = post->kind == 1 ? (uintptr_t)post->val : post->addr;
            const unsigned size = post->kind == 1 ? sizeof *post->val : 16;
            if (oot_foliage_record_overlaps(address, start, size)) return OOT_FOLIAGE_WATCH_DEFERRED;
        }
        return OOT_FOLIAGE_WATCH_READY;
    }
    return OOT_FOLIAGE_WATCH_UNSEEN;
}

static const oot_foliage_watch *oot_foliage_direct_writer(uint64_t address) {
    if (!g_oot_foliage_raw_history) return NULL;
    for (unsigned i = 0; i < g_oot_foliage_watch_count; ++i) {
        const oot_foliage_watch *watch = &g_oot_foliage_watches[i];
        if (watch->regular_write && watch->address == address) return watch;
    }
    return NULL;
}

typedef struct {
    unsigned checks, no_checkpoint, pending_record, pending_pointer, out_of_range, empty, matches, used;
    bool rejected;
} oot_foliage_record_stats;
static oot_foliage_record_stats g_oot_foliage_records[2];
static struct { unsigned checks, matches, used; bool rejected; } g_oot_foliage_job_pair;

static int oot_foliage_job_pair_mode(uint64_t frame) {
    static uint64_t checked = UINT64_MAX;
    static int mode;
    if (checked != frame) {
        const char *option = getenv("DM_NVN_OOT_FOLIAGE_JOB_PAIR");
        mode = option && !strcmp(option, "1") ? 1 : option && !strcmp(option, "2") ? 2 : 0;
        checked = frame;
    }
    return mode;
}

static int oot_foliage_record_mode(uint64_t frame) {
    static uint64_t checked = UINT64_MAX;
    static int mode;
    if (checked != frame) {
        const char *option = getenv("DM_NVN_OOT_ORDERED_FOLIAGE_RECORD");
        mode = option && !strcmp(option, "1") ? 1 : option && !strcmp(option, "2") ? 2 : 0;
        checked = frame;
    }
    return mode;
}

static bool oot_landed_foliage_record(const p_draw *draw, const p_bind_buf *input,
        uint32_t words[2], uint32_t pointer[2], oot_foliage_record_stats *stats) {
    // The synchronous checkpoint starts a writer journal covering the current
    // replay and any not-yet-completed physical submission. Each range still
    // goes through the same deferred-write and pending-GPU checks as a material
    // read. A missing checkpoint, pool remap or incomplete proof keeps the
    // ordered GPU conversion in place.
    const uint64_t generation = atomic_load_explicit(&g_pool_gen, memory_order_acquire);
    if (g_oot_material_checkpoint_frame == UINT64_MAX ||
        g_oot_material_checkpoint_generation != generation ||
        atomic_load_explicit(&g_last_commit_error, memory_order_acquire)) {
        ++stats->no_checkpoint;
        return false;
    }
    const p_bind_buf record = {.addr = draw->ind, .size = 8};
    const bool ordinary_record = rc_inflight_report(record.addr) == LEGACY_REPORT_MEMORY &&
        rc_inflight_report(record.addr + 4) == LEGACY_REPORT_MEMORY;
    bool record_ready = ordinary_record && oot_read_material_words(&record, 0, words, 8, true);
    bool pointer_ready = record_ready && oot_read_material_words(input, 0, pointer, 8, true);
    if (ordinary_record && !pointer_ready && g_oot_foliage_watch_active && input->size >= 8) {
        const enum oot_foliage_watch_result record_proof = oot_foliage_check_word(record.addr);
        const enum oot_foliage_watch_result pointer_proof = oot_foliage_check_word(input->addr);
        if (stats->checks <= 4 || stats->checks % 240 == 0) {
            const OotFoliageRawHistory *history = g_oot_foliage_raw_history;
            MLOG("Ocarina foliage range proof: record=%#llx status=%d pointer=%#llx status=%d watches=%u raw-logged=%u raw-mapped=%u pending=%u touched=%#x last=%.16s pass=%llu same-command=%u",
                (unsigned long long)record.addr, record_proof, (unsigned long long)input->addr,
                pointer_proof, g_oot_foliage_watch_count, history ? history->logged : 0,
                history ? history->mapped : 0, history ? atomic_load(&history->pending) : 0,
                history ? atomic_load(&history->touched) : 0, history ? history->last_shader : "-",
                history ? (unsigned long long)history->last_pass : 0ull, history && history->last_command == g_cb);
        }
        if (!record_ready && record_proof == OOT_FOLIAGE_WATCH_READY)
            record_ready = oot_foliage_shared_words(record.addr, words);
        if (record_ready) {
            pointer_ready = oot_read_material_words(input, 0, pointer, 8, true);
            if (!pointer_ready && pointer_proof == OOT_FOLIAGE_WATCH_READY &&
                rc_inflight_report(input->addr) == LEGACY_REPORT_MEMORY &&
                rc_inflight_report(input->addr + 4) == LEGACY_REPORT_MEMORY)
                pointer_ready = oot_foliage_shared_words(input->addr, pointer);
        }
    }
    if (!record_ready) {
        ++stats->pending_record;
        if (stats->checks % 240 == 0) {
            uint32_t candidate[2];
            const unsigned tracked = gpu_write_hit_epoch(record.addr, record.size) > g_gpu_write_synced_epoch;
            const unsigned overflow = g_gpu_write_over_epoch > g_gpu_write_synced_epoch;
            const unsigned report = rc_inflight_report(record.addr) != LEGACY_REPORT_MEMORY ||
                rc_inflight_report(record.addr + 4) != LEGACY_REPORT_MEMORY;
            const unsigned deferred = (g_nubd && ubd_hits(record.addr, record.addr + 8)) ||
                oot_material_has_post_write(record.addr, record.size);
            const unsigned pointer_ready = oot_read_material_words(input, 0, candidate, 8, true);
            MLOG("Ocarina foliage writer: record=%#llx tracked=%u overflow=%u report=%u deferred=%u pointer-ready=%u",
                (unsigned long long)record.addr, tracked, overflow, report, deferred, pointer_ready);
        }
        return false;
    }
    if (!pointer_ready || generation != atomic_load_explicit(&g_pool_gen, memory_order_acquire) ||
        (g_oot_foliage_watch_active && g_oot_foliage_watch_sparse != nvn_sparse_gen())) {
        ++stats->pending_pointer;
        return false;
    }
    if (!words[0]) {
        ++stats->empty;
        return true;
    }
    if (words[0] > UINT32_MAX - words[1] || words[1] > INT32_MAX ||
        !oot_foliage_early_compute_ready(words[0])) {
        ++stats->out_of_range;
        return false;
    }
    return true;
}

static void legacy_mesh_draw(const p_draw *command) {
    if (!command->count && !command->ind) return;
    if (command->first < 0 || command->count < 0 ||
        (uint64_t)(uint32_t)command->first + (uint32_t)command->count > UINT32_MAX)
        MDIE("[RED] Invalid task/mesh dispatch range");
    if (![g_dev supportsFamily:MTLGPUFamilyApple7] && ![g_dev supportsFamily:MTLGPUFamilyMac2])
        MDIE("[RED] NVN2 mesh draw requires Apple GPU family 7 or Mac GPU family 2");
    if (!S.prog) MDIE("[RED] Mesh draw without a bound graphics program");
    NvProg *program = prog_get(S.prog);
    NvShader *ts = program ? program->sh[3] : nil, *ms = program ? program->sh[4] : nil;
    if ((ts && (ts->mesh_kind != 1 || !ts->fn)) || !ms || ms->mesh_kind != 2 || !ms->fn || (!ts && !ms->mesh_notask))
        MDIE("[RED] Mesh draw has missing or mismatched task/mesh stages");
    // End the pass before landing deferred updates, preserving GPU order for
    // storage and uniform reads of both additional stages.
    if (g_nubd) { rp_end(); ubd_flush(); }
    g_legacy_mesh_indirect = (safe_indirect_draw){0};
    uint32_t count = command->count, first = command->first;
    if (command->ind && !ts && oot_no_task_indirect_draw(NULL, command, program))
        return;
    const p_bind_buf *input = &S.ssbo[3][0];
    const int foliage_mode = command->ind && !(command->ind & 3u) && ts && !command->mdi_cnt &&
        !memcmp(ts->key, "99280b7b8aae78df", 16) ? oot_foliage_checkpoint_mode() : 0;
    const bool audit_depth = foliage_mode && !memcmp(ms->key, "65a079a285d693a0", 16);
    const bool audit_color = foliage_mode && !memcmp(ms->key, "eb021183bf9b0092", 16);
    uint64_t audit_frame = 0;
    uint32_t peek_record[2] = {0}, peek_pointer[2] = {0};
    bool audit_matches = false, audit_written = true, audit_peek = false, job_pair = false;
    int job_pair_mode = 0;
    if (audit_depth || audit_color) {
        audit_frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
        if (audit_color) {
            const bool same_frame = g_oot_foliage_input_checkpoint.frame == audit_frame;
            const bool same_inputs = g_oot_foliage_input_checkpoint.record == command->ind &&
                g_oot_foliage_input_checkpoint.pointer == input->addr && input->size >= 8 &&
                g_oot_foliage_input_checkpoint.pool_generation == atomic_load_explicit(&g_pool_gen, memory_order_acquire);
            job_pair_mode = oot_foliage_job_pair_mode(audit_frame);
            const bool same_job = job_pair_mode && !g_oot_foliage_job_pair.rejected &&
                g_oot_foliage_replay_job && g_oot_foliage_input_checkpoint.replay_job == g_oot_foliage_replay_job;
            audit_matches = same_inputs && (same_frame || same_job);
            audit_written = g_oot_foliage_input_checkpoint.written;
            audit_peek = audit_matches && !audit_written &&
                oot_foliage_shared_words(command->ind, peek_record) &&
                oot_foliage_shared_words(input->addr, peek_pointer);
            job_pair = !same_frame && same_job && audit_peek;
            if (job_pair) {
                ++g_oot_foliage_job_pair.checks;
                if (g_oot_foliage_job_pair.checks <= 4 || g_oot_foliage_job_pair.checks % 240 == 0)
                    MLOG("Ocarina foliage job pair: checks=%u matched=%u used=%u",
                        g_oot_foliage_job_pair.checks, g_oot_foliage_job_pair.matches, g_oot_foliage_job_pair.used);
            }
        }
        g_oot_foliage_input_checkpoint.record = 0;
    }
    const bool verify_landed = audit_depth || (audit_color && !audit_peek);
    const int depth_mode = verify_landed && command->ind <= UINT64_MAX - 8 ?
        oot_foliage_record_mode(audit_frame) : 0;
    oot_foliage_record_stats *stats = &g_oot_foliage_records[audit_color ? 1 : 0];
    const char *record_stage = audit_color ? "color" : "depth";
    uint32_t landed_depth[2], landed_input[2];
    bool landed_depth_ready = false;
    if (depth_mode && !stats->rejected) {
        ++stats->checks;
        landed_depth_ready = oot_landed_foliage_record(command, input, landed_depth, landed_input, stats);
        if (stats->checks <= 4 || stats->checks % 240 == 0)
            MLOG("Ocarina ordered foliage record: stage=%s checks=%u no-checkpoint=%u pending-record=%u pending-pointer=%u out-of-range=%u empty=%u matched=%u used=%u",
                record_stage, stats->checks, stats->no_checkpoint,
                stats->pending_record, stats->pending_pointer, stats->out_of_range, stats->empty,
                stats->matches, stats->used);
        if (landed_depth_ready && depth_mode == 1 && stats->matches >= 4 &&
            stats->checks % 240 != 0) {
            if (!landed_depth[0]) {
                if (audit_depth) oot_record_foliage_checkpoint(audit_frame, command->ind, input);
                ++stats->used;
                g_legacy_grid_object = g_legacy_grid_mesh = nil;
                return;
            }
            p_draw ready = *command;
            ready.count = (int32_t)landed_depth[0];
            ready.first = (int32_t)landed_depth[1];
            ready.ind = 0;
            if (audit_depth) oot_record_foliage_checkpoint(audit_frame, command->ind, input);
            g_oot_foliage_known_input = true;
            const BOOL drawn = oot_foliage_compute_draw(&ready);
            g_oot_foliage_known_input = false;
            if (drawn) {
                ++stats->used;
                g_legacy_grid_object = g_legacy_grid_mesh = nil;
                return;
            }
            g_oot_foliage_input_checkpoint.record = 0;
        }
    }
    static unsigned early_audits, early_comparisons, early_checks, early_uses;
    static unsigned early_missing, early_pending, early_written;
    uint32_t early[2];
    bool early_ready = false;
    if (audit_depth && foliage_mode == 2 && !oot_foliage_early_rejected) {
        const char *option = getenv("DM_NVN_OOT_FOLIAGE_EARLY_RECORD");
        if (option && (!strcmp(option, "1") || !strcmp(option, "2"))) {
            ++early_checks;
            if (g_oot_foliage_early.record != command->ind || g_oot_foliage_early.draw != g_exec_cur)
                ++early_missing;
            else if (g_oot_foliage_early.invalidated ||
                g_oot_foliage_early.pool_generation != atomic_load_explicit(&g_pool_gen, memory_order_acquire))
                ++early_written;
            else if (g_oot_foliage_early.command.status != MTLCommandBufferStatusCompleted)
                ++early_pending;
            else
                early_ready = !atomic_load_explicit(&g_last_commit_error, memory_order_acquire) &&
                    oot_foliage_shared_words(command->ind, early) && early[0] && early[0] <= 65535 &&
                    early[0] <= UINT32_MAX - early[1];
            g_oot_foliage_early.record = 0;
            g_oot_foliage_early.command = nil;
            if (early_checks <= 4 || early_checks % 300 == 0)
                MLOG("Ocarina early foliage launch: checks=%u missing=%u changed=%u pending=%u compared=%u matched=%u used=%u",
                    early_checks, early_missing, early_written, early_pending, early_comparisons, early_audits, early_uses);
            if (early_ready && !strcmp(option, "2") && early_audits >= 3 &&
                early_checks % 300 != 0 && early[1] <= INT32_MAX && oot_foliage_early_compute_ready(early[0])) {
                p_draw ready = *command;
                ready.count = (int32_t)early[0]; ready.first = (int32_t)early[1]; ready.ind = 0;
                oot_record_foliage_checkpoint(audit_frame, command->ind, input);
                g_oot_foliage_known_input = true;
                const BOOL drawn = oot_foliage_compute_draw(&ready);
                g_oot_foliage_known_input = false;
                if (drawn) {
                    ++early_uses;
                    g_legacy_grid_object = g_legacy_grid_mesh = nil;
                    return;
                }
                g_oot_foliage_input_checkpoint.record = 0;
            }
        }
    }
    static unsigned no_task_checks, no_task_landed;
    bool landed_grid = false;
    if (command->ind && !ts && oot_landed_no_task_grid_on()) {
        landed_grid = oot_landed_no_task_grid(command, ms, &count, &first);
        no_task_landed += landed_grid;
        if (++no_task_checks <= 4 || no_task_checks % 4096 == 0)
            MLOG("Ocarina no-task grid records: %u/%u available without conversion", no_task_landed, no_task_checks);
        if (landed_grid && !count) {
            g_legacy_grid_object = g_legacy_grid_mesh = nil;
            return;
        }
    }
    bool record_grid = false;
    if (command->ind && !ts && !landed_grid && legacy_grid_functions(ms))
        record_grid = oot_bind_grid_record(command);
    static unsigned reused, checked;
    const bool verify_pair = job_pair && (job_pair_mode != 1 || g_oot_foliage_job_pair.matches < 4 ||
        g_oot_foliage_job_pair.checks % 240 == 0);
    const bool verify = audit_peek && (++checked % 300 == 0 || verify_pair);
    const bool reuse_foliage = foliage_mode == 2 && audit_color && audit_peek && !verify && !g_oot_foliage_input_reuse_failed;
    if (reuse_foliage) {
        first = peek_record[1];
        count = peek_record[0] <= 65535 && peek_record[0] <= UINT32_MAX - first ? peek_record[0] : 0;
        if (job_pair) ++g_oot_foliage_job_pair.used;
        if (++reused <= 8 || reused % 300 == 0)
            MLOG("Ocarina reused completed foliage input for %u color draws", reused);
        if (!count) return;
    }
    if (command->ind && !record_grid && !reuse_foliage && !landed_grid) {
        if ((audit_depth || audit_color) && command->ind <= UINT64_MAX - 8 &&
            oot_foliage_gpu_indirect(command, input)) {
            g_legacy_grid_object = g_legacy_grid_mesh = nil;
            return;
        }
        p_draw grid = *command;
        // The classic draw record still carries the unchanged guest address.
        // A nonzero count here selects the no-task conversion only.
        if (!ts) {
            if (!legacy_grid_functions(ms)) return;
            grid.count = 1;
        }
        if (!safe_indirect_prepare(&grid, NULL, &g_legacy_mesh_indirect)) {
            g_legacy_grid_object = g_legacy_grid_mesh = nil;
            RED_ONCE(178, "DrawMeshTasksIndirect could not prepare the GPU-written record");
            return;
        }
        if (!ts && oot_no_task_indirect_draw(&g_legacy_mesh_indirect, NULL, program)) {
            g_legacy_mesh_indirect = (safe_indirect_draw){0};
            g_legacy_grid_object = g_legacy_grid_mesh = nil;
            return;
        }
        static int synchronous = -1, no_task_async = -1;
        if (synchronous < 0)
            synchronous = oot_raw_game() && getenv("DM_NVN_OOT_MESH_DIRECT_READBACK") != NULL;
        if (no_task_async < 0)
            no_task_async = oot_raw_game() && getenv("DM_NVN_OOT_NO_TASK_ASYNC") != NULL;
        // The grid shader itself handles an empty draw. One object group
        // makes zero mesh groups safe even when the GPU generates count zero.
        if (synchronous && (ts || !no_task_async)) {
            // Conversion is in this command buffer and writes a shared arena
            // record. Commit it in queue order, as a normal segment would,
            // before reading the two fields and issuing a positive grid.
            id<MTLCommandBuffer> completed = g_cb;
            id<MTLBuffer> record = g_legacy_mesh_indirect.args;
            size_t offset = g_legacy_mesh_indirect.args_off;
            up_flush();
            // Replay-only retirements already removed from their owners are
            // safe to release when this segment completes. Leave retirements
            // from guest threads and the guest fence on the final segment.
            NSArray<NvDeferredRelease *> *retired = defer_take_cut_batch();
            res_commit();
            gpu_tag(completed);
            oot_sample_command_commit(completed, "mesh-record-readback");
            [completed commit];
            atomic_fetch_add_explicit(&g_cut_committed_diag, 1, memory_order_relaxed);
            const uint64_t wait_started = oot_compat_begin();
            [completed waitUntilCompleted];
            enum oot_compat_phase wait_phase = OOT_INDIRECT_MESH_WAIT;
            if (audit_depth) wait_phase = OOT_FOLIAGE_DEPTH_WAIT;
            if (audit_color) wait_phase = OOT_FOLIAGE_COLOR_WAIT;
            oot_compat_end(wait_phase, wait_started);
            defer_release_batch(retired);
            res_commit();
            if (completed.error)
                atomic_store(&g_last_commit_error, 1);
            legacy_set_replay_command(replay_cb());
            g_legacy_mesh_indirect = (safe_indirect_draw){0};
            if (completed.error || !record.contents) {
                static unsigned failures;
                if (failures++ < 4) {
                    uint64_t frame = atomic_load(&g_cur_frame);
                    MLOG("[RED] Ocarina mesh checkpoint failure frame %llu after pass %llu; upcoming task %s mesh %s: %s",
                         (unsigned long long)frame, (unsigned long long)g_stat_pass, ts ? ts->key : "-", ms->key,
                         completed.error.localizedDescription.UTF8String ?: "missing shared record");
                    if (completed.error) log_encoder_errors(completed.error, g_fence + 1);
                }
                g_legacy_grid_object = g_legacy_grid_mesh = nil;
                return;
            }
            if (audit_depth && g_oot_foliage_raw_history && (stats->checks <= 4 || stats->checks % 240 == 0)) {
                const OotFoliageRawHistory *history = g_oot_foliage_raw_history;
                unsigned record_bit = 0, pointer_bit = 0;
                for (unsigned i = 0; i < g_oot_foliage_watch_count; ++i) {
                    const uint64_t address = g_oot_foliage_watches[i].address;
                    if (address == command->ind) record_bit = 1u << i;
                    if (address == input->addr) pointer_bit = 1u << i;
                }
                const unsigned touched = atomic_load_explicit(&history->touched, memory_order_acquire);
                MLOG("Ocarina foliage raw completed: shader=%.16s pass=%llu pending=%u record-pool=%u pointer-pool=%u",
                    history->last_shader, (unsigned long long)history->last_pass, atomic_load(&history->pending),
                    !!(touched & record_bit), !!(touched & pointer_bit));
            }
            const char *material_option = getenv("DM_NVN_OOT_MATERIAL_PLAN");
            if (g_oot_cut_vis_audit ||
                (material_option && material_option[0] >= '1' && material_option[0] <= '4' && !material_option[1]))
                oot_material_queue_checkpoint(atomic_load_explicit(&g_cur_frame, memory_order_relaxed));
            else
                g_oot_material_checkpoint_frame = UINT64_MAX;
            g_oot_cut_vis_landed = (unsigned)g_npost;
            const uint32_t *fields = (const uint32_t *)((const uint8_t *)record.contents + offset);
            count = ts ? fields[0] : fields[4];
            first = ts ? fields[4] : fields[5];
            if (audit_depth) {
                oot_record_foliage_checkpoint(audit_frame, command->ind, input);
                if (input->size >= 8) {
                    oot_foliage_watch_word(command->ind);
                    oot_foliage_watch_word(input->addr);
                }
            }
            if (landed_depth_ready) {
                uint32_t actual_input[2];
                if (landed_depth[0] == count && landed_depth[1] == first &&
                    oot_foliage_shared_words(input->addr, actual_input) &&
                    !memcmp(landed_input, actual_input, sizeof actual_input)) {
                    ++stats->matches;
                } else {
                    stats->rejected = true;
                    MLOG("[RED] Ocarina ordered foliage input differs from the completed input at %s (%u,%u vs %u,%u)",
                        record_stage, landed_depth[0], landed_depth[1], count, first);
                }
            }
            if (early_ready) {
                ++early_comparisons;
                if (early[0] == count && early[1] == first)
                    ++early_audits;
                else {
                    oot_foliage_early_rejected = true;
                    MLOG("Ocarina early foliage launch differed from the ordered GPU record; leaving the depth checkpoint enabled");
                }
            }
            if (audit_color) {
                static unsigned total, reusable, mismatches;
                ++total;
                uint32_t landed_pointer[2];
                const uint32_t checked = peek_record[0] <= 65535 && peek_record[0] <= UINT32_MAX - peek_record[1]
                    ? peek_record[0] : 0;
                const bool equal = audit_peek && checked == count && peek_record[1] == first &&
                    oot_foliage_shared_words(input->addr, landed_pointer) &&
                    !memcmp(peek_pointer, landed_pointer, sizeof peek_pointer);
                reusable += equal;
                mismatches += audit_peek && !equal;
                if (job_pair) {
                    if (equal) ++g_oot_foliage_job_pair.matches;
                    else {
                        g_oot_foliage_job_pair.rejected = true;
                        MLOG("[RED] Ocarina foliage job pair differed from the completed record");
                    }
                } else if (audit_peek && !equal) {
                    // An unexpected writer or mapping invalidates early reuse
                    // for the lifetime of this game process.
                    g_oot_foliage_input_reuse_failed = true;
                }
                if (total <= 16 || total % 300 == 0 || (audit_peek && !equal))
                    MLOG("Ocarina foliage input audit: draws=%u reusable=%u mismatches=%u same=%u written=%u writer=%s address=%#llx size=%llu record=%#llx pointer=%#llx",
                         total, reusable, mismatches, audit_matches, audit_written,
                         audit_written ? g_oot_foliage_input_checkpoint.writer ?: "unknown" : "-",
                         (unsigned long long)g_oot_foliage_input_checkpoint.writer_address,
                         (unsigned long long)g_oot_foliage_input_checkpoint.writer_size,
                         (unsigned long long)command->ind, (unsigned long long)input->addr);
            }
            static unsigned nonzero, zero;
            if (count ? nonzero++ < 32 : zero++ < 4)
                MLOG("Ocarina verified mesh record: task=%s mesh=%s count=%u first=%u",
                     ts ? ts->key : "-", ms->key, count, first);
            if (!count) {
                g_legacy_grid_object = g_legacy_grid_mesh = nil;
                return;
            }
        }
        static unsigned reports;
        if (reports++ < 8)
            MLOG("Metal 3 indirect mesh: task=%s mesh=%s fragment=%s",
                 ts ? ts->key : "-", ms->key, program->sh[1] ? program->sh[1]->key : "-");
    }
    g_oot_foliage_known_input = !landed_grid && !record_grid && command->ind && !g_legacy_mesh_indirect.args && count;
    if (!landed_grid && !record_grid && command->ind && !g_legacy_mesh_indirect.args && first <= INT32_MAX && count <= INT32_MAX) {
        p_draw ready = *command;
        ready.count = (int32_t)count;
        ready.first = (int32_t)first;
        ready.ind = 0;
        if (oot_task_compute_draw(&ready) || oot_foliage_compute_draw(&ready)) {
            g_oot_foliage_known_input = false;
            g_legacy_grid_object = g_legacy_grid_mesh = nil;
            return;
        }
    }
    oot_prepare_bc4_images(ts, 3);
    oot_prepare_bc4_images(ms, 4);
    prepare_argument_textures(ts, 3); prepare_argument_textures(ms, 4);
    g_legacy_mesh.on = 1; g_legacy_mesh.ts = ts; g_legacy_mesh.ms = ms;
    g_legacy_mesh.first = first; g_legacy_mesh.count = count;
    p_draw raster = {.prim = 4, .count = 3, .instances = 1};
    g_pso_dirty = 1; draw(&raster, NULL);
    oot_grid_record = nil;
    g_legacy_mesh_indirect = (safe_indirect_draw){0};
    g_legacy_grid_object = g_legacy_grid_mesh = nil;
    g_oot_foliage_known_input = false;
    g_legacy_mesh.on = 0; g_pso_dirty = 1; args_dirty_all();
}

static void oot_v2_mesh_draw(const p_draw *command) {
    if (!command->count && !command->ind) return;
    if (!S.prog) return;
    NvProg *program = prog_get(S.prog);
    NvShader *ts = program ? program->sh[3] : nil, *ms = program ? program->sh[4] : nil;
    if (ts && ts->mesh_kind != 1) ts = nil;
    if (!ms || ms->mesh_kind != 2 || !ms->fn || (!ts && !ms->mesh_obj)) {
        RED_ONCE(121, "Ocarina native mesh draw missing shader stages task=%s mesh=%s", ts ? ts->key : "-", ms ? ms->key : "-");
        return;
    }
    if (g_nubd) { rp_end(); ubd_flush(); }
    g_legacy_mesh_indirect = (safe_indirect_draw){0};
    if (command->ind) {
        p_draw v2 = *command;
        v2.count = 2; // selects safe_mesh_args p.kind == 5 (48-byte dual task/no-task layout)
        if (!safe_indirect_prepare(&v2, NULL, &g_legacy_mesh_indirect)) {
            RED_ONCE(122, "Ocarina native indirect mesh draw failed safe_indirect_prepare");
            return;
        }
    } else if (!g_enc && g_exec_next && g_ret_n <= 8) {
        safe_indirect_prescan();
    }
    oot_prepare_bc4_images(ts, 3);
    oot_prepare_bc4_images(ms, 4);
    prepare_argument_textures(ts, 3);
    prepare_argument_textures(ms, 4);
    g_legacy_mesh.on = 1;
    g_legacy_mesh.ts = ts;
    g_legacy_mesh.ms = ms;
    g_legacy_mesh.first = (uint32_t)command->first;
    g_legacy_mesh.count = (uint32_t)command->count;
    p_draw raster = {.prim = 4, .count = 3, .instances = 1};
    g_pso_dirty = 1;
    draw(&raster, NULL);
    static uint64_t native_draws;
    if (!native_draws++)
        MLOG("Ocarina native Metal 3 mesh: first draw task=%s mesh=%s fs=%s %s",
             ts ? ts->key : "-", ms->key, program->sh[1] ? program->sh[1]->key : "-",
             command->ind ? "(indirect GPU-only)" : "(direct)");
    g_legacy_mesh_indirect = (safe_indirect_draw){0};
    g_legacy_mesh.on = 0;
    g_pso_dirty = 1;
    args_dirty_all();
}
