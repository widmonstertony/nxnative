// Each published page holds the objects for its part of an immutable GPU
// descriptor table. A new version shares untouched pages with its predecessor.
enum { OOT_DESCRIPTOR_PAGE_SHIFT = 7 };
@interface OotDescriptorPage : NSObject {
@public
    NSDictionary<NSNumber *, id<MTLTexture>> *slots;
    NSArray<id<MTLTexture>> *textures;
    NSArray<id<MTLHeap>> *root_heaps;
    __unsafe_unretained id<MTLTexture> objects[1u << OOT_DESCRIPTOR_PAGE_SHIFT];
    uint32_t indices[1u << OOT_DESCRIPTOR_PAGE_SHIFT], count;
    uint32_t heaps[1u << OOT_DESCRIPTOR_PAGE_SHIFT];
    uint32_t last_heap, explicit_count;
    uint8_t explicit_indices[1u << OOT_DESCRIPTOR_PAGE_SHIFT];
    bool readonly_bc4[1u << OOT_DESCRIPTOR_PAGE_SHIFT], has_readonly_bc4;
    uint64_t epoch, usage, sample_epoch, sample_usage, regular_epoch, regular_usage;
}
@end
@implementation OotDescriptorPage
@end

@interface OotDescriptorPlan : NSObject {
@public
    NSArray<OotDescriptorPage *> *pages;
    NSArray<id<MTLHeap>> *root_heaps;
    bool has_readonly_bc4;
    uint64_t epoch, usage, sample_epoch, sample_usage, regular_epoch, regular_usage;
}
@end
@implementation OotDescriptorPlan
@end

typedef struct {
    unsigned explicit_entries, views, full_views, raw_buffers, writable, independent;
} oot_declared_texture_types;
static bool oot_profile_texture_plan(const char *key, bool mesh, bool compute, MTLRenderStages stages) {
    static uint64_t frame = UINT64_MAX;
    static bool active;
    static unsigned recent_count;
    static struct { char key[17]; uint32_t stages; bool mesh, compute; } recent[80];
    const uint64_t now = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (frame != now) {
        frame = now;
        const char *value = getenv("DM_NVN_OOT_TEXTURE_PLAN_PROFILE");
        active = value && !strcmp(value, "1");
        if (!active) recent_count = 0;
    }
    if (!active || recent_count == sizeof recent / sizeof *recent || !key) return false;
    for (unsigned i = 0; i < recent_count; ++i) {
        if (recent[i].mesh == mesh && recent[i].compute == compute && recent[i].stages == stages &&
            !strncmp(recent[i].key, key, 16))
            return false;
    }
    unsigned i = recent_count++;
    memcpy(recent[i].key, key, 16);
    recent[i].stages = (uint32_t)stages;
    recent[i].mesh = mesh;
    recent[i].compute = compute;
    return true;
}

static void oot_profile_texture_type(oot_declared_texture_types *types, id<MTLTexture> texture) {
    ++types->explicit_entries;
    id<MTLTexture> parent = texture.parentTexture;
    if (parent) {
        ++types->views;
        if (texture.parentRelativeLevel == 0 && texture.parentRelativeSlice == 0 &&
            texture.mipmapLevelCount == parent.mipmapLevelCount && texture.arrayLength == parent.arrayLength &&
            texture.textureType == parent.textureType && texture.pixelFormat == parent.pixelFormat)
            ++types->full_views;
    }
    if (texture.buffer) ++types->raw_buffers;
    if ((parent ?: texture).usage & (MTLTextureUsageRenderTarget | MTLTextureUsageShaderWrite))
        ++types->writable;
    if (!parent && !texture.buffer) ++types->independent;
}
static void oot_declare_pages(id<MTLCommandEncoder> encoder, OotDescriptorPlan *plan,
        bool compute, MTLRenderStages stages, bool heap_sample, const char *shader, bool mesh,
        bool bc4_sample_only, int argument, bool material_checked, bool material_ready,
        bool shadow_checked, bool shadow_ready) {
    bool dedup = legacy_use_dedup_on();
    bool regular_only = false;
    // The new read-only BC4 roots are heap-only for shader libraries whose
    // dynamic texture accesses were verified to use sample operations.
    if (plan->has_readonly_bc4) {
        static uint64_t checked_frame = UINT64_MAX;
        static bool allow_bc4, split_heaps;
        const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
        if (checked_frame != frame) {
            const char *mode = getenv("DM_NVN_OOT_BC4_HEAP_DECLARE");
            allow_bc4 = mode && !strcmp(mode, "1");
            const char *split = getenv("DM_NVN_OOT_SPLIT_BC4_HEAPS");
            split_heaps = split && !strcmp(split, "1");
            checked_frame = frame;
        }
        if (!bc4_sample_only || !allow_bc4) {
            regular_only = heap_sample && dedup && split_heaps && oot_texture_read_heaps_on();
            heap_sample = regular_only;
        }
    }
    heap_sample = heap_sample && dedup;
    if (heap_sample) {
        oot_sample_heap_note_stages(stages);
        if (!oot_scoped_heaps() || plan->root_heaps.count)
            oot_sample_heap_admit(encoder, compute, oot_scoped_heaps() ? plan->root_heaps : nil, regular_only);
    }
    uint64_t requested = MTLResourceUsageRead | ((uint64_t)stages << 32);
    uint64_t epoch = g_legacy_use.epoch;
    if (dedup && ((plan->epoch == epoch && (plan->usage & requested) == requested) ||
        (heap_sample && plan->regular_epoch == epoch && (plan->regular_usage & requested) == requested) ||
        (heap_sample && !regular_only && plan->sample_epoch == epoch && (plan->sample_usage & requested) == requested)))
        return;
    uint64_t started = oot_compat_begin(), access = 0;
    const bool profile = oot_profile_texture_plan(shader, mesh, compute, stages);
    oot_declared_texture_types types = {0};
    id<MTLResource> __unsafe_unretained batch[256];
    NSUInteger used = 0;
    for (OotDescriptorPage *page in plan->pages) {
        if (dedup && ((page->epoch == epoch && (page->usage & requested) == requested) ||
            (heap_sample && page->regular_epoch == epoch && (page->regular_usage & requested) == requested) ||
            (heap_sample && !regular_only && page->sample_epoch == epoch && (page->sample_usage & requested) == requested)))
            continue;
        const bool covered = heap_sample && (!regular_only || !page->has_readonly_bc4) && oot_texture_read_heaps_on() &&
            (oot_heap_covers_page(page->last_heap, epoch, requested) ||
             (page->last_heap && plan->root_heaps == g_oot_first_heap_list &&
              g_sample_heap_epoch == epoch && (requested & g_oot_heap_read_usage) == requested));
        const unsigned count = covered ? page->explicit_count : page->count;
        if (covered) g_legacy_use_skipped += page->count - count;
        for (unsigned entry = 0; entry < count; ++entry) {
            const unsigned i = covered ? page->explicit_indices[entry] : entry;
            if (!covered && heap_sample && (!regular_only || !page->readonly_bc4[i]) &&
                oot_sample_declared_by_heap(page->heaps[i], page->indices[i], epoch, requested)) {
                ++g_legacy_use_skipped;
                continue;
            }
            __unsafe_unretained id<MTLTexture> texture = page->objects[i];
            uint64_t combined;
            int skip;
            // Immutable page slots already carry the heap identity of each
            // base texture. Scalar bindings still resolve their own identity.
            const uint64_t heap_access = covered ? 0 :
                oot_heap_explicit_access_for_id(page->heaps[i], epoch);
            if (!oot_accumulate_usage(&g_legacy_use, page->indices[i], (uintptr_t)(__bridge void *)texture,
                                      requested | heap_access, dedup, &combined, &skip))
                MDIE("Cannot register indirect texture usage");
            if (skip) { ++g_legacy_use_skipped; continue; }
            if (used && (access != combined || used == sizeof batch / sizeof *batch)) {
                legacy_declare_pool_batch(encoder, batch, used, compute, access);
                used = 0;
            }
            access = combined;
            batch[used++] = texture;
            if (profile) oot_profile_texture_type(&types, texture);
        }
        if (regular_only) {
            page->regular_usage = (page->regular_epoch == epoch ? page->regular_usage : 0) | requested;
            page->regular_epoch = epoch;
        } else if (heap_sample) {
            page->sample_usage = (page->sample_epoch == epoch ? page->sample_usage : 0) | requested;
            page->sample_epoch = epoch;
        }
        else {
            page->usage = (page->epoch == epoch ? page->usage : 0) | requested;
            page->epoch = epoch;
        }
    }
    if (used) legacy_declare_pool_batch(encoder, batch, used, compute, access);
    if (regular_only) {
        plan->regular_usage = (plan->regular_epoch == epoch ? plan->regular_usage : 0) | requested;
        plan->regular_epoch = epoch;
    } else if (heap_sample) {
        plan->sample_usage = (plan->sample_epoch == epoch ? plan->sample_usage : 0) | requested;
        plan->sample_epoch = epoch;
    }
    else {
        plan->usage = (plan->epoch == epoch ? plan->usage : 0) | requested;
        plan->epoch = epoch;
    }
    if (profile && types.explicit_entries)
        MLOG("Ocarina descriptor declarations %.16s: mesh-raster=%u compute=%u stages=%#x explicit=%u views=%u full-views=%u buffer=%u writable=%u standalone=%u arg=%d material=%u/%u shadow=%u/%u",
             shader, mesh, compute, (unsigned)stages, types.explicit_entries, types.views,
             types.full_views, types.raw_buffers, types.writable, types.independent, argument,
             material_ready, material_checked, shadow_ready, shadow_checked);
    oot_compat_end(OOT_RESOURCE_DECLARATIONS, started);
}
typedef NSMutableDictionary<NSNumber *, NSMutableDictionary<NSNumber *, id<MTLTexture>> *> OotPageEdits;
typedef NSDictionary<NSNumber *, OotDescriptorPage *> OotPageMap;

static void oot_page_edit(OotPageMap *old, OotPageEdits *edits, int index, id<MTLTexture> texture) {
    NSNumber *key = @((unsigned)index >> OOT_DESCRIPTOR_PAGE_SHIFT);
    NSMutableDictionary *page = edits[key];
    if (!page) {
        OotDescriptorPage *prior = old[key];
        page = prior ? [prior->slots mutableCopy] : [NSMutableDictionary dictionary];
        edits[key] = page;
    }
    if (texture) page[@(index)] = texture;
    else [page removeObjectForKey:@(index)];
}

static OotPageMap *oot_publish_pages(OotPageMap *old, OotPageEdits *edits) {
    NSMutableDictionary *next = old ? [old mutableCopy] : [NSMutableDictionary dictionary];
    for (NSNumber *key in edits) {
        NSDictionary *entries = edits[key];
        if (!entries.count) { [next removeObjectForKey:key]; continue; }
        OotDescriptorPage *page = [OotDescriptorPage new];
        page->slots = entries;
        page->textures = entries.allValues;
        bool heap_sample = oot_sample_heap_on();
        NSMutableSet<id<MTLHeap>> *root_heaps = [NSMutableSet set];
        for (id<MTLTexture> texture in page->textures) {
            unsigned i = page->count++;
            if (heap_sample) {
                const uint32_t heap_id = oot_sample_heap_id(texture);
                page->heaps[i] = heap_id;
                page->readonly_bc4[i] = heap_id &&
                    objc_getAssociatedObject(texture, &oot_bc4_sample_root_key) != nil;
                page->has_readonly_bc4 |= page->readonly_bc4[i];
                if (heap_id) {
                    page->last_heap = MAX(page->last_heap, heap_id);
                    [root_heaps addObject:texture.heap];
                }
                else page->explicit_indices[page->explicit_count++] = (uint8_t)i;
            }
            page->objects[i] = texture;
            page->indices[i] = oot_usage_slot(&g_legacy_use,(uintptr_t)(__bridge void *)texture,true);
        }
        page->root_heaps = root_heaps.allObjects;
        next[key] = page;
    }
    return next;
}
// A dynamically indexed texture/sampler shader reads the table itself from a
// device pointer in its argument block. Replaying only statically resolved
// descriptors leaves that pointer zero and faults the whole Metal 3 queue.
// This uses the same wire layout as the shader producer and the Metal 4 path,
// with explicit indirect resource usage and lifetime management for Metal 3.
typedef struct {
    __strong id<MTLBuffer> buffer;
    __strong NSArray<id<MTLTexture>> *textures, *explicit_textures;
    __strong NSArray<id<MTLHeap>> *asset_heaps;
    __strong OotPageMap *page_map;
    __strong NSArray<OotDescriptorPage *> *pages;
    __strong NSArray *held_pages;
    __strong OotDescriptorPlan *plan;
    __strong NSArray<id<MTLSamplerState>> *samplers;
    __strong id<MTLBuffer> feedback;
    // IDs with no cached view at the time this table read them. A pool
    // change can make such an ID resolvable before the next registration.
    __strong NSMutableIndexSet *storage_pending;
    uint64_t gpu, reg, ser, dirty, sparse, feedback_generation, frame, pool_epoch;
    bool pending, dense_aliases;
    int base, dtt, dpf, is_sampler;
} legacy_pool_snapshot;
// Plan each immutable table once. Keep every original texture alive for
// its descriptor, including views declared through the owning asset heap.
static void legacy_plan_texture_heaps(legacy_pool_snapshot *slot) {
    NSMutableSet<id<MTLHeap>> *heaps = [NSMutableSet set];
    NSMutableArray<id<MTLTexture>> *other = [NSMutableArray array];
    for (id<MTLTexture> texture in slot->textures) {
        id<MTLTexture> root = texture;
        while (root.parentTexture) root = root.parentTexture;
        id<MTLHeap> heap = root.heap;
        if (heap && objc_getAssociatedObject(heap, &oot_asset_heap_key)) [heaps addObject:heap];
        else [other addObject:texture];
    }
    slot->asset_heaps = heaps.allObjects;
    slot->explicit_textures = heaps.count ? other : nil;
    static unsigned reports;
    if (slot->textures.count > 256 && reports++ < 8)
        MLOG("Ocarina asset residency: %lu indirect textures, %lu read-only heaps, %lu explicit resources",
             (unsigned long)slot->textures.count, (unsigned long)heaps.count, (unsigned long)other.count);
}
static void oot_set_pages(legacy_pool_snapshot *slot, OotPageEdits *edits) {
    if (slot->held_pages) defer_obj_unref(slot->held_pages);
    slot->page_map = oot_publish_pages(slot->page_map, edits);
    slot->pages = slot->page_map.allValues;
    slot->plan = [OotDescriptorPlan new];
    slot->plan->pages = slot->pages;
    NSMutableSet<id<MTLHeap>> *root_heaps = [NSMutableSet set];
    for (OotDescriptorPage *page in slot->pages)
        [root_heaps addObjectsFromArray:page->root_heaps];
    slot->plan->root_heaps = root_heaps.allObjects;
    for (OotDescriptorPage *page in slot->pages) {
        if (page->has_readonly_bc4) {
            slot->plan->has_readonly_bc4 = true;
            break;
        }
    }
    slot->held_pages = @[slot->textures, slot->pages];
}
static legacy_pool_snapshot g_legacy_pool_snapshots[16];
static unsigned g_legacy_pool_next;

enum {
    LEGACY_FEEDBACK_WORDS = (1u << 20) / 32,
    LEGACY_COLD_UPLOAD_BYTES = 16u << 20,
    LEGACY_REQUEST_UPLOAD_BYTES = 128u << 20
};
static id<MTLBuffer> g_legacy_pool_feedback;
static uint32_t g_legacy_pool_seen[LEGACY_FEEDBACK_WORDS];
static uint64_t g_legacy_feedback_frame = UINT64_MAX, g_legacy_feedback_generation;
static uint64_t g_legacy_cold_bytes, g_legacy_requested_bytes;

static bool legacy_pool_feedback_shader(const char *key) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *option = getenv("DM_NVN_OOT_POOL_FEEDBACK");
        enabled = DM_GAME_PROGRAM_ID == 0x0400486024DEC000ull && option && !strcmp(option, "1");
    }
    if (!enabled) return false;
    static const char *const keys[] = {
        "19f99e925937b038_b", "1e4d2630d24846d0_b", "22a12b15649c3bfe_b",
        "792f87d4fb3b972d_b", "a0ee5487921dd991_b", "bd75f2962d28d424_b",
        "dccc90caa186d792_b"
    };
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
        if (!strcmp(key, keys[i])) return true;
    return false;
}

static uint64_t legacy_pool_feedback_scan(int upper) {
    uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (frame == g_legacy_feedback_frame) return frame;
    g_legacy_feedback_frame = frame;
    g_legacy_cold_bytes = g_legacy_requested_bytes = 0;
    if (!g_legacy_pool_feedback) {
        g_legacy_pool_feedback = [g_dev newBufferWithLength:sizeof g_legacy_pool_seen options:MTLResourceStorageModeShared];
        if (!g_legacy_pool_feedback.contents) MDIE("Cannot allocate legacy texture request bitmap");
        memset(g_legacy_pool_feedback.contents, 0, sizeof g_legacy_pool_seen);
        res_add(g_legacy_pool_feedback);
    }
    const _Atomic uint32_t *source = g_legacy_pool_feedback.contents;
    unsigned words = MIN((unsigned)upper + 31, 1u << 20) / 32;
    unsigned fresh = 0;
    for (unsigned i = 0; i < words; i++) {
        uint32_t marked = atomic_load_explicit(source + i, memory_order_relaxed);
        fresh += __builtin_popcount(marked & ~g_legacy_pool_seen[i]);
        g_legacy_pool_seen[i] |= marked;
    }
    if (fresh) {
        g_legacy_feedback_generation++;
        if (g_legacy_feedback_generation < 16 || g_legacy_feedback_generation % 100 == 0)
            MLOG("Ocarina texture feedback: %u newly requested IDs at frame %llu", fresh, (unsigned long long)frame);
    }
    return frame;
}

static bool legacy_pool_allow_upload(const treg_t *registration, unsigned index) {
    if (registration->view || tex_get(registration->t.serial)) return true;
    if (registration->t.d.flags & NVN_TEXTURE_FLAGS_COMPRESSIBLE) return false;
    if (index >= (1u << 20)) return false;
    bool requested = g_legacy_pool_seen[index >> 5] & (1u << (index & 31));
    uint64_t *spent = requested ? &g_legacy_requested_bytes : &g_legacy_cold_bytes;
    uint64_t budget = requested ? LEGACY_REQUEST_UPLOAD_BYTES : LEGACY_COLD_UPLOAD_BYTES;
    uint64_t bytes = registration->t.L.size ? registration->t.L.size : 1;
    if (!requested && (bytes > 256u * 1024u ||
        g_dev.currentAllocatedSize >= g_dev.recommendedMaxWorkingSetSize)) return false;
    // Let one genuinely requested large allocation consume the full frame
    // budget so an individual texture cannot starve waiting for an empty frame.
    if (*spent && (*spent >= budget || bytes > budget - *spent)) return false;
    *spent += bytes;
    return true;
}

static bool legacy_pool_storage_live(const tex_t *t) {
    const pool_t *p = t->pool;
    if (p && p->magic != MAGIC('P', 'O', 'O', 'L')) return false;
    if (p && nvn_sparse_pool(p)) return true;
    // This is only a bounds check. Adding a backing pool to the permanent
    // residency list here pins buffers even for descriptors the table rejects.
    uint64_t addr = (uint64_t)(uintptr_t)t->mem, len = t->L.size ? t->L.size : 1;
    if (!addr || len > UINT64_MAX - addr) return false;
    if (pc_get(addr, len)) return true;
    pthread_mutex_lock(&g_mu);
    bool live = pool_find(addr, len) >= 0;
    pthread_mutex_unlock(&g_mu);
    return live;
}

// Match the fast lookup's generation checks. A stale or explicit view can
// change type on reconstruction, so leave those cases to the normal resolver.
static bool legacy_pool_type_matches(const treg_t *r, int dtt, uint64_t ser, uint64_t dirty) {
    if (legacy_view_current(r, ser, dirty))
        return r->view_type == (MTLTextureType)dtt;
    static int fixed_types = -1;
    if (fixed_types < 0) {
        const char *option = getenv("DM_NVN_OOT_POOL_TYPE_BOUNDS");
        fixed_types = oot_raw_game() && option && !strcmp(option, "1");
    }
    // Ordinary 2D base textures and same-target views stay 2D when a dirty
    // upload swaps their allocation. Leave explicit target changes, sparse
    // storage, and previously resolved alternate types on the normal path.
    if (fixed_types && dtt != MTLTextureType2D && r->t.d.target == NVN_TEXTURE_TARGET_2D &&
        !r->view_sparse && !(r->t.d.flags & NVN_TEXTURE_FLAGS_SPARSE) &&
        (!r->has_v || !r->v.set_target || r->v.target == NVN_TEXTURE_TARGET_2D) &&
        (!r->view || r->view_type == MTLTextureType2D))
        return false;
    return true;
}

#include "nvn_oot_requested_ids.h"

static bool legacy_pool_requested_only(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *value = getenv("DM_NVN_OOT_SPARSE_POOL_TABLE");
        enabled = value && !strcmp(value, "1");
    }
    return enabled;
}

// Only GPU-requested descriptors may ask for a compatible dimensional view.
static bool oot_pool_view_requested(bool feedback, unsigned index) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *option = getenv("DM_NVN_OOT_REQUESTED_POOL_VIEWS");
        enabled = oot_raw_game() && option && !strcmp(option, "1");
    }
    return feedback && enabled && index < (1u << 20) &&
        (g_legacy_pool_seen[index >> 5] & (1u << (index & 31)));
}

static bool oot_dense_aliases_on(void) {
    static uint64_t checked_frame = UINT64_MAX;
    static bool enabled;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (checked_frame != frame) {
        const char *option = getenv("DM_NVN_OOT_DENSE_VIEW_ALIASES");
        enabled = oot_raw_game() && option && !strcmp(option, "1");
        checked_frame = frame;
    }
    return enabled;
}

static bool oot_full_sample_view_matches_storage(id<MTLTexture> view, id<MTLTexture> parent) {
    if (!parent || view.buffer || parent.buffer || view.parentRelativeLevel || view.parentRelativeSlice)
        return false;
    const MTLTextureType type = view.textureType;
    return (type == MTLTextureType2D || type == MTLTextureType2DArray) && type == parent.textureType &&
        view.pixelFormat == parent.pixelFormat && view.width == parent.width && view.height == parent.height &&
        view.depth == parent.depth && view.arrayLength == parent.arrayLength &&
        view.mipmapLevelCount == parent.mipmapLevelCount && view.sampleCount == parent.sampleCount &&
        view.storageMode == parent.storageMode && view.hazardTrackingMode == parent.hazardTrackingMode;
}

static uint32_t oot_sample_view_swizzle(id<MTLTexture> texture) {
    MTLTextureSwizzleChannels swizzle = texture.swizzle;
    return (uint32_t)swizzle.red | ((uint32_t)swizzle.green << 8) |
           ((uint32_t)swizzle.blue << 16) | ((uint32_t)swizzle.alpha << 24);
}

static id<MTLTexture> oot_compact_dense_view(treg_t *registration, id<MTLTexture> view, uint64_t *rid) {
    // The original registered view is retained independently. Only this
    // immutable, read-only descriptor table uses the substitute resource.
    if (!view || (__bridge void *)view != registration->view) return view;
    if (!registration->dense_alias_checked) {
        registration->dense_alias_checked = true;
        id<MTLTexture> parent = view.parentTexture;
        if (oot_full_sample_view_matches_storage(view, parent)) {
            static char key;
            const uint32_t swizzle = oot_sample_view_swizzle(view);
            id<MTLTexture> alias = nil;
            if (swizzle == oot_sample_view_swizzle(parent) && parent.usage == view.usage) {
                alias = parent;
            } else {
                // All other sampling properties equal the common parent.
                // Weak values avoid a parent -> child -> parent retain cycle.
                const uint64_t identity = ((uint64_t)view.usage << 32) | swizzle;
                NSMapTable<NSNumber *, id<MTLTexture>> *views = objc_getAssociatedObject(parent, &key);
                if (!views) {
                    views = [NSMapTable strongToWeakObjectsMapTable];
                    objc_setAssociatedObject(parent, &key, views, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
                }
                alias = [views objectForKey:@(identity)];
                if (!alias) [views setObject:view forKey:@(identity)];
            }
            if (alias && alias != view) {
                const uint64_t replacement = legacy_texture_rid(alias);
                if (replacement) {
                    registration->dense_alias = (void *)CFBridgingRetain(alias);
                    oot_dirty_view_changed(registration);
                    registration->dense_alias_rid = replacement;
                    static unsigned replacements;
                    if (++replacements <= 8 || replacements % 2048 == 0)
                        MLOG("Ocarina dense texture aliases reused %u exact full views", replacements);
                }
            }
        }
    }
    if (!registration->dense_alias) return view;
    *rid = registration->dense_alias_rid;
    return (__bridge id<MTLTexture>)registration->dense_alias;
}

static uint64_t legacy_pool_texture_mode(int index, int dtt, uint64_t dirty, bool feedback,
        bool dense_aliases, bool *pending, NSMutableArray<id<MTLTexture>> *textures) {
    treg_t *registration = &g_treg[index];
    bool allow_view = oot_pool_view_requested(feedback, (unsigned)index);
    if (index == 0 || !registration->ok ||
        (!allow_view && !legacy_pool_type_matches(registration, dtt, legacy_texture_generation(), dirty)) ||
        (!registration->view && !legacy_pool_storage_live(&registration->t)))
        return 0;
    if (feedback && !legacy_pool_allow_upload(registration, (unsigned)index)) {
        if ((unsigned)index < (1u << 20) &&
            (g_legacy_pool_seen[index >> 5] & (1u << (index & 31))) &&
            !(registration->t.d.flags & NVN_TEXTURE_FLAGS_COMPRESSIBLE))
            *pending = true;
        return 0;
    }
    void *view = NULL;
    uint64_t rid = tex_fast_rid(index, &view);
    id<MTLTexture> texture = (__bridge id<MTLTexture>)view;
    if (!texture || !rid) return 0;
    MTLTextureType have = texture.textureType, want = (MTLTextureType)dtt;
    if (have != want) {
        const bool array_pair =
            (have == MTLTextureType2D && want == MTLTextureType2DArray) ||
            (have == MTLTextureType2DArray && want == MTLTextureType2D);
        if (!allow_view || !array_pair) return 0;
        texture = tex_fit(index, texture, want, &rid);
        if (!texture || !rid || texture.textureType != want) return 0;
        static unsigned logged;
        if (logged++ < 24) MLOG("Ocarina dynamic texture ID %d, compatible view %lu -> %lu, %lux%lu",
             index, (unsigned long)have, (unsigned long)want, (unsigned long)texture.width, (unsigned long)texture.height);
    }
    if (dense_aliases) texture = oot_compact_dense_view(registration, texture, &rid);
    [textures addObject:texture];
    return rid;
}

static uint64_t legacy_pool_texture(int index, int dtt, uint64_t dirty, bool feedback,
        bool *pending, NSMutableArray<id<MTLTexture>> *textures) {
    return legacy_pool_texture_mode(index, dtt, dirty, feedback, false, pending, textures);
}

static void oot_dirty_interval_table_edit(const legacy_pool_snapshot *slot,
        const uint64_t *previous, const uint64_t *next, uint32_t descriptor, bool refresh);

// Recheck the dense table when the registration or owner journal cannot prove
// a small change. Many such invalidations leave the actual Metal IDs intact.
// In-flight tables are immutable. Only allocate a replacement if an ID differs.
static bool legacy_refresh_dense_table(legacy_pool_snapshot *slot, uint64_t reg,
        uint64_t ser, uint64_t dirty, uint64_t sparse, uint64_t pool_epoch,
        int dtt, int base, int count, bool dense_aliases) {
    if (!slot || !slot->page_map || slot->buffer.length !=
            DMSH_POOL_HEAD + sizeof(uint64_t) * ((size_t)count + 2)) return false;
    const uint8_t *bytes = slot->buffer.contents;
    if (!bytes || *(const uint32_t *)bytes != (uint32_t)count) return false;
    const uint64_t *old = (const uint64_t *)(bytes + DMSH_POOL_HEAD);
    const uint64_t dummy = old[count];
    id<MTLBuffer> buffer = nil;
    uint64_t *ids = NULL;
    OotPageEdits *edits = nil;
    NSMutableArray *resolved = nil;
    NSMutableIndexSet *storage_pending = slot->storage_pending ? [NSMutableIndexSet indexSet] : nil;
    oot_requested_ids registered = oot_requested_ids_begin(g_registered_texture_ids,
        (uint32_t)base, MIN((uint32_t)(base + count), 1u << 20));
    uint32_t registered_id;
    while (oot_requested_ids_next(&registered, &registered_id)) {
        int index = (int)registered_id, i = index - base;
        treg_t *entry = &g_treg[index];
        uint64_t rid = 0;
        __unsafe_unretained id<MTLTexture> texture = nil;
        if (index > 0 && entry->ok) {
            if (legacy_view_current(entry, legacy_texture_generation(), dirty)) {
                if (entry->view_type == (MTLTextureType)dtt) {
                    rid = entry->view_rid;
                    texture = (__bridge id<MTLTexture>)entry->view;
                    if (dense_aliases) texture = oot_compact_dense_view(entry, texture, &rid);
                }
            } else {
                if (!resolved) resolved = [NSMutableArray arrayWithCapacity:1];
                [resolved removeAllObjects];
                bool pending = false;
                rid = legacy_pool_texture_mode(index, dtt, dirty, false, dense_aliases, &pending, resolved);
                texture = resolved.lastObject;
            }
            if (!entry->view) [storage_pending addIndex:(NSUInteger)index];
        }
        if (old[i] == (rid ? rid : dummy)) continue;
        if (!buffer) {
            buffer = [g_dev newBufferWithLength:slot->buffer.length options:MTLResourceStorageModeShared];
            if (!buffer.contents) return false;
            memcpy(buffer.contents, bytes, slot->buffer.length);
            ids = (uint64_t *)((uint8_t *)buffer.contents + DMSH_POOL_HEAD);
            edits = [NSMutableDictionary dictionary];
        }
        ids[i] = rid ? rid : dummy;
        oot_dirty_interval_table_edit(slot, old, ids, registered_id, true);
        oot_page_edit(slot->page_map, edits, index, rid ? texture : nil);
    }
    if (buffer) {
        uint64_t gpu = legacy_buffer_gpu(buffer);
        if (!gpu || !slot->textures.firstObject) return false;
        res_add(buffer);
        defer_obj_release(slot->buffer);
        slot->buffer = buffer;
        slot->gpu = gpu;
        oot_set_pages(slot, edits);
    }
    // As in the full build, publish the generations observed before the walk.
    // Concurrent mutations therefore invalidate the snapshot at its next use.
    slot->reg = reg;
    slot->ser = ser;
    slot->dirty = dirty;
    slot->sparse = sparse;
    slot->pool_epoch = pool_epoch;
    slot->dense_aliases = dense_aliases;
    slot->storage_pending = storage_pending;
    return true;
}

// g_rmu already protects descriptor registrations. The owner journal has its
// own lock so an independent texture retirement cannot expose half a record.
typedef enum {
    LEGACY_DELTA_OK,
    LEGACY_DELTA_NO_SNAPSHOT,
    LEGACY_DELTA_REGISTRY,
    LEGACY_DELTA_OWNER_GLOBAL,
    LEGACY_DELTA_OWNER_HISTORY,
    LEGACY_DELTA_OWNER_ROUNDS,
    LEGACY_DELTA_MAPPING,
    LEGACY_DELTA_DIRTY,
    LEGACY_DELTA_ALLOCATION,
    LEGACY_DELTA_RESULT_COUNT,
} legacy_delta_result;

// Keep the small stack copy for short intervals. On a large interval,
// collect ownership buckets as bits while the journal is stable, then use
// the reverse lists outside its lock. Multiple events for one storage
// location need only one descriptor lookup.
static legacy_delta_result legacy_collect_long_owner_history(uint64_t prior, uint64_t now,
        int base, int count, NSMutableIndexSet *affected) {
    enum { WORDS = OOT_VIEW_OWNER_BUCKETS / 64 };
    uint64_t serial_buckets[WORDS] = {0};
    uint64_t storage_buckets[WORDS] = {0};
    pthread_mutex_lock(&g_oot_owner_journal_mu);
    for (uint64_t revision = prior + 1; revision <= now; ++revision) {
        const oot_owner_event item = g_oot_owner_journal[revision % OOT_OWNER_JOURNAL_SIZE];
        if (item.revision != revision || (!item.serial && !item.storage)) {
            pthread_mutex_unlock(&g_oot_owner_journal_mu);
            return item.revision == revision ? LEGACY_DELTA_OWNER_GLOBAL : LEGACY_DELTA_OWNER_HISTORY;
        }
        if (item.storage) {
            const unsigned bucket = item.storage - 1;
            storage_buckets[bucket / 64] |= UINT64_C(1) << (bucket % 64);
        } else {
            const unsigned bucket = oot_view_owner_bucket(item.serial);
            serial_buckets[bucket / 64] |= UINT64_C(1) << (bucket % 64);
        }
    }
    pthread_mutex_unlock(&g_oot_owner_journal_mu);

    for (unsigned word = 0; word < WORDS; ++word) {
        uint64_t bits = serial_buckets[word];
        while (bits) {
            const unsigned bucket = word * 64 + (unsigned)__builtin_ctzll(bits);
            bits &= bits - 1;
            for (int node = g_oot_tregs_by_serial[bucket]; node; node = g_treg[node - 1].serial_next) {
                const int index = node - 1;
                if (index > 0 && index >= base && index - base < count)
                    [affected addIndex:(NSUInteger)index];
            }
        }
        bits = storage_buckets[word];
        while (bits) {
            const unsigned bucket = word * 64 + (unsigned)__builtin_ctzll(bits);
            bits &= bits - 1;
            for (int node = g_oot_tregs_by_storage[bucket]; node; node = g_treg[node - 1].storage_next) {
                const int index = node - 1;
                if (index > 0 && index >= base && index - base < count)
                    [affected addIndex:(NSUInteger)index];
            }
        }
    }
    static unsigned large_histories;
    if (++large_histories <= 8 || large_histories % 8192 == 0)
        MLOG("Ocarina owner history: %llu changes, %lu affected descriptor IDs",
             (unsigned long long)(now - prior), (unsigned long)affected.count);
    return LEGACY_DELTA_OK;
}

static legacy_delta_result legacy_collect_owner_ids(uint64_t prior, uint64_t now, int base, int count,
        NSMutableIndexSet *affected, bool include_collisions) {
    if (prior == now) return LEGACY_DELTA_OK;
    if (!oot_owner_journal_enabled() || now < prior || now - prior > OOT_OWNER_JOURNAL_SIZE ||
        base < 0 || count < 0 || count > (1 << 20) - base) return LEGACY_DELTA_OWNER_HISTORY;
    if (now - prior > OOT_OWNER_PATCH_LIMIT) {
        const char *option = getenv("DM_NVN_OOT_DENSE_OWNER_HISTORY");
        if (!option || strcmp(option, "1") != 0) return LEGACY_DELTA_OWNER_HISTORY;
        const uint64_t global = atomic_load_explicit(&g_oot_view_owner_all, memory_order_relaxed);
        if (global > prior && global <= now) return LEGACY_DELTA_OWNER_GLOBAL;
        return legacy_collect_long_owner_history(prior, now, base, count, affected);
    }
    oot_owner_event events[OOT_OWNER_PATCH_LIMIT];
    unsigned used = 0;
    pthread_mutex_lock(&g_oot_owner_journal_mu);
    for (uint64_t revision = prior + 1; revision <= now; revision++) {
        const oot_owner_event item = g_oot_owner_journal[revision % OOT_OWNER_JOURNAL_SIZE];
        if (item.revision != revision || (!item.serial && !item.storage)) {
            pthread_mutex_unlock(&g_oot_owner_journal_mu);
            return item.revision == revision ? LEGACY_DELTA_OWNER_GLOBAL : LEGACY_DELTA_OWNER_HISTORY;
        }
        events[used++] = item;
    }
    pthread_mutex_unlock(&g_oot_owner_journal_mu);
    for (unsigned i = 0; i < used; i++) {
        const oot_owner_event item = events[i];
        if (item.storage) {
            int node = g_oot_tregs_by_storage[item.storage - 1];
            for (; node; node = g_treg[node - 1].storage_next) {
                int index = node - 1;
                if (index > 0 && index >= base && index - base < count)
                    [affected addIndex:(NSUInteger)index];
            }
        } else {
            int node = g_oot_tregs_by_serial[oot_view_owner_bucket(item.serial)];
            for (; node; node = g_treg[node - 1].serial_next) {
                int index = node - 1;
                if (index > 0 && index >= base && index - base < count &&
                    (include_collisions || g_treg[index].t.serial == item.serial))
                    [affected addIndex:(NSUInteger)index];
            }
        }
    }
    return LEGACY_DELTA_OK;
}

// A cached view has independent backing ownership or is revalidated by
// the owner journal. A mapping-only mutation can change the lookup for a
// previously unresolved storage span, even if another table has since
// resolved it. Use the previous snapshot's list, not today's view cache.
static bool legacy_collect_pool_ids(const legacy_pool_snapshot *slot, uint64_t epoch,
                                    NSMutableIndexSet *affected) {
    if (slot->pool_epoch == epoch) return true;
    if (!slot->storage_pending) return false;
    if (!slot->storage_pending.count) return true;

    oot_pool_delta_range ranges[OOT_POOL_DELTA_CAPACITY];
    size_t count;
    pthread_mutex_lock(&g_mu);
    bool available = oot_pool_delta_read(&g_oot_texture_pool_journal, slot->pool_epoch,
                                         epoch, ranges, &count);
    pthread_mutex_unlock(&g_mu);
    if (!available) return false;

    unsigned matches = 0;
    NSUInteger index = slot->storage_pending.firstIndex;
    while (index != NSNotFound) {
        const treg_t *entry = &g_treg[index];
        const uint64_t address = (uintptr_t)entry->t.mem;
        const uint64_t length = entry->t.L.size ? entry->t.L.size : 1;
        if (entry->ok && oot_pool_delta_contains(ranges, count, address, length)) {
            [affected addIndex:index];
            ++matches;
        }
        index = [slot->storage_pending indexGreaterThanIndex:index];
    }
    static unsigned reports;
    if (++reports <= 12 || reports % 8192 == 0)
        MLOG("Ocarina pool journal: %zu mappings, %u/%lu unresolved texture IDs affected",
             count, matches, (unsigned long)slot->storage_pending.count);
    return true;
}

static bool oot_patch_owner_rounds_enabled(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *option = getenv("DM_NVN_OOT_PATCH_OWNER_ROUNDS");
        enabled = oot_owner_journal_enabled() && option && !strcmp(option, "1");
    }
    return enabled;
}

// Retired dense tables retain their GPU addresses without allocating a new
// Metal buffer for every small descriptor change. Only the serialized replay
// calls this pool, and completion of the logical submission gates reuse.
static struct {
    __strong id<MTLBuffer> buffer;
    uint64_t fence;
} g_oot_retired_descriptor_tables[64];

static bool oot_reuse_descriptor_buffers(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *value = getenv("DM_NVN_OOT_DESCRIPTOR_BUFFER_REUSE");
        enabled = oot_raw_game() && value && !strcmp(value, "1");
    }
    return enabled;
}

static id<MTLBuffer> oot_acquire_descriptor_buffer(NSUInteger size) {
    if (!oot_reuse_descriptor_buffers()) return nil;
    const uint64_t done = atomic_load_explicit(&g_done, memory_order_acquire);
    for (unsigned i = 0; i < sizeof g_oot_retired_descriptor_tables / sizeof g_oot_retired_descriptor_tables[0]; ++i) {
        id<MTLBuffer> buffer = g_oot_retired_descriptor_tables[i].buffer;
        if (buffer && buffer.length == size && g_oot_retired_descriptor_tables[i].fence <= done) {
            g_oot_retired_descriptor_tables[i].buffer = nil;
            return buffer;
        }
    }
    return nil;
}

static void oot_retire_descriptor_buffer(id<MTLBuffer> buffer, bool unused) {
    if (oot_reuse_descriptor_buffers() && buffer.length <= (512u << 10)) {
        const uint64_t fence = unused ? 0 :
            atomic_load_explicit(&g_sub_active, memory_order_acquire)
            ? atomic_load_explicit(&g_sub_pending_fence, memory_order_relaxed)
            : atomic_load_explicit(&g_fence, memory_order_acquire) + 1;
        for (unsigned i = 0; i < sizeof g_oot_retired_descriptor_tables / sizeof g_oot_retired_descriptor_tables[0]; ++i) {
            if (!g_oot_retired_descriptor_tables[i].buffer) {
                g_oot_retired_descriptor_tables[i].buffer = buffer;
                g_oot_retired_descriptor_tables[i].fence = fence;
                return;
            }
        }
    }
    defer_obj_release(buffer);
}

// Build a new snapshot only if a changed requested ID resolves
// differently. An in-flight argument buffer always retains its original table.
// The descriptor registry is locked, but the guest can dirty memory while
// Metal resolves and uploads textures. Reuse the upload-span checks for
// both the initial journal and a new write observed during the replay.
extern unsigned nvn_dirty_collect_pages(uint64_t prior, uint64_t next, uintptr_t *pages, unsigned capacity);
extern bool nvn_dirty_span_contains(const void *span, const void *ptr, size_t length);

enum { OOT_DIRTY_PAGES = 128 };
static struct {
    uint64_t prior, next;
    uintptr_t page[OOT_DIRTY_PAGES];
    unsigned count;
} g_oot_dirty_pages[4];
static unsigned g_oot_dirty_next;

static int oot_dirty_page_compare(const void *a, const void *b) {
    const uintptr_t lhs = *(const uintptr_t *)a, rhs = *(const uintptr_t *)b;
    return (lhs > rhs) - (lhs < rhs);
}

static bool oot_dirty_page_disjoint(const uintptr_t *pages, unsigned count,
                                    uintptr_t lo, size_t bytes, uintptr_t page_size) {
    if (!bytes || bytes > UINTPTR_MAX - lo) return false;
    const uintptr_t first = lo & ~(page_size - 1), end = lo + bytes;
    unsigned start = 0, stop = count;
    while (start < stop) {
        const unsigned mid = start + (stop - start) / 2;
        if (pages[mid] < first) start = mid + 1;
        else stop = mid;
    }
    return start == count || pages[start] >= end;
}

static bool oot_dirty_page_index_on(void) {
    static uint64_t checked = UINT64_MAX;
    static bool enabled;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (checked != frame) {
        const char *option = getenv("DM_NVN_OOT_DIRTY_PAGE_INDEX");
        enabled = option && !strcmp(option, "1");
        checked = frame;
    }
    return enabled;
}

extern uint64_t nvn_dirty_range_revision(void);

enum {
    OOT_DIRTY_COVER_BITS = 16384,
    OOT_DIRTY_COVER_SHIFT = 16,
    OOT_DIRTY_COVER_EXCEPTIONS = 384,
};

typedef struct {
    const uint64_t *ids;
    uint64_t dirty, owner, registry, views, ranges, pool, sparse;
    uint64_t dummy;
    int base, count, type;
    bool dense_aliases;
    uint16_t exceptions;
    uint64_t coverage[OOT_DIRTY_COVER_BITS / 64];
    uint32_t retry[OOT_DIRTY_COVER_EXCEPTIONS];
} oot_dirty_coverage;

static oot_dirty_coverage g_oot_dirty_coverage[sizeof g_legacy_pool_snapshots / sizeof *g_legacy_pool_snapshots];

static unsigned oot_dirty_coverage_mode(void) {
    static uint64_t frame = UINT64_MAX;
    static unsigned mode;
    const uint64_t current = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (frame != current) {
        frame = current;
        const char *setting = getenv("DM_NVN_OOT_DIRTY_TABLE_COVERAGE");
        mode = setting && setting[0] && !setting[1] && (setting[0] == '1' || setting[0] == '2')
            ? (unsigned)(setting[0] - '0') : 0;
    }
    return mode;
}

static unsigned oot_dirty_page_group(uintptr_t address) {
    return (unsigned)(address >> OOT_DIRTY_COVER_SHIFT) & (OOT_DIRTY_COVER_BITS - 1);
}

static void oot_dirty_watch_span(oot_dirty_coverage *proof, uintptr_t address, size_t length, uintptr_t page_size) {
    // The dirty journal reports page starts. Rounding the first byte down
    // also covers a source starting in the middle of a large CPU page.
    const uintptr_t mask = page_size - 1;
    const uintptr_t first = (address & ~mask) >> OOT_DIRTY_COVER_SHIFT;
    const uintptr_t last = ((address + length - 1) & ~mask) >> OOT_DIRTY_COVER_SHIFT;
    if (last - first >= OOT_DIRTY_COVER_BITS - 1) {
        memset(proof->coverage, 0xff, sizeof proof->coverage);
        return;
    }
    for (uintptr_t group = first; group <= last; ++group) {
        const unsigned bit = (unsigned)group & (OOT_DIRTY_COVER_BITS - 1);
        proof->coverage[bit / 64] |= UINT64_C(1) << (bit % 64);
    }
}

static bool oot_dirty_coverage_touched(const oot_dirty_coverage *proof, const uintptr_t *pages, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        const unsigned bit = oot_dirty_page_group(pages[i]);
        if (proof->coverage[bit / 64] & (UINT64_C(1) << (bit % 64))) return true;
    }
    return false;
}

// A descriptor can avoid the per-view dirty test only while the Metal ID
// still names the same uploaded bytes. Keep the source intervals by table
// and add changed registrations and unresolved views back to the usual walk.
enum { OOT_DIRTY_INTERVAL_LIMIT = 8192, OOT_DIRTY_INTERVAL_MUTATIONS = 384 };
typedef struct {
    uintptr_t first, last, prefix_last;
    uint32_t id;
} oot_dirty_interval;

typedef struct {
    oot_dirty_interval *intervals, *build;
    uint16_t *watch_by_id;
    unsigned watch_capacity, watch_count;
    NSMutableIndexSet *retry;
    const uint64_t *ids;
    uint64_t dirty, owner, ranges, views, pool, sparse, dummy;
    int base, count, type;
    unsigned used, mutations;
    bool dense_aliases;
} oot_dirty_interval_index;

static oot_dirty_interval_index g_oot_dirty_intervals[sizeof g_legacy_pool_snapshots / sizeof *g_legacy_pool_snapshots];
static bool g_oot_dirty_interval_rejected;
static unsigned g_oot_dirty_table_retained[2], g_oot_dirty_table_aborted,
    g_oot_dirty_table_replaced;
static unsigned g_oot_dirty_retry_restored, g_oot_dirty_retry_rebuild;
static uint64_t g_oot_dirty_range_reused, g_oot_dirty_range_sorted;
static unsigned g_oot_dirty_index_misses[3];

static void oot_dirty_interval_table_edit(const legacy_pool_snapshot *slot,
        const uint64_t *previous, const uint64_t *next, uint32_t descriptor, bool refresh) {
    oot_dirty_interval_index *index = &g_oot_dirty_intervals[slot - g_legacy_pool_snapshots];
    if (!index->ids || (index->ids != previous && index->ids != next)) return;
    if (index->ids != next) {
        index->ids = next;
        ++g_oot_dirty_table_retained[refresh];
    }
    // This is the descriptor that actually changed in the immutable table
    // copy. The source watch remains valid for all other descriptor IDs.
    if (![index->retry containsIndex:descriptor]) {
        [index->retry addIndex:descriptor];
        ++index->mutations;
    }
}

static unsigned oot_dirty_intervals_mode(void) {
    static uint64_t checked = UINT64_MAX;
    static unsigned mode;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (frame != checked) {
        const char *setting = getenv("DM_NVN_OOT_DIRTY_INTERVALS");
        mode = setting && !strcmp(setting, "1") ? 1 : setting && !strcmp(setting, "2") ? 2 : 0;
        checked = frame;
    }
    return g_oot_dirty_interval_rejected ? 0 : mode;
}

static int oot_dirty_interval_compare(const void *left, const void *right) {
    const oot_dirty_interval *a = left, *b = right;
    return (a->first > b->first) - (a->first < b->first);
}

static void oot_dirty_interval_prefix(oot_dirty_interval *spans, unsigned count) {
    uintptr_t prefix_last = 0;
    for (unsigned i = 0; i < count; ++i) {
        prefix_last = MAX(prefix_last, spans[i].last);
        spans[i].prefix_last = prefix_last;
    }
}

// The interval order is by address, so keep a compact reverse index for
// candidates whose view became uncertain and was then proved current again.
static void oot_dirty_interval_index_watches(oot_dirty_interval_index *index, int base, unsigned count) {
    index->watch_count = 0;
    if (count > 65536) return;
    if (count > index->watch_capacity) {
        uint16_t *slots = realloc(index->watch_by_id, count * sizeof *slots);
        if (!slots) return;
        index->watch_by_id = slots;
        index->watch_capacity = count;
    }
    memset(index->watch_by_id, 0, count * sizeof *index->watch_by_id);
    for (unsigned i = 0; i < index->used; ++i)
        index->watch_by_id[index->intervals[i].id - (uint32_t)base] = (uint16_t)(i + 1);
    index->watch_count = count;
}

static const oot_dirty_interval *oot_dirty_interval_watch(const oot_dirty_interval_index *index, uint32_t descriptor) {
    const unsigned at = descriptor - (uint32_t)index->base;
    if (at >= index->watch_count || !index->watch_by_id[at]) return NULL;
    return &index->intervals[index->watch_by_id[at] - 1];
}

// The collector still validates every entry when an index expires. Reuse
// the old address order only for rows whose ID and page bounds match the
// freshly validated row, then merge in the rows that changed.
static void oot_dirty_interval_publish(oot_dirty_interval_index *index, int base,
        unsigned count, unsigned used) {
    uint64_t kept[OOT_DIRTY_INTERVAL_LIMIT / 64] = {0};
    oot_dirty_interval *next = index->build;
    unsigned changes = 0;
    for (unsigned i = 0; i < used; ++i) {
        const oot_dirty_interval row = next[i];
        const oot_dirty_interval *prior = oot_dirty_interval_watch(index, row.id);
        if (prior && prior->first == row.first && prior->last == row.last) {
            const unsigned slot = (unsigned)(prior - index->intervals);
            kept[slot / 64] |= UINT64_C(1) << (slot % 64);
        } else next[changes++] = row;
    }
    if (changes > 1) qsort(next, changes, sizeof *next, oot_dirty_interval_compare);
    g_oot_dirty_range_reused += used - changes;
    g_oot_dirty_range_sorted += changes;
    unsigned write = used;
    for (unsigned group = (index->used + 63) / 64; group > 0;) {
        uint64_t bits = kept[--group];
        while (bits) {
            const unsigned bit = 63u - (unsigned)__builtin_clzll(bits);
            bits &= ~(UINT64_C(1) << bit);
            const oot_dirty_interval prior = index->intervals[group * 64 + bit];
            while (changes && next[changes - 1].first > prior.first)
                next[--write] = next[--changes];
            next[--write] = prior;
        }
    }
    oot_dirty_interval_prefix(next, used);
    index->build = index->intervals;
    index->intervals = next;
    index->used = used;
    oot_dirty_interval_index_watches(index, base, count);
}

static unsigned oot_dirty_interval_first(const oot_dirty_interval *spans, unsigned count, uintptr_t address) {
    unsigned first = 0;
    while (first < count) {
        const unsigned mid = first + (count - first) / 2;
        if (spans[mid].prefix_last < address) first = mid + 1;
        else count = mid;
    }
    return first;
}

extern unsigned nvn_dirty_collect_ranges(uint64_t prior, uint64_t next,
                                          uintptr_t (*bounds)[2], unsigned capacity);

static void oot_dirty_interval_intersect(const oot_dirty_interval_index *index,
        uintptr_t first, uintptr_t last, NSMutableIndexSet *matching) {
    const unsigned from = oot_dirty_interval_first(index->intervals, index->used, first);
    for (unsigned i = from; i < index->used && index->intervals[i].first <= last; ++i)
        if (index->intervals[i].last >= first) [matching addIndex:index->intervals[i].id];
}

static bool oot_dirty_changed_ranges(const oot_dirty_interval_index *index, uint64_t cpu, uint64_t metal,
                                    uintptr_t mask, NSMutableIndexSet *invalidated) {
    enum { MAX_RANGES = 32 };
    uintptr_t cpu_bounds[MAX_RANGES][2];
    const unsigned n = nvn_dirty_collect_ranges(index->ranges, cpu, cpu_bounds, MAX_RANGES);
    if (n == UINT32_MAX) return false;
    for (unsigned i = 0; i < n; ++i)
        oot_dirty_interval_intersect(index, cpu_bounds[i][0], cpu_bounds[i][1] - 1, invalidated);
    if (index->pool == metal) return true;

    oot_pool_delta_range pools[OOT_POOL_DELTA_CAPACITY];
    size_t count;
    if (metal < index->pool || metal - index->pool > MAX_RANGES || pthread_mutex_trylock(&g_mu)) return false;
    const bool complete = oot_pool_delta_read(&g_oot_texture_pool_journal, index->pool, metal, pools, &count);
    pthread_mutex_unlock(&g_mu);
    if (!complete) return false;
    for (size_t i = 0; i < count; ++i)
        oot_dirty_interval_intersect(index, pools[i].lo & ~mask, (pools[i].hi - 1) & ~mask, invalidated);
    return true;
}

static bool oot_dirty_interval_ids(oot_dirty_interval_index *index, const uintptr_t *pages,
        unsigned changed_count, uint64_t owner, uint64_t ranges, uint64_t pool, uintptr_t page_size,
        NSIndexSet *affected, NSMutableIndexSet **matches) {
    const uint64_t views = g_oot_dirty_view_revision;
    if (views < index->views || views - index->views >= OOT_DIRTY_VIEW_JOURNAL) {
        ++g_oot_dirty_index_misses[0];
        return false;
    }
    for (uint64_t at = index->views; at < views;) {
        ++at;
        const typeof(g_oot_dirty_view_events[0]) event = g_oot_dirty_view_events[at % OOT_DIRTY_VIEW_JOURNAL];
        if (event.revision != at) {
            ++g_oot_dirty_index_misses[0];
            return false;
        }
        if (event.id && event.id >= (uint32_t)index->base &&
            event.id - (uint32_t)index->base < (uint32_t)index->count &&
            ![index->retry containsIndex:event.id]) {
            [index->retry addIndex:event.id];
            ++index->mutations;
        }
    }
    // The view validity predicate uses owner buckets. A short ownership
    // delta normally visits the exact serial, but a collision also makes a
    // watched view fail that predicate. Carry every changed bucket here.
    NSMutableIndexSet *invalidated = [affected mutableCopy];
    if (!oot_dirty_changed_ranges(index, ranges, pool, page_size - 1, invalidated)) {
        ++g_oot_dirty_index_misses[1];
        return false;
    }
    if (index->owner != owner &&
        legacy_collect_owner_ids(index->owner, owner, index->base, index->count,
                                 invalidated, true) != LEGACY_DELTA_OK) {
        ++g_oot_dirty_index_misses[2];
        return false;
    }
    [invalidated enumerateIndexesUsingBlock:^(NSUInteger id_, BOOL *stop) {
        (void)stop;
        if (![index->retry containsIndex:id_]) {
            [index->retry addIndex:id_];
            ++index->mutations;
        }
    }];
    index->views = views;

    NSMutableIndexSet *work = [index->retry mutableCopy];
    for (unsigned i = 0; i < changed_count; ++i) {
        if (i && pages[i - 1] == pages[i]) continue;
        oot_dirty_interval_intersect(index, pages[i], pages[i], work);
    }
    *matches = work;
    return true;
}

static bool legacy_collect_dirty_ids(const legacy_pool_snapshot *slot, uint64_t prior_dirty, uint64_t dirty, uint64_t ser, int dtt,
        int base, int count, const uint64_t *ids, uint64_t dummy,
        bool dense_aliases, NSMutableIndexSet *affected) {
    // New registrations and ownership changes are covered by the journals.
    // For guest writes, revisit only unresolved and CPU-uploaded textures.
    // The view's upload stamp names the actual source bytes it already read.
    if (base > (1 << 20) || count > (1 << 20) - base) return false;
    const bool check_span = !dirtycheck() &&
        !atomic_load_explicit(&g_up_lost_n, memory_order_relaxed);
    const uintptr_t *changed_pages = NULL;
    unsigned changed_count = 0;
    static uintptr_t page_size;
    static uint64_t last_report, inspected, known, skipped;
    if (check_span && oot_dirty_page_index_on()) {
        const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
        if (frame >= last_report + 240 && inspected) {
            MLOG("Ocarina dirty page index: frame=%llu histories=%llu/%llu certified=%llu",
                 (unsigned long long)frame, (unsigned long long)known,
                 (unsigned long long)inspected, (unsigned long long)skipped);
            last_report = frame;
            inspected = known = skipped = 0;
        }
        ++inspected;
        if (!page_size) page_size = (uintptr_t)getpagesize();
        typeof(g_oot_dirty_pages[0]) *snapshot = NULL;
        for (unsigned i = 0; i < sizeof g_oot_dirty_pages / sizeof *g_oot_dirty_pages; ++i)
            if (g_oot_dirty_pages[i].prior == prior_dirty && g_oot_dirty_pages[i].next == dirty)
                snapshot = &g_oot_dirty_pages[i];
        if (!snapshot) {
            snapshot = &g_oot_dirty_pages[g_oot_dirty_next++ % (sizeof g_oot_dirty_pages / sizeof *g_oot_dirty_pages)];
            snapshot->count = nvn_dirty_collect_pages(prior_dirty, dirty, snapshot->page, OOT_DIRTY_PAGES);
            snapshot->prior = prior_dirty;
            snapshot->next = dirty;
            if (snapshot->count != UINT32_MAX)
                qsort(snapshot->page, snapshot->count, sizeof snapshot->page[0], oot_dirty_page_compare);
        }
        if (snapshot->count != UINT32_MAX) {
            ++known;
            changed_pages = snapshot->page;
            changed_count = snapshot->count;
        }
    }
    static uint64_t calls, built, reusable, hits, overlaps, audit_failures, report_frame;
    static bool rejected;
    const unsigned interval_mode = changed_pages ? oot_dirty_intervals_mode() : 0;
    oot_dirty_interval_index *intervals = &g_oot_dirty_intervals[slot - g_legacy_pool_snapshots];
    const uint64_t interval_ranges = interval_mode ? nvn_dirty_range_revision() : 1;
    const uint64_t interval_pool = interval_mode ? legacy_texture_pool_epoch() : 0;
    const uint64_t interval_sparse = interval_mode ? nvn_sparse_gen() : 0;
    NSMutableIndexSet *matches = nil;
    const bool can_index = interval_mode && !(interval_ranges & 1) && count > 0 &&
        legacy_texture_generation() == ser;
    const bool same_table = intervals->ids == ids && intervals->base == base && intervals->count == count &&
        intervals->type == dtt && intervals->dummy == dummy && intervals->dense_aliases == dense_aliases;
    // A dense refresh can advance the table's generation without running
    // the dirty collector. Query the proof's own earlier horizon as well.
    const uintptr_t *indexed_pages = changed_pages;
    unsigned indexed_count = changed_count;
    uintptr_t older_pages[OOT_DIRTY_PAGES];
    if (can_index && same_table && intervals->dirty < prior_dirty &&
        intervals->sparse == interval_sparse) {
        indexed_count = nvn_dirty_collect_pages(intervals->dirty, dirty, older_pages, OOT_DIRTY_PAGES);
        if (indexed_count != UINT32_MAX) {
            qsort(older_pages, indexed_count, sizeof older_pages[0], oot_dirty_page_compare);
            indexed_pages = older_pages;
        }
    }
    const bool same_history = intervals->dirty <= dirty && intervals->sparse == interval_sparse &&
        indexed_count != UINT32_MAX;
    const bool have_index = can_index && same_table && same_history &&
        oot_dirty_interval_ids(intervals, indexed_pages, indexed_count, ser, interval_ranges,
                               interval_pool, page_size, affected, &matches);
    const bool use_intervals = have_index && interval_mode == 2;
    bool build_intervals = can_index && !have_index;
    unsigned built_intervals = 0;
    if (build_intervals) {
        intervals->ids = NULL;
        if (!intervals->build)
            intervals->build = malloc(OOT_DIRTY_INTERVAL_LIMIT * sizeof *intervals->build);
        build_intervals = intervals->build != NULL;
        intervals->mutations = 0;
        intervals->retry = [NSMutableIndexSet indexSet];
    }
    static uint64_t interval_calls, interval_hits, interval_builds, interval_tests, interval_candidates, interval_report;
    static unsigned interval_misses[4];
    if (interval_mode) {
        ++interval_calls;
        interval_hits += have_index;
        interval_candidates += matches.count;
        if (!have_index) ++interval_misses[!can_index ? 0 : !same_table ? 1 : !same_history ? 2 : 3];
        const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
        if (frame >= interval_report + 240) {
            MLOG("Ocarina dirty descriptor intervals: frame=%llu hits=%llu/%llu builds=%llu walked=%llu candidates=%llu misses=%u/%u/%u/%u table=%u/%u/%u/%u retry-restored=%u retry-rebuild=%u history=%u/%u/%u sorted=%llu reused=%llu",
                 (unsigned long long)frame, (unsigned long long)interval_hits, (unsigned long long)interval_calls,
                 (unsigned long long)interval_builds, (unsigned long long)interval_tests,
                 (unsigned long long)interval_candidates, interval_misses[0], interval_misses[1],
                 interval_misses[2], interval_misses[3], g_oot_dirty_table_retained[0],
                 g_oot_dirty_table_retained[1], g_oot_dirty_table_aborted, g_oot_dirty_table_replaced,
                 g_oot_dirty_retry_restored, g_oot_dirty_retry_rebuild,
                 g_oot_dirty_index_misses[0], g_oot_dirty_index_misses[1], g_oot_dirty_index_misses[2],
                 (unsigned long long)g_oot_dirty_range_sorted, (unsigned long long)g_oot_dirty_range_reused);
            g_oot_dirty_range_sorted = g_oot_dirty_range_reused = 0;
            memset(g_oot_dirty_index_misses, 0, sizeof g_oot_dirty_index_misses);
            g_oot_dirty_retry_restored = g_oot_dirty_retry_rebuild = 0;
            interval_report = frame;
            interval_calls = interval_hits = interval_builds = interval_tests = interval_candidates = 0;
            memset(interval_misses, 0, sizeof interval_misses);
            memset(g_oot_dirty_table_retained, 0, sizeof g_oot_dirty_table_retained);
            g_oot_dirty_table_aborted = g_oot_dirty_table_replaced = 0;
        }
    }
    const unsigned mode = !interval_mode && changed_pages && !rejected ? oot_dirty_coverage_mode() : 0;
    oot_dirty_coverage *proof = mode ? &g_oot_dirty_coverage[slot - g_legacy_pool_snapshots] : NULL;
    const uint64_t range_revision = mode ? nvn_dirty_range_revision() : 1;
    const uint64_t registry = mode ? legacy_descriptor_generation(false) : 0;
    const uint64_t pool = mode ? legacy_texture_pool_epoch() : 0;
    const uint64_t sparse = mode ? nvn_sparse_gen() : 0;
    const uint64_t views = g_oot_dirty_view_revision;
    const bool can_reuse = proof && !(range_revision & 1) && proof->ids == ids &&
        proof->dirty == prior_dirty && proof->owner == ser && proof->registry == registry &&
        proof->ranges == range_revision && proof->views == views && proof->pool == pool &&
        proof->sparse == sparse && proof->count == count && proof->base == base &&
        proof->type == dtt && proof->dummy == dummy && proof->dense_aliases == dense_aliases;
    const bool compatible = can_reuse && !oot_dirty_coverage_touched(proof, changed_pages, changed_count);
    const bool use_subset = compatible && mode == 2;
    const bool audit = compatible && mode == 1;
    const bool rebuild = proof && !compatible && !(range_revision & 1);
    oot_dirty_coverage next_proof;
    if (rebuild) memset(&next_proof, 0, sizeof next_proof);
    if (mode) {
        ++calls;
        reusable += can_reuse;
        overlaps += can_reuse && !compatible;
        const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
        if (frame >= report_frame + 240) {
            MLOG("Ocarina dirty table coverage: frame=%llu calls=%llu built=%llu reusable=%llu hits=%llu overlaps=%llu mismatches=%llu",
                 (unsigned long long)frame, (unsigned long long)calls, (unsigned long long)built,
                 (unsigned long long)reusable, (unsigned long long)hits, (unsigned long long)overlaps,
                 (unsigned long long)audit_failures);
            report_frame = frame;
            calls = built = reusable = hits = overlaps = audit_failures = 0;
        }
    }
    oot_requested_ids dirty_ids = oot_requested_ids_begin(g_dirty_candidate_texture_ids,
        (uint32_t)base, (uint32_t)(base + count));
    unsigned exception = 0;
    uint32_t index;
    NSUInteger match = matches.firstIndex;
    uint32_t missed_index = 0;
    unsigned missed_flags = 0;
    uint64_t missed_view_dirty = 0, missed_stamp = 0, missed_owner = 0;
    while (use_intervals ? (match != NSNotFound && (index = (uint32_t)match, true)) :
           use_subset ? (exception < proof->exceptions && (index = proof->retry[exception++], true))
                      : oot_requested_ids_next(&dirty_ids, &index)) {
        if (use_intervals) match = [matches indexGreaterThanIndex:match];
        if (!index) continue;
        treg_t *entry = &g_treg[index];
        if (!entry->ok || (use_intervals &&
            !(g_dirty_candidate_texture_ids[index >> 5] & (UINT32_C(1) << (index & 31)))))
            continue;
        if (interval_mode) ++interval_tests;
        uint64_t rid = entry->view_type == (MTLTextureType)dtt ? entry->view_rid : 0;
        if (rid && dense_aliases && entry->dense_alias_rid) rid = entry->dense_alias_rid;
        const bool current = entry->view && ids[index - (uint32_t)base] == (rid ? rid : dummy) &&
            legacy_view_owner_current(entry, ser);
        const bool fresh = current && entry->view_dirty == dirty;
        const bool checked_upload = current && check_span && entry->view_upload_span && !entry->view_sparse;
        const bool proof_room = rebuild && next_proof.exceptions <= OOT_DIRTY_COVER_EXCEPTIONS;
        const oot_dirty_interval *watch = have_index && intervals->mutations &&
            [intervals->retry containsIndex:index] ? oot_dirty_interval_watch(intervals, index) : NULL;
        if (fresh && !proof_room && !build_intervals && !watch) continue;
        const bool clean_pages = checked_upload && changed_pages && entry->view_dirty >= prior_dirty &&
            oot_dirty_page_disjoint(changed_pages, changed_count, (uintptr_t)entry->t.mem,
                                    entry->t.L.size, page_size) &&
            nvn_dirty_span_contains(entry->view_upload_span, entry->t.mem, entry->t.L.size);
        if (clean_pages) ++skipped;
        const bool clean_upload = checked_upload && (clean_pages || !nvn_dirty_since_span(
            entry->view_upload_span, entry->t.mem, entry->t.L.size, entry->view_upload_stamp));
        if (build_intervals || watch) {
            const uintptr_t address = (uintptr_t)entry->t.mem;
            const size_t length = entry->t.L.size;
            // The same proof is required when returning a retry to its
            // original watch as when recording that watch for the first time.
            const bool covered = checked_upload && length && length <= UINTPTR_MAX - address &&
                nvn_dirty_span_contains(entry->view_upload_span, entry->t.mem, length);
            const bool clean_base = covered && clean_upload &&
                (!clean_pages || !nvn_dirty_since_span(entry->view_upload_span, entry->t.mem,
                                                       length, entry->view_upload_stamp));
            const uintptr_t mask = page_size - 1;
            if (watch && clean_base && watch->first == (address & ~mask) &&
                watch->last == ((address + length - 1) & ~mask)) {
                [intervals->retry removeIndex:index];
                --intervals->mutations;
                ++g_oot_dirty_retry_restored;
            }
            if (build_intervals) {
                if (!clean_base) [intervals->retry addIndex:index];
                else if (built_intervals == OOT_DIRTY_INTERVAL_LIMIT) build_intervals = false;
                else intervals->build[built_intervals++] =
                    (oot_dirty_interval){address & ~mask, (address + length - 1) & ~mask, 0, index};
            }
        }
        if (proof_room) {
            const uintptr_t address = (uintptr_t)entry->t.mem;
            const size_t length = entry->t.L.size;
            const bool stable_source = clean_upload &&
                nvn_dirty_span_contains(entry->view_upload_span, entry->t.mem, length) &&
                (!clean_pages || !nvn_dirty_since_span(entry->view_upload_span, entry->t.mem,
                                                       length, entry->view_upload_stamp));
            if (stable_source && length && length - 1 <= UINTPTR_MAX - address) {
                oot_dirty_watch_span(&next_proof, address, length, page_size);
            } else {
                if (next_proof.exceptions < OOT_DIRTY_COVER_EXCEPTIONS)
                    next_proof.retry[next_proof.exceptions] = index;
                ++next_proof.exceptions;
            }
        }
        if (fresh || clean_upload) {
            // A later write still invalidates this observed generation.
            if (entry->view_dirty < dirty) entry->view_dirty = dirty;
            continue;
        }
        if (audit && ![affected containsIndex:index]) {
            while (exception < proof->exceptions && proof->retry[exception] < index) ++exception;
            if (exception == proof->exceptions || proof->retry[exception] != index) {
                ++audit_failures;
                if (!rejected) MLOG("[RED] Ocarina dirty table coverage rejected at descriptor %u", index);
                rejected = true;
            }
        }
        if (have_index) {
            if (interval_mode == 1 && !missed_index && ![matches containsIndex:index]) {
                missed_index = index;
                missed_flags = (current << 0) | (fresh << 1) | (checked_upload << 2) |
                    (clean_pages << 3) | (!!entry->view << 4) | (!!entry->view_sparse << 5) |
                    ((ids[index - (uint32_t)base] == (rid ? rid : dummy)) << 6) |
                    (legacy_view_owner_current(entry, ser) << 7);
                missed_view_dirty = entry->view_dirty;
                missed_stamp = entry->view_upload_stamp;
                missed_owner = entry->view_ser;
            }
            if (![intervals->retry containsIndex:index]) {
                [intervals->retry addIndex:index];
                ++intervals->mutations;
            }
        }
        [affected addIndex:index];
    }
    if (have_index) {
        const bool stable = interval_ranges == nvn_dirty_range_revision() && interval_sparse == nvn_sparse_gen() &&
            interval_pool == legacy_texture_pool_epoch() && legacy_texture_generation() == ser;
        if (stable && missed_index) {
            g_oot_dirty_interval_rejected = true;
            MLOG("[RED] Ocarina dirty descriptor interval proof missed descriptor %u: flags=%#x dirty=%llu/%llu view=%llu upload=%llu owner=%llu/%llu view_owner=%llu pages=%u",
                 missed_index, missed_flags, (unsigned long long)prior_dirty, (unsigned long long)dirty,
                 (unsigned long long)missed_view_dirty, (unsigned long long)missed_stamp,
                 (unsigned long long)intervals->owner, (unsigned long long)ser,
                 (unsigned long long)missed_owner, changed_count);
        }
        if (!stable || g_oot_dirty_interval_rejected) {
            intervals->ids = NULL;
            if (use_intervals)
                return legacy_collect_dirty_ids(slot, prior_dirty, dirty, ser, dtt,
                                                base, count, ids, dummy, dense_aliases, affected);
        } else if (intervals->mutations > OOT_DIRTY_INTERVAL_MUTATIONS) {
            // This call already checked the complete candidate set. Rebuild
            // next time only if actual unresolved mutations remain excessive.
            intervals->ids = NULL;
            ++g_oot_dirty_retry_rebuild;
        } else {
            intervals->dirty = dirty;
            intervals->owner = ser;
            intervals->ranges = interval_ranges;
            intervals->pool = interval_pool;
        }
    } else if (build_intervals && built_intervals && interval_ranges == nvn_dirty_range_revision() &&
               interval_sparse == nvn_sparse_gen() && interval_pool == legacy_texture_pool_epoch() &&
               legacy_texture_generation() == ser) {
        oot_dirty_interval_publish(intervals, base, (unsigned)count, built_intervals);
        intervals->ids = ids;
        intervals->dirty = dirty;
        intervals->owner = ser;
        intervals->ranges = interval_ranges;
        intervals->views = g_oot_dirty_view_revision;
        intervals->pool = interval_pool;
        intervals->sparse = interval_sparse;
        intervals->dummy = dummy;
        intervals->base = base;
        intervals->count = count;
        intervals->type = dtt;
        intervals->dense_aliases = dense_aliases;
        ++interval_builds;
    }
    if (compatible && !rejected) {
        if (range_revision != nvn_dirty_range_revision()) {
            proof->ids = NULL;
            if (use_subset)
                return legacy_collect_dirty_ids(slot, prior_dirty, dirty, ser, dtt, base, count,
                                                ids, dummy, dense_aliases, affected);
        } else {
            ++hits;
            proof->dirty = dirty;
        }
    } else if (rebuild && next_proof.exceptions <= OOT_DIRTY_COVER_EXCEPTIONS &&
               range_revision == nvn_dirty_range_revision()) {
        next_proof.ids = ids;
        next_proof.dirty = dirty;
        next_proof.owner = ser;
        next_proof.registry = registry;
        next_proof.views = views;
        next_proof.ranges = range_revision;
        next_proof.pool = pool;
        next_proof.sparse = sparse;
        next_proof.dummy = dummy;
        next_proof.base = base;
        next_proof.count = count;
        next_proof.type = dtt;
        next_proof.dense_aliases = dense_aliases;
        ++built;
        *proof = next_proof;
    }
    return true;
}

static bool oot_retry_texture_delta(void) {
    static uint64_t latched_frame = UINT64_MAX;
    static bool enabled;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (latched_frame != frame) {
        latched_frame = frame;
        const char *option = getenv("DM_NVN_OOT_RETRY_TEXTURE_DELTA");
        enabled = option && !strcmp(option, "1");
    }
    return enabled;
}

// Count only successful full scans, and time the scan itself separately
// from the failed attempt to patch the table.
static void legacy_profile_dense_fallback(legacy_delta_result reason, uint64_t start) {
    static struct {
        uint64_t scans, ns;
    } totals[LEGACY_DELTA_RESULT_COUNT];
    static uint64_t last_report;
    if (!start) return;
    totals[reason].scans++;
    totals[reason].ns += clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (frame <= last_report || frame - last_report < 300) return;
    last_report = frame;
    static const char *const names[] = {
        "", "snapshot/layout", "registration", "owner-global", "owner-history", "owner-retry-limit",
        "sparse/mapping", "guest-write", "allocation",
    };
    for (unsigned i = 1; i < LEGACY_DELTA_RESULT_COUNT; ++i) {
        if (!totals[i].scans) continue;
        MLOG("Ocarina full texture refresh through frame %llu: %s %llu scans %.1f ms",
             (unsigned long long)frame, names[i], (unsigned long long)totals[i].scans,
             totals[i].ns / 1e6);
    }
    memset(totals, 0, sizeof totals);
}

static legacy_delta_result legacy_try_texture_patch(legacy_pool_snapshot *slot, uint64_t reg, uint64_t ser,
        uint64_t dirty, uint64_t sparse, uint64_t pool_epoch, int dtt, int base, int count,
        bool dense_aliases) {
    if (!slot || !slot->page_map || slot->dense_aliases != dense_aliases ||
        slot->buffer.length != DMSH_POOL_HEAD + sizeof(uint64_t) * ((size_t)count + 2))
        return LEGACY_DELTA_NO_SNAPSHOT;
    if (slot->sparse != sparse) return LEGACY_DELTA_MAPPING;
    if (reg < slot->reg || reg - slot->reg >= LEGACY_TEXTURE_JOURNAL) return LEGACY_DELTA_REGISTRY;
    if (slot->dirty != dirty && !oot_cached_upload_span_enabled()) return LEGACY_DELTA_DIRTY;
    uint8_t *old = slot->buffer.contents;
    if (!old || *(const uint32_t *)old != (uint32_t)count) return LEGACY_DELTA_NO_SNAPSHOT;
    NSMutableIndexSet *affected = [NSMutableIndexSet indexSet];
    for (uint64_t revision = slot->reg + 1; revision <= reg; revision++) {
        const typeof(g_legacy_texture_journal[0]) item = g_legacy_texture_journal[revision % LEGACY_TEXTURE_JOURNAL];
        if (item.revision != revision) return LEGACY_DELTA_REGISTRY;
        if (item.index > 0 && item.index >= base && item.index - base < count)
            [affected addIndex:(NSUInteger)item.index];
    }
    const legacy_delta_result owner_result = legacy_collect_owner_ids(slot->ser, ser, base, count, affected, false);
    if (owner_result != LEGACY_DELTA_OK) return owner_result;
    if (!legacy_collect_pool_ids(slot, pool_epoch, affected)) return LEGACY_DELTA_MAPPING;
    const bool patched_ownership = slot->ser != ser;
    const uint64_t *prior = (const uint64_t *)(old + DMSH_POOL_HEAD);
    uint64_t dummy = prior[count];
    if (slot->dirty != dirty &&
        !legacy_collect_dirty_ids(slot, slot->dirty, dirty, ser, dtt, base, count, prior, dummy, dense_aliases, affected))
        return LEGACY_DELTA_DIRTY;
    OotPageEdits *edits = nil;
    id<MTLBuffer> patched = nil;
    bool recycled = false;
    uint64_t *target = NULL;
    NSMutableArray<id<MTLTexture>> *lookup = [NSMutableArray arrayWithCapacity:1];
    NSMutableIndexSet *storage_pending = nil;
    legacy_delta_result failure = LEGACY_DELTA_ALLOCATION;
    enum { owner_retries = 7, owner_retry_lookups = 96 };
    NSUInteger extra_owner_lookups = 0;
    // Resolving a changed registration can itself create a texture and
    // publish another owner revision. Follow the journal to a fixed point
    // when those changes affect a small number of descriptors. Unknown
    // revisions and larger changes still use the complete scan.
    for (unsigned round = 0; ; ++round) {
        for (NSUInteger entry = affected.firstIndex; entry != NSNotFound; entry = [affected indexGreaterThanIndex:entry]) {
            int index = (int)entry;
            bool pending = false;
            [lookup removeAllObjects];
            uint64_t rid = legacy_pool_texture_mode(index, dtt, dirty, false, dense_aliases, &pending, lookup);
            if (slot->storage_pending) {
                const treg_t *registration = &g_treg[index];
                const bool unresolved = registration->ok && !registration->view;
                if ([(storage_pending ?: slot->storage_pending) containsIndex:entry] != unresolved) {
                    if (!storage_pending) storage_pending = [slot->storage_pending mutableCopy];
                    if (unresolved) [storage_pending addIndex:entry];
                    else [storage_pending removeIndex:entry];
                }
            }
            if ((!patched ? prior : target)[index-base] == (rid ? rid : dummy)) continue;
            if (!patched) {
                patched = oot_acquire_descriptor_buffer(slot->buffer.length);
                recycled = patched != nil;
                if (!patched)
                    patched = [g_dev newBufferWithLength:slot->buffer.length options:MTLResourceStorageModeShared];
                if (!patched.contents) {
                    failure = LEGACY_DELTA_ALLOCATION;
                    goto reject;
                }
                memcpy(patched.contents, old, slot->buffer.length);
                target = (uint64_t *)((uint8_t *)patched.contents + DMSH_POOL_HEAD);
                edits = [NSMutableDictionary dictionary];
            }
            target[index-base] = rid ? rid : dummy;
            oot_dirty_interval_table_edit(slot, prior, target, (uint32_t)index, false);
            oot_page_edit(slot->page_map, edits, index, rid ? lookup.lastObject : nil);
        }
        if (legacy_descriptor_generation(false) != reg) {
            failure = LEGACY_DELTA_REGISTRY;
            goto reject;
        }
        if (nvn_sparse_gen() != sparse || legacy_texture_pool_epoch() != pool_epoch) {
            failure = LEGACY_DELTA_MAPPING;
            goto reject;
        }
        const uint64_t next_dirty = nvn_dirty_now();
        const uint64_t next_owner = legacy_texture_generation();
        if (next_dirty == dirty && next_owner == ser) break;

        [affected removeAllIndexes];
        if (next_dirty != dirty) {
            failure = LEGACY_DELTA_DIRTY;
            if (round >= 2 || !oot_cached_upload_span_enabled() || !oot_retry_texture_delta() ||
                !legacy_collect_dirty_ids(slot, dirty, next_dirty, next_owner, dtt, base, count,
                                          patched ? target : prior, dummy, dense_aliases, affected))
                goto reject;
        }
        if (next_owner != ser) {
            if (round >= owner_retries || !oot_patch_owner_rounds_enabled()) {
                failure = LEGACY_DELTA_OWNER_ROUNDS;
                goto reject;
            }
            failure = legacy_collect_owner_ids(ser, next_owner, base, count, affected, false);
            if (failure != LEGACY_DELTA_OK) goto reject;
            if (round >= 2) {
                if (affected.count > owner_retry_lookups - extra_owner_lookups) {
                    failure = LEGACY_DELTA_OWNER_ROUNDS;
                    goto reject;
                }
                extra_owner_lookups += affected.count;
            }
        }
        dirty = next_dirty;
        ser = next_owner;
    }
    if (patched) {
        g_oot_dirty_coverage[slot - g_legacy_pool_snapshots].ids = NULL;
        id<MTLTexture> dummy_texture = slot->textures.firstObject;
        uint64_t gpu = legacy_buffer_gpu(patched);
        if (!gpu || !dummy_texture) {
            failure = LEGACY_DELTA_ALLOCATION;
            goto reject;
        }
        if (!recycled) res_add(patched);
        oot_retire_descriptor_buffer(slot->buffer, false);
        slot->buffer = patched;
        slot->gpu = gpu;
        oot_set_pages(slot, edits);
    }
    slot->reg = reg;
    slot->ser = ser;
    slot->dirty = dirty;
    slot->pool_epoch = pool_epoch;
    if (storage_pending) slot->storage_pending = storage_pending;
    if (extra_owner_lookups) {
        static unsigned extended;
        if (++extended <= 12 || extended % 240 == 0)
            MLOG("Ocarina descriptor owner journal converged after %lu additional lookups (%u snapshots)",
                 (unsigned long)extra_owner_lookups, extended);
    }
    static unsigned reported[2];
    if (reported[patched_ownership]++ < 24)
        MLOG("Ocarina %s dense GPU texture descriptor table (%d IDs; %lu affected, owner changes %d)",
             patched ? "patched" : "reused", count, (unsigned long)affected.count, patched_ownership);
    return LEGACY_DELTA_OK;

reject:
    // The committed table is unchanged. Only a proof pointing to the
    // discarded work buffer must be dropped.
    if (target && g_oot_dirty_intervals[slot - g_legacy_pool_snapshots].ids == target) {
        g_oot_dirty_intervals[slot - g_legacy_pool_snapshots].ids = NULL;
        ++g_oot_dirty_table_aborted;
    }
    if (recycled) oot_retire_descriptor_buffer(patched, true);
    return failure;
}

static const legacy_pool_snapshot *legacy_pool_table(bool sampler, int dtt, int dpf, int base, bool feedback) {
    uint64_t started = oot_compat_begin();
    const bool incremental = !sampler && !feedback && oot_descriptor_generations() && oot_incremental_texture_tables();
    const bool dense_aliases = incremental && oot_dense_aliases_on();
    uint64_t reg = legacy_descriptor_generation(sampler), ser = legacy_texture_generation();
    const bool pool_journal = !sampler && oot_texture_pool_journal_on();
    const uint64_t pool_epoch = pool_journal ? legacy_texture_pool_epoch() : 0;
    uint64_t dirty = nvn_dirty_now(), sparse = nvn_sparse_gen();
    int upper = sampler ? g_nsreg : g_ntreg;
    if (!sampler && g_tpool_n > 0) upper = MIN(upper, g_tpool_n);
    if (base < 0) MDIE("Invalid NVN descriptor pool base %d", base);
    int n = base < upper ? upper - base : 0;
    size_t table_bytes = DMSH_POOL_HEAD + sizeof(uint64_t) * ((size_t)n + 2);
    uint64_t frame = feedback ? legacy_pool_feedback_scan(upper) : 0;
    legacy_pool_snapshot *slot = NULL, *empty = NULL;
    for (size_t i = 0; i < sizeof g_legacy_pool_snapshots / sizeof *g_legacy_pool_snapshots; i++) {
        legacy_pool_snapshot *p = &g_legacy_pool_snapshots[i];
        if (!p->buffer) { if (!empty) empty = p; continue; }
        if (p->is_sampler == sampler && p->base == base && p->dtt == dtt && p->dpf == dpf && !!p->feedback == feedback) { slot = p; break; }
    }
    if (slot && slot->dense_aliases == dense_aliases && slot->buffer.length == table_bytes &&
        slot->reg == reg && (sampler ||
        (slot->ser == ser && slot->dirty == dirty && slot->sparse == sparse && slot->pool_epoch == pool_epoch))
        && (!feedback || (slot->feedback_generation == g_legacy_feedback_generation && (!slot->pending || slot->frame == frame)))) {
        oot_compat_end(OOT_TABLE, started);
        return slot;
    }
    if (started) {
        g_oot_compat_profile.table_misses++;
        static _Atomic unsigned long long sample;
        unsigned long long n_miss = atomic_fetch_add_explicit(&sample, 1, memory_order_relaxed);
        // Take a small stratified sample in the CPU-diagnostic mode.
        // The decision and the texture work take the same path regardless.
        if (n_miss < 24 || n_miss % 512 == 0) {
            unsigned invalid = !slot ? 0u :
                ((slot->reg != reg) << 0) |
                ((!sampler && slot->ser != ser) << 1) |
                ((!sampler && slot->dirty != dirty) << 2) |
                ((!sampler && slot->sparse != sparse) << 3) |
                ((feedback && (slot->feedback_generation != g_legacy_feedback_generation ||
                               (slot->pending && slot->frame != frame))) << 4) |
                ((slot->pool_epoch != pool_epoch) << 5);
            MLOG("Ocarina texture table invalidation: frame %llu reason %#x (%s%s, type %d)",
                 (unsigned long long)atomic_load(&g_cur_frame), invalid,
                 sampler ? "sampler" : "texture", feedback ? " with shader demand" : "", dtt);
        }
    }

    if (incremental) {
        const legacy_delta_result result = legacy_try_texture_patch(
            slot, reg, ser, dirty, sparse, pool_epoch, dtt, base, n, dense_aliases);
        if (result == LEGACY_DELTA_OK) {
            oot_compat_end(OOT_TABLE, started);
            return slot;
        }
        const uint64_t fallback_started = started ? clock_gettime_nsec_np(CLOCK_UPTIME_RAW) : 0;
        if (legacy_refresh_dense_table(slot, reg, ser, dirty, sparse, pool_epoch, dtt, base, n, dense_aliases)) {
            g_oot_dirty_coverage[slot - g_legacy_pool_snapshots].ids = NULL;
            legacy_profile_dense_fallback(result, fallback_started);
            oot_compat_end(OOT_TABLE, started);
            return slot;
        }
    }

    // Reuse a requested table only after matching its cache key. An eviction
    // candidate can have a different base, texture type, or feedback layout.
    static int reuse_option = -1;
    if (reuse_option < 0) {
        const char *value = getenv("DM_NVN_OOT_REUSE_REQUEST_TABLE");
        reuse_option = value && !strcmp(value, "1");
    }
    if (reuse_option && feedback && !sampler && slot && legacy_pool_requested_only() &&
        slot->feedback_generation == g_legacy_feedback_generation && slot->buffer.length == table_bytes) {
        const uint64_t *old = (const uint64_t *)((const uint8_t *)slot->buffer.contents + DMSH_POOL_HEAD);
        const uint64_t dummy = old[n];
        oot_requested_ids wanted = oot_requested_ids_begin(g_legacy_pool_seen,
            (uint32_t)base, (uint32_t)MIN(upper, (1u << 20)));
        bool keep = true, pending = false;
        uint32_t index;
        while (oot_requested_ids_next(&wanted, &index)) {
            uint64_t now = legacy_pool_texture((int)index, dtt, dirty, true, &pending, nil);
            if (old[index - (uint32_t)base] != (now ? now : dummy)) { keep = false; break; }
        }
        if (keep) {
            slot->reg = reg;
            slot->ser = ser;
            slot->dirty = dirty;
            slot->sparse = sparse;
            slot->pool_epoch = pool_epoch;
            slot->frame = frame;
            slot->pending = pending;
            oot_compat_end(OOT_TABLE, started);
            return slot;
        }
    }

    if (!slot) slot = empty ? empty : &g_legacy_pool_snapshots[g_legacy_pool_next++ % 16];
    g_oot_dirty_coverage[slot - g_legacy_pool_snapshots].ids = NULL;
    if (g_oot_dirty_intervals[slot - g_legacy_pool_snapshots].ids) {
        g_oot_dirty_intervals[slot - g_legacy_pool_snapshots].ids = NULL;
        ++g_oot_dirty_table_replaced;
    }
    id<MTLBuffer> table = [g_dev newBufferWithLength:table_bytes options:MTLResourceStorageModeShared];
    if (!table || !table.contents) MDIE("Cannot allocate NVN descriptor pool table (%d entries)", n);
    uint8_t *bytes = table.contents;
    ((uint32_t *)bytes)[0] = (uint32_t)n;
    ((uint32_t *)bytes)[1] = 0;
    ((uint32_t *)bytes)[2] = (uint32_t)n;
    ((uint32_t *)bytes)[3] = (uint32_t)base;
    uint64_t *ids = (uint64_t *)(bytes + DMSH_POOL_HEAD);
    id<MTLTexture> dummy_texture = sampler ? nil : (dtt == MTLTextureTypeTextureBuffer ? dummy_tbuf(dpf) : dummy_tex(dtt, dpf));
    uint64_t dummy = sampler ? dummy_samp_rid() : legacy_texture_rid(dummy_texture);
    if (!dummy) MDIE("Cannot allocate NVN descriptor pool fallback");
    NSMutableArray<id<MTLTexture>> *textures = sampler ? nil : [NSMutableArray arrayWithObject:dummy_texture];
    NSMutableArray<id<MTLSamplerState>> *samplers = sampler ? [NSMutableArray array] : nil;
    OotPageEdits *edits = incremental ? [NSMutableDictionary dictionary] : nil;
    NSMutableIndexSet *storage_pending = incremental && pool_journal ? [NSMutableIndexSet indexSet] : nil;
    bool pending = false;
    if (feedback && legacy_pool_requested_only()) {
        // Every dynamic texture access from these seven companion shaders
        // marks its ID, including reads from the typed dummy. The next frame
        // makes requested entries resident. Preserve the dense GPU ABI while
        // avoiding lookups and uploads for unrelated registered textures.
        memset_pattern8(ids, &dummy, sizeof(*ids) * ((size_t)n + 1));
        oot_requested_ids requested = oot_requested_ids_begin(g_legacy_pool_seen,
            (uint32_t)base, (uint32_t)MIN(upper, (1u << 20)));
        uint32_t index;
        unsigned resolved = 0;
        while (oot_requested_ids_next(&requested, &index)) {
            uint64_t rid = legacy_pool_texture((int)index, dtt, dirty, true, &pending, textures);
            if (rid) { ids[index - (uint32_t)base] = rid; ++resolved; }
        }
        static unsigned lines;
        if (resolved && lines++ < 32)
            MLOG("Ocarina requested texture table: %u resident entries of %d slots (type %d)",
                 resolved, n, dtt);
    } else {
        for (int i = 0; i < n; i++) {
            int index = base + i;
            uint64_t rid = 0;
            if (sampler) {
                if (index > 0 && g_sreg_ok[index]) {
                    id<MTLSamplerState> s = (__bridge id<MTLSamplerState>)samp_fast(index);
                    if (s) { rid = g_srid[index]; [samplers addObject:s]; }
                }
            } else {
                rid = legacy_pool_texture_mode(index, dtt, dirty, feedback, dense_aliases, &pending, textures);
                if (rid && edits) { oot_page_edit(nil, edits, index, textures.lastObject); [textures removeLastObject]; }
                if (index > 0 && g_treg[index].ok && !g_treg[index].view)
                    [storage_pending addIndex:(NSUInteger)index];
            }
            ids[i] = rid ? rid : dummy;
        }
        ids[n] = dummy;
    }
    if (feedback) ids[n + 1] = legacy_buffer_gpu(g_legacy_pool_feedback);
    if (feedback && !ids[n + 1]) MDIE("Texture request bitmap has no Metal GPU address");
    uint64_t gpu = legacy_buffer_gpu(table);
    if (!gpu) MDIE("NVN descriptor pool table has no Metal GPU address");
    // Keep both the table and every resource referenced by its IDs alive
    // across replacement until submissions already using this table finish.
    res_add(table);
    if (slot->buffer) defer_obj_release(slot->buffer);
    if (slot->held_pages) defer_obj_unref(slot->held_pages);
    else if (slot->textures) defer_obj_unref(slot->textures);
    if (slot->samplers) defer_obj_unref(slot->samplers);
    *slot = (legacy_pool_snapshot){
        .buffer = table, .textures = textures, .samplers = samplers,
        .feedback = feedback ? g_legacy_pool_feedback : nil, .gpu = gpu,
        .reg = reg, .ser = ser, .dirty = dirty, .sparse = sparse, .pool_epoch = pool_epoch,
        .storage_pending = storage_pending,
        .dense_aliases = dense_aliases,
        .feedback_generation = g_legacy_feedback_generation, .frame = frame, .pending = pending,
        .base = base, .dtt = dtt, .dpf = dpf, .is_sampler = sampler
    };
    if (edits) oot_set_pages(slot, edits);

    static unsigned logged;
    if (logged < 12) { logged++; MLOG("Metal 3 dynamic %s pool bound (base=%d, entries=%d, type=%d)", sampler ? "sampler" : "texture", base, n, dtt); }
    oot_compat_end(OOT_TABLE, started);
    return slot;
}
