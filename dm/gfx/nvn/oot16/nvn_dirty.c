// Write-protect dirty-page tracking for guest memory: pool pages of packaged textures (CPU writes, GPU reads) are set read-only after upload, and as soon as the game writes it faults -> mark dirty, unprotect;
// before use, check the write generation of the covered pages and re-upload if newer than at upload time. NVN semantics: a texture descriptor points to pool memory, and the GPU reads the current content every time
// (measured: the game writes streamed assets into texture storage that is still being sampled, without re-registering).
// Signal handler constraint: the page-fault path uses only atomic operations and mprotect, no allocation, no locks.
#include "nvn_dirty.h"
#include "../../host/dm.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>
#include <mach/mach_time.h>
#include <sched.h>

// Order of page state and mprotect: the side changing protection first sets the state to BUSY and sets the final state only after mprotect has landed; other threads wait when they see BUSY.
//   set read-only: NONE -> BUSY -> mprotect(read-only) -> PROT; unprotect: PROT -> BUSY -> mprotect(writable) -> NONE.
// Invariant: a page whose state is NONE is always writable, one whose state is PROT is always read-only. Setting read-only used to be "record PROT, then mprotect"; in between, another thread's unprotect-before-write
// (the movie decoder thread writing a frame into texture storage, a disk read into a guest buffer) could set the state back to NONE, then the mprotect landed => the page read-only with state NONE: a game thread writing it got only
// "re-execute" from the fault handler and spun forever; a host system call reading into it saw NONE in prep_write, skipped, and failed with EFAULT (reproduced by t_dirty_race).
// BUSY lasts at most one mprotect (plus a few atomic writes when setting read-only). The wait is capped at BUSY_WAIT_MS and reports red beyond it: in the fault handler it then returns "not our page" so the crash handler reports truthfully
enum { PG_NONE = 0, PG_PROT = 1, PG_BUSY = 2 };
enum { BUSY_WAIT_MS = 2000 };
// Tracked ranges = the memory pools (registered by MemoryPoolInitialize). After a pool is destroyed its live=0 slot is reused; the signal handler scans without locks.
// The table grows in blocks of 1,024 slots, up to 262,144; a block is never moved or freed, so the signal handler reads it without locks. A pool past the end goes untracked: its textures count
// as dirty and are re-uploaded at every use. The table was a fixed 256 slots (Zelda has about 300 pools at the title), then a fixed 4,096, and Breath of the Wild reaches 4,006 pools in its first
// shrine. The scans only cover slots in use, so the capacity itself costs nothing
enum { BLK_SHIFT = 10, BLK = 1 << BLK_SHIFT, NBLK = 256, MAX_RANGE = BLK * NBLK };
// Ranges are rounded to host pages (16 KB) but guest memory pools are only 4 KB aligned: adjacent pools share their first / last pages, so one address can fall in several registered ranges.
// So: "is this texture tracked" looks for a range that holds its whole span; a fault / host pre-write unprotects and stamps every range covering that page; pool destruction identifies its range by the pool's exact start mem.
// (Previously the first range containing the address was always taken: two SMBW ASTC 6x5 textures whose pool's first page is shared with a small preceding pool were judged untracked and re-uploaded on every use, about 6 MB per frame)
enum { DIRTY_BLOCK_SHIFT = 5, DIRTY_BLOCK_PAGES = 1 << DIRTY_BLOCK_SHIFT };
typedef struct {
    uintptr_t base, end, mem;
    _Atomic uint8_t *state;
    _Atomic uint64_t *gen, *block_gen;
    _Atomic uint64_t newest;
    size_t cap;
    _Atomic int live;
} range_t;
static _Atomic bool g_summary_enabled;
__attribute__((visibility("hidden")))
void nvn_dirty_summary_enable(bool enabled) {
    atomic_store_explicit(&g_summary_enabled, enabled, memory_order_relaxed);
}
static _Atomic(range_t *) g_blk[NBLK];
static inline range_t *rg(int i) { return &atomic_load_explicit(&g_blk[i >> BLK_SHIFT], memory_order_acquire)[i & (BLK - 1)]; }
static _Atomic int g_nr;
static uintptr_t g_pg, g_shift;
static _Atomic uint64_t g_now = 1;
static _Atomic uint64_t g_dirty_range_revision;
enum { DIRTY_RANGE_EVENTS = 256 };
static struct { uintptr_t lo, hi; } g_dirty_range_events[DIRTY_RANGE_EVENTS];

// The range registry's mutex serializes its writers. Readers of the optional
// descriptor summary accept only the same even revision before and after.
__attribute__((visibility("hidden")))
uint64_t nvn_dirty_range_revision(void) {
    return atomic_load_explicit(&g_dirty_range_revision, memory_order_acquire);
}
enum { DIRTY_EVENTS = 8192 };
static struct {
    _Atomic uint64_t stamp;
    _Atomic uintptr_t page;
    _Atomic bool publishing;
} g_dirty_events[DIRTY_EVENTS];

static void dirty_event_publish(uint64_t stamp, uintptr_t page) {
    if (!atomic_load_explicit(&g_summary_enabled, memory_order_relaxed)) return;
    typeof(g_dirty_events[0]) *event = &g_dirty_events[stamp % DIRTY_EVENTS];
    // This runs from the page-fault handler. A conflicting publisher
    // leaves a hole, which makes the reader use the original page checks.
    if (atomic_exchange_explicit(&event->publishing, true, memory_order_acquire)) return;
    atomic_store_explicit(&event->stamp, 0, memory_order_release);
    atomic_store_explicit(&event->page, page, memory_order_release);
    atomic_store_explicit(&event->stamp, stamp, memory_order_release);
    atomic_store_explicit(&event->publishing, false, memory_order_release);
}

__attribute__((visibility("hidden")))
unsigned nvn_dirty_collect_pages(uint64_t prior, uint64_t next, uintptr_t *pages, unsigned capacity) {
    if (!g_pg || next < prior || next - prior > capacity || capacity >= DIRTY_EVENTS)
        return UINT32_MAX;
    unsigned count = 0;
    for (uint64_t generation = prior; generation < next;) {
        ++generation;
        typeof(g_dirty_events[0]) *event = &g_dirty_events[generation % DIRTY_EVENTS];
        if (atomic_load_explicit(&event->stamp, memory_order_acquire) != generation)
            return UINT32_MAX;
        const uintptr_t page = atomic_load_explicit(&event->page, memory_order_acquire);
        if (atomic_load_explicit(&event->stamp, memory_order_acquire) != generation)
            return UINT32_MAX;
        if (!count || pages[count - 1] != page) pages[count++] = page;
    }
    return count;
}

__attribute__((visibility("hidden")))
bool nvn_dirty_span_contains(const void *span, const void *ptr, size_t length) {
    if (!span || !length) return false;
    const range_t *range = span;
    const uintptr_t address = (uintptr_t)ptr;
    return atomic_load_explicit(&range->live, memory_order_acquire) &&
        address >= range->base && address <= range->end && length <= range->end - address;
}

static _Atomic uint64_t g_faults, g_preps;
static _Atomic uint64_t g_adds_total;
static _Atomic int g_live, g_live_peak;   // number of registered pools and peak (for the memory readout line)
void nvn_dirty_stat(int *live, int *peak, int *cap) { *live = atomic_load(&g_live); *peak = atomic_load(&g_live_peak); *cap = MAX_RANGE; }
static _Atomic int g_overflow_logged;
static pthread_mutex_t g_slot_mu = PTHREAD_MUTEX_INITIALIZER;   // Pool creation, retirement and protection serialize descriptor lifetime; the page-fault path does not touch this mutex
// Both the existing readers' revision and this journal advance after the
// same update. Read under the slot mutex without waiting for a pool writer.
__attribute__((visibility("hidden")))
unsigned nvn_dirty_collect_ranges(uint64_t prior, uint64_t next, uintptr_t (*bounds)[2], unsigned capacity) {
    if ((prior | next) & 1 || next < prior) return UINT32_MAX;
    if (prior == next) return 0;
    const uint64_t from = prior / 2, to = next / 2;
    if (to - from > capacity || pthread_mutex_trylock(&g_slot_mu)) return UINT32_MAX;
    const uint64_t live = nvn_dirty_range_revision() / 2;
    unsigned count = 0;
    if (to <= live && live - from <= DIRTY_RANGE_EVENTS) {
        for (uint64_t tick = from; tick < to;) {
            const typeof(g_dirty_range_events[0]) range = g_dirty_range_events[++tick % DIRTY_RANGE_EVENTS];
            if (range.lo >= range.hi) {
                count = UINT32_MAX;
                break;
            }
            bounds[count][0] = range.lo;
            bounds[count++][1] = range.hi;
        }
    } else {
        count = UINT32_MAX;
    }
    pthread_mutex_unlock(&g_slot_mu);
    return count;
}

static void dirty_range_publish(uintptr_t lo, uintptr_t hi) {
    const uint64_t revision = atomic_load_explicit(&g_dirty_range_revision, memory_order_relaxed);
    g_dirty_range_events[(revision / 2 + 1) % DIRTY_RANGE_EVENTS] =
        (typeof(g_dirty_range_events[0])){lo, hi};
    atomic_store_explicit(&g_dirty_range_revision, revision + 1, memory_order_release);
}

static _Atomic uint64_t g_mp_calls, g_mp_pages, g_mp_ticks;   // This module's mprotect: call count, pages covered, time spent (mach timebase, safe in the page-fault path too)
static void mp(uintptr_t a, size_t len, int prot) {
    uint64_t t = mach_absolute_time(); mprotect((void *)a, len, prot);
    atomic_fetch_add(&g_mp_ticks, mach_absolute_time() - t); atomic_fetch_add(&g_mp_calls, 1); atomic_fetch_add(&g_mp_pages, len >> g_shift);
}

static mach_timebase_info_data_t g_tb;   // obtained when the first pool is registered (the fault path only multiplies and divides)
static _Atomic int g_busy_red;
// Wait for this page to leave BUSY. Returns 1 = it has left; 0 = waited past the limit (reported red once). Usable in a signal handler: only atomic reads, mach_absolute_time and sched_yield
static int busy_wait(range_t *r, uintptr_t p) {
    uint64_t t0 = 0;
    for (unsigned n = 1; atomic_load(&r->state[p]) == PG_BUSY; n++) {
        if (n & 0x3ff) continue;
        uint64_t now = mach_absolute_time(); if (!t0) t0 = now;
        if ((now - t0) * g_tb.numer / g_tb.denom > (uint64_t)BUSY_WAIT_MS * 1000000ull) {
            if (!atomic_exchange(&g_busy_red, 1)) LOG("[RED] dirty-page tracking: page %p stuck 'busy' for over %d ms (the thread changing its protection has not finished), no longer waiting", (void *)(r->base + (p << g_shift)), BUSY_WAIT_MS);
            return 0; }
        sched_yield();
    }
    return 1;
}
static int live_at(int i) { return atomic_load_explicit(&rg(i)->live, memory_order_acquire); }
// The registered range that holds all of [a, a+len) (used for a texture's tracking / protection / dirty check)
static range_t *find_span(uintptr_t a, size_t len) {
    int n = atomic_load(&g_nr);
    for (int i = 0; i < n; i++) { range_t *r = rg(i); if (live_at(i) && a >= r->base && a + len <= r->end) return r; }
    return NULL;
}
static inline void publish_max(_Atomic uint64_t *value, uint64_t generation) {
    uint64_t previous = atomic_load_explicit(value, memory_order_relaxed);
    while (previous < generation &&
           !atomic_compare_exchange_weak_explicit(value, &previous, generation,
               memory_order_release, memory_order_relaxed)) {}
}
static void stamp_page(range_t *r, uintptr_t p) {
    const uint64_t generation = atomic_fetch_add(&g_now, 1) + 1;
    // Publish the upper bounds before the page generation. A reader that
    // skips a clean block must never lose a page write already published.
    publish_max(&r->newest, generation);
    publish_max(&r->block_gen[p >> DIRTY_BLOCK_SHIFT], generation);
    atomic_store(&r->gen[p], generation);
    const uintptr_t page = r->base + (p << g_shift);
    dirty_event_publish(generation, page);
    // Publish completion after the generation: a checker may have cached "clean" using the incremented clock before the generation store. Both fault and host-write paths
    // must invalidate that cached clock, as the page stays writable until the next upload protects it again.
    const uint64_t completed = atomic_fetch_add(&g_now, 1) + 1;
    dirty_event_publish(completed, page);
}
static void unprotect_page(range_t *r, uintptr_t p) {   // The caller has already changed the state from PROT to BUSY
    mp(r->base + (p << g_shift), g_pg, PROT_READ | PROT_WRITE);
    stamp_page(r, p);
    atomic_store(&r->state[p], PG_NONE);
}
// Unprotect one page of a range: if protected, unprotect and stamp it; if another thread is changing its protection, wait for it to finish and look again -- if the other side was setting read-only, the page is PROT after the wait and still has to be unprotected
// (an unprotect-before-write never reaches the fault handler, so it must be done here). Returns 1 = this page is managed by this module; 0 = it is not, or the wait on BUSY timed out
static int release_page(range_t *r, uintptr_t p, _Atomic uint64_t *count) {
    for (;;) {
        uint8_t st = PG_PROT;
        if (atomic_compare_exchange_strong(&r->state[p], &st, PG_BUSY)) { unprotect_page(r, p); if (count) atomic_fetch_add(count, 1); return 1; }
        if (st != PG_BUSY) return atomic_load(&r->gen[p]) != 0;   // already NONE: just unprotected by another thread (the fault happened before the unprotect) -> re-execute; pages never protected are not ours
        if (!busy_wait(r, p)) return 0;
    }
}
static int on_fault(void *addr, int is_write, void *uc) {
    (void)uc;
    if (!is_write) return 0;
    uintptr_t a = (uintptr_t)addr; int ours = 0, n = atomic_load(&g_nr);
    for (int i = 0; i < n; i++)   // Every range sharing the page must be released: releasing only one leaves the other range's state at "protected", and later writes no longer fault and are missed
        { range_t *r = rg(i); if (live_at(i) && a >= r->base && a < r->end) ours |= release_page(r, (a - r->base) >> g_shift, &g_faults); }
    return ours;
}
// Unprotect pages p..q of a range with one mprotect per run of protected pages (a host write over a whole texture, e.g. WriteTexels, used to make one system call per 16 KB page:
// Link's Awakening, about 275 a frame). Pages another thread is changing are handled one by one after the run so far is finished, so no BUSY page is held while waiting
static void release_pages(range_t *r, uintptr_t p, uintptr_t q, _Atomic uint64_t *count) {
    uintptr_t run = 0; int open = 0;
    for (uintptr_t i = p; i <= q + 1; i++) {
        uint8_t st = PG_PROT; int took = i <= q && atomic_compare_exchange_strong(&r->state[i], &st, PG_BUSY);
        if (took) { if (!open) { run = i; open = 1; } continue; }
        if (open) {
            mp(r->base + (run << g_shift), (i - run) << g_shift, PROT_READ | PROT_WRITE);
            for (uintptr_t k = run; k < i; k++) { stamp_page(r, k); atomic_store(&r->state[k], PG_NONE); }
            if (count) atomic_fetch_add(count, i - run);
            open = 0;
        }
        if (i <= q && st == PG_BUSY) release_page(r, i, count);   // another thread is changing it: wait, then unprotect it if it ended up protected
    }
}
static void prep_write(void *addr, size_t len) {
    uintptr_t a = (uintptr_t)addr, e = a + len; int n = atomic_load(&g_nr);
    if (!len) return;
    for (int i = 0; i < n; i++) {
        range_t *r = rg(i);
        if (!live_at(i) || e <= r->base || a >= r->end) continue;
        uintptr_t lo = a > r->base ? a : r->base, hi = e < r->end ? e : r->end;
        release_pages(r, (lo - r->base) >> g_shift, (hi - 1 - r->base) >> g_shift, &g_preps);
    }
}

static void nvn_dirty_fault_diagnostic(const void *addr);
void nvn_dirty_add_range(const void *mem, size_t size) {
    static int inited;
    if (!inited) { inited = 1; g_pg = (uintptr_t)getpagesize(); g_shift = __builtin_ctzl(g_pg); mach_timebase_info(&g_tb); dm_fault_hook_register(on_fault); dm_guest_write_prep_register(prep_write); dm_fault_diagnostic_register(nvn_dirty_fault_diagnostic); }
    atomic_fetch_add(&g_adds_total, 1);
    pthread_mutex_lock(&g_slot_mu);
    int n = atomic_load(&g_nr);
    int slot = -1;
    for (int i = 0; i < n; i++) if (!live_at(i)) { slot = i; break; }
    if (slot < 0) {
        if (n >= MAX_RANGE) {
            int expected = 0;
            if (atomic_compare_exchange_strong(&g_overflow_logged, &expected, 1)) LOG("[RED] dirty-page tracking ranges are full (%d), pool %p not tracked", MAX_RANGE, mem);
            pthread_mutex_unlock(&g_slot_mu); return;
        }
        slot = n;
        if (!atomic_load_explicit(&g_blk[n >> BLK_SHIFT], memory_order_acquire)) {   // published before g_nr counts the slot (the scans read g_nr first)
            range_t *b = calloc(BLK, sizeof *b); if (!b) die("dirty-page tracking range table allocation failed (block %d)", n >> BLK_SHIFT);
            atomic_store_explicit(&g_blk[n >> BLK_SHIFT], b, memory_order_release);
        }
    }
    { int lv = atomic_fetch_add(&g_live, 1) + 1, pk = atomic_load(&g_live_peak); while (lv > pk && !atomic_compare_exchange_weak(&g_live_peak, &pk, lv)) {} }
    atomic_fetch_add_explicit(&g_dirty_range_revision, 1, memory_order_acq_rel);
    range_t *r = rg(slot);
    uintptr_t base = (uintptr_t)mem & ~(g_pg - 1), end = ((uintptr_t)mem + size + g_pg - 1) & ~(g_pg - 1);
    size_t np = (end - base) >> g_shift;
    _Atomic uint8_t *state = r->state;
    _Atomic uint64_t *gen = r->gen, *block_gen = r->block_gen;
    if (r->cap < np) {
        state = calloc(np, 1); gen = calloc(np, sizeof *gen);
        const size_t blocks = 1 + ((np - 1) >> DIRTY_BLOCK_SHIFT);
        block_gen = calloc(blocks, sizeof *block_gen);
        if (!state || !gen || !block_gen) die("dirty-page table allocation failed (%zu pages)", np);
        // Retain the old arrays for any page fault already using them.
        r->cap = np;
    } else {
        memset((void *)state, 0, np); memset((void *)gen, 0, np * sizeof *gen);
    }
    // An old maximum on a reused slot can only request a scan.
    // Keep it monotonic across reuse, just like the global write clock.
    r->base = base; r->end = end; r->mem = (uintptr_t)mem;
    r->state = state; r->gen = gen; r->block_gen = block_gen;
    if (slot == n) atomic_store(&g_nr, n + 1);
    atomic_store_explicit(&r->live, 1, memory_order_release);
    dirty_range_publish(base, end);
    pthread_mutex_unlock(&g_slot_mu);
}
// Pool destruction: first restore still-protected pages to writable (the pool memory may be reused for something else once returned to the game), then mark invalid
void nvn_dirty_remove_range(const void *mem) {
    pthread_mutex_lock(&g_slot_mu);
    range_t *r = NULL; int n = atomic_load(&g_nr);
    for (int i = 0; i < n && !r; i++) if (live_at(i) && rg(i)->mem == (uintptr_t)mem) r = rg(i);   // Match by the pool's exact start: an adjacent pool sharing a page may have the same rounded base
    if (r) {
        atomic_fetch_add_explicit(&g_dirty_range_revision, 1, memory_order_acq_rel);
        prep_write((void *)r->base, r->end - r->base);
        atomic_store_explicit(&r->live, 0, memory_order_release);
        atomic_fetch_sub(&g_live, 1);
        dirty_range_publish(r->base, r->end);
    }
    pthread_mutex_unlock(&g_slot_mu);
}
int nvn_dirty_tracked(const void *addr, size_t len) {
    return find_span((uintptr_t)addr, len) != NULL;
}
// The tracked range holding [addr, addr+len), as a handle a caller keeps (packaged textures: the scan over every range ran twice per texture lookup). NULL = untracked
const void *nvn_dirty_span(const void *addr, size_t len) { return len ? find_span((uintptr_t)addr, len) : NULL; }
// Set read-only: mark the pages BUSY first and mark them PROT only after mprotect has landed (for the order and the invariant see the state notes at the top of the file)
void nvn_dirty_protect(const void *addr, size_t len) {
    // Keep the descriptor live until the final mprotect has landed. Otherwise
    // retirement can restore RW and publish live=0 between lookup and PG_BUSY,
    // after which this thread leaves retired guest memory read-only forever.
    pthread_mutex_lock(&g_slot_mu);
    range_t *r = len ? find_span((uintptr_t)addr, len) : NULL;
    if (!r) { pthread_mutex_unlock(&g_slot_mu); return; }
#ifdef NVN_DIRTY_PROTECT_LOOKUP_HOOK
    NVN_DIRTY_PROTECT_LOOKUP_HOOK(); // Deterministic pool-retirement race test.
#endif
    uintptr_t a = (uintptr_t)addr, p = (a - r->base) >> g_shift, q = (a + len - 1 - r->base) >> g_shift;
    // Consecutive pages are merged into one mprotect (per-page calls reach thousands per frame on the first upload of large textures; character select page startup frame 5: 4888 calls).
    // Pages already PROT / BUSY break the consecutive run: do not protect again, and do not touch pages another thread is changing.
    // A BUSY page is waited out (the run so far is protected first, so none of ours is BUSY meanwhile) and looked at again: an unprotect in progress leaves the page writable
    // with a generation the caller's stamp may cover, so skipped, its later writes never faulted and the texture stayed stale (MacNativeGames a166602)
    uintptr_t run = 0; int open = 0;
    for (uintptr_t i = p; i <= q + 1; i++) {
        uint8_t st = PG_NONE;
        int took = i <= q && atomic_compare_exchange_strong(&r->state[i], &st, PG_BUSY);
        if (took && !open) { run = i; open = 1; }
        if (!took && open) { mp(r->base + (run << g_shift), (i - run) << g_shift, PROT_READ); for (uintptr_t k = run; k < i; k++) atomic_store(&r->state[k], PG_PROT); open = 0; }
        if (!took && i <= q && st == PG_BUSY && busy_wait(r, i)) i--;   // this page again
    }
    pthread_mutex_unlock(&g_slot_mu);
}
uint64_t nvn_dirty_now(void) { return atomic_load(&g_now); }
static bool dirty_span_modified(const range_t *range, uintptr_t first, uintptr_t last,
                                uint64_t stamp) {
    if (last - first < 4) {
        for (uintptr_t page = first; page <= last; ++page)
            if (atomic_load(&range->gen[page]) > stamp) return true;
        return false;
    }
    // Every writer updates these bounds, including when the optional page
    // journal is disabled. A reused slot can have a stale high bound, which
    // only causes a scan of its current page generations.
    if (atomic_load_explicit(&range->newest, memory_order_acquire) <= stamp) return false;
    for (uintptr_t page = first; page <= last;) {
        const uintptr_t block = page >> DIRTY_BLOCK_SHIFT;
        const uintptr_t block_end = ((block + 1) << DIRTY_BLOCK_SHIFT) - 1;
        const uintptr_t end = last < block_end ? last : block_end;
        if (atomic_load_explicit(&range->block_gen[block], memory_order_acquire) > stamp) {
            for (; page <= end; ++page)
                if (atomic_load(&range->gen[page]) > stamp) return true;
        } else page = end + 1;
    }
    return false;
}
int nvn_dirty_since_span(const void *span, const void *addr, size_t len, uint64_t stamp) {
    if (!len) return 0;
    range_t *r = (range_t *)span; uintptr_t a0 = (uintptr_t)addr;   // the kept handle still holds the span (a slot reused by another pool over the same memory is as good): no scan
    if (!r || !atomic_load_explicit(&r->live, memory_order_acquire) || a0 < r->base || a0 + len > r->end) r = find_span(a0, len);
    if (!r) return 1;   // When untracked, conservatively treat as dirty: better to upload more than to show stale content
    uintptr_t a = (uintptr_t)addr, p = (a - r->base) >> g_shift, q = (a + len - 1 - r->base) >> g_shift;
    return dirty_span_modified(r, p, q, stamp);
}
int nvn_dirty_since(const void *addr, size_t len, uint64_t stamp) { return nvn_dirty_since_span(NULL, addr, len, stamp); }
void nvn_dirty_slot_stats(int *live, int *used_slots, uint64_t *adds_total) {
    int n = atomic_load(&g_nr), active = 0;
    for (int i = 0; i < n; i++) active += live_at(i) != 0;
    *live = active; *used_slots = n; *adds_total = atomic_load(&g_adds_total);
}
void nvn_dirty_stats(uint64_t *faults, uint64_t *preps) { *faults = atomic_load(&g_faults); *preps = atomic_load(&g_preps); }
// Terminal crash diagnostics only: never changes protection or retries a fault.
static void nvn_dirty_fault_diagnostic(const void *addr) {
    uintptr_t a = (uintptr_t)addr; int found = 0, n = atomic_load(&g_nr);
    for (int i = 0; i < n; i++) {
        range_t *r = rg(i); int live = live_at(i);
        if (a < r->base || a >= r->end) continue;
        uintptr_t p = (a - r->base) >> g_shift;
        if (p >= r->cap) continue;
        LOG("fault dirty slot=%d live=%d mem=%p range=%p..%p page=%zu state=%u gen=%llu",
            i, live, (void *)r->mem, (void *)r->base, (void *)r->end, (size_t)p,
            (unsigned)atomic_load(&r->state[p]), (unsigned long long)atomic_load(&r->gen[p]));
        found++;
    }
    if (!found) LOG("fault dirty: no current or retired slot covers %p (%d slots)", addr, n);
}
void nvn_dirty_mp_stats(uint64_t *calls, uint64_t *pages, uint64_t *ns) {
    static mach_timebase_info_data_t tb; if (!tb.denom) mach_timebase_info(&tb);
    *calls = atomic_load(&g_mp_calls); *pages = atomic_load(&g_mp_pages); *ns = atomic_load(&g_mp_ticks) * tb.numer / tb.denom;
}
