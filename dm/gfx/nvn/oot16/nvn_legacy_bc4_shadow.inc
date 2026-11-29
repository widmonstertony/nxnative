// NVN can write compressed BC4 blocks through an RGBA16Uint render view.
// This compatibility path keeps the exact blocks and decodes into the
// existing R8Unorm texture, including devices where Metal cannot store BC4.
static NSString *const legacy_bc4_source=@"#include <metal_stdlib>\nusing namespace metal;\n"
"static inline float bc4_texel(ushort4 word, uint2 p) {\n"
"    uint a0 = word.x & 255u, a1 = word.x >> 8u;\n"
"    ulong indices = ulong(word.y) | (ulong(word.z) << 16u) | (ulong(word.w) << 32u);\n"
"    uint selector = uint((indices >> (3u * (4u * (p.y & 3u) + (p.x & 3u)))) & 7ul);\n"
"    float sample = selector == 0u ? float(a0) : float(a1);\n"
"    if (selector >= 2u) {\n"
"        if (a0 > a1) sample = float((8u - selector) * a0 + (selector - 1u) * a1) / 7.0f;\n"
"        else if (selector < 6u) sample = float((6u - selector) * a0 + (selector - 1u) * a1) / 5.0f;\n"
"        else sample = selector == 6u ? 0.0f : 255.0f;\n"
"    }\n"
"    return sample / 255.0f;\n"
"}\n"
"kernel void decode_bc4_shadow(texture2d<ushort, access::read> input [[texture(0)]],\n"
"                              texture2d<float, access::write> output [[texture(1)]],\n"
"                              uint2 p [[thread_position_in_grid]]) {\n"
"    if (p.x >= output.get_width() || p.y >= output.get_height()) return;\n"
"    output.write(float4(bc4_texel(input.read(p / 4u), p), 0, 0, 1), p);\n"
"}\n"
"kernel void decode_bc4_volume(texture3d<ushort, access::read> input [[texture(0)]],\n"
"                              texture3d<float, access::write> output [[texture(1)]],\n"
"                              constant uint& plane [[buffer(0)]],\n"
"                              uint2 p [[thread_position_in_grid]]) {\n"
"    if (p.x >= output.get_width() || p.y >= output.get_height() || plane >= output.get_depth()) return;\n"
"    output.write(float4(bc4_texel(input.read(uint3(p / 4u, plane)), p), 0, 0, 1), uint3(p, plane));\n"
"}\n";


@interface NvLegacyBC4Shadow : NSObject { @public id<MTLTexture> blocks; }
@end
@implementation NvLegacyBC4Shadow
- (void)dealloc { res_remove(blocks); }
@end

static char legacy_bc4_shadow_key;
static struct {
    __strong NvLegacyBC4Shadow *shadow;
    __strong id<MTLTexture> target;
    uint32_t plane;
} legacy_bc4_draws[8];
static unsigned legacy_bc4_draw_count;

static bool legacy_bc4_view(id<MTLTexture> base, const view_t *view, int has_view) {
    static int enabled = -1;
    if (enabled < 0) enabled = oot_raw_game() && getenv("DM_NVN_OOT_BC4_SHADOW") != NULL;
    if (!enabled || !base || !has_view || !view->set_format || view->format != 0x2c ||
        (view->set_levels && view->base_level != 0) ||
        (view->set_layers && view->nlayers > 1))
        return false;
    bool volume = base.textureType == MTLTextureType3D;
    if (volume) {
        if (!view->set_layers || view->nlayers != 1 || view->min_layer >= base.depth ||
            (view->set_target && view->target != NVN_TEXTURE_TARGET_3D))
            return false;
    } else if (base.textureType != MTLTextureType2D ||
               (view->set_layers && view->min_layer != 0) ||
               (view->set_target && view->target != NVN_TEXTURE_TARGET_2D)) return false;
    NSNumber *format = objc_getAssociatedObject(base, k_tex_fmt_key);
    return format.unsignedIntValue == 0x49 && base.pixelFormat == MTLPixelFormatR8Unorm &&
           base.sampleCount == 1 && ((base.usage & MTLTextureUsageShaderWrite) ||
               (oot_bc4_lazy_writers() && oot_bc4_sampled_root(base)));
}

static id<MTLComputePipelineState> legacy_bc4_pipeline(bool volume) {
    static id<MTLComputePipelineState> pipelines[2];
    static id<MTLLibrary> library;
    if (pipelines[volume]) return pipelines[volume];
    NSError *error = nil;
    if (!library) library = [g_dev newLibraryWithSource:legacy_bc4_source options:nil error:&error];
    id<MTLFunction> decode = [library newFunctionWithName:volume ? @"decode_bc4_volume" : @"decode_bc4_shadow"];
    if (decode) pipelines[volume] = [g_dev newComputePipelineStateWithFunction:decode error:&error];
    if (!pipelines[volume]) MDIE("BC4 render-block decoder unavailable: %s", error.localizedDescription.UTF8String);
    return pipelines[volume];
}

static bool legacy_bc4_attach(MTLRenderPassAttachmentDescriptor *attachment, id<MTLTexture> base,
                             const tex_t *source, const view_t *view, int has_view) {
    if (!legacy_bc4_view(base, view, has_view)) {
        static bool reported;
        if (!reported && oot_raw_game() && getenv("DM_NVN_OOT_BC4_SHADOW") &&
            source->d.format == 0x49 && base && has_view && view->set_format && view->format == 0x2c) {
            reported = true;
            MLOG("BC4 view declined: srcfmt=%#x Metal=%lu type=%lu usage=%#lx ms=%lu levels=%u:%u layers=%u:%u:%u target=%u:%u",
                 source->d.format, (unsigned long)base.pixelFormat, (unsigned long)base.textureType,
                 (unsigned long)base.usage, (unsigned long)base.sampleCount, view->set_levels, view->base_level,
                 view->set_layers, view->min_layer, view->nlayers, view->set_target, view->target);
        }
        return false;
    }
    if (legacy_bc4_draw_count >= sizeof legacy_bc4_draws / sizeof *legacy_bc4_draws)
        MDIE("too many BC4 render-block attachments");
    bool volume = base.textureType == MTLTextureType3D;
    uint32_t plane = volume ? view->min_layer : 0;
    NSUInteger depth = volume ? base.depth : 1;
    NvLegacyBC4Shadow *shadow = objc_getAssociatedObject(base, &legacy_bc4_shadow_key);
    if (!shadow) {
        NSUInteger width = (base.width + 3) / 4, height = (base.height + 3) / 4;
        MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Uint
            width:width height:height mipmapped:NO];
        if (volume) {
            descriptor.textureType = MTLTextureType3D;
            descriptor.depth = depth;
        }
        descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        descriptor.storageMode = MTLStorageModeShared;
        shadow = [NvLegacyBC4Shadow new];
        shadow->blocks = [g_dev newTextureWithDescriptor:descriptor];
        if (!shadow->blocks) MDIE("BC4 render-block texture unavailable");
        size_t row = width * 8, slice = row * height;
        if (!slice || depth > (8u << 20) / slice) return false;
        void *data = calloc(depth, slice);
        if (!data) MDIE("BC4 render-block initialization unavailable");
        // Preserve the incoming blocks for a CPU-populated packaged target.
        // A render-only target starts from its originally zeroed guest pool.
        if (source->has_layout || tex_cpu_written(source->serial)) {
            nvn_texlayout layout;
            nvn_tex_layout(&source->d, &layout);
            if (!source->mem || !layout.size || layout.size > source->L.size ||
                layout.size > 1u << 20 || !oot_pool_readable(source->pool)) {
                free(data);
                return false;
            }
            void *guest_blocks = malloc((size_t)layout.size);
            if (!guest_blocks) { free(data); return false; }
            vm_size_t copied = 0;
            kern_return_t result = vm_read_overwrite(mach_task_self(), (vm_address_t)source->mem,
                                                      (vm_size_t)layout.size, (vm_address_t)guest_blocks, &copied);
            bool complete = result == KERN_SUCCESS && copied == layout.size &&
                            !nvn_deswizzle(&source->d, 0, 0, guest_blocks, data, row);
            free(guest_blocks);
            if (!complete) { free(data); return false; }
        }
        if (volume)
            [shadow->blocks replaceRegion:MTLRegionMake3D(0, 0, 0, width, height, depth)
                mipmapLevel:0 slice:0 withBytes:data bytesPerRow:row bytesPerImage:slice];
        else [shadow->blocks replaceRegion:MTLRegionMake2D(0, 0, width, height) mipmapLevel:0
                                withBytes:data bytesPerRow:row];
        free(data);
        res_add(shadow->blocks);
        objc_setAssociatedObject(base, &legacy_bc4_shadow_key, shadow, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    legacy_bc4_draws[legacy_bc4_draw_count].shadow = shadow;
    legacy_bc4_draws[legacy_bc4_draw_count].plane = plane;
    legacy_bc4_draws[legacy_bc4_draw_count++].target = base;
    attachment.texture = shadow->blocks;
    attachment.level = attachment.slice = 0;
    attachment.depthPlane = plane;
    return true;
}

static void legacy_bc4_store(void) {
    unsigned count = legacy_bc4_draw_count;
    legacy_bc4_draw_count = 0;
    if (!count) return;
    if (g_blit) { enc_b_end(g_blit); g_blit = nil; }
    id<MTLComputeCommandEncoder> encoder = pg_compute();
    encoder.label = @"BC4 render-block decode";
    for (unsigned i = 0; i < count; i++) {
        NvLegacyBC4Shadow *shadow = legacy_bc4_draws[i].shadow;
        id<MTLTexture> target = legacy_bc4_draws[i].target;
        bool volume = target.textureType == MTLTextureType3D;
        enc_c_pso(encoder, legacy_bc4_pipeline(volume));
        if (volume) [encoder setBytes:&legacy_bc4_draws[i].plane length:sizeof(uint32_t) atIndex:0];
        [encoder setTexture:shadow->blocks atIndex:0];
        [encoder setTexture:target atIndex:1];
        enc_c_dispatch(encoder, MTLSizeMake((target.width + 7) / 8, (target.height + 7) / 8, 1),
                       MTLSizeMake(8, 8, 1));
        defer_obj_unref(shadow);
        defer_obj_unref(target);
        legacy_bc4_draws[i].shadow = nil;
        legacy_bc4_draws[i].target = nil;
    }
    enc_c_end(encoder);
    static unsigned reports;
    if (reports++ < 4) MLOG("Metal 3 decoded %u BC4 render-block attachments", count);
}
