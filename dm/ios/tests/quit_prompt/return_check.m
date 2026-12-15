// Exercise the actual asynchronous coordinator with fake guest and GPU owners.
#import <Foundation/Foundation.h>
#include <assert.h>
#include <pthread.h>
#include <unistd.h>
#define DM_EXPORT
static char *game_argv[3];
#include "IndependentGameReturn.h"

static int phase, calls, retry_count;
static BOOL fence_ok;
int dm_host_classic_can_return(void) { return 1; }
int dm_host_classic_retire_guest(int budget) {
    assert(!NSThread.isMainThread && budget > 0);
    return ++calls > 1;
}
int front_ios_classic_close_admission(void) {
    assert(NSThread.isMainThread && phase == 0);
    phase = 1;
    return 1;
}
int front_ios_classic_wait_save_tasks(uint64_t timeout) {
    assert(!NSThread.isMainThread && phase == 1 && timeout);
    phase = 2;
    return 1;
}
int dm_host_classic_fence_for_shell(int budget) {
    assert(!NSThread.isMainThread && phase == 2 && budget > 0);
    phase = 3;
    return fence_ok;
}
int dm_host_classic_release_for_shell(void) { assert(phase == 3); phase = 4; return 1; }
void front_ios_classic_release_views(void) { assert(phase == 4 && NSThread.isMainThread); phase = 5; }
static void returned(void *ctx) {
    assert(NSThread.isMainThread && phase == 5 && ctx == &phase);
    assert(!front_ios_classic_can_request_return() && !game_argv[0] && !game_argv[1]);
    phase = 6;
}
static void *guest(void *unused) { (void)unused; return NULL; }

int main(int argc, char **argv) {
    @autoreleasepool {
        (void)argv;
        fence_ok = argc == 1;
        setenv("DM_LANG", "zh-Hans", 1);
        __block BOOL refused = NO, blocked = NO;
        void (^status)(NSString *, BOOL) = ^(NSString *message, BOOL retry) {
            assert(NSThread.isMainThread && message.length);
            if (retry) { retry_count++; refused = YES; }
            if ([message isEqual:dm_shelf_status(DM_RETURN_FAILED)]) blocked = YES;
        };
        front_ios_classic_request_return(status);
        assert(refused && !calls);
        refused = NO;
        dm_glue_set_return(returned, &phase);
        shelf_started = YES;
        assert(!pthread_create(&shelf_game_thread, NULL, guest, NULL));
        game_argv[0] = strdup("app"); game_argv[1] = strdup("game");
        front_ios_classic_request_return(status);
        NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:5];
        while (!refused && deadline.timeIntervalSinceNow > 0)
            [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
        assert(refused && shelf_state == SHELF_IDLE && phase == 0 && game_argv[1]);
        front_ios_classic_request_return(status);
        front_ios_classic_request_return(status);
        assert(retry_count == 3);
        while (shelf_returned && !blocked && deadline.timeIntervalSinceNow > 0)
            [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
        assert(calls == 2);
        if (fence_ok) assert(!blocked && phase == 6);
        else assert(blocked && phase == 3 && shelf_returned && game_argv[1]);
    }
    return 0;
}
