// Ordered texture -> buffer -> compute -> texture replay for the explicitly
// validated R32Uint compute atomic ABI. No CPU readback.
static id<MTLBuffer> g_compute_atomic_buffer;
static id<MTLTexture> g_compute_atomic_texture;
static NvShader *g_compute_atomic_shader;
static uint32_t g_compute_atomic_layout[6];
static int g_compute_atomic_tid;
static uint64_t g_compute_atomic_serial;
static void compute_atomic_prepare(NvShader *shader) {
    if (!shader->compute_atomic) return;
    if (g_compute_atomic_buffer) MDIE("[RED] Unfinished compute atomic shadow");
    rp_end(); if (g_blit) { enc_b_end(g_blit); g_blit=nil; }
    int tid=(int)(S.img[5][shader->compute_atomic_reg]&0xfffff);
    pthread_mutex_lock(&g_rmu);
    void *view=NULL; (void)tex_fast_rid(tid,&view); id<MTLTexture> texture=(__bridge id<MTLTexture>)view;
    NSUInteger bytes=0; uint32_t layout[6];
    int valid=tid>0 && tid<g_ntreg && g_treg[tid].ok && nvn_atomic_2d_layout(texture,layout,&bytes) && texture.storageMode!=MTLStorageModeMemoryless;
    const tex_t *target=valid?&g_treg[tid].t:NULL;
    for(int i=0;valid && i<shader->rf.nb;i++) {
        const nvn_rbind *binding=&shader->rf.b[i]; int other=0;
        if(binding->kind==NVN_RB_IMGA) { valid=binding->aid==shader->compute_atomic_aid && binding->reg==shader->compute_atomic_reg; continue; }
        if(binding->kind==NVN_RB_IMG) other=(int)(S.img[5][binding->reg]&0xfffff);
        else if(binding->kind==NVN_RB_TEX || binding->kind==NVN_RB_TBUF) other=(int)(S.tex[5][binding->reg]&0xfffff);
        if(other>0 && other<g_ntreg && g_treg[other].ok && zero_image_alias(target,&g_treg[other].t)) valid=0;
        if (binding->kind==NVN_RB_CBUF || binding->kind==NVN_RB_UBOP) {
            const p_bind_buf *u=&S.ubo[5][binding->reg]; uint64_t at=(uintptr_t)target->mem,n=target->L.size;
            if(at && u->addr && (at<=u->addr?u->addr-at<n:at-u->addr<u->size)) valid=0;
        }
        if(binding->kind==NVN_RB_SBUFP) {
            const p_bind_buf *u=&S.ssbo[5][binding->reg];
            uint64_t at=(uintptr_t)target->mem,n=target->L.size;
            if(binding->rw || !u->addr || !u->size || u->size>UINT64_MAX-u->addr ||
                !at || !n || (at<=u->addr?u->addr-at<n:at-u->addr<u->size)) valid=0;
        }
    }
    uint64_t serial=valid?g_treg[tid].t.serial:0; pthread_mutex_unlock(&g_rmu);
    if(!valid) MDIE("[RED] Compute atomic image is invalid or aliases another kernel binding (tid=%d)",tid);
    id<MTLBuffer> buffer=[g_dev newBufferWithLength:bytes options:MTLResourceStorageModeShared];
    if(!buffer) MDIE("[RED] Compute atomic shadow allocation failed"); res_add(buffer);
    id<MTLBlitCommandEncoder> encoder=enc_b_begin(g_cb); nvn_zero_image_copy(encoder,texture,buffer,layout,NO); enc_b_end(encoder);
    g_compute_atomic_buffer=buffer;g_compute_atomic_texture=texture;g_compute_atomic_shader=shader;
    g_compute_atomic_tid=tid;g_compute_atomic_serial=serial;memcpy(g_compute_atomic_layout,layout,sizeof layout);args_dirty_all();
}
static void compute_atomic_finish(NvShader *shader) {
    if(!shader->compute_atomic) return;
    if(shader!=g_compute_atomic_shader || !g_compute_atomic_buffer) MDIE("[RED] Compute atomic shadow ownership changed");
    id<MTLBlitCommandEncoder> encoder=enc_b_begin(g_cb);nvn_zero_image_copy(encoder,g_compute_atomic_texture,g_compute_atomic_buffer,g_compute_atomic_layout,YES);enc_b_end(encoder);
    defer_obj_release(g_compute_atomic_buffer);g_compute_atomic_buffer=nil;g_compute_atomic_texture=nil;g_compute_atomic_shader=nil;args_dirty_all();
}
