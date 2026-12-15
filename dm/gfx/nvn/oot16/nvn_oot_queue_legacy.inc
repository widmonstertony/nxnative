#include "nvn_capture.h"
#if __has_include("nvn_rt.h")
#include "nvn_rt.h"
#else
#include "../nvn_rt.h"
#endif
#include "nvn_hmap.h"
#include "nvn_oot_replay_operation_probe.h"

void *objc_autoreleasePoolPush(void);
void objc_autoreleasePoolPop(void *);
__attribute__((visibility("hidden"))) void mtl_oot_queue_timing(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
__attribute__((visibility("hidden"))) uint64_t mtl_oot_queue_submission(void);
__attribute__((visibility("hidden"))) void mtl_oot_queue_replay_job(uint64_t serial);
__attribute__((visibility("hidden"))) void mtl_oot_next_visibility_reset(bool reset);
__attribute__((visibility("hidden"))) void mtl_oot_queue_phase_probe(bool enable, uint64_t *totals);

// Ready continuations of NVN queues share the renderer's one ordered Metal queue.
// An unresolved wait parks its queue, never the submitting CPU or another queue.
typedef struct {
    uint64_t job, queue, frame;
    unsigned node;
} nq_trace_id;
typedef struct nq_receipt {
    unsigned refs, published;
    uint64_t fence, present;
    nq_trace_id producer, slow;
    uint64_t slow_queued, slow_published;
} nq_receipt;
typedef struct {
    volatile uint32_t *word;
    unsigned mode;
    uint32_t value;
} nq_signal;
typedef struct nq_node {
    struct nq_node *next;
    uint8_t *bytes; size_t length, capacity;
    unsigned kind, mode, closed, waiting, ordinal; volatile uint32_t *event; uint32_t value;
    uint32_t first_visibility_op;
    bool next_visibility_reset, reflection_target;
    unsigned reflection_draws;
    nq_signal first_signal, *extra_signals;
    unsigned signal_count, signal_capacity;
    uint64_t wait_fence, event_predecessor; unsigned wait_kind; const sync_t *sync_source; nq_receipt *receipt;
    tex_t texture; double period; int crop[4];
} nq_node;
typedef struct nq_owned { struct nq_owned *next; unsigned kind; uint64_t data[]; } nq_owned;
typedef struct nq_job {
    struct nq_job *next;
    nq_node *first, *last;
    nq_receipt *receipt;
    nq_owned *owned;
    nvn_hmap objects;
    uint64_t frame, queued_ns, probe_start, replay_serial;
    unsigned nodes;
    bool coalesce_signals;
    unsigned slow_mode;
} nq_job;
static void nq_job_free(nq_job *j) {
    for(nq_owned *o=j->owned,*next;o;o=next) { next=o->next; if(o->kind==CAP_K_PROG) pk_drop(o->data); else if(o->kind==CAP_K_TEX) mtl_tex_unpin(((tex_t *)o->data)->serial); free(o); }
    free(j->objects.keys); free(j->objects.vals); free(j);
}
static int nq_snapshot_address(void *ctx,uint64_t *field,uint64_t len,int writable) { (void)ctx;(void)field;(void)len;(void)writable;return 1; }
static int nq_snapshot_object(void *ctx,int kind,uint64_t *field,uint8_t *payload,uint32_t size) {
    (void)payload;(void)size; nq_job *j=ctx; if(!*field || (kind!=CAP_K_PROG && kind!=CAP_K_TEX)) return 1;
    uint64_t key[2]={*field,(unsigned)kind}; nq_owned *o=nvn_hm_get(&j->objects,key);
    if(!o) {
        size_t bytes=kind==CAP_K_PROG?sizeof(prog_t):sizeof(tex_t); o=calloc(1,sizeof *o+bytes); if(!o) die("queue descriptor allocation failed");
        o->kind=kind; o->next=j->owned; j->owned=o;
        if(kind==CAP_K_PROG) oot_queue_copy_program((prog_t *)o->data,(const prog_t *)(uintptr_t)*field);
        else { memcpy(o->data,(const void *)(uintptr_t)*field,bytes); mtl_tex_pin(((tex_t *)o->data)->serial); }
        nvn_hm_put(&j->objects,key,o);
    }
    *field=(uintptr_t)o->data;return 1;
}
static const cap_ops nq_snapshot_ops={nq_snapshot_address,nq_snapshot_object};
typedef struct nq_queue {
    struct nq_queue *next; uint64_t serial, physical, present; int origin;
    nq_job *first, *last; nq_receipt *tail;
} nq_queue;
static pthread_mutex_t nq_mu = PTHREAD_MUTEX_INITIALIZER;

// The replay worker publishes structured node samples while it already
// holds nq_mu. Output happens only after a slow wait and outside that lock.
enum { NQ_SLOW_CAPACITY = 160, NQ_SLOW_COOLDOWN = 90 };
typedef struct {
    nq_trace_id id;
    uint64_t submission, fence, dependency, dependency_job, queued, ready;
    uint64_t lock, prep, begin, index, exec, finish, cpu, draws, passes, uses;
    uint64_t table, residency, args, raw;
    uint64_t operations[OOT_OP_PHASES];
    size_t bytes;
    unsigned kind;
} nq_slow_node;
typedef struct {
    nq_trace_id id;
    uint64_t queued, published;
    unsigned count;
    nq_slow_node nodes[NQ_SLOW_CAPACITY];
} nq_slow_capture;
static nq_slow_node nq_slow_nodes[NQ_SLOW_CAPACITY];
static uint64_t nq_slow_count, nq_slow_next_frame;

static nq_slow_capture *nq_slow_collect(const nq_receipt *receipt, uint64_t start, uint64_t at) {
    if (!receipt || !receipt->slow.job || !receipt->slow.frame ||
        receipt->slow.frame < nq_slow_next_frame || at - start < UINT64_C(22000000)) return NULL;
    nq_slow_capture *capture = malloc(sizeof *capture);
    if (!capture) return NULL;
    capture->id = receipt->slow;
    capture->queued = receipt->slow_queued;
    capture->published = receipt->slow_published;
    capture->count = 0;
    const uint64_t recent = start > UINT64_C(8000000) ? start - UINT64_C(8000000) : 0;
    const uint64_t first = nq_slow_count > NQ_SLOW_CAPACITY ? nq_slow_count - NQ_SLOW_CAPACITY : 0;
    for (uint64_t i = first; i < nq_slow_count; ++i) {
        const nq_slow_node *node = &nq_slow_nodes[i % NQ_SLOW_CAPACITY];
        if ((node->finish ? node->finish : node->ready) < recent || node->ready > at) continue;
        capture->nodes[capture->count++] = *node;
    }
    nq_slow_next_frame = receipt->slow.frame + NQ_SLOW_COOLDOWN;
    return capture;
}

static void nq_slow_report(nq_slow_capture *capture, uint64_t fence,
        uint64_t start, uint64_t entered, uint64_t finished) {
    if (!capture) return;
    const nq_trace_id id = capture->id;
    LOG("[slow-receipt] frame=%llu queue=%llu job=%llu node=%u fence=%llu queued=%llu published=%llu from=%llu got=%llu to=%llu samples=%u",
        (unsigned long long)id.frame, (unsigned long long)id.queue, (unsigned long long)id.job, id.node,
        (unsigned long long)fence, (unsigned long long)capture->queued, (unsigned long long)capture->published,
        (unsigned long long)start, (unsigned long long)entered, (unsigned long long)finished, capture->count);
    for (unsigned i = 0; i < capture->count; ++i) {
        const nq_slow_node *node = &capture->nodes[i];
        LOG("[slow-node] capture=%llu frame=%llu queue=%llu job=%llu node=%u kind=%u sub=%llu fence=%llu dependency=%llu dependency_job=%llu bytes=%zu enqueue=%llu ready=%llu lock=%llu prep=%llu begin=%llu index=%llu exec=%llu finish=%llu cpu=%llu draws=%llu passes=%llu uses=%llu table=%llu residency=%llu args=%llu raw=%llu",
            (unsigned long long)id.frame,
            (unsigned long long)node->id.frame, (unsigned long long)node->id.queue,
            (unsigned long long)node->id.job, node->id.node, node->kind,
            (unsigned long long)node->submission, (unsigned long long)node->fence,
            (unsigned long long)node->dependency, (unsigned long long)node->dependency_job,
            node->bytes, (unsigned long long)node->queued, (unsigned long long)node->ready,
            (unsigned long long)node->lock, (unsigned long long)node->prep, (unsigned long long)node->begin,
            (unsigned long long)node->index, (unsigned long long)node->exec, (unsigned long long)node->finish,
            (unsigned long long)node->cpu, (unsigned long long)node->draws, (unsigned long long)node->passes,
            (unsigned long long)node->uses, (unsigned long long)node->table, (unsigned long long)node->residency,
            (unsigned long long)node->args, (unsigned long long)node->raw);
        if (node->operations[OOT_OP_DRAW]) {
            const uint64_t *ns = node->operations;
            LOG("[slow-ops] capture=%llu frame=%llu queue=%llu node=%u sub=%llu draw=%llu compute=%llu buffer=%llu texture=%llu target=%llu counter=%llu state=%llu texprep=%llu feedback=%llu renderopen=%llu renderclose=%llu pipeline=%llu vertex=%llu drawtail=%llu materialread=%llu poolheader=%llu",
                (unsigned long long)id.frame, (unsigned long long)node->id.frame,
                (unsigned long long)node->id.queue, node->id.node, (unsigned long long)node->submission,
                (unsigned long long)ns[OOT_OP_DRAW], (unsigned long long)ns[OOT_OP_COMPUTE],
                (unsigned long long)ns[OOT_OP_BUFFER], (unsigned long long)ns[OOT_OP_TEXTURE],
                (unsigned long long)ns[OOT_OP_TARGET], (unsigned long long)ns[OOT_OP_COUNTER],
                (unsigned long long)ns[OOT_OP_STATE], (unsigned long long)ns[OOT_OP_TEXTURE_PREPARE],
                (unsigned long long)ns[OOT_OP_FEEDBACK], (unsigned long long)ns[OOT_OP_RENDER_OPEN],
                (unsigned long long)ns[OOT_OP_RENDER_CLOSE], (unsigned long long)ns[OOT_OP_PIPELINE],
                (unsigned long long)ns[OOT_OP_VERTEX_BINDINGS], (unsigned long long)ns[OOT_OP_DRAW_TAIL],
                (unsigned long long)ns[OOT_OP_MATERIAL_READ], (unsigned long long)ns[OOT_OP_POOL_HEADER]);
        }
    }
    free(capture);
}
// Snapshot producers still serialize against each other. Replay uses the
// copied descriptors and keys and can encode or wait on Metal concurrently.
static pthread_mutex_t nq_snapshot_mu = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint64_t nq_snapshot_wait_ns, nq_snapshot_copy_ns, nq_snapshot_count;

static bool nq_snapshot_option(const char *name) {
    const char *value = getenv(name);
    return value && !strcmp(value, "1");
}

static void nq_snapshot_sample(uint64_t frame) {
    static uint64_t previous = UINT64_MAX;
    if (!nq_snapshot_option("DM_NVN_OOT_QUEUE_SNAPSHOT_PROFILE")) return;
    if (previous == UINT64_MAX) previous = frame;
    if (frame <= previous || frame - previous < 300) return;
    const uint64_t waits = atomic_exchange_explicit(&nq_snapshot_wait_ns, 0, memory_order_relaxed);
    const uint64_t copies = atomic_exchange_explicit(&nq_snapshot_copy_ns, 0, memory_order_relaxed);
    const uint64_t jobs = atomic_exchange_explicit(&nq_snapshot_count, 0, memory_order_relaxed);
    const double frames = (double)(frame - previous);
    LOG("[nvn] Ocarina queue snapshots to frame %llu: %llu jobs, %.2f ms/frame waiting, %.2f ms/frame copying",
        (unsigned long long)frame, (unsigned long long)jobs, waits / frames / 1e6, copies / frames / 1e6);
    previous = frame;
}
static pthread_cond_t nq_cv = PTHREAD_COND_INITIALIZER;
static pthread_once_t nq_once = PTHREAD_ONCE_INIT;
static nq_queue *nq_queues;
enum { NQ_REFLECTION_DRAWS = 64 };
// A recorded WRITE has a predictable value after its submission is
// committed. ADD still depends on earlier writes that have not landed.
typedef struct nq_event_write {
    struct nq_event_write *next;
    volatile uint32_t *word;
    uint64_t fence;
    uint32_t value;
    bool exact, reflection;
} nq_event_write;
static nq_event_write *nq_event_writes;

static nq_event_write *nq_event_find(volatile uint32_t *word) {
    for (nq_event_write *write = nq_event_writes; write; write = write->next)
        if (write->word == word) return write;
    return NULL;
}
static uint64_t nq_event_pending(volatile uint32_t *word) {
    nq_event_write *write = nq_event_find(word);
    return write ? write->fence : 0;
}
static void nq_event_issued(const nq_signal *signal, uint64_t fence, bool reflection) {
    if (fence <= mtl_completed_fence()) return;
    nq_event_write *write = nq_event_find(signal->word);
    if (!write) {
        write = calloc(1, sizeof *write);
        if (!write) die("event ordering allocation failed");
        write->word = signal->word;
        write->next = nq_event_writes;
        nq_event_writes = write;
    }
    write->fence = fence;
    write->exact = signal->mode == 0;
    write->reflection = reflection;
    write->value = signal->value;
}

enum { NQ_COMMANDS, NQ_EVENT, NQ_SYNC, NQ_FENCE, NQ_PRESENT };
static nq_receipt *nq_new(void) { nq_receipt *r=calloc(1,sizeof *r); if(!r) die("queue receipt allocation failed"); r->refs=1; return r; }
static void nq_put(nq_receipt *r) { if(r && !--r->refs) free(r); }
static void nq_set_sync(sync_t *s,nq_receipt *r) { if(s->fenced==3) nq_put((nq_receipt *)(uintptr_t)s->fence); r->refs++; s->fence=(uintptr_t)r; s->fenced=3; }
void nvn_sync_release(sync_t *s) { pthread_mutex_lock(&nq_mu); if(s->fenced==3) nq_put((nq_receipt *)(uintptr_t)s->fence); s->fenced=0; s->fence=0; pthread_mutex_unlock(&nq_mu); }
static nq_queue *nq_get(queue_t *q) {
    nq_queue *p=nq_queues; while(p && p->serial!=q->serial) p=p->next;
    if(!p) { p=calloc(1,sizeof *p); if(!p) die("queue state allocation failed"); p->serial=q->serial; p->origin=q->origin_ll; p->next=nq_queues; nq_queues=p; }
    return p;
}
static void nq_publish(nq_receipt *r,uint64_t fence) {
    r->fence=fence;
    r->published=1;
    if (r->slow.job) r->slow_published = now_ns();
    if (r->producer.job) {
        const nq_trace_id id = r->producer;
        LOG("[receipt-publish] frame=%llu queue=%llu job=%llu node=%u fence=%llu at=%llu",
            (unsigned long long)id.frame, (unsigned long long)id.queue,
            (unsigned long long)id.job, id.node, (unsigned long long)fence, (unsigned long long)now_ns());
    }
    pthread_cond_broadcast(&nq_cv);
}
static int nq_predicate(uint32_t current,unsigned mode,uint32_t target) { return mode==0 ? current==target : (uint32_t)(current-target)<0x80000000u; }
typedef enum { NQ_FORWARD_OFF, NQ_FORWARD_READY, NQ_FORWARD_IDLE, NQ_FORWARD_REFLECTION } nq_forward_policy;

static nq_forward_policy nq_event_forward_policy(void) {
    const char *value = getenv("DM_NVN_OOT_FORWARD_QUEUE_SIGNALS");
    if (value && !strcmp(value, "idle")) return NQ_FORWARD_IDLE;
    if (value && !strcmp(value, "reflection")) return NQ_FORWARD_REFLECTION;
    return value && !strcmp(value, "1") ? NQ_FORWARD_READY : NQ_FORWARD_OFF;
}

static void nq_forward_event(nq_node *node, uint64_t producer, const nq_queue *queue,
        const nq_job *job, nq_forward_policy policy, unsigned *forwarded, unsigned joined) {
    // The reader follows the committed writer on the same Metal queue.
    // Completion still publishes the guest event word at the normal time.
    node->wait_fence = producer;
    node->event = NULL;
    if (++*forwarded <= 8 || *forwarded % 2400 == 0)
        LOG("[queue-signal] forwarded=%u joined=%u frame=%llu queue=%llu node=%u fence=%llu mode=%s",
            *forwarded, joined, (unsigned long long)job->frame, (unsigned long long)queue->serial,
            node->ordinal, (unsigned long long)producer,
            policy == NQ_FORWARD_IDLE ? "idle" : policy == NQ_FORWARD_REFLECTION ? "reflection" : "ready");
}

static int nq_sync_encoded(const sync_t *s,uint64_t *fence) {
    if(s->fenced==3) { nq_receipt *r=(nq_receipt *)(uintptr_t)s->fence; if(!r->published) return 0; *fence=r->fence; return 1; }
    if(!s->fenced) return 0; *fence=s->fence; return 1;
}
void nvn_queue_gpu_progress(void) {
    pthread_mutex_lock(&nq_mu); uint64_t done=mtl_completed_fence(); nq_event_write **p=&nq_event_writes;
    while(*p) { nq_event_write *w=*p; if(w->fence<=done) { *p=w->next; free(w); } else p=&w->next; }
    pthread_cond_broadcast(&nq_cv); pthread_mutex_unlock(&nq_mu);
}
static void nq_event_publish(volatile uint32_t *word,unsigned mode,uint32_t value,uint64_t gpu_fence) {
    pthread_mutex_lock(&nq_mu);
    if(mode==1) atomic_fetch_add_explicit((_Atomic uint32_t *)word,value,memory_order_release);
    else atomic_store_explicit((_Atomic uint32_t *)word,value,memory_order_release);
    atomic_thread_fence(memory_order_seq_cst);
    // Latch waits already reached: a subsequent signal must not erase a release.
    for(nq_queue *q=nq_queues;q;q=q->next) if(q->first && q->first->first) {
        nq_node *n=q->first->first;
        if(n->kind==NQ_EVENT && n->waiting && n->event==word && (gpu_fence ? gpu_fence>=n->event_predecessor : nq_event_pending(word)<=mtl_completed_fence()) && nq_predicate(atomic_load_explicit((_Atomic uint32_t *)word,memory_order_acquire),n->mode,n->value)) { n->event=NULL; n->wait_fence=gpu_fence; }
    }
    pthread_cond_broadcast(&nq_cv); pthread_mutex_unlock(&nq_mu);
}
void nvn_event_publish(volatile uint32_t *word,unsigned mode,uint32_t value) { nq_event_publish(word,mode,value,0); }
void nvn_event_publish_gpu(volatile uint32_t *word,unsigned mode,uint32_t value,uint64_t fence) { nq_event_publish(word,mode,value,fence); }
static void nq_snapshot_sync(nq_node *n,const sync_t *s) {
    n->wait_kind=s->fenced; n->wait_fence=s->fence;
    if(s->fenced==3) { n->receipt=(nq_receipt *)(uintptr_t)s->fence; n->receipt->refs++; }
}
typedef struct { uint64_t wall, cpu, instr, cycles, sys; } nq_cost;
static nq_cost nq_cost_begin(void) {
    nq_cost c={.wall=now_ns(),.cpu=clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID),.sys=thr_sys_ns()};
    thr_counts(&c.instr,&c.cycles); return c;
}
static void nq_cost_end(nq_cost c) {
    uint64_t dw=now_ns()-c.wall, dc=clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)-c.cpu, ins, cyc; thr_counts(&ins,&cyc);
    atomic_fetch_add(&g_nvn_ns,dw); atomic_fetch_add(&g_sub_wall_ns,dw); atomic_fetch_add(&g_cum_sub_wall_ns,dw);
    atomic_fetch_add(&g_sub_cpu_ns,dc); atomic_fetch_add(&g_cum_sub_cpu_ns,dc);
    atomic_fetch_add(&g_sub_instr,ins-c.instr); atomic_fetch_add(&g_cum_sub_instr,ins-c.instr);
    atomic_fetch_add(&g_cum_sub_cyc,cyc-c.cycles); atomic_fetch_add(&g_cum_sub_sys_ns,thr_sys_ns()-c.sys);
}
#ifdef DM_CLASSIC_SHELF_LIFECYCLE
static pthread_t nq_thread;
static int nq_running, nq_stop, nq_done;
#endif
static void *nq_worker(void *unused) {
    (void)unused; pthread_setname_np("NVN queue replay");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
    // The asynchronous replay worker has its own CPU budget. Sample it outside
    // both locks, once per presented frame, as in upstream nvn_queue.inc.
    const char *frame_rt = getenv("DM_RT_FRAME");
    const bool declare_replay = oot_queue_on() && (!frame_rt || strcmp(frame_rt, "0"));
    nvn_rt rt = {0};
    uint64_t declared_period = 0;
    uint64_t frame=UINT64_MAX, option_frame=UINT64_MAX;
    nq_forward_policy forward_signals = NQ_FORWARD_OFF;
    unsigned forwarded = 0, joined = 0;
    for(;;) {
        pthread_mutex_lock(&nq_mu); nq_queue *q=NULL; nq_node *n=NULL; nq_job *j=NULL;
        for(;;) {
        scan_again:;
#ifdef DM_CLASSIC_SHELF_LIFECYCLE
            // No guest submitter remains. Finish the active replay before
            // acknowledging shutdown, even if a queue waits on a guest event.
            if (nq_stop) {
                nq_done = 1;
                pthread_cond_broadcast(&nq_cv);
                pthread_mutex_unlock(&nq_mu);
                return NULL;
            }
#endif
            int mapped_event_wait=0, acquire_wait=0;
            nq_queue *idle_queue = NULL;
            uint64_t idle_producer = 0;
            for(q=nq_queues;q;q=q->next) {
                j=q->first; if(!j) continue; n=j->first;
                if(!n) { nq_publish(j->receipt,q->physical); q->first=j->next; if(!q->first) q->last=NULL; nq_put(j->receipt);
                    pthread_mutex_unlock(&nq_mu); pthread_mutex_lock(&g_sub_mu); void *pool=objc_autoreleasePoolPush(); nq_job_free(j); objc_autoreleasePoolPop(pool); pthread_mutex_unlock(&g_sub_mu); pthread_mutex_lock(&nq_mu); goto scan_again; }
                if (j->frame != option_frame) {
                    option_frame = j->frame;
                    forward_signals = nq_event_forward_policy();
                }
                if (n->kind == NQ_EVENT && n->event) {
                    const nq_event_write *write = nq_event_find(n->event);
                    const uint64_t predecessor = write ? write->fence : 0;
                    if (!n->waiting) n->event_predecessor = predecessor;
                    const bool pending = predecessor > mtl_completed_fence();
                    if (forward_signals != NQ_FORWARD_OFF && pending && write->exact &&
                        predecessor >= n->event_predecessor && nq_predicate(write->value, n->mode, n->value)) {
                        if (forward_signals == NQ_FORWARD_READY ||
                            (forward_signals == NQ_FORWARD_REFLECTION && write->reflection)) {
                            nq_forward_event(n, predecessor, q, j, forward_signals, &forwarded, joined);
                            break;
                        }
                        if (forward_signals == NQ_FORWARD_IDLE && !idle_queue) { idle_queue = q; idle_producer = predecessor; }
                    }
                    if (pending || !nq_predicate(
                            atomic_load_explicit((_Atomic uint32_t *)n->event, memory_order_acquire),
                            n->mode, n->value)) {
                        n->waiting = 1;
                        mapped_event_wait = 1;
                        continue;
                    }
                }
                if(n->kind==NQ_SYNC) {
                    if(!n->wait_kind || (n->receipt && !n->receipt->published)) continue;
                    if (n->wait_kind==2 && !mtl_wait_acq(n->wait_fence, 0)) { acquire_wait=1; continue; }
                    // Targets are immutable snapshots. One Metal queue orders an encoded producer before this continuation.
                }
                break;
            }
            if(q) break;
            if (idle_queue) {
                // Give already runnable queues their normal round-robin order.
                // Only bypass a completion wait when replay would otherwise sleep.
                q = idle_queue;
                j = q->first;
                n = j->first;
                nq_forward_event(n, idle_producer, q, j, NQ_FORWARD_IDLE, &forwarded, joined);
                break;
            }
            // NVN events can also be changed by plain stores through mapped pool memory.
            // A bounded notification poll only while such a word is awaited complements API/callback wakes.
            uint64_t sleep_start = acquire_wait ? now_ns() : 0;
            if(mapped_event_wait) { struct timespec tick={0,1000000}; pthread_cond_timedwait_relative_np(&nq_cv,&nq_mu,&tick); }
            else pthread_cond_wait(&nq_cv,&nq_mu);
            if (sleep_start) atomic_fetch_add(&g_worker_acquire_ns, now_ns()-sleep_start);
        }
        j->first=n->next; if(!j->first) j->last=NULL;
        // Round-robin ready queues: a continually fed independent producer cannot starve another queue.
        if(q->next) { nq_queue **link=&nq_queues; while(*link!=q) link=&(*link)->next; *link=q->next; nq_queue *tail=nq_queues; while(tail->next) tail=tail->next; tail->next=q; q->next=NULL; }
        if(n->kind==NQ_SYNC || n->kind==NQ_EVENT) { uint64_t f=n->receipt?n->receipt->fence:n->wait_fence; if(f>q->physical) q->physical=f; }
        if(n->kind==NQ_FENCE) nq_publish(n->receipt,q->physical);
        const bool trace = n->kind == NQ_COMMANDS && j->queued_ns;
        const bool probe = j->probe_start != 0;
        const bool slow = j->slow_mode != 0;
        const bool capture = probe || slow;
        // The village changes its logical queue layout as the camera moves.
        // Small submissions can also be expensive when they contain calls.
        const bool scene_commands = n->kind == NQ_COMMANDS && q->serial == 1 &&
            (n->length >= 64 * 1024 || n->ordinal == 3 || n->ordinal == 6 || n->ordinal == 20 || n->ordinal == 22);
        const bool operations = j->slow_mode == 3 && scene_commands;
        const bool detailed = probe || operations || (j->slow_mode == 2 && n->kind == NQ_COMMANDS &&
            (scene_commands || n->length >= 128 * 1024 || (q->serial == 1 && n->ordinal == 2)));
        const uint64_t ready_ns = trace || capture ? now_ns() : 0;
        const nq_trace_id id = j->receipt->producer;
        const uint64_t dependency = !capture ? 0 :
            n->receipt && n->kind == NQ_SYNC ? n->receipt->fence :
            n->wait_fence ? n->wait_fence : n->event_predecessor;
        const uint64_t dependency_job = capture && n->receipt && n->kind == NQ_SYNC ?
            (slow ? n->receipt->slow.job : n->receipt->producer.job) : 0;
        uint64_t lock_ns = 0, prepared_ns = 0, begun_ns = 0, indexed_ns = 0, executed_ns = 0, finished_ns = 0;
        uint64_t submission = 0, calls_before = 0, calls_after = 0, ignored = 0, pass_before = 0, pass_after = 0;
        uint64_t draw_before = 0, draw_after = 0, cpu_before = 0, cpu_after = 0, phases[8] = {0};
        uint64_t operation_ns[OOT_OP_PHASES];
        pthread_mutex_unlock(&nq_mu);
        uint64_t fence=0, present=0;
        if(n->kind==NQ_COMMANDS || n->kind==NQ_PRESENT) {
            if (declare_replay) {
                uint64_t f = dm_nvn_frame_count();
                if (f != rt.frame) {
                    uint64_t period = atomic_load_explicit(&g_oot_replay_period_ns, memory_order_relaxed);
                    if (period) {
                        double ms = nvn_rt_sample(&rt, f, clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID), period / 1e6);
                        if (!ms && declared_period && period != declared_period) ms = rt.comp_ms;
                        if (ms > 0) {
                            double applied = declare_frame_cpu("queue replay", period, (uint64_t)(ms * 1e6));
                            if (applied) { rt.comp_ms = applied; declared_period = period; }
                        }
                    }
                }
            }
            dm_host_mutex_lock(&g_sub_mu);
            const uint64_t locked_ns = trace || capture ? now_ns() : 0;
            if (capture) {
                lock_ns = locked_ns;
                cpu_before = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
                mtl_stats(&pass_before, &draw_before);
                mtl_use_stats(&calls_before, &ignored);
                if (detailed) mtl_oot_queue_phase_probe(true, NULL);
                if (operations) mtl_oot_operation_probe(true, NULL);
            }
            void *pool=objc_autoreleasePoolPush();
            dm_host_work++; mtl_prepare(); dm_host_work--;
            gfx_enter(); nq_cost cost=nq_cost_begin();
            if(frame!=j->frame) { frame=j->frame; mtl_set_frame(frame); nq_snapshot_sample(frame); }
            mtl_queue_activate(q->serial); mtl_set_queue_origin_lower_left(q->origin);
            if(n->kind==NQ_COMMANDS) {
                const uint64_t replay_ns = trace || capture ? now_ns() : 0;
                prepared_ns = replay_ns;
                uint64_t handle=(uintptr_t)n->bytes;
                nvn_cap_submit(1,&handle);
                mtl_oot_queue_replay_job(j->replay_serial);
                mtl_oot_next_visibility_reset(n->next_visibility_reset);
                mtl_sub_begin();
                if (capture) begun_ns = now_ns();
                nvn_ft_poll(); mtl_sub_index(&handle,1);
                if (capture) indexed_ns = now_ns();
                mtl_exec_rest(NULL,0); mtl_exec(n->bytes);
                if (capture) executed_ns = now_ns();
                fence=mtl_sub_commit(); mtl_oot_queue_seal();
                mtl_oot_queue_replay_job(0);
                mtl_oot_next_visibility_reset(false);
                if (capture) submission = mtl_oot_queue_submission();
                if (trace) mtl_oot_queue_timing(j->queued_ns, ready_ns, locked_ns, replay_ns, now_ns());
            } else {
                nvn_cap_present(&n->texture,n->crop);
                present=mtl_present(&n->texture,n->period,n->crop); mtl_tex_unpin(n->texture.serial);
            }
            nq_cost_end(cost); gfx_leave(); objc_autoreleasePoolPop(pool);
            if (capture) {
                finished_ns = now_ns();
                cpu_after = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
                mtl_stats(&pass_after, &draw_after);
                mtl_use_stats(&calls_after, &ignored);
                if (detailed) mtl_oot_queue_phase_probe(false, phases);
                if (operations) mtl_oot_operation_probe(false, operation_ns);
            }
            pthread_mutex_unlock(&g_sub_mu);
        }
        if (probe) {
            LOG("[receipt-node] frame=%llu queue=%llu job=%llu node=%u kind=%u sub=%llu fence=%llu dependency=%llu dependency_job=%llu enqueue=%llu ready=%llu lock=%llu prep=%llu begin=%llu index=%llu exec=%llu finish=%llu cpu=%llu draws=%llu passes=%llu uses=%llu table=%llu residency=%llu textures=%llu args=%llu raw=%llu meshwait=%llu depthwait=%llu colorwait=%llu signals=%u",
                (unsigned long long)id.frame, (unsigned long long)id.queue, (unsigned long long)id.job,
                n->ordinal, n->kind, (unsigned long long)submission, (unsigned long long)fence,
                (unsigned long long)dependency, (unsigned long long)dependency_job,
                (unsigned long long)j->probe_start, (unsigned long long)ready_ns, (unsigned long long)lock_ns,
                (unsigned long long)prepared_ns, (unsigned long long)begun_ns, (unsigned long long)indexed_ns,
                (unsigned long long)executed_ns, (unsigned long long)finished_ns, (unsigned long long)(cpu_after-cpu_before),
                (unsigned long long)(draw_after-draw_before), (unsigned long long)(pass_after-pass_before),
                (unsigned long long)(calls_after-calls_before), (unsigned long long)phases[0], (unsigned long long)phases[1],
                (unsigned long long)phases[2], (unsigned long long)phases[3], (unsigned long long)phases[4],
                (unsigned long long)phases[5], (unsigned long long)phases[6], (unsigned long long)phases[7],
                n->signal_count);
        }
        pthread_mutex_lock(&nq_mu);
        if (slow) {
            nq_trace_id sample_id = j->receipt->slow;
            sample_id.node = n->ordinal;
            nq_slow_node *sample = &nq_slow_nodes[nq_slow_count++ % NQ_SLOW_CAPACITY];
            *sample = (nq_slow_node){
                .id=sample_id,.submission=submission,.fence=fence,.dependency=dependency,
                .dependency_job=dependency_job,.queued=j->receipt->slow_queued,.ready=ready_ns,
                .lock=lock_ns,.prep=prepared_ns,.begin=begun_ns,.index=indexed_ns,.exec=executed_ns,
                .finish=finished_ns,.cpu=cpu_after-cpu_before,.draws=draw_after-draw_before,
                .passes=pass_after-pass_before,.uses=calls_after-calls_before,
                .table=phases[0],.residency=phases[1],.args=phases[3],.raw=phases[4],
                .bytes=n->length,.kind=n->kind,
            };
            if (operations) memcpy(sample->operations, operation_ns, sizeof operation_ns);
        }
        if (n->kind == NQ_PRESENT) { q->present = present; j->receipt->present = present; }
        if (fence) {
            q->physical = fence;
            if (n->signal_count) {
                const bool reflection = n->reflection_draws == NQ_REFLECTION_DRAWS;
                nq_event_issued(&n->first_signal, fence, reflection);
                for (unsigned i = 1; i < n->signal_count; ++i)
                    nq_event_issued(&n->extra_signals[i - 1], fence, reflection);
            }
            if (n->signal_count > 1) {
                const unsigned before = joined;
                joined += n->signal_count - 1;
                if (before < 8 || before / 2400 != joined / 2400)
                    LOG("[queue-signal] forwarded=%u joined=%u frame=%llu fence=%llu",
                        forwarded, joined, (unsigned long long)j->frame, (unsigned long long)fence);
            }
        }
        if (n->receipt) nq_put(n->receipt);
        free(n->extra_signals);
        free(n->bytes);
        free(n);
        pthread_cond_broadcast(&nq_cv);
        pthread_mutex_unlock(&nq_mu);
    }
    return NULL;
}
#ifdef DM_CLASSIC_SHELF_LIFECYCLE
static void nq_start(void) {
    if (pthread_create(&nq_thread, NULL, nq_worker, NULL)) die("NVN queue worker failed");
    nq_running = 1;
}
static int nq_retire(uint64_t deadline) {
    if (!nq_running) return 1;
    pthread_mutex_lock(&nq_mu);
    nq_stop = 1;
    pthread_cond_broadcast(&nq_cv);
    while (!nq_done) {
        uint64_t now = now_ns();
        if (now >= deadline) { pthread_mutex_unlock(&nq_mu); return 0; }
        uint64_t left = deadline - now;
        struct timespec ts = {left / NSEC_PER_SEC, left % NSEC_PER_SEC};
        pthread_cond_timedwait_relative_np(&nq_cv, &nq_mu, &ts);
    }
    pthread_mutex_unlock(&nq_mu);
    if (pthread_join(nq_thread, NULL)) return 0;
    nq_running = 0;
    return 1;
}
// Only after the last Metal callback. Pending event waits may refer to
// guest memory and must not be replayed during teardown.
void nq_release_stopped(void) {
    while (nq_queues) {
        nq_queue *q = nq_queues;
        nq_queues = q->next;
        while (q->first) {
            nq_job *job = q->first;
            q->first = job->next;
            while (job->first) {
                nq_node *n = job->first;
                job->first = n->next;
                if (n->receipt) nq_put(n->receipt);
                free(n->extra_signals); free(n->bytes); free(n);
            }
            nq_put(job->receipt);
            nq_job_free(job);
        }
        free(q);
    }
    while (nq_event_writes) {
        nq_event_write *w = nq_event_writes;
        nq_event_writes = w->next;
        free(w);
    }
}
#else
static void nq_start(void) { pthread_t t; if(pthread_create(&t,NULL,nq_worker,NULL)) die("NVN queue worker failed"); pthread_detach(t); }
#endif
static nq_node *nq_append(nq_job *j,unsigned kind) { nq_node *n=calloc(1,sizeof *n); if(!n) die("queue continuation allocation failed"); n->kind=kind; n->ordinal=++j->nodes; if(j->last) j->last->next=n; else j->first=n; j->last=n; return n; }
static void nq_bytes(nq_node *n,const void *bytes,size_t length) { if(n->length+length>n->capacity) { n->capacity=(n->length+length+4095)&~(size_t)4095; n->bytes=realloc(n->bytes,n->capacity); if(!n->bytes) die("queue commands allocation failed"); } memcpy(n->bytes+n->length,bytes,length); n->length+=length; }
static void nq_end(nq_job *j) { if(j->last && j->last->kind==NQ_COMMANDS && !j->last->closed) { op_hdr end={OP_END,8}; nq_bytes(j->last,&end,8); j->last->closed=1; } }
static void nq_record_signal(nq_node *node, const uint8_t *bytes) {
    nq_signal signal;
    memcpy(&signal.word, bytes, 8);
    memcpy(&signal.mode, bytes + 8, 4);
    memcpy(&signal.value, bytes + 12, 4);
    if (!node->signal_count) {
        node->first_signal = signal;
    } else {
        const unsigned index = node->signal_count - 1;
        if (index == node->signal_capacity) {
            const unsigned capacity = index ? index * 2 : 4;
            if (capacity <= index) die("queue event signal capacity overflow");
            nq_signal *signals = realloc(node->extra_signals, (size_t)capacity * sizeof *signals);
            if (!signals) die("queue event signal allocation failed");
            node->extra_signals = signals;
            node->signal_capacity = capacity;
        }
        node->extra_signals[index] = signal;
    }
    ++node->signal_count;
}
static bool nq_reflection_target(const p_set_rt *target) {
    const tex_t *color = target->color[0], *depth = target->depth;
    return target->n == 1 && color && depth && color->d.target == NVN_TEXTURE_TARGET_CUBEMAP &&
        color->d.format == NVN_FORMAT_R11G11B10F && color->d.width == 128 && color->d.height == 128 &&
        depth->d.format == NVN_FORMAT_DEPTH32F && depth->d.width == 128 && depth->d.height == 128 &&
        (!target->has_cview[0] || ((!target->cview[0].set_levels || !target->cview[0].base_level) &&
                                  (!target->cview[0].set_format || target->cview[0].format == color->d.format))) &&
        (!target->has_dview || ((!target->dview.set_levels || !target->dview.base_level) &&
                                (!target->dview.set_format || target->dview.format == depth->d.format)));
}
static void nq_flatten(nq_job *j,const uint8_t *p,unsigned depth) {
    if(depth>64) die("NVN command call nesting exceeds64");
    for(;;) {
        op_hdr h; memcpy(&h,p,8); if(h.size<8 || h.size&7) die("invalid NVN command size"); const uint8_t *a=p+8;
        if(h.op==OP_END) return;
        if(h.op==OP_JUMP) { memcpy(&p,a,8); continue; }
        if(h.op==OP_CALL) { const uint8_t *called; memcpy(&called,a,8); nq_flatten(j,called,depth+1); p+=h.size; continue; }
        if(h.op==OP_WAIT_EVENT || h.op==OP_WAIT_SYNC || h.op==OP_FENCE_SYNC) {
            nq_end(j); nq_node *n=nq_append(j,h.op==OP_WAIT_EVENT?NQ_EVENT:h.op==OP_WAIT_SYNC?NQ_SYNC:NQ_FENCE);
            if(h.op==OP_WAIT_EVENT) { memcpy(&n->event,a,8); memcpy(&n->mode,a+8,4); memcpy(&n->value,a+12,4); }
            else { memcpy(&n->sync_source,a,8); if(h.op==OP_FENCE_SYNC) n->receipt=nq_new(); }
        } else {
            nq_node *n=j->last; if(!n || n->kind!=NQ_COMMANDS || n->closed) n=nq_append(j,NQ_COMMANDS);
            size_t offset=n->length; nq_bytes(n,p,h.size);
            if(!cap_rec_fields(h.op,n->bytes+offset+8,h.size,&nq_snapshot_ops,j)) die("queue snapshot: unknown command %u",h.op);
            // Long cube-face renders delayed the dependent queue by 6–8 ms.
            // Use the immutable attachments to identify their recorded signals.
            if (n->reflection_draws < NQ_REFLECTION_DRAWS) {
                if (h.op == OP_SET_RT)
                    n->reflection_target = h.size >= sizeof(op_hdr) + sizeof(p_set_rt) &&
                        nq_reflection_target((const p_set_rt *)(n->bytes + offset + sizeof(op_hdr)));
                else if (n->reflection_target && (h.op == OP_DRAW || h.op == OP_DRAW_IDX))
                    ++n->reflection_draws;
            }
            if (!n->first_visibility_op && (h.op == OP_RESET_COUNTER || h.op == OP_REPORT_COUNTER)) {
                uint64_t type;
                memcpy(&type, a, sizeof type);
                if (type == NVN_COUNTER_TYPE_SAMPLES_PASSED) n->first_visibility_op = h.op;
            }
            if (h.op == OP_SIGNAL_EVENT) {
                nq_record_signal(n, a);
                // Signal records are completed with their ordered command
                // buffer. Only a wait or logical fence needs a replay boundary.
                if (!j->coalesce_signals) nq_end(j);
            }
        }
        p+=h.size;
    }
}
static void nq_enqueue(nq_queue *q,nq_job *j) {
    // An immutable continuation can prove whether the next sample-count
    // operation on this queue is a reset. Other queues own separate counters.
    nq_node *preceding = j->first;
    for (const nq_node *next = j->first; next; next = next->next) {
        if (!next->first_visibility_op) continue;
        while (preceding != next) {
            preceding->next_visibility_reset = next->first_visibility_op == OP_RESET_COUNTER;
            preceding = preceding->next;
        }
    }
    static uint64_t next_probe, next_replay_serial;
    j->replay_serial = ++next_replay_serial;
    static uint64_t checked_slow_frame = UINT64_MAX;
    static unsigned slow_mode;
    if (j->frame != checked_slow_frame) {
        checked_slow_frame = j->frame;
        const char *value = getenv("DM_NVN_OOT_SLOW_RECEIPT_TRACE");
        slow_mode = value && value[0] && !value[1] && (value[0] >= '1' && value[0] <= '3')
            ? (unsigned)(value[0] - '0') : 0;
    }
    j->slow_mode = j->frame ? slow_mode : 0;
    if (j->slow_mode) {
        j->receipt->slow = (nq_trace_id){j->replay_serial, q->serial, j->frame, 0};
        j->receipt->slow_queued = now_ns();
        for (nq_node *node = j->first; node; node = node->next) {
            if (node->kind != NQ_FENCE || !node->receipt) continue;
            node->receipt->slow = j->receipt->slow;
            node->receipt->slow.node = node->ordinal;
            node->receipt->slow_queued = j->receipt->slow_queued;
        }
    }
    if (j->frame && j->frame % OOT_TRACE_FRAME_INTERVAL <= 1 && nq_snapshot_option("DM_NVN_OOT_RECEIPT_TRACE")) {
        j->probe_start = now_ns();
        j->receipt->producer = (nq_trace_id){++next_probe, q->serial, j->frame, 0};
        for (nq_node *node = j->first; node; node = node->next) {
            if (node->kind == NQ_FENCE && node->receipt) {
                node->receipt->producer = j->receipt->producer;
                node->receipt->producer.node = node->ordinal;
            }
        }
    }
    if(q->last) q->last->next=j; else q->first=j;
    q->last=j; nq_put(q->tail); q->tail=j->receipt; q->tail->refs++;
    pthread_cond_broadcast(&nq_cv);
}
void nvn_queue_submit(queue_t *q,int count,const uint64_t *handles) {
    pthread_once(&nq_once,nq_start); nq_job *j=calloc(1,sizeof *j); if(!j) die("queue job allocation failed"); j->receipt=nq_new();
    j->objects.klen=16; j->frame=dm_nvn_frame_count();
    j->coalesce_signals = nq_snapshot_option("DM_NVN_OOT_COALESCE_QUEUE_SIGNALS");
    // Capture only copies command bytes and guest descriptors, retains
    // program keys under g_pk_mu, and pins textures under g_smu. Metal
    // preparation and all encoding still belong to the replay worker.
    const bool parallel = nq_snapshot_option("DM_NVN_OOT_PARALLEL_SNAPSHOT");
    const bool profile = nq_snapshot_option("DM_NVN_OOT_QUEUE_SNAPSHOT_PROFILE");
    const uint64_t started = profile ? now_ns() : 0;
    dm_host_mutex_lock(&nq_snapshot_mu);
    if (!parallel) dm_host_mutex_lock(&g_sub_mu);
    const uint64_t copying = profile ? now_ns() : 0;
    void *pool=objc_autoreleasePoolPush();
    if (!parallel) { dm_host_work++; mtl_prepare(); dm_host_work--; }
    nq_cost cost=nq_cost_begin();
    for(int i=0;i<count;i++) nq_flatten(j,(const uint8_t *)(uintptr_t)handles[i],0);
    nq_end(j);
    nq_cost_end(cost);
    objc_autoreleasePoolPop(pool);
    if (!parallel) pthread_mutex_unlock(&g_sub_mu);
    pthread_mutex_unlock(&nq_snapshot_mu);
    if (profile) {
        atomic_fetch_add_explicit(&nq_snapshot_wait_ns, copying - started, memory_order_relaxed);
        atomic_fetch_add_explicit(&nq_snapshot_copy_ns, now_ns() - copying, memory_order_relaxed);
        atomic_fetch_add_explicit(&nq_snapshot_count, 1, memory_order_relaxed);
    }
    pthread_mutex_lock(&nq_mu);
    for(nq_node *node=j->first;node;node=node->next) if(node->sync_source) {
        if(node->kind==NQ_FENCE) nq_set_sync((sync_t *)node->sync_source,node->receipt); else nq_snapshot_sync(node,node->sync_source);
        node->sync_source=NULL;
    }
    j->queued_ns = profile ? now_ns() : 0;
    nq_enqueue(nq_get(q),j); pthread_mutex_unlock(&nq_mu);
}
// The window retains this logical receipt until it reacquires or finalizes that image.
// Only replay turns it into a physical display ticket; present never waits on the guest thread.
uint64_t nvn_queue_present(queue_t *q,const tex_t *t,double period,const int crop[4]) {
    pthread_once(&nq_once,nq_start); nq_job *j=calloc(1,sizeof *j); if(!j) die("queue present allocation failed");
    j->receipt=nq_new(); j->frame=dm_nvn_frame_count(); nq_node *n=nq_append(j,NQ_PRESENT);
    n->texture=*t; mtl_tex_pin(t->serial); n->period=period; if(crop) memcpy(n->crop,crop,sizeof n->crop);
    pthread_mutex_lock(&nq_mu); j->receipt->refs++; uint64_t ticket=(uintptr_t)j->receipt;
    nq_enqueue(nq_get(q),j); pthread_mutex_unlock(&nq_mu); return ticket;
}
void nvn_queue_present_release(uint64_t ticket) {
    if(!ticket) return; pthread_mutex_lock(&nq_mu); nq_put((nq_receipt *)(uintptr_t)ticket); pthread_mutex_unlock(&nq_mu);
}
static uint64_t nvn_queue_present_wait(uint64_t ticket, uint64_t serial) {
    if(!ticket) return UINT64_MAX;
    nq_receipt *r=(nq_receipt *)(uintptr_t)ticket;
    pthread_mutex_lock(&nq_mu); while(!r->published) pthread_cond_wait(&nq_cv,&nq_mu); uint64_t physical=r->present, producer=r->fence; pthread_mutex_unlock(&nq_mu);
    if(physical) mtl_present_wait(physical);
    // Preserve the logical producer and its CPU-published reports. A dropped
    // or superseded ticket falls back to the original global fence.
    if (producer > mtl_completed_fence() || !mtl_present_read_completed(physical, serial))
        return UINT64_MAX;
    return producer;
}
void nvn_queue_fence(queue_t *q,sync_t *s) {
    pthread_mutex_lock(&nq_mu); nq_queue *p=nq_get(q);
    if(p->tail) nq_set_sync(s,p->tail); else { if(s->fenced==3) nq_put((nq_receipt *)(uintptr_t)s->fence); s->fenced=1; s->fence=p->physical; }
    pthread_mutex_unlock(&nq_mu);
}
int nvn_sync_wait(const sync_t *s,uint64_t timeout) {
    if (s->fenced == 2) return mtl_wait_acq(s->fence, timeout);
    uint64_t start=now_ns(),fence=0; pthread_mutex_lock(&nq_mu);
    while(!nq_sync_encoded(s,&fence)) {
        uint64_t elapsed=now_ns()-start; if(timeout!=UINT64_MAX && elapsed>=timeout) { pthread_mutex_unlock(&nq_mu); return 0; }
        if(timeout==UINT64_MAX) pthread_cond_wait(&nq_cv,&nq_mu);
        else { uint64_t left=timeout-elapsed; struct timespec ts={(time_t)(left/1000000000ull),(long)(left%1000000000ull)}; pthread_cond_timedwait_relative_np(&nq_cv,&nq_mu,&ts); }
    }
    nq_trace_id probe = {0};
    nq_slow_capture *slow_capture = NULL;
    uint64_t published = 0;
    if (timeout && s->fenced == 3) {
        const nq_receipt *receipt = (const nq_receipt *)(uintptr_t)s->fence;
        probe = receipt->producer;
        if (receipt->slow.job) {
            published = now_ns();
            slow_capture = nq_slow_collect(receipt, start, published);
        }
    }
    pthread_mutex_unlock(&nq_mu); uint64_t elapsed=now_ns()-start;
    if (!timeout) return mtl_wait(fence,0);
    atomic_fetch_add(&g_receipt_cpu_ns,elapsed);
    uint64_t entered=now_ns();
    int ok=mtl_wait(fence,timeout==UINT64_MAX?timeout:elapsed>=timeout?0:timeout-elapsed);
    const uint64_t finished = now_ns();
    atomic_fetch_add(&g_receipt_gpu_ns,finished-entered);
    if (probe.job) LOG("[receipt-wait] frame=%llu queue=%llu job=%llu node=%u fence=%llu from=%llu got=%llu to=%llu ok=%d",
        (unsigned long long)probe.frame, (unsigned long long)probe.queue, (unsigned long long)probe.job, probe.node,
        (unsigned long long)fence, (unsigned long long)start,
        (unsigned long long)entered, (unsigned long long)finished, ok);
    nq_slow_report(slow_capture, fence, start, published, finished);
    return ok;
}
void nvn_queue_wait_sync(queue_t *q,const sync_t *s) {
    pthread_once(&nq_once,nq_start); nq_job *j=calloc(1,sizeof *j); if(!j) die("queue wait allocation failed"); j->receipt=nq_new();
    pthread_mutex_lock(&nq_mu); nq_snapshot_sync(nq_append(j,NQ_SYNC),s); nq_enqueue(nq_get(q),j); pthread_mutex_unlock(&nq_mu);
}
void nvn_queue_finish(queue_t *q) { sync_t s={0}; nvn_queue_fence(q,&s); nvn_sync_wait(&s,UINT64_MAX); nvn_sync_release(&s);
    pthread_mutex_lock(&nq_mu); uint64_t present=nq_get(q)->present; pthread_mutex_unlock(&nq_mu);
    if(present) mtl_present_wait(present);
}
void nvn_queue_forget(queue_t *q) { nvn_queue_finish(q); pthread_mutex_lock(&nq_mu); nq_queue **p=&nq_queues; while(*p && (*p)->serial!=q->serial) p=&(*p)->next; if(*p) { nq_queue *old=*p; *p=old->next; nq_put(old->tail); free(old); } pthread_mutex_unlock(&nq_mu); }
