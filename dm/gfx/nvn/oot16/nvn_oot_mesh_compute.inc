// Optional Metal 3 replay for the exact Ocarina task family that faults
// on the M2 native object/mesh path. Keep the fragment and raster state.
typedef struct {
    const char *key;
    uint32_t vertices, primitives, stride;
    __strong id<MTLComputePipelineState> mesh;
    __strong NvShader *reader;
    __strong id<MTLComputePipelineState> mesh_z;
    __strong id<MTLComputePipelineState> compact, compact_z;
    bool foliage_first_storage_readonly;
} oot_mesh_companion;

static id<MTLComputePipelineState> oot_task_kernel, oot_depth_task_kernel;
static id<MTLComputePipelineState> oot_foliage_task_kernel, oot_compact_launch_kernel;
static bool oot_foliage_task_verified;

typedef struct {
    uint32_t parameters[4];
    uint32_t dispatch[4];
    uint32_t draw[8];
} oot_mesh_launch_record;

static id<MTLBuffer> oot_mesh_vertices, oot_mesh_indices;
static id<MTLBuffer> oot_foliage_vertices, oot_foliage_indices;

enum { oot_foliage_groups_per_task = 16, oot_foliage_launch_tasks = 384 };
static id<MTLComputePipelineState> g_oot_foliage_launch;
static id<MTLBuffer> g_oot_foliage_launch_vertices, g_oot_foliage_launch_indices;
static _Atomic bool g_oot_foliage_launch_rejected;

static bool oot_known_foliage_launch(void) {
    static uint64_t checked_frame = UINT64_MAX;
    static bool enabled, tried;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (checked_frame != frame) {
        const char *option = getenv("DM_NVN_OOT_KNOWN_FOLIAGE_LAUNCH");
        enabled = option && !strcmp(option, "1");
        checked_frame = frame;
    }
    if (!enabled || atomic_load_explicit(&g_oot_foliage_launch_rejected, memory_order_relaxed))
        return false;
    if (tried) return g_oot_foliage_launch != nil;
    tried = true;
    if (![g_dev supportsFamily:MTLGPUFamilyApple8]) return false;
    NSString *path = [g_msl_dir stringByAppendingPathComponent:@"oot_foliage_known_launch.metallib"];
    bool verified = false;
    id<MTLLibrary> library = lib_from_file_checked(path, NULL,
        @"f91ad2efa16e4682b861649ea07b4759020d8f971a134264f125dabb0801fb7b", &verified);
    if (!verified || ![library.functionNames containsObject:@"dm_oot_foliage_known_launch_v1"])
        return false;
    id<MTLFunction> function = [library newFunctionWithName:@"dm_oot_foliage_known_launch_v1"];
    if (function) g_oot_foliage_launch = [g_dev newComputePipelineStateWithFunction:function error:NULL];
    return g_oot_foliage_launch != nil;
}

static id<MTLLibrary> oot_companion_library(const char *key) {
    NSError *error = nil;
    NSString *path = [NSString stringWithFormat:@"%@/%.16s_bk.metallib", g_msl_dir, key];
    id<MTLLibrary> library = lib_from_file(path, &error);
    if (!library) MDIE("[RED] Missing Ocarina compute companion %s: %s", key, error.localizedDescription.UTF8String);
    return library;
}

static id<MTLComputePipelineState> oot_companion_kernel(id<MTLLibrary> library, NSString *name) {
    NSError *error = nil;
    id<MTLFunction> fn = [library newFunctionWithName:name];
    id<MTLComputePipelineState> pipeline = fn ? [g_dev newComputePipelineStateWithFunction:fn error:&error] : nil;
    if (!pipeline || pipeline.maxTotalThreadsPerThreadgroup < 32 || pipeline.threadExecutionWidth != 32)
        MDIE("[RED] Ocarina compute companion %s is unavailable for 32-lane work: %s", name.UTF8String,
             error.localizedDescription.UTF8String ?: "invalid entry point or thread width");
    return pipeline;
}

static id<MTLComputePipelineState> oot_foliage_task_pipeline(NvShader *shader) {
    if (!oot_foliage_task_kernel) {
        NSString *path = [NSString stringWithFormat:@"%@/%.16s_bk.metallib", g_msl_dir, shader->key];
        id<MTLLibrary> library = lib_from_file_checked(path, NULL,
            @"568d5685bea1aac220eb15a982100e93e80a9e3746b83faeefd877295f77fb4c", &oot_foliage_task_verified);
        oot_foliage_task_kernel = oot_companion_kernel(library, @"main0_tk");
    }
    return oot_foliage_task_kernel;
}

@interface OotVillageMeshRecord : NSObject {
@public
    oot_mesh_companion layout;
}
@end
@implementation OotVillageMeshRecord
@end

static id<MTLComputePipelineState> g_oot_verified_color_geometry;

static id<MTLComputePipelineState> oot_cached_foliage_color(bool depth, const char *mesh_key) {
    if (depth || memcmp(mesh_key, "eb021183bf9b0092", 16)) return nil;
    static uint64_t observed_frame = UINT64_MAX;
    static bool enabled, packed;
    static bool tried[2];
    static id<MTLComputePipelineState> pipelines[2];
    uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (observed_frame != frame) {
        const char *option = getenv("DM_NVN_OOT_CACHE_FOLIAGE_RANGE");
        enabled = option && !strcmp(option, "1");
        const char *packed_option = getenv("DM_NVN_OOT_PACKED_FOLIAGE");
        packed = enabled && packed_option && !strcmp(packed_option, "1");
        observed_frame = frame;
    }
    if (!enabled) return nil;
    for (int index = packed ? 1 : 0; index >= 0; --index) {
        if (!tried[index]) {
            tried[index] = true;
            bool verified = false;
            NSString *name = index ? @"oot_foliage_color_packed.metallib" : @"oot_foliage_last_range.metallib";
            NSString *digest = index ? @"c41e53b4574ad536d243e50267bf2d0845c56b1fe5b62b0d9225b990a33a5b38" :
                @"6b3fc6556971c89432b06cefe36bf99ae2ddb2c799e8da2ffa8119eefb3404b2";
            NSString *path = [g_msl_dir stringByAppendingPathComponent:name];
            NSError *error = nil;
            id<MTLLibrary> library = lib_from_file_checked(path, &error, digest, &verified);
            NSArray<NSString *> *names = library.functionNames;
            if (verified && [names containsObject:@"dm_ios_mesh_v1"] &&
                [names containsObject:@"dm_kinfo_96_32_128"] && [names containsObject:@"main0_k"]) {
                id<MTLFunction> kernel = [library newFunctionWithName:@"main0_k"];
                if (kernel) pipelines[index] = [g_dev newComputePipelineStateWithFunction:kernel error:&error];
                if (pipelines[index].maxTotalThreadsPerThreadgroup < 32) pipelines[index] = nil;
            }
            if (pipelines[index])
                MLOG("Ocarina foliage loaded %s color geometry", index ? "packed" : "cached");
            else MLOG("Ocarina foliage geometry unavailable (%s)", error.localizedDescription.UTF8String ?: "unverified library");
        }
        if (pipelines[index]) {
            if (index == 1) g_oot_verified_color_geometry = pipelines[index];
            return pipelines[index];
        }
    }
    return nil;
}

static char oot_foliage_color_window_mode(void) {
    const char *setting = getenv("DM_NVN_OOT_FOLIAGE_COLOR_WINDOWS");
    return setting && setting[0] && !setting[1] && (setting[0] == '1' || setting[0] == '2') ? setting[0] : 0;
}

static OotFoliageCompleteMap *oot_foliage_color_map(OotFoliageCompleteMap *map,
        NvShader *shader, char mode, uint32_t roots[2 * OOT_FOLIAGE_COLOR_WINDOWS]) {
    static unsigned attempts, admitted;
    const bool report = ++attempts <= 4 || attempts % 240 == 0;

    // This path applies to the checksummed packed main0_k. Its 73 raw
    // reads derive addresses from these six little-endian pointer pairs.
    // The other descriptor storage binding may be written by the shader.
    bool primary = false, indirect = false;
    for (int i = 0; i < shader->rf.nb; ++i) {
        const nvn_rbind *binding = &shader->rf.b[i];
        if (binding->kind != NVN_RB_SBUFP) continue;
        primary |= binding->aid == 6 && binding->reg == 2;
        indirect |= binding->aid == 9 && binding->reg == 1;
    }
    const unsigned roots_size = 2 * OOT_FOLIAGE_COLOR_WINDOWS * sizeof *roots;
    if (!primary || !indirect ||
        !oot_read_material_words(&S.ssbo[4][2], 0, roots, 2 * sizeof *roots, true) ||
        !oot_read_material_words(&S.ssbo[4][1], 0, roots + 2, roots_size - 2 * sizeof *roots, true)) {
        if (report) MLOG("Ocarina foliage color residency: attempts=%u admitted=%u pointer read unavailable",
                         attempts, admitted);
        return map;
    }
    static const uint64_t offset_limit[OOT_FOLIAGE_COLOR_WINDOWS] = {
        UINT64_C(4) * UINT32_MAX + 4, 12, 44,
        UINT64_C(16) * UINT32_MAX + 12,
        UINT64_C(16) * UINT32_MAX + 16,
        UINT64_C(16) * UINT32_MAX + 16,
    };
    oot_foliage_write_range bounds[OOT_FOLIAGE_COLOR_WINDOWS];
    for (unsigned i = 0; i < OOT_FOLIAGE_COLOR_WINDOWS; ++i) {
        const uint64_t base = roots[2 * i] | (uint64_t)roots[2 * i + 1] << 32;
        if (base > UINT64_MAX - offset_limit[i]) return map;
        bounds[i] = (oot_foliage_write_range){base & ~UINT64_C(15), base + offset_limit[i]};
    }
    OotFoliageCompleteMap *narrow = oot_foliage_address_windows(map, bounds, OOT_FOLIAGE_COLOR_WINDOWS);
    if (narrow) ++admitted;
    if (report)
        MLOG("Ocarina foliage color residency: attempts=%u admitted=%u resources=%lu/%lu mode=%c",
             attempts, admitted, (unsigned long)(narrow ? narrow : map)->resources.count,
             (unsigned long)map->resources.count, mode);
    return narrow && mode == '2' ? narrow : map;
}

static id<MTLComputePipelineState> oot_wide_model_pipeline(bool no_varyings) {
    static uint64_t observed_frame = UINT64_MAX;
    static bool enabled, tried;
    static id<MTLComputePipelineState> normal, position_only;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (observed_frame != frame) {
        const char *option = getenv("DM_NVN_OOT_WIDE_MODEL_READS");
        enabled = option && !strcmp(option, "1");
        observed_frame = frame;
    }
    if (!enabled) return nil;
    if (!tried) {
        tried = true;
        bool verified = false;
        NSString *path = [g_msl_dir stringByAppendingPathComponent:@"3439aaa071d868ae_bc_wide.metallib"];
        NSError *error = nil;
        id<MTLLibrary> library = lib_from_file_checked(path, &error,
            @"a12d370e403028437ddd81112fc04df471bc5e8bb0f4a78f6d22c5d3b2fb1845", &verified);
        const NSArray<NSString *> *names = library.functionNames;
        if (verified && [names containsObject:@"dm_ios_mesh_v1"] &&
            [names containsObject:@"dm_kinfo_64_126_144"] &&
            [names containsObject:@"dm_oot_village_wide_raw_v1"] &&
            [names containsObject:@"dm_oot_compact_launch_v1"]) {
            id<MTLFunction> regular = [library newFunctionWithName:@"main0_k"];
            id<MTLFunction> depth = [library newFunctionWithName:@"main0_k_z"];
            if (regular) normal = [g_dev newComputePipelineStateWithFunction:regular error:&error];
            if (depth) position_only = [g_dev newComputePipelineStateWithFunction:depth error:&error];
            if (normal.threadExecutionWidth != 32 || normal.maxTotalThreadsPerThreadgroup < 32 ||
                position_only.threadExecutionWidth != 32 || position_only.maxTotalThreadsPerThreadgroup < 32)
                normal = position_only = nil;
        }
        if (normal) MLOG("Ocarina uses packed raw loads for village mesh 3439aaa071d868ae");
        else MLOG("Ocarina kept scalar village mesh loads (%s)",
                  error.localizedDescription.UTF8String ?: "unverified library");
    }
    return no_varyings ? position_only : normal;
}

static void oot_init_mesh_reader(oot_mesh_companion *mesh, id<MTLLibrary> library, const char *key) {
    mesh->mesh = oot_companion_kernel(library, @"main0_k");
    mesh->mesh_z = oot_companion_kernel(library, @"main0_k_z");
    // The replay thread owns g_shcache. A pipeline claimed at startup
    // contains this reader's identity. If replay wins, warm_claim will
    // instead remap its private key to the reader registered here.
    NSString *name = [NSString stringWithFormat:@"%.16s_bk", key];
    NvShader *reader = g_shcache[name];
    if (!reader) {
        reader = oot_make_mesh_reader(name, library);
        if (!reader) MDIE("[RED] Missing Ocarina compute vertex reader: %s", key);
        if (!g_shcache) g_shcache = [NSMutableDictionary dictionary];
        g_shcache[name] = reader;
    }
    mesh->reader = reader;

    NSString *path = [NSString stringWithFormat:@"%@/%.16s_bc.metallib", g_msl_dir, key];
    if (![[NSFileManager defaultManager] isReadableFileAtPath:path]) return;
    NSError *error = nil;
    id<MTLLibrary> compact = lib_from_file(path, &error);
    NSString *abi = [NSString stringWithFormat:@"dm_kinfo_%u_%u_%u", mesh->vertices, mesh->primitives, mesh->stride];
    if (![compact.functionNames containsObject:abi] ||
        ![compact.functionNames containsObject:@"dm_oot_compact_launch_v1"])
        MDIE("[RED] Ocarina compact companion ABI mismatch: %s (%s)", key, error.localizedDescription.UTF8String ?: "");
    mesh->compact = oot_companion_kernel(compact, @"main0_k");
    mesh->compact_z = oot_companion_kernel(compact, @"main0_k_z");
    if (!oot_compact_launch_kernel)
        oot_compact_launch_kernel = oot_companion_kernel(compact, @"dm_oot_compact_launch_v1");
}

static oot_mesh_companion *oot_mesh_metadata(NvShader *geometry, bool allow_extra) {
    const char *key = geometry->key;
    static oot_mesh_companion meshes[] = {
        {"65d281ec666939bc", 64, 126, 96, nil, nil},
        {"ca5e29acf2872384", 64, 126, 160, nil, nil},
        {"faff48966ce047d8", 64, 126, 112, nil, nil},
        {"37b6b6175f323fed", 64, 126, 112, nil, nil},
        {"1c0981be91762393", 64, 126, 64, nil, nil},
        {"3439aaa071d868ae", 64, 126, 144, nil, nil},
        {"f81c2abf8d1249a9", 64, 126, 112, nil, nil},
        {"903e22a1e9177e65", 64, 126, 144, nil, nil},
        {"12d009abdddbb41b", 64, 126, 128, nil, nil},
        {"e842ebc3779d1d1a", 64, 126, 160, nil, nil},
        {"2c806ff0d630a9ac", 64, 126, 144, nil, nil},
        {"4b865f17e3074b9c", 64, 126, 128, nil, nil},
        {"e8c667282ba7bd9b", 64, 126, 16, nil, nil},
        {"d4171cf9adf0504b", 64, 126, 16, nil, nil},
        {"066f5daf12e43c71", 128, 64, 32, nil, nil},
        {"3500af98dd8372cb", 128, 64, 16, nil, nil},
        {"65a079a285d693a0", 96, 32, 32, nil, nil},
        {"eb021183bf9b0092", 96, 32, 128, nil, nil},
    };
    for (size_t i = 0; i < sizeof meshes / sizeof *meshes; i++) {
        oot_mesh_companion *mesh = &meshes[i];
        if (strncmp(mesh->key,key,16)) continue;
        if (!mesh->mesh) {
            NSString *path = [NSString stringWithFormat:@"%@/%.16s_bk.metallib", g_msl_dir, key];
            if (![[NSFileManager defaultManager] isReadableFileAtPath:path]) return NULL;
            // The compiled depth reads the pointer through descriptor
            // 5 (guest slot 0), while color reads it from descriptor 6 (slot 2).
            NSString *readonly_digest = !memcmp(key, "65a079a285d693a0", 16)
                ? @"9a9eae26dfdd4f3a69c024cf749e3cb1af0abdfe6bb6a58007dcac618ba0fc80"
                : !memcmp(key, "eb021183bf9b0092", 16)
                ? @"b5e561a4cbbcff7deecd08c08a9942ba8930e89c68977aa3acbfb47dbce38099" : nil;
            id<MTLLibrary> library = readonly_digest
                ? lib_from_file_checked(path, NULL, readonly_digest, &mesh->foliage_first_storage_readonly)
                : oot_companion_library(key);
            if (library && mesh->foliage_first_storage_readonly)
                library = oot_raw_directory_library(path, library);
            NSString *record = [NSString stringWithFormat:@"dm_kinfo_%u_%u_%u",mesh->vertices, mesh->primitives, mesh->stride];
            if (![library.functionNames containsObject:record] || ![library.functionNames containsObject:@"dm_ios_mesh_v1"])
                MDIE("[RED] Ocarina compute mesh companion has unexpected record layout: %s", key);
            oot_init_mesh_reader(mesh, library, key);
        }
        geometry->oot_foliage_readonly_binding = mesh->foliage_first_storage_readonly
            ? (!memcmp(key, "65a079a285d693a0", 16) ? 5 : 6) : 0;
        return mesh;
    }
    if (!allow_extra) return NULL;
    if (!geometry->oot_task_companion_checked) {
        geometry->oot_task_companion_checked = YES;
        NSString *path = [NSString stringWithFormat:@"%@/%.16s_bk.metallib", g_msl_dir, key];
        if ([[NSFileManager defaultManager] isReadableFileAtPath:path]) {
            id<MTLLibrary> library = oot_companion_library(key);
            NSArray<NSString *> *names = library.functionNames;
            if ([names containsObject:@"dm_oot_task32_slots_v1"] && [names containsObject:@"dm_ios_mesh_v1"]) {
                // Fixed task slots, 256-byte payload and the 64/126 village allocation.
                for (unsigned stride = 16; stride <= 160; stride += 16) {
                    NSString *abi = [NSString stringWithFormat:@"dm_kinfo_64_126_%u", stride];
                    if (![names containsObject:abi]) continue;
                    OotVillageMeshRecord *record = [OotVillageMeshRecord new];
                    record->layout.key = key;
                    record->layout.vertices = 64;
                    record->layout.primitives = 126;
                    record->layout.stride = stride;
                    oot_init_mesh_reader(&record->layout, library, key);
                    geometry->oot_task_companion = record;
                    MLOG("Ocarina fixed-slot village mesh %.16s: 64 vertices, 126 triangles, stride %u", key, stride);
                    break;
                }
            }
        }
    }
    OotVillageMeshRecord *record = geometry->oot_task_companion;
    return record ? &record->layout : NULL;
}

#include "nvn_oot_mesh_batch_raster.inc"

static BOOL oot_compute_mesh_draw(const p_draw *command, bool foliage) {
    static int enabled = -1;
    if (enabled < 0) enabled = oot_raw_game() && getenv("DM_NVN_OOT_TASK_COMPUTE") != NULL;
    if (command->ind || (!foliage && !enabled) || !command->count || !S.prog || g_geo_program || S.tf_on || S.rast_discard || slice_target_count() > 1)
        return NO;
    NvProg *program = prog_get(S.prog);
    NvShader *task = program ? program->sh[3] : nil, *geometry = program ? program->sh[4] : nil;
    uint64_t foliage_start = foliage ? bp_now() : 0, task_ended = 0;
    bool depth = !foliage && task && !strncmp(task->key, "efaa4fa6a80ba719", 16);
    static int depth_enabled = -1;
    if (depth_enabled < 0) depth_enabled = getenv("DM_NVN_OOT_DEPTH_MESH_COMPUTE") != NULL;
    if (depth && !depth_enabled) return NO;
    const char *task_key = foliage ? "99280b7b8aae78df" : depth ? "efaa4fa6a80ba719" : "a5288d0a6c4971fd";
    const unsigned payload_size = foliage ? 3200 : 256;
    if (!task || !geometry || strncmp(task->key, task_key, 16) ||
        task->mesh_threads != 32 || geometry->mesh_threads != 32 ||
        task->mesh_payload != payload_size || geometry->mesh_payload != payload_size ||
        command->first < 0 || command->count < 0 || command->count > 4096 ||
        (uint64_t)command->first + (uint32_t)command->count > UINT32_MAX)
        return NO;
    oot_mesh_companion *mesh = oot_mesh_metadata(geometry, !foliage && !depth);
    if (!mesh) return NO;
    if (foliage != (mesh->vertices == 96)) return NO;
    bool staged_raster = !foliage && mesh->vertices == 64 && mesh->stride <= 160 &&
        mesh->primitives <= 126 && oot_batch_candidate(command, program);
    if (!staged_raster || g_oot_batch_draws == oot_batch_draw_limit ||
        g_oot_batch_event_count == oot_batch_event_limit ||
        (g_oot_batch_compute && (g_enc || g_blit || g_nubd)))
        oot_batch_flush();
    const unsigned batch_slot = g_oot_batch_draws;
    const uint32_t batch_groups = MIN(1024u, (uint32_t)command->count * 32u);
    const NSUInteger output_bytes = (NSUInteger)batch_groups * mesh->vertices * mesh->stride;
    if (staged_raster && g_oot_batch_vertices[batch_slot].length < output_bytes)
        g_oot_batch_vertices[batch_slot] =
            [g_dev newBufferWithLength:output_bytes options:MTLResourceStorageModePrivate];
    const NSUInteger index_bytes = (NSUInteger)batch_groups * 126u * 3u * sizeof(uint32_t);
    if (staged_raster && g_oot_batch_indices[batch_slot].length < index_bytes)
        g_oot_batch_indices[batch_slot] =
            [g_dev newBufferWithLength:index_bytes options:MTLResourceStorageModePrivate];
    if (staged_raster) {
        if (!g_oot_batch_vertices[batch_slot] || !g_oot_batch_indices[batch_slot]) {
            g_oot_batch_vertices[batch_slot] = g_oot_batch_indices[batch_slot] = nil;
            staged_raster = false;
            oot_batch_flush();
        }
    }
    const bool compact = !foliage && mesh->compact;
    const bool no_varyings = [geometry->fn.name isEqualToString:@"main0_z"];
    id<MTLComputePipelineState> mesh_pipeline = compact ? (no_varyings ? mesh->compact_z : mesh->compact)
                                                        : (no_varyings ? mesh->mesh_z : mesh->mesh);
    if (foliage) mesh_pipeline = oot_cached_foliage_color(no_varyings, mesh->key) ?: mesh_pipeline;
    if (compact && !memcmp(mesh->key, "3439aaa071d868ae", 16))
        mesh_pipeline = oot_wide_model_pipeline(no_varyings) ?: mesh_pipeline;
    // Fixed-slot compute companions use parameter.x for the chunk length.
    // A larger chunk keeps shadow draws with up to 32 tasks in one pass.
    enum { groups_per_task = 32, shadow_groups = 1024, foliage_groups = 2048 };
    bool gpu_foliage = foliage && g_oot_foliage_known_input && command->count <= oot_foliage_launch_tasks &&
        oot_known_foliage_launch();
    const uint32_t foliage_launch_groups = oot_foliage_launch_tasks * oot_foliage_groups_per_task;
    if (gpu_foliage && !g_oot_foliage_launch_vertices) {
        g_oot_foliage_launch_vertices =
            [g_dev newBufferWithLength:(NSUInteger)foliage_launch_groups * 96u * 128u options:MTLResourceStorageModePrivate];
        g_oot_foliage_launch_indices =
            [g_dev newBufferWithLength:(NSUInteger)foliage_launch_groups * 96u * sizeof(uint32_t) options:MTLResourceStorageModePrivate];
        if (!g_oot_foliage_launch_vertices || !g_oot_foliage_launch_indices) {
            g_oot_foliage_launch_vertices = g_oot_foliage_launch_indices = nil;
            atomic_store(&g_oot_foliage_launch_rejected, true);
            gpu_foliage = false;
        }
    }
    const uint32_t groups_per_chunk = gpu_foliage ? foliage_launch_groups : foliage ? foliage_groups : shadow_groups;
    const bool gpu_launch = compact || gpu_foliage;
    id<MTLComputePipelineState> __strong *task_pipeline = foliage ? &oot_foliage_task_kernel : depth ? &oot_depth_task_kernel : &oot_task_kernel;
    if (foliage) oot_foliage_task_pipeline(task);
    else if (!*task_pipeline) *task_pipeline = oot_companion_kernel(oot_companion_library(task->key), @"main0_tk");
    id<MTLBuffer> __strong *vertex_buffer = staged_raster ? &g_oot_batch_vertices[batch_slot] :
        gpu_foliage ? &g_oot_foliage_launch_vertices : foliage ? &oot_foliage_vertices : &oot_mesh_vertices;
    id<MTLBuffer> __strong *index_buffer = staged_raster ? &g_oot_batch_indices[batch_slot] :
        gpu_foliage ? &g_oot_foliage_launch_indices : foliage ? &oot_foliage_indices : &oot_mesh_indices;
    if (mesh->vertices * mesh->stride > (foliage ? 96u * 128u : 64u * 160u) ||
        mesh->primitives > (foliage ? 32u : 126u))
        MDIE("[RED] Mesh companion exceeds the allocated chunk layout: %s", mesh->key);
    if (!*vertex_buffer) {
        const size_t vertex_bytes = foliage ? 96u * 128u : 64u * 160u;
        const size_t indices = (foliage ? 32u : 126u) * 3u;
        *vertex_buffer = [g_dev newBufferWithLength:groups_per_chunk * vertex_bytes options:MTLResourceStorageModePrivate];
        *index_buffer = [g_dev newBufferWithLength:groups_per_chunk * indices * sizeof(uint32_t) options:MTLResourceStorageModePrivate];
        if (!*vertex_buffer || !*index_buffer) MDIE("[RED] Ocarina compute working buffers unavailable");
    }
    // These batched compute shaders use uniforms, readonly storage and
    // the readonly raw map. Raster and all writer operations flush the batch.
    if (!g_oot_batch_compute) rp_end();
    if (g_nubd) ubd_flush();
    oot_prepare_bc4_images(task, 3);
    oot_prepare_bc4_images(geometry, 4);
    prepare_argument_textures(task, 3);
    prepare_argument_textures(geometry, 4);
    if (g_blit) { enc_b_end(g_blit); g_blit = nil; }
    const uint32_t task_count = (uint32_t)command->count;
    id<MTLBuffer> payload, counts;
    size_t payload_offset = arena_alloc(task_count * payload_size, &payload);
    size_t count_offset = arena_alloc(task_count * sizeof(uint32_t), &counts);
    uint32_t parameter[4] = {task_count, (uint32_t)command->first, task_count, 0};
    id<MTLComputeCommandEncoder> encoder = g_oot_batch_compute ?: pg_compute_key(foliage && !gpu_foliage ? task->key : geometry->key);
    if (staged_raster && g_oot_batch_share_compute) g_oot_batch_compute = encoder;
    encoder.label = @"Ocarina task compute";
    enc_c_pso(encoder, *task_pipeline);
    g_args_dirty[3] = 1;
    if (!encode_args(encoder, task, 3, -1)) MDIE("[RED] Ocarina task compute arguments unavailable");
    [encoder setBytes:parameter length:sizeof parameter atIndex:29];
    [encoder setBuffer:payload offset:payload_offset atIndex:26];
    [encoder setBuffer:counts offset:count_offset atIndex:25];
    if (enc_label_on() > 1) [encoder insertDebugSignpost:@"mesh task compute"];
    enc_c_dispatch(encoder, MTLSizeMake(task_count,1,1), MTLSizeMake(32,1,1));
    // The shadow and depth companions use a fixed-size first chunk. Both
    // stages have already resolved their resources. Keep the task writes
    // and their first consumer ordered inside the same compute encoder.
    if (foliage && !gpu_foliage) enc_c_end(encoder);
    else [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers | MTLBarrierScopeTextures];

    if (!foliage && g_pg_capture && g_commit_blocks) {
        const uint64_t frame = atomic_load(&g_cur_frame);
        const uint64_t pass = g_stat_pass;
        NSString *key = @(mesh->key);
        [g_commit_blocks addObject:^{
            const uint32_t *written = (const uint32_t *)((const uint8_t *)counts.contents + count_offset);
            uint32_t live = 0, invalid = 0;
            for (uint32_t i = 0; i < task_count; ++i) {
                live += MIN(written[i], groups_per_task);
                invalid += written[i] > groups_per_task;
            }
            MLOG("[mesh-count] frame=%llu pass=%llu key=%s tasks=%u used=%u reserved=%u invalid=%u",
                 frame, pass, key.UTF8String, task_count, live, task_count * groups_per_task, invalid);
        }];
    }

    if (!foliage && !strncmp(mesh->key,"3439aaa071d868ae",16)) {
        static unsigned reported;
        if (reported++ < 8) MLOG("Ocarina village mesh %.16s replayed through compute, first=%u count=%u",
            mesh->key, (unsigned)command->first, task_count);
    }
    uint32_t mesh_count = task_count * groups_per_task;
    id<MTLBuffer> starts = counts, records = nil;
    size_t starts_offset = count_offset, records_offset = 0;
    if (compact) {
        uint32_t chunks = (mesh_count + groups_per_chunk - 1) / groups_per_chunk;
        starts_offset = arena_alloc(task_count * sizeof(uint32_t), &starts);
        records_offset = arena_alloc(chunks * sizeof(oot_mesh_launch_record), &records);
        const uint32_t config[4] = {task_count, chunks, groups_per_chunk, mesh->primitives * 3u};
        enc_c_pso(encoder, oot_compact_launch_kernel);
        [encoder setBuffer:counts offset:count_offset atIndex:0];
        [encoder setBuffer:starts offset:starts_offset atIndex:1];
        [encoder setBuffer:records offset:records_offset atIndex:2];
        [encoder setBytes:config length:sizeof config atIndex:3];
        enc_c_dispatch(encoder, MTLSizeMake(1,1,1), MTLSizeMake(1,1,1));
        [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
        static bool reported;
        if (!reported) {
            reported = true;
            MLOG("Ocarina village mesh dispatches only active groups using GPU-generated launch records");
        }
    }
    if (gpu_foliage) {
        // The selected task visits at most 256 input items and emits one
        // output per input. There are 16 inputs per mesh group. Keep the
        // entry readback that identifies the task's pointed-to allocation,
        // and leave the task's prefix sums and actual draw length on the GPU.
        mesh_count = task_count * oot_foliage_groups_per_task;
        starts_offset = arena_alloc(task_count * sizeof(uint32_t), &starts);
        records_offset = arena_alloc(sizeof(oot_mesh_launch_record), &records);
        const uint32_t config[2] = {task_count, mesh_count};
        enc_c_pso(encoder, g_oot_foliage_launch);
        [encoder setBuffer:counts offset:count_offset atIndex:0];
        [encoder setBuffer:starts offset:starts_offset atIndex:1];
        [encoder setBuffer:records offset:records_offset atIndex:2];
        [encoder setBytes:config length:sizeof config atIndex:3];
        enc_c_dispatch(encoder, MTLSizeMake(1,1,1), MTLSizeMake(1,1,1));
        [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
        task_ended = bp_now();
        if (g_commit_blocks) {
            [g_commit_blocks addObject:^{
                const uint32_t *result = (const uint32_t *)((const uint8_t *)records.contents + records_offset);
                if (result[7] && !atomic_exchange(&g_oot_foliage_launch_rejected, true))
                    MLOG("[RED] Ocarina foliage task exceeded its verified per-task bound; returning to the CPU count readback");
            }];
        }
        static bool reported;
        if (!reported) {
            reported = true;
            MLOG("Ocarina foliage uses GPU prefix sums and indexed draws for up to %u known tasks",
                 (unsigned)oot_foliage_launch_tasks);
        }
    } else if (foliage) {
        // Read the compact counts, then reuse that shared arena record for
        // exclusive starts. Each dispatch addresses only real mesh groups.
        id<MTLCommandBuffer> completed = g_cb;
        up_flush();
        res_commit();
        gpu_tag(completed);
        oot_sample_command_commit(completed, "foliage-count-readback");
        [completed commit];
        const uint64_t wait_started = oot_compat_begin();
        [completed waitUntilCompleted];
        const bool depth_pass = !memcmp(mesh->key, "65a079a285d693a0", 16);
        oot_compat_end(depth_pass ? OOT_FOLIAGE_DEPTH_WAIT : OOT_FOLIAGE_COLOR_WAIT, wait_started);
        if (wait_started) {
            const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
            if (frame % 300u == 0u)
                MLOG("Ocarina foliage task count wait frame %llu mesh %.16s: %.2f ms",
                     (unsigned long long)frame, mesh->key,
                     (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - wait_started) / 1e6);
        }
        legacy_set_replay_command(replay_cb());
        if (completed.error) {
            log_encoder_errors(completed.error, g_fence + 1);
            MDIE("[RED] Ocarina foliage task compute failed: %s",
                 completed.error.localizedDescription.UTF8String);
        }
        uint32_t *starts = (uint32_t *)((uint8_t *)counts.contents + count_offset);
        mesh_count = 0;
        for (uint32_t i = 0; i < task_count; ++i) {
            uint32_t next = starts[i];
            if (next > 1024 || mesh_count > 65536 - next)
                MDIE("[RED] Ocarina foliage command exceeds its validated mesh range");
            starts[i] = mesh_count;
            mesh_count += next;
        }
        task_ended = bp_now();
        static unsigned report;
        if (report++ < 8)
            MLOG("Ocarina foliage compute groups: mesh=%s tasks=%u groups=%u",
                 mesh->key, task_count, mesh_count);
    }

    NvProg *raster = [NvProg new];
    raster->sh[0] = mesh->reader;
    raster->sh[1] = program->sh[1];
    for (uint32_t start = 0; start < mesh_count;) {
        uint32_t groups = MIN(groups_per_chunk, mesh_count - start);
        parameter[0] = groups;
        parameter[3] = start;
        if ((foliage && !gpu_foliage) || start) {
            rp_end();
            encoder = pg_compute_key(geometry->key);
            encoder.label = @"Ocarina mesh compute";
        } else {
            encoder.label = @"Ocarina task and mesh compute";
        }
        const size_t record_offset = records_offset + (start / groups_per_chunk) * sizeof(oot_mesh_launch_record);
        enc_c_pso(encoder, mesh_pipeline);
        g_args_dirty[4] = 1;
        if (!encode_args(encoder, geometry, 4, -1)) MDIE("[RED] Ocarina mesh compute arguments unavailable");
        if (gpu_launch) [encoder setBuffer:records offset:record_offset atIndex:29];
        else [encoder setBytes:parameter length:sizeof parameter atIndex:29];
        [encoder setBuffer:payload offset:payload_offset atIndex:26];
        [encoder setBuffer:starts offset:starts_offset atIndex:24];
        [encoder setBuffer:*vertex_buffer offset:0 atIndex:27];
        [encoder setBuffer:*index_buffer offset:0 atIndex:28];
        if (enc_label_on() > 1) [encoder insertDebugSignpost:@"mesh geometry compute"];
        if (gpu_launch) {
            [encoder dispatchThreadgroupsWithIndirectBuffer:records
                                       indirectBufferOffset:record_offset + offsetof(oot_mesh_launch_record, dispatch)
                                      threadsPerThreadgroup:MTLSizeMake(32,1,1)];
        } else {
            enc_c_dispatch(encoder, MTLSizeMake(groups,1,1), MTLSizeMake(32,1,1));
        }
        if (encoder != g_oot_batch_compute) enc_c_end(encoder);

        const uint32_t index_count = groups * mesh->primitives * 3u;
        if (gpu_launch) {
            g_geo_argument_buffer = records;
            g_geo_argument_offset = record_offset + offsetof(oot_mesh_launch_record, draw);
        } else {
            MTLDrawIndexedPrimitivesIndirectArguments indirect = {.indexCount = index_count, .instanceCount = 1};
            g_geo_argument_offset = arena_alloc(sizeof indirect, &g_geo_argument_buffer);
            memcpy((uint8_t *)g_geo_argument_buffer.contents + g_geo_argument_offset, &indirect, sizeof indirect);
        }
        if (staged_raster) {
            g_oot_batch_raster[batch_slot] = (oot_batch_raster){
                .state = S, .program = raster, .vertices = *vertex_buffer, .indices = *index_buffer,
                .arguments = g_geo_argument_buffer, .offset = g_geo_argument_offset,
                .length = index_count * sizeof(uint32_t), .scissor = R.sc, .has_scissor = R.has_sc};
            g_oot_batch_events[g_oot_batch_event_count++] = (oot_batch_event){.kind=oot_batch_draw, .index=batch_slot};
            ++g_oot_batch_draws;
            g_geo_argument_buffer = nil;
            break;
        }
        g_geo_index_buffer = *index_buffer;
        g_geo_index_offset = 0;
        g_geo_index_length = index_count * sizeof(uint32_t);
        g_geo_program = raster;
        g_oot_mesh_raster_vertices = *vertex_buffer;
        p_draw triangles = {.prim = 4, .count = 3, .instances = 1};
        g_pso_dirty = 1;
        g_oot_scene_prefix_mesh = !start && !foliage && raster->sh[1] &&
            !memcmp(task->key, "a5288d0a6c4971fd", 16) &&
            !memcmp(mesh->key, "3439aaa071d868ae", 16) &&
            !memcmp(raster->sh[1]->key, "bd09ab5fc4fd7680", 16);
        draw(&triangles, NULL);
        g_oot_scene_prefix_mesh = false;
        g_oot_mesh_raster_vertices = nil;
        g_geo_program = nil;
        g_geo_index_buffer = g_geo_argument_buffer = nil;
        args_dirty_all();
        g_pso_dirty = 1;
        start += groups;
    }
    static unsigned timing_report;
    if (foliage && timing_report++ < 10) {
        uint64_t now = bp_now();
        MLOG("Ocarina foliage CPU path %s: task and checkpoint %.2f ms, mesh and raster encode %.2f ms",
             mesh->key, (task_ended-foliage_start)/1e6, (now-task_ended)/1e6);
    }
    static int once;
    if (!foliage && !once++) MLOG("Ocarina task family a5288d0a6c4971fd replayed through Metal 3 compute and indexed raster");
    return YES;
}

// The 60x34 pass uses a no-task mesh with per-primitive varyings.
static BOOL oot_tile_mesh_draw(const p_draw *command) {
    if (!oot_raw_game() || command->ind || command->first != 0 || command->count != 32 ||
        !S.prog || g_geo_program || S.tf_on || S.rast_discard || slice_target_count() > 1)
        return NO;
    NvProg *program = prog_get(S.prog);
    NvShader *geometry = program ? program->sh[4] : nil;
    NvShader *fragment = program ? program->sh[1] : nil;
    if (!geometry || !fragment || program->sh[3] || !geometry->mesh_notask ||
        geometry->mesh_threads != 32 || geometry->mesh_payload != 128 ||
        strncmp(geometry->key, "147550d4e76629d5", 16) ||
        strncmp(fragment->key, "442da04b508b2667", 16))
        return NO;

    enum { group_count = 32, corners = 192, stride = 80, index_count = group_count * corners };
    static oot_mesh_companion companion = {.key="147550d4e76629d5", .vertices=corners, .primitives=64, .stride=stride};
    static id<MTLBuffer> vertices, indices;
    static bool checked;
    if (!checked) {
        checked = true;
        NSString *path = [g_msl_dir stringByAppendingPathComponent:@"147550d4e76629d5_bk.metallib"];
        if ([NSFileManager.defaultManager fileExistsAtPath:path]) {
            id<MTLLibrary> library = oot_companion_library(companion.key);
            if (![library newFunctionWithName:@"dm_m2_tile_uniform_bounds_v1"] ||
                ![library newFunctionWithName:@"dm_kinfo_192_64_80"])
                MDIE("[RED] Ocarina tile mesh companion has an incompatible uniform or vertex layout");
            oot_init_mesh_reader(&companion, library, companion.key);
            vertices = [g_dev newBufferWithLength:index_count * stride options:MTLResourceStorageModePrivate];
            indices = [g_dev newBufferWithLength:index_count * sizeof(uint32_t) options:MTLResourceStorageModePrivate];
            if (!vertices || !indices) MDIE("[RED] Ocarina tile mesh working buffers unavailable");
        }
    }
    if (!companion.reader) return NO;

    // Slot 0 names the uniform header and records read by the exact shader.
    // An unbound header cannot contain any valid draw records.
    const p_bind_buf *uniform = &S.ubo[4][0];
    if (!uniform->addr || uniform->size < 16) return YES;
    uint32_t records = (uint32_t)MIN((uniform->size - 16) / 48, group_count * 32);
    if (!records) return YES;
    const uint32_t params[4] = {group_count, 0, records, 0};

    rp_end();
    if (g_nubd) ubd_flush();
    oot_prepare_bc4_images(geometry, 4);
    prepare_argument_textures(geometry, 4);
    if (g_blit) { enc_b_end(g_blit); g_blit = nil; }
    id<MTLComputeCommandEncoder> encoder = pg_compute_key(geometry->key);
    encoder.label = @"Ocarina 60x34 tile mesh compute";
    enc_c_pso(encoder, [geometry->fn.name isEqualToString:@"main0_z"] ? companion.mesh_z : companion.mesh);
    g_args_dirty[4] = 1;
    if (!encode_args(encoder, geometry, 4, -1)) MDIE("[RED] Ocarina tile mesh uniforms unavailable");
    [encoder setBytes:params length:sizeof params atIndex:29];
    [encoder setBuffer:vertices offset:0 atIndex:27];
    [encoder setBuffer:indices offset:0 atIndex:28];
    enc_c_dispatch(encoder, MTLSizeMake(group_count,1,1), MTLSizeMake(32,1,1));
    enc_c_end(encoder);

    const MTLDrawIndexedPrimitivesIndirectArguments indirect = {.indexCount=index_count, .instanceCount=1};
    g_geo_argument_offset = arena_alloc(sizeof indirect, &g_geo_argument_buffer);
    memcpy((uint8_t *)g_geo_argument_buffer.contents + g_geo_argument_offset, &indirect, sizeof indirect);
    g_geo_index_buffer = indices;
    g_geo_index_offset = 0;
    g_geo_index_length = indices.length;
    NvProg *raster = [NvProg new];
    raster->sh[0] = companion.reader;
    raster->sh[1] = fragment;
    g_geo_program = raster;
    g_oot_mesh_raster_vertices = vertices;
    p_draw triangles = {.prim=4, .count=3, .instances=1};
    g_pso_dirty = 1;
    draw(&triangles, NULL);
    g_oot_mesh_raster_vertices = nil;
    g_geo_program = nil;
    g_geo_index_buffer = g_geo_argument_buffer = nil;
    args_dirty_all();
    g_pso_dirty = 1;
    static bool reported;
    if (!reported) {
        reported = true;
        MLOG("Ocarina 60x34 tile mesh replayed through bounded compute and indexed raster");
    }
    return YES;
}

static BOOL oot_task_compute_draw(const p_draw *command) {
    return oot_tile_mesh_draw(command) || oot_compute_mesh_draw(command, false);
}

// These exact programs have a compile-time upper bound on live groups.
static BOOL oot_no_task_indirect_draw(const safe_indirect_draw *indirect, const p_draw *raw, NvProg *program) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *option = getenv("DM_NVN_OOT_BOUNDED_NO_TASK");
        enabled = oot_raw_game() && oot_raw_dynamic_chain() &&
            !strcmp(TONTON_SHADER_CHAIN, "70fa6008c58d") && option && !strcmp(option, "1");
    }
    NvShader *geometry = program->sh[4];
    if (!enabled || (!raw && !indirect->args) || !geometry->mesh_notask || geometry->mesh_threads != 32 ||
        geometry->mesh_payload != 128 || g_geo_program || S.tf_on || S.rast_discard || slice_target_count() > 1)
        return NO;

    static struct {
        uint32_t max_groups;
        oot_mesh_companion mesh;
    } layouts[] = {
        { 320, {.key="0c1ffecd02018fb0", .vertices=96, .primitives=64, .stride=48}},
        { 256, {.key="101ecb327aafe9b1", .vertices=96, .primitives=64, .stride=48}},
        {4096, {.key="25c4a740753e7d7a", .vertices=96, .primitives=64, .stride=48}},
        { 640, {.key="839241636fce850a", .vertices=160, .primitives=128, .stride=64}},
        {4320, {.key="a667b8bba94befa2", .vertices=96, .primitives=32, .stride=32}},
        {7040, {.key="d98076e4148db34f", .vertices=128, .primitives=64, .stride=32}},
    };
    unsigned i = 0;
    while (i < sizeof layouts / sizeof layouts[0] && strncmp(layouts[i].mesh.key, geometry->key, 16)) ++i;
    if (i == sizeof layouts / sizeof layouts[0]) return NO;
    oot_mesh_companion *mesh = &layouts[i].mesh;
    uint32_t max_groups = layouts[i].max_groups;
    if (!mesh->mesh) {
        NSString *path = [NSString stringWithFormat:@"%@/%.16s_bk.metallib", g_msl_dir, mesh->key];
        if (![NSFileManager.defaultManager isReadableFileAtPath:path]) return NO;
        id<MTLLibrary> lib = oot_companion_library(mesh->key);
        NSString *layout = [NSString stringWithFormat:@"dm_kinfo_%u_%u_%u", mesh->vertices, mesh->primitives, mesh->stride];
        NSString *bound = [NSString stringWithFormat:@"dm_oot_no_task_group_limit_%u", max_groups];
        if (![lib.functionNames containsObject:layout] || ![lib.functionNames containsObject:bound]) return NO;
        oot_init_mesh_reader(mesh, lib, mesh->key);
    }

    static id<MTLComputePipelineState> prepare, prepare_direct;
    static id<MTLBuffer> vertices, indices;
    if (!prepare) {
        NSString *path = [g_msl_dir stringByAppendingPathComponent:@"oot_no_task_launch.metallib"];
        id<MTLLibrary> lib = lib_from_file(path, NULL);
        if (![lib.functionNames containsObject:@"dm_oot_no_task_launch_v1"]) return NO;
        vertices = [g_dev newBufferWithLength:7040u * 128u * 32u options:MTLResourceStorageModePrivate];
        indices = [g_dev newBufferWithLength:7040u * 64u * 3u * sizeof(uint32_t) options:MTLResourceStorageModePrivate];
        if (!vertices || !indices) { vertices = indices = nil; return NO; }
        prepare = oot_companion_kernel(lib, @"dm_oot_no_task_launch_v1");
        if ([lib.functionNames containsObject:@"dm_oot_no_task_direct_launch_v1"])
            prepare_direct = oot_companion_kernel(lib, @"dm_oot_no_task_direct_launch_v1");
    }
    id<MTLBuffer> source = indirect ? indirect->args : nil;
    NSUInteger source_offset = indirect ? indirect->args_off : 0;
    if (raw) {
        const char *option = getenv("DM_NVN_OOT_DIRECT_NO_TASK");
        void *buffer = NULL;
        uint64_t offset = 0;
        const size_t bytes = 2 * sizeof(uint32_t);
        if (!prepare_direct || !option || strcmp(option, "1") || (raw->ind & 3) || raw->mdi_cnt ||
            !mtl_addr(raw->ind, bytes, &buffer, &offset))
            return NO;
        source = (__bridge id<MTLBuffer>)buffer;
        if (!source || (offset & 3) || offset > source.length || source.length - offset < bytes)
            return NO;
        source_offset = (NSUInteger)offset;
    }

    const uint32_t layout[2] = {max_groups, mesh->primitives * 3u};
    if ((uint64_t)max_groups * mesh->vertices * mesh->stride > vertices.length ||
        (uint64_t)max_groups * layout[1] * sizeof(uint32_t) > indices.length) return NO;

    rp_end();
    oot_prepare_bc4_images(geometry, 4);
    prepare_argument_textures(geometry, 4);
    if (g_blit) { enc_b_end(g_blit); g_blit = nil; }
    id<MTLBuffer> records;
    size_t offset = arena_alloc(sizeof(oot_mesh_launch_record), &records);
    id<MTLComputeCommandEncoder> encoder = pg_compute_key(geometry->key);
    encoder.label = @"Ocarina bounded no-task geometry";
    if (indirect && indirect->fence) [encoder waitForFence:indirect->fence];
    enc_c_pso(encoder, raw ? prepare_direct : prepare);
    [encoder setBuffer:source offset:source_offset atIndex:0];
    if (raw) legacy_use_resource(encoder, source, MTLResourceUsageRead, 1);
    [encoder setBuffer:records offset:offset atIndex:1];
    [encoder setBytes:layout length:sizeof layout atIndex:2];
    enc_c_dispatch(encoder, MTLSizeMake(1,1,1), MTLSizeMake(1,1,1));
    [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
    enc_c_pso(encoder, [geometry->fn.name isEqualToString:@"main0_z"] ? mesh->mesh_z : mesh->mesh);
    g_args_dirty[4] = 1;
    if (!encode_args(encoder, geometry, 4, -1)) {
        enc_c_end(encoder);
        return NO;
    }
    [encoder setBuffer:vertices offset:0 atIndex:27];
    [encoder setBuffer:indices offset:0 atIndex:28];
    [encoder setBuffer:records offset:offset atIndex:29];
    [encoder dispatchThreadgroupsWithIndirectBuffer:records
                               indirectBufferOffset:offset + offsetof(oot_mesh_launch_record, dispatch)
                              threadsPerThreadgroup:MTLSizeMake(32,1,1)];
    enc_c_end(encoder);

    NvProg *raster = [NvProg new];
    raster->sh[0] = mesh->reader;
    raster->sh[1] = program->sh[1];
    g_geo_argument_buffer = records;
    g_geo_argument_offset = offset + offsetof(oot_mesh_launch_record, draw);
    g_geo_index_buffer = indices;
    g_geo_index_offset = 0;
    g_geo_index_length = (NSUInteger)max_groups * layout[1] * sizeof(uint32_t);
    g_geo_program = raster;
    g_oot_mesh_raster_vertices = vertices;
    p_draw triangles = {.prim=4, .count=3, .instances=1};
    g_pso_dirty = 1;
    draw(&triangles, NULL);
    g_oot_mesh_raster_vertices = nil;
    g_geo_program = nil;
    g_geo_index_buffer = g_geo_argument_buffer = nil;
    g_pso_dirty = 1;
    args_dirty_all();
    static bool reported_direct;
    if (raw && !reported_direct) {
        reported_direct = true;
        MLOG("Ocarina no-task launch reads the checked guest GPU record in the geometry encoder");
    }
    static uint32_t reported;
    if (!(reported & (1u << i))) {
        reported |= 1u << i;
        MLOG("Ocarina no-task mesh %.16s replayed through bounded compute (%u groups)", mesh->key, max_groups);
    }
    return YES;
}

static const char k_oot_foliage_indirect_msl[] =
"#include <metal_stdlib>\n"
"using namespace metal;\n"
"\n"
"// Existing mesh companions use these four words at their argument slot 29.\n"
"struct FoliageDispatch {\n"
"    uint4 parameters;\n"
"    uint4 grid;\n"
"};\n"
"\n"
"struct FoliageRaster {\n"
"    uint4 parameters;\n"
"    uint4 grid;\n"
"    uint indexCount;\n"
"    uint instanceCount;\n"
"    uint indexStart;\n"
"    int baseVertex;\n"
"    uint baseInstance;\n"
"    uint invalid;\n"
"    uint reserved0;\n"
"    uint reserved1;\n"
"};\n"
"\n"
"constant uint taskIndexLimit = 4096;\n"
"constant uint maxMeshGroupsPerTask = 16;\n"
"constant uint verticesPerMeshGroup = 96;\n"
"\n"
"// The unchanged task body produces no groups when its absolute task index\n"
"// exceeds 4095. Plan the draw from the actual GPU-written record.\n"
"kernel void dm_foliage_indirect_tasks(const device uint2 &source [[buffer(0)]],\n"
"                                      device FoliageDispatch *plan [[buffer(1)]],\n"
"                                      constant uint &tasksPerChunk [[buffer(2)]],\n"
"                                      uint chunk [[thread_position_in_grid]]) {\n"
"    uint count = source.x;\n"
"    const uint first = source.y;\n"
"    if (count > 65535u || count > 0xffffffffu - first || first >= taskIndexLimit) count = 0;\n"
"    else count = min(count, taskIndexLimit - first);\n"
"    const uint offset = min(count, chunk * tasksPerChunk);\n"
"    const uint active = min(tasksPerChunk, count - offset);\n"
"    plan[chunk].parameters = uint4(active, active ? first + offset : 0, active, tasksPerChunk);\n"
"    plan[chunk].grid = uint4(active, 1, 1, 0);\n"
"}\n"
"\n"
"// Exact exclusive offsets and draw length, using private repeated scratch\n"
"// for each chunk. A zero count dispatches and draws no geometry.\n"
"kernel void dm_foliage_indirect_raster(const device FoliageDispatch &task [[buffer(0)]],\n"
"                                       const device uint *count [[buffer(1)]],\n"
"                                       device uint *offset [[buffer(2)]],\n"
"                                       device FoliageRaster &raster [[buffer(3)]]) {\n"
"    const uint tasks = task.parameters.x;\n"
"    uint groups = 0;\n"
"    bool invalid = tasks > task.parameters.w || task.parameters.w > taskIndexLimit;\n"
"    if (!invalid) {\n"
"        for (uint i = 0; i < tasks; ++i) {\n"
"            offset[i] = groups;\n"
"            const uint add = count[i];\n"
"            if (add > maxMeshGroupsPerTask) {\n"
"                invalid = true;\n"
"                break;\n"
"            }\n"
"            groups += add;\n"
"        }\n"
"    }\n"
"    if (invalid) groups = 0;\n"
"    raster.parameters = uint4(groups, 0, tasks, 0);\n"
"    raster.grid = uint4(groups, 1, 1, 0);\n"
"    raster.indexCount = groups * verticesPerMeshGroup;\n"
"    raster.instanceCount = 1;\n"
"    raster.indexStart = 0;\n"
"    raster.baseVertex = 0;\n"
"    raster.baseInstance = 0;\n"
"    raster.invalid = uint(invalid);\n"
"    raster.reserved0 = raster.reserved1 = 0;\n"
"}\n";

static bool oot_foliage_readonly_raw_map(NvShader *shader) {
    for (unsigned i = 0; i < shader->rf.nb; ++i) {
        const nvn_rbind *binding = &shader->rf.b[i];
        if (binding->kind == NVN_RB_GMEML || (binding->kind == NVN_RB_GMEM && binding->rw)) return false;
    }
    return true;
}

static BOOL oot_foliage_gpu_indirect(const p_draw *command, const p_bind_buf *input) {
    const char *setting = getenv("DM_NVN_OOT_FOLIAGE_GPU_INDIRECT");
    const bool narrow_addresses = setting && !strcmp(setting, "4");
    const bool wait_for_producer = narrow_addresses || (setting && !strcmp(setting, "3"));
    const bool resident_only = wait_for_producer || (setting && !strcmp(setting, "2"));
    if ((!resident_only && (!setting || strcmp(setting, "1"))) ||
        atomic_load_explicit(&g_last_commit_error, memory_order_acquire) ||
        !command->ind || (command->ind & 7) ||
        command->mdi_cnt || !S.prog || S.tf_on || S.rast_discard || g_geo_program ||
        input->size < 8 || !input->addr || input->addr > UINT64_MAX - 8 || slice_target_count() > 1)
        return NO;
    static unsigned attempts;
    const bool report = ++attempts <= 4 || attempts % 240 == 0;
    if (rc_inflight_report(command->ind) != LEGACY_REPORT_MEMORY ||
        rc_inflight_report(command->ind + 4) != LEGACY_REPORT_MEMORY ||
        rc_inflight_report(input->addr) != LEGACY_REPORT_MEMORY ||
        rc_inflight_report(input->addr + 4) != LEGACY_REPORT_MEMORY ||
        oot_gpu_input_has_host_write(command->ind, input->addr)) {
        if (report) MLOG("Ocarina GPU foliage indirect: attempt=%u deferred host write", attempts);
        return NO;
    }
    NvProg *program = prog_get(S.prog);
    NvShader *task = program ? program->sh[3] : nil, *geometry = program ? program->sh[4] : nil;
    if (!task || !geometry || memcmp(task->key, "99280b7b8aae78df", 16) ||
        (memcmp(geometry->key, "65a079a285d693a0", 16) && memcmp(geometry->key, "eb021183bf9b0092", 16)) ||
        task->mesh_threads != 32 || geometry->mesh_threads != 32 ||
        task->mesh_payload != 3200 || geometry->mesh_payload != 3200 ||
        !oot_foliage_readonly_raw_map(task) || !oot_foliage_readonly_raw_map(geometry)) return NO;
    oot_mesh_companion *mesh = oot_mesh_metadata(geometry, false);
    if (!mesh || mesh->vertices != 96 || mesh->primitives != 32 || (mesh->stride != 32 && mesh->stride != 128)) return NO;
    void *mapped;
    uint64_t source_offset;
    if (!mtl_addr(command->ind, 8, &mapped, &source_offset)) return NO;
    id<MTLBuffer> source = (__bridge id<MTLBuffer>)mapped;
    if (source_offset > source.length || source.length - source_offset < 8) return NO;
    OotFoliageCompleteMap *map;
    uint64_t target = 0;
    if (resident_only) {
        const uint64_t generation = atomic_load_explicit(&g_pool_gen, memory_order_acquire);
        uint32_t pointer[2];
        const bool journal_ready = oot_foliage_bounds_on() &&
            g_oot_material_exact_posts && g_oot_material_alias_free &&
            oot_read_material_words(input, 0, pointer, sizeof pointer, true);
        enum oot_foliage_watch_result proof = journal_ready ? OOT_FOLIAGE_WATCH_READY :
            oot_foliage_check_word(input->addr);
        if (wait_for_producer && proof == OOT_FOLIAGE_WATCH_RAW_PENDING) {
            // The old checkpoint commits this draw's entire prefix and
            // conversion kernel before the CPU can inspect the pointer.
            // An already committed producer on this Metal queue is enough
            // when no tracked writer remains in the current command.
            const OotFoliageRawHistory *history = g_oot_foliage_raw_history;
            const id<MTLCommandBuffer> producer = history->last_command;
            const MTLCommandBufferStatus status = producer.status;
            if (producer && producer != g_cb && producer.commandQueue == g_q &&
                status >= MTLCommandBufferStatusCommitted && status <= MTLCommandBufferStatusCompleted) {
                const uint64_t begin = oot_compat_begin();
                const uint64_t time = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
                [producer waitUntilCompleted];
                const bool depth = !memcmp(geometry->key, "65a079a285d693a0", 16);
                oot_compat_end(depth ? OOT_FOLIAGE_DEPTH_WAIT : OOT_FOLIAGE_COLOR_WAIT, begin);
                if (producer.status == MTLCommandBufferStatusCompleted)
                    proof = oot_foliage_check_word(input->addr);
                if (report) MLOG("Ocarina GPU foliage producer: attempt=%u stage=%.16s proof=%u wait=%.3f ms",
                    attempts, geometry->key, proof, (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - time) / 1e6);
            }
        }
        // The indirect count is still GPU-owned. Check only the address
        // whose backing must be declared when the command is encoded.
        if (proof != OOT_FOLIAGE_WATCH_READY ||
            (!journal_ready && !oot_foliage_shared_words(input->addr, pointer)) ||
            generation != atomic_load_explicit(&g_pool_gen, memory_order_acquire) ||
            g_oot_foliage_watch_sparse != nvn_sparse_gen()) {
            if (report) {
                const oot_foliage_watch *writer = oot_foliage_direct_writer(input->addr);
                MLOG("Ocarina GPU foliage pointer pending: attempt=%u stage=%.16s proof=%u writer=%s shader=%.16s addr=%#llx bytes=%llu",
                     attempts, geometry->key, proof, writer ? writer->direct_source : "-",
                     writer ? writer->direct_shader : "-", writer ? (unsigned long long)writer->direct_address : 0ull,
                     writer ? (unsigned long long)writer->direct_size : 0ull);
            }
            return NO;
        }
        target = (uint64_t)pointer[0] | ((uint64_t)pointer[1] << 32);
        map = oot_foliage_resident_map(target);
        if (map && map->generation != generation) map = nil;
    } else {
        map = oot_foliage_complete_map();
    }
    if (!map) {
        if (report) MLOG("Ocarina GPU foliage indirect: attempt=%u %s map unavailable", attempts,
                         resident_only ? "resident" : "complete");
        return NO;
    }

    static id<MTLComputePipelineState> plan_kernel, offsets_kernel;
    static id<MTLBuffer> payload, counts, starts, vertices, indices;
    static unsigned allocated_chunk;
    static bool attempted;
    const unsigned task_chunk = allocated_chunk ? MIN(allocated_chunk, map->task_chunk) : map->task_chunk;
    const unsigned max_groups = task_chunk * 16u;
    const unsigned chunks = OOT_FOLIAGE_GPU_TASKS / task_chunk;
    if (!attempted) {
        attempted = true;
        NSError *error = nil;
        id<MTLLibrary> library = [g_dev newLibraryWithSource:@(k_oot_foliage_indirect_msl) options:nil error:&error];
        plan_kernel = oot_companion_kernel(library, @"dm_foliage_indirect_tasks");
        offsets_kernel = oot_companion_kernel(library, @"dm_foliage_indirect_raster");
        if (plan_kernel && offsets_kernel) {
            payload = [g_dev newBufferWithLength:OOT_FOLIAGE_GPU_TASKS * OOT_FOLIAGE_GPU_TASK_BYTES options:MTLResourceStorageModePrivate];
            counts = [g_dev newBufferWithLength:OOT_FOLIAGE_GPU_TASKS * sizeof(uint32_t) options:MTLResourceStorageModePrivate];
            starts = [g_dev newBufferWithLength:task_chunk * sizeof(uint32_t) options:MTLResourceStorageModePrivate];
            vertices = [g_dev newBufferWithLength:max_groups * 96u * 128u options:MTLResourceStorageModePrivate];
            indices = [g_dev newBufferWithLength:max_groups * 96u * sizeof(uint32_t) options:MTLResourceStorageModePrivate];
        }
        if (!payload || !counts || !starts || !vertices || !indices) {
            payload = counts = starts = vertices = indices = nil;
            MLOG("Ocarina GPU foliage launch unavailable: %s", error.localizedDescription.UTF8String ?: "working buffers unavailable");
        } else allocated_chunk = task_chunk;
    }
    if (!payload || map->generation != atomic_load_explicit(&g_pool_gen, memory_order_acquire)) return NO;
    oot_foliage_task_pipeline(task);
    const bool depth_only = [geometry->fn.name isEqualToString:@"main0_z"];
    OotFoliageCompleteMap *task_map = narrow_addresses && oot_foliage_task_verified
        ? (oot_foliage_address_window(map, target) ?: map) : map;
    OotFoliageCompleteMap *geometry_map = task_map != map && depth_only &&
        geometry->oot_foliage_readonly_binding == 5 && S.ssbo[4][0].addr == input->addr &&
        S.ssbo[4][0].size >= 8 ? task_map : map;
    id<MTLComputePipelineState> mesh_kernel = oot_cached_foliage_color(depth_only, mesh->key) ?:
        (depth_only ? mesh->mesh_z : mesh->mesh);
    if (!oot_foliage_task_kernel || !mesh_kernel) return NO;
    oot_batch_flush();
    rp_end();
    if (g_nubd) ubd_flush();
    oot_prepare_bc4_images(task, 3);
    oot_prepare_bc4_images(geometry, 4);
    prepare_argument_textures(task, 3);
    prepare_argument_textures(geometry, 4);
    if (g_blit) { enc_b_end(g_blit); g_blit = nil; }
    if (map->generation != atomic_load_explicit(&g_pool_gen, memory_order_acquire) ||
        (resident_only && g_oot_foliage_watch_sparse != nvn_sparse_gen())) return NO;

    id<MTLBuffer> color_pointers = nil;
    uint64_t color_pointer_gpu = 0;
    const char color_mode = resident_only && !depth_only && mesh_kernel == g_oot_verified_color_geometry &&
        g_oot_material_exact_posts && g_oot_material_alias_free ? oot_foliage_color_window_mode() : 0;
    if (color_mode) {
        uint32_t roots[2 * OOT_FOLIAGE_COLOR_WINDOWS];
        geometry_map = oot_foliage_color_map(map, geometry, color_mode, roots);
        if (map->generation != atomic_load_explicit(&g_pool_gen, memory_order_acquire) ||
            g_oot_foliage_watch_sparse != nvn_sparse_gen()) return NO;
        if (geometry_map != map) {
            const size_t offset = arena_alloc(sizeof roots, &color_pointers);
            memcpy((uint8_t *)color_pointers.contents + offset, roots, sizeof roots);
            color_pointer_gpu = legacy_buffer_gpu(color_pointers) + offset;
        }
    }

    id<MTLBuffer> plans, count_records;
    const size_t plan_offset = arena_alloc(chunks * 32, &plans);
    const size_t raster_offset = arena_alloc(chunks * sizeof(oot_mesh_launch_record), &count_records);
    NvProg *raster = [NvProg new];
    raster->sh[0] = mesh->reader;
    raster->sh[1] = program->sh[1];
    id<MTLComputeCommandEncoder> task_encoder = pg_compute_key(task->key);
    enc_c_pso(task_encoder, plan_kernel);
    [task_encoder setBuffer:source offset:source_offset atIndex:0];
    [task_encoder setBuffer:plans offset:plan_offset atIndex:1];
    [task_encoder setBytes:&task_chunk length:sizeof task_chunk atIndex:2];
    enc_c_dispatch(task_encoder, MTLSizeMake(1,1,1), MTLSizeMake(chunks,1,1));
    [task_encoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
    g_oot_foliage_encoding_map = task_map;
    enc_c_pso(task_encoder, oot_foliage_task_kernel);
    g_args_dirty[3] = 1;
    if (!encode_args(task_encoder, task, 3, -1)) MDIE("Ocarina GPU foliage task bindings unavailable");
    g_oot_foliage_encoding_map = nil;
    for (unsigned chunk = 0; chunk < chunks; ++chunk) {
        const size_t part = plan_offset + chunk * 32;
        [task_encoder setBuffer:plans offset:part atIndex:29];
        [task_encoder setBuffer:payload offset:chunk * task_chunk * OOT_FOLIAGE_GPU_TASK_BYTES atIndex:26];
        [task_encoder setBuffer:counts offset:chunk * task_chunk * sizeof(uint32_t) atIndex:25];
        [task_encoder dispatchThreadgroupsWithIndirectBuffer:plans indirectBufferOffset:part + 16
            threadsPerThreadgroup:MTLSizeMake(32,1,1)];
    }
    enc_c_end(task_encoder);
    for (unsigned chunk = 0; chunk < chunks; ++chunk) {
        const size_t part = plan_offset + chunk * 32;
        const size_t record = raster_offset + chunk * sizeof(oot_mesh_launch_record);
        id<MTLComputeCommandEncoder> encoder = pg_compute_key(geometry->key);
        enc_c_pso(encoder, offsets_kernel);
        [encoder setBuffer:plans offset:part atIndex:0];
        [encoder setBuffer:counts offset:chunk * task_chunk * sizeof(uint32_t) atIndex:1];
        [encoder setBuffer:starts offset:0 atIndex:2];
        [encoder setBuffer:count_records offset:record atIndex:3];
        enc_c_dispatch(encoder, MTLSizeMake(1,1,1), MTLSizeMake(1,1,1));
        [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
        g_oot_foliage_encoding_map = geometry_map;
        enc_c_pso(encoder, mesh_kernel);
        g_args_dirty[4] = 1;
        g_oot_certified_color_shader = color_mode ? geometry : nil;
        g_oot_color_pointer_buffer = color_pointers;
        g_oot_color_pointer_gpu = color_pointer_gpu;
        if (!encode_args(encoder, geometry, 4, -1)) MDIE("Ocarina GPU foliage mesh bindings unavailable");
        g_oot_certified_color_shader = nil;
        g_oot_color_pointer_buffer = nil;
        g_oot_foliage_encoding_map = nil;
        [encoder setBuffer:count_records offset:record atIndex:29];
        [encoder setBuffer:payload offset:chunk * task_chunk * OOT_FOLIAGE_GPU_TASK_BYTES atIndex:26];
        [encoder setBuffer:starts offset:0 atIndex:24];
        [encoder setBuffer:vertices offset:0 atIndex:27];
        [encoder setBuffer:indices offset:0 atIndex:28];
        [encoder dispatchThreadgroupsWithIndirectBuffer:count_records
            indirectBufferOffset:record + offsetof(oot_mesh_launch_record, dispatch)
            threadsPerThreadgroup:MTLSizeMake(32,1,1)];
        enc_c_end(encoder);
        g_geo_argument_buffer = count_records;
        g_geo_argument_offset = record + offsetof(oot_mesh_launch_record, draw);
        g_geo_index_buffer = indices;
        g_geo_index_offset = 0;
        g_geo_index_length = indices.length;
        g_geo_program = raster;
        g_oot_mesh_raster_vertices = vertices;
        p_draw triangles = {.prim=4, .count=3, .instances=1};
        g_pso_dirty = 1;
        draw(&triangles, NULL);
        rp_end();
        g_oot_mesh_raster_vertices = nil;
        g_geo_program = nil;
        g_geo_index_buffer = g_geo_argument_buffer = nil;
        args_dirty_all();
    }
    static unsigned used;
    if (++used <= 4 || used % 240 == 0)
        MLOG("Ocarina GPU foliage indirect: used=%u attempt=%u stage=%.16s chunks=%u map=%s task=%lu geometry=%lu",
             used, attempts, geometry->key, chunks, resident_only ? "resident" : "complete",
             (unsigned long)task_map->resources.count, (unsigned long)geometry_map->resources.count);
    return YES;
}

static BOOL oot_foliage_compute_draw(const p_draw *command) {
    static int enabled = -1;
    if (enabled < 0) {
        enabled = 0;
        if (oot_raw_game()) {
            const char *option = getenv("DM_NVN_OOT_FOLIAGE_COMPUTE");
            // Old per-title settings selected just the color pass. Enable the
            // paired route only when all three matching libraries are present.
            if (!option || !strcmp(option, "1") || !strcmp(option, "eb021183bf9b0092") ||
                !strcmp(option, "65a079a285d693a0")) {
                enabled = 1;
                for (NSString *stage in @[@"99280b7b8aae78df", @"65a079a285d693a0", @"eb021183bf9b0092"]) {
                    NSString *path = [g_msl_dir stringByAppendingPathComponent:[stage stringByAppendingString:@"_bk.metallib"]];
                    if (![[NSFileManager defaultManager] isReadableFileAtPath:path]) { enabled = 0; break; }
                }
            }
        }
    }
    return enabled && oot_compute_mesh_draw(command, true);
}
