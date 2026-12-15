// Shared GL texture clear and pixel conversion for the two Metal backends.
static double pixel_scalar(const uint8_t *p, GLenum type, int normalized) {
    switch (type) {
        case GL_UNSIGNED_BYTE: return normalized ? *p / 255.0 : *p;
        case GL_BYTE: { int8_t v; memcpy(&v, p, 1); return normalized ? fmax(-1, v / 127.0) : v; }
        case GL_UNSIGNED_SHORT: { uint16_t v; memcpy(&v, p, 2); return normalized ? v / 65535.0 : v; }
        case GL_SHORT: { int16_t v; memcpy(&v, p, 2); return normalized ? fmax(-1, v / 32767.0) : v; }
        case GL_UNSIGNED_INT: { uint32_t v; memcpy(&v, p, 4); return normalized ? v / 4294967295.0 : v; }
        case GL_INT: { int32_t v; memcpy(&v, p, 4); return normalized ? fmax(-1, v / 2147483647.0) : v; }
        case GL_HALF_FLOAT: { _Float16 v; memcpy(&v, p, 2); return (double)v; }
        case GL_FLOAT: { float v; memcpy(&v, p, 4); return v; }
    }
    return 0;
}
static uint32_t pixel_unorm(double v, uint32_t max) { return (uint32_t)llround(fmax(0, fmin(1, v)) * max); }
// An unsigned floating component (R11F_G11F_B10F): five exponent bits, six or five fraction bits, including subnormal and non-finite values.
static uint32_t pixel_ufloat(double v, int bits) {
    if (isnan(v)) return (31u << bits) | 1;
    if (v <= 0) return 0;
    if (isinf(v)) return 31u << bits;
    int exp; double frac = frexp(v, &exp); exp += 14;
    if (exp <= 0) return (uint32_t)llrint(ldexp(v, bits + 14));
    uint32_t m = (uint32_t)llrint(ldexp(frac, bits + 1));
    if (m == 2u << bits) { m >>= 1; exp++; }
    return exp >= 31 ? 31u << bits : ((uint32_t)exp << bits) | (m - (1u << bits));
}
// Convert one pixel into the actual texture format. The caller handles any unpack state and provides room for a destination texel.
static GLenum convert_pixel(int f, GLenum format, GLenum type, const void *data, uint8_t *out) {
    int n;
    switch (format) {
        case GL_RED: case GL_GREEN: case GL_BLUE: case GL_ALPHA: case GL_DEPTH_COMPONENT: case GL_STENCIL_INDEX: n = 1; break;
        case GL_RG: case GL_DEPTH_STENCIL: n = 2; break;
        case GL_RGB: case 0x80e0 /* BGR */: n = 3; break;
        case GL_RGBA: case GL_BGRA: n = 4; break;
        default: return GL_INVALID_ENUM;
    }
    if ((g_fmt[f].kind == K_DEPTH) != (format == GL_DEPTH_COMPONENT) || (f == F_D32FS8) != (format == GL_DEPTH_STENCIL) ||
        (f == F_S8) != (format == GL_STENCIL_INDEX)) return GL_INVALID_OPERATION;
    static const struct { GLenum type; uint8_t n, bytes, bits[4], rev; } packed[] = {
        {0x8032, 3, 1, {3, 3, 2}, 0}, {0x8362, 3, 1, {3, 3, 2}, 1},
        {GL_UNSIGNED_SHORT_5_6_5, 3, 2, {5, 6, 5}, 0}, {0x8364, 3, 2, {5, 6, 5}, 1},
        {GL_UNSIGNED_SHORT_4_4_4_4, 4, 2, {4, 4, 4, 4}, 0}, {0x8365, 4, 2, {4, 4, 4, 4}, 1},
        {GL_UNSIGNED_SHORT_5_5_5_1, 4, 2, {5, 5, 5, 1}, 0}, {0x8366, 4, 2, {5, 5, 5, 1}, 1},
        {0x8035, 4, 4, {8, 8, 8, 8}, 0}, {0x8367, 4, 4, {8, 8, 8, 8}, 1},
        {0x8036, 4, 4, {10, 10, 10, 2}, 0}, {GL_UNSIGNED_INT_2_10_10_10_REV, 4, 4, {10, 10, 10, 2}, 1},
    };
    int pk = -1, bytes = 0;
    for (unsigned i = 0; i < sizeof packed / sizeof *packed; i++) if (packed[i].type == type) pk = (int)i;
    if (pk >= 0) { if (n != packed[pk].n || format == GL_DEPTH_STENCIL) return GL_INVALID_OPERATION; }
    else {
        switch (type) {
            case GL_BYTE: case GL_UNSIGNED_BYTE: bytes = 1; break;
            case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT: bytes = 2; break;
            case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: bytes = 4; break;
            case GL_UNSIGNED_INT_24_8: case 0x8dad /* FLOAT_32_UNSIGNED_INT_24_8_REV */: if (format != GL_DEPTH_STENCIL) return GL_INVALID_OPERATION; break;
            case GL_UNSIGNED_INT_10F_11F_11F_REV: case 0x8c3e /* UNSIGNED_INT_5_9_9_9_REV */: if (n != 3) return GL_INVALID_OPERATION; break;
            default: return GL_INVALID_ENUM;
        }
    }
    if (format == GL_DEPTH_STENCIL && type != GL_UNSIGNED_INT_24_8 && type != 0x8dad) return GL_INVALID_OPERATION;
    memset(out, 0, g_fmt[f].bytes); if (!data) return GL_NO_ERROR;
    double c[4] = {0, 0, 0, 1}; uint32_t stencil = 0;
    if (format == GL_DEPTH_STENCIL) {
        uint32_t v; memcpy(&v, data, 4);
        if (type == GL_UNSIGNED_INT_24_8) { c[0] = (v >> 8) / 16777215.0; stencil = v & 255; }
        else { float d; memcpy(&d, data, 4); c[0] = d; memcpy(&stencil, (const uint8_t *)data + 4, 4); stencil &= 255; }
    } else if (pk >= 0) {
        uint32_t v = 0; memcpy(&v, data, packed[pk].bytes); int off = packed[pk].rev ? 0 : packed[pk].bytes * 8;
        for (int i = 0; i < n; i++) { int b = packed[pk].bits[i]; if (!packed[pk].rev) off -= b; c[i] = (double)(v >> off & ((1u << b) - 1)) / ((1u << b) - 1); if (packed[pk].rev) off += b; }
    } else if (type == GL_UNSIGNED_INT_10F_11F_11F_REV || type == 0x8c3e) {
        uint32_t v; memcpy(&v, data, 4);
        if (type == 0x8c3e) for (int i = 0; i < 3; i++) c[i] = ldexp(v >> (i * 9) & 511, (int)(v >> 27) - 24);
        else for (int i = 0; i < 3; i++) { int b = i == 2 ? 10 : 11; uint16_t h = (uint16_t)((v >> (i * 11) & ((1u << b) - 1)) << (15 - b)); _Float16 a; memcpy(&a, &h, 2); c[i] = (double)a; }
    } else for (int i = 0; i < n; i++) c[i] = pixel_scalar((const uint8_t *)data + i * bytes, type, format != GL_STENCIL_INDEX);
    if (format == GL_STENCIL_INDEX) stencil = (uint32_t)(int64_t)c[0] & 255;
    if (format == GL_GREEN) { c[1] = c[0]; c[0] = 0; } else if (format == GL_BLUE) { c[2] = c[0]; c[0] = 0; }
    else if (format == GL_ALPHA) { c[3] = c[0]; c[0] = 0; }
    else if (format == GL_BGRA || format == 0x80e0) { double keep = c[0]; c[0] = c[2]; c[2] = keep; }
    if (f == F_BGRA8) { double keep = c[0]; c[0] = c[2]; c[2] = keep; }
    switch (f) {
        case F_RGBA8: case F_BGRA8: case F_SRGBA8: for (int i = 0; i < 4; i++) out[i] = (uint8_t)pixel_unorm(c[i], 255); break;
        case F_R8: case F_L8: out[0] = (uint8_t)pixel_unorm(c[0], 255); break;
        case F_A8: out[0] = (uint8_t)pixel_unorm(c[3], 255); break;
        case F_RG8: case F_LA8: out[0] = (uint8_t)pixel_unorm(c[0], 255); out[1] = (uint8_t)pixel_unorm(c[f == F_LA8 ? 3 : 1], 255); break;
        case F_RGBA16F: case F_R16F: case F_RG16F:
            for (int i = 0; i < g_fmt[f].bytes / 2; i++) { _Float16 v = (_Float16)c[i]; memcpy(out + 2 * i, &v, 2); } break;
        case F_RGBA32F: case F_R32F: case F_RG32F:
            for (int i = 0; i < g_fmt[f].bytes / 4; i++) { float v = (float)c[i]; memcpy(out + 4 * i, &v, 4); } break;
        case F_RGBA16: for (int i = 0; i < 4; i++) { uint16_t v = (uint16_t)pixel_unorm(c[i], 65535); memcpy(out + 2 * i, &v, 2); } break;
        case F_RGB10A2: { uint32_t v = pixel_unorm(c[0], 1023) | pixel_unorm(c[1], 1023) << 10 | pixel_unorm(c[2], 1023) << 20 | pixel_unorm(c[3], 3) << 30; memcpy(out, &v, 4); break; }
        case F_RG11B10F: { uint32_t v = pixel_ufloat(c[0], 6) | pixel_ufloat(c[1], 6) << 11 | pixel_ufloat(c[2], 5) << 22; memcpy(out, &v, 4); break; }
        case F_D16: { uint16_t v = (uint16_t)pixel_unorm(c[0], 65535); memcpy(out, &v, 2); break; }
        case F_D32F: case F_D32FS8: { float v = (float)fmax(0, fmin(1, c[0])); memcpy(out, &v, 4); if (f == F_D32FS8) memcpy(out + 4, &stencil, 4); break; }
        case F_S8: out[0] = (uint8_t)stencil; break;
        default: return GL_INVALID_OPERATION;
    }
    return GL_NO_ERROR;
}
// glClearTexImage (GL 4.4): convert one value, then fill every face, layer and slice in command order. NULL data means storage zeroes, including alpha.
GLB(glClearTexImage, void, GLuint name, GLint level, GLenum format, GLenum type, const void *data) {
    tex_t *t = tex_of(name);
    if (!t || level < 0 || level >= MAXLV) { gl_error(GL_INVALID_OPERATION); return; }
    if (t->fmt < 0 || g_fmt[t->fmt].kind == K_BLOCK) { gl_error(GL_INVALID_OPERATION); return; }
    uint8_t one[16]; GLenum error = convert_pixel(t->fmt, format, type, data, one);
    if (error) { gl_error(error); return; }
    @autoreleasepool {
        if (g_pend_clear.bits) clears_flush();
        if (!t->made) tex_make(t, 0);
        if (!t->tex || level >= t->levels) { gl_error(GL_INVALID_OPERATION); return; }
        int f = t->fmt; size_t bytes = g_fmt[f].bytes;
        uint32_t w = umax(1, t->w >> level), h = umax(1, (t->target == GL_TEXTURE_CUBE_MAP ? t->w : t->h) >> level);
        uint32_t slices = t->target == GL_TEXTURE_3D ? umax(1, t->d >> level) : 1, layers = t->target == GL_TEXTURE_2D_ARRAY ? t->d : (uint32_t)tex_faces(t);
        size_t lp = fmt_pitch(f, w); uint8_t *img = zalloc(lp * h);
        for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) memcpy(img + y * lp + x * bytes, one, bytes);
        for (uint32_t k = 0; k < layers; k++) for (uint32_t z = 0; z < slices; z++) tex_write(t, (int)k, level, 0, 0, z, w, h, img, lp);
        free(img);
    }
}
