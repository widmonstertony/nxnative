# Mario Kart World (0400C3F00006E000): the rewriter's patches of this game's own code. dm/tools/patch_nso.py loads every profile's patches.py;
# MATCH_FRAME_STEP as described there ("Registered patches"). Patches of Nintendo SDK module builds are in dm/tools/sdk_patches.py
import struct
from nso_asm import ADRP, B
from nso_match import Function, MatchError, _relative

_hdr_status_sym = '_ZN2nn2vi21QueryDisplayHdrStatusEPbPNS0_15HdrOutputFormatEPtPKNS0_7DisplayE'


def _locate_mkw_frame_interval(module):
    """Locate Mario Kart World's frame-interval selector structurally without whole-function fingerprints."""
    callers = module.callers(_hdr_status_sym)
    if not callers:
        raise MatchError(f'MKW: no caller of {_hdr_status_sym}')
    img = module.image
    ldr_mode = bytes.fromhex('681242b9')       # ldr w8, [x19, #0x210]
    str_interval = bytes.fromhex('681602b9')   # str w8, [x19, #0x214]
    mov_w8_1 = bytes.fromhex('28008052')       # mov w8, #1
    matches = []

    for fn_start in sorted(callers):
        fn_end = module.functions[fn_start]
        fn = Function(module, fn_start, callers[fn_start])
        targets = fn.branch_targets()
        for site in range(fn_start, fn_end - 8, 4):
            if img[site:site + 4] != ldr_mode:
                continue
            w_cbnz = struct.unpack_from('<I', img, site + 4)[0]
            if (w_cbnz & 0xff00001f) != 0x35000008:  # cbnz w8, fixed_mode
                continue
            br_cbnz = _relative(w_cbnz)
            if br_cbnz is None:
                continue
            fixed = site + 4 + br_cbnz[1]
            # Validate fixed-mode block: sub w9, w8, #1; cmp w9, #2; b.lo interval
            if not (fn_start <= fixed <= fn_end - 12
                    and img[fixed:fixed + 8] == bytes.fromhex('090500513f090071')):
                continue
            w_blo = struct.unpack_from('<I', img, fixed + 8)[0]
            br_blo = _relative(w_blo)
            if (w_blo & 0xff00001f) != 0x54000003 or br_blo is None:  # b.lo
                continue
            interval = fixed + 8 + br_blo[1]
            if not (site < interval <= fn_end - 4
                    and img[interval - 4:interval + 4] == mov_w8_1 + str_interval):
                continue
            if site + 4 in targets:
                raise MatchError(f'MKW: unexpected branch into site+4 at {site + 4:#x}')
            if fn.uses({'x16', 'x17'}):
                raise MatchError('MKW: x16 or x17 is no longer free in frame-interval function')
            matches.append((fn_start, {'at': site - fn_start, 'interval': interval - fn_start}))

    if len(matches) != 1:
        raise MatchError(f'MKW: expected 1 frame-interval selector, found {len(matches)}')
    start, found = matches[0]
    # The optional 1.8.0 update must never veto a structural frame-interval match.
    if found == {'at': 0xa4, 'interval': 0x140}:
        try:
            found['drs'] = module.locate(0xa58, ['1308ff9b1c9191675d181465e855668cac0cdba33568ad7fceacb6292af912d6'])
        except MatchError:
            pass
    return start, found


# The framework's frame interval. Once a frame the function (main+0x3a9e28 on v0; main+0x69cbb0 on 1.8.0; x19 the framework) picks the interval in vsyncs at [x19+0x214]: its frame
# mode at [x19+0x210] is 1 = interval 1, 2 = interval 2 (the game's 30 fps mode), 0 = chosen from the frame's CPU time alone ([x19+0x128], the time to the end of the calc call; the whole
# frame's is [x19+0xe8]), so a frame that waits on the GPU keeps interval 1. The interval is added to the vsync counter the game steps by (the global at main+0x33e6ae8; 1.8.0: main+0x37c8438) and set
# as the present interval. On a Mac whose frames take longer than a vsync the game played in slow motion (seen by the user, 2026-11-08). The stub hands the interval the host's step
# instead, at most 2 (the game's own intervals), and counts the vsyncs stepped; the game's 30 fps mode stays its own and is published as a step the game fixes (state +0x24), so the
# host holds those frames 2 vsyncs. Until the host has decided a step, and at fps_target 0, the game's own choice runs. x8, x16 and x17 are free at the site (x8 is loaded there;
# _locate_mkw_frame_interval verifies neither x16 nor x17 is used in the function). Lichii (a GPL emulator; only the facts were taken) found the mode load (its commit 8f70204825:
# ldr w8,[x19,#0x210], 2 = 30 fps, CPU time at +0x128, whole frame at +0xe8); _locate_mkw_frame_interval locates both sites structurally across updates via nn::vi::QueryDisplayHdrStatus.
def frame_step(ctx):
    here, emit, fs_site, fs_put, FS_STATE_OFF, base = ctx.here, ctx.emit, ctx.site, ctx.put, ctx.state, ctx.base
    site, interval = base + ctx.found['at'], base + ctx.found['interval']
    ctx.step_max = 2   # the stub caps the step at the game's own intervals: the host holds frames at most 2 vsyncs, or hold 3 played at 2/3 speed and the debt it paid back was lost
    fs_site(site, '681242b9')       # ldr w8,[x19,#0x210]
    fs_site(interval, '681602b9')   # str w8,[x19,#0x214]: the interval, then the frame goes on
    start = here(); emit(ADRP(16, here(), FS_STATE_OFF))
    for w in (0xb9400211,   # ldr w17,[x16]          target fps (0 = off)
              0x34000211,   # cbz w17,orig (+16)
              0xb9421268,   # ldr w8,[x19,#0x210]    the game's frame mode
              0x7100091f,   # cmp w8,#2
              0x54000100,   # b.eq fixed (+8)        its 30 fps mode
              0xb900261f,   # str wzr,[x16,#0x24]    no step the game fixes
              0xb9402211,   # ldr w17,[x16,#0x20]    step in vsyncs
              0x34000151,   # cbz w17,orig (+10)     not decided yet
              0x52800048,   # mov w8,#2
              0x71000a3f,   # cmp w17,#2
              0x1a889228,   # csel w8,w17,w8,ls      at most 2
              0x14000002,   # b count (+2)
              0xb9002608,   # fixed: str w8,[x16,#0x24]   the host holds 2 vsyncs
              0xf9401a11,   # count: ldr x17,[x16,#0x30]
              0x8b284231,   # add x17,x17,w8,uxtw
              0xf9001a11):  # str x17,[x16,#0x30]    vsyncs stepped
        emit(w)
    emit(B(here(), interval))
    emit(0xb9421268); emit(B(here(), site + 4))   # orig: ldr w8,[x19,#0x210]; back
    fs_put(site, [B(site, start)], 'frame interval: the host\'s step, at most 2, unless the game\'s 30 fps mode is set (state page target fps; 0 = the game\'s choice by CPU time)')
    dynamic_resolution(ctx)

# The game's dynamic resolution (1.8.0; static analysis by another session, mkw-dynres-analysis.md, the facts below rechecked on v917504's main). It is not Ocarina of Time's
# DynamicResolutionParam controller but a GPU-load balancer: a sampler (main+0x4645d0) turns the GPU time between the frame's two timestamp reports into % of a 60 Hz frame, and once
# a frame a worker thread (main+0x147040, its one call at +0xcd0, x0 = its object + 0x58, x1 a second argument, the result never read: the caller branches on to code that writes
# x0 before reading it) runs the controller's update (main+0x151a40, 0xa58 bytes). For each of its two entries (0x588 bytes) the update compares the load with its target (92 %
# as constructed, main+0xde58c0; the tier manager main+0x370010 rewrites it to 93 % in play, 100 % on reset), moves the entry's level [entry+0x28] by (target - load) x 0.01 x its gains, clamps it to [its floor, 1.0], and updates the entry's three
# knobs from it. The level is 1.0 at construction and falls only when the load is over the target, so the controller at rest is the mode's full size (2560x1440 with the host's
# graphics scale 0, 2048x1152 in the note's older runs: the game picks the size, likely from oe::GetCurrentGraphicsScale; this stub does not). With real GPU timestamps it steps the races
# down on Macs that hold 60 fps either way (a 16 GB M6: 9-11 ms of GPU a frame, mean width 1433-1760; game note, Frame rate), and each new size is new render targets (issue
# #1823). Whether this game's load follows the resolution on Apple GPUs, as Ocarina of Time's did not, is not measured.
# The stub skips the update while DM_DYNAMIC_RESOLUTION is 0 (state +0x40 0): the controller stays as constructed, level 1.0 and the knobs at their first values; with 1 the game's
# own update runs. It sits at the update's first instruction, pacibsp (no rewrite site of the rewriter: the update's are at +0x88 on): x16 and x17 are free at a function's entry
# (AAPCS), and the ret comes before pacibsp, so x30 is returned to unsigned, as it came. What the level and the knobs drive (the follow-up of the same analysis, static): the render
# size's one consumer (main+0x474970) is floor4(clamp(viewport x render/display scale x level, 8, 16384)), so level 1.0 is the full size and the game's floor 0.65 (written each pass by
# its tier manager, main+0x370010) the 1328x748 the races dropped to; only the update writes the level. Knob B (entry+0x48, 1.0) feeds a fade (renderer +0xc30) and knob C
# (entry+0x60, 0) a feature-off bit (renderer +0x3158 bit 0): both start at full quality, so holding them keeps it. The frame interval (frame_step above) reads its own GPU time
# (display +0x128), never this controller, so the skip leaves pacing alone; the tier manager still reads the sampler and may lower its quality tier under load. Open: a run that
# reads the render size in races, menus and cutscenes with the GPU loaded
def dynamic_resolution(ctx):
    here, emit, fs_site, fs_put, FS_STATE_OFF = ctx.here, ctx.emit, ctx.site, ctx.put, ctx.state
    site = ctx.found.get('drs')
    if site is None: return   # not verified in this build: the game's own controller runs
    fs_site(site, '7f2303d5')   # pacibsp
    start = here(); emit(ADRP(16, here(), FS_STATE_OFF))
    for w in (0xb9404211,   # ldr w17,[x16,#0x40]    DM_DYNAMIC_RESOLUTION
              0x35000051,   # cbnz w17,+8            on: the game's update
              0xd65f03c0,   # ret                    off: no update, the level stays 1.0 (full size)
              0xd503237f):  # pacibsp                (on) the instruction replaced
        emit(w)
    emit(B(here(), site + 4))
    fs_put(site, [B(site, start)], 'dynamic resolution: off holds the controller at its constructed full-size level (state +0x40, DM_DYNAMIC_RESOLUTION); on runs the game\'s update')
    ctx.capabilities.add('DYNAMIC_RESOLUTION')

MATCH_FRAME_STEP = {'main': [{
    'name': 'frame interval from the host\'s step',
    'anchor': 'nn::vi::QueryDisplayHdrStatus caller selecting [x19, #0x210] frame mode and [x19, #0x214] present interval',
    'locate': _locate_mkw_frame_interval,
    'stub': frame_step,
    'reviewed': [
        {'at': 0xa0, 'interval': 0x13c},   # v0 main+0x3a9e28
        {'at': 0xa4, 'interval': 0x140},   # 1.8.0 (v917504) main+0x69cbb0
    ],
}]}

BINDING = [
    {'what': 'frame interval from the host\'s step', 'now': 'game', 'goal': 'game', 'purpose': 'frame rate',
     'why': "the game's own interval choice, located structurally in the QueryDisplayHdrStatus caller on any build keeping those mode/interval fields and free x16/x17",
     'checked': 'v0 and 1.8.0 mains: structural match and byte-identical rewrite verified offline on 1.8.0 (d00e4f39); x16/x17 unused and sites checked (2026-12-16)'},
    {'what': 'dynamic resolution: full size unless DM_DYNAMIC_RESOLUTION', 'now': 'game', 'goal': 'game', 'purpose': 'rendering',
     'why': "the game's own dynamic-resolution update, found by its function's fingerprint on any build that keeps it; switchable (DM_DYNAMIC_RESOLUTION)",
     'checked': '1.8.0 main: one function with this fingerprint, pacibsp at its start, its one caller and that the caller reads no result, by disassembly (2026-11-15); not run'},
]
