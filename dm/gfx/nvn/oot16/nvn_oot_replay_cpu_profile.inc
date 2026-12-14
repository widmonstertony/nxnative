// A bounded in-process replay profile for iOS devices that cannot run sample.
#include <dlfcn.h>
#include <mach/arm/thread_status.h>
#include <ptrauth.h>

enum { OOT_REPLAY_PC_SLOTS = 8192 };
typedef struct {
    uintptr_t pc;
    unsigned hits;
} oot_replay_pc;

static int oot_replay_pc_compare(const void *first, const void *second) {
    unsigned left = ((const oot_replay_pc *)first)->hits;
    unsigned right = ((const oot_replay_pc *)second)->hits;
    return (left < right) - (left > right);
}

enum { OOT_REPLAY_STACKS = 640, OOT_REPLAY_STACK_DEPTH = 10 };
typedef struct {
    thread_t thread;
    uintptr_t stack_base, stack_top;
    bool capture_stacks;
} oot_replay_profile;
typedef struct {
    uintptr_t pcs[OOT_REPLAY_STACK_DEPTH];
    unsigned depth;
} oot_replay_stack;

static void oot_replay_read_stack(const oot_replay_profile *profile, oot_replay_stack *out) {
    if (thread_suspend(profile->thread) != KERN_SUCCESS) return;
    arm_thread_state64_t state;
    mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
    if (thread_get_state(profile->thread, ARM_THREAD_STATE64, (thread_state_t)&state, &count) == KERN_SUCCESS) {
        const uintptr_t pc = arm_thread_state64_get_pc(state);
        uintptr_t frame = arm_thread_state64_get_fp(state);
        if (pc) out->pcs[out->depth++] = pc;
        while (out->depth && out->depth < OOT_REPLAY_STACK_DEPTH && !(frame & 15) &&
               frame >= profile->stack_base && frame <= profile->stack_top - 2 * sizeof(uintptr_t)) {
            uintptr_t pair[2];
            vm_size_t size = 0;
            if (vm_read_overwrite(mach_task_self(), frame, sizeof pair, (vm_address_t)pair, &size) != KERN_SUCCESS ||
                size != sizeof pair)
                break;
            const uintptr_t address = (uintptr_t)ptrauth_strip((void *)pair[1], ptrauth_key_return_address);
            if (!address) break;
            out->pcs[out->depth++] = address - 1;
            if (pair[0] <= frame) break;
            frame = pair[0];
        }
    }
    thread_resume(profile->thread);
}

static void oot_replay_print_stack(unsigned id, const oot_replay_stack *stack) {
    for (unsigned n = 0; n < stack->depth; ++n) {
        Dl_info info = {0};
        const uintptr_t pc = stack->pcs[n];
        const bool mapped = dladdr((void *)pc, &info) && info.dli_fbase && info.dli_fname;
        const char *file = mapped ? strrchr(info.dli_fname, '/') : NULL;
        MLOG("Ocarina replay CPU stack: sample=%u level=%u image=%s offset=%#llx symbol=%s",
            id, n, file ? file + 1 : mapped ? info.dli_fname : "-",
            (unsigned long long)(mapped ? pc - (uintptr_t)info.dli_fbase : 0),
            info.dli_sname ?: "-");
    }
}

static void *oot_replay_sample(void *data) {
    oot_replay_profile profile = *(oot_replay_profile *)data;
    free(data);
    thread_t thread = profile.thread;
    oot_replay_stack *stacks = profile.capture_stacks ? calloc(OOT_REPLAY_STACKS, sizeof(*stacks)) : NULL;
    unsigned nstacks = 0;
    oot_replay_pc *samples = calloc(OOT_REPLAY_PC_SLOTS, sizeof(*samples));
    unsigned running = 0, sleeping = 0, missed = 0;
    if (samples) {
        pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
        for (unsigned n = 0; n < 3200; ++n) {
            usleep(1400);
            thread_basic_info_data_t info;
            mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
            if (thread_info(thread, THREAD_BASIC_INFO, (thread_info_t)&info, &count) != KERN_SUCCESS)
                break;
            if (info.run_state != TH_STATE_RUNNING) {
                ++sleeping;
                continue;
            }
            arm_thread_state64_t state;
            count = ARM_THREAD_STATE64_COUNT;
            if (thread_get_state(thread, ARM_THREAD_STATE64, (thread_state_t)&state, &count) != KERN_SUCCESS) {
                ++missed;
                continue;
            }
            const uintptr_t pc = arm_thread_state64_get_pc(state);
            if (!pc) { ++missed; continue; }
            const uintptr_t bucket = (pc >> 6) << 6;
            size_t slot = (bucket >> 6) % OOT_REPLAY_PC_SLOTS;
            // At most 3200 entries can occupy the 8192-slot table.
            while (samples[slot].pc && samples[slot].pc != bucket)
                slot = (slot + 1) % OOT_REPLAY_PC_SLOTS;
            samples[slot].pc = bucket;
            ++samples[slot].hits;
            ++running;
            if (stacks && nstacks < OOT_REPLAY_STACKS && !(n & 3)) {
                oot_replay_read_stack(&profile, &stacks[nstacks]);
                if (stacks[nstacks].depth) ++nstacks;
            }
        }
        qsort(samples, OOT_REPLAY_PC_SLOTS, sizeof(*samples), oot_replay_pc_compare);
        MLOG("Ocarina replay CPU PC samples: %u running, %u waiting, %u unavailable", running, sleeping, missed);
        for (size_t i = 0; i < 80 && samples[i].hits; ++i) {
            Dl_info info = {0};
            const uintptr_t pc = samples[i].pc;
            const bool mapped = dladdr((void *)pc, &info) && info.dli_fbase && info.dli_fname;
            const char *file = mapped ? strrchr(info.dli_fname, '/') : NULL;
            MLOG("Ocarina replay CPU PC: hits=%u image=%s offset=%#llx symbol=%s",
                samples[i].hits, file ? file + 1 : mapped ? info.dli_fname : "-",
                (unsigned long long)(mapped ? pc - (uintptr_t)info.dli_fbase : 0),
                info.dli_sname ?: "-");
        }
        free(samples);
    }
    for (unsigned n = 0; n < nstacks; ++n) oot_replay_print_stack(n, &stacks[n]);
    free(stacks);
    mach_port_deallocate(mach_task_self(), thread);
    return NULL;
}

static void oot_replay_sample_maybe(void) {
    static uint64_t last_frame = UINT64_MAX;
    static bool started;
    if (started || DM_GAME_PROGRAM_ID != UINT64_C(0x0400486024DEC000)) return;
    const uint64_t frame = atomic_load_explicit(&g_cur_frame, memory_order_relaxed);
    if (last_frame == frame) return;
    last_frame = frame;
    const char *option = getenv("DM_NVN_OOT_REPLAY_CPU_PROFILE");
    if (!option || (strcmp(option, "1") && strcmp(option, "2"))) return;
    const char *after = getenv("DM_NVN_OOT_REPLAY_CPU_PROFILE_FRAME");
    if (after && frame < strtoull(after, NULL, 10)) return;

    oot_replay_profile *profile = malloc(sizeof(*profile));
    if (!profile) return;
    pthread_t sampler, self = pthread_self();
    const uintptr_t top = (uintptr_t)pthread_get_stackaddr_np(self);
    const uintptr_t size = pthread_get_stacksize_np(self);
    *profile = (oot_replay_profile){.thread = mach_thread_self(), .stack_base = size <= top ? top - size : top,
        .stack_top = top, .capture_stacks = option[0] == '2' && size > 2 * sizeof(uintptr_t) && size <= top};
    const int error = pthread_create(&sampler, NULL, oot_replay_sample, profile);
    if (error) {
        mach_port_deallocate(mach_task_self(), profile->thread);
        free(profile);
        MLOG("Ocarina replay CPU sampler could not start (%d)", error);
    } else {
        pthread_detach(sampler);
        MLOG("Ocarina replay CPU sampler started on frame %llu", (unsigned long long)frame);
    }
    started = true;
}
