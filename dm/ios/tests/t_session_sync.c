// Reuse the simulated database and helpers, replacing the standalone entry point.
#define main standard_suite
#include "t_save_sync.c"
#undef main
extern void dm_save_sync_stop(void);
int main(void) {
    const char *root = getenv("TONTON_TEST_ROOT");
    if (!root || !*root || strlen(root) > 430)
        return 1;
    if (mkdir(root, 0700))
        return 1;
    char local[512], peer[512], db[512], p[532], q[532], r[640];
    snprintf(local, sizeof local, "%s/local/save", root);
    mkd(local);
    snprintf(peer, sizeof peer, "%s/peer/save", root);
    mkd(peer);
    snprintf(p, sizeof p, "%s/slot", local);
    snprintf(q, sizeof q, "%s/slot", peer);
    snprintf(db, sizeof db, "%s/db", root);
    mock_db = db;
    mock_account = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const char *title = "0100F43008C44000";
    snprintf(r, sizeof r, "%s/cksave/%s/%s/save.dmsync", db, mock_account, title);
    setenv("DM_SAVE_SYNC", "cloudkit", 1);
    setenv("DM_SAVE_SYNC_CHOICE", "ask", 1);
    put(p, "old");
    CHECK(!save_sync_mount(local, title), "mount old session");
    CHECK(save_sync_flush(3000), "upload prior save");
    dm_save_sync_stop();
    CHECK(!save_sync_mount(peer, title) && same(q, "old"), "second device sees first save");
    put(q, "new");
    save_sync_committed();
    CHECK(save_sync_flush(3000), "new commit flushed");
    dm_save_sync_stop();
    // Simulate an upgrade while both sides already have saves. The legacy
    // comparison file must never authorize restoring over local progress.
    char fresh[600], legacy[600];
    snprintf(fresh, sizeof fresh, "%s.sync.mobile-v1-%s", local, mock_account);
    snprintf(legacy, sizeof legacy, "%s.sync.cloudkit-%s", local, mock_account);
    CHECK(!rename(fresh, legacy), "isolate the old comparison file");
    CHECK(!save_sync_mount(local, title) && same(p, "old"), "old marker is not proof of a common baseline");
    save_sync_committed();
    CHECK(!save_sync_flush(3000) && cloud_has(r, root, "slot", "new"), "first sync conflict keeps cloud");
    dm_save_sync_stop();
    CHECK(!rename(legacy, fresh), "restore the current test baseline");
    CHECK(!save_sync_mount(local, title) && same(p, "new"), "return to original game with a clean mount");
    dm_save_sync_stop();
    put(p, "here");
    put(q, "there");
    CHECK(!save_sync_mount(peer, title) && save_sync_flush(3000), "update from second device");
    dm_save_sync_stop();
    CHECK(!save_sync_mount(local, title), "local play when both changed");
    save_sync_committed();
    CHECK(!save_sync_flush(3000) && same(p, "here") && cloud_has(r, root, "slot", "there"), "conflict kept both");
    dm_save_sync_stop();
    mock_fetch_error = 1;
    CHECK(!save_sync_mount(local, title) && same(p, "here"), "offline return");
    dm_save_sync_stop();
    mock_fetch_error = 0;
    CHECK(!save_sync_mount(peer, title) && same(q, "there"), "online again without stale state");
    dm_save_sync_stop();
    printf("session checks %d, failed %d\n", checks, fails);
    return fails != 0;
}
