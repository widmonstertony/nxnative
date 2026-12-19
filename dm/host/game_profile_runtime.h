// A selected profile for an iOS game library. Selection is process-wide and
// happens before any guest module, graphics, or controller state is created.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *build;
    const char *ver;
} dm_display_version;

typedef struct {
    dm_display_version build_modules[64];
    int multi, fps_max, upscaler_n, draw_barriers_game;
    double screen_aspect;
    const char *upscaler_keys, *launch_param;
    const char *id, *name, *romfs_marker, *args, *env, *feedback_snap;
    char embed_ns[3]; // two base36 characters; distinguishes signed guest sections
    uint64_t program_id, mem_reserve, mem_alias, mem_stack, app_pool;
    uint64_t mem_used, sys_resource, stdalloc_cap;
    const char *modules[8];
    size_t nmod;
    dm_display_version display_versions[32];
    size_t display_version_count;
    int mem_map_limit, present_display, core_preempt, alloc_big_align;
    int fps_target, fps_hold, present_snap, pso_mtl4, pad_layout;
    int opmode, perf_boost, tex_flush_upload, render_cond, tex_dirty_upload;
    int tex_dyn_slots, gpu_ts_segment, vconv_range;
    const char *ue_fps_cvar;
    int ue_texture_pool, enc_thread, shader_key_skip_off, shader_key_skip_len;
    int shared_font_ttf; // -1: SDK/import default
    int nvn_api_major, nvn_api_minor; // -1: SDK default
    uint64_t mem_alias_align;
    uint64_t snowdrop_large;
    uint64_t snowdrop_512k;
    uint64_t snowdrop_64k;
    int mem_39bit;
    int fps_target_mac;
    int family_compress;
    int tex_bc_cpu;
    int nvn_prefetch;
    int invalidate_wait;
    int tfx_depth_reversed;
    int tfx_view_stage;
    int tfx_view_slot;
    int tfx_view_size;
    int tfx_view_vp;
    int tfx_view_rows;
    int tfx_view_prev;
    int tfx_cut_inv;
    int tfx_glow;
    int tfx_glow_stage;
    int tfx_glow_slot;
    int tfx_jitter;
    int tfx_jit_p;
    int tfx_jit_view;
    int tfx_jit_view_len;
    int tfx_jit_size;
    const char *tfx_compose;
    const char *present_upscale;
    float tfx_cut_dist;
    float tfx_cut_deg;
} dm_game_profile;

const dm_game_profile *dm_profile_list(size_t *count);
const dm_game_profile *dm_profile_find(const char *title_id);
int dm_profile_select(const char *title_id); // only before host initialization
const dm_game_profile *dm_profile_current(void);

// Only the shell, after independent-engine teardown; never reset a running shared host.
int dm_profile_release_selection(const dm_game_profile *expected);
