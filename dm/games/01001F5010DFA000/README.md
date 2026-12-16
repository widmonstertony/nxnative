# Pokémon Legends: Arceus (`01001F5010DFA000`)

Update 1.1.1 (`v262144`) over the base game, SDK 11.4.0. Game Freak's engine between Pokémon Sword's ([0100ABF008968000](../0100ABF008968000/README.md)) and the Trinity engine of Pokémon Scarlet and Legends: Z-A, on NVN, with Havok physics, Wwise sound and Pia / NPLN networking. Modules `main`, `subsdk0` (the movie module, which the profile does not load: `main` takes nothing from it the host does not supply), `subsdk1` (GLSLC) and `sdk`; the `sdk` build (`b39add63…`) is Kirby and the Forgotten Land's ([01004D300C5AE000](../01004D300C5AE000/README.md)). Started from the provisional profile the NSP script wrote from its survey (`dm/games/profile_guess.py`). Plays on the Mac at 30 fps, as on the Switch, from the first boot to free movement on the Obsidian Fieldlands beach (a short check, below). An unsigned IPA is built (4.2 GB); iOS is untested.

## What it needs

| Setting | Where | Why |
|---|---|---|
| 5 GB block: `mem_reserve 0x140000000`, `mem_alias 0x118000000` (4.38 GB), `sys_resource 0x1000000` | [`game.tsv`](game.tsv) | the NPDM declares 16 MB of system resource (virtual address memory); `nninitStartup` sets a 0.02 GB heap and initializes malloc's StandardAllocator over 32 GB of address space (`main+0x2779d8c`), which the host gives 4.06 GB ([StandardAllocators over 12 to 62 GB of address space](../../../docs/reference/memory.md#standardallocators-over-12-to-62-gb-of-address-space)) |
| Node area cut and 2 MB alignment of large regions (SDK 20's) | `dm/tools/sdk_patches.py` SDK-wide rules, `sdk` build `b39add63…` (Kirby's) | without the alignment the 4.06 GB region goes to the next 1 GB boundary past the node area and does not fit ([1 GB alignment of regions of 1 GB and more](../../../docs/reference/memory.md#1-gb-alignment-of-regions-of-1-gb-and-more)) |
| `depth_mode zero` | `game.tsv` | the game sets the near=0 depth mode, so the pipeline bases made before it runs take the `main0_z` vertex entries |
| `pad_layout full` | `game.tsv` | the 3D gamepad layout: the camera is on the right stick |
| The capture demo's empty result | [`patches.py`](patches.py) `MATCH_CUTS` | null-checks the dead weak reference at `+0x88` during field teardown ([Crash in the capture demo](#crash-in-the-capture-demo)) |

No host code keyed to this game.

## Bring-up

- **Resolved: a `Break` in `nninitStartup`** (`Break#1 reason=0` at `sdk+0x39fb54`, from `StandardAllocator::Initialize` at `sdk+0x2f98e4` ← `main+0x2779d8c`). The host's cap lowered the allocator's 32 GB to 4.06 GB, but this `sdk` build aligns a region of 1 GB or more to 1 GB, so the region would have started at alias +1 GB and ended past the 4.38 GB alias region. The SDK-wide node-area patch matched this build (implementation 3), the alignment patch had no implementation for SDK 11.4: its placement helper (`sdk+0x34e1d8`) is the SDK 12.3.9 one with 8 more bytes. It is now the alignment patch's second implementation, and both cuts are registered for this build: a build a profile was brought up on takes only registered cuts, so with this profile in `dm/games` the SDK-wide rules no longer reached it (the `Break` came back once). The region lands at alias +0.06 GB.
- **Resolved: an abort on Metal's compiler queue** a few seconds into the language screen (`[AGX] Failed assertion "error == MTLCompilerErrorNoError"` in `findOrCreateComputeFastClearPipeline`, `MTLCompilerService` crash reports in `AGCLLVMStatelessFragmentObject::buildBlendFactor`), with or without the pipeline prebuild. The pipeline was `ha_post_effects.bnsh` variation 4 (`f4f36a03b0c6691d`): an RGBA16Float target blended with destination factor `SRC1_ALPHA`, the shader writing outputs 0 and 1. A temporary log of each blended attachment in `pso_desc` named it as the last pipeline before the abort. `DM_NVN_DUAL_WANT` then listed a second one, `ff45da02e225f961`, in the first minute.
- `[RED] no render target could get an MTLTexture` once at boot ([Passes with no render target](../../../docs/reference/rendering.md#passes-with-no-render-target)); no other red line on the route below.
- The NSP script's rewrite step was reused after the alignment rule was added: it keyed only the patch files that name one of the modules' builds ([The packing script in detail](../../../docs/development.md#the-packing-script-in-detail)).

## Crash in the capture demo

Resolved ([GitHub issue #712](https://github.com/seedds/nxnative/issues/712)): root cause in the game's own field teardown and missing null check; fixed by `MATCH_CUTS` on both 1.1.1 and 1.0.0.

- **Symptom:** `CRASH sig=11 addr=0x118 pc=main+0x16e34fc lr=main+0x16e34ac` on `JobThread2`, x8 = 0, after 37 to 65 minutes of normal play on the Mac, with no `[RED]` line before it (three reporters in issue #712; also hit on 1.0.0 at `main+0x16b9b1c` on an older fork build predating the fix in [issue #1702](https://github.com/seedds/nxnative/issues/1702)). The backtrace is always `main+0x19d244c main+0x1cd25e0 main+0x1cceda8 main+0xace34c main+0x1bd9e9c`. Every crash occurred during a fade/scene transition (last frame GPU 0.8–1.2 ms, submit 0.3–1.3 ms; 69 frames after menu/dialogue `A` in one session), with the `0x1d0`-byte object's strong count at 2 (`*x25`).
- **Cause:** A scene-teardown race and missing null check in the game's own code (no host service is on the path).
  - The only call chain to `main+0x16e33ec` in `main` is `field_setup` (`main+0x1877a4c`) state `0x1b` (`main+0x187be24` → `main+0x188f00c` → `main+0x1c5532c` / `main+0x1c56008`) → `ItemChangeView` (`main+0x1a8bfd4` / `main+0x1a8c2ac`) → `main+0x1a8dc64` → `main+0x1cd88e4` → `capture_task` (`main+0x1ccec44` → `main+0x1ccf1a4`; `capture_animcfg.tracn`, `ThrowableObject`, `my_poke_ball`) → `main+0x19d2368` → `main+0x16e33ec`. Because `field_setup` is strictly linear (`0x00`..`0x21`) and always populates `[this+0x88]` from `[owner+0x68]` in state `0x18` (`main+0x1879f54` → `main+0x16dde90`) before creating `ItemChangeView` in state `0x1b`, and nothing clears `+0x88` before `this`'s destructor (`main+0x16e69fc`), `[this+0x88]` is never unset when `capture_task` runs; the crash always takes the dead `weak_ptr` path (`main+0x16e9e98` returns null).
  - `[this+0x88]` weakly references the `0x500`-byte field scene object (`main+0x16d08c0`, which holds the scene allocator at `+0x118`), whose sole long-lived strong reference is in `SceneManager`'s `scene_map` (`main+0x1d5b704`). During scene exit, `FieldTeardown` (`main+0x18756e4`) checks `task_mgr` (`[owner+0xc0]+0x78 / +0x80`) without locking `task_mgr`'s mutex (`+0x150`) in state 1 (`main+0x18757b8`, with a 300-frame timeout) before starting multi-frame teardown of `[owner+0xb8]` (`main+0x18760b4` → `main+0x18768b8`), while `ItemChangeView::Update` never checks teardown state `[owner+0x210]`. State 2 (`main+0x187588c`) waits for `[owner+0xb8]` without re-checking `task_mgr`, then erases the scene from `scene_map` at `main+0x18759f4` (`main+0x1d5bbf8` → `main+0x1d61dec` → `main+0x1d61c44`), immediately destroying the scene object while `FieldTeardown` still holds `owner` (`main+0x1875a58..0x1875aa4`) and `capture_task` on `JobThread2` holds its locked `owner` (`main+0x1ccf1d0`, keeping `owner` and `[owner+0x130]` alive at strong count 2). `main+0x16e33ec` then locks `[this+0x88]`, receives null for the dead scene object, and reads `[result + 0x118]` with no null check.
- **Fix:** `patches.py` returns the function's empty result (`{0, 0}` through `x20`) on both null paths, before taking any reference. Because the scene is already tearing down when the lock fails, the preloaded ball for the dying scene is harmlessly discarded (all 12 direct reads of `[ball+0x810]`, `main+0x19cbcd0` to `main+0x19d1fac`, null-check it). The room for the check is two of the function's five identical blocks, so the abort stub stays. It is function-matched (`MATCH_CUTS`, [function-matched cuts](../../../docs/reference/rewriter.md#function-matched-cuts-for-unregistered-builds)) and matches both 1.1.1 and 1.0.0 with the same fingerprint.
- **Checked:** `nso_match.resolve` matches the rule once with all five cuts on both 1.1.1 (`0x16e341c`..`0x16e3da4`) and 1.0.0 (`0x16b9a3c`..`0x16ba3c4`). On 1.1.1, the game boots on the Mac to the field setup with no crash (200 s), and the patched function run on the module's own bytes in a small interpreter returns `{0, 0}` on both null paths with stack and callee-saved registers restored while leaving a live object unchanged. The issue's earlier form of the cuts, with the same effect, ran about 7 hours on the Mac with no crash; its single skip hit (`id 1`, frame 142020) occurred right before the next frames loaded a new scene (133 new textures), matching the teardown race, and was followed by 55 minutes of normal play.

## Performance and memory

- On the Mac (M6): 30 fps as on the Switch (`power` lines: 30.0 fps, CPU 0.64 W, about 20% of a core), with long frames of 100–260 ms where new pipelines are first built (that run's archive was made for the near=−w depth mode, before `depth_mode zero`; the Mac build from this profile makes the near=0 bases, not measured on the route since). Resident memory 2.7 GB and 1.46 GB of Metal allocations on the beach after 7.5 minutes.

## Frame rate

- The game sets NVN present interval 2 at `main+0x2aa27a8` in 1.1.1. Its frame clock selects the 33.33 ms row of the duration table through `main+0x2783048`. The base 1.0.0 selects the same duration through `main+0x2746238`. Several systems advance by a fixed amount per update. The bait lifetime (`main+0x1cb9b6c`), dialogue printer (`main+0x2b315e8`) and demo timeline (`main+0x1458300`) all have such counters in 1.1.1. Native 60 fps needs corrections for these paths as well as the shorter clock step. [LZ&A Recomp timing research](https://github.com/MrWifi1143/LZA-Recomp/blob/LegendsA/runtime/hle/fps60.c)
- `DM_FRAMEGEN=1` in a Mac window uses the shared NVN frame generator. The game draws and updates at 30 fps. The host inserts a picture between game frames on the 60 Hz display link. On an Apple M6 Mac mini (macOS 27.2.1, 2026-12-03), the display-link trace counted 2,400 presents in 2,400 refreshes at the language screen, compared with 300 presents in 599 refreshes in the stock run. Median game frame time was 33.33 ms in both runs. Generation cost 1.7–2.6 ms median GPU time per generated picture at 1280×720. That run did not check field gameplay or iOS. [Frame generation between held presents](../../../docs/reference/frame-rate.md#frame-generation-between-held-presents)
- Mac field check (M5 Max, v1.1.1): five rapid camera recenter actions in Jubilife Village at 1920×1080 with spatial MetalFX to 3472×1953. The first two complete confidence reports after switching to fullscreen recorded 6 and 4 held pairs per 300. A lower rejection threshold could stall the entire pan when an NPC crossed the foreground. Some window edges still shimmer on fast turns. These counters measure interpolation decisions, not distinct frames shown. Outdoor battles and iOS were not checked.
- Fullscreen Mac check with the 120 Hz link and spatial MetalFX (1920×1080 to 3472×1953), using a temporary offline profile in Jubilife Village. The last seven 300-interval samples of a move and camera recenter run averaged 59.42 displayed fps. Of 2,100 intervals, 49 exceeded 21 ms. The game continued at 29.9–30.0 fps. Presentation timestamps include repeated content. This test used keyboard input and did not measure finger latency. [Frame generation pacing](../../../docs/reference/frame-rate.md#frame-generation-between-held-presents)

## Files and shaders

- RomFS 6.0 GB, 19,101 files: effects (`bin/effect`, 2.5 GB), 678 GFPAK archives under `bin/archive` (1.6 GB, every entry Oodle Kraken: [Oodle entries of GFPAK archives](../../../docs/reference/shaders.md#oodle-entries-of-gfpak-archives)), Wwise banks (`bin/sound/NX64/wwise/bank/Default.pck` is the `romfs_marker`), message tables, compiled scripts (`bin/haxe`, `.blua`), and Trinity-style model files (`.trmdl`, `.trmsh`, `.trmtr`). The game probes `arc/data.trpfd` and `arc/data.trfmd` (Trinity's pack index), which it does not ship.
- Shaders: 12,851, by where each first appears: 11,352 in the effects' particle files (`.ptcl`), 1,386 in the loose BNSH files of `system_resource/gfx2/shader` (materials, terrain, water, grass, lighting, shadows, post effects), 73 in the GFPAKs, 40 in `main`. 6,156 pixel shaders, 5,474 of them write exactly colours 0 and 1.

## Mac routes

- The work folder's `run/boot.sh <log> [secs] VAR=value…` runs `build/plahost` (a renamed copy of the host) on the NSP script's build, RomFS image and shader libraries; `run/ctl.sh` and `run/step.sh <shot> [wait] <presses…>` are Sword's (presses through `DM_CTL`, screenshots of the next frame). Run headless.
- From a fresh save (`DM_KBD=<name>` answers the name): A at the language screen (about 70 s after start with the archive opening and the first shaders), A presses through Arceus's questions and the name, the fall through the rift, waking on the beach, Professor Laventon and the three Pokémon, then the player walks (`LUp`, `LRight`).
- The route checked on the Mac: language, name, the opening, the beach with Laventon, Cyndaquil, Rowlet and Oshawott, and a walk through the grass toward the first marker. The game had not saved yet, so there is no reference save.

## Found on this game

- [Pan interpolation across moving foreground edges](../../../docs/reference/frame-rate.md#pan-interpolation-across-moving-foreground-edges) covers the Mac recenter artifacts and partial-occlusion test.
- [TonTon mouse capture lifecycle](../../../docs/reference/services.md#tonton-confines-the-mouse-in-touch-mode): click the game for mouse camera control. Window switches, Escape and F8 release it.

General changes first needed here; each applies to every game:

- **Function-matched cuts take branches inside the matched function, and read the trap word `0xe7ffdefe`** (`nso_match.py`): [Function-matched cuts](../../../docs/reference/rewriter.md#function-matched-cuts-for-unregistered-builds).
- **The node area and 32 MB region alignment cuts of `sdk` `b39add63…`, and the SDK 11.4.0 implementation of the SDK-wide alignment patch** (`sdk_patches.py` `MATCH_CUTS`; the build's row was removed on 2026-10-29, as the rules give the same cuts): [1 GB alignment of regions of 1 GB and more](../../../docs/reference/memory.md#1-gb-alignment-of-regions-of-1-gb-and-more).
- **Dual-source blending for NVN shaders** (`dmsh_entry.py` `fs_uint` `DMSH_TYPED_DUAL_FC`, `pso_desc` `pso_reads_src1`, originally `fs_dual` / `dual_want.tsv`): [A written secondary blend source (NVN dual-source blending)](../../../docs/reference/rendering.md#a-written-secondary-blend-source-nvn-dual-source-blending).
- **The NSP script's rewrite key always covers `sdk_patches.py`** (`patch_files`): [The packing script in detail](../../../docs/development.md#the-packing-script-in-detail).
- **A record that does not fit claims its position for command memory reclaim** (`hle_nvn.c` `cmd_alloc`, `hostseg_take`): from 0d103787 every frame's lent command memory stayed lent, and the host stopped at the 1 GB cap at frame 2,114 on an M3 ([issue #2717](https://github.com/seedds/nxnative/issues/2717)), here at frame 2,117 on an M4 Pro; with the fix the lent pool stays at 132 segments (33 MB) through 20,480 loans in 6 minutes from boot (2026-11-15): [A recording that runs short before it writes into the game's memory](../../../docs/reference/nvn-objects.md#a-recording-that-runs-short-before-it-writes-into-the-games-memory).
- **Stack spills inside exclusive atomic-exchange loops lowered to LSE `swpal*`** (`patch_nso.py` `exclusive_swap_spill_sites`): `main+0x1e916b8` spilled `x9` to `[sp, #0xa0]` between `ldaxr` and `stlxr` on `[sp, #0xc8]`, livelocking forever on iOS (`sp % 64 == 0x30`, same 64-byte ERG) on the black loading screen after the Arceus dialogue ([issue #2468](https://github.com/seedds/nxnative/issues/2468)); also lowers `main+0x1a5aea4`: [Stack spill inside an exclusive atomic-exchange loop](../../../docs/reference/threads.md#stack-spill-inside-an-exclusive-atomic-exchange-loop).



## iOS 16/17 fork observations

# Pokemon Legends: Arceus

Current preparation: owned update 1.1.1, main build `aee8f150dda1b5a838806e1a5ea6827a`. The full profile and shader tables are still provisional in the external game work directory. Gameplay and device validation remain open.

## Mission-completion crash tracing

Two retained Air reports, including one from the standalone app, fault at
`main+0x16e34fc`: the original instruction reads an allocator at offset `0x118`
through a null resolved scene owner. The user encountered this at mission
completion, before manually saving. These reports do not establish a save-write
failure or a GPU fault, and existing saves do not recover the unsaved mission.

Six exact-build observation sites trace resource-service initialization, owner
assignment, request entry, weak-owner resolution, the failing allocator read,
and destruction. The callback uses kernel-mediated reads, captures control-block
counts and type ancestry, and retains a 32-entry ring with thread identity. It
dumps that history before the original null read; no guest reference, register,
allocator or return value is changed. Unsupported build/layout/gate combinations
remain inactive. This is diagnostic instrumentation, not a lifetime repair or a
guarantee that another crash has the same cause. Matching rewritten code and
fixup/gate/observation tables must be delivered together.

`make -C dm/host/tests GAME=0100F43008C44000 arceus-task-trace arceus-display`
checks inaccessible/overflow/null reads, reference snapshots, bounded history,
all six callbacks, unchanged guest registers, and camera/HUD regressions without
game assets. The generic profile used to compile the tests does not select a
different game at runtime.

## Legacy iPad rendering repair

M2 build `20261029.1` installs but the user reports a gray scene. The log shows
depth pipeline rejection and real SRC1-blended fragments with two written
outputs (`f4f36a03b0c6691d_b`, `ff45da02e225f961_b`). The shared
[depth prediction and secondary blend repair](../../../docs/reference/rendering.md#legacy-depth-prediction-and-secondary-blend-sources)
preserves these outputs instead of disabling their blending. The complete M2
minimum-16.1 host and full package `20261029.2` build successfully; installation
and user evaluation are separate checkpoints.

The A10X package is still blocked by two layered shaders with vertex/storage
dependencies and eighteen genuinely used sampler sets exceeding Tier 1. The
strict audit remains enabled. Bounded image atomics alone do not establish
A10X support, and this game has not been installed on that iPad.

The exact-build display observation sites adapt six camera aspect constants and the original HUD rectangle to the current window. The original instructions and full GPR/SIMD gate preservation were inspected before enabling these sites. No executable memory is modified at runtime. The HUD table is borrowed through thread-local storage; the original table stays untouched. Geometry follows the author's [ultrawide patch](https://github.com/Fl4sh9174/Switch-Emulator-Ultrawide-FPS-Mods), parameterized for the actual device.

GFPAK type 3 archives require the game's own Oodle decoder. The earlier baseline skipped 678 archives and is not a completed build. The source survey now detects those archives before the split; corrected shaders must be rebuilt. The shared touch surface retains every native button and keyboard direction.

High frame rates: an exact-build native observation adapter now targets 30/60/120, publishing paused-aware elapsed nanoseconds and replacing two fixed animation steps. Its original instruction signatures are checked by the rewriter. CPU tests verify one second of game steps per real second at 20/30/47/60/120 fps. Like the public dynamic patch it bounds a long hitch to a 1/15-second step; under sustained rates below 15 fps the game can slow down. Real-device high-FPS and gameplay-speed validation remain open; this is not a measured 120 fps claim. Upscaling/interpolation need render-scale, motion/depth and pacing validation per device.

Air bring-up found an immediate deliberate exit 42 in `nninitStartup`, with
`sdk+0x2f98e4` returning from the allocator assertion. The SDK had the matched
62 MB node-area cuts but no large-region alignment cut. At alias base
`0x7010000000`, its 1 GB placement starts 768 MB into the alias region, so the host-capped 4.0625 GB
reservation cannot fit the 4.375 GB alias region. The exact SDK build
`b39add63421be525d352e576dab438d3` now keeps both node-area cuts and changes
the large-region alignment at `+0x34e244` from 1 GB to 32 MB. This is the
existing platform-limit mechanism documented in
[memory](../../../docs/reference/memory.md#1-gb-alignment-of-regions-of-1-gb-and-more).
Replacement build `20261028.2` and its signature passed verification. The SDK patch registry regression suite passed 15 tests. After an interrupted first wireless update, a same-bundle retry completed at 09:00 PDT with app-data and save verification. The allocator startup assertion is resolved and the intro renders with standard pipelines; full gameplay validation remains pending.

The first external exFAT build compiled all 12,782 shaders but failed while generating c1_full.tsv: AppleDouble `._*.metal` files were read as UTF-8 MSL. Both c1_guard.py and cb_extent.py now exclude those metadata entries. A regression invokes both real table tools on a valid shader beside binary sidecars and checks the real safety/extent rows. The corrected Oodle split found 12,851 shaders (69 additional keys); all compiled for the modern iOS host. The isolated iOS 16 compatibility build passed its 85-key probe, but the full set encountered a fragment image atomic operation unavailable at that deployment target. That build is paused with its cache retained; older-device support still requires a proper image-atomic compatibility path.

Air version 20261028.2 reaches the intro after the SDK allocator repair. Enabling Metal 4 pipelines then crashes Apple's MTLCompilerService in buildBlendFactor: two fragment shaders use secondary-source blend factors but their second output is emitted as MRT1 instead of color(0), index(1). The standard pipeline reports and skips the invalid PSOs rather than crashing. Versions .3–.5 deliberately kept Metal 4 unavailable pending a real dual-source variant; this is an explicitly open rendering workaround, not a completed shader fix. Temporary startup diagnostics ignored saved choices; those must be removed during delivery.

Air `20261028.3` was installed over Wi-Fi after a fresh complete191-file data backup and hash checks. The initial language menu rendered at119.96fps in the first measurement; a further33000 frames over296.341 seconds measured83.5–120.34fps, without crash markers. The default120 option and its explanation were visually verified in the Chinese launcher. Normal launcher startup and saved choices are restored. This proves the menu exceeds the old30fps cap, not open-world/battle performance or full gameplay-speed/input correctness; those remain open.

The user subsequently reported a stretched intro at43fps. The live scene log
measures roughly29–60fps with target120 still active,1920x1080 docked output,
thermal state2, and sampled GPU submissions taking17–40ms. The final bilinear
present pass is around0.5ms; changing that pass alone does not reduce the
preceding3D rendering load. Sustained120 and internal-resolution/upscaling
improvements remain open.

Static analysis found an additional camera descriptor setter at
`main+0x124ea80`: it copies descriptor aspect at`+0x20` into the camera at
`+0x240`, independently of the six constructor constants. Build`.4` adds a
byte-checked observation at`+0x124eac4` before`STR w10,[x8,#0x240]`.
It substitutes the device ratio only for the original16:9 input, preserving
square/offscreen/custom ratios and unrelated registers. The callback logs
corrections so the affected camera path can be identified in real scene logs.
Three device-ratio tests verify equal projected horizontal/vertical lengths,
custom-ratio preservation, and the existing HUD behavior;32 relevant tool
tests and the full iOS build pass. No shader-chain change is involved. This
exact-build change reaches only Arceus, so other game runtime regressions are
outside its scope. The reported cinematic's visual correction is still
unverified; the user now owns gameplay testing, and compilation/installation
of later games must not wait for an agent-driven gameplay test.

Touch throwing: the Air packing recipe enables `DM_THROW_ZR=1`, adding a
larger left-side Throw button (with a Chinese label) above the movement stick. Hold it to
prepare a throw, drag an independent right-side finger to aim, then release
the left finger to throw. It is a momentary alias of native ZR, not the ZL
focus toggle. The existing ZR stays available. Both use the same touch-owner
aggregation, so releasing either alias cannot release the other held finger;
sliding outside the shortcut retains ownership until release or cancellation.
The right camera finger keeps its ownership when crossing face buttons.
The shared frontend supports this opt-in without changing other games'
layouts or native controller/keyboard bits. Version`20261028.5` builds with
the existing exact modules, shaders, fullscreen and timing adapter retained.
Gameplay usability testing belongs to the user; installation status is in
the delivery receipt, not inferred from this source change.

### Metal 4 dual-source repair (2026-10-28)

The generic NVN offline chain now emits a distinct secondary-source entry for the two-output floating-point shaders. Both originally failing fragments (`f4f36a03b0c6691d`, `ff45da02e225f961`) with vertex `5356a9470575174c` compile on both Metal pipeline paths on an M4. The GPU regression reports 159 checks, zero failures in both TBDR modes; production NVN passes preserve extra-target clears and split dual/MRT transitions within a submission. Existing depth/stencil and texture-clear suites pass 48 and 51 checks; iOS metallib compilation also passes. Full chain 45d6a61446ec completed all 12,851 shaders on macOS/iOS with matching input stamps and generated c1/extent tables; the matching Air host passed its full Xcode build and version 20261028.6 was installed over Wi-Fi after a complete app-data backup and version readback. On-device gameplay stability of this repair remains for the user to test; no 120 fps performance claim follows from compiler correctness. The exact-build launcher restriction is removed only from the newly matched delivery. Ordinary MRT outputs, fullscreen/timing patches, and the left-hand throwing control are retained. See [dual-source blending](../../../docs/reference/rendering.md#dual-source-blending-from-output-location-1).


### Experimental image interpolation and spatial upscaling

The modern host adds a Chinese launcher choice for experimental image optical flow, alongside MetalFX spatial scaling. The exact-build defaults select native handheld mode and this combination; existing preferences are preserved. With a target above 60 and interpolation enabled, the elapsed-clock adapter requests at most 60 real frames, paired with intermediate pictures on a 120 Hz display. Turning interpolation off retains the existing real-120 target option. The counter distinguishes rendering submissions from actual displayed pictures. This is not Apple's depth/motion-based MetalFX frame interpolator, and neither sustained 120 fps nor improved latency has been measured on Air. Cuts/invalid motion keep current pixels; fast game HUD motion may still distort. The user tests gameplay after a backed-up same-bundle update. See [image optical-flow presentation](../../../docs/reference/rendering.md#experimental-image-optical-flow-presentation) for resource lifetime, pacing, fallback and tests. The shader chain and older-device compatibility work are unchanged.

### iOS Backbone input update

See [Backbone button letters and automatic touch visibility](../../../docs/reference/services.md#backbone-button-letters-and-automatic-touch-visibility). The host preserves touch layout and keyboard semantics; device button testing remains with the user.

Current M2 status (2026-10-29): minimum-16.1 build `20261029.2` was
installed with matching code/version and unchanged saved-state hashes. Both
secondary-source entries load, and the depth compiler errors no longer appear.
The user still reports a gray scene, so the rendering repair remains open;
the render-target failure and pass contents require further device diagnostics.
A10X remains uninstalled because its strict resource audit still rejects two
layered and eighteen sampler-limit paths.

### Compact binding replay repair (2026-10-29)

[Compact buffer bindings](../../../docs/reference/rendering.md#compact-buffer-bindings-lost-by-legacy-replay)
were silently discarded by this game's frozen legacy host. The production
recorder/replay regression passes 252 checks; the old host fails all 112 compact
binding checks. Minimum-16.1 build `20261029.5` includes the shared host repair
without changing the frozen shader chain. Packaging and device installation are
in progress; this does not establish a corrected picture or gameplay.

Delivery update: M2 `20261029.5` is now installed with exact executable/code-section and saved-state hashes verified. The user tests whether its gray scene is repaired. A10X remains uninstalled; its strict resource blockers are unchanged.

### iPad fullscreen HUD bounds (2026-10-29)

The user reports fullscreen UI outside the iPad picture. The shared
[narrow-screen HUD bounds repair](../../../docs/reference/rendering.md#fullscreen-hud-extends-past-a-narrow-device-canvas)
keeps the HUD inside the native canvas without stretching the camera or changing
input layout. Callback and geometry tests cover iPad ratios; updated device
builds and user evaluation are pending.

### Border correction and the atomic companion remain separate checks

The matching-chain rebuild rejects fragment `aa3ec7536a84d1e3` with
`Unproven image companion binding: border`: the upstream border rewrite added
a twin sampler and correction buffer to this shader's reflection. The legacy
renderer now binds these through its production argument encoder, including
constant sampler IDs and private argument-buffer layouts; see
[Border colours Metal has no sampler state for](../../../docs/reference/rendering.md#border-colours-metal-has-no-sampler-state-for).
Synthetic Metal GPU checks cover corrected pixels and replacing the sampler
while a submission retains its twin. The atomic-companion reflection validator
still rejects this unproven combination. This host support alone neither
completes the companion integration nor establishes A10X gameplay support.


## TonTon Mac Legends controls (2026-11-13)

The desktop input update calibrates fine mouse motion and exposes physical
keyboard Plus/Minus keys. Z-A maps the move diamond to I/J/K/L in top/left/bottom/right
order and applies the original R+right-stick camera chord during mouse focus.
See [the input contract](../../../docs/desktop-controls-upstream.md#legends-desktop-response-and-physical-keys).
The per-title host preserves its installed shader chain and game resources.
Input regressions and packaging passed; player gameplay acceptance is pending.
No save data is modified by the update.


## Apple TV Gamebox

Build 31 fixed the startup abort with the registered SDK 11.4 large-region
alignment cut; the older cached native modules contained only the two node-area
cuts. Digest-matched non-point raster companions removed the black output,
but animated models were still missing.

Build 32 binds Arceus's 64-byte transform feedback capture arguments at Metal
vertex buffer slot 14 on tvOS. A physical Apple TV loaded the game from the
library through character creation and into the first 3D beach scene, where
the starter Pokémon rendered again. The update reused the game image and
shaders already on the device. The playtest used a separate QA save with
CloudKit writes disabled; the Z-A shader marker and save listing matched
before and after the update. Later areas and long sessions were not tested.

### Retained v262144 on M2 iPadOS 16.1 (2026-12-14)

60.580 accepted `DM_ARCEUS_FPS=60` but never initialized the timing
callbacks. In Jubilife Village the game requested interval two and four
300-frame windows averaged 30.0 fps, with a GPU median around 10 ms.
Host startup now initializes the clock after module registration when
the timing gate and an explicit target are present. The build, layout and
original duration checks remain in place. The clock tests and unsigned
16.1 build passed. Control speed at 60 fps on the iPad remains unverified.

Builds 60.572 and 60.573 linked a historical host that did not include
CloudKit. The retained-framework builder now links the merged host and
checks the resulting binary for the save mount, teardown, fetch and store
functions. It accepts the original FR modules or an already upgraded FH
framework with the same three build IDs. The iOS 16.1 backend reads the
original `b-ea90ed511690` reflection with input stamp `e654725b39b5`.
Keep the shader version intact. The embedded observation IDs for camera,
HUD, timing and task tracing also belong to that build.

60.574 downloaded the existing cloud save before the first mount.
60.575 confirmed that the save was current. With automatic aspect selection
the frontend fits 1280x720 into 2732x1536 on the 4:3 screen. The iPad now
uses the reflected 64-byte vertex argument at slot 14 for skinning, as on
tvOS. Capture was observed on `3374449f919e50db_b` (975 vertices). The
player and NPC were visible in Jubilife Village. A right-side swipe
rotated the camera and a left-side drag moved the player. The centered
gear opened both the main menu and the touch controls. No manual save or
cloud upload test was performed. Render-target creation and visibility
query warnings remain open. This check covers one village scene.

On 60.594 with the per-game Docked setting and spatial MetalFX, the
effective picture in Jubilife Village was 1920 × 1080 before scaling
to 2732 × 1536. Movement and camera turns over frames 1,501–6,000
averaged 29.90 displayed fps with eight gaps over 50 ms (maximum
104.23 ms). First visits incurred texture uploads and synchronous
pipeline creation. On the repeated route, frames 3,601–5,100 averaged
29.98 displayed fps with a maximum gap of 37.52 ms and 18.00 ms
of GPU time at the 99th percentile. Thermal state stayed at zero.
