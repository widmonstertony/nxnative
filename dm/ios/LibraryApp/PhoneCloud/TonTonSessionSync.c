// Independent iOS engines keep their dylib loaded across launches. Replace
// their older save_sync.o, retaining its teardown entry point.
#define DM_TONTON_SESSION 1
#include "../../../host/save_sync.c"

void dm_save_sync_stop(void) {
    save_sync_flush(1000);
    // A timed-out operation still owns the scratch area. Do not reset its
    // slot, unload code or release the lock until all workers have exited.
    while (!save_sync_stop_for_shell(1000)) {
    }
    if (!save_store_release_for_shell()) {
        SRED("save store still in use on return to the library");
        return;
    }
    for (int i = 0; i < SS_USERS; ++i) {
        sync_slot_t *sl = &g_slots[i];
        pthread_mutex_lock(&sl->mount_mu);
        pthread_mutex_lock(&g_mu);
        sl->mounted = sl->unsafe = sl->want = sl->busy = sl->failed = 0;
        sl->commits = sl->sent = 0;
        atomic_store(&sl->on, 0);
        atomic_store(&sl->offline, 0);
        sl->save[0] = sl->title[0] = sl->cloud[0] = 0;
        pthread_mutex_unlock(&g_mu);
        pthread_mutex_unlock(&sl->mount_mu);
    }
    pthread_mutex_lock(&g_mu);
    g_sender_stopping = g_sender_done = 0;
    pthread_mutex_unlock(&g_mu);
    pthread_mutex_lock(&g_fetch_mu);
    g_fetch_closed = 0;
    pthread_mutex_unlock(&g_fetch_mu);
}
