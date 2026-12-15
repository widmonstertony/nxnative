// The v131072 network dispatcher runs on an SDK fiber. The two timer
// workers use a frame-pointer-omitting gRPC library. Only the verified
// call sites below have nonstandard frame records.
#pragma once

static uintptr_t oot_return_offset(uintptr_t pc, const char *id) {
    const module_t *m = module_of((const void *)pc);
    if (!m || strcmp(m->build_id, id) || pc - (uintptr_t)m->base >= m->text_end) return 0;
    return pc - (uintptr_t)m->base;
}
static uintptr_t oot_main_return(uintptr_t pc) {
    return oot_return_offset(pc, "e0f3ccfaf50065ae4ea01eb5aeb13b1a");
}
static uintptr_t oot_sdk_return(uintptr_t pc) {
    return oot_return_offset(pc, "1643a838814f9c10c696f930ed681e7f");
}

// The SDK fiber entry explicitly clears x29, then calls its dispatcher.
// The only accepted terminal record is the one reached by the outer Poll
// trampoline. It must be in the guest reservation, never a host stack.
static int oot_poll_fiber_root(uintptr_t caller, uintptr_t ret, uintptr_t next) {
    return !next && oot_main_return(caller) == 0x21f23c0 && oot_sdk_return(ret) == 0x16d440;
}

// The two condition-variable waits have respectively 32 and 64 bytes
// between the saved FP and the caller's SP. The common gRPC adapter
// reserves 64 bytes with a saved LR at SP+16. Its caller spills x29 as
// a general register. Follow the real saved pair, not the local in x29.
static uintptr_t oot_timer_parent(uintptr_t fp, uintptr_t top, uintptr_t sdk, uintptr_t main_pc) {
    uintptr_t offset = oot_main_return(main_pc);
    unsigned gap;
    if (offset == 0x21e70bc && oot_sdk_return(sdk) == 0x171a48) gap = 64;
    else if (offset == 0x21e70d0 && oot_sdk_return(sdk) == 0x171940) gap = 32;
    else return 0;
    if (fp > top || top - fp < gap + 64) return 0;
    uintptr_t saved; vm_size_t got;
    if (vm_read_overwrite(mach_task_self(), fp + gap + 16, sizeof saved, (vm_address_t)&saved, &got) ||
        got != sizeof saved) return 0;
    uintptr_t caller = oot_main_return(retire_frame_pc(saved));
    if (caller == 0x21e3ec8) return fp + gap + 64 + 16;
    if (caller == 0x21f9488) return fp + gap + 64 + 112;
    return 0;
}
