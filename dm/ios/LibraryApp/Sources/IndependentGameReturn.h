// Single-game engine side of the independent library return callback.
// Included only by the game glue and the lifecycle test.
#pragma once
#import "DmQuitText.h"
DM_EXPORT const int dm_glue_shell_lifecycle = 1;
static void (*shelf_returned)(void *);
static void *shelf_context;
static pthread_t shelf_game_thread;
static BOOL shelf_started;
enum { SHELF_IDLE, SHELF_RETIRING, SHELF_COMMITTED };
static int shelf_state;

int dm_host_classic_can_return(void);
int dm_host_classic_retire_guest(int budget_ms);
int dm_host_classic_fence_for_shell(int budget_ms);
int dm_host_classic_release_for_shell(void);
int front_ios_classic_close_admission(void);
int front_ios_classic_wait_save_tasks(uint64_t timeout_ns);
void front_ios_classic_release_views(void);

DM_EXPORT void dm_glue_set_return(void (*returned)(void *), void *context) {
    shelf_returned = returned;
    shelf_context = context;
}

BOOL front_ios_classic_can_request_return(void) {
    return shelf_returned && dm_host_classic_can_return();
}

// Main only. A refusal before retirement leaves the running game intact.
// Once committed, hold the shelf closed unless every owner has acknowledged.
void front_ios_classic_request_return(void (^status)(NSString *, BOOL)) {
    if (!NSThread.isMainThread || !shelf_started || !front_ios_classic_can_request_return() ||
        shelf_state != SHELF_IDLE) {
        status(dm_shelf_status(DM_RETURN_RETRY), YES);
        return;
    }
    shelf_state = SHELF_RETIRING;
    status(dm_shelf_status(DM_RETURNING), NO);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        int retired = dm_host_classic_retire_guest(5000);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!retired) {
                shelf_state = SHELF_IDLE;
                status(dm_shelf_status(DM_RETURN_RETRY), YES);
                return;
            }
            shelf_state = SHELF_COMMITTED;
            BOOL closed = front_ios_classic_close_admission();
            if (retired < 0 || !closed) {
                status(dm_shelf_status(DM_RETURN_FAILED), NO);
                return;
            }
            pthread_t thread = shelf_game_thread;
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                int stopped = !pthread_join(thread, NULL) &&
                    front_ios_classic_wait_save_tasks(25ull * NSEC_PER_SEC) &&
                    dm_host_classic_fence_for_shell(25000) && dm_host_classic_release_for_shell();
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (!stopped) {
                        status(dm_shelf_status(DM_RETURN_FAILED), NO);
                        return;
                    }
                    front_ios_classic_release_views();
                    free(game_argv[0]); free(game_argv[1]);
                    game_argv[0] = game_argv[1] = NULL;
                    void (*returned)(void *) = shelf_returned;
                    void *context = shelf_context;
                    shelf_returned = NULL; shelf_context = NULL;
                    fprintf(stderr, "boot: classic guest, services and GPU released (pid %d)\n", getpid());
                    returned(context);
                });
            });
        });
    });
}
