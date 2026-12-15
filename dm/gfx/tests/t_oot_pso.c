// Classic pipeline keys must hash identically at draw time and after warmup.
#include <assert.h>
#include <stdio.h>
typedef struct { char key[24]; int stage; } NvShader;
#ifdef TEST_CLASSIC_SHARED
#include "../nvn/legacy/nvn_pso_skey.h"
#else
#include "../nvn/oot16/nvn_pso_skey.h"
#endif

static int roundtrip(const pso_skey *record) {
    char text[sizeof(*record) * 2 + 1];
    pso_skey loaded;
    pso_skey_hex(record, text);
    assert(!pso_skey_parse(text, &loaded));
    pso_key live = record->k;
    pso_key_norm(&live, record->merged);
    assert(!memcmp(&loaded.k, &live, sizeof live));
    pso_key_norm(&live, record->merged);
    assert(!memcmp(&loaded.k, &live, sizeof live));
    return memcmp(&loaded.k, &record->k, sizeof live) != 0;
}

int main(void) {
    pso_skey row = {0};
    row.k.cfmt[0] = 92;
    row.k.dfmt = PSO_D32;
    row.k.topology = 3;
    row.k.chmask = UINT32_MAX;
    row.k.blend_en = 7;
    row.k.blend[0].src_rgb = 4;
    row.k.blend[1].src_rgb = 6;
    assert(roundtrip(&row));
    pso_key key = row.k;
    pso_key_norm(&key, 0);
    assert(key.blend_en == 1 && key.chmask == 15 && key.blend[0].src_rgb == 4);
    assert(key.blend[1].src_rgb == 0 && key.topology == 3);
    row.merged = 1;
    assert(!roundtrip(&row)); // Merged passes use logical attachment indices.
    row.k.blend_en = 0;
    assert(roundtrip(&row));
    row.k.dfmt = 0;
    row.k.sfmt = PSO_D32S8;
    pso_key_norm(&row.k, 1);
    assert(row.k.dfmt == PSO_D32S8 && row.k.chmask == UINT32_MAX);
    assert(!row.k.blend[0].src_rgb && !row.k.blend[1].src_rgb);
    assert(!roundtrip(&row));
    puts("classic render pipeline key checks passed");
}
