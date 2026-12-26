// Adapted from the classic NVN fence for the Ocarina queue and frame generator.
#if !DM_HAVE_METAL_DISPLAY_LINK && defined(DM_CLASSIC_SHELF_LIFECYCLE)
static uint64_t classic_gpu_time_left(uint64_t deadline) {
    uint64_t now = now_ns();
    return deadline > now ? deadline - now : 0;
}
static void classic_present_wait(uint64_t left) {
    struct timespec remaining = { (time_t)(left / NSEC_PER_SEC), (long)(left % NSEC_PER_SEC) };
    pthread_cond_timedwait_relative_np(&g_pq_cv, &g_pq_mu, &remaining);
}
// Only one exit coordinator calls this, after the guest renderer stopped.
static int classic_present_stop(uint64_t deadline) {
    pthread_mutex_lock(&g_pq_mu);
    g_classic_worker_stop = 1;
    atomic_store(&g_present_discard, 1);
    pthread_cond_broadcast(&g_pq_cv);
    while ((g_classic_worker_started && !g_classic_worker_done) || g_pq_inflight || g_classic_pending) {
        uint64_t left = classic_gpu_time_left(deadline);
        if (!left) { pthread_mutex_unlock(&g_pq_mu); return 0; }
        classic_present_wait(left);
    }
    int started = g_classic_worker_started;
    g_pq_read = g_pq_done = g_pq_in;
    pthread_mutex_unlock(&g_pq_mu);
    if (started && pthread_join(g_classic_worker, NULL)) return 0;
    g_classic_worker_started = 0;
    return 1;
}

// Stop-time destruction is separate from per-frame eviction: nothing here
// should enqueue another GPU operation or put an object on a deferred list.
static void classic_table_dispose(nvn_hmap *map, void (*release_value)(void *)) {
    nvn_hm_clear(map, release_value);
    free(map->keys); free(map->vals);
    map->keys = NULL; map->vals = NULL; map->cap = 0;
}

// A table can own every texture in a scene, and raw address maps retain
// the no-copy guest buffers. Clear the ARC owners before the launcher
// resets the framework's writable segments and before guest unmapping.
static void classic_drop_descriptor_owners(void) {
    for (unsigned i = 0; i < sizeof g_legacy_pool_snapshots / sizeof *g_legacy_pool_snapshots; ++i)
        g_legacy_pool_snapshots[i] = (legacy_pool_snapshot){0};
    for (unsigned i = 0; i < sizeof g_oot_retired_descriptor_tables / sizeof *g_oot_retired_descriptor_tables; ++i)
        g_oot_retired_descriptor_tables[i].buffer = nil;
    for (unsigned i = 0; i < sizeof g_oot_map_windows / sizeof *g_oot_map_windows; ++i) {
        g_oot_map_windows[i].source = nil;
        g_oot_map_windows[i].map = nil;
    }
    g_pool_ref_tables = nil;
    g_legacy_pool_feedback = nil;
    g_oot_raw_map = g_oot_raw_v2_map = g_oot_material_raw_map = nil;
    g_oot_raw_pools = g_oot_raw_v2_pools = nil;
    g_oot_raw_pool_vector = g_oot_raw_v2_pool_vector = g_oot_raw_row_buffers = nil;
    g_oot_foliage_complete_map = g_oot_foliage_encoding_map = g_oot_resident_map = nil;
    oot_raw_log_free = nil;
    g_oot_first_heap_list = nil; g_oot_selected_heaps = nil;
    g_asset_heaps = nil;
    g_up_sources = nil;
}

static void classic_drop_registered_resources(void) {
    // No descriptor registry can be read after the submit & callback fence.
    for (int i = 0; i < g_ntreg; i++) {
        oot_drop_dense_alias(&g_treg[i]);
        if (g_treg[i].view) CFRelease(g_treg[i].view);
        if (g_treg[i].alt) CFRelease(g_treg[i].alt);
        if (g_treg[i].ar) CFRelease(g_treg[i].ar);
    }
    free(g_treg); g_treg = NULL; g_ntreg = 0;
    for (int i = 0; i < g_nsreg; i++) {
        if (g_sview[i]) CFRelease(g_sview[i]);
        if (g_sview_w[i]) CFRelease(g_sview_w[i]);
    }
    free(g_sreg); g_sreg = NULL; free(g_sreg_ok); g_sreg_ok = NULL;
    free(g_sview); g_sview = NULL; free(g_srid); g_srid = NULL;
    free(g_sview_w); g_sview_w = NULL; free(g_srid_w); g_srid_w = NULL;
    free(g_sbk); g_sbk = NULL; g_nsreg = 0;
    if (g_alias_set) { CFRelease(g_alias_set); g_alias_set = NULL; }
    classic_table_dispose(&g_by_serial, hm_rel);
    classic_table_dispose(&g_alias, hm_rel);
    classic_table_dispose(&g_ghost, hm_rel);
    // These two sets hold marker integers, never CF objects.
    classic_table_dispose(&g_tex_live, NULL);
    classic_table_dispose(&g_use_seen, NULL);

    for (int i = 0; i < PSO_PEND_MAX; i++) {
        g_pp[i].ps = nil;
        g_pp[i].used = g_pp[i].done = 0;
    }
    classic_table_dispose(&g_pso, hm_rel);
    classic_table_dispose(&g_dss, hm_rel);
    classic_table_dispose(&g_pso_fail, hm_rel);
    classic_table_dispose(&g_cps, hm_rel);

    // Drop these references before any teardown path unmaps guest memory.
    // pool_ent.buf is non-owning; g_keep is its actual ARC owner.
    g_deferred = nil;
    g_keep = nil; g_dead_pools = nil;
    free(g_pools); g_pools = NULL; g_npool = g_cap = 0;
    if (g_cpu_tex) { CFRelease(g_cpu_tex); g_cpu_tex = NULL; }
    free(g_pidx); g_pidx = NULL; g_pidx_cap = g_pidx_ok = 0; g_plast = -1;

    g_shmap = nil; g_msl_dir = nil; g_shcache = nil;
    g_builtin = nil; g_builtin_lib = nil;
    g_c1_banks = nil; g_c1_full = nil;
    g_bf_fn_cache = nil; g_bf_lib_cache = nil; g_pso_fsfn = nil;
    g_warm_items = nil;
    if (g_use_f) { fclose(g_use_f); g_use_f = NULL; }
    if (g_pg_f) { fclose(g_pg_f); g_pg_f = NULL; }
    if (g_pso_record) { fclose(g_pso_record); g_pso_record = NULL; }
}

// These buffers are not registered through a guest NVN handle. Releasing
// only the descriptor tables leaves arena, upload and frame history storage
// attached to the old game even after the final draw has completed.
static void classic_drop_working_resources(void) {
    up_cpu_drop();
    g_sub_samplers = nil; g_sub_sample_notes = nil;
    g_cur_arena = nil; g_arenas = nil; g_sub_arenas = nil;
    g_ubs_buf = nil;
    g_up_texs = nil; g_up_keep = nil; g_up_pblock = nil; g_up_block = nil;
    for (unsigned i = 0; i < sizeof g_up_slot_blk / sizeof g_up_slot_blk[0]; i++) g_up_slot_blk[i] = nil;
    free(g_up_blits); g_up_blits = NULL; g_nup_blits = g_up_blitcap = 0;
    free(g_up_decs); g_up_decs = NULL; g_nup_decs = g_up_deccap = 0;
    free(g_up_asts); g_up_asts = NULL; g_nup_asts = g_up_astcap = 0;

    vis_clear();
    free(g_vs); g_vs = NULL; g_vscap = 0;
    for (unsigned i = 0; i < sizeof g_vis_ring / sizeof g_vis_ring[0]; i++) g_vis_ring[i] = nil;
    g_vis = nil; g_vis_n = 0;
    // post ops in the completed submission were copied into its callback;
    // g_post now contains old, non-owning copies of those entries.
    free(g_post); g_post = NULL; g_npost = g_postcap = 0;
    for (unsigned i = 0; i < PG_RING; i++) g_pg_buf[i] = nil;
    free(g_pg_pass); g_pg_pass = NULL; g_pg_np = g_pg_cap = 0;

    for (unsigned i = 0; i < ALLOC_MAX; i++) g_za_atomic_ring[i] = nil;
    g_za_atomic_pending_buf = nil; g_za_atomic_pending_tex = nil;
    g_za_diag_atomic = nil; g_za_diag_out = nil; g_za_diag_src = nil;
    for (unsigned i = 0; i < sizeof g_fb_use / sizeof g_fb_use[0]; i++) { g_fb_use[i] = nil; g_fb_src[i] = nil; }
    for (unsigned i = 0; i < sizeof g_ms_att / sizeof g_ms_att[0]; i++) g_ms_att[i] = nil;
    for (unsigned i = 0; i < sizeof g_ts_att / sizeof g_ts_att[0]; i++) g_ts_att[i] = nil;
    for (int i = 0; i < g_nfzs; i++) free(g_fzs[i].S_);
    g_nfzs = 0;
    g_rt.ldr = g_rt.pl468 = g_rt.pl469 = nil;
    g_rt.ds = g_rt.hdr = g_rt.pds = g_rt.phdr = nil;
    g_rx_stv = nil; g_rx_stv_src = nil;
    for (unsigned i = 0; i < 6; i++) g_present_uv[i] = nil;
    for (unsigned i = 0; i < 3; i++) { g_bloomq_const[i] = nil; g_rx_const[i] = nil; }
    g_rx_pso1 = nil; g_rx_dss = nil;
    g_bloomq_samp = nil; g_bloomq_pso = nil; g_bloomq_view = nil;
    g_blit_pso = nil; g_blit_samp = nil;
    g_quad_ib = nil; g_fan_ib = nil; g_pass_order_fence = nil;
    g_safe_indirect_fence = nil; g_enc_pso = nil; g_enc_dss = nil;
    g_lp = nil; g_td_list = nil; g_diag_c0_cache = nil; g_l3_gpu_leaks = nil;
    for (unsigned i = 0; i < PQ; ++i) g_pq[i] = (pq_item){0};
}

// The caller has stopped guest submits and detached the UIKit display link.
// Fence the queue even if a submission had no host callback of its own.
int mtl_classic_gpu_stop(uint64_t timeout_ns) {
    uint64_t deadline = now_ns() + MIN(timeout_ns, INT64_MAX);
    if (!mtl_classic_compile_stop(classic_gpu_time_left(deadline))) return 0;
    // Pipeline learning uses a separate serial queue. No new producers remain
    // once replay and compilation stop. Finish complete rows before unloading.
    if (g_lps_group && dispatch_group_wait(g_lps_group,
            dispatch_time(DISPATCH_TIME_NOW, (int64_t)classic_gpu_time_left(deadline)))) return 0;
    if (g_lps_fd >= 0) { close(g_lps_fd); g_lps_fd = -1; }
    g_lps_seen = nil;
    g_lps_bytes = g_lps_checked = 0;
    if (!classic_present_stop(deadline)) return 0;
    // These must have closed on their owning thread. In particular, popping
    // the replay's autorelease pool here would be invalid on this worker.
    if (g_sub_pool || g_cb || g_enc || g_blit || g_up_cb || g_up_ce || atomic_load(&g_sub_active)) return 0;
    dispatch_group_t pending = classic_gpu_callbacks();
    __block MTLCommandBufferStatus fence_status = MTLCommandBufferStatusCompleted;
    if (g_q) {
        id<MTLCommandBuffer> fence = [g_q commandBuffer];
        if (!fence) return 0;
        [fence addCompletedHandler:classic_track_command(^(id<MTLCommandBuffer> completed) { fence_status = completed.status; })];
        [fence commit];
    }
    if (dispatch_group_wait(pending, dispatch_time(DISPATCH_TIME_NOW, (int64_t)classic_gpu_time_left(deadline)))) return 0;
    if (fence_status != MTLCommandBufferStatusCompleted || atomic_load(&g_up_pending)) return 0;
    if (!nvn_cache_stop_for_shell(classic_gpu_time_left(deadline))) return 0;
    void nq_release_stopped(void);
    nq_release_stopped();
    uint64_t before = g_dev.currentAllocatedSize;
    classic_drop_descriptor_owners();
    classic_drop_working_resources();
    oot_mesh_vertices = oot_mesh_indices = nil;
    oot_foliage_vertices = oot_foliage_indices = nil;
    g_oot_foliage_launch_vertices = g_oot_foliage_launch_indices = nil;
    g_geo_index_buffer = g_geo_argument_buffer = nil;
    for (unsigned i = 0; i < 8; ++i) g_ms_att[i] = g_ts_att[i] = nil;
    for (unsigned i = 0; i < PG_RING; ++i) g_pg_prior[i] = nil;
    g_pg_segment_buffer = nil;
#ifdef DM_CLASSIC_FRAMEGEN
    oot_fg_release();
#else
    for (int i = 0; i < OOT_FG_RING; i++) g_oot_fg_ring[i] = (oot_fg_slot){0};
#endif
    for (int i = 0; i < OOT_FG_LEVELS; i++) g_oot_fgw_mv[i] = nil;
    for (int i = 0; i < 8; i++) g_oot_fgw_ps[i] = nil;
    g_oot_fgw_mvt = g_oot_fgw_mvf = g_oot_fgw_conf = g_oot_fgw_mvp = g_oot_fgw_msel = nil;
    g_oot_mesh_raster_vertices = g_oot_color_pointer_buffer = nil;
    g_oot_spatial_input = g_oot_spatial_raw = nil;
    for (int i = 0; i < 32; i++) g_oot_scan_bound[i] = nil;
    g_border_mask_samplers = nil;
    classic_drop_registered_resources();
    g_res_objects = nil; g_up_lost = nil; g_up_old = nil;
    free(g_legacy_buffers); g_legacy_buffers = NULL; g_legacy_count = g_legacy_capacity = 0;
    g_ev = nil; g_q = nil;
    MLOG("Ocarina shelf: Metal allocations before release %llu MiB, after %llu MiB",
         (unsigned long long)(before >> 20), (unsigned long long)(g_dev.currentAllocatedSize >> 20));
    g_dev = nil;
    return 1;
}
#endif
