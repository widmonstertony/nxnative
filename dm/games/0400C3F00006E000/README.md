# Mario Kart World (`0400C3F00006E000`)

A Switch 2 game. Brought up on the base game (v0), SDK 19.3.3 built for the Switch 2 (`sdk` names its spec `Ounce`), NVN2 API 231.16. Nintendo EPD's engine (sead / agl / gsys, Phive, Havok, Pia), modules `main`, `subsdk0` (a Mono runtime, `nn::ecli`) and `sdk`. **Reaches a race on the Mac** (M6, 16 GB): the title, the main menu, the Single Player and Grand Prix menus, character, kart, cup and class selection, the Mushroom Cup's opening and the first race of Mario Bros. Circuit at 50cc, driven with items, at 60 fps on that Mac (see [Frame rate](#frame-rate)). Update 1.8.0 is packed from a profile derived from this one. Its Mac race test and reported iOS gameplay are in [1.8.0](#180).

## What it needs

| Setting | Where | Why |
|---|---|---|
| `sys_resource 0x4000000` | [`game.tsv`](game.tsv) | the NPDM declares 64 MB of system resource: virtual address memory on, and `nninitStartup` still sets a heap |
| `app_pool 0x240000000`, `mem_reserve 0x320000000`, `mem_alias 0x100000000` | `game.tsv` | the Switch 2's 9 GB, as Donkey Kong Bananza's. `SetHeapSize` asks for 0x1dbc00000 (7.43 GB; 1.8.0 asks 0x1de400000 by pull request #1116), and with a 7.5 GB heap region the first boot stopped there (`SetHeapSize OOM`): an 8 GB heap region. The alias region is mapped up to +1.75 GB by the title |
| `modules main subsdk0 subsdk1 sdk` | `game.tsv` | the base game has no `subsdk1`; each build row names its own modules ([A version without one of the profile's modules](../../../docs/reference/packing.md#a-version-without-one-of-the-profiles-modules-stops-the-host-at-boot)) |
| `romfs_marker Movie/StaffRoll_00.webm` | `game.tsv` | a file of both versions' RomFS |
| Dynamic-resolution stub (1.8.0) | [`patches.py`](patches.py) (frame step rule, `others`) | full size unless the launcher's Dynamic resolution is on ([Dynamic resolution](#dynamic-resolution-180-experimental)) |

Render conditions, which the host evaluates for every game ([Conditional rendering evaluated at replay](../../../docs/reference/rendering.md#conditional-rendering-evaluated-at-replay); until 2026-11-12 the profile key `render_cond`): agl wraps its clears in render conditions, as in Donkey Kong Bananza and Splatoon Raiders; not tried without it here.

## Files

- Packed from a dump folder (`base/` only) with [`scripts/pack_dump.py`](../../../scripts/pack_dump.py): 205,902 RomFS entries, 21.7 GB.
- `shader_map.tsv` lists 11,558 shaders (726 compute, 18 mesh, 7,261 pixel, 7 task, 3,546 vertex) from `Shader/` (bfsha, `Drive.Nin_Ounce_NVN2.release.sarc.zs`), `Lib/` (agl, gsys), `Effect/`, `Layout/` and `main` (40 shaders).
- The rewriter (`dm/tools/patch_nso.py`) rewrites the three modules with no cut. The SDK-wide address region rules of `dm/tools/sdk_patches.py` match no function of this `sdk`.

## Shaders

The registered v0 split resolves the strict packing failure. First-copy selection changes 36 map rows, 31 from the BNSH at `0x3328000` and 5 from `0x3345000`. There are 22 source-label changes and 14 additional index-only changes. The 96 embedded occurrences form 40 keys, and all 22 duplicate groups have byte-identical complete controls and code. The full first-copy and last-copy splits emit the same 11,558 records byte for byte by key. The 726 shader facts, 5,171 shader pairs and 4,377 supplemental pairs each match the registered table. [Issue #2950](https://github.com/seedds/nxnative/issues/2950)

The v0 split also verifies the BAHS record filter. It rejects two candidates for the already-removed `agl_common.sharcb` key `9b3f57f8a4011005` and one candidate at `0x2efac` in `DrivePassShaderDefault.sharcb`. All three candidates lie outside the binary entry slots. The v0 map drops the remaining key `492c73d1f5f3d6d6`, so the next 1,079 rows in `vs_shader.bin` each decrease by one index. That removal and reindexing reproduce the last-copy map in order. [BAHS record validation](../../../docs/reference/shaders.md#a-control-sections-words-read-as-a-bahs-entry)

The standard Mac app build passed strict packing on macOS 27.2.1 with Xcode 27.2. Chain `8d8fd1496933` built the host, all 11,558 Metal libraries, 9,548 render pipeline bases and 726 compute pipelines for `applegpu_g16s`. The signed app contains the verified map and pair tables, and its constant-buffer tables and library carry the same input stamp. Gameplay and iOS were not rerun for this refresh.

The Mac shader build relies on four general changes.

- 25 are task and mesh shaders (7 task, 18 mesh), which the split used to file as vertex and domain: [NVN2 task and mesh shaders](../../../docs/reference/shaders.md#nvn2-task-and-mesh-shaders). They draw the bushes and grass tufts beside the track.
- 8 pixel shaders use UP2UR with masks 8 and 0x40, and one compute shader (`ab77eaee44cfef88`) SURED: [Ampere shader code](../../../docs/reference/shaders.md#ampere-shader-code-switch-2).
- The 168 compute shaders of `DrivePassShaderDefault` that declare 48 KB of shared memory build since [Compute shared memory past 32 KB](../../../docs/reference/shaders.md#compute-shared-memory-past-32-kb); before it, the 3D scene of the title had sky and clouds over black geometry. A probe on the base game (2026-11-09) counted their dispatches from the title to the first race: all direct, of 1 to 3 workgroups, 700 to 2,400 every 300 frames before the race and 6 a frame in it, so the slices indexed modulo 512 they had before never collided here (pull request #1242).
- `dcb0504c844f1ecc` copies a flat per-primitive attribute into an R8Uint target, so it needs the integer entry point `fs_uint` now gives such a shader.

### RomFS duplicate controls

Two v0 RomFS keys have copies whose complete controls differ. The full first-copy and last-copy splits choose the same record for each key. Within each group the stage and code match, and the original program starts with an unconditional Ampere `EXIT`.

- **Compute `134406a70d2133de`.** Its 11 occurrences have three local sizes at control offset `0x58`, `32×1×1` (registered), `1×1×1`, and `8×4×1`. Swapping the control bytes with the registered facts held fixed produced identical output. Using each control's local size in the facts changed only SPIR-V `LocalSize` and the reflected dimensions the host uses for dispatch. The generated MSL and Metal libraries were byte-identical. On an Apple M4 Pro, the empty kernel completed both direct and indirect Metal dispatches at all three sizes.
- **Pixel `9bff82dccc5b4c09`.** Its 100 occurrences have two values, 0 and 1, at control byte `0x5d`. Both variants produced byte-identical SPIR-V, reflection, MSL, and Metal libraries.

The v0 Mac trace on chain `8d8fd1496933` covered boot, the title screen and Grand Prix menus, and Mario Bros. Circuit at 50cc with the kart stationary. It reached frame 12,600 and recorded 119 compute and 1,106 render pipeline entries. Neither key appeared in the program-load, draw, dispatch, or pipeline logs.

## Rendering

The game draws into the top left 2048x1152 of a 3840x2160 window texture and crops the window to it, so screenshots are taken with `DM_NVN_SHOT_OUT=1920x1080` (`play.sh` in the work folder does).

On the way to the title:

1. Every command buffer failed with `kIOGPUCommandBufferCallbackErrorOutOfMemory` and no frame was presented: six terrain arrays of 8192x8192x68 (two BC6H of 5,803 MB, four ASTC 8x8 of 1,451 MB), made whole, took more than the Mac's memory ([Large sparse textures as Metal placement sparse textures](../../../docs/reference/nvn-objects.md#large-sparse-textures-as-metal-placement-sparse-textures)).
2. Black geometry under the sky: the 48 KB compute shaders' dispatches were skipped ([Shaders](#shaders)).
3. 611 pixel shaders refused at load: [Uniform references past the first kilobyte](../../../docs/reference/shaders.md#uniform-references-past-the-first-kilobyte).

To the race:

4. `CRASH pc=0` from `main+0x19e77a0` when the cup's opening movie starts: `nn::syncpt::sdk::TryWaitSyncPointEvent` went through the SDK's null table, as `CreateSyncPointEvent` did on Donkey Kong Bananza; the host answers it from the event's SystemEvent (`hle_codec_video.c`). The movie player is in `main` and takes SDK 19's decoder forms ([SDK 19's decoder forms](../../../docs/reference/movies.md#sdk-19s-decoder-forms)): VP9 at 2560x1440.

After a race:

5. `game called nn::diag abort` with Result 0x1c286f (nn::codec 3604) on `VideoDecoderThread`, about 1 time in 5 before the post-race picture: registered decoder buffers were pre-signalled at generation 0 instead of waiting for a decoded picture ([Registered decoder buffers signalled before a picture was decoded](../../../docs/reference/movies.md#registered-decoder-buffers-signalled-before-a-picture-was-decoded)).

## HDR

Current: Game's HDR (`DM_HDR=2`) shows the game's own HDR picture, and BT.2446 (`DM_HDR=1`) the inverse tone map of its SDR picture ([HDR output](../../../docs/reference/rendering.md#hdr-output), [vi HDR status](../../../docs/reference/services.md#vi-hdr-status)).

- The game calls `nn::vi::QueryDisplayHdrStatus` and `QueryDisplayHdrPaperWhite` (on 1.8.0 its patched frame-interval function `main+0x69cbb0` calls the status query) and sets the layer HDR metadata.
- Run on the Mac (Mac17,6, M5 Max, macOS 27.2.1, the built-in XDR screen, local v0 build) in all three modes, switched from Window › HDR, with a host from before the per-frame vi answer and the dropped drawable. With Game's HDR, vi reports HDR, the game recreates its window as `0x3D` (RGB10A2) and the present takes the PQ route. The game sets the standard content luminance range to 0..222 nits and the extended one above the peak vi reports: 0..3,129 nits at a reported peak of 1,737 (headroom taken as 8.56). This build set no Bezier curve. BT.2446 ran at L_HDR 1,737 nits.
- Measured from macOS HDR window captures (a window capture, not a panel measurement) at the start of the first race, linear luminance relative to SDR white:

  | Mode | Peak | 99.9 % | 99 % | Capture headroom |
  |---|---|---|---|---|
  | Game's HDR | 1.77 | 1.76 | 1.67 | |
  | BT.2446 | 8.64 | | 8.00 | 8.86 |

  Game's HDR stays within about 1.8 x SDR white in that frame, while vi reported peaks up to 1,737 nits (8.56 x SDR white) in that run.
- Colors outside BT.709 (current): its PQ window holds them. On the title frame (raw window values, a built-in XDR screen, peaks of 1,000 to 1,330 nits told) 0.9-3.1 % of the lit pixels lie outside BT.709, and clipped at 0 about 2 % moved by a ΔE_ITP above 10, up to 31. The title draws at most 175 nits while it declares up to 2,396. Kept since [HDR colors more saturated than Off](../../../docs/reference/rendering.md#hdr-colors-more-saturated-than-off-and-off-after-hdr).

## Frame rate

The host handles [cube face splitting and pass merging](../../../docs/reference/rendering.md#a-draw-into-the-six-faces-of-a-cube-level-at-once-ran-short-of-threads) and [guest compute dispatch ordering](../../../docs/reference/frame-rate.md#compute-dispatches-that-wait-for-each-other). The shader chain [compares bounded uniform reads by row where it can prove the component is in range](../../../docs/reference/shaders.md#reads-past-a-uniform-bindings-size). The performance measurements are recorded with those mechanisms.

The first race on the 16 GB M6, in order of the fixes:

| Host | Frame p50 | Frame p95 | Submit |
|---|---|---|---|
| First race | 96-117 ms | about 280 ms | |
| A placement sparse texture no longer copied whole on its first view (389 MB) | about 22 ms | 100-155 ms | 11 ms |
| The sparse pool's change log instead of a walk of the page table per lookup, a cached pool span in the dirty tracker | 16.5 ms | 33-85 ms | 4-6 ms |
| [Large pools wrapped in chunks](../../../docs/reference/nvn-objects.md#large-pools-wrapped-in-chunks) | 16.1-16.7 ms | 17-33 ms | 4-6 ms |
| The task and mesh draws, now that they run | 15.9-17.2 ms | 21-31 ms | 4-6.5 ms |
| Real terrain and the whole scenery lists | 15.5-16.5 ms | 21-33 ms | 3.7-5.2 ms |

GPU time is about 8.3 ms a frame without the mesh draws and 8.6 to 9.3 ms with them; the numbers after this are from before them. Over 3,900 frames of the race (frames 8100 to 12000) the worst frame of each 300 is usually 35 to 65 ms, with five of the fourteen stretches reaching 140 to 233 ms; pipelines that compile at first use account for some of them (one took 703 ms in an earlier run), and there is no prewarm list yet. No out-of-memory error came. The residency set is 7.1 GB (shared buffers 1,554 MB, textures 2,011 MB, placement heaps 3,328 MB, private 192 MB), wired memory steady at 9.6 to 9.8 GB, about 6.5 GB of swap in use with 130 MB free. Taking the terrain tiles from their storage costs about 8 ms at the 95th percentile on this Mac (rule off in the same build: 17-24 ms) and 0.24 GB of GPU memory, with resident memory the same at 12.8 GB. It is not a leak, but runs of one build vary a lot with the Mac's memory state: another run right after a regression reached 35-56 ms and 13.8 GB resident with 8.5 GB of swap. Not measured on a Mac with more memory, or on iOS, where the address space is far smaller.

On a 16 GB M1 Pro (2026-11-04) the same race kept its frame median at 25 to 28 ms, the GPU taking about 24 ms of it. Before [Physical pages mapped at several places of a placement sparse texture](../../../docs/reference/nvn-objects.md#physical-pages-mapped-at-several-places-of-a-placement-sparse-texture), the placement heaps reached 2.75 GB within three minutes, wired memory 8.7 GB, and the system swapped (frames to 50 ms). With it, the heaps stayed at 1 GB and wired memory at about 7 GB over five minutes, with no swap growth; two Grand Prix in one session (about 30 minutes) played at a race median of 25 to 27 ms, with single frames of 100 to 200 ms now and then.

On the 16 GB M6 (2026-11-04, a host on the older chain `475a55e74858`, the Mac also swapping for another session's game for part of the run), the first race with those shared tiles: 4 heaps (1,024 MB) where the run above had 12 (3,072 MB), resident memory 11.3 GB where it had 12.8 GB, the frame median 16.7 ms and the 95th percentile 17 to 20 ms over 2,400 frames, no out-of-memory line. The run was minutes long, so it does not show that [issue #1193](https://github.com/seedds/nxnative/issues/1193)'s crash after 16 minutes is gone.

Dynamic resolution reads the GPU time between the frame's timestamp reports, as on Donkey Kong Bananza (same engine), so it needs real report times: [GPU timestamps per submission segment](../../../docs/reference/frame-rate.md#gpu-timestamps-per-submission-segment), every game's since it moved from profiles into the host. With one time for the whole submission the difference read about 0 and the scene kept 2048x1152 however long the GPU took. On a 16 GB M1 Pro (2026-11-04, main `777a5f6c`, [PR #1229](https://github.com/seedds/nxnative/pull/1229)) segment times, the GPU's idle gaps then still counted, stepped the first race's scene down to 1328x748, and the race (frames from 160 to 196 s, two alternating runs each, `DM_NVN_GPU_TS=submission` for the old behaviour) went from 33.4–33.6 to 42.2–42.3 fps, the GPU p50 from 26.8–28.3 to 20.8–22.4 ms. With the gaps counted, distant mountains and bridges flickered on the title screen and in free roam on an M5 ([PR #1350](https://github.com/seedds/nxnative/pull/1350)): about 5–6 ms of a frame was the GPU waiting for the host, the controller read it as over budget, and the render size swung from frame to frame. Without the gaps (the default now) no M1 Pro run has been made: it should keep a higher render size than 1328x748, at a frame rate that may be below 42 fps. On the 16 GB M6 (2026-11-11, first race, host pinned to chain `cb2e91c138e3`, `DM_NVN_GPUPROF` every 200 or 600 frames for the scene size) the GPU's idle gaps inside a submission are under 0.5 ms a frame, so leaving them out changes nothing there, but real report times do: the game reads its GPU time of 9 to 11 ms and steps its scene below 2048x1152 in most race frames (mean width 1433–1760 over three runs, 2 of 50 profiled frames at full width), where one time per submission kept it at full width in 18 of 34 (mean 1710–1872). Every run held 60 fps at the median; frames over two vsyncs per 2,400 were 12 and 17 with one time per submission, 19, 229 and 50 with segment times, and the long frames have no upscaler or texture churn behind them, so whether segment times cost smoothness here is not settled.

Since the race resizes, its render targets change size nearly every frame (1480x832, 1544x868, 1548x868, 1488x836 and their halves and quarters, issue [#1823](https://github.com/seedds/nxnative/issues/1823), current): each new size was new Metal memory, 1,100–2,400 residency commits and 3–6.7 GB added every 300 frames on the 16 GB M6, against about 100 MB in a race at one size, with the replay's CPU time up by 1.5–2.5 ms a frame. [Render targets that move with the dynamic resolution](../../../docs/reference/rendering.md#render-targets-that-move-with-the-dynamic-resolution-get-new-metal-memory-each-time) now takes them, their family heaps and their feedback snapshots from recycled heaps: in one run with two outside GPU loads (so that the resolution moved), alternating old and new every 600 frames, 970 → 272 residency commits and 1.8 → 0.34 GB added per 300 frames, replay CPU 6.94 → 6.36 ms a frame, frame and GPU times unchanged (2026-11-11, main a77c0ee8). The rest of a resize's cost (a new texture, its fill and the takeover of the old size) and the M4 at 3.1 GHz, where the issue's drop to 30 fps was seen, are open. Whether the game resizes depends on its GPU time: with one outside load on the M6 it held 2044x1148 in some runs and moved in others.

Game speed: the framework picks each frame's interval, 1 or 2 vsyncs, which the game steps by (the function at `main+0x3a9e28` on v0, its mode at `[x19+0x210]`: 1 = 60 fps, 2 = the game's 30 fps mode, 0 = chosen from the frame's CPU time alone). Frames that waited on the GPU kept interval 1 and played in slow motion, as the user saw on a slower Mac. With `fps_target 60` the interval is the host's frame step, at most 2, and the game's own 30 fps mode stays its own ([A fixed frame step plays in slow motion on a slow Mac](../../../docs/reference/frame-rate.md#a-fixed-frame-step-plays-in-slow-motion-on-a-slow-mac)), a stub placed by its function's fingerprint ([`patches.py`](patches.py); 1.8.0's function has its own, see [1.8.0](#180)). Mac runs on the 16 GB M6 (2026-11-08, a test host on the libraries of chain `1d619d0f520b`): the user's session held 60 fps (game time 0.977 in the one window with 3-vsync holds, where the game steps 2, else 0.999); at `DM_FPS_TARGET=30` every frame was held 2 vsyncs, game time 0.996 of real time, into a Grand Prix race. Those figures are the stub's own count; the Grand Prix shows no race clock, and a check against Time Trials' clock has not been run.

The 0.977 window was the host holding frames 3 vsyncs while the stub stepped 2: the stub now declares its largest step, 2, and the host holds and pays back within it ([Frames held longer than the game's largest step](../../../docs/reference/frame-rate.md#frames-held-longer-than-the-games-largest-step)). On an M4 Max (issue [#1823](https://github.com/seedds/nxnative/issues/1823), 2026-11-11, the reporter's numbers) races ran at about 40 fps with the hold and 60 without it (`DM_FPS_HOLD=off`: 1,800 of 1,800 frames at hold 1 per window, 57.5–61 fps, game time 0.99–1.02, about 28% of frames late by a few ms), 6.6 ms of GPU time in the long frames: three near-miss frames in a row stepped to 30 about once a second. The hold now rises only when the frames also fall short of 60 on average ([Three late frames among frames on time raised the hold](../../../docs/reference/frame-rate.md#three-late-frames-among-frames-on-time-raised-the-hold)). The reporter's retest (2026-11-12, `8a5c5e7e`, 144 Hz screen) confirmed it: most windows at 1,800 / 0 / 0, game time 1.003–1.013. Five one-second dips to 30 were left, four of them just after a single long frame of 43–68 ms (693 first texture uploads; shader libraries and a hybrid pipeline; two with nothing listed). A stall now no longer counts toward that average ([A lone stall among near-misses raised the hold](../../../docs/reference/frame-rate.md#a-lone-stall-among-near-misses-raised-the-hold), resolved in `t_fstep` with the reporter's numbers; not retested on the M4 Max). Open: the stalls themselves. At two of the rises the logged cost was 0.42–0.48 vsyncs on the stall's own present, which suggests the time went to the acquire's wait rather than the game's work, if `[longframe]`'s frame numbers match the presents.

On the M5 Max, two windowless v0 runs of Time Trials from copies of the same test save measured the actual HUD clock. The 60 FPS setting on Crown City recorded 8.533 game seconds in 8.549 wall seconds (0.998×), averaging 55.1 rendered fps during the timed segment. With the host's pacing and frame-step patch bypassed for diagnosis, the ice track recorded 12.326 game seconds in 8.523 wall seconds (1.446×), averaging 86.7 rendered fps. The tracks differed, so the driving distance is not comparable. The ratio closely follows rendered fps divided by 60. The original game advances its integer race clock at the faster frame cadence; this needs a simulation timing change before an uncapped setting can be offered.
### Submission streaming

[Submission streaming](../../../docs/reference/frame-rate.md#a-submission-copied-whole-before-its-first-commands-could-start) removes the wait for the game thread to copy the whole submission before replay starts. In the author's [PR #2996](https://github.com/seedds/nxnative/pull/2996) tests, v1.0 on a 36 GB M3 Max (AC power, macOS 27.0.1, Xcode 27.2, chain `03a3ac831bfb`) alternated streaming off and on every 300 frames in Mario Bros. Circuit, with the starting phase reversed in a second run. After dropping each phase's first 75 frames, the 2,700-frame samples improved from 76.1 to 81.7 fps docked (frame p50 12.61 to 11.62 ms) and 97.9 to 108.4 fps handheld (10.00 to 8.97 ms). Separate capped runs improved from 57.35 to 59.86 fps; two-vsync holds fell from 62 to 0 of 1,800 frames.

**Open:** the first fixed-setting docked streaming run had a 2,917.42 ms wall-time outlier at frame 2212, with 15.09 ms of GPU time and no new pipeline or shader library. Its cause is unknown; those counters do not establish a scheduling, memory or queue cause. The reversed-order fixed comparison did not repeat it (longest frame 20.25 ms on main, 34.67 ms with streaming). The original M3 Max run's raw logs and thread samples were not available for this review.

Current-main validation (2026-11-21): on the 16 GB M6, macOS 27.2.1, Xcode 27.2, local 1.8.0 build and chain `df1800562702`, main `d0824312` and streaming built all 11,601 shaders with identical outputs and passed all 9,591 pipeline interfaces. Both completed the 200-second Grand Prix route (frames 9,749 and 11,479), with no new red diagnostic. A native sampling attempt overlapped the baseline's long stalls and timed out, so that pair's performance figures are not used to claim a speedup. Its guest dumps show the main thread waiting for workers or an NVN fence, and other submitters waiting for the submission mutex; they do not identify its holder or explain the original M3 Max event.

A separate 200-second run reused the warmed pipeline archive and alternated `DM_NVN_SUB_STREAM=ab` every 300 frames (`DM_AB=300`), with no native sampler. It passed the route at frame 11,503, with no 500 ms hitch dump after the first 100 seconds. The largest frame in that interval was 397.16 ms with streaming off. This does not reproduce or explain the original 2.9-second event. In the 150-190 s window, discarding each phase's first 75 frames, both modes had a 16.65-16.66 ms median at the 60 fps target; one alternating run across changing race scenes is not a new measurement of the author's uncapped gains.

## Terrain and movies

The flat ground with blocky seams behind the title and the menu was terrain tiles the CPU wrote with no flush, read as zeros: [Uncompressed storage the CPU wrote, in a pool the GPU has not written](../../../docs/reference/nvn-objects.md#uncompressed-storage-the-cpu-wrote-in-a-pool-the-gpu-has-not-written). The title now shows real terrain, with hills, lawns and road edges.

The Mushroom Cup's opening movie plays: VP9 at 2560x1440, 1,423 pictures over about 25 s of frames at steady pacing, with correct colours. It used to show the last 3D frame, which [Textures of an sRGB / linear pair over the same storage](../../../docs/reference/rendering.md#textures-of-an-srgb--linear-pair-over-the-same-storage) fits.

## Vanishing scenery

Whole groups of trees and bushes vanished or appeared in one frame while the camera barely moved, for hundreds of frames, in the title scenes and while driving. The culling shader (`e04783bda5a52269`) reads a list that `2ce9071c2f22d74f` rebuilds every few frames, and a race in that shader's reset lost entries: [A store only a dispatch's first invocation makes](../../../docs/reference/shaders.md#a-store-only-a-dispatchs-first-invocation-makes). Ruled out on the way: conditional rendering (only some clears), stale camera uniforms, and a depth pyramid in the culling shader (it reads no textures).

On 1.8.0 (issue [#3354](https://github.com/seedds/nxnative/issues/3354), Acorn Heights and other courses), after `c[0]` storage buffers became bounded, SPIRV-Cross emitted word 1 as `_m0[int(_c)]`, which `first_store` missed so `2ce9071c2f22d74f`, `5fea9b7ddb30e8a8` and `0823b08c2027a38d` lost their pre-dispatch resets. With `first_store` taking `int(_c)`, the reporter verified on an M5 Pro (24 GB, macOS 27.2, PR #3358) that the flicker is gone with default switches (`DM_NVN_FAMILY_NOCOMPRESS`, `DM_NVN_RT_RECYCLE`, `DM_NVN_RT_DEAD` unset — those switches had only shifted race frequency). After commit `58394982` added sized sparse storage fallbacks, SPIRV-Cross hoisted a value temporary (`uint _tv = uint(_held);`) before the bounds check on `2ce9071c2f22d74f` and `5fea9b7ddb30e8a8`, breaking the MSL regex again ([issue #3662](https://github.com/seedds/nxnative/issues/3662)); first-invocation hoisting now runs in `dmsh_xlate` (`FirstStoreHoist` on `StructuredIr`, before SPIR-V bounds/sparse lowering). Trackside grass tufts still flickered in races ([issue #3868](https://github.com/seedds/nxnative/issues/3868)): both `GrassCullGrid` compute shaders (`a52144763f3f4d33` and `9d65b36d2c14177f`, local size 32x1x1) read their counter's byte offset (`0x8`, word 2) from `c[1][0]` inside the guarded reset block before calling `atomic_fetch_add` on the same word. `FirstStoreHoist` now folds immutable `c[1]` loads and non-escaping block-local temporaries, hoisting `[{'reg': 1, 'word': 2, 'value': 0}]` on both shaders (checked offline across all 728 1.8.0 compute shaders on chain `346e07cdd38b`; live race retest pending).

## Sky panels

[Issue #1186](https://github.com/seedds/nxnative/issues/1186): large flat panels in front of the sky on many courses, on the base game and 1.8.0. The vertex shader `90a9a728715fd08b` (`DriveRefreshUber.Procedural`) moves its vertices by a 128x128x5 RGBA16F array, whose `y` reached 1,064 in layer 4 and 1,085 in layer 3 here (14,416 in the report), and stayed under 1 elsewhere. It is not a simulation running away: `8f3581eb40d8ce71` adds to a second array that is cleared every frame, and the large values are drawn into that one. They come from the per-layer task and mesh draws, which read [the dummy buffer](../../../docs/reference/shaders.md#task-and-mesh-draws-reading-the-dummy-buffer) instead of the game's data.

Resolved on the base game, on chain `d5fe9ae8bfba` (M6, 16 GB, another session's game running at the same time): at Crown City the array's `y` stays at or below 0.9 and the sky shots show no panels, and desert scenes checked with an earlier host that remapped the slots show none either. The first race, on the route of `measure.sh`, keeps a frame median of 16.6 to 16.7 ms and a 95th percentile of 17 to 18 ms, with GPU time 7.2 to 7.7 ms and resident memory 11.4 GB. That matches runs from before the fix, so reading real data costs nothing measurable there. One run reached 14 to 15 ms of GPU time and did not repeat. 1.8.0 has not been run here.

## Startup and menu hitches

Resolved on the tested Mac route through the v1.0 title, Grand Prix menus and cup intro. On an M3 Max, four 72-second launches in ABBA order used the same save and copies of one prepared archive. With the timed writes deferred during presentation, the longest frames after ten seconds fell from 1,340 and 1,609 ms to 158 and 91 ms. Both runs with deferral wrote their captures at quit. The first terrain load still took 309–399 ms. iOS gameplay is untested.

## Driving it on the Mac

The work folder `0400C3F00006E000-work` beside the dump has `rewrite.sh`, `rebuild.sh` (host copy `build/mkwhost`), `split.sh`, `shaders.sh`, `play.sh` (boots headless with `DM_CTL=run/ctl.txt`), `ctl.sh` (control lines; `wait S`, `snap NAME`), `to_race.sh` and `measure.sh <log>`. From a boot at the title (about 80 s): `to_race.sh` presses L+R, then A nine times with waits (Single Player, Grand Prix, Mario, the kart, the Mushroom Cup, 50cc, "Start Grand Prix?"). The opening and the race's start then take about a minute; `A~40` drives. `measure.sh` does all of this, waits for the race (over 1,500 draws a frame, no movie thread), and writes the timing and the `restop` residency lines to `run/<log>.res`. Control presses run in order, so `A~40` holds up later lines.

## 1.8.0

Update 1.8.0 (v917504, SDK 21.4.0). Pull request #1116 ported it, and its facts (not its code) went into the host for this profile: the packing of a version with a `subsdk1`, and the Switch 2 services 1.8.0 calls at boot, which the base game does not import (the Nmouse pointer, GameChat's room event and camera storage, the camera context, the graphics system check, the HDR Bezier metadata and its clears; [services.md](../../../docs/reference/services.md#the-camera-through-the-graphics-system)). Its build is registered (`build v917504` in [`game.tsv`](game.tsv), matching PR #1116 and PR #2621), while `shader_versions` stays `v0` without `shader_covers`: the profile's committed shader tables are the base game's (11,558 shaders, vs 11,601 on 1.8.0), so the NSP script derives 1.8.0's own shader tables whether `v0` is also present or not, and reports it as a registered build with no red line ([A registered update with its own shader tables is reported red or packed with another version's shaders](../../../docs/reference/packing.md#a-registered-update-with-its-own-shader-tables-is-reported-red-or-packed-with-another-versions-shaders)). This game has no fixed-address cuts (`patches.py` holds only the function-matched frame step, which matches 1.8.0 at `main+0x69cc54`) and no host code keyed to its build IDs. Open: the SDK-wide address-region rules ([`sdk_patches.py`](../../tools/sdk_patches.py)) match no function in 1.8.0's SDK 21.4.0 `sdk` and are not applied; the address-region check passes without them (alias +2.47 GB in the first 15 s of `nnMain`, within the 4 GB alias region), and whether later play needs them is not measured.

Frame step (current): the framework's interval function is `main+0x69cbb0` on 1.8.0, 0x28c bytes where v0's is 0x290. Its mode load is at +0xa4 and its interval store at +0x140, 0x9c apart as on v0, so the v0 fingerprint did not match and 1.8.0 ran the game's own interval logic (`[RED] frame step "frame interval from the host's step" skipped`), the slow motion of [Frame rate](#frame-rate) on a slower Mac. The rule now has a second reviewed implementation with 1.8.0's fingerprint and offsets, read by disassembly: nothing branches to the instruction after the site (two branches reach the site, two the store), and the function uses neither x16 nor x17. There is no v0 main on this Mac, so it was found by the mode load and the interval store 0x9c apart (the only such pair in 1.8.0's main), not with `nso_fnmap.py`. It stays fingerprint-bound: of the function's calls, `nn::vi::QueryDisplayHdrStatus` and `QueryDisplayHdrPaperWhite` have two callers each, so no rule anchored on an import can find it. On the 48 GB M4 Pro (2026-11-12, the build's host on chain `cb2e91c138e3`, `DM_FPS_TARGET=60`), from the title into the Mushroom Cup's first race at 50cc with items, the game time for each of six 30 s windows was 1.000, 1.000, 0.984, 0.980, 0.984, 1.000 of real time. Each window under 1 held 31–33 frames for 3 vsyncs, where the stub gives the game at most 2, as on v0 before the stub declared its largest step; the 1.8.0 rewrite now has `STEP_MAX 2` as well (not run since). Not run: iOS, and a check against Time Trials' clock.

The 1.8.0 dump contained descriptor-shaped payload outside the BAHS binary record entry slots. In `DrivePassShaderDefault.sharcb`, the candidate at `0xa1de4` paired compute control with vertex code. The record-based split removes two false shader keys and leaves 11,601. The false vertex key `9b3f57f8a4011005` also appeared at the same offset in the v0 map. All 640 mapped offsets, stages and keys from `agl_common.sharcb` matched between the two versions before the fix. The full [v0 split](#shaders) verified that removal. [PR #2943](https://github.com/seedds/nxnative/pull/2943) reports that all 11,601 built for Mac and iOS and that its 1.8.0 build reached gameplay on an iPhone Duo with iOS 27.2.1 and Xcode 27.2.

Mac regression on the M4 Pro with macOS 27.2.1 and Xcode 27.2, 2026-11-19. Both main `79f28b06` and the updated parser on chain `03a3ac831bfb` used the corrected split. All 11,601 shader manifests matched, all 9,591 pipeline interfaces passed, and both revisions completed the 200-second Grand Prix route past its 6,000-frame target.

**Earlier M4 Max run, reported 2026-11-09.** On a 64 GB M4 Max, a derived 1.8.0 build packed with `--platform mac-app --gpu none` reached its first race about 195 s into a 380 s headless route. GPU time in the race was 8.1 ms p50 and 9.7 ms p90. With no bundled pipeline archive, 108 frames waited on first-use compiles, totaling 8.3 s. [PR #2064](https://github.com/seedds/nxnative/pull/2064)

- **Character and kart shadows.** A dark, stair-stepped box appeared under the characters and karts on the title screen. The fix restored generated levels 1 and 2 of the mask array in every tested layer, and the boxes disappeared. [Image views of the type a shader declares](../../../docs/reference/rendering.md#image-views-of-the-type-a-shader-declares)
- **Night glows.** Headlight and lamp glows shone through buildings when depth pyramid `3738806f0474308c` used the wrong fragment depth register. The reporter verified the corrected occlusion in a night race on Mac with chain `cce725ceabda`. [A pixel shader's depth after a partly written target](../../../docs/reference/shaders.md#a-pixel-shaders-depth-after-a-partly-written-target)
## Dynamic resolution (1.8.0, experimental)

Current: with the launcher's **Dynamic resolution** off (`DM_DYNAMIC_RESOLUTION=0`, the default), 1.8.0 holds the mode's full size (2560x1440 with the host's graphics scale 0, the default; 2048x1152 in the older runs of [Frame rate](#frame-rate)). With it on, the game's own controller runs as before and drops to 0.65 of that (1664x936 at 2560x1440; 1328x748 at 2048x1152) under load. This changes 1.8.0's default: before it, the races moved between 1328 and 2048 wide nearly every frame (means of 1433–1760 on the M6; [Frame rate](#frame-rate)). A slower Mac now loses frames where it lowered the resolution before.

- **The controller:** a GPU-load balancer, not Ocarina of Time's `DynamicResolutionParam`. A sampler (`main+0x4645d0`) turns the GPU time between the frame's two timestamp reports into % of a 60 Hz frame. Once a frame, a worker thread (`main+0x147040`) calls the update (`main+0x151a40`), which moves each entry's level (`entry+0x28`) by (target − load) × 0.01 × its gains, between a floor and 1.0, and updates three knobs from it. The target is 92 % as constructed (`main+0xde58c0`); the game's tier manager (`main+0x370010`) rewrites it to 100·k − 7 on each pass, 93 % in play (193 % in a two-vsync mode), and 100 % in its reset paths (`0x370308`, `main+0x2088960`). The same tier manager writes the floor: 0.65 on each pass (`0x370208`; 2048 × 0.65 → 1328, 1152 × 0.65 → 748), 1.0 on reset; the constructor's 0.8 never applies. The level is 1.0 at construction, and the render size's one consumer (`main+0x474970`) multiplies the full size by it.
- **The stub:** placed by the update's fingerprint, as another function of the 1.8.0 frame-step rule ([`patches.py`](patches.py)). At the update's first instruction it returns at once while `DM_DYNAMIC_RESOLUTION` is 0, so the level and the knobs keep their constructed values (full size, the fade at 1.0, the feature bit clear). The rewriter declares `DYNAMIC_RESOLUTION` when it places the stub, which makes the launcher offer the setting. v0 has no rule for it and keeps the game's own controller.
- **The knobs:** B (`entry+0x48`, 1.0 as constructed) is a 0–1 fade of a renderer option (`main+0x46ce78` → renderer `+0xc30`), which the update drops to 0 under load and raises again by 0.1 a frame; C (`entry+0x60`, 0) sets bit 0 of renderer `+0x3158` (`main+0x46900c`), turning a render feature off under load. Both are at full quality as constructed; which effects they are is not traced. One more reader of the level, `main+0x5f4ac8`, clears a flag while it is below 1.0, which with the stub never happens.
- **Checked:** statically, from `mkw-dynres-analysis.md` beside the dump (two sessions' static analysis). The rewriter on 1.8.0's main places the stub (`dynamic resolution update at 0x151a40`, `DYNAMIC_RESOLUTION 1` in its fixups), and `test_patches.py` checks the stub's words.
- **Measured** (M4 Max, 128 GB, 2026-11-15, headless, `dynres-measure.sh` from the dump folder, the Mushroom Cup's first race, 150–190 s):
  - Off (the stub holds): 2,378 frames, 59.5 fps, frame p50 16.66 / p95 19.65 ms, 7 frames over 25 ms, GPU p50 8.08 / p95 11.66 ms, scene 2560x1440 in all 80 profiled frames.
  - On (the game's controller): 2,373 frames, 59.3 fps, frame p50 16.66 / p95 19.78 ms, 6 over 25 ms, GPU p50 7.32 / p95 11.19 ms, 2560x1440 in all 79.
  - On this Mac the load stays well under the 93 % target, so the controller never steps down, and the stub changes nothing in this race. The scene size is the pass with the most draws in a profiled frame (92 of 260).
- **Full size is 2560x1440 here, not 2048x1152.** 1.8.0 does not import `vi::QueryDisplayBufferMaxResolution`, so the display buffer answer plays no part. Most likely the graphics scale picks it, as on [Donkey Kong Bananza](../040074A01BF12000/README.md) ({1.0, 0.8, 2/3} × the display): the host answers `oe::GetCurrentGraphicsScale` 0 (the game calls it at `main+0x8728f4` and `main+0x29958a8`). 2560x1440 is 2/3 of the 3840x2160 window, and the 2048x1152 of [Frame rate](#frame-rate) is 0.8 of that, the tier-1 size the host answered docked until `hle_oe.c` changed. This is inferred, not traced through the game's mode table; `DM_GFX_SCALE=1` should show 2048x1152 if it is right.
- **Open:** a slower Mac, where the load passes the target (only there does the stub change the picture), and menus and cutscenes. The tier manager (`main+0x370010`) still reads the GPU load and may lower its own quality tier.

## HDR (experimental)

Current, experimental: the Mac shows 1.8.0's HDR picture with `DM_HDR_PRESENT=1` (the Mac settings window's [HDR](../../../docs/settings.md#hdr)) on a screen with extended dynamic range. It has not been checked on screen yet. How the host does it: [HDR presented through an extended dynamic range layer](../../../docs/reference/rendering.md#hdr-output).

What 1.8.0 does when `vi::QueryDisplayHdrStatus` reports HDR on (HdrOutputFormat 1, peak 1000), from probe runs on the Mac:

- **Swapchain:** rebuilt from NVN format 0x25 (RGBA8) to 0x3D (RGB10A2 unorm), 3840x2160. The game draws into the top-left 2048x1152 and crops to it.
- **Encoding:** PQ, BT.2020 (HDR10). A capture of that swapchain viewed as SDR has the look of PQ shown as sRGB (grey, lifted blacks, pale colours), while the SDR capture is normal.
- **Layer metadata the game sets:** content gamut 1; HDR-to-SDR tone mapping 2; standard content luminance 0..203 nits; extended content luminance 0..1000, then 0..710; adjustable Bezier curve 0, 1, 0.8 ([Layer HDR metadata](../../../docs/reference/services.md#layer-hdr-metadata)).

On the PQ layer (`DM_HDR_PRESENT_KIND=pq`, the default) the RGB10A2 picture is copied as it is. The RGBA8 frames before the swapchain changes are converted to PQ at paper white (203 nits). Open: whether 203 or Apple's 100 is the better optical output scale on an XDR display, and how MetalFX's sharpening looks on PQ values. Fullscreen corruption (current, worked around): on an M4 Max MacBook Pro's XDR display, in native fullscreen with `DM_PRESENT_UPSCALE=metalfx` (the screen switched to fixed 60 Hz), the PQ picture showed blocks, garbage and wrong pixels that came and went; a windowed resize was fine. It stopped the instant the player took a screenshot and came back after, and bursts of screen captures never caught it. So it happens only while macOS sends the fullscreen layer straight to the display, and any capture makes it composite. The host's workaround keeps the window composited: a 2x2-point, nearly transparent sublayer (`DM_HDR_COMPOSITE`, on by default with `DM_HDR_PRESENT`; [the reference entry](../../../docs/reference/rendering.md#hdr-output)). Confirmed by the player (M4 Max MacBook Pro, XDR display, macOS 27): with it on, fullscreen HDR shows no corruption; with `DM_HDR_COMPOSITE=0`, the corruption is back. It is a workaround for macOS's direct-scanout path, and stays on by default. Open: whether the scRGB layer (`DM_HDR_PRESENT_KIND=scrgb`) or the 10-bit PQ layer (`DM_HDR_PRESENT_FORMAT=rgb10a2`) shows cleanly without it (`DM_HDR_COMPOSITE=0`).

## Open

- **Long frames:** first-use pipeline compiles (no `pso_manifest.tsv` yet).
- **Shading rate:** the calls are accepted and ignored ([Variable rate shading ignored](../../../docs/reference/rendering.md#variable-rate-shading-ignored)), so every pixel is shaded where the game meant to save GPU time.
- **Mesh draws:** `DrawMeshTasks3D` and the indirect forms are not implemented; no run reached them.
- `649e36162cad9e79`, a foliage shader with an 8x8 local size, keeps a first-invocation race: its setup loops over a uniform's count, so [the host cannot make it as stores](../../../docs/reference/shaders.md#a-store-only-a-dispatchs-first-invocation-makes). Its list's count read 0 in every one of 7,350 traced title frames, so the race had nothing to act on there; whether that list should be empty is not known.
- The engine class screen offers 50, 100 and 150cc in this build.
- **iPhone freeze on 1.8.0:** the app froze twice during scene loads on the reported build, and one freeze ended in a phone restart. See [A residency commit stays blocked in the iPhone kernel](../../../docs/reference/rendering.md#a-residency-commit-stays-blocked-in-the-iphone-kernel).
- **HDR:** the Bezier curve (1.8.0 sets it every frame) and the HDR-to-SDR metadata are logged, not applied ([HDR](#hdr)). Not run with HDR on an iPhone.

## Audio route regression check

- 2026-11-17, MacBook Pro M4 Pro, macOS 27.2.1, local v917504 build: full `regress.py check` of the [shared audio output-route rework](../../../docs/reference/audio.md#stereo-only-on-a-51-system) against main `2925d7af` found the same Metal `setRenderPipelineState:` crash at frame 113 in both revisions. The SDK 21 six-input DeviceSink starts before the crash; the candidate queues its eight-value representation. The harness reports PASS for unchanged failures (one shader fails in both), but the race route did not run and this is not successful gameplay or surround validation. Kirby's Dream Buffet covers the full renderer route instead. We should leave this independent graphics failure out of the audio change.

## Metal startup crash

- **Resolved on the Mac, v917504.** On an M4 Pro with macOS 27.2.1 (26B131) and Xcode 27.2, direct encoding crashed around frame 110 in `setRenderPipelineState:`, with and without the pipeline archive. A frame-112 dump shows a pipeline miss for `1ee7ea5a03bdd780` / `e9c6f339b7550c71` in a newly opened 512×512 pass. Predicting later pipelines touched a 6144×6144 two-layer sparse texture, and `gpu_read_wait` ended the 512×512 pass before the draw bound its pipeline. See [Pipeline look-ahead must leave future attachments unresolved](../../../docs/reference/shaders.md#pipeline-look-ahead-must-leave-future-attachments-unresolved).
- **Grand Prix check.** With the startup fix on both sides, direct encoding completed the route before and after the primitive-barrier change in #2945. The standard input sequence was extended from 200 to 260 seconds to sample more of the race from a fresh save. With prescan on, pass dumps every 600 frames recorded 0 masking splits in 24 samples per run, including four baseline and five candidate race frames. The periodic counter reported one split on each run after 3,600 masking batches. The shader results matched (11,602 of 11,603 built) and the candidate added no red lines.
- **Cold first use (2026-11-19).** M4 Pro, macOS 27.2.1, v917504, shader chain `cf3be507e0eb`, the 295-second Grand Prix route into Mario Bros. Circuit from the same fresh save. `MTL_SHADER_CACHE_SIZE=0 DM_PSO_ARCHIVE=off DM_PSO_MANIFEST=off DM_PSO_PREBUILD=0`, zero archive hits. Two reversed-order pairs before and after the startup fix used deferred encoding because the old direct build crashes. Cumulative render pipeline waits over the route were 40.78 → 41.53 s and 40.79 → 40.64 s. The four 300-frame intervals covering race entry went 4.05 → 4.13 s and 3.71 → 4.26 s. Across all sampled race intervals the totals fell 13.97 → 12.79 s and 14.92 → 13.69 s. Summed base compiler time across threads rose 376 → 455 s and 387 → 446 s, with calls overlapping. The fixed direct build completed one cold run with 38.33 s of route waits, 3.35 s at race entry and a longest race-entry frame of 1.38 s.
- **Cold rerun on main (2026-11-19).** Main `48f6bd3b`, shader chain `e4610aa56a7b`, used the same M4 Pro, cold settings, fresh save and route as above. All runs used direct encoding and had zero archive hits. Race-entry pipeline waits were 4.27 s across 74 draws and 3.75 s across 64 draws on main, against 4.26 s across 73 draws in a fresh `cf3be507e0eb` control run between them. The earlier direct run recorded 3.35 s across 59 draws. Frame-time p99 over the first 1,200 race frames was 136.72 and 135.02 ms on main and 134.88 ms in the fresh control. The longest frames were 1.450 and 1.396 s on main and 1.375 s in the control. A trial that overlapped a background build was stopped and repeated.
- **Race-entry hitch trace (2026-11-19).** On the same main build and M4 Pro, cold direct encoding reproduced the hitch at frame 9584 (1.375 s total, 1.304 s of pipeline work, 10.0 ms GPU time). Five draws waited 1.263 s in all on already-running Metal 4 bases from `DriveRefreshUber.Driver_Vehicle`. The longest wait was 1.155 s for `c4445f9caa787dca_b` / `13c8c00fab51c58e_b` (variation 100, 2560×1440 `RG11B10Float` with `Depth32Float_Stencil8`, one sample). Look-ahead saw all five draws with their attachments resolved. It runs after the first new miss and only scans the rest of that submission. The longest wait's Metal call began 3.95 ms before its draw and took 1.159 s, with up to 75 traced render-base calls in flight. Its vertex-pulling fallback spent 1.138 s on a utility queue before its compile began.
  In a second run with only that exact pipeline prewarmed, its base took 127 ms to compile before the first frame and the pair produced no draw wait at race entry. The longest race-entry frame still took 1.274 s. The largest wait moved to `e70a8f10fdc2ced6_b` / `50dc047c07006cee_b` (903 ms), another driver/vehicle pipeline whose 922 ms Metal call in the first run overlapped the original wait. The calls measure elapsed time inside Metal, including any internal scheduling. Both traces had zero archive hits.
- **Driver/vehicle batch prewarm (2026-11-19).** On the same build, M4 Pro and cold direct-encoding route, the existing manifest path warmed all 365 `DriveRefreshUber.Driver_Vehicle` pipelines recorded across four prior runs, then all 426 in an expanded list that included variants from the first prewarm run and a fresh cold control. Prepare took 3.38 s and 3.78 s on 14 workers with zero archive hits. Launch to first frame was 3.0 s without the manifest and 6.7 s and 7.0 s with it. The driver/vehicle hitch 62 frames into the race fell from 1.250 s in the fresh control to 556 ms and 414 ms. A separate early frame, whose largest wait was a `DriveRefreshUber.Others` pipeline, stayed at 532–548 ms. Across the first 600 race frames, driver/vehicle draw waits fell from 1.283 s to 440 ms and 346 ms. Each prewarm run still encountered six blocking pipeline variants outside its list, and none of the listed pipelines blocked a draw.

## Found on this game

- [Removing a few pipelines recompiles most prewarm batches](../../../docs/reference/shaders.md#removing-a-few-pipelines-recompiles-most-prewarm-batches). On 1.9.0, updating nxnative to `4fc1a4fbd` retained 16,438 of 16,537 previous keys and added 886. Only three full batches survived. A Mac replay with partial batch reuse recovered 13 more batches and sent 1,417 of the 17,324 current pipelines to `metal-tt`, down from 14,324 (5m 22.68s to 38.37s on M5, [PR #4119](https://github.com/seedds/nxnative/pull/4119)).
- [A10X guest instructions](../../../docs/reference/rewriter.md#newer-guest-instructions-fault-on-a10x).

- [The application pool grown by DM_HEAP_EXTRA](../../../docs/reference/memory.md#the-application-pool-grown-by-dm_heap_extra): its heap is total − used − 1.46 GB (`main+0x84790`); not needed for its 4K overlay so far
- [HDR colors more saturated than Off, and Off after HDR](../../../docs/reference/rendering.md#hdr-colors-more-saturated-than-off-and-off-after-hdr): its HDR picture has colors outside BT.709, which Game's HDR clipped; both HDR modes showed every color more saturated than Off on a P3 screen. Resolved.
- [Acquiring the same image twice when the active count changes](../../../docs/reference/frame-rate.md#acquiring-the-same-image-twice-when-the-active-count-changes): resolved ([PR #4290](https://github.com/seedds/nxnative/pull/4290)). In four-player split screen on Mac (headless, `4fc1a4fbdcfd`), 1.9.0 switched between three and two active images and repeated an image on two transitions on the original host.
- [A game that changes its present interval every frame filled the log](../../../docs/reference/frame-rate.md#a-game-that-changes-its-present-interval-every-frame-filled-the-log): 11,614 interval changes in a 7-minute 1.8.0 iPhone race before the host frame step covered 1.8.0.
- [A lone acquire thread kept its time-constraint policy through a long CPU burst](../../../docs/reference/frame-rate.md#a-lone-acquire-thread-kept-its-time-constraint-policy-through-a-long-cpu-burst): the freezes of up to about a minute at the end of a race ([GitHub issue #1859](https://github.com/seedds/nxnative/issues/1859)). Fixed from its logs and a synthetic measurement, not run on the game; the 12 to 16 s burst itself stays open.
- [A residency commit stays blocked in the iPhone kernel](../../../docs/reference/rendering.md#a-residency-commit-stays-blocked-in-the-iphone-kernel) (open).
- [A timed archive write stalls active presentation](../../../docs/reference/rendering.md#a-timed-archive-write-stalls-active-presentation).
- [The pipeline archive step hangs with the build folder on an SMB share](../../../docs/reference/packing.md#the-pipeline-archive-step-hangs-with-the-build-folder-on-an-smb-share): its Mac app packed from a dump on an SMB share; its archive was built with the work folder on the internal disk in 550 s. Worked around in `pso_offline.py`, not rerun on the share.
- [An unregistered NUP build loses its numeric version label](../../../docs/reference/packing.md#an-unregistered-nup-build-loses-its-numeric-version-label).
- [A registered update with its own shader tables is reported red or packed with another version's shaders](../../../docs/reference/packing.md#a-registered-update-with-its-own-shader-tables-is-reported-red-or-packed-with-another-versions-shaders).
- [An update's prewarm capture reports missing shaders](../../../docs/reference/packing.md#an-updates-prewarm-capture-reports-missing-shaders).
- [CPU deswizzle copies use slice and row offsets](../../../docs/reference/nvn-objects.md#cpu-deswizzle-copies-use-slice-and-row-offsets): three sparse terrain textures decoded 12,392 tiles on the replay thread before the grid. With a warm pipeline archive on an M3 Max, the matching load frame took 432–468 ms on `087faba9` and 281–283 ms with the shared row copier (two launches each, reversed order, handheld at 60 fps). It compiled no new pipelines in any of the four launches. Pipeline first-use and other loading stalls remain open.
- [The split shader tables differ from a game profile's](../../../docs/reference/packing.md#the-split-shader-tables-differ-from-a-game-profiles).
- [Relative thread waits can hold back the replay clock](../../../docs/reference/threads.md#relative-thread-waits-can-hold-back-the-replay-clock): v0 stalled at frame 2 in `SleepThread` ([PR #2027](https://github.com/seedds/nxnative/pull/2027)). On 1.8.0 the main thread at `main+0x8ec38` waited indefinitely in `WaitForAddress` while a BaseProcExecutor worker was in `SleepThread` waiting for the replay clock. In the 60 s Mac smoke (Apple M6, macOS 27.2, Xcode 27.2, `DM_DETCLOCK=16666667 DM_DETCLOCK_PACE=1`), main `4b92e232` stalled at frame 20 and the fix reached frame 875. The candidate's frame median over seconds 55–60 was 17.55 ms. The clock-off main control reached the same texture CPU-fallback warning, and resident memory at frame 600 was 7,918 MB on that control and 7,735 MB on the candidate.
- [Submission streaming](../../../docs/reference/frame-rate.md#a-submission-copied-whole-before-its-first-commands-could-start) lets replay start at the first event wait while the game thread copies the rest of the race submission.
- [Full argument encodes messaged each texture's type and pixel format](../../../docs/reference/frame-rate.md#full-argument-encodes-messaged-each-textures-type-and-pixel-format) ([issue #2605](https://github.com/seedds/nxnative/issues/2605)): caching `view_tt` and `view_pf` on `treg_t` cuts submit CPU/draw by 2.2–3.2 % and instructions/draw by 0.7–0.8 % on the headless title scene on Apple M6.
- [Pipeline look-ahead must leave future attachments unresolved](../../../docs/reference/shaders.md#pipeline-look-ahead-must-leave-future-attachments-unresolved): the direct Metal startup crash.
- [Sized storage bindings across holes in sparse pools](../../../docs/reference/shaders.md#sized-storage-bindings-across-holes-in-sparse-pools): 1.8.0 compute shader `a92b80b99ab276b9` (2,396 `c[0]` storage loads) hung Apple's Metal frontend in `LICMPass` / `MemorySSAUpdater` until sparse fallbacks moved into plain-`static` SPIR-V helpers ([issue #3661](https://github.com/seedds/nxnative/issues/3661)).
- [Cached dirty-range lookups with overlapping pools](../../../docs/reference/nvn-objects.md#cached-dirty-range-lookups-with-overlapping-pools): sparse-texture lookup locality motivated the cache; overlapping-pool missed writes are reproduced by CPU fixtures, not attributed to a particular gameplay image.
- [GPU timestamps per submission segment](../../../docs/reference/frame-rate.md#gpu-timestamps-per-submission-segment): dynamic resolution never stepped down with one time per submission; with the GPU's idle gaps counted it swung and distant detail flickered
- [A fixed frame step plays in slow motion on a slow Mac](../../../docs/reference/frame-rate.md#a-fixed-frame-step-plays-in-slow-motion-on-a-slow-mac): the interval chosen from CPU time.
- [Frame-step stubs placed by their function](../../../docs/reference/rewriter.md#frame-step-stubs-placed-by-their-function)
- [Three late frames among frames on time raised the hold](../../../docs/reference/frame-rate.md#three-late-frames-among-frames-on-time-raised-the-hold): about 40 fps in races on an M4 Max (issue #1823)
- [A lone stall among near-misses raised the hold](../../../docs/reference/frame-rate.md#a-lone-stall-among-near-misses-raised-the-hold): one-second dips to 30 after single long frames on an M4 Max (issue #1823)
- [Frames held longer than the game's largest step](../../../docs/reference/frame-rate.md#frames-held-longer-than-the-games-largest-step): hold 3 at 2/3 speed
- [A time-paced 60-picture video lifts a 30 fps cap](../../../docs/reference/frame-rate.md#a-time-paced-60-picture-video-lifts-a-30-fps-cap): 1.8.0 Mushroom Cup race 2's looping `640x360` 60 fps VP9 video lifted `DM_FPS_TARGET=30` for the whole race on an M1 Pro ([issue #4073](https://github.com/seedds/nxnative/issues/4073)); fixed in the host, live race 2 retest open.
- [Render targets that move with the dynamic resolution get new Metal memory each time](../../../docs/reference/rendering.md#render-targets-that-move-with-the-dynamic-resolution-get-new-metal-memory-each-time): its resized targets, family heaps and feedback snapshots (issue #1823)
- [Indirect-count multi-draws split the pass an earlier draw opened](../../../docs/reference/rendering.md#indirect-count-multi-draws-split-the-pass-an-earlier-draw-opened): the scene passes' colour and depth loaded again.

- [A NUP with complete standalone updates stops at "no base game"](../../../docs/reference/packing.md#a-nup-with-complete-standalone-updates-stops-at-no-base-game) (packing reproduced with the base dump)
- [Large sparse textures as Metal placement sparse textures](../../../docs/reference/nvn-objects.md#large-sparse-textures-as-metal-placement-sparse-textures)
- [Physical pages mapped at several places of a placement sparse texture](../../../docs/reference/nvn-objects.md#physical-pages-mapped-at-several-places-of-a-placement-sparse-texture)
- [Small GPU-written sparse staging textures dropped writes across physical-page remaps](../../../docs/reference/nvn-objects.md#small-gpu-written-sparse-staging-textures-dropped-writes-across-physical-page-remaps) (Free Roam rideable boats destroyed after ~1.5 s, [issue #3441](https://github.com/seedds/nxnative/issues/3441))
- [Large pools wrapped in chunks](../../../docs/reference/nvn-objects.md#large-pools-wrapped-in-chunks)
- [NVN2 task and mesh shaders](../../../docs/reference/shaders.md#nvn2-task-and-mesh-shaders)
- [Task and mesh draws reading the dummy buffer](../../../docs/reference/shaders.md#task-and-mesh-draws-reading-the-dummy-buffer)
- [A store only a dispatch's first invocation makes](../../../docs/reference/shaders.md#a-store-only-a-dispatchs-first-invocation-makes)
- [Uncompressed storage the CPU wrote, in a pool the GPU has not written](../../../docs/reference/nvn-objects.md#uncompressed-storage-the-cpu-wrote-in-a-pool-the-gpu-has-not-written)
- [Comparisons with .FTZ](../../../docs/reference/shaders.md#comparisons-with-ftz)
- [Variable rate shading ignored](../../../docs/reference/rendering.md#variable-rate-shading-ignored)
- [Image views of the type a shader declares](../../../docs/reference/rendering.md#image-views-of-the-type-a-shader-declares) (the dark box around each kart's shadow, issue #1648)
- [Uncompressed alias bookkeeping walked every writer on each registration change](../../../docs/reference/rendering.md#uncompressed-alias-bookkeeping-walked-every-writer-on-each-registration-change) (submit CPU after PR #3318: the game registers its render targets anew each frame, with IDs past 65,536)
- [A haptic engine that stops under a call raises, and ended the app](../../../docs/reference/services.md#a-haptic-engine-that-stops-under-a-call-raises-and-ended-the-app) (the iPhone crash after about 85 s of a race)
- [A DualShock 4 that connects after the first stays on Core Haptics](../../../docs/reference/services.md#a-dualshock-4-that-connects-after-the-first-stays-on-core-haptics)
- [Identical controllers that GameController lists as one](../../../docs/reference/services.md#identical-controllers-that-gamecontroller-lists-as-one) (two Pro Controllers over USB, split-screen races)
- [Scaled shared memory addresses](../../../docs/reference/shaders.md#scaled-shared-memory-addresses)
- [iOS ends the app once the guest's touched pages reach its memory limit](../../../docs/reference/memory.md#ios-ends-the-app-once-the-guests-touched-pages-reach-its-memory-limit)
- [The guest stayed anonymous when its pool fitted the room but the host's memory did not](../../../docs/reference/memory.md#the-guest-stayed-anonymous-when-its-pool-fitted-the-room-but-the-hosts-memory-did-not) (an iPad with 11.97 GB of room ended it after 28 minutes, issue #1184; the iPad run with the margin is open)
- [Compute shared memory past 32 KB](../../../docs/reference/shaders.md#compute-shared-memory-past-32-kb)
- [Uniform references past the first kilobyte](../../../docs/reference/shaders.md#uniform-references-past-the-first-kilobyte)
- [A control section's words read as a BAHS entry](../../../docs/reference/shaders.md#a-control-sections-words-read-as-a-bahs-entry) (resolved, [issue #1592](https://github.com/seedds/nxnative/issues/1592)): `cs_lib.bin` 74, `797e77c2ec4341c5` at `agl_common.sharcb#BAHS@0x5c778`, was no shader. Dropping it and its fact reduced the index of the next 69 `cs_lib.bin` rows (`agl_common`, `agl_ndsr`, `agl_technique_pfx`, gsys `common`) by one, as in the reporter's base-game split. The full [v0 split](#shaders) confirms the removal. [1.8.0](#180) also has false entries outside control sections.
- [SDK 19's decoder forms](../../../docs/reference/movies.md#sdk-19s-decoder-forms)
- [Registered decoder buffers signalled before a picture was decoded](../../../docs/reference/movies.md#registered-decoder-buffers-signalled-before-a-picture-was-decoded) (post-race 3604 abort in 1.0.0, [PR #3173](https://github.com/seedds/nxnative/pull/3173))
- [A version without one of the profile's modules stops the host at boot](../../../docs/reference/packing.md#a-version-without-one-of-the-profiles-modules-stops-the-host-at-boot)
- [The controller applet waits for players](../../../docs/reference/services.md#the-controller-applet-waits-for-players) (1.8.0, pull request #1596; GitHub issue #1640: the player screen closed when the second controller had not pressed yet)
- [HDR presented through an extended dynamic range layer](../../../docs/reference/rendering.md#hdr-output) (1.8.0, experimental: its RGB10A2 HDR10 swapchain)
- 1.8.0, by pull request #1116: [The camera through the graphics system](../../../docs/reference/services.md#the-camera-through-the-graphics-system), [Layer HDR metadata](../../../docs/reference/services.md#layer-hdr-metadata), the SDK 21 forms in [The Joy-Con mouse pointer](../../../docs/reference/services.md#the-joy-con-mouse-pointer) and [GameChat at boot](../../../docs/reference/services.md#gamechat-at-boot)

## TonTon iPad compatibility validation (2026-11-12)

The latest verified baseline is M2 **60.96**, not the experimental 540p
packages. It preserves the `b88c9e5f457c` libraries and adds the
[explicit SDK graphics-tier queries](../../../docs/reference/services.md#an-explicit-graphics-tier-is-ignored-by-a-frozen-host).
The actual Mario Bros. Circuit 50cc race used 1280x720 scene color/depth
attachments, a 1920x1080 UI composite and MetalFX output at 2732x1536.
Late race windows averaged **47.1–48.0 FPS**, frame p50 20.68–20.97 ms and
GPU p50 18.23–18.24 ms, thermal state 0. A bounded three-second A hold moved
the kart; no GPU command-buffer fault or crash occurred in the measured
session. Audio windows through 154,000 callbacks reported no underrun.
Cold pipeline stalls up to 3.22 seconds remain. Original save hashes matched
after the isolated test. This is an improvement, not a 60 FPS race pass.

Air **60.75** removes a shelf override that forced tier 0 after loading the
per-game profile. Its installed configuration was read back with tier 2,
native game timing and MetalFX retained. Actual Air race resolution and
performance on that version still require gameplay validation.

The **60.97** 540p experiment changed shared extent defaults and shrank the
3D scene into a corner while leaving the HUD full size. It was rejected,
replaced on M2, and never installed on Air. **60.98** preserved the layout
defaults and probed the two current-extent stores. The race dump verified real
960x540 color/depth, but the final copy retained a 960x540 viewport inside a
1280x720 layout; that candidate was rejected too. **60.99** instead probes
the computed dynamic scene dimensions, leaving every screen extent intact;
it is pending device validation, not a released resolution patch. None of
these candidates changes the shader chain or reuploads a game body. Fixed guest
addresses are restricted to main build ID
`9e244438c3d8ef1c703a6a85ef99c4f0`, with instruction and padding guards.

The M2 iPadOS 16.1 test on TonTon 60.94 used the existing frozen
`b88c9e5f457c` shader libraries and signed guest modules. A new isolated-save
session reached the title, Single Player menus, Mushroom Cup selection and
Mario Bros. Circuit; the large black silhouettes and the earlier GPU page
fault did not recur in that session. This is not a 60 FPS pass: race windows
measured frame medians of 26.70–28.14 ms, p95 55.71–94.86 ms, and average
24.1 FPS in the last window, with cold pipeline compilation stalls up to
5 seconds. The original save SHA-256 was unchanged after the test.

The compatibility shelf read `DM_FRAME_LIMIT=game` from this title's
configuration, then overwrote it with the global default `unlimited`.
The new log explicitly reported uncapped presentation, and settled menu
windows ran near 120 FPS before the device reached serious thermal state.
The narrow [compatibility patch](../../../docs/compat/m2-library-frame-profile.patch)
keeps an explicit per-game environment ahead of the shelf default; a saved
per-title setting still applies afterward. It changes one menu object in the
host, preserves all game frameworks and shader chains, and does not rebuild
shaders. The same-team 60.95 host-only delta was installed in place; all ROM
identities and original save hashes matched before and after installation.
A fresh isolated-save session confirmed MetalFX spatial encoding from the
1920x1080 final composite into the iPad's 2732x1536 viewport. This is evidence
of actual scaler execution, not evidence that every scene intermediate is
720p. With an explicit low graphics tier, native 60 Hz pacing and priority
mapping (`DM_QOS_MAP=1`, `DM_QOS_EDGES=39,44`), settled menu windows measured
59.4–60.0 FPS, frame p50 16.55–16.69 ms, and thermal state 0 instead of the
previous uncapped menu's 120 FPS / thermal state 2. The cup movie played and the same
50cc Mario Bros. Circuit race loaded without a GPU fault or crash; a bounded
three-second A hold moved the kart. In the measured race windows the median
was 22.44–23.56 ms, with GPU medians 18.48–20.35 ms; window averages ranged
27.2–42.6 FPS because another first-use pipeline stall took 3.67 seconds.
This improves the sampled result but still fails the approximately 60 FPS
race target. Audio callback windows through 66,000 callbacks reported no
underrun. Original save hashes matched again after the isolated session, and
the shelf was reopened with temporary save/diagnostic overrides removed. The profile comparison changes multiple
settings, so the individual contribution of priority mapping is not isolated. Air's separate buffered-present
configuration also still needs a fresh user gameplay log; this iPad result is
not an Air race pass.

### M2 60.99 scene-only 540p candidate

This candidate changes only the computed renderer-scale stores for main build
`9e244438c3d8ef1c703a6a85ef99c4f0`, retaining the original layout/default and
maximum extents. Pass dump F32060 in a Mario Bros. Circuit 50cc race shows
960×540 color/depth scene attachments, full scene viewport and intact scene/HUD.
The classic MetalFX path is active. A late race sample is 48 FPS at thermal
level 2, so this is **not a 60 FPS performance pass**. Original saves were
SHA-256 unchanged after the isolated test; no original body or shader-chain
inputs changed. The candidate is installed only on M2, not Air.

### Classic pacing source backport (November 12, 2026; deployment pending)

The retained CPU controller now uses the upstream bounded-average lateness and
clock-ramp recovery logic, and the classic caller passes the loaded stub's
`STEP_MAX`. Modern and classic selections each pass 86 simulated timing checks.
No shader ABI, chain or texture ownership layout changes. This is not part of
the earlier 60.99 race result; a new device performance test is still required.

### M2 60.101 warm-manifest control (November 13)

An isolated-save run reached Mario Bros. Circuit with the full scene and HUD,
960x540 scene attachments and active MetalFX. With the learned warm manifest
disabled only for this diagnostic session, race windows measured 48–49 FPS,
GPU median about 17.3 ms, frame p50 about 20.2 ms, thermal state 0 and no audio
underrun. The prior warm-enabled run faulted near frame 176 / fence 813 in a
128x128 pass using mesh `58d9378494e1def4` and fragment `3cc3501255bb2d74`.
This is a useful negative control, not a root-cause fix or a 60 FPS pass. The
persistent environment was restored and original save hashes were unchanged.
No Air deployment or race pass is inferred from this M2 result.

### M2 60.577 map startup (2026-12-14)

The iPadOS 16.1 run faulted again at frame 176, fence 791, in mesh passes
24, 32 and 34. With only `DM_PSO_MANIFEST=off` added to this game's
environment the map gave way to the moving title screen. The log reached
frame 5,571 without another GPU address fault. The learned table was retained.
The classic renderer now skips automatic manifest replay on this path for
MKW on iOS 16. An explicit manifest path still opts in. This avoids the
observed startup fault. Cold pipeline compilation took 10.4 seconds on
frame 219, and the archive writer reported a persistence error. No race
was driven during this check.

### A10X launch boundary (2026-11-22)

The old iPad registered TonTon 60.134 with a signed iPadOS 16.1 framework
matched to the existing `b-b88c9e5f457c` shader image. The original game
image and save fingerprints verified after installation.

The old boot attempt fell back to an empty embedded module. With the signed
framework present, all three modules map and launch reaches `nnosInitialize`.
The next failure is SIGILL at `sdk+0x14e9dc`. The instruction there is
`retab` (`d65f0fff`), an authenticated return that the A10X cannot
execute. [Apple documents pointer-authentication support on A12 and newer A-series devices](https://developer.apple.com/documentation/security/preparing-your-app-to-work-with-pointer-authentication).
The deployment target controls OS compatibility. An A10X executable also
needs the guest instructions translated for that CPU. Gameplay on this
device remains unverified.

`60.135` passes that return. The next boot stopped at `sdk+0x14e7e4` on
`casa w8, w20, [x0]`. The [A10X rewriter](../../../docs/reference/rewriter.md#newer-guest-instructions-fault-on-a10x)
also covers the atomics and RCpc loads present in the retained modules.
On the old iPad, 60.137 passed SDK initialization and then stopped during
Metal initialization. The game requested a single 2.37 GiB no-copy buffer;
A10X reported a 1 GiB maximum. This run did not reach the title.

60.151 passed the later pool allocation with lazy GPU registration. The
old iPad then stopped when the first native mesh draw required a newer GPU
family. An offline compute conversion of the retained mesh sources exposed
a duplicate buffer-29 binding in two variants without a task shader. The
compute wrapper now uses the first-meshlet word from the existing draw
record. The matching task wrapper also accepts the retained native
first-meshlet binding and supplies the required payload and count buffers.
All seven task shaders compiled for iPadOS 16.1. The
[triangle-corner conversion](../../../docs/reference/shaders.md#per-triangle-user-values-in-compute-mesh-conversion)
also compiled the 11 remaining mesh shaders with per-primitive user
outputs. The old iPad still needs the runtime draw path to dispatch these
compute libraries. It has no verified race.

Gamebox 60.172 on the A10X iPad running iPadOS 17.7.11 completed game
initialization and then returned to the Home Screen. The same launch
logged a GPU address fault, compute pipeline compilation failures for
`air.simd_ballot.i64` and `air.simd_shuffle.f32`, and the missing sparse
terrain path for GPUs older than Apple6. A race remains unverified.

### M2 60.105 retained iPadOS 16.1 build (November 14)

The in-place build reused the signed classic cartridge and its
`b-b88c9e5f457c` shader chain. It checked the existing game image and
module tables and sent only signed component changes. The original save
hashes and configuration were unchanged after the isolated run.

Mario Bros. Circuit loaded with an intact track and HUD at 50cc and the
kart drove beyond the starting grid. Frame 21421 shows 960x540 color and
depth attachments and a 960x540 scene viewport. The compositor still
hands a 1920x1080 image to the active MetalFX spatial pass. Race windows
averaged 46–50 FPS, with GPU medians around 17 ms at thermal state 0.
The opening was visibly slower, and the race was not a stable 60 FPS.
The learned warm manifest was disabled only for this diagnostic run;
the shipped settings were restored. Air was not updated with this build.

### M2 60.504 offline Time Trial

Gamebox 60.504 on iPadOS 16.1 reached a solo Time Trial in Boo Cinema.
The first visit incurred pipeline compilation pauses. After it loaded,
the kart accelerated and turned, and its position changed on the map.
The in-race HUD sampled 53–55 fps. These samples cover active driving
on this course. The installed game-image fingerprint matched after the
program update.

### M2 iPadOS 16.1, v0, Moo Moo Meadows

In the retained Metal 3 build, the checkerboard and the kart were visible
but the track and surrounding ground were black. A diagnostic pass on the
starting straight isolated fragment variant `9d0114392f7493d9_b`. The
samples at registers 3, 6 and 7 were black while the material array still
provided detail. The diagnostic libraries were removed before retesting.

The game filled single-level, CPU-cached textures without a pool flush.
The existing first-sample upload handled height and normal data but missed
the compressed tiles. The sampled Metal format 186 is ASTC 4x4 sRGB,
produced here from guest BC1 and BC3 sRGB. The iPadOS 16.1 renderer now
checks the original compressed storage on the same first-use path as the
other terrain inputs. It leaves GPU writes, existing textures, aliases,
sparse storage and empty tiles alone. On the M2 the upload log showed
260x260 formats 0x46 and 0x48 and 516x516 format 0x46.

The retained-framework builder verifies the original v0 modules and
shader contract before linking the 16.1 renderer. It keeps the 2.75 GiB
alias region and 7.5 GiB heap. The [offline vertex variant loader](../../../docs/reference/shaders.md#offline-non-point-vertex-variants-on-ios-metal-3)
also works with this renderer and the existing shader resources.

**Verified on M2, iPadOS 16.1, 60.582 (December 15).** With the original
fragment libraries, the dirt, grass, lane edges and kart shadows rendered
at the start, the first turn and the cows. Acceleration, steering, pause
and restarting the Time Trial worked. These runs cover part of a lap.

The first post-fix drive used 734 offline variants. Frame 14318 took
4470 ms, including 4438 ms preparing three pipelines and six libraries.
After verifying all 3548 offline variants, the next drive hit the three
previously expensive cow-area keys and compiled zero non-point variants
at runtime. At thermal state 2, frames 8701–15000 averaged 39.3 fps with
a 543 ms maximum. Restarting in the same process, frames 18301–22200
averaged 38.7 fps with a 250 ms maximum. Those windows include the gaps
between inputs. Routes, pipeline cache state and sampling times differ.

**Open.** Frame 9410 spent 528 ms preparing four pipelines and nine
libraries. Frame 18779 took 250 ms with no new pipeline or library,
39.5 ms in submit and present, and 22.2 ms GPU time. The 300-frame
window ending at 18900 also recorded 31,327 main-thread yields per
frame. The wait outside submission still needs attribution. Neither
run sustained 60 fps.

**M2 Time Trial follow-up (December 15).** Both timed runs crossed the
Moo Moo Meadows line from lap 1 to lap 2 with manual, intermittent input.
The windows include coasting, collisions and steering corrections. The
routes, temperature history and diagnostics differ. Neither is a matched
speed comparison. The original dirt and grass remained visible.

* 60.582 replayed 3,458 regular render records and left mesh shader
  entries out. Frames 10,201–20,100 averaged 44.3 fps. Frame 18,889
  spent 321.4 of 337.8 ms creating one pipeline and four libraries.
  Frame 19,885 spent 150.6 of 180.5 ms waiting on the acquire sync.
* 60.583 with the enlarged list faulted on startup with image-only
  acquisition. With global synchronization it reached the menu but
  faulted later during the attract sequence. The lists differed by
  newly learned records. Neither experiment establishes one cause.
* 60.584 used the [successor fence and draw list](../../gfx/nvn/legacy/README.md#direct-image-acquisition-and-draw-learning-on-ios-16)
  with 3,472 regular records. The two waits are distinct. On the first
  three frames the game made one QueueFenceSync and two SyncWait calls
  per frame. With submission cuts disabled, frames 7,201–8,400 averaged
  31.2 fps. The median acquire wait was zero but total sync wait was
  18.56 ms. During loading, four hitch samples found the presentation
  thread decoding BC6H on its way through pkg_upload.
* With the 64-draw cut restored, frames 8,101–21,000 averaged 37.4 fps,
  with thermal state 2 in all 43 windows. Encoder labels and hitch
  tracing were on. Median submit CPU was 20.88 ms, GPU command buffer
  time 18.64 ms and total sync wait 4.06 ms. Peak reported pipeline
  and library creation took 31.3 ms. The 249.1 ms frame 14,218 had
  zero sync wait, new pipelines or libraries. The 300 frames ending at
  14,400 recorded 15,723,073 main-thread yields and five back-off sleeps.
  Hitch samples show the main thread and five workers yielding together.
  One black image off course was followed by a return to the windmill
  junction. Neither full lap logged a GPU address fault.
* 60.585 pinned the 3,472-record draw list. Preparation took 1,397.5 ms
  with no failures. Frames 8,701–15,900 averaged 38.08 fps at thermal
  state 2 in every window. The median frame was 23.73 ms, submit CPU
  16.38 ms, GPU command buffer sum 19.50 ms and sync wait 6.68 ms.
  Acquire accounted for zero wait throughout this lap. These metrics
  overlap. The largest reported creation cost on long frames was 17.2 ms
  on frame 11,544. Of 47 frames longer than 100 ms, 41 were in the last
  3,000 frames. Frame 13,219 took 418.0 ms with no creation or sync wait.
  Near the windmill the kart left the route and was recovered. The lap
  completed without a logged GPU address fault. The 300 frames ending at
  13,500 ran at 22.1 fps with a mean submit clock of 1.29 GHz. Shortening
  the back-off to 40:60 left 19,434,534 main-thread yields and 35 sleeps.
  In the earlier samples the worker loop called the same yield from
  several stages of its queue sweep, including after the atomic next
  task index at main+0x5780.
* 60.586 instrumented recurring poll states. The test followed the last
  16 register signatures, requiring 64 successive hits and no gap over
  20 microseconds between steps. It worked on a synthetic five-state
  sweep, but the reported top threads recorded zero cycle sleeps even
  when the main thread yielded 22,817,502 times in the window ending at
  17,100. This experiment was removed from source and disabled on the
  device. The high yield rate alone does not identify the blocking task.
  Frame 17,058 took 353.5 ms with no pipeline creation or sync wait and
  only 28.1 ms in submit and present. Frame 11,615 near the water took
  359.6 ms with 339.4 ms creating three pipelines and five libraries.
  Frames 9,901–21,300 averaged 41.21 fps with 28 frames over 100 ms.
  Thermal state was 2 throughout all 38 windows. The kart reached lap 2
  after leaving the track and being rescued. No GPU address fault was
  logged. The 60 fps target is open.
* The final 60.586 test added 28 ordinary render records from 25
  precompiled non-point vertex variants seen near frames 11,609–11,622,
  17,584 and 17,608 in the previous run. All 3,500 prepared in 1,380.7 ms.
  Frames 8,701–25,500 averaged 39.68 fps. Thermal state was 2 for all
  56 windows. Median frame time was 23.35 ms, submit CPU 15.66 ms, GPU
  buffer sum 19.29 ms, sync 6.91 ms and acquire wait zero. Frame 11,688
  spent 161.4 ms in sync. Frame 22,076 spent 140.9 ms in creation.
  Of 70 frames over 100 ms, 69 had no creation and 56 had neither
  creation nor sync wait. The longest took 227.6 ms on frame 22,783,
  36.6 ms in submit and present. The lap included a brief black
  transition off the course and recovery, with no GPU address error.
  A separate water entry after restarting the time trial in the same
  process averaged 41.34 fps on frames 39,901–40,500. The longest
  frame was 57.4 ms, including 40.3 ms building three pipelines and
  six libraries. Entry direction and cache history differed from the
  earlier 359.6 ms frame. This is not a controlled speedup measurement.
  Exiting from the gear menu returned to the library. The remaining
  time outside submission, especially around groups of yielding threads,
  is unresolved. The new list does not deliver a steady 60 fps.
