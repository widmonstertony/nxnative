"""Exercise the iOS 16 renderer's pure CPU paths without game assets or Metal."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


GFX = Path(__file__).resolve().parents[2] / "gfx"
CLASSIC = GFX / "nvn" / "oot16"


@unittest.skipUnless(sys.platform == "darwin" and shutil.which("clang"), "Requires Apple clang and libdispatch")
class ClassicTiming(unittest.TestCase):
    def run_c(self, code, *sources):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "test.c"
            exe = path.with_suffix("")
            path.write_text(code)
            subprocess.run(["clang", "-O2", "-fblocks", "-Wall", "-Werror", "-I", GFX / "tex",
                            path, *sources, "-o", exe], check=True)
            subprocess.run([exe], check=True, timeout=20)

    def test_staged_bc_matches_serial(self):
        source = (CLASSIC / "nvn_mtl_legacy.inc").read_text()
        start = source.index("static int legacy_decode_staged(")
        decoder = source[start:source.index("\n}", start) + 2]
        self.run_c(r"""
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <dispatch/dispatch.h>
#include "nvn_bcdec.h"
""" + decoder + r"""

static void compare(unsigned fmt, unsigned w, unsigned h) {
    uint32_t pf;
    int bpp;
    assert(nvn_bc_unpacked(fmt, &pf, &bpp));
    size_t pitch = ((w + 3) / 4) * 16 + 16, stride = w * bpp + 16;
    size_t input = pitch * ((h + 3) / 4), output = stride * h;
    uint8_t *src = malloc(input), *a = malloc(output), *b = malloc(output);
    assert(src && a && b);
    for (size_t i = 0; i < input; ++i) src[i] = rand() & 255;
    memset(a, 0xab, output);
    memset(b, 0xab, output);
    assert(!nvn_bc_decode(fmt, src, pitch, w, h, a, stride));
    assert(!legacy_decode_staged(fmt, src, pitch, w, h, b, stride));
    assert(!memcmp(a, b, output));  // Include untouched row padding.
    free(a);
    free(b);
    free(src);
}

int main(void) {
    for (int mode = 0; mode < 2; ++mode) {
        nvn_bc_set_bc6h_rgb9e5(mode);
        for (unsigned fmt = 0x4d; fmt <= 0x50; ++fmt) {
            compare(fmt, 63, 17);
            compare(fmt, 257, 257);
            compare(fmt, 260, 264);
            compare(fmt, 4096, 16);
            compare(fmt, 1024, 1024);
        }
    }
}
""", GFX / "tex" / "nvn_bcdec.c")

    def test_acquire_waits_for_replacement(self):
        # Run the actual direct present and acquire bodies with a deterministic
        # simulated queue. Ticket numbers and GPU fence values differ on purpose.
        source = (CLASSIC / "hle_nvn.c").read_text()
        first = source.index("pthread_mutex_lock(&direct_present_mu);", source.index("const uint64_t ticket = mtl_present"))
        last = source.index("\n", source.index("pthread_mutex_unlock(&direct_present_mu);", first))
        present = source[first:last]
        first = source.index("uint64_t image_fence = UINT64_MAX;")
        acquire = source[first:source.index("if (!g_fs_start)", first)]
        self.run_c(r"""
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
typedef struct { uint64_t serial; } tex_t;
typedef struct { int fenced; uint64_t fence; } sync_t;
typedef struct { uint64_t ticket[4], successor[4]; int last_pres; tex_t *tex[4]; } win_t;
#define CTX(x) (x)
static int queued, waited;
static uint64_t g_pq_wait_ns, blocked;
static _Atomic uint64_t g_newer_acquire, g_exact_acquire;
static pthread_mutex_t direct_present_mu = PTHREAD_MUTEX_INITIALIZER;
static int oot_queue_on(void) { return queued; }
static uint64_t now_ns(void) { return 0; }
static void nvn_queue_present_release(uint64_t t) {}
static void mtl_present_wait(uint64_t t) { waited = 1; }
static int mtl_present_read_completed(uint64_t tk, uint64_t ser) {
    assert(waited);
    return tk > 0 && ser == 5;
}
static uint64_t nvn_queue_present_wait(uint64_t tk, uint64_t ser) { return 30; }
static void nvn_sync_release(sync_t *s) {}
static uint64_t mtl_last_fence(void) { return 50; }
static uint64_t mtl_completed_fence(void) { return 35; }
static int mtl_wait_acq(uint64_t fence, uint64_t timeout) { blocked = fence; return 1; }
static win_t win;
static void publish(int idx, uint64_t producer, uint64_t ticket) {
    win_t *o = &win;
    """ + present + r"""
}
static uint64_t acquire(int i, int synced, uint64_t serial) {
    int *idx = &i;
    tex_t tex = {serial};
    win_t *o = &win;
    sync_t out = {0}, *s = synced ? &out : NULL;
    win.tex[i] = &tex;
    waited = 0;
    """ + acquire + r"""
    if (s) assert(out.fenced == 2);
    return out.fence;
}
int main(void) {
    unsetenv("DM_NVN_IMAGE_ACQUIRE");
    unsetenv("DM_NVN_OOT_IMAGE_ACQUIRE");
    publish(0, 20, 1);
    publish(1, 30, 2);
    publish(2, 40, 3);
    assert(acquire(0, 1, 5) == 50);
    setenv("DM_NVN_IMAGE_ACQUIRE", "1", 1);
    assert(acquire(0, 1, 5) == 30);
    assert(acquire(1, 1, 5) == 40);
    assert(acquire(2, 1, 5) == 50);
    assert(acquire(3, 1, 5) == 50);
    assert(acquire(0, 1, 6) == 50);
    acquire(1, 0, 5);
    assert(blocked == 40);
    publish(0, 48, 4);
    assert(acquire(2, 1, 5) == 48);
    assert(acquire(0, 1, 5) == 50);
    publish(1, 49, 0);
    assert(acquire(0, 1, 5) == 50);
    publish(0, 49, 5);
    publish(0, 50, 6);
    assert(acquire(0, 1, 5) == 50);
    queued = 1;
    assert(acquire(0, 1, 5) == 50);
    publish(0, 50, 7);
    setenv("DM_NVN_OOT_IMAGE_ACQUIRE", "1", 1);
    assert(acquire(0, 1, 5) == 30);
}
""")
