// Classic SDR presenter. Both iOS front ends share the same callback slot.
static uint64_t g_grab_token;
void mtl_grab_next_present(void (^cb)(CGImageRef img)) { pthread_mutex_lock(&g_shotq_mu); g_grab_cb = [cb copy]; g_grab_token++; pthread_mutex_unlock(&g_shotq_mu); }
uint64_t dm_gfx_capture_next(void (*cb)(void *cgimage, void *ctx), void *ctx) {
    if (!cb) return 0;
    pthread_mutex_lock(&g_shotq_mu);
    uint64_t tok = ++g_grab_token;
    g_grab_cb = [^(CGImageRef img) { cb((void *)img, ctx); } copy];
    pthread_mutex_unlock(&g_shotq_mu);
    return tok;
}
void dm_gfx_capture_cancel(uint64_t token) {
    if (!token) return;
    pthread_mutex_lock(&g_shotq_mu);
    if (g_grab_token == token) g_grab_cb = nil;
    pthread_mutex_unlock(&g_shotq_mu);
}
void mtl_present_edr(float potential, float live) { (void)potential; (void)live; }
