// Host-side frame synthesis (DM_FRAMEGEN, nvn_fg.inc):
//   fgw_luma0 / fgw_down2   5-level quarter-resolution anti-aliased luma pyramid per snapshot slot
//   fgw_search / fgw_median coarse-to-fine block matching (vectors from cur to prev in level pixels) + top/base 3x3 median
//   fgw_conf / fgw_pin      mean camera motion accumulation + still-overlay (HUD) pinning to zero motion
//   fgw_pick                per 2x2 pixels of the picture: pick best motion among {0, global mean, 3x3 block neighbours}
//   fgw_interp              per pixel: pick best of 4 nearest 2x2 tiles (5-tap plus), Catmull-Rom bidirectional warp,
//                           and newer-frame fine-detail preservation (so moving camera pans keep real-frame sharpness)
#include <metal_stdlib>
using namespace metal;

struct FgwParams {
    int R, coarse, patch, sub;
    float lambda, zbias;
    int gx, gy;
};

kernel void fgw_luma0(texture2d<float> src [[texture(0)]], texture2d<float, access::write> dst [[texture(1)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= dst.get_width() || g.y >= dst.get_height()) return;
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    float2 sz = float2(dst.get_width(), dst.get_height()), uv = (float2(g) + 0.5f) / sz, o = 0.25f / sz;
    float3 c = src.sample(s, uv + float2(-o.x, -o.y)).rgb + src.sample(s, uv + float2(o.x, -o.y)).rgb
             + src.sample(s, uv + float2(-o.x,  o.y)).rgb + src.sample(s, uv + float2(o.x,  o.y)).rgb;
    dst.write(float4(dot(c * 0.25f, float3(0.299f, 0.587f, 0.114f)), 0, 0, 0), g);
}

kernel void fgw_down2(texture2d<float> src [[texture(0)]], texture2d<float, access::write> dst [[texture(1)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= dst.get_width() || g.y >= dst.get_height()) return;
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    // Separable 6-tap binomial low-pass [1, 5, 10, 10, 5, 1] / 32 via 3x3 hardware bilinear taps centered on 2*g + 1:
    // suppresses Nyquist aliasing of periodic structures (stairs, tiles, fences) across pyramid levels.
    float2 inv = 1.0f / float2(src.get_width(), src.get_height());
    float2 uv = (float2(g) * 2.0f + 1.0f) * inv, o = (5.0f / 3.0f) * inv;
    const float w0 = 3.0f / 16.0f, w1 = 10.0f / 16.0f;
    float v = w0 * (w0 * src.sample(s, uv + float2(-o.x, -o.y)).r + w1 * src.sample(s, uv + float2(0.0f, -o.y)).r + w0 * src.sample(s, uv + float2(o.x, -o.y)).r)
            + w1 * (w0 * src.sample(s, uv + float2(-o.x,  0.0f)).r + w1 * src.sample(s, uv).r                       + w0 * src.sample(s, uv + float2(o.x,  0.0f)).r)
            + w0 * (w0 * src.sample(s, uv + float2(-o.x,  o.y)).r + w1 * src.sample(s, uv + float2(0.0f,  o.y)).r + w0 * src.sample(s, uv + float2(o.x,  o.y)).r);
    dst.write(float4(v, 0, 0, 0), g);
}

static inline float fgw_px(texture2d<float> t, int2 q, int2 lim) { return t.read(uint2(clamp(q, int2(0), lim))).r; }

static float fgw_sad(texture2d<float> cur, texture2d<float> prev, int2 q, int2 d, int r, int2 lim) {
    float c = 0;
    for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++)
        c += fabs(fgw_px(cur, q + int2(x, y), lim) - fgw_px(prev, q + d + int2(x, y), lim));
    return c;
}

static float fgw_sad_f(texture2d<float> cur, texture2d<float> prev, int2 q, float2 d, int r, int2 lim, float2 inv_sz) {
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    float c = 0;
    for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++) {
        float2 puv = (float2(q + int2(x, y)) + d + 0.5f) * inv_sz;
        c += fabs(fgw_px(cur, q + int2(x, y), lim) - prev.sample(s, puv).r);
    }
    return c;
}

kernel void fgw_search(texture2d<float> cur [[texture(0)]], texture2d<float> prev [[texture(1)]], texture2d<float> coarse [[texture(2)]],
                       texture2d<float, access::write> mv [[texture(3)]], constant FgwParams &p [[buffer(0)]], uint2 g [[thread_position_in_grid]]) {
    int2 sz = int2(cur.get_width(), cur.get_height()), lim = sz - 1;
    if (g.x > uint(lim.x) || g.y > uint(lim.y)) return;
    int2 q = int2(g); int r = p.patch;
    float2 inv_sz = 1.0f / float2(sz);
    if (!p.coarse) {
        // Coarsest level: half-texel bilinear search so sub-texel perpendicular motion on sloped edges
        // resolves directly instead of sliding multiple texels along the edge aperture.
        float2 best = 0; float bestc = 1e30f;
        int R2 = p.R * 2;
        for (int y = -R2; y <= R2; y++) for (int x = -R2; x <= R2; x++) {
            float2 d = float2(x, y) * 0.5f;
            float c = fgw_sad_f(cur, prev, q, d, r, lim, inv_sz) + p.zbias * length(d);
            if (c < bestc) { bestc = c; best = d; }
        }
        mv.write(float4(best, 0, 0), g);
        return;
    }
    float2 base = 0;
    float bc = fgw_sad(cur, prev, q, int2(0), r, lim);
    int2 cl = int2(coarse.get_width(), coarse.get_height()) - 1, cq = q / 2;
    for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) {
        float2 v = coarse.read(uint2(clamp(cq + int2(x, y), int2(0), cl))).xy * 2.0f;
        float c = fgw_sad(cur, prev, q, int2(round(v)), r, lim) + p.zbias * length(v);
        if (c < bc) { bc = c; base = v; }
    }
    int2 b0 = int2(round(base)), best = b0; float bestc = 1e30f, best_sad = 0.0f;
    for (int y = -p.R; y <= p.R; y++) for (int x = -p.R; x <= p.R; x++) {
        int2 d = b0 + int2(x, y);
        float sad = fgw_sad(cur, prev, q, d, r, lim);
        float c = sad + p.lambda * length(float2(x, y)) + p.zbias * length(float2(d));
        if (c < bestc) { bestc = c; best = d; best_sad = sad; }
    }
    float2 v = float2(best);
    if (p.sub) {
        float c0 = best_sad;
        float cl_s = fgw_sad(cur, prev, q, best + int2(-1, 0), r, lim), cr_s = fgw_sad(cur, prev, q, best + int2(1, 0), r, lim);
        float cu_s = fgw_sad(cur, prev, q, best + int2(0, -1), r, lim), cd_s = fgw_sad(cur, prev, q, best + int2(0, 1), r, lim);
        float dx = cl_s - 2.0f * c0 + cr_s, dy = cu_s - 2.0f * c0 + cd_s;
        if (dx > 1e-4f) v.x += clamp(0.5f * (cl_s - cr_s) / dx, -0.5f, 0.5f);
        if (dy > 1e-4f) v.y += clamp(0.5f * (cu_s - cd_s) / dy, -0.5f, 0.5f);
    }
    mv.write(float4(v, 0, 0), g);
}

static inline float fgw_med9(thread float *a) {
    for (int i = 0; i < 5; i++) for (int j = i + 1; j < 9; j++) if (a[j] < a[i]) { float t = a[i]; a[i] = a[j]; a[j] = t; }
    return a[4];
}

kernel void fgw_median(texture2d<float> src [[texture(0)]], texture2d<float, access::write> dst [[texture(1)]], uint2 g [[thread_position_in_grid]]) {
    int2 lim = int2(src.get_width(), src.get_height()) - 1;
    if (g.x > uint(lim.x) || g.y > uint(lim.y)) return;
    float ax[9], ay[9]; int n = 0;
    for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) {
        float2 v = src.read(uint2(clamp(int2(g) + int2(x, y), int2(0), lim))).xy;
        ax[n] = v.x; ay[n] = v.y; n++;
    }
    dst.write(float4(fgw_med9(ax), fgw_med9(ay), 0, 0), g);
}

kernel void fgw_conf(texture2d<float> cur [[texture(0)]], texture2d<float> prev [[texture(1)]], texture2d<float> mv [[texture(2)]],
                     texture2d<float, access::write> dst [[texture(3)]], device FgwParams &p [[buffer(0)]], uint2 g [[thread_position_in_grid]]) {
    int2 lim = int2(cur.get_width(), cur.get_height()) - 1;
    if (g.x > uint(lim.x) || g.y > uint(lim.y)) return;
    float2 vf = mv.read(g).xy;
    int2 d = int2(round(vf));
    // Reduce mean camera motion across active SIMD lanes before adding to p.gx/p.gy (safe for non-uniform edge threadgroups).
    int sgx = simd_sum(int(clamp(vf.x, -512.0f, 512.0f) * 16.0f));
    int sgy = simd_sum(int(clamp(vf.y, -512.0f, 512.0f) * 16.0f));
    if (simd_is_first()) {
        if (sgx) atomic_fetch_add_explicit((device atomic_int *)&p.gx, sgx, memory_order_relaxed);
        if (sgy) atomic_fetch_add_explicit((device atomic_int *)&p.gy, sgy, memory_order_relaxed);
    }
    float cp[25];
    float m = 0.0f;
    int k = 0;
    for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) {
        float v = fgw_px(cur, int2(g) + int2(x, y), lim);
        cp[k++] = v;
        m += v;
    }
    m /= 25.0f;
    float a = 0.0f, r_sum = 0.0f;
    k = 0;
    for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) {
        float v = cp[k++];
        a += fabs(v - m);
        r_sum += fabs(v - fgw_px(prev, int2(g) + d + int2(x, y), lim));
    }
    float r = r_sum / 25.0f;
    a /= 25.0f;
    float rel = r / (a + 0.004f + 0.02f * m), u = smoothstep(p.lambda, p.zbias, rel);
    // R and coarse are unused by the confidence pass. Count textured blocks
    // that still disagree after motion compensation, including disocclusions.
    if (p.patch > 0 && a > 0.010f) {
        atomic_fetch_add_explicit((device atomic_int *)&p.coarse, 1, memory_order_relaxed);
        if (rel > 0.52f && r > 0.012f)
            atomic_fetch_add_explicit((device atomic_int *)&p.R, 1, memory_order_relaxed);
    }
    if (p.sub > 0 && length(vf) >= 1.0f && a > 0.01f) {
        float r0_sum = 0.0f;
        k = 0;
        for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++)
            r0_sum += fabs(cp[k++] - fgw_px(prev, int2(g) + int2(x, y), lim));
        float r0 = r0_sum / 25.0f;
        if (r0 / (a + 0.004f + 0.02f * m) < float(p.sub) * 0.01f && r0 < 0.5f * r) u = 2.0f;
    }
    dst.write(float4(u), g);
}

kernel void fgw_pin(texture2d<float> mv [[texture(0)]], texture2d<float> cf [[texture(1)]], texture2d<float, access::write> dst [[texture(2)]], uint2 g [[thread_position_in_grid]]) {
    int2 lim = int2(mv.get_width(), mv.get_height()) - 1;
    if (g.x > uint(lim.x) || g.y > uint(lim.y)) return;
    float s = 0;
    for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) s = max(s, cf.read(uint2(clamp(int2(g) + int2(x, y), int2(0), lim))).r);
    dst.write(s > 1.5f ? float4(0) : mv.read(g), g);
}

static inline float fgw_lum(float4 c) { return dot(c.rgb, float3(0.299f, 0.587f, 0.114f)); }

static float4 fgw_cr(texture2d<float> t, float2 uv) {
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    float2 sz = float2(t.get_width(), t.get_height()), p = uv * sz - 0.5f, tc = floor(p) + 0.5f, f = p - floor(p);
    float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f)), w1 = 1.0f + f * f * (-2.5f + 1.5f * f), w2 = f * (0.5f + f * (2.0f - 1.5f * f)), w3 = f * f * (-0.5f + 0.5f * f);
    float2 w12 = w1 + w2, o12 = w2 / w12, t0 = (tc - 1.0f) / sz, t3 = (tc + 2.0f) / sz, t12 = (tc + o12) / sz;
    float4 r = 0;
    r += t.sample(s, float2(t0.x,  t0.y))  * w0.x  * w0.y  + t.sample(s, float2(t12.x, t0.y))  * w12.x * w0.y  + t.sample(s, float2(t3.x,  t0.y))  * w3.x * w0.y;
    r += t.sample(s, float2(t0.x,  t12.y)) * w0.x  * w12.y + t.sample(s, float2(t12.x, t12.y)) * w12.x * w12.y + t.sample(s, float2(t3.x,  t12.y)) * w3.x * w12.y;
    r += t.sample(s, float2(t0.x,  t3.y))  * w0.x  * w3.y  + t.sample(s, float2(t12.x, t3.y))  * w12.x * w3.y  + t.sample(s, float2(t3.x,  t3.y))  * w3.x * w3.y;
    return max(r, 0.0f);
}

// Motion vectors live in the newer picture. A midpoint at uv with motion v
// must sample its vector at uv-v/2. During a pan that can be many tiles away.
static float4 fgw_pan_pick(texture2d<float> a, texture2d<float> b, texture2d<float> mv,
                           float2 uv, float2 camera, float2 px, float2 msz, float radius) {
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    constexpr sampler sn(filter::nearest, address::clamp_to_edge, coord::normalized);
    float2 local = mv.sample(sn, uv).xy / msz;
    float2 center = uv - 0.5f * camera;
    float2 predicted = mv.sample(sn, center).xy / msz;
    // Sample along the pan to avoid relying on a foreground occluder.
    float2 axis = normalize(camera) * 0.025f;
    float ax[9], ay[9];
    for (int j = 0; j < 9; j++) {
        float2 v = mv.sample(sn, center + float(j - 4) * axis).xy;
        ax[j] = v.x; ay[j] = v.y;
    }
    float2 background = float2(fgw_med9(ax), fgw_med9(ay)) / msz;
    float2 bestV = 0;
    float best = 1e9f;
    // Use a cross around the reprojection and around the foreground.
    // Each candidate needs five RGB pairs, so avoid the diagonal taps.
    const float2 crossOffset[4] = {float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1)};
    float2 localMid = mv.sample(sn, uv - 0.5f * local).xy / msz;
    float2 projected = uv - 0.5f * predicted;
    for (int i = 0; i < 14; ++i) {
        float2 v;
        if (i == 0) v = 0;
        else if (i == 1) v = local;
        else if (i == 2) v = localMid;
        else if (i == 3) v = predicted;
        else if (i == 4) v = background;
        else if (i == 5) v = mv.sample(sn, projected).xy / msz;
        else if (i < 10) v = mv.sample(sn, projected + crossOffset[i - 6] / msz).xy / msz;
        else v = mv.sample(sn, uv + crossOffset[i - 10] * 4.0f / msz).xy / msz;
        float2 h = v * 0.5f;
        float e = 0;
        for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
            if (x && y) continue;
            float2 o = float2(x, y) * px * radius;
            float3 diff = abs(a.sample(s, uv + h + o).rgb - b.sample(s, uv - h + o).rgb);
            e += dot(diff, float3(0.3f, 0.5f, 0.2f));
        }
        // Prefer spatially consistent vectors over accidental matches on fences and foliage.
        e = e / 5.0f + 0.004f * saturate(length((v - predicted) * msz) / 3.0f);
        // Do not paint a matching distant background through a slower foreground.
        if (length(v) < 0.7f * length(camera) && e < 0.025f) e *= 0.18f;
        if (e < best) { best = e; bestV = v; }
    }
    if (length(local) < 0.55f * length(camera) && length(bestV) > 0.7f * length(camera)
        && length(localMid) < 0.55f * length(camera))
        return float4(0, 0, 0, 1);
    if (best > 0.04f && length(background) > 0.006f) return float4(background, best, 2);
    return float4(bestV, best, 1);
}

kernel void fgw_pick(texture2d<float> a [[texture(0)]], texture2d<float> b [[texture(1)]], texture2d<float> mv [[texture(2)]],
                     texture2d<float, access::write> dst [[texture(3)]], constant FgwParams &q [[buffer(0)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= dst.get_width() || g.y >= dst.get_height()) return;
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    constexpr sampler sn(filter::nearest, address::clamp_to_edge, coord::normalized);
    float2 msz = float2(mv.get_width(), mv.get_height()), uv = (float2(g) + 0.5f) / float2(dst.get_width(), dst.get_height());
    float2 px1 = 1.0f / float2(a.get_width(), a.get_height());
    float n = msz.x * msz.y;
    float2 camera = float2(q.gx, q.gy) / (16.0f * n) / msz;
    // Reserve a full-frame hold for widespread mismatch. A passing
    // foreground can expose a third of the screen during a valid pan.
    // Handle such occlusions locally in fgw_interp, keeping the rest moving.
    if (q.patch > 0 && q.coarse > 0.05f * n && q.R > 0.45f * q.coarse) {
        dst.write(float4(0, 0, 0, -1), g);
        return;
    }
    if (q.patch > 0 && length(camera) > 0.006f) {
        dst.write(fgw_pan_pick(a, b, mv, uv, camera, px1, msz, float(q.patch)), g);
        return;
    }
    float2 best_v = 0; float best = 1e9f;
    for (int i = 0; i < 11; i++) {
        float2 v = i == 0 ? float2(0) : i == 1 ? float2(q.gx, q.gy) / 16.0f / n / msz
                 : mv.sample(sn, uv + float2((i - 2) % 3 - 1, (i - 2) / 3 - 1) / msz).xy / msz;
        float2 h = 0.5f * v; float e = 0;
        for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) {
            float2 o = float2(x, y) * px1 * 1.5f;
            e += fabs(fgw_lum(a.sample(s, uv + h + o)) - fgw_lum(b.sample(s, uv - h + o)));
        }
        e *= i == 0 ? 0.98f : i == 6 ? 0.95f : 1.0f;
        if (e < best) { best = e; best_v = v; }
    }
    dst.write(float4(best_v, best / 9.0f, 0), g);
}

kernel void fgw_interp(texture2d<float> a [[texture(0)]], texture2d<float> b [[texture(1)]], texture2d<float> ms [[texture(2)]],
                       texture2d<float, access::write> dst [[texture(3)]], texture2d<float> p2 [[texture(4)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= dst.get_width() || g.y >= dst.get_height()) return;
    constexpr sampler sn(filter::nearest, address::clamp_to_edge, coord::normalized);
    float2 dsz = float2(dst.get_width(), dst.get_height()), uv = (float2(g) + 0.5f) / dsz, px1 = 1.0f / dsz;
    float4 tile = ms.sample(sn, uv);
    if (tile.w < 0) { dst.write(a.read(g), g); return; }
    float4 cb0 = b.read(g);
    float3 da = fabs(cb0.rgb - a.read(g).rgb), db = fabs(a.read(g).rgb - p2.read(g).rgb);
    float3 dm = max(da, db);
    if (max(dm.x, max(dm.y, dm.z)) <= 2.5f / 255.0f) { dst.write(cb0, g); return; }
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    float2 msz = float2(ms.get_width(), ms.get_height()), p = uv * msz - 0.5f, b0 = (floor(p) + 0.5f) / msz;
    if (tile.w > 0.5f) {
        float2 h = 0.5f * tile.xy;
        float4 newer = fgw_cr(b, uv - h);
        float4 older = fgw_cr(a, uv + h);
        float confidence = 1.0f - smoothstep(0.025f, 0.070f, ms.sample(s, uv).z);
        float4 mid = mix(newer, older, 0.5f);
        confidence *= 1.0f - smoothstep(0.10f, 0.30f, length(newer.rgb - older.rgb));
        if (tile.w > 1.5f) {
            float2 past = uv + 3.0f * h;
            float3 prior = p2.sample(s, past).rgb;
            bool known = all(abs(past - 0.5f) < 0.5f) && length(older.rgb - prior) < 0.055f;
            if (known) { mid = older; confidence = 1; }
            else if (length(older.rgb - newer.rgb) < 0.055f) confidence = 1;
        }
        // At the leading/trailing edge only one of the two samples exists.
        if (any(abs(uv + h - 0.5f) > 0.5f)) { mid = newer; confidence = 1; }
        if (any(abs(uv - h - 0.5f) > 0.5f)) { mid = older; confidence = 1; }
        dst.write(mix(cb0, mid, confidence), g);
        return;
    }
    float best = 1e9f; float2 h = 0;
    for (int i = 0; i < 4; i++) {
        float2 hh = 0.5f * ms.sample(sn, b0 + float2(i & 1, i >> 1) / msz).xy; float e = 0;
        for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) {
            if (x != 0 && y != 0) continue;   // 5-tap plus
            float2 o = float2(x, y) * px1;
            e += fabs(fgw_lum(a.sample(s, uv + hh + o)) - fgw_lum(b.sample(s, uv - hh + o)));
        }
        if (e < best) { best = e; h = hh; }
    }
    float4 cb = fgw_cr(b, uv - h);
    float2 d1 = px1 * 0.75f, d2 = float2(d1.x, -d1.y);
    float4 la = 0.25f * (a.sample(s, uv + h + d1) + a.sample(s, uv + h - d1) + a.sample(s, uv + h + d2) + a.sample(s, uv + h - d2));
    float4 lb = 0.25f * (b.sample(s, uv - h + d1) + b.sample(s, uv - h - d1) + b.sample(s, uv - h + d2) + b.sample(s, uv - h - d2));
    dst.write(max(0.5f * (la + lb) + (cb - lb), 0.0f), g);
}
