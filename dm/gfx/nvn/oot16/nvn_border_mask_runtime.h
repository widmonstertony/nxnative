#pragma once
// Callers hold g_rmu. Re-registration invalidates the sampler cache; submitted
// command buffers retain the exact sampler objects and declared mask textures.
static id<MTLSamplerState> border_mask_sampler(int sid) {
    if (sid <= 0 || sid >= g_nsreg || !g_sreg_ok[sid]) return nil;
    id<MTLSamplerState> sampler = g_border_mask_samplers[@(sid)];
    if (sampler) return sampler;
    samp_par p = g_sreg[sid];
    if (p.reduction == 1 || p.reduction == 2)
        MDIE("[RED] Border-mask minimum/maximum reduction needs a separate proof (sampler %d)", sid);
    MTLSamplerDescriptor *d = samp_descriptor(p);
    if (p.ws == 4 || p.ws == 5) d.sAddressMode = MTLSamplerAddressModeClampToZero;
    if (p.wt == 4 || p.wt == 5) d.tAddressMode = MTLSamplerAddressModeClampToZero;
    if (p.wr == 4 || p.wr == 5) d.rAddressMode = MTLSamplerAddressModeClampToZero;
    d.borderColor = MTLSamplerBorderColorTransparentBlack;
    sampler = [g_dev newSamplerStateWithDescriptor:d];
    if (!sampler) MDIE("[RED] Cannot create transparent-zero border-mask sampler %d", sid);
    if (!g_border_mask_samplers) g_border_mask_samplers = [NSMutableDictionary dictionary];
    g_border_mask_samplers[@(sid)] = sampler;
    return sampler;
}
static id<MTLTexture> border_mask_texture(id<MTLTexture> original) {
    if (!original || original.textureType != MTLTextureType2D || original.sampleCount != 1)
        MDIE("[RED] Border-mask companion received a non-2D texture");
    static NSCache<NSString *, id<MTLTexture>> *cache;
    if (!cache) { cache = [NSCache new]; cache.totalCostLimit = 64u << 20; cache.countLimit = 128; }
    NSUInteger width = original.width, height = original.height, levels = original.mipmapLevelCount;
    NSString *key = [NSString stringWithFormat:@"%lu:%lu:%lu", (unsigned long)width, (unsigned long)height, (unsigned long)levels];
    id<MTLTexture> mask = [cache objectForKey:key]; if (mask) return mask;
    if (!width || !height || !levels || width > SIZE_MAX / height / 2)
        MDIE("[RED] Invalid border-mask texture extent");
    NSUInteger bytes = 0;
    for (NSUInteger level = 0; level < levels; level++) {
        NSUInteger w = MAX((NSUInteger)1, width >> level), h = MAX((NSUInteger)1, height >> level);
        if (w > SIZE_MAX / h / 2 || bytes > SIZE_MAX - w * h * 2) MDIE("[RED] Border-mask texture size overflow");
        bytes += w * h * 2;
    }
    // Bound auxiliary memory on the 4 GB A10X device instead of risking an OOM.
    if (bytes > (64u << 20)) MDIE("[RED] Border-mask texture needs %lu bytes; a bounded large-texture implementation is required", (unsigned long)bytes);
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR16Float width:width height:height mipmapped:NO];
    d.mipmapLevelCount = levels; d.storageMode = MTLStorageModeShared; d.usage = MTLTextureUsageShaderRead;
    mask = [g_dev newTextureWithDescriptor:d]; if (!mask) MDIE("[RED] Cannot allocate border-mask texture %s", key.UTF8String);
    uint16_t *row = malloc(width * 2); if (!row) MDIE("[RED] Cannot allocate border-mask upload row");
    for (NSUInteger x = 0; x < width; x++) row[x] = 0x3800; // IEEE half 0.5 exactly.
    for (NSUInteger level = 0; level < levels; level++) {
        NSUInteger w = MAX((NSUInteger)1, width >> level), h = MAX((NSUInteger)1, height >> level);
        for (NSUInteger y = 0; y < h; y++) [mask replaceRegion:MTLRegionMake2D(0, y, w, 1) mipmapLevel:level withBytes:row bytesPerRow:w * 2];
    }
    free(row); mask.label = [@"border-mask:" stringByAppendingString:key];
    [cache setObject:mask forKey:key cost:bytes]; return mask;
}
