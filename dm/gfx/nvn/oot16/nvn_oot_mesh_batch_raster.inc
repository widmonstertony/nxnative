enum { oot_batch_draw_limit = 8, oot_batch_event_limit = 48 };
typedef enum { oot_batch_draw, oot_batch_report, oot_batch_reset } oot_batch_event_kind;
typedef struct {
    oot_batch_event_kind kind;
    unsigned index;
    uint64_t address;
} oot_batch_event;
typedef struct {
    typeof(S) state;
    NvProg *program;
    id<MTLBuffer> vertices, indices, arguments;
    size_t offset, length;
    p_scissor scissor;
    int has_scissor;
} oot_batch_raster;
static oot_batch_raster g_oot_batch_raster[oot_batch_draw_limit];
static oot_batch_event g_oot_batch_events[oot_batch_event_limit];
static unsigned g_oot_batch_draws, g_oot_batch_event_count;
static bool g_oot_batch_flushing, g_oot_batch_share_compute;
static id<MTLComputeCommandEncoder> g_oot_batch_compute;
static unsigned g_oot_batch_completed, g_oot_batch_passes, g_oot_batch_combined;
static id<MTLBuffer> g_oot_batch_vertices[oot_batch_draw_limit], g_oot_batch_indices[oot_batch_draw_limit];

static void oot_batch_flush(void) {
    if (!g_oot_batch_draws || g_oot_batch_flushing) return;
    g_oot_batch_flushing = true;
    if (g_oot_batch_compute) {
        enc_c_end(g_oot_batch_compute);
        g_oot_batch_compute = nil;
    }
    const uint64_t pass_before = g_pass.serial, draws_before = g_stat_draw;
    typeof(S) state = S;
    p_scissor scissor = R.sc;
    int has_scissor = R.has_sc, skip = g_rc_skip;
    const uint8_t *next = g_exec_next;
    g_exec_next = NULL;
    for (unsigned i = 0; i < g_oot_batch_event_count; ++i) {
        const oot_batch_event *event = &g_oot_batch_events[i];
        switch (event->kind) {
        case oot_batch_draw: {
            oot_batch_raster *entry = &g_oot_batch_raster[event->index];
            S = entry->state;
            R.sc = entry->scissor;
            R.has_sc = entry->has_scissor;
            g_rc_skip = 0;
            g_geo_program = entry->program;
            g_geo_argument_buffer = entry->arguments;
            g_geo_argument_offset = entry->offset;
            g_geo_index_buffer = entry->indices;
            g_geo_index_offset = 0;
            g_geo_index_length = entry->length;
            g_oot_mesh_raster_vertices = entry->vertices;
            args_dirty_all();
            g_pso_dirty = 1;
            p_draw triangles = {.prim=4, .count=3, .instances=1};
            draw(&triangles, NULL);
            g_oot_mesh_raster_vertices = nil;
            g_geo_program = nil;
            g_geo_index_buffer = g_geo_argument_buffer = nil;
            *entry = (oot_batch_raster){0};
            break;
        }
        case oot_batch_report:
            g_cnt_report[NVN_COUNTER_TYPE_SAMPLES_PASSED & 31]++;
            if (DM_GAME_RENDER_COND) rc_note(event->address, 2);
            post((post_op){3, NULL, 0, 0, event->address, NVN_COUNTER_TYPE_SAMPLES_PASSED, vis_snapshot()});
            g_vis_cur = -1;
            break;
        case oot_batch_reset:
            g_cnt_reset[NVN_COUNTER_TYPE_SAMPLES_PASSED & 31]++;
#ifdef NVN_RT_RANGE_TEST
            rr_reset();
#endif
            g_vis_on = g_vis_counting = 1;
            vis_clear();
            break;
        }
    }
    S = state;
    R.sc = scissor;
    R.has_sc = has_scissor;
    g_rc_skip = skip;
    g_exec_next = next;
    args_dirty_all();
    g_pso_dirty = 1;
    g_dss_dirty = 1;
    const unsigned rendered = (unsigned)(g_stat_draw - draws_before);
    const unsigned passes = (unsigned)(g_pass.serial - pass_before);
    g_oot_batch_passes += passes;
    g_oot_batch_completed += rendered;
    if (rendered > passes) {
        g_oot_batch_combined += rendered - passes;
        static unsigned logs;
        if (logs++ < 8)
            MLOG("Ocarina used %u render encoders for %u staged mesh draws and %u ordered commands",
                 passes, rendered, g_oot_batch_event_count);
    }
    g_oot_batch_event_count = g_oot_batch_draws = 0;
    g_oot_batch_flushing = false;
}

static bool oot_batch_input_shader(NvShader *shader, bool fragment) {
    if (!shader) return fragment;
    if (shader->rf.pool) return false;
    for (int i = 0; i < shader->rf.nb; ++i) {
        const nvn_rbind *binding = &shader->rf.b[i];
        if (binding->rw) return false;
        switch(binding->kind) {
        case NVN_RB_CBUF: case NVN_RB_C1: case NVN_RB_SUPPORT: case NVN_RB_DRV0:
        case NVN_RB_CBSIZE: case NVN_RB_SBLEN:
            break;
        case NVN_RB_SBUFP:
            break;
        case NVN_RB_GMEM:
            if (!fragment) break;
            return false;
        case NVN_RB_TEX: case NVN_RB_SAMP: case NVN_RB_SAMPT: case NVN_RB_SAMPI: case NVN_RB_BORDER:
            if (fragment) break;
            return false;
        default:
            return false;
        }
    }
    return true;
}

static bool oot_batch_attachment_may_alias(const tex_t *sample, const tex_t *depth) {
    if (sample->serial == depth->serial) return true;
    if (!sample->pool || sample->pool != depth->pool) return false;
    if (!sample->L.size || !depth->L.size ||
        sample->off > UINT64_MAX - sample->L.size || depth->off > UINT64_MAX - depth->L.size)
        return true;
    return sample->off < depth->off + depth->L.size && depth->off < sample->off + sample->L.size;
}

static bool oot_batch_scalar_attachment_alias(NvShader *fragment) {
    bool alias = false;
    pthread_mutex_lock(&g_rmu);
    for (int i = 0; i < fragment->rf.nb; ++i) {
        const nvn_rbind *binding = &fragment->rf.b[i];
        if (binding->kind != NVN_RB_TEX || binding->reg >= NTEX) continue;
        const unsigned tid = S.tex[1][binding->reg] & 0xfffff;
        if (tid && tid < (unsigned)g_ntreg && g_treg[tid].ok &&
            ((R.rt.depth && oot_batch_attachment_may_alias(&g_treg[tid].t, R.rt.depth)) ||
             (R.rt.n && R.rt.color[0] && oot_batch_attachment_may_alias(&g_treg[tid].t, R.rt.color[0])))) {
            alias = true;
            break;
        }
    }
    pthread_mutex_unlock(&g_rmu);
    return alias;
}

static bool oot_batch_private_attachment(const tex_t *target) {
    if (!target || target->d.target != NVN_TEXTURE_TARGET_2D ||
        (target->d.flags & (NVN_TEXTURE_FLAGS_LINEAR | NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET |
                           NVN_TEXTURE_FLAGS_SPARSE)))
        return false;
    id owner = tex_get(target->serial);
    if (![owner conformsToProtocol:@protocol(MTLTexture)]) return false;
    id<MTLTexture> texture = owner;
    return texture.storageMode == MTLStorageModePrivate && texture.sampleCount == 1 &&
        !texture.parentTexture && !texture.buffer;
}

// A dynamic table may reference an attachment even if no scalar slot does.
// These pairs use scalar textures and read-only compute inputs. Their render
// targets have independent Metal storage, outside the task and mesh pools.
static bool oot_batch_candidate(const p_draw *command, NvProg *program) {
    static uint64_t checked_frame = UINT64_MAX;
    static bool enabled;
    if (!oot_raw_game()) return false;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (checked_frame != frame) {
        if (checked_frame != UINT64_MAX && checked_frame / 300 != frame / 300 && g_oot_batch_completed) {
            MLOG("Ocarina mesh staging through frame %llu: %u draws, %u render encoders, %u shared continuations",
                 (unsigned long long)checked_frame, g_oot_batch_completed, g_oot_batch_passes, g_oot_batch_combined);
            g_oot_batch_completed = g_oot_batch_passes = g_oot_batch_combined = 0;
        }
        checked_frame = frame;
        const char *value = getenv("DM_NVN_OOT_BATCH_MESH_RASTER");
        g_oot_batch_share_compute = value && !strcmp(value, "2");
        enabled = g_oot_batch_share_compute || (value && !strcmp(value, "1"));
    }
    if (!enabled || g_oot_batch_flushing || passdump() || tbdr_on() ||
        !command || command->prim != DM_PRIM_MESH_TASKS || command->ind ||
        command->count <= 0 || command->count > 32 || command->first < 0 ||
        !R.has_rt || R.rt.n > 1 || (R.rt.n && !R.rt.color[0]) || !R.rt.depth ||
        (R.rt.n && R.clear_c[0]) || R.clear_d || R.clear_s || slice_target_count() > 1 ||
        S.tf_on || S.rast_discard || !S.ds.dt || S.ds.st || !program || g_geo_program)
        return false;
    NvShader *task = program->sh[3], *mesh = program->sh[4], *fragment = program->sh[1];
    if (!task || !mesh || !fragment || strncmp(task->key, "a5288d0a6c4971fd", 16))
        return false;
    const bool depth = S.ds.dw && !(S.chmask.mask & 15) &&
        (!strncmp(mesh->key, "d4171cf9adf0504b", 16) || !strncmp(mesh->key, "e8c667282ba7bd9b", 16)) &&
        (!strncmp(fragment->key, "80d2f2ff9f9882b8", 16) || !strncmp(fragment->key, "ea1bf96b72e72476", 16));
    const bool color = !S.ds.dw && (S.chmask.mask & 15) && !(S.color.blend_en & 1) &&
        (!strncmp(mesh->key, "3439aaa071d868ae", 16) || !strncmp(mesh->key, "65d281ec666939bc", 16) ||
         !strncmp(mesh->key, "faff48966ce047d8", 16) || !strncmp(mesh->key, "f81c2abf8d1249a9", 16) ||
         !strncmp(mesh->key, "e842ebc3779d1d1a", 16)) &&
        (!strncmp(fragment->key, "bd09ab5fc4fd7680", 16) ||
         !strncmp(fragment->key, "7b0a886903a664b2", 16) ||
         !strncmp(fragment->key, "18c83d4babb62666", 16) ||
         !strncmp(fragment->key, "c7134b77a6f0dac5", 16));
    return (depth || color) && (!R.rt.n || oot_batch_private_attachment(R.rt.color[0])) &&
        oot_batch_private_attachment(R.rt.depth) &&
        oot_batch_input_shader(task, false) && oot_batch_input_shader(mesh, false) &&
        oot_batch_input_shader(fragment, true) && !oot_batch_scalar_attachment_alias(fragment);
}

static bool oot_batch_before_op(uint16_t opcode, const void *argument) {
    if (!g_oot_batch_draws || g_oot_batch_flushing) return false;
    switch (opcode) {
    case OP_BEGIN: case OP_JUMP: case OP_CALL:
    case OP_SCISSOR: case OP_BIND_PROGRAM: case OP_BIND_STATE: case OP_BIND_VATTR:
    case OP_BIND_VSTREAM: case OP_BIND_VBUF: case OP_BIND_VBUF1:
    case OP_BIND_UBO: case OP_BIND_UBO_SMALL: case OP_BIND_SSBO: case OP_BIND_TEX: case OP_BIND_TEX1:
    case OP_BIND_SAMP: case OP_BIND_IMG: case OP_STENCIL:
    case OP_POLY_OFFSET: case OP_VIEWPORTS: case OP_DEPTH_RANGE: case OP_DEPTH_CLAMP:
    case OP_PRIM_RESTART: case OP_BLEND_COLOR: case OP_PUSH_CONST: case OP_COPY_STRIDE:
    case OP_DRAW:
        return false;
    case OP_DRAW_IDX:
        if (g_rc_skip) return false;
        break;
    case OP_END:
        if (g_ret_n) return false;
        break;
    case OP_RENDER_COND: {
        const p_render_cond *condition = argument;
        if (condition->mode >= 2) return false;
        if (condition->addr > UINT64_MAX - 24) break;
        for (unsigned i = 0; i < g_oot_batch_event_count; ++i) {
            const oot_batch_event *event = &g_oot_batch_events[i];
            if (event->kind == oot_batch_report && event->address < condition->addr + 24 &&
                condition->addr < event->address + 16) {
                oot_batch_flush();
                break;
            }
        }
        return false;
    }
    case OP_REPORT_COUNTER: case OP_RESET_COUNTER: {
        uint64_t kind, address = 0;
        memcpy(&kind, argument, sizeof kind);
        if (kind != NVN_COUNTER_TYPE_SAMPLES_PASSED ||
            g_oot_batch_event_count == oot_batch_event_limit) break;
        if (opcode == OP_REPORT_COUNTER) {
            memcpy(&address, (const uint8_t *)argument + sizeof kind, sizeof address);
            if (!address || address > UINT64_MAX - 16) break;
        }
        g_oot_batch_events[g_oot_batch_event_count++] = (oot_batch_event){
            .kind = opcode == OP_REPORT_COUNTER ? oot_batch_report : oot_batch_reset, .address = address};
        return true;
    }
    default:
        break;
    }
    oot_batch_flush();
    return false;
}
