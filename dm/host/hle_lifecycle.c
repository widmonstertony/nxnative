// Host lifecycle: the graceful exit, for SIGTERM (a harness or `kill` ending a run) and oe::ExecuteProgram's hand-over to the next program (hle_oe.c). A player's quit (⌘Q, closing
// the window, exit()) is atexit's, and the iOS app has no termination callback: an iPhone ends the process only through the hand-over or without a word.
// In order: stop the background threads that write state (hlecount, DM_REC, cheats), pause audio, stop the pipeline prewarm and start the archive's write, drain graphics (at most
// EXIT_DRAIN_MS), wait for the archive's write within DM_QUIT_ARCH_MS of the start, the same time a quit gives it, then the continuation (then: execve of the next program) or _exit(0).
// The default action also exits in about 0.08 s (exit code 143); the value of this function is that order, exit code 0, the pipelines the run compiled kept, and the next program.
#include "hle.h"
#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <signal.h>
#include <unistd.h>
void hlecount_flush(void); void dm_rec_finish(void);
__attribute__((weak)) void dm_session_events_end_quit(void) {}   // session_events.c provides the strong definition (t_pso_archive links hle_lifecycle.c alone)
// The drain waits for the NVN calls under way. One that compiles its pipeline can take seconds (a draw waiting in pso_get → arch_capture → MTLCompiler: the stall a harness stops a
// run for with SIGTERM), and before, the exit waited for it and ended at a 1.5 s fallback with nothing written: every SIGTERM run of Ocarina of Time without a window lost 400-500
// pipelines, built again at the next start (PR #2625). The drain runs beside the rest now and is waited for EXIT_DRAIN_MS; the archive's write goes on either way
enum { EXIT_DRAIN_MS = 1500, EXIT_LATE_MS = 500 };
static _Atomic int g_exit_taken;   // the one path that ends the process: the exit itself, or the deadline if the exit is stuck
static void exit_end(void (*then)(void *), void *arg) {
    if (atomic_exchange(&g_exit_taken, 1)) for (;;) pause();   // the other path is ending the process (then may be execve under way: one runs it)
    dm_session_events_end_quit();
    if (then) then(arg);   // returns only if it failed (prog_exec logs why)
    _exit(0);
}
static int ms_left(uint64_t t0, int budget_ms) { int64_t left = budget_ms - (int64_t)((now_ns() - t0) / 1000000); return left > 0 ? (int)left : 0; }
void dm_host_shutdown_then(const char *why, void (*then)(void *), void *arg) {
    static _Atomic int once; if (atomic_exchange(&once, 1)) return;
    uint64_t t0 = now_ns(); LOG("received %s: graceful exit", why);
    // Past every wait below (something else stuck): end the process all the same, and start the next program if the exit has not, so a hand-over does not become a quit
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(DM_QUIT_ARCH_MS + EXIT_LATE_MS) * NSEC_PER_MSEC), dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        LOG("[RED] graceful exit not done in %.1f seconds, exiting at once", (DM_QUIT_ARCH_MS + EXIT_LATE_MS) / 1e3); exit_end(then, arg); });
    hlecount_flush();                               // DM_HLECOUNT: _exit does not run atexit, write a copy here
    dm_rec_finish();                                // DM_REC: the held state and the buffered steps (hle_hid.c)
    dm_cheats_exit();                               // a clean exit: no safe mode for the cheats at the next launch (atexit does not run either)
    dm_audio_suspend(1);
    dm_gfx_quit_begin();                            // no more prewarm compiles; what the pipeline archive holds starts writing now, beside the drain
    dispatch_semaphore_t drained = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{ dm_gfx_suspend(1); dispatch_semaphore_signal(drained); });
    if (dispatch_semaphore_wait(drained, dispatch_time(DISPATCH_TIME_NOW, (int64_t)ms_left(t0, EXIT_DRAIN_MS) * NSEC_PER_MSEC)))
        LOG("[RED] graceful exit: graphics not suspended in %.1f seconds (a draw under way, most often one compiling its pipeline): the pipeline archive is written all the same", EXIT_DRAIN_MS / 1e3);
    dm_gfx_quit(ms_left(t0, DM_QUIT_ARCH_MS));      // what the archive has not written yet, within the time a quit gives it
    LOG("graceful exit done (%.3f s)", (now_ns() - t0) / 1e9);
    exit_end(then, arg);
}
void dm_host_shutdown(const char *why) { dm_host_shutdown_then(why, NULL, NULL); }
void dm_term_install(void) {
    signal(SIGTERM, SIG_IGN);                       // do not take the default action: hand over to the GCD signal source to wrap up on an ordinary thread
    static dispatch_source_t src;
    src = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0));
    dispatch_source_set_event_handler(src, ^{ dm_host_shutdown("SIGTERM"); });
    dispatch_resume(src);
}

#if defined(DM_CLASSIC_SHELF_LIFECYCLE)
#include "save_sync.h"
unsigned dm_guest_pthreads_alive(void);
int dm_gfx_classic_stop_for_shell(uint64_t timeout_ns);
int dm_gfx_classic_can_stop_for_shell(void);
int dm_cheats_stop_for_shell(void);
void dm_gamepad_classic_fence(void);
void dm_haptics_apple_classic_fence(void);
int dm_codec_video_release_drained(void);
int dm_movie_release_drained(void);
int dm_audio_classic_release_outputs(void);
int dm_audren_classic_release(void);
int dm_guest_classic_retire(unsigned budget_ms);
int dm_audren_service_release_thread_metadata(void);
int dm_sf_classic_close_all(void);
int dm_crash_classic_restore(void);
int dm_thread_classic_restore_signals(void);
void dm_audren_request_drain(void);
void dm_audren_service_request_drain(void);
void dm_movie_request_drain(void);
void dm_vsync_stop_all(void);
int dm_guest_gate_release_drained(void);
int dm_loader_classic_release_drained(void);
void dm_host_classic_release_preload(void);
void dm_ue_malloc_classic_release(void);
void dm_fs_teardown(void);
void dm_guest_memory_release(int unmap_as);
int dm_guest_classic_release_handles(void);
void dm_guest_classic_drop_tls_keys(void);
void dm_crash_classic_drop_tls_key(void);

static int g_classic_embedded, g_classic_diagnostic;
void dm_host_classic_set_shelf_owner(void) {
    static const char *const no_return[] = {
#if !defined(DM_OOT_LEGACY_RENDERER)
        "DM_CTL",
#else
        "DM_NVN_OOT_REPLAY_CPU_PROFILE",
#endif
        "DM_KEYS", "DM_REC", "DM_HITCH_DUMP", "DM_FD_LOG",
        "DM_PROBE_POLL", "DM_PROBE_WATCH", "DM_GUEST_SPAWN_TEST",
        "DM_MEMSTAT", "DM_THRCPU", "DM_TEST_KEYRACE",
    };
    g_classic_embedded = 1;
    for (unsigned i = 0; i < sizeof no_return / sizeof no_return[0]; i++)
        if (getenv(no_return[i])) g_classic_diagnostic = 1;
}
int dm_host_classic_embedded(void) { return g_classic_embedded; }
int dm_host_classic_can_return(void) {
    return g_classic_embedded && !g_classic_diagnostic && dm_gfx_classic_can_stop_for_shell();
}

// Audio and video may be the very services that let a guest reach its
// parking boundary. First attempt reversible parking of the game threads;
// stop the host-owned guest workers only after the retirement has committed.
// 0 means the game recovered, -1 means committed but not yet safe to detach.
int dm_host_classic_retire_guest(int budget_ms) {
    if (budget_ms <= 0 || !dm_host_classic_can_return()) return 0;
    uint64_t t0 = now_ns();
    if (!dm_guest_classic_retire((unsigned)budget_ms / 2)) return 0;
    dm_audren_request_drain();
    dm_audren_service_request_drain();
    dm_movie_request_drain();
    while (dm_guest_pthreads_alive()) {
        if (!ms_left(t0, budget_ms)) {
            LOG("[RED] shelf: a committed session still has guest pthreads");
            return -1;
        }
        usleep(1000);
    }
    dm_vsync_stop_all();
    return 1;
}

// The shell must already have closed front-end admissions and retired its
// guest. A successful worker fence is necessary but does not release renderer,
// UIKit or guest memory ownership and does not by itself authorize a return.
int dm_host_classic_fence_for_shell(int budget_ms) {
    if (budget_ms <= 0 || dm_guest_pthreads_alive()) return 0;
    uint64_t t0 = now_ns();
#if defined(DM_OOT_LEGACY_RENDERER)
    int dm_ctl_stop_for_shell(void);
    if (!dm_ctl_stop_for_shell()) return 0;
#endif
    dm_gamepad_classic_fence();
    dm_haptics_apple_classic_fence();
    if (!dm_gfx_classic_stop_for_shell((uint64_t)ms_left(t0, budget_ms) * NSEC_PER_MSEC)) {
        LOG("[RED] shelf: the classic renderer did not quiesce");
        return 0;
    }
    if (!dm_cheats_stop_for_shell()) return 0;
    if (!save_sync_stop_for_shell(ms_left(t0, budget_ms))) {
        LOG("[RED] shelf: a save sync worker still owns this session");
        return 0;
    }
    // Decoders may still own native images after the guest stops; the GPU
    // fence comes first. Movie teardown may close a PCM producer, so leave
    // audio output ownership intact until both media services have finished.
    if (!dm_codec_video_release_drained() || !dm_movie_release_drained()) {
        LOG("[RED] shelf: a decoder still owns this session");
        return 0;
    }
    if (!dm_audio_classic_release_outputs() || !dm_audren_classic_release() ||
        !dm_audren_service_release_thread_metadata() || !dm_sf_classic_close_all()) {
        LOG("[RED] shelf: audio still owns this session");
        return 0;
    }
    if (!dm_thread_classic_restore_signals() || !dm_crash_classic_restore()) {
        LOG("[RED] shelf: process signal ownership could not be restored");
        return 0;
    }
    return 1;
}

// Called after the frontend has acknowledged its background saves, the
// bootstrap pthread has joined and every service has dropped its pointers.
int dm_host_classic_release_for_shell(void) {
    if (dm_guest_pthreads_alive() || !dm_guest_gate_release_drained() ||
        !dm_guest_classic_release_handles()) return 0;
    dm_guest_classic_drop_tls_keys();
    dm_crash_classic_drop_tls_key();
    dm_guest_memory_release(1);
    dm_fs_teardown();
    if (!save_store_release_for_shell()) {
        LOG("[RED] shelf: save store still has an owner");
        return 0;
    }
    dm_ue_malloc_classic_release();
    dm_host_classic_release_preload();
    return dm_loader_classic_release_drained();
}
#endif
