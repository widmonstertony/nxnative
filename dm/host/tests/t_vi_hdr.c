// NN VI forwards the renderer's HDR status and rate-limits changing metadata.
#include "../../gfx/hle_vi.c"
#include <assert.h>

extern int t_front_hdr, t_front_peak, t_hdr_requested, t_hdr_lines;
extern char t_last_line[512];

// hle_vi.c's other dependencies (the frame history, the buffer size query), unused here
uint64_t dm_nvn_frame_count(void) { return 0; }
void mtl_present_progress(uint64_t *q, uint64_t *d) { *q = *d = 0; }
double mtl_presented_time(uint64_t n) { (void)n; return 0; }
void mtl_present_layer(uint32_t w, uint32_t h) { (void)w; (void)h; }
uint64_t guest_ns(void) { return 0; }
static uint64_t test_ns = 1;
uint64_t now_ns(void) { return test_ns; }
int dm_sdk_ounce(void) { return 0; }
int dm_opmode(void) { return 0; }

int main(void) {
    uint8_t on; uint32_t fmt; uint16_t peak, white;
    assert(h_vi_HdrStatus(&on, &fmt, &peak, &g_display) == RES_OK);
    assert(!on && !fmt && !peak && !t_hdr_lines);
    t_hdr_requested = 2; t_front_hdr = 1; t_front_peak = 1000;
    assert(h_vi_HdrStatus(&on, &fmt, &peak, &g_display) == RES_OK);
    assert(on && fmt == 1 && peak == 1000 && t_hdr_lines == 1);
    assert(h_vi_PaperWhite(&white, &g_display) == RES_OK && white == 203);
    assert(h_vi_HdrGamut(&g_layer, 1) == RES_OK);
    assert(h_vi_HdrGamut(&g_layer, 2) == RES_OK && t_hdr_lines == 2);
    test_ns += 1000000000ull;
    assert(h_vi_HdrGamut(&g_layer, 2) == RES_OK && t_hdr_lines == 3);
    assert(strstr(t_last_line, "gamut 2"));
    puts("VI HDR status and metadata logging passed");
    return 0;
}
