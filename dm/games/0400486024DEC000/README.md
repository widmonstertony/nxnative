# The Legend of Zelda: Ocarina of Time (`0400486024DEC000`)

A Switch 2 game: updates 1.1.1 (v131072) and 1.1.3 ([Update 1.1.3](#update-113)), SDK 22.2.8 (`Ounce`). Nintendo EPD's engine (sead, agl, gsys, Havok, CRIWARE; project `Owl`, with Tears of the Kingdom's file layout) on NVN2. Modules `main`, `subsdk0` (NintendoSDK_movie) and `sdk`; the rewriter's patches are a frame-step stub and one cut ([`patches.py`](patches.py)). Status: plays on the Mac through the title, the opening, a new file's first scene, Link's house and Kokiri Forest, with saves, at about 59 fps with the picture close to console video.

## What it needs

| Setting | Where | Why |
|---|---|---|
| `mem_reserve 0x420000000`, `mem_alias 0x200000000`, `mem_stack 0x10000000`, `app_pool 0x240000000` | [`game.tsv`](game.tsv) | the game asks `SetHeapSize` for 0x18ce00000 and needs the larger alias region at the Chamber of Sages transition ([Memory](#memory)) |
| `mem_map_limit on` | [`game.tsv`](game.tsv) | a map past the application pool fails with ResultLimitReached, as on Horizon. The SDK's allocator keeps freed pages mapped until a map fails, then gives them back ([PR 1444](https://github.com/seedds/nxnative/pull/1444) reports a black screen leaving the Deku Tree without it; not reached here) |
| `sys_resource 0x3000000` | `game.tsv` | 48 MB, as the NPDM declares |
| Dynamic-resolution stub | [`patches.py`](patches.py) (frame step rule, `others`) | full resolution unless the launcher's Dynamic resolution is on ([Dynamic resolution](#dynamic-resolution)) |
| Movie pictures a frame: up to 2 | [`patches.py`](patches.py) (`MATCH_CUTS`) | the game's movie player takes one picture a frame, so a frame of two vsyncs left the picture behind the movie's sound for good ([Frame rate](#frame-rate)) |
| `draw_barriers game` | `game.tsv` | about 180 full barriers a frame NVN does not ask for: GPU 25 → 18 ms at full resolution. From 7f50222 until the fix in [Draw passes that wait for each other again while images share memory](../../../docs/reference/frame-rate.md#draw-passes-that-wait-for-each-other-again-while-images-share-memory) it had no effect, since the dynamic resolution's family heaps turned it off; with the fix, M1 Max gameplay GPU 22.2 → 20.3 ms; no change on an M2 Air or an M4 Pro |
| `tex_flush_upload on`, `tex_dirty_upload on` | `game.tsv` | as Tears of the Kingdom: the CPU writes the terrain tiles' height (R32F), blend and hole (RGBA8) maps into textures after creating them. Without the keys those textures stay zero: flat blue holes in the ground around the path with grass floating in them, and grey stone where the console shows dirt |
| `shader_groups`, `shader_note` | `game.tsv` | shaders grouped as `/Shader/`, `/Effect/`, `/Lib/`, `/UI/` |
| `pad_layout full` | `game.tsv` | a 3D field and both sticks |
| Screen-shape stubs | [`patches.py`](patches.py) | taller-than-16:9 aspects (`DM_SCREEN_ASPECT`) scale the display/scene heights, base resolution, 3D perspective projection, and `Layout2` ortho and full-screen pane matrices ([Screen shape](#screen-shape-dm_screen_aspect-current)) |

Render conditions, which the host evaluates for every game ([Conditional rendering evaluated at replay](../../../docs/reference/rendering.md#conditional-rendering-evaluated-at-replay); until 2026-11-12 the profile key `render_cond`): agl clears a copy of the prepass depth again under a render condition the console skips. Run unconditionally, the opaque pass's `EQUAL` test fails everywhere ([PR 1299](https://github.com/seedds/nxnative/pull/1299)'s finding).

### Screen shape (`DM_SCREEN_ASPECT`, current)

On v131072, `DM_SCREEN_ASPECT` (1.3 to 1.77, e.g. `1.6` for 16:10 or `1.333` for 4:3) runs nineteen hooks installed together under `MATCH_FRAME_STEP`. Every required function must match, including the pane array allocator and constructor, before the rewriter writes the `SCREEN_ASPECT` capability that exposes *Picture shape*. The dynamic-resolution match is independent. At state `+0x48` of zero the hooks leave the original values in place. The aspect hooks cover eleven height sites across `graphics init`, `scene app init`, `base scene defaults`, `display mgr defaults`, `base res read`, and `display target a/b/c`, `perspective proj` (`sead::PerspectiveProjection::doUpdateMatrixImpl_` at `0x3485cc0`), devirtualized inlined projection updates `camera update` (`main+0x33b82c`) and `device proj` (`main+0x23b9a8`), the `Layout2` ortho builders `layout ortho` (`main+0x1520c80`) and `layout view ortho` (`main+0x773b90`), `layout calc matrix` (`main+0x14e9980`), and `pane global matrix` (`main+0x152caa0`, the edge hook below), and the movie viewport. The `Layout2` ortho stubs guard on `oh != 0`, `width >= 1000.0`, and `|width*9 - height*16| < 4.0`, scaling height by `state +0x5c` (`(16/9) / ratio`) so capture textures keep their native sizes and 2D HUD elements keep a 1:1 pixel ratio inside the centred 16:9 band while 3D rendering expands Vert+ (preserving 16:9 horizontal framing with extra vertical view); `layout calc matrix` scales full-screen PicturePanes (`width >= 1000`, `height >= 700`, `|width*9 - height*16| < 200`) so scene faders and wipes cover the expanded canvas without un-faded bands at top and bottom.

The HUD and the menu bars at the screen's edges ([`shape_anchor.c`](shape_anchor.c), `_shape_anchor` in `patches.py`): the ortho stubs leave every layout in the centred 16:9 band, so `pane global matrix` calls `shape_calc` at `main+0x152ce50`, after a pane's global matrix is computed and before it is stored, for panes with a parent and root panes alike. In the HUD layouts (hearts, buttons, minimap, action guides, timers, location names, save and loading icons) the first pane of a chain whose translation is past the 16:9 edge region (`|y| >= 650` of 2160) moves out by the extra half-height; in the menu frames `MenuOverlay_00` (top bar node 5, guide row 31) and `SystemOverlay_00` (title bar 2 and 4, bottom bar 3 and 7) those nodes move with their children. Indexed edits check the pane array bounds, the authored name, authored and live class, and any authored dimensions the edit uses. `MapMenu_00` holds both the minimap and the Minus map page: the page's subtrees (nodes 16, 81, 90, 95) count as menu, and the two layers the game places at the minimap, at (1490, -644), just inside the edge region (node 64, and node 82, the icon layer under node 81 that carries the player arrow and the exits), move down with the minimap when they sit there (x > 1000); on the map page the game puts node 82 at the centre and it stays. In a dungeon the game leaves node 82 at (0, 0) and places its child node 86 (`N_PatternDungeonMini_01`, the dungeon minimap's icons) at (1536, -690), so node 86 moves down by the same rule ([issue #3345](https://github.com/seedds/nxnative/issues/3345)). A child's matrix is computed from its parent's stored one, so each widget moves whole, with its labels, counts and icons; lists, centred dialogs and the map page stay in the band. The chain's state rides in the translation's z as a mark (`-3/1024` menu, `-4/1024` HUD, `-5/1024` moved), which the UI projection leaves invisible. At 16:9 the trampoline bypasses the helper and its stack traffic.

Menu backgrounds that end at the 16:9 band (`pane_edit` and the full-screen capture rule in `shape_anchor.c`): no game art is stretched, scaled or cut. Art keeps its 16:9 size or moves; only plain shading is made larger. `PlusMenu_00`: the pause pages' side gradients (2, 3, 5, 6) reach the real top and bottom, each page's bottom gradient (11 Collection, 12 Equipment, 13 Items, the page art's own shade, even sideways) moves to the real bottom at its own height and widens to the screen's width about its page's centre (the pages are 4280 apart, so two never overlap while they slide), and the shade under the top bar (20) moves up with the bar. `SystemLoadList_00`: the list's clipping window (5) grows by the extra height at its bottom, so the list starts where it does at 16:9 and shows more rows; its rows, which the game lays from the window's top edge, are put back (marks `-6/1024` window, `-7/1024` row). `SystemOption_00`: the scissor around the left brown backdrop (4, `S_Scissor_00`, `2200×2160` centred) grows symmetrically by `2d` to cover the full tall canvas, and its top-origin backdrop picture (5, `P_OptionBg_00`, `2240×5000` at `y = +1240`) moves up by `d` with the `SystemOverlay_00` header while its bottom (`-3760 + d`) stays well past the bottom edge even at 4:3; the list and controls stay in place. `MapMenu_00`: the map page's dark backdrops (11, 17, 95) fill the screen's height, the parchment keeps its 16:9 size, and the world map's soft side shades (93, 94) reach the edges. `ChallengeMenu_01` (Threads of Time) and `ImportantMenu_01` (Key Items): their shades, vignettes and tab-switch fades are `4080×2160` pictures, outside `layout calc matrix`'s 16:9 test (`|9w - 16h| < 200`), so they ended at the 16:9 band: on the tapestry the wall above and below stayed undimmed, and on a tab switch the previous page showed below the black. They take the screen's height through their global matrix, like the map page's backdrops: `ChallengeMenu_01` 3 (`P_TapestryMask_00`, origin at its bottom right corner, grown about its centre), 5 (`P_ChangeFade_00`), 16 (`P_NotOpen_00`), 19 and 20 (`W_Vignette_00/01`); `ImportantMenu_01` 3 (`P_NotOpen_00`), 6 (`W_Window_00`) and 24 (`P_Overlay_00`). Their textures (`ChallengeMenuMask_00`, `ChallengeVignette_00/01`, `ImportantFade_00`) are soft single-channel fade masks, so no art is stretched. The tapestry's `3840×2160` mask and overlay (4, 21) were already stretched by `layout calc matrix`. An earlier attempt wrote a texture transform at picture wrapper `+0x100`, outside the 0x60-byte object (`main+0x1529f4c`); this edit writes nothing outside the matrix. Key Items' art and the Minus map's parchment keep their 16:9 size. Full-screen `CAPTURE` panes (live and authored class `CAPTURE`, authored `3840×2160` — across all 164 v131072 layouts, `ShortCutBG_00` 2 and 3, `MenuBG_00` 2, `SystemBG_00` 3, `MessageLog_01` 1, `GameOver_00` 1, `StaffRollEnd_00` 2 and 3, and `TitleMenuBG_00` 3, each paired with a `3840×2160` `PICTURE` pane that `layout calc matrix` already stretches) take the screen's height too, so blurred backdrops copy the full tall frame instead of stretching the centred 16:9 band ~1.11× at 16:10. `ShortCut_01`: the bottom-origin shade under the item carousel (1, `P_Bg_00`, `3840×1362`) and the bottom-right Back prompt (5, `Pa_Guide_02`) move down to the screen's bottom edge; the carousel and its item-row controls stay in place.

The movies (`movie draw`, `main+0x3b5c710`: the title screen's background and the opening): the draw's viewport is the whole frame buffer, so the 16:9 movie filled a taller frame, 1.33x taller at 4:3 (the title's moon an oval). At `+0x64`, after the viewport is built and before `main+0x2846e0` applies it (viewport and scissor), a rect taller than 16:9 becomes 16:9 about its centre, with black above and below; the art keeps its shape as the menu backgrounds do. The title's moon, height / width (3 frames each): 4:3 1.27 to 1.33 before, 0.98 to 1.01 after; 16:10 1.09 to 1.12 before, 0.99 to 1.01 after; 3:2 0.99 to 1.01 after; 16:9 0.99 to 1.01.

**3D view.** On a taller screen, the three projection stubs (`perspective proj`, `camera update`, `device proj`) update `sead::PerspectiveProjection` in place for ~16:9 projections (`|aspect - 16/9| <= 0.01`) before reloading `tan` and `aspect` to build the matrix: `+0xb0` (`aspect`) takes the screen ratio `r` (`state +0x58`), and when Vert+ is active (`state +0x60 > 0`, the default; `DM_SCREEN_FOV=off` sets `-1.0` for Hor-) `+0xac` (`tan`), `+0xa4`/`+0xa8` (`sin`/`cos`), and `+0xa0` (`fovy = 2 * atan(tan * k)`) are updated too; the stubs also enter the helper for a projection already at `r`. Whether a projection is already widened is kept per view: a 64-slot move-to-front LRU table at `state +0x400..+0x7ff` holds each widened view's pointer and the `fovy` and `tan` it was given (active views stay hot and return on their own slot with zero table writes when already MRU, while transient views evict only the LRU tail), serialized by a leaf ARMv8.0 spinlock (`ldaxr`/`stlxr` + `yield`, `stlr wzr` on exit) at `state +0x3fc`. Without that lock, `camera update` and `device proj` running across main and worker threads raced on the move-to-front shifts, the 70-instruction gap between writing `slot[0].view` and `slot[0].(fovy, tan)`, and concurrent in-place widening of a dirty projection, causing random single-frame double-widened (`k×`) FOV flickers in gameplay ([issue #3827](https://github.com/seedds/nxnative/issues/3827)). A view is widened again only when its angle is not one a populated slot holds; a view at `r` with no slot is a copy of a widened one and is left alone. Until 2026-12-05 the guard was the aspect (`!= 16:9` meant widened) and a global ring of 64 widened `fovy` values, which failed both ways at random at 16:10, in play and cutscenes: `sead`'s `setFovy` (`main+0x3485b70`) writes the angle but not the aspect, so an angle set again on a view already at `r` was drawn unwidened (about 11% closer), and once other views pushed a view's `fovy` out of the ring it was widened twice. The 3D view jumped between zoom levels. Before this fix, `47578ded` changed only the matrix-builder registers while leaving the stored object at 16:9, so `camera update` (`main+0x33ab44`/`0x33ab64`) and the scene view (`main+0x235be0`, `tanf` at `main+0x237468`) culled and fitted sun shadows with the 16:9 frustum: objects popped at the top and bottom edges and the ground turned dark in shadow past a line ([issue #3202](https://github.com/seedds/nxnative/issues/3202), [PR #3209](https://github.com/seedds/nxnative/pull/3209)). Verified headless on `Mac18,5` (macOS 27.2.1, Xcode 27.2, cached chain `13b3bdb97e7e`, Kakariko Village default, pitched-up and pitched-down views, 2026-11-23): pre-fix `47578ded` at 4:3 reproduced both the bottom-edge culling/dark band and the pitched-down dark shadow line across the steps; after the fix, `16:10` (`2560x1600`) and `4:3` (`2560x1920`) both preserved exact 16:9 horizontal framing with extra vertical view and clean shadows/culling at all edges, `DM_SCREEN_FOV=off` at 16:10 showed Hor- framing, and `16:9` was unchanged. Physical iPad and iPhone Duo verification remain pending.

Verified on the Mac (v131072, Kokiri/Goron City gameplay): `16:9` (`0`, `2560x1440`), `16:10` (`1.6`, `2560x1600`), and `4:3` (`1.333`, `2560x1920`) all keep `heart1` at `68x33` (`h/w = 0.485`, shifted vertically by half the extra height) with unstretched HUD widgets and Vert+ 3D framing.

The revised hooks matched all 26 indexed pane rules against the v131072 layout archive. A headless run on an M4 Pro (macOS 27.2.1, Xcode 27.2, cached chain `df1800562702`) presented `2560x1920` at 4:3. The captured title movie was `2560x1440` with 240 black rows above and below. The Items pause menu showed the top bar and guide row at the edges with a round Bomb preview. Physical iPad verification of the revised title movie is pending.

The dungeon-minimap, full-screen capture, quick-item, loading-icon and Options-backdrop additions ([PR #3621](https://github.com/seedds/nxnative/pull/3621), [PR #3461](https://github.com/seedds/nxnative/pull/3461), [issue #3345](https://github.com/seedds/nxnative/issues/3345)) were verified headless on an Apple M4 Pro (v131072, cached host/library chain `7c0c514fde33`, 2026-12-03) at `16:10` (`2560×1600`), `4:3` (`2560×1920`), and `16:9` control (`2560×1440`): Options (`SystemOption_00` + `TitleMenuBG_00`) extended the left brown backdrop cleanly from header to bottom edge with no top gap at 4:3; quick-item (`ShortCutBG_00` + `ShortCut_01`) kept blurred HUD/world aligned with gameplay, shaded to the bottom edge, and anchored the Back prompt at the bottom-right corner; `LoadingFade_00` anchored the Triforce loading icon to the bottom-right corner across all three aspects; `MenuBG_00` pause capture and Zora's Domain field minimap icons stayed aligned; and `16:9` was unchanged. Dungeon minimap alignment (`MapMenu_00` node 86) was verified on ARM64 in `test_ocarina_screen_shape.py` (all 17 unicorn tests passing) and in Dodongo's Cavern in PR #3621; physical iPhone/iPad verification remains pending.

## Files

One [NUP container](../../../docs/development.md#the-packing-script-in-detail) of 25.6 GB: `scripts/pack_nup.py` unpacks it to `extract/v131072/`. The RomFS keeps most files as zstd with dictionaries from `Pack/ZsDic.pack.zs`. The movies are AV1.

## Update 1.1.3

The 1.1.3 NUP (26.3 GB) is one base package holding the whole updated game, its header at `v262144`; a NUP's base package is `v0` whatever its header says, so it is registered as `v0 1.1.3` ([`game.tsv`](game.tsv)). It rebuilt `main` only (`b2881798…`): its `subsdk0` and `sdk` are 1.1.1's. The core patches (frame ratio, dynamic resolution, render scale, and movie-frame counter) now use structural locators in [`patches.py`](patches.py) (`locate_ocarina`, `_locate_movie_frame`) so future recompiles keep them without per-build hashes, while the 18-function `screen_shape` sets remain optional verified fingerprint tables inside the same rule so an unmatched update still keeps the core patches. Checked on the 1.1.3 module (PR #4018, 2026-12-12) and locally on 1.0.0 and 1.1.1 (2026-12-14):

- The 25 functions the profile names were each found once on 1.1.3. Seven keep 1.1.1's fingerprint; five have 1.1.1's own code with a callee that changed; ten changed inside, by a global loaded at another in-page offset or a block the compiler laid out elsewhere; three changed more. The frame ratio is 1.0.0's function again (0x9a8 bytes, the division at `+0x108`, `main+0x6a3f30`); the camera update's blocks were laid out anew; the view-size update keeps its argument on the stack, which puts render scale's two sites 8 bytes earlier (`+0xcdc`, `+0xd40`).
- Every stub site is the same word at the same offset as on 1.1.1, and from none of them does a path read a register its stub clobbers before writing it (a forward scan of every path from each of the 22 sites the stubs return to, run on the 1.1.1 module too as the control; the dynamic-resolution stub replaces a whole function). The dynamic-resolution level function is still a leaf reading the same thirteen fields, and its update reads and writes the controller's 52 fields as on 1.1.1.
- Locally on `main` v131072 (`1.1.1`), the structural locators produce a byte-identical `main.patched.bin` and `main.fixups.tsv` (`0` red lines); on `1.0.0` (`33fa6c2c`), they also resolve the previously missed `movie_frame` cuts (`0x3aff174`, `0x3aff2b8`) and `render_scale` (`0x317be20`, `[x20, #0xe54]`) with `0` red lines. Re-running the rewriter on the real `1.1.3` `main` binary with the structural locators remains open (verified on synthetic `1.1.3`-shaped functions in `test_ocarina_drs.py`).
- The data: all 999 `UI/` files, the HUD helper's layouts among them ([Screen shape](#screen-shape-dm_screen_aspect-current)), are 1.1.1's byte for byte, as are five of the six `Shader/` files and the movie. Of 8,384 `Pack/` files in both, 8,364 are the same; 20 actor packs changed (enemies, a shop NPC, a Kakariko door, the temporary save area), and one is new. Three heap sizes moved by 25 KiB each, and the address and size tables are renumbered.

Played on the Mac on 2026-12-12 (an M2 Pro, 32 GB, macOS 27.2.1; host `bab0ce3da91c`, chain `7752ec7001b4`; fullscreen with the MetalFX upscaler and present upscaling, a 40 fps cap, a scratch save holding a copy of a saved game; the shots read by a vision model and measured by pixels):

- The title and its movie at 60 fps, the cap lifted for the movie. A saved game loaded; game time was 0.999 of real time in its first minute and 1.000 in each of the four after. The frame step held 4 ticks (30 fps) in 87 % of these frames and 3 (40 fps) in 13 %: each probe to 3 ticks failed, with the GPU at p50 23-27 ms a frame (frame time p50 33.2-33.4 ms).
- At `DM_SCREEN_ASPECT=1.333` ([Screen shape](#screen-shape-dm_screen_aspect-current); the log: `screen shape 1.333: output 1920x1440, layout 1280x960`): the title movie in a 2560x1440 band with 240 pure black rows above and below; the 3D view filling the frame as the 16:9 picture at the same scale with 240 more rows above and below (against the 16:9 shot of the same view, 77 % of the pixels within 12 of 255, against 52 % for the rows aligned at the top); the hearts at 88 px from the top, the control hint 69 px from the bottom and the minimap 190 px from the right and 59 px from the bottom, each where it is at 16:9; walked and turned with the camera following, shadows clean and no line across the ground; the map page and the items page with their top bar at the top row, their guide row at the bottom and their art at its 16:9 size. Game time 0.975 of real time in the minute of the load and the walk, then 1.000 and 0.998.
- Each window: one red line, the slow residency commit of the first frames (111 to 132 ms), and no unimplemented line. Not checked: what a still cannot show (a view whose angle flickers for a frame, edges that pop between frames), anything past the first minutes of play, and other Macs.
- Open: the prewarm rows the app packs are 1.1.1's. 4,459 of them name shader keys 1.1.3 does not have, and in one run 1.1.3's own shaders got 8 bases from the plain compiler (1.5 s, around its first gameplay frame); another run's exit added 12 pipelines to the archive.

## Shaders

- About 42,850 in `shader_map.tsv`, including 500 mesh and 20 task shaders in the BNSH programs ([Task and mesh shaders in BNSH](../../../docs/reference/shaders.md#task-and-mesh-shaders-in-bnsh-and-indirect-mesh-draws)), and the movie library's in an NDVE pack ([`nn::ndve`](../../../docs/reference/shaders.md#nnndves-movie-enhancement-file)).
- The runs here used a partial Mac library of the keys the playtests asked for, listed in [`shader_seen.tsv`](shader_seen.tsv) (7,276; building them took about 10 minutes when most came from the previous chain's libraries).
- Current: [`RED.F32.FTZ.RN`](../../../docs/reference/shaders.md#float-atomics-in-storage-memory) translates. The build's `Attribute offset 0x5C is not valid` (about 2,300 shaders) is a vertex shader's write to an output the translator drops, probably a shading rate, as `nvnCommandBufferBindShadingRateImage` and its family are no-ops: everything shades at full rate, which is right to look at and costs GPU time. Not verified against the hardware.
- **Explained: `[RED] stage 5 cb3 has no uniform buffer bound: shader a039399e6336de1b_b, …` at a save's load (`cb2` in other scenes).** Stage 5 is compute; the shader is `FoliageShader.sharcb`'s compute program at `cs_shader.bin#101` (128 threads a group). Its uniform slot 0 holds ten ascending task-range ends (words at 0x660 to 0x6f0, 16 bytes apart), one per kind of item, and each thread takes its kind from the range its task index falls in. Slot 3 (48-byte entries, index below 128) is read only by kind 2 and slot 2 (a 128-byte header and 288 entries of 64 bytes, 18,560 bytes as the game binds it) only by kind 3; all eight reads of slot 3 and all nine of slot 2 sit inside those two branches. At the Death Mountain Crater save (M4 Max, 2026-11-12) the ends were `0 0 0 12 13 13 13 13 59 59`: kind 2 has no task, so slot 3 is never read, and the game binds nothing there for this shader. The queue these dispatches run on (queue serial 5) had bound nothing at compute slot 3 before; the 256-byte placeholder the game binds at compute slots 0 to 13 in frames 0 to 2 is on queue serial 1. Right after that dispatch the game binds a 16,960-byte buffer at slot 3 for the next compute shader (`88ad7608996cac4a`), which stays bound, so the line appears once, at the first dispatch. The host misses no bind and the picture is unaffected ([An unbound uniform slot reads the zero bank](../../../docs/reference/rendering.md#an-unbound-uniform-slot-reads-the-zero-bank)). Which slot the line named depended on the scene, and with one line a run it hid any other shader's; each shader, stage and slot is now reported once, and that run showed no other.

## Frame rate

- The Mac launcher offers **Uncapped** when the rewritten frame ratio supports elapsed time. Gameplay has no host present interval. The ratio consumes the elapsed microseconds between presents, scaled by the game's own base rate. The host keeps the movie period and limits a single simulation step to 100 ms after a long stall.
- In windowless 1.1.1 tests on an M5 Max with the same copied save, the bedroom rendered 98.63 fps through walking and camera input and 99.49 fps in the following steady interval. The two stable clock samples after the turn were 6.004 game seconds in 6.003 real seconds and 5.990 in 5.990. A 697.5 ms frame during the route triggered the long-step limit. The test did not measure physical display refresh.

Measured on an M6 Mac with 16 GB, headless, on one walk with camera turns (`walk.sh` in the work folder).

- Current on an M5 Pro MacBook Pro (16-inch, 20-core GPU, 24 GB, macOS 27.2, 2026-11-09), `kokiri-deck` from a deck autosave with the full library of chain `dedc9391c30b`, at full resolution (Dynamic resolution off), two runs a variant: in a window a locked 60 fps (59.8–60.0, frame p99 16.8–19.4 ms, GPU p50 10.2 ms). In fullscreen on its ProMotion screen it held 40 fps (39.6–40.1) at the same GPU time, with every present a 120 Hz refresh late and every other link tick skipped: [The 60 Hz link at 40 fps in fullscreen on a ProMotion screen](../../../docs/reference/frame-rate.md#the-60-hz-link-at-40-fps-in-fullscreen-on-a-promotion-screen). With the 120 Hz link there, 58.8–59.6 fps, frame p99 25.3 ms; with the screen held at its fixed 60 Hz mode, 60.0 fps, frame p99 16.9 ms. Fullscreen on 120 Hz ProMotion now keeps the variable mode with the 120 Hz link (at 60 and 30 fps), which showed frames sooner than fixed 60 Hz in gameplay on an M5 Max and in synthetic ProMotion fullscreen tests on an M4 Pro (same entry). MetalFX present upscaling to the 3456-wide fullscreen cost no measurable GPU time (59.4–59.7 fps). Resident about 10 GB, GPU allocated 11.2–11.4 GB; the prepare step took 7.3 s on a first start.
- **Base M4 Mac mini at full resolution, 2026-11-15.** On a 10-core GPU with 16 GB and macOS 27.2, the standing part of windowed `kokiri-deck` measured 24.8 ms GPU p50 on `0def324d` (two or three runs per variant). The mesh stage allocation change from #2308 measured 23.8 ms. Family compression from #2573 and `DM_UPSCALER=metalfx` each measured 23.5 ms, and combining them with the encode thread gave 22.2 ms. The encode thread alone showed no gain. [PR #2783](https://github.com/seedds/nxnative/pull/2783)
- **Fullscreen play on the same Mac.** With `0def324d` plus #2308 and #2573, the MetalFX upscaler, a 30 fps cap and docked 1920×1080 3D rendering with dynamic resolution off, Kokiri Forest and Hyrule Field ran near 30 fps with dips to 18–23. The Deku Tree held 30 fps. Hyrule Castle Town ran at 13–15 fps with GPU p50 of 35–46 ms and frame times of 60–90 ms. Some Kokiri runs showed GPU spans about twice the summed GPU time. [GPU idle gaps](../../../docs/reference/frame-rate.md#the-gpu-idles-with-the-next-command-buffer-already-committed) · [Memory](#memory)
- **Separate base M4 Mac mini run.** A 117-minute session used docked mode, the 0.8 render-scale tier (`DM_GFX_SCALE=1`), guest files, both MetalFX upscalers, dynamic resolution off and a 60 fps target with frame hold. Of 898 timing windows, 402 had a median near 60 fps and 493 near 30 fps. All 17 frames lasting 1–2.6 s coincided with first-use pipeline builds. [Follow-up report](https://github.com/seedds/nxnative/pull/2783#issuecomment-6929249107)
- Current: the title and menu, a movie behind them, are a locked 60 fps (p50 16.67 ms, GPU span 15.6 ms).
- Resolved: the title movie and the cutscene movies stuttered in small regular jerks at that steady 60 fps on a Mac that decodes AV1 with dav1d (M1, M2). The frames were on time and the movie's pictures were not: the player's `advance` (`main+0x3b61ea0`) found no new picture in 546 and 569 of about 2,900 frames of the title on an M2 Pro, and showed the last one again. Two causes, both general: [packets decoded inside the submission](../../../docs/reference/movies.md#nncodec-packets-decoded-inside-the-submission), on the player's one reader thread, which also gives the shown pictures back, and [dav1d one frame at a time](../../../docs/reference/movies.md#dav1d-decoded-one-frame-at-a-time) (15.4 ms a packet in the movie's heaviest five seconds, 122 ms the longest). After: 0 or 1 in 2,567 to 3,036 frames a run (eight runs of 54 s, headless, `DM_PROBE=main:3b61ed8,main:3b61f80` counting the failed and the good calls), and `DecodeAsync` returns in 0.1 ms at the median and 1.1 ms at the 99th percentile, from 1.9 and 120 ms. Open: not run on an M1 or M2 with four performance cores, nor on an iPad; a Mac with a hardware AV1 decoder (M3 on) decodes with VideoToolbox, where only the first cause applied, not measured.
- Resolved for frames of two vsyncs ([issue 1501](https://github.com/seedds/nxnative/issues/1501)): parts of the opening played with no sound, the mix silent for about a minute. The movie's picture was behind its sound, which ended first: [the game's movie player takes one picture a frame](../../../docs/reference/movies.md#a-player-limited-to-one-picture-a-frame-falls-behind-its-sound), so each frame of two vsyncs left the picture one further behind, for the rest of the movie. Measured on an M4 (10-core GPU, 24 GB, VideoToolbox), headless, from an empty save into the opening's first movie (`Dm_Kokiri_0000`, 9,254 pictures, 154.2 s), by a host that logs the pictures' stream time and the renderer's silent frames each second:
  - at the 60 fps target on `78671525`, one run while the Mac was busy (GPU p50 14.5 to 26 ms, the hold going between 1 and 2): 154.00 s of the movie took 216.85 s, and the mix was silent for the last 59 s of it (62.85 s behind at the end). A run with the Mac idle held 60 fps and lost nothing (153.98 s);
  - at a 30 fps target (`DM_FPS_TARGET=30`, the launcher's Frame rate), three runs a side on the host of `09a91c5c`: without the cut 154.00 s of the movie in 307.97, 307.95 and 307.95 s (0.500), the mix silent for the last 153 s each time; with it in 154.03, 153.97 and 153.97 s (1.000) and no silent second. Game time was 1.000 of real time on both;
  - at the 60 fps target with the cut, one run with the Mac idle: 153.84 s, no silent second, and the game went on into the Great Deku Tree scene. The title movie, 9.88 s behind after its first 36 s without the cut (the long frames of the start), was level with its clock (48.70 s for 49.00 s).

  These runs were on hosts before [PR #2622](https://github.com/seedds/nxnative/pull/2622), which now lifts a 30 fps target to 60 while a 60-picture movie plays (below); the 30 fps runs stand for a step held at two vsyncs, as under the thermal cap or on a GPU that does not hold 60.

  The opening's subtitles, its narrator's voice lines and the title logo are on the event's timeline, which follows the movie's frame: [The movie's frame counts frames drawn, not pictures](../../../docs/reference/movies.md#a-movies-frame-counts-frames-drawn-not-pictures). Runs on the M6 used `host_mr` (main of 2026-11-14 with PR #2622, chain `73b94575300e`), from an empty save into the same movie at the 60 fps target, with a shot every 4 s. Times are seconds after the movie's first picture:
  - **Reference (no lag, no cut):** "Long ago…" 4-12, "At the very edge…" 16, "Within it…" 24-28, "These forest dwellers…" 36, "Each had a fairy…" 40-44, "who did not have a fairy." 56 over the tapestry. The logo showed 148-161.
  - **Two vsyncs forced (`DM_TEST_PRESENT_LAG=1,20`), no cut:** the picture ran at half speed. Each subtitle stayed on its picture, at about twice its time ("These forest dwellers…" 68-72, "who did not have a fairy." 112).
  - **Two vsyncs forced, the picture cut only:** the picture kept real time. The sleeping Link showed at 64-88 as in the reference, and the movie ended at about 149 s. The subtitles still came at about twice their times ("who did not have a fairy." 105-109, over Link in the night town), and the logo never showed: 149-161 were black, then the forest. This is the subtitle lag that [PR #2072](https://github.com/seedds/nxnative/pull/2072) reported on a Duo with the same cut.
  - **Two vsyncs forced, both cuts:** every cue on its reference picture. "Long ago…" 4-12, "At the very edge…" 16, "Within it…" 24-28, "These forest dwellers…" 40, "Each had a fairy…" 44, "However…" 52, "who did not have a fairy." 56 over the tapestry, the logo 144-160, the forest from 172. The decoder reached its end after all 9,254 pictures.
  - **No lag, both cuts:** every cue on the same picture as in the reference, all about 4 s earlier by this run's start time ("who did not have a fairy." 52 over the tapestry, the logo 140-148), the movie through all 9,254 pictures.

  The cuts ([`patches.py`](patches.py)) give the player its constructor's value for two pictures a frame, let its update take up to three (the frame step's largest hold; the limit itself cannot be 3, as it also sizes the decoder's pipeline: [the entry](../../../docs/reference/movies.md#a-player-limited-to-one-picture-a-frame-falls-behind-its-sound)), and make the movie's frame its count of pictures taken. With all three, on the same host and route: 60 fps, the opening in 155.5 s; two vsyncs forced, 153.8 s; three vsyncs forced (`DM_TEST_PRESENT_LAG=1,40`), 161.6 s, against 231.6 s with a cap of 2. "who did not have a fairy." came over the tapestry at 52, 52 and 56 s, and no run had a red line. The span is the log's long-frame times, to a second or so. Limit 3 with the pool kept at 4 broke the title movie (a VideoToolbox decode error after 150 pictures). Open: frames of four vsyncs or more; not listened to; the missing item and chest jingles in play that the issue also reports were not reproduced or looked into, and no movie plays there.
- Game speed: the game steps its time by a frame ratio, its base rate (60, or 30) / its int frame rate, whatever the frame took (`main+0x6e6cc4` on v131072), so frames longer than a vsync played in slow motion (seen by the user on a slower Mac; [issue 1375](https://github.com/seedds/nxnative/issues/1375)'s M1 Max ran the title at about 28 fps). With `fps_target 60` the ratio is the host's frame step × base / 60 ([A fixed frame step plays in slow motion on a slow Mac](../../../docs/reference/frame-rate.md#a-fixed-frame-step-plays-in-slow-motion-on-a-slow-mac)), a stub placed by its function's fingerprint ([`patches.py`](patches.py)). Mac runs on the M6 (2026-11-08, a test host on the libraries of chain `3ee493b2c3a4`): the user's play sessions held 60 fps with 2- and 3-vsync holds while areas loaded, game time 1.000 of real time by the host's count. That count is the stub's own; no run on a Mac slow enough to show the slow motion before and after.
- 40 fps (2026-11-14, [PR #2840](https://github.com/seedds/nxnative/pull/2840)): the stub divides by the step's unit, ticks of 1/120 s (state `+0x38`, the `FRAME_STEP_120` capability), so `DM_FPS_TARGET=40` steps 3 ticks, a ratio of 1.5 ([40 fps in ticks of 1/120 s](../../../docs/reference/frame-rate.md#40-fps-in-ticks-of-1120-s)). Headless on an M3 Max (outdoor save, camera pans every 12 s and a walk, 210 s each): game time 0.995 / 1.001 of real time at 40, 0.999 at 60, 1.001 at 30; frame p50 25.05 ms at 40 (falling back to 4 ticks under load, GPU p50 22.6 ms); audio queue steady at 4.0 blocks, no underruns, in every mode. The camera turned by the right stick turns as far at 40 as at 60 and 30 (one hold of 4 s or 2 s at 100 s, single shot at rest at 106 s; mean picture difference 40 against 60 8.7–11.3 at 4 s and 13.5 at 2 s, two 60 runs 12.5 apart, while 60 held 3.5 s or 2.67 s differs by 35–50, ruling out a speed error of 1/8 or more). Open: one reader of the ratio truncates it (`main+0xa682ec`: `(int)(ratio × n)` per frame toward a target value, 2/3 speed at 40 for small n; its user unknown). On an iPhone (2026-11-14; A20 Pro GPU, iOS 27.2, 120 Hz screen, handheld on battery, Render scale 0.33, Dynamic resolution on, Game's upscaler MetalFX, Upscaling off; earlier base `ccd834e0` with a fork's patches, scripted 10-minute walk, single cold run per target): at 40, 39.4 fps on screen over 120–595 s (96 % at 25 ms, 3.7 % at 33 ms), game time 1.000 of real time, thermal state fair from 324 s and never serious; at 60 on the same build and route, 34.5 fps (27 % at 16.7 ms, 72 % at 33.3 ms), thermal state serious from 444 s and capped to 30 after it (before that, 120–440 s, 36.5 against 39.5 at 40). Not yet run on a 120 Hz Mac window/fullscreen or on an iPhone with this `main` host.
- Sizes since the host answers graphics scale tier 0 docked ([The graphics scale does not follow the operation mode](../../../docs/reference/services.md#the-graphics-scale-does-not-follow-the-operation-mode)): the game's output is 2560x1440 and its top internal resolution 1920x1080. Every size and time in this note was taken with tier 1, at 0.8 of that (2048x1152 and 1536x864, and the dynamic resolution's levels with them), and has not been taken again. With tier 0 on `main` (two contributors' runs, only that answer changed): M4 Pro (20-core GPU), docked, fullscreen, GPU p50 15.0 ms against 12.9-14.0 ms, 59.0 fps against 55.8-59.8; M5 Pro (20-core GPU, 48 GB), Dynamic resolution off, 24 minutes of play, GPU p50 12.7 ms, 58.4 fps. Open: a slower Mac, and the routes of [`bench.tsv`](bench.tsv), with tier 0.
- Current: walking the village at the game's top internal resolution, 1536x864: a locked 60 fps, mean 16.67 ms over each settled window. Per 2,700 frames: 0-8 frames over 25 ms and 0-2 over 33 ms. Frame p95 17.8-18.9 ms with no window, as the game's own loop moves around its fence wait; in a window p95 17.8 ms, 3 over 25 ms and 5-16 over 18 ms per 600. GPU span p50 16.5 ms, summed GPU 15.8 ms, CPU 6 ms, about 101 passes a frame. The heavy stretch where the village opens (about 1,560 draws) holds 16.65-16.8 ms by lowering its resolution, then returns to full. The main pass used to sit at 763x429 at the same GPU time: [marked shaders tested depth late](../../../docs/reference/frame-rate.md#a-hosts-own-store-in-a-fragment-shader-moves-its-depth-test).
- Before [pool shaders stopped counting as depth readers](../../../docs/reference/rendering.md#pool-shaders-taken-as-depth-readers): passes 118, 104, 219, 224 in a four-frame cycle, frame times 15, 15, 18, 18.5 ms, mean 16.9 ms. Half the frames rendered the reflection probe's faces with one draw a pass.
- The host's GPU figure adds up command buffers, which overlap, so it reads above the real span: 17.5 ms was never a frame's real time. The real span is `@gpu_end_ms − @gpu_beg_ms` in `DM_NVN_TSV`, or the `first start to last end` of `DM_NVN_GPUPROF`.
- The roughly 1 ms the [wind fix](../../../docs/reference/shaders.md#dead-code-removal-dropped-a-coordinate-of-a-multi-output-instruction) seemed to add: 0.66 ms of it is the upscaler, 416 → 1076 µs, because its variants then read what they had lost. It is doing its real work.
- Attachment traffic was not the cost it looked: 254 MB load and 277 MB store remain, and the cheapest passes move 20 MB in about 30 µs. The pass count was the cost.
- **Alias takeover cost on current main:** Measured separately from the other changes of [PR #2677](https://github.com/seedds/nxnative/pull/2677), against `8d62601f` on an M4 Pro (14 CPU cores, 20 GPU cores, 48 GB, macOS 27.2.1). A CPU fixture retains one 16 MiB RGBA8 alias through a live serial and repeatedly takes over the same storage as R32F. Two processes per side, interleaved, each with seven batches of 10,000 takeovers after warm-up: per-process median elapsed time 4.29 / 4.71 us before, 1.64 / 1.52 us after. The held entry stays in all four processes. This measures only [the repeated overlap checks](../../../docs/reference/frame-rate.md#a-storage-takeover-looked-at-a-spared-entry-once-per-64-kb-cell); it does not establish a game frame-rate gain. Separate headless bridge runs against the same main, two per variant, remain at 60.0 fps in settled frames 3000-4999 on both sides; they establish no alias-only frame-rate gain.
- Resolved: 25-40 ms frames while the GPU sat idle with the next command buffer committed, 51-75 per 2,700 in a bad run: [the GPU idles with the next command buffer already committed](../../../docs/reference/frame-rate.md#the-gpu-idles-with-the-next-command-buffer-already-committed). What holds Metal's submission queue in the kernel is still unknown.
- Resolved: with guest files on, about half the launches on 16 GB Macs fell into a state where the driver wired memory tens of thousands of times a second: 23-36 fps in Link's room on an M4 (10 runs of 20), 13.6 fps median on Kokiri Forest's route on an M2 at a 30 fps cap (5 of 5, [issue #2751](https://github.com/seedds/nxnative/issues/2751)). With the residency sets named on each command buffer instead of attached to the queues, in none of 20 and none of 4: [the driver wires memory tens of thousands of times a second with residency sets on the queues](../../../docs/reference/frame-rate.md#the-driver-wires-memory-tens-of-thousands-of-times-a-second-with-residency-sets-on-the-queues). Why the two routes differ is open. Issues #2277, #2213 and #2629 report slow states like it on other Macs; whether they are this one is not checked.
- Resolved: Kakariko Village at 30-70 ms a frame with 1,502 `background render pipeline creation failed … MDB_MAP_FULL` lines after a compacting prewarm of 40,000 rows put 8,693 bases into one archive period: [Metal's archiver store filled by one flush period](../../../docs/reference/rendering.md#metals-archiver-store-filled-by-one-flush-period).
- The title movie's network took 14.8 ms of compute a frame here (median from frame 3,000), so the title held 60 fps with almost nothing to spare, and slower GPUs fell below it: [issue 1375](https://github.com/seedds/nxnative/issues/1375), 35 ms on an M1 Max. Since [HMMA chains keep their matrices in the SIMD-group](../../../docs/reference/shaders.md#hmma-chains-keep-their-matrices-in-the-simd-group), 11.4 ms, and the GPU span 11.9 ms instead of 15.6 (26.7 → 18.9 ms of compute on an M4 with 8 GPU cores). Not measured on an M1 Max since.
- [Extended products behind spirv-cross's optnone helper](../../../docs/reference/shaders.md#extended-products-behind-spirv-crosss-optnone-helper): measured with `scripts/bench.py` on an M4 Pro with a 20-core GPU (2026-11-09), three runs a variant, medians, each variant with its own warmed pipeline archive and no red lines. Main `c78d7375` (chain `89f44f9b6bb0`) against [PR #1741](https://github.com/seedds/nxnative/pull/1741)'s literal-only rewrite (`e82b21a8fa3b`) and the overloads (`a5eef48f7122`). On `kokiri-deck` (default settings), GPU time was 15.55 / 15.54 / 14.76 ms, frame rate 54.0 / 55.6 / 59.1 fps, and frames over 1.5 vsyncs 210 / 149 / 29 in the 45 s window. On `title-movie` (empty save, `DM_OPMODE=1 DM_UPSCALER=game DM_PRESENT_UPSCALE=off`), GPU time was 12.96 / 12.48 / 12.44 ms, and all three held 60 fps. The shots match. On the PR author's M1 Pro, the title movie went from 26.57 to 28.40 fps with the literal-only rewrite. Not measured on the iPhone.
- Current: the title and the opening movies' network runs as the host's kernels ([the NDVE movie network by the host](../../../docs/reference/shaders.md#the-ndve-movie-network-by-the-host), on by default): on an M4 Pro with 20 GPU cores, the `title-movie` route's GPU time 12.78 → 6.77 ms a frame (p50, three runs each, both at 60 fps); on the PR author's M1 Pro with 16, the network alone 36.3 → 10.8 ms. Not measured in the game on an M1-class Mac or the iPhone yet.
- **M1 Max exterior upscaling, 2026-11-09.** On an M1 Max with 32 GB, macOS 27.0.1 and chain `39417042cfe8`, the NDSR and `DM_UPSCALER=metalfx` sessions recorded GPU span p50 of 27.52 and 25.17 ms, summed GPU p50 of 25.66 and 23.09 ms, and frame p50 of 33.31 and 33.32 ms. The comparison counted only exterior frames with at least 2,000 draws. The scenes differed, with median draw counts of 2,592 and 2,205 respectively. The player preferred the MetalFX picture in these sessions. [PR #1933](https://github.com/seedds/nxnative/pull/1933)
- **M1 Max exterior encoder profile, 2026-11-09.** On the same chain, `DM_NVN_GPUPROF` sampled 13 full-resolution frames with about 1,516 draws each. Render encoders took 10.95 ms per frame and compute and copies took 4.93 ms, for 15.88 ms of work in a 21.86 ms span. About 6 ms was idle between encoders, with a median gap of 13 µs across roughly 130 boundaries. The main 1536×864 pass shape accounted for 36.3% of encoder time. [PR #1933](https://github.com/seedds/nxnative/pull/1933)
- **M1 Max pass-entry barrier experiment, 2026-11-09.** A diagnostic gate skipped 3,846 of 33,251 full pass-entry barriers. Across seven 600-frame phases per configuration in one run, GPU p50 was 21.79 ms with the gate and 22.14 ms with full barriers. Frame p50 was 33.31 ms in both. See the reference for the later host fix and its measured results. [PR #1933](https://github.com/seedds/nxnative/pull/1933) · [Draw passes that wait for each other again while images share memory](../../../docs/reference/frame-rate.md#draw-passes-that-wait-for-each-other-again-while-images-share-memory)
- In a run that takes shots, each shot costs its frame 60–100 ms, and `DM_NVN_GPUPROF` and pass dumps slow the frames they cover.
- Resolved: the castle town market at 9–12 fps on a first visit, with the GPU at 24–26 ms a frame and the main thread busy searching the pipeline archives: [archive searches repeated while the build table is full](../../../docs/reference/frame-rate.md#archive-searches-repeated-while-the-build-table-is-full). Game v131072. On an M5 Mac (macOS 27.0.1, a host near `bd979ced`), CPU translation 113.8 → 6.4 ms a frame and failed searches 9,208 (30.5 s) → 5 per 300 frames, frame p50 107 → 28.5 ms. On an M4 Pro MacBook Pro (24 GB, a host near `1794a35`, real play), failed searches about 49,000 → 5–57 per 300 frames, frame p50 84 → 16–20 ms, main thread 854 → 440–600 ms/s, game time 0.605 → 1.000 of real time. In both, the build table stayed full (384 in flight). Neither is a controlled A/B: the second visits started with the first visit's pipelines prepared (489 more on the M4 Pro), which explains part of the lower GPU time. The drop in failed searches is the change's direct effect.
- Resolved: frames of 50–170 ms on entering the castle town, in a second run as in the first, with `new pipelines 1` or `0` and the time under `predictions`: [pulling stand-ins made for predicted keys that are never drawn](../../../docs/reference/frame-rate.md#pulling-stand-ins-made-for-predicted-keys-that-are-never-drawn). Game v131072, M4 Pro, the town entry route (headless, `DM_FPS_HOLD=off`): the three predictions of the route 30.8, 104.4 and 54.5 ms → 0.5, 2.0 and 1.4 ms, pulling pipelines made 244 → 1; frames 910, 1458 and 1787 (48, 132 and 71 ms) are no longer long. The long frames left on the route are texture uploads.
- Resolved: frames of 30–64 ms while walking into the castle town, with `new pipelines 0` and `6 re-uploads, 227.4 MB / 32.0 ms`: the loader fills a 1800x1380x8 R16 array (38.5 MB) and three block-compressed textures over several frames while they are drawn, and each use read the whole texture again, up to 8 times in one submission: [a texture written while it is drawn read whole at every use](../../../docs/reference/frame-rate.md#a-texture-written-while-it-is-drawn-read-whole-at-every-use). Now one look a submission and only the written layers: 25 ms at most there. The single-image textures (3072x2096 BC5, 3056x1152) are still read whole, once a submission (open).
- Open: frames of 100–650 ms when an area first loads (640 first uploads, 321 MB, in one frame of 294 ms; another 640 ms of submit with 68 MB).
- Resolved (long-session confirmation on [issue #2507](https://github.com/seedds/nxnative/issues/2507) open): area loads that grew slower over a session (80 ms >30 ms in loads 1–20 to 584–640 ms in loads 121–200, up to 1.5 s, all in `submit+present` with the GPU idle): [packaged-texture and CPU-written tables walked by every memory pool Finalize](../../../docs/reference/nvn-objects.md#packaged-texture-and-cpu-written-tables-walked-by-every-memory-pool-finalize). Both tables are now partitioned by memory pool, with dead packaged-texture entries compacted before growth.
- `DM_NVN_TBDR=1` was tried and did not help: p95 19 ms on the same walk, against 17.8 (the TBDR mode has since been removed).
- The first long run on a new chain is slower (p50 60–114 ms), while `MTLCompilerService` compiles pipelines; the next run is not.
- [`pso_manifest.tsv`](pso_manifest.tsv.gz) seeds the [prepare step](../../../docs/development.md#the-prepare-step) of a first start: 9,625 rows (8,376 shaders, 1,112 render and 137 compute pipelines) recorded on an M3 Pro Mac (macOS 27.2) with no lists present, over boot, the title and its movie, a new game and the opening, Link's house, Kokiri Forest and a save load ([PR 1493](https://github.com/seedds/nxnative/pull/1493)), and five compute pipelines Saria's greeting builds (Deku Scrub, Business Scrub, Deku Baba), found in [PR 1488](https://github.com/seedds/nxnative/pull/1488). With the list empty, a first start with a cold Metal shader cache showed a black picture with the title music for minutes: one title frame built 11 pipelines and loaded 12 shader libraries in 252.6 s on that Mac ([issue 1477](https://github.com/seedds/nxnative/issues/1477)). Before compute pipelines were in the offline archive, a true first start with the list prepared for 134.7 s on an M4 MacBook Air and then had no frame over 0.25 s to a save load. Open: the first start has not been measured with the archive's compute pipelines, nor on iOS, where this game has no bundled archive (no `pso_mtl4`) and the list is all a first start has; the render bases the `R` rows need are not in the offline archive. A longer list from hours of iPad play (PR 1488, 9,789 rows) prepared 16 s longer on that MacBook and avoided only 7 render builds that made no frame over 100 ms. A further 4,959 rows (3,193 shaders, 1,579 render and 187 compute pipelines) are the rows of an iPad Pro (M5)'s own lists that it lacked, and rows recorded on a Mac on first looks at places a new player reaches next: the forest bridge (Saria's farewell), Hyrule Field, the Lost Woods and Kokiri Forest. There, with only the iPad's lists, the Mac built 344 render pipelines in play in Hyrule Field and 362 on the bridge (frames up to 749 and 1,273 ms), against 0 and 5 with them (up to 236 and 385 ms, the load frame and the bridge's cutscene); on the iPad, where each is built at its first draw (0.1-0.9 s), the stutter at a first look went away except in the forest's heaviest area. Another 7,058 rows (3,565 shaders, 3,061 render, 297 compute and 135 mesh pipelines) come from a MacBook Pro M5 (macOS 27) on v131072 across Kokiri Forest and the Great Deku Tree, Hyrule Field, Castle Town, Hyrule Castle, Zora's Domain and Lake Hylia ([discussion #3291](https://github.com/seedds/nxnative/discussions/3291)), bringing the list to 32,221 rows at the time. Later inbox captures on 1.1.1 added 61 rows, bringing the total to 32,282 (299 mesh pipelines). Cost: the prepare step of a cold first start (and offline prewarm prebaking) builds those pipelines too.
- With a window, the first start on a new chain runs the pipeline prebuild first: 33,190 shader pairs, 691 s on this Mac. A run with no window skips it.
- The opening movie runs at the movie's own 24 fps pace during the story section and cannot be skipped: about 8 minutes on a new file.
- Resolved: at a 30 fps cap (`DM_FPS_TARGET=30`) the title and opening movies played at half speed: the player takes one picture per game frame, and the movies are 60 pictures a second (their times whole milliseconds, also through the opening's story section). The frame step now follows the movie's picture rate: [The frame step follows a movie's picture rate](../../../docs/reference/frame-rate.md#the-frame-step-follows-a-movies-picture-rate) ([PR #2622](https://github.com/seedds/nxnative/pull/2622)). On an M6 at the 30 cap: 10 s of movie in 20.0-24.2 s before, 10.0-10.4 s after, the step 60 while a movie plays and 30 again when its decoder is finalized. Open: where the frames cannot hold 60 (an M1 with the movie network on), the step falls to 30 for late frames, and the thermal cap holds movies at 30; the player's own two-picture mode covers those frames ([A player limited to one picture a frame falls behind its sound](../../../docs/reference/movies.md#a-player-limited-to-one-picture-a-frame-falls-behind-its-sound), the bullet on issue 1501 above).
- **Program-switch / task-mesh argument reuse and unified `SER_LOG` serial notes ([PR #3554](https://github.com/seedds/nxnative/pull/3554)):** [Program switches, task/mesh draws, bindless pool patching, and serial-note overflow](../../../docs/reference/frame-rate.md#program-switches-taskmesh-draws-bindless-pool-patching-and-serial-note-overflow). On a base Apple M4 (`kokiri-deck`, `2560×1440`, headless, 3 interleaved runs per side vs `e693bb89`, 2026-11-30): `sub_cpu_p50` `11.65 → 9.01 ms` (`-22.7%`), `sub_minstr_p50` `87.47 M → 56.47 M` (`-35.4%`), `@args_enc` `1,778 → 1,296`/frame, and `24.9 → 28.2 fps` with matching screenshots. Isolated A/B on Apple M4 Pro (`kakariko/save`, headless, 2,020 draws/frame, 60 fps, 2 counterbalanced runs/variant vs `bde2e1a5c`, 2026-12-01): `sub_minstr_p50` `66.46 M → 54.28 M` (`-18.3%`), `sub_cpu_p50` `8.16 → 7.26 ms` (`-11.0%`), stale-submission pool rebuilds `2.04 → 0.00`/frame, with the 4,096-note ring delivering `-17.3%` instructions / `-9.8%` CPU and argument reuse cutting `@args_enc` by `-10.5%` (`-1.2%` incremental instructions).

### Prediction time on current main

Measured on 2026-11-17 against `8d62601f`, game v131072, chain `13b3bdb97e7e`, on an M4 Pro (14 CPU cores, 20 GPU cores, 48 GB, macOS 27.2.1). The headless route loads the child Hyrule Field save and stays on the bridge: frame-based menu input, no movement, no front-end keyboard or controller initialization. Two fresh processes per variant start from identical save and archive copies; two excluded routes, synchronous control then main, warm both predictor paths before the measured archive is frozen. Pipeline prebuild, prewarm lists and the bundled archive are disabled. The comparison covers frames 900-4999; the screenshot at frame 5000 is outside it.

The corrected predictor already landed in `9d3a5836`. Its control is the same current head with only the prediction's background-lookup branch bypassed, using the existing synchronous `hybrid_get` fallback; both retain the lookup-wait and archive-admission fixes. In the logged 300-frame windows covering frames 901-4800, the two controls' 54 / 53 predictions spend 922.6 / 448.8 ms of elapsed time on the submit thread; main's 52 / 53 spend 33.0 / 33.7 ms and hand 554 base lookups to workers in each run. Worst frames are 598.65 / 373.75 ms against 224.90 / 233.62 ms; first-visit rates 57.5 / 58.8 against 59.1 / 59.0 fps. Frames 3000-4999 settle at 60.0 fps on both. All eight standard-comparison processes (control, main, alias-only and submission-copy-only, twice each) have no red line or watchdog stop, and their fixed-frame views match. The earlier visible trials where the user moved Link are excluded. The original M4 Max frame of [issue #2827](https://github.com/seedds/nxnative/issues/2827) and iPhone performance remain to be retested.

### Archive-lookup phone retest

Not run: the owner waived the combined iPhone retest as a landing requirement on 2026-11-17. The lookup-wait fix ([PR #2770](https://github.com/seedds/nxnative/pull/2770)) and corrected background predictor ([PR #2677](https://github.com/seedds/nxnative/pull/2677)) have host-fixture, unsigned iOS compile/link and Mac regression coverage; their phone performance benefit remains unverified. For an optional future comparison, use corrected background lookups alone against the same host plus lookup-wait, with identical shader libraries, bundled pulling-base archive, prewarm lists, save, frame-rate cap (30 fps) and dynamic-resolution setting. Keep each run's starting device archive and pipeline list identical too; replaying the route first would warm away the race. Record the device, OS, build identities, shader chain and thermal state. The independent storage-takeover, submission-copy and sampler changes are outside this comparison.

From the same Kakariko save, walk into Hyrule Field and continue towards Castle Town and the castle grounds as time permits, within four minutes per build (under ten minutes of gameplay in all). Save each run's `Documents/log.txt` before the next launch. Compare the `pipelines up to frame` counters for background lookups found, `draws that waited: pulling base not made yet`, bases compiled and submit-thread pipeline time; check for new `[RED]` lines, crashes or missing geometry. The target is to remove draw compiles caused by a concurrent lookup that finds the archived pulling base. Other first-visit stalls need separate attribution. A run that does not overlap those lookups is inconclusive; phone validation remains open regardless of the Mac measurements.

### TonTon on iPhone Duo and Air (1.1.1, Metal 4)

The independent iOS 26 build uses [phone defaults](tonton-phone.h) only
for v131072 with the matching main, subsdk0 and SDK build IDs on shader
chain `3001f6435277`. It targets 60 real frames per second with the
existing elapsed-time step, a 0.75 render scale and spatial MetalFX in
place of eligible game upscaling passes. Explicit settings take priority.
An explicit dynamic-resolution setting prevents the scale override.

The phone renderer includes the dirty-page and sampled-texture indexing
changes from [upstream da4f102de](https://github.com/seedds/nxnative/commit/da4f102de6c264de059a755da08dff3e5feb36c6)
with cleanup on return to the library. While the FPS counter is visible,
the app samples submissions, presentations, maximum presentation gap,
thermal state and frame generation once a second in the foreground.
The log rotates at 128 KiB in `Library/Caches/TonTon-OOT-performance.log`.
A blocked UI thread may leave a gap in this log.

When frame generation is enabled, the phone default for
`DM_FRAMEGEN_SCALE` is 0.625. This reduces the snapshot and optical-flow
work independently of game rendering. The renderer retires old scratch
textures after GPU completion and reports interpolation dimensions and
GPU duration alongside presentation intervals. Frame generation stays
off by default. A user-specified scale takes precedence.

**Open.** Duo stalled entering water. The updated module was installed on
Duo and Air. The cause of that stall, sustained frame
rate and in-game time under load still need on-device verification.

## Dynamic resolution

- The controller (v131072; found by fingerprint, so the addresses are only for reading): the parameters are `game__gfx__DynamicResolutionParam` (`LoadThreshold`, `ReduceCounterMax`, `IncreaseCounterMax`, and a list of levels, each a `ResolutionReduceScale` and a `Priority`). Once a frame the update (`main+0x805aa0`) reads the frame's GPU time, subtracts what its cost model predicts at the current size and keeps the trend of that residual. The level function (`main+0x8065e0`) adds the residual to the model's cost at each level and returns the best level under the threshold: 0, the full 1536x864, when the current size fits. The update moves down after `ReduceCounterMax` frames that ask for it and back up after `IncreaseCounterMax`. Scripted `GPULoad` hints from event data (`main+0x31c3de0`) and `OneshotSetDynamicResolutionLoadThreshold` adjust it in cutscenes.
- Resolved on the host: after a loading screen it sat at its floor, 683x384, for minutes while the frame held 60 fps with GPU time to spare. A stale frame-start timestamp and event waits that idled the GPU made its timer read more than the frame took: [Dynamic resolution at its floor while the GPU has time to spare](../../../docs/reference/frame-rate.md#dynamic-resolution-at-its-floor-while-the-gpu-has-time-to-spare).
- Resolved in the game's model: with the host's timer right it still sat at 683x384 for good. The update takes the frame's load (about 0.2 ms a unit) less its small fixed-cost model, divides the rest by the square of the current scale, and the level function multiplies that back by each level's scale squared. The whole remaining cost is taken to grow with the pixel count, as on the Switch 2 its constants were tuned for. Here it hardly does: 683x384 cost 14.3 ms and 1536x864 14.7 ms on an M4 Pro (mesh, compute and the upscaler's fixed 2048x1152 dominate). A probe of the controller in play (levels 0..9 at 0.75..0.333 of 2048x1152, threshold 83, about 16.4 ms) read a load of 70-80 at 683x384, under the threshold. The extrapolation still put full size at 300-400, so it never stepped up.
- Current: the launcher's **Dynamic resolution** (`DM_DYNAMIC_RESOLUTION`, off by default). Off holds full resolution. On climbs one level at a time on the load measured at each level, with no model of how the cost grows, within the game's own level list, threshold and counters:
  - the threshold is the game's 83 (about 16.4 ms) at 60 fps. With the launcher's **Frame rate** at 30 (`DM_FPS_TARGET=30`) it scales by `60 / target` to 166 (about 32.8 ms), the GPU time a 30 fps frame has, so the resolution drops only when a frame would miss 30. On a MacBook Air M2 (10-core GPU, 16 GB, macOS 27.0, handheld 1440x810, MetalFX, 30 fps cap, scripted Kokiri Forest walk; [PR #1954](https://github.com/seedds/nxnative/pull/1954)), the game previously sat at its 854x480 floor; with the scaled threshold it stayed at level 0 (1440x810 in 100% of sampled frames, last load 134 < 166, frame p50 / p99 33.34 / 35.39 ms, 0.63% over 36 ms). Open: a heavy 30 fps scene that pushes load past 166 has not been measured yet;
  - down when the load has been over the threshold for 8 frames in a row, and that level is marked as not fitting;
  - up when the load fits and the level above was never measured, fitted when last measured, or was measured more than 600 frames ago (about 10 s at 60 fps, 20 s at 30).

  Nothing is decided until a level has held 8 frames, since the load is read a few frames late. The 8 frames in a row keep a single slow frame, or the first frames at a new size, from rejecting a level that fits. An earlier version stepped down on 2 frames over and stopped at level 2 after one burst to 90 at level 1. A version that stepped up only when the load, scaled by the next level's pixel ratio, stayed under the threshold sat at the floor too: 70 × 1.3 is over 83. Result (M4 Pro, 2026-11-09, `kokiri-still`, the full library on chain a02f1e0dfdde): from the floor to full size, then mostly at 1536x864. The load there is about 83, the game's own threshold, so a sustained frame over moves it to level 1 (0.70) for about 10 s. 59.9 fps, all 1,800 frames held at one vsync, frame p99 16.89 ms, GPU p50 14.5 ms. Loads by level: 72 at the floor, 75 at level 6, 80 at level 2, 82 at level 1, 83 at full size.
- Current: the launcher's **Render scale** (`DM_RENDER_SCALE`, 0.5 to 1.0, 1.0 by default) fixes the 3D views at that fraction of the game's own size and holds the dynamic resolution at its top level, as on Breath of the Wild and Tears of the Kingdom, with the game's own upscaler to the output. Two stubs in the view-size update (found by its fingerprint) multiply the scale the game computes and make the frame recompute the sizes whenever `[x20+0xe5c]` differs from the last scaled value; the level stub returns level 0 under a scale below 1.0 ([`patches.py`](patches.py), render scale; [PR #1903](https://github.com/seedds/nxnative/pull/1903)). Measured on an M4 Pro (20-core GPU, 2026-11-09, `kokiri-deck`, docked, two runs each, main `d8b2b64a1`, taken at graphics scale tier 1 where the top 3D size was 1536x864; the engine's own rounding gave 1171x659 at 0.75 and 781x439 at 0.5):

  | Render scale | main pass (tier 1) | GPU p50 / p95 | fps | frames over budget |
  |---|---|---|---|---|
  | 1.0 (the game's) | 1536x864 | 15.77 / 16.94 ms | 46 | 588 |
  | 0.75 | 1171x659 | 14.31 / 15.19 ms | 59.6 | 19 |
  | 0.5 | 781x439 | 13.25 / 14.34 ms | 59.7 | 18 |

  At the game's own size the GPU's p95 sat just over a vsync on that Mac, so the frame step held 2 vsyncs for stretches of the route; at 0.75 it held 60 fps. The pictures stayed clean at both scales. Open: measurements at tier 0 (1920x1080 base docked), handheld, `DM_SCREEN_ASPECT`, and iOS.
- Open: in heavier scenes it goes down to the floor for nothing. In the player's session (M4 Pro, 2026-11-09, Metal HUD) it held full size at loads of 80-84 until a scene took it to 94-102. It then stepped down to 683x384, where the load was still 83-86, about the same as at full size. It stayed near the floor at about 80 until a lighter scene (55 at the floor) let it climb again. The frame rate held about 60 throughout. The cost that decides the load here does not follow the resolution. The fix is to step down only to a level measured cheaper than the current one and otherwise climb back. Until then off, full size, is the better default on this Mac.

  It is a stub of the frame step rule in [`patches.py`](patches.py) that replaces the level function. It is placed by that function's fingerprint and the update's (it reads the update's fields `+0x8` and `+0x174`). The rewriter declares the `DYNAMIC_RESOLUTION` capability when it places the stub.
- Where the full-resolution GPU frame goes (M4 Pro, Metal System Trace, 2026-11-08): vertex/mesh 4.9, fragment 5.2, compute 4.3 ms per 1/60 s, and they do not overlap (their union is 14.4 ms, their sum 14.4). The heaviest passes: the main mesh pass (task `a5288d0a6c4971fd`, mesh `3439aaa071d868ae`, fragment `a1a56cf6d62ae798`), two foliage passes (task `47f9b38490dcf9a2`), and the upscaler's compute (`fa3033d05c0a41d6`, 177 HMMA calls, already on `simdgroup` matrices). Ruled out: the stage serialization is mostly the game's own barriers (about 70 a frame, 39 of them `ORDER_PRIMITIVES | INVALIDATE_TEXTURE`). The relaxed draw-pass barriers of `draw_barriers game` were then off whenever an image family heap existed (this game's dynamic-resolution depth buffer makes one). Keeping them on with the alias flush moved to a start barrier skipped 22% of the full barriers, but the real GPU span on this M4 Pro did not change (14.7 ms p50 either way, two runs each). That change is on main now, with fragment-only barriers no longer forcing the full one, for its gain on the M1 Max ([Draw passes that wait for each other again while images share memory](../../../docs/reference/frame-rate.md#draw-passes-that-wait-for-each-other-again-while-images-share-memory)). Also ruled out: mesh shaders writing only the vertices their primitives use (the highest index + 1, instead of all `max_v`), as an overlay of the 31 play mesh shaders against the same shaders recompiled: span 14.7 / 15.5 ms against 16.0 / 15.6, so the game's meshlets are full. A shader timeline needs the trace attached before the pipelines are made, and a recording from 3 s to the play window (9 GB, or 45 s with the shader profiler) never finished saving.
- Measured on the M4 Pro (20-core GPU, 2026-11-08, `kokiri-deck`, one run each): at full resolution (the main passes 1536x864 in pass dumps at 75, 100 and 125 s) 48.1 fps, frame p50 16.74 / p95 33.41 ms, GPU p50 15.0 / p95 16.9 ms: the GPU needs about one vsync a frame, so the frame step holds 2 vsyncs much of the time. With the game's own dynamic resolution and the host fixes above: 60 fps, GPU p50 12.6 ms, at a lower resolution. A second dynamic-resolution run wandered off the route into Saria's dialogue and is not counted.

- **M1 Max play observation, 2026-11-09.** On the M1 Max described under [Frame rate](#frame-rate), the player reported a softer picture with dynamic resolution enabled and the same exterior frame rate. [PR #1933](https://github.com/seedds/nxnative/pull/1933)
- **Base M4 MacBook Pro, 2026-11-10 and 2026-11-11.** Ocarina v131072 ran `kokiri-deck` docked in a window at graphics tier 1 on a 14-inch MacBook Pro with a 10-core GPU, 16 GB and macOS 27.2. Each setting had two runs from the same manual save outside Link's house after the Deku Tree. The first comparison used a warm pipeline archive with A presses at 35, 41 and 47 s. The follow-up moved them to 40, 48 and 56 s and ran with fewer apps open. [First results](https://github.com/seedds/nxnative/pull/2179#issuecomment-6768119596) · [Follow-up results](https://github.com/seedds/nxnative/pull/2179#issuecomment-6797847258)

  | Build and shader chain | Resolution | Frame p50 / p99 (ms) | GPU p50 / p95 (ms) |
  | --- | --- | --- | --- |
  | `01f33e31`, `e82ac5d18f5e` | Full | 41.4 / 61.8 | 25.4 / 37.2 |
  | `01f33e31`, `e82ac5d18f5e` | Dynamic | 33.3 / 33.6 | 18.3 / 20.5 |
  | `7ef83394`, `b8856126d238` | Full | 33.37 / 94.0 | 22.2 / 37.6 |
  | `7ef83394`, `b8856126d238` | Dynamic | 33.29 / 33.58 | 16.9 / 18.8 |

  Dynamic resolution gave a two-vsync cadence at about 30 fps in both comparisons. The first dynamic-resolution pair recorded zero dropped frames. On `7ef83394`, 11 of 12–13 probes to one vsync failed in each run.
## HDR (experimental)

Current: with `DM_HDR_PRESENT=1` on the Mac the game switches to HDR10. Told the display is HDR, it rebuilds its 2560x1440 swapchain from NVN 0x25 (RGBA8) to 0x3D (RGB10A2, PQ), which the host's HDR present takes ([HDR presented through an extended dynamic range layer](../../../docs/reference/rendering.md#hdr-output)); 6,600 frames without corruption in one run. Its HDR logic is Mario Kart World's at other offsets (static reading, `oot-hdr-check.md` beside Mario Kart World's dump): the framework's frame function (`main+0x346c680`) asks the display only while its HDR switch `[fw+0x234]` is on, and `main+0x5702c0` switches the window format and sends the layer metadata.

- **Content gamut 0, tone mapping 0** (Mario Kart World sends 1 and 2): metadata, not the signal's primaries. agl's PQ pass converts the game's BT.709 picture with the BT.709→BT.2020 matrix before encoding (`main+0x266078`; Mario Kart World's Display P3 content takes the P3→BT.2020 one), and gamut 0 says the content stays within BT.709. The host copies the PQ picture as it is. Colours checked against SDR: frames 2400, 3000 and 3600 in HDR and SDR, the PQ decoded as BT.2020, chromaticity error 0.014–0.015 and the same saturation (0.285 / 0.297 / 0.226 against 0.284 / 0.295 / 0.225). Tone mapping is the system's HDR→SDR mapping, which the host ignores. Open: a byte the game tests first (`X+0x594`) skips that pass for another one when set, which this run did not show (`oot-hdr-gamut.md` beside Mario Kart World's dump).
- **Output size:** its main does not import `vi::QueryDisplayBufferMaxResolution` (only the `sdk` module defines it; no run logs the host's answer), so the host's display-buffer answer does not reach it.
  - **The 2560x1440 window is a constant in nnMain** (static reading by another session, rechecked on v131072's main by disassembly, 2026-11-16).
    - At `main+0x1202ee0`: `mov x8,#0xa00; movk x8,#0x5a0,lsl#32; stur x8,[x21,#0x14]`, into the framework's CreateArg.
    - The framework keeps the pair and its graphics init (`main+0x346be50`) makes the display buffer of it. `main+0x527fc0` creates the swap chain ("WindowInitialize … 2560x1440").
    - All of that happens before any game file but HeapDef and the boot config is read. No display query, tier or mode is asked, and handheld uses the same constant.
  - **The scene's limit** already allows 4K docked: `main+0x112c5e0` takes {640x480, 720x480, 1280x720, 1600x900, 1920x1080, 2560x1440, 3840x2160}[6 − graphics tier] (`main+0x3f58540`), and the host answers tier 0. Within the window, the scene follows its `ResolutionParam` data (`ModelSceneExtensionParam` in `Pack/Bootup`) up to that limit. That this table's entry carries `ResolutionParam`'s base is inferred, not traced.
  - **Current: a window of the host's size** (patches.py `window_size`, `WINDOW_SIZE` capability). In play (ygy-75, 2026-11-16): "boot window 3840x2160", WindowInitialize 3840x2160, but WindowCrop and the scene passes stayed 2560x1440.
    - A function-matched stub on nnMain (fingerprint `f2c55589…`, an `others` entry of the frame-ratio rule) replaces the `mov`/`movk` with a load of state `+0x2c0`, a u64 width | height << 32. 0 keeps 2560x1440.
    - The loader writes that word from `DM_DISPLAY_BUFFER` (`2160`, `1440` or `1080`), in console mode only, and logs it once (`dm/host/window_size.h`; check: `t_window_size`).
    - The window textures grow with it (two 3840x2160 RGBA8 buffers, about 64 MB from the root heap). A 4K scene also needs HeapDef's `DynamicTextureAllocatorMem` grown, with `DM_HEAP_EXTRA` (see Memory).
  - **The 3D base and crop: a second stub, at the graphics init (a workaround at the consumer; not run yet).**
    - They come from a size pair at +8 of the graphics init's argument: `main+0x1087b70`, one caller (`bl` at `main+0x36aef98`, `x1` = sysobj+0x708).
    - The init passes arg+8 to `main+0x1087f40`, which copies it to gfx+0x10 (crop and base). It also passes it to the first level table's copy (`main+0x1087e70` → gfx+0xf4). Both read it as a u32 width then a u32 height.
    - The runtime update's min() with the window limit (`main+0x6502e0`) does not run at boot, so the window limit alone changes nothing there.
    - The stub, at the init's entry (fingerprint `f102ed9f…`, an `others` entry `gfx init` under the same `WINDOW_SIZE`), stores the host's word over arg+8 when it is set. It then runs the `pacibsp` it replaced: LR is signed with the same SP, so the `autibsp` at +0x2b0 checks the same signature.
    - **Open:** who writes the 2560x1440 at arg+8, about 0.108 s into the boot (not file data; no constant found for it statically). A fix at that writer would replace this stub. Another reader of arg+8 before the init would keep 2560x1440: a mismatch between WindowCrop and some target in the canary.
- **FP16:** if its per-mode table enables FP16 (`[fw+0xa6]`), the window would be 0x29 RGBA16F, which the host reads as linear scRGB. Not seen: the run used 0x3D.

## Temporal upscaling (experimental)

Current, experimental: `DM_UPSCALER=metalfx-temporal` (the launcher's Game's upscaler: MetalFX temporal) replaces the NDSR network (`fa3033d05c0a41d6`, the square-rooted shape) with MetalFX's temporal scaler. The mechanism, its switches and its tests are in [A game's own upscaler drawn by MetalFX's temporal scaler](../../../docs/reference/rendering.md#a-games-own-upscaler-drawn-by-metalfxs-temporal-scaler). Not run outside Dodongo's Cavern yet.

**What the profile gives it** (`game.tsv`; pass dumps of runs A, B, D and E read by another session, 2026-11-16):
- **`tfx_compose 861d8656dee0f5e8,99d1ecbf2947464b,774f2663242dbfcf`:** the HDR / bloom compose, the first draw of the pass that runs NDSR (SDR and HDR fragment shaders). Its depth target is the opaque scene depth (Depth32F, standard Z: GL mode, clear 1, LEQUAL); translucent passes test a copy without writing it. The compose writes a new RG11B10F target at exactly the render size every frame. The colour MetalFX takes is the network's own input, squared, as the spatial swap does. The network's first dispatch reads the compose's colour target in every pass dump (by other sessions, 2026-11-16: the SDR, the HDR and Zora's Domain's fog compose), and vertex shader 861d8656dee0f5e8 pairs with six fragment shaders over 51,016 recorded pipelines: 99d1 and 9e09 (SDR, SDR fog), 774f, fbc9ca367bc5f5ea and 8d03e34a9d43c9d1 (HDR play), and f721e173787534a8 (perhaps another full-screen pass). The dispatch MetalFX replaces is the network's last stage (aad7ea7e5c02f41d at 1.5×, 8df148d58b7cbe8e at 1.0×, fa3033d05c0a41d6 at other scales), which reads an RGB9E5 texture the earlier stages wrote by compute; the first stage, f8965bffbdf51d78, reads the compose's target at st5 tex reg3 in all eight dumps. So the host takes the draw that wrote the texture the network's first stage reads (the earliest dispatch since the last draw that reads a drawn texture; a335c1db reads another drawn RGBA8 texture later), and the key list is a hint. A first form matched the replaced dispatch's own input, which no draw writes, and ran every scene spatially in the final build's checks: with it alone Zora's Domain (fog compose 9e09b406de439a34) ran spatially on all of its 2,486 frames.
- **`tfx_view 0,0,13568,0x30,row,0x180`:** the scene passes' view buffer, vertex-stage uniform slot 0, 13,568 bytes, row-major GL. View at +0, view-projection at +0x30, projection at +0x70, inverse view at +0xb0, render size at +0x120. The previous frame's set starts at +0x150: a byte copy of last frame's buffer, as the host left it (with its jitter).
  - **Two buffers carry the main camera:** A at the render size, and B at 1920x1080 for two full-size passes and three half-size effect passes.
  - **Shadow (153x153) and capture cameras** have their own buffers with other projections.
  - **The allocator** gives the scene a new depth texture every frame in some runs, so the host finds the camera by the depth's size.
- **`tfx_jitter 0x70,0x0,48,0x120`:** the host jitters A and B. The 960-byte agl context (linear depth, SSAO, fog) stays unjittered: at most half a pixel off in those passes, consistent within a frame.
- **`tfx_cut 0xb0,100,25`:** a load keeps the loading screen's dummy camera (yaw 0, at 0, 1.5, 3) as the "previous" one of the first frame of play. So the game's own previous set shows no load (run E3); a jump of over 100 units does, and the loading screen's 1920x1080-only frames have no camera. So does a turn of over 25 degrees in a frame: an in-scene cut that mostly turns shows in nothing else, as the game copies its previous set. 100 rather than 50 because Epona's speed at full gallop is not measured; the stats line's restart count on Hyrule Field would show a false cut.
- **The compose's +0x3c is no fade:** the float at +0x3c of the compose's fragment uniform goes 1 → 0 over about 15 frames when Link aims the slingshot or a conversation starts, and the picture does not darken (run by another session, 2026-11-16: native and temporal shots through those frames at 0.96–1.08 of each other's brightness). A first `tfx_fade` key restarted the history on it, which took about 0.25 s of history and jitter at every aim and every conversation; it was removed. A real fade is caught by the reactive mask's whole-picture brightness term, which needs no key.
- **`tfx_glow 1,1`:** the compose's bloom, 240x135, the end of the bloom chain. The lava's bloom pulses over the whole cave: the glow term's first form (its change over the brightness, no high pass) marked 70–90 % of the picture there in a game run (mask mean 91.5 %, detail shimmer 0.99× native against 0.86× without it); it is high-passed now. With the high pass the cave still read 26–54 % (31–65 % with the jitter off), and its mean grew between stats lines. The mask had kept last frame's mask rather than last frame's terms, so every mark stayed for good, and that is fixed. The glow term is tunable (`DM_UPSCALER_TFX_GLOW`), with a per-term stat and `DM_UPSCALER_TFX_GLOWDUMP` to fit it in the cave. After that fix the cave's mask mean was 0.07–0.16 % for every glow variant (the glow term 0.08–0.09 % at the defaults), and the preset has the glow term on again at its defaults. Navi's halo and the fire and lava glow are bloom, added only in the compose. Navi's body and wings, the candle flames and the effect layer are drawn in the translucent passes, after the mask's snapshot. After the compose only the HUD draws (MergeShader, at the output's size); no lens-flare or glare program runs.
- **Colour:** tone-mapped in SDR, linear relative to paper white in HDR; exposure is fixed at 1.

**Measured** (Mac, Dodongo's Cavern from the player's save, still then turning; `tfx_quality.py` by another session against native 3840x2160; preset `oot 4k-tfx`: the 0.667 scale, 4K heaps and these switches):

| | GPU p50 | Detail shimmer | Structure sharpness |
|---|---|---|---|
| Native 3840x2160 | 14.15 ms | 1 | 1 |
| Spatial, 2880x1620 | 9.54 ms | 1.07× | 0.92–1.03 |
| Spatial, 2560x1440 | 9.55 ms | 0.98× | |
| Temporal, 2560x1440, defaults | 10.73 ms | 0.88× (texture 0.90×) | 0.41–0.45 |
| Temporal, 2560x1440, no sharpen | 10.67 ms | | 0.28–0.32 |
| Temporal, 2880x1620, jitter | 12.17 ms | 0.79× | 0.25–0.34 (before the sharpen and mip bias) |

- **Per frame at 0.667:** MetalFX ≈ 0.53 ms, the reactive mask 0.43 ms (about 0.15 ms since it is tiled), the sharpen 0.21, the motion 0.16, the colour copy 0.05.
- **Mip bias and phases:** the bias at 0 and 8 jitter phases were within noise.
- **What it looks like:** fine textures (the hat's weave) about the spatial scaler's look. Navi's wings ghosted a little before the glow term.
- **Shimmer, measured right:** the first comparison's 4.35× shimmer at 0.667 was the lava's lighting changing between the two shots, not instability. The detail shimmer above cancels the lighting (pixel − 7x7 mean).

**How to A/B:**
- Start from `DM_UPSCALER=metalfx` against `metalfx-temporal`, at the same overlay.
- Then turn off one part at a time: `DM_UPSCALER_TFX_SHARPEN=0`, `DM_UPSCALER_TFX_MIPBIAS=0`, `DM_UPSCALER_TFX_JITTER=0`, `DM_UPSCALER_TFX_REACTIVE=0`, `DM_UPSCALER_TFX_GLOW=0`.
- With `DM_NVN_GPUPROF=<f>-<f+1>` the temporal upscaler's pieces are named in the `[gpuprof]` lines.
- In the log, check the stats line every 1,800 evaluations: the spatial fallbacks, restarts and camera cuts should be 0 while playing, with two jittered view buffers a frame, and a reactive mask mean around 1 %.

**Open:**
- **Moving characters** have only the camera's motion (no previous skinning or world matrices in the model shaders), so MetalFX's history rejection takes them. A per-object motion pass would need the game's previous transforms.
- **The light a moving source casts on opaque surfaces** (Navi's light on walls and Link) could lag softly. Not seen yet; a term for it waits for a run that shows it.
- **Untested places:** Hyrule Field (distance, grass, the sky), other dungeons, and HDR output, apart from the compose's shader key.
- **Why one capture missed the bloom:** the first trial's capture took a texture without the bloom; the compose was later found to draw once a frame. The colour now comes from the network's input; the depth capture is checked by the serials the log gives.

## Memory

- Loading the same v131072 save into Kokiri Forest outside Link's house peaked at 9.777 GiB of macOS physical footprint on `f76fe0c1` and 9.793 GiB on `de348580` (+16 MiB, +0.16%). Both runs on the 48 GB M4 Pro MacBook Pro (macOS 27.2.1) used the warmed system Metal cache, the same route shader image with conservative uniform-buffer defaults, and frames 2000–3100. Pipeline archives, prewarm and shader prefetch were off. Other shader compiles were active on the Mac in both runs. A second fixed-build run peaked at 9.863 GiB. The matched difference is smaller than that run-to-run spread, so the change in peak footprint is inconclusive for this load. [PR #2714](https://github.com/seedds/nxnative/pull/2714)

  A rerun with no overlapping game or shader compiler detected used two warm-cache runs per revision in before–after–after–before order. Peaks were 9.799 and 9.781 GiB before, and 9.816 and 9.834 GiB after. The mean peak rose 36 MiB (+0.36%) on this route.

  A diagnostic build of `de348580` used one binary with a switch for the five pools and sampled macOS memory accounting during the same load. Across four warm-cache pairs, enabling the pools changed the peak by +15, −86, −54 and −113 MiB, for a mean of −59 MiB. Two runs with the pools off differed by 117 MiB at the peak, alongside a 117 MiB change in the graphics charge and a 2 MiB change in internal memory. Run-to-run variation in graphics memory is the most likely explanation for the earlier 36 MiB increase.

- **Resolved.** With a 4 GiB alias region the first Master Sword sequence stays solid white after Ganondorf walks into the light. On an M4 Pro (macOS 27.2.1, host `d2fd78b4`), the SDK's `VammManager::AllocateAddressRegion` hit its no-fit branch at `sdk+0x16bc9c` and returned `0x1803` for a 50.03 MiB request with 2 MiB alignment from `main+0x7ed630`. At 8 GiB the same save and inputs placed the request at alias +0x10aa00000 and reached the Chamber of Sages. The reporter also confirmed the transition in a roughly 27-minute iPhone 18 Pro session (iOS 27.2.1). Startup with the 16.5 GiB reservation on earlier iPhones and later stages of the game remain open. [Issue #3103](https://github.com/seedds/nxnative/issues/3103)
- Current: on the walk, run from an external drive with a 3.5 GB pipeline archive: resident 10.9-11.4 GB, wired about 9.4 GB, on a 16 GB Mac. `vmmap` and `footprint`: 6.4 GB of guest memory and 3.8 GB of Metal textures and targets, 1 GB of IOAccelerator memory. [Reading the archive into memory](../../../docs/reference/memory.md#a-pipeline-archive-on-an-external-drive-is-read-into-memory) used to add 3.5 GB (footprint 15.0, peak 16.7). `mem_map_limit on`: a map past the application pool fails as on Horizon, and the SDK's allocator then gives back the pages it keeps. Other apps' memory adds to the swap: other games running beside it can push the Mac over.
- This game took the Mac down before the fixes (kernel panic in `IOGPUGroupMemory` at 14.7 GB wired): [raw pool table](../../../docs/reference/memory.md#memory-pools-nothing-gave-an-address-to-stay-out-of-the-raw-pool-table), [textures made only when read](../../../docs/reference/memory.md#shaders-report-which-textures-they-read-through-a-pool), [out-of-memory exit](../../../docs/reference/memory.md#repeated-gpu-out-of-memory-failures-end-the-game).
- **Base M4 Mac mini, 16 GB.** The full-resolution run recorded a footprint of about 10.5 GB in Kokiri Forest and 12.3–13.5 GB in Hyrule Castle Town. Castle Town logged 7.1–8.3 GB of GPU allocations and 4.5 GB of system swap in use with other apps open. The separate 0.8-tier run with `DM_GUEST_FILE=1` reported a 7.5–9.4 GB footprint. [Full-resolution results](https://github.com/seedds/nxnative/pull/2783) · [Follow-up report](https://github.com/seedds/nxnative/pull/2783#issuecomment-6929249107)
- Why so much: the game's own memory is about the console's 9 GB application pool, and on the Mac its textures also exist as Metal textures, as Metal cannot sample the guest's block-linear storage.
- Resolved in part ([#1831](https://github.com/seedds/nxnative/issues/1831)): render targets that move in the game's 305 MB pool and change size with its dynamic resolution still get a new Metal texture each time. Their memory is now recycled ([Render targets that move with the dynamic resolution](../../../docs/reference/rendering.md#render-targets-that-move-with-the-dynamic-resolution-get-new-metal-memory-each-time)). Since 04419bc2 the resolution moves, and on a 16 GB MacBook Air M4 the game stuttered (p95 99 ms) with GPU allocation near 15 GB. On an M6, while the resolution moved in the village, the target site added 455-521 MB to the residency set per 300 frames without recycling and 27-37 MB with it once heaps were waiting, and frame p90 went from 33-50 ms to 17-18 ms. The live targets' steady total, about 2.1 GB in the village, cannot share the pool's memory as on the console: the game keeps live targets in the part of the full-size scene target its resolution leaves unused, which only NVN's layout allows (PR #1453). [A report of a GPU driver panic](https://github.com/seedds/nxnative/pull/1299) lines up with this churn. The reporter's Mac has not been tested.
- Current: the iPhone's first run (12 GB iPhone, guest files on, the phone's IPA at 34ada028) was ended for memory about 9.5 minutes in, at about 28 fps, at an area load: the log stops mid-frame with 5.96 GB of room reported at start, the jetsam limit's figure. On the Mac the same commit reached 6.36 GB of footprint stepping into the village, 4.4 GB of it Metal memory, 2.9 GB of that the 304 MB render-target pool's targets, nearly all of them unused for 20 s or more and drawn over by newer targets while their texture objects lived. They are now released ([Render targets drawn over stayed while their texture objects lived](../../../docs/reference/rendering.md#render-targets-drawn-over-stayed-while-their-texture-objects-lived)): on an M6, the village save and 2.5 minutes around Link's house, footprint 5.35–5.47 GB before, 3.70–3.80 GB after (one run each), 60 fps both, screenshots alike. Open: the iPhone run with it.
- Measured (2026-11-14, [PR #2681](https://github.com/seedds/nxnative/pull/2681)): held submissions ([PR #2645](https://github.com/seedds/nxnative/pull/2645), which commits submissions that end while the GPU is busy later, together) do not raise memory at an area load on the iPhone 17. Four runs of one build loaded the owner's Temple of Time autosave from the title, alternating `DM_NVN_SUB_MERGE=0` and the default: the set's peak after a commit was 3,431 and 3,345 MB without merging, 3,425 and 3,403 MB with; the most wired 5,163 and 4,939 MB without, 5,191 and 5,092 MB with; the deferred-release queue at most 335 and 356 without, 263 and 256 with; no pressure event, thermal state 0-2. A load as heavy as the castle grounds' (a 2-s frame) was not measured.

## Saves

In the reported 2.1-hour run from Hyrule Field to Ganon's Castle on host `92aa1222`, the game used six slots (`slot_00` through `slot_05`) alongside `option.sav` and `account.sav`. The Load screen listed all six and reloading worked. The host logged 184 save transactions, each swapping `save.work` atomically into `save`. The six slots at the end held three saves from Inside Ganon's Castle, two from Ganon's Castle and one from the Market.

A save's `caption.sav` contains a 543×306 JPEG thumbnail made from a texture copied to a buffer. In all six samples, bytes 0–1395 held the header and key table. The JPEG started at byte 1396 and ended with `FF D9`. The file also held `C_LOCATION` (`0xF74E0E8E`, a string such as `HyruleField`), `C_STAGE_PATH` (`0x0CCCC6CD`), `C_AUTOSAVE` (`0x25F03CAA`), and the year, month, day, hour and minute in the `C_TIME_*` fields (`0x9811A3F7`, `0xDFD840D3`, `0xBD46F485`, `0x23F3D75E`, `0x27853BF7`). The Load screen reads the place and time from this record.

All six thumbnails from `92aa1222` showed a picture (31.8–42.1 KB). An earlier manual save (Menu, System, Save) also showed a picture in slot 02, with mean RGB 138 / 123 / 86. Other autosaves made on older chains had black thumbnails. Autosave thumbnails on current `main` still need checking.

### Game data

The field names, file layout and memory offsets below were checked on v131072 (`main` build ID `e0f3ccfaf50065ae4ea01eb5aeb13b1a`) on a 16 GB M4 MacBook Pro with macOS 26.7. [PR #1961](https://github.com/seedds/nxnative/pull/1961)

- **Field names.** RomFS holds `GameData/GameDataList.Product.110.byml.zs`, a big-endian BYML v7 (`BY`) compressed with the zstd dictionary `zs.zsdic` from the SARC `Pack/ZsDic.pack.zs`. Entries store the MurmurHash3 hash of the full name with seed 0. Each struct lists member-name hashes alongside full-name hashes. Hashing strings from `main` and the decompressed `AI`, `Logic`, `Sequence`, `Event`, `UI`, `Game`, `GameParameter`, `Component` and `Pack/Actor` files identified 4,595 entries. Following the struct members brought the count to 7,136. Enum values also store the hash of their names, for example `Fairy`.
- **Player progress.** `PlayerStatus.Life` and `PlayerStatus.MaxLife` are in quarter hearts (80 is 20 hearts). `PlayerStatus.MP` and `PlayerStatus.MPMax` use 240 units per meter. Other fields include `PlayerStatus.CurrentRupee`, equipped gear (`EquipWeapon`, `EquipShield`, `EquipArmor`, `EquipBoot`), and `AssignableItem.BottleInfo.Bottle[A-E].IsValid` and `.BottleItem` for bottle ownership and contents. Item counts use `PouchData.<actor>.StockNum` with `IsGet.<actor>` for ownership. Songs use `IsGet.Item_Melody_<song>`, for example `IsGet.Item_Melody_SariaSong`. Dungeon fields use `DungeonInfo.<dungeon>.SmallKeyNum`, `.IsGetMap`, `.IsGetCompass` and `.IsGetBossKey`, for example under `ForestTemple`.
- **Capacities.** `GameParameter/ExpansionMaxNumActor/<bag>` in the bag's actor pack gives capacities of 20 / 30 / 40 for bombs and bombchus, 30 / 40 / 50 for arrows and Deku seeds, 20 / 30 / 40 for Deku nuts, and 10 / 20 / 30 for Deku sticks. The medium and large wallets hold 500 and 1,000 rupees.
- **Save image in memory.** After the header, `progress.sav` holds hash and u32 value pairs for booleans, integers, floats and enums, followed by strings and vectors. The in-memory address of a field was `heap + 0x5A4DA5D8 + <file offset>` in six save slots across two launches. Changes to item counts, ownership flags, rupees, ammo, dungeon items and bottle contents remained in memory through pausing and walking. Farore's Wind appeared in play after writing its count and ownership flag. Other menu screens remain unchecked.
- **Live health and magic.** The game read `Life` and `MP` from the save image on area load. In play, the reporter found four consecutive integers (`Life`, `MaxLife`, `MP`, `MPMax`) at `heap + 0x1585A3508` in the Great Fairy's Fountain and Zora's Domain, with HUD copies near `heap + 0x59F1B394` and `heap + 0x71FB05AC`. The live block's location in other areas and the HUD refresh path remain open.

## Driving it on the Mac

Run headless, `DM_CTL` at a control file. The work folder has `boot.sh <secs> <log>` (with a guard that kills the host past 12.5 GB wired or 16 GB of swap; do not run without it), `ctl.sh`, `seq.sh`, `snap.sh`, `keys.sh <logs>` (adds and builds the keys the logs ask for), `white.py` (share of near-white pixels in a shot) and `run/save_ref` (autosaves in Kokiri Forest).

From an empty save: at about 45 s `A` (title), `A` (New Game), then the movie. From `save_ref`: at about 58 s `A~0.2`, 5 s later `A~0.2` (Load), 30 s later three `A~0.1` 3 s apart, then 12 s to the bridge outside Link's house. There `LUp~3.5`, `A~0.2` (Climb Down) and `LDown~4` three or four times reach the village floor. From a saved game on 1.1.3: `A~0.2` at 25, 31, 36, 41 and 46 s loads it (the world is up at 52 s); `Minus~0.15` opens the map page and `Plus~0.15` the items page, each closed by `B~0.2`, and both pause the game. A packed app's launcher takes `DM_SCREEN_ASPECT`, as any switch, from its environment and never from a trailing argument ([Saved choices](../../../docs/frontends.md#saved-choices)).

## Reported iPhone 18 Pro install and gameplay

On iPhone 18 Pro (iOS 27.2.1), Sideloadly 0.72 under Rosetta returned `PackageExtractionFailed (Could not extract archive)` for both the 3.6 GB default IPA and the 6.2 GB `--shader-files` IPA. The latter passed `unzip -tq`. The reporter installed the same v131072 game with `--prepare-xcode` and **Run** in Xcode 27.2 (Release), using a free Apple ID without Increased Memory Limit. [Issue #2794](https://github.com/seedds/nxnative/issues/2794) · [Xcode install steps](../../../docs/development.md#build-and-run-on-a-device-with-xcode)

On host `bee218d97844`, chain `66eab9c9a6b4`, a save synced from the Mac reached Zora's Domain from Zora's River. The log reported 7.96–7.97 GB to the memory limit at startup and a peak footprint of 4.83 GB. The cold run logged first-use pipeline builds and dropped 8,094 of 21,859 frames. One window advanced 75.28 seconds of game time in 123.37 seconds (61% of real speed). The warm run dropped 171 of 20,945 frames and held 30 fps in 69 of 70 report windows. Both sessions ended when the reporter put the app in the background. A matched cold comparison with the [offline pipeline bundle](#offline-pipeline-bundle) on this phone remains open.

## Offline pipeline bundle

The IPA packaging connection uses the host's existing descriptor export and bundle reader for every NVN profile ([mechanism and cache/fallback rules](../../../docs/reference/rendering.md#an-iphone-builds-its-prewarm-lists-pipelines-again-after-an-ios-update), PR #2674). Its seed list includes the iPhone's rows through 2026-11-14 06:00: 10,415 added rows, including 4,447 render rows.

**Reported phone measurement, 2026-11-14:** Ocarina of Time (`0400486024DEC000` v131072), the seed list of 25,163 lines (7,138 `R` rows, 164 `M` rows), on an iPhone 17 (iOS 27.2.1, thermal state 2). Making the files on a 16 GB M4 MacBook Air (`applegpu_g16g`, macOS 27.2): the host stage 576 s with 4 workers (6,627 bases, 164 mesh pipelines, none failed), `metal-tt` 54 files, 1,009 MB, about 9.5 minutes for `applegpu_g18p`. A start with the device's archive off (`DM_PSO_ARCHIVE=off DM_PSO_USER=/dev/null`: the list alone, as a fresh install or an OS update leaves it) opened the files in 1.9 s and prepared in 4.2 s: bases 0 compiled, 6,627 from the archive; mesh pipelines 164 of 164 and compute pipelines 1,043 of 1,043 from the bundle; no base compiled in play. The same with index keys by file name (a phone build without the byte keys): 61 s, 1,355 bases compiled and 62 mesh pipelines built. A normal start with the device's archive, the phone's own list (17,577 lines) and the 121 refused files removed: 9.5 s, 77 bases compiled, the rows the phone recorded after the seed list's copy of its list was taken. Without the prewarm files: not measured on the phone.

**Reported archive rejection, 2026-11-16.** On an iPhone 16 Pro Max running Ocarina of Time v131072, Metal rejected the 4.7 GB `applegpu_g17p` archive bundled under `pso/` with `deployment target for architecture applegpu_g17p … is not compatible with current OS`. The archive contained 33,365 render bases plus compute pipelines. The host built 2,440 bases on the phone in 110 s and saved them in `Documents/pso_archive`. The reporter saw no compile freezes in later sessions with `DM_PSO_MTL4=1`. The exact compatibility mismatch remains unknown. [PR #2942](https://github.com/seedds/nxnative/pull/2942) · [Offline archive compatibility](../../../docs/reference/shaders.md#offline-pipeline-archive-made-for-another-major-version)

**Current Mac validation, 2026-11-17:** M4 Pro MacBook Pro, 48 GB, macOS 27.2.1, Xcode 27.2, chain `13b3bdb97e7e`, PR rebased onto main `c3efaa90` with the packaging fixes. The complete 42,848-shader Mac library was already built. This is a Mac archive/lookup test, not a matched phone performance comparison.

- The current parser accepts all 7,138 render and 164 mesh rows. The real host export captured 6,646 bases and all 164 mesh pipelines in 220.4 s with four workers, zero failures; `metal-tt` produced 21 `applegpu_g16s` prewarm files, 788 MiB, with zero omitted pipelines. Total R/M export: 381.6 s. A cached rerun took 0.3 s and preserved size, modification/change times and inode for all 43 published archives, indexes and stamp. The seed's 1,043 compute pipelines were built separately through the unchanged compute path (43 MiB, 192.6 s).
- From a copy of the child Hyrule Field save, with an empty device archive and the seed alone, all 21 prewarm files opened in 1.416 s. Preparation took 28.33 s: zero bases compiled, 6,646 taken from the archive, 479 reused; all 164 native mesh pipelines came from the archive. There were no shader keys missing from the map.
- Actual traversal, 280.5 s including startup, 30 fps cap, audio off: loaded at the Castle Town drawbridge facing Hyrule Field, walked back through the gate into Castle Town, then forward and sideways along its streets with a camera turn. Screenshots at 65, 95, 135, 160, 195 and 245 s confirm movement and the area transition. Graceful exit 0, no red lines, crash or GPU execution error. This was a walking test; the castle grounds, Kakariko and a day/night route were not reached.
- **Open coverage:** gameplay windows logged 41 further base compilations, 12,168.5 ms of summed compile wall time, including 28 bases / 9,118.9 ms around frame 4,200. The manifest's pipelines are supplied correctly, but its recorded coverage does not remove every compilation on this walk. These measurements have no matched run without the bundle, so they establish coverage and correctness rather than an fps or startup improvement.
- **Open phone validation:** matched cold starts with and without the files, using the same host, save, seed, device-archive state and thermal conditions; traversal on the rebased iPhone build. No phone was signed, installed or tested in this validation.

### Mesh compiler workaround validation

Current chain workaround, verified offline on 2026-11-17 against `23427a7b` (chain `5ea15f2c8240`), candidate chain `b4355a0b78e1`: [A noinline raw lookup crashes the M1 and M2 mesh compiler](../../../docs/reference/shaders.md#a-noinline-raw-lookup-crashes-the-m1-and-m2-mesh-compiler). The identified pipeline is task `a7f22b4a795ff4d1_b`, mesh `ac2f3feb11427426_b`, fragment `eddc12907cefc9af_b`. The reported old/new stage swaps isolated the mesh shader and its `dmsh_raw_find` attribute. Our rebuilt current-baseline pipeline reproduces SIGBUS in 1.19 s in the native backend for `applegpu_g14g`; the workaround changes no shader math.

Both full Mac libraries build all 42,848 shaders, with no newly failing shader, reflection change, variant change or pipeline-interface mismatch. All 146 changed MSL sources are mesh shaders and differ only by the raw-search attribute. The production host exported each of the manifest's 164 full `M` rows independently (156 distinct shader triples), including taskless meshes and the differing descriptors of shared triples. All 164 descriptors were compiled together for each target without omission or isolation fallback:

| Offline target | Platform and deployment target | Result |
| --- | --- | --- |
| `applegpu_g13s` | macOS 26.6 | 164/164 compiled |
| `applegpu_g13d` | macOS 26.6 | 164/164 compiled |
| `applegpu_g14g` | macOS 26.6 | 164/164 compiled |
| `applegpu_g18g` | macOS 27.0 | 164/164 compiled |

Toolchain: Apple Metal 32023.922 (`metalfe-32023.922.4`), AIR-TT 32023.922, macOS SDK 27.2 build 26B118, run on an M4 Pro with macOS 27.2.1 (26B131). The compiler rejected `g18g` with a macOS 26.6 deployment target before compiling any pipeline; the valid 27.0 target above is the completed check. Offline success is distinct from confirmation on the affected M1/M2 systems.

The additional `g13d` check follows a [matched M1 Ultra retest of the existing host recovery](https://github.com/seedds/nxnative/issues/2825#issuecomment-6950325021): the reporter held chain `5ea15f2c8240` and libraries constant, observed poisoned-archive startup crashes before `9bd8bb38`, and six successful starts after it while compiler interruptions continued. That validates recovery on the reported setup, not this new chain workaround. Our `g13d` current-baseline control also reproduces SIGBUS (1.27 s), while all 164 corrected descriptors compile.

A [newer-main M2 Pro retest](https://github.com/seedds/nxnative/issues/2825#issuecomment-6951426660) on `23427a7b`, still chain `5ea15f2c8240`, reports continued compiler interruptions and white Kokiri objects. Period rejection worked, but the prebuild tool still reached a nil-fragment assertion after compiler death; the first fresh-archive game launch survived. This is neither a host-only matched comparison nor a retest of the new chain. The prebuild assertion remains open independently of this workaround.

Full `regress.py check` on that M4 Pro: **CHANGED**, with no new shader failure, pipeline-interface mismatch or RED diagnostic. Each version prebuilt 33,365 pair bases with zero failures and all 164 native mesh prewarm rows; both reached the same Kokiri Forest dialogue with Saria and rendered the foliage. The visible 220 s runs used a frozen copy of the local save, the same six frame-based A presses and a 30 fps cap. Their timed screenshots differ by 6 dHash bits (RGB 6.12 at 180 s, 5.40 at 210 s); reviewed geometry matches, with animation differences.

Retained limitation: the baseline's first frame took 112.4 s (100.19 s preparing), versus 11.3 s (8.45 s preparing) for the candidate. The baseline reached frame 3,816 rather than the temporary route's 4,000-frame deadline; the candidate reached 6,849. These ordered cold-start results do not establish a startup improvement from the workaround. Comparing the existing logs over the same post-input frames 2,500–3,499, with no new library or pipeline builds in either window: 29.9 → 30.0 fps, frame p99 34.11 → 34.21 ms, GPU p50 15.23 → 15.89 ms. This is one comparison, not a repeatable GPU-cost benchmark. The frame-window analysis resolves the startup-window mismatch without another gameplay run.

Open: affected-device retests, iOS validation, and the original M5 Pro report on `b32d0bf3`, which predates `43e816d8` and remains unexplained. A compute shader compiling offline does not prove its reported failure was collateral. Host archive recovery and serialization remain unchanged; old poisoned files still need the recovery described in the reference.

**Follow-up mesh validation, 2026-11-20.** On an M2 Pro (`applegpu_g14s`, macOS 27.0.1, Xcode 27.2), PR #3069's author tested the inlining change on `e7dc2d9a`. The 164 mesh rows compiled in 64 s instead of 70 s, with zero failures in three candidate runs against 13 failed rows together on the baseline. Two prewarmed launches had no red lines, and foliage rendered correctly at the Hyrule Castle Town entrance.

On `82367f3f` (chain `e641898384f7`) and the original PR policy (chain `f7c2481da8ec` in the local build), on an M4 Pro with macOS 27.2.1 (26B131), Metal and AIR-TT 32023.922, macOS SDK 27.2 (26B118), the host exported all 164 manifest mesh descriptors individually. The offline batch results were:

| GPU target | macOS minimum | Baseline | Candidate |
| --- | --- | --- | --- |
| `g13s` | 26.6 | Batch failed | 163 passed, foliage row failed |
| `g13d` | 26.6 | Batch failed | 163 passed, foliage row failed |
| `g14g` | 26.6 | Batch failed | 163 passed, foliage row failed |
| `g14s` | 26.6 | Batch failed | 163 passed, foliage row failed |
| `g18g` | 27.0 | 164 passed | 164 passed |
| `g13s` / `g14g` / `g14s` | 27.0 | Batch failed | 164 passed each |
| `g13d` | 27.0 | Batch failed | Batch failed, all 164 passed in four smaller batches |

On all four 26.6 targets, the direct backend received SIGBUS on the isolated foliage row with either chain. Omitting that row from the baseline still failed each batch. The original PR rewrite and the revised generator emitted byte-identical source and libraries for the task, mesh and fragment of the failing row. At deployment minimum 27.0 the candidate's isolated foliage row compiled on all four targets. The `g13d` failure at 27.0 depended on batching. The measurements are offline, and 26.6 remains the Mac deployment minimum.

**GPU frame time with the original PR policy.** Ocarina of Time v131072 on the same M4 Pro, in the Great Deku Tree opening cutscene at a 30 fps cap with dynamic resolution off. Both runs used the baseline host and libraries, with the candidate replacing all 500 affected native mesh shader stages. Across 1,227 frames per run, with 38 mesh draws per frame and no new libraries or pipelines, median GPU time was 12.01 → 11.50 ms and p95 was 14.20 → 14.07 ms. A subset of 549 frames per run with matching draw, dispatch, render-target and submit counts gave 12.01 → 11.43 ms at the median and 14.19 → 14.31 ms at p95. This is one A/B pair in one scene. The reports from affected M1 and M2 GPUs concern a different foliage pipeline.

**Subgroup helper workaround.** Chain `e8af2e19b1cd` forces only final mesh helpers with `gl_Subgroup*` parameters out of line. A byte-identical rebuild of the original PR's foliage library reproduced SIGBUS at 26.6. Forcing the stage body out of line cleared that descriptor, but the 164-row batch failed on `g13s` and `g14s`. Forcing the subgroup helpers out of line, with the baseline's inlining policy elsewhere, cleared the whole batch. The production chain changed 44 of the game's 500 native task or mesh shaders. Their reflection matched the baseline apart from the chain stamp.

On the same toolchain, the production-built workaround passed 164/164 in one batch for each of `g13s`, `g13d`, `g14g` and `g14s` at minimum 26.6 and for `g18g` at minimum 27.0. The direct `g14s` backend exited with SIGBUS for the isolated baseline descriptor and compiled it with the replacement library. The affected M1 and M2 Macs still need runtime retests.

Both full Mac builds completed all 42,847 shaders. The shader comparison reported 44 changed MSL sources, zero newly failing shaders, zero reflection or variant changes, and no pipeline-interface mismatches across 34,649 checks. All 500 native task or mesh sources and libraries in the complete candidate matched the A/B inputs byte for byte. The candidate host was built without the separate nil-function guard.

From a fresh copy of the same manual save on the Kokiri Forest deck, the M4 Pro ran baseline, candidate, candidate, baseline after one warm-up per arm. Both used the same host, a 30 fps cap and fixed resolution. The candidate overlaid all 44 changed libraries. Seven changed mesh shaders were used in each run, with 39 mesh draws per frame at the median. In the 35 s windows, after excluding frames that loaded a library or built a pipeline, GPU p50/p95 were 12.51/13.36 ms baseline (2,093 frames) and 12.59/13.55 ms candidate (2,092 frames). The two candidate runs bracketed or overlapped the baseline on both percentiles. Both rendered the deck foliage and ran at about 30 fps, with zero red diagnostics.

**By-value subgroup inputs.** The chain now passes these inputs by value and keeps the helpers out of line ([Subgroup inputs passed by reference to out-of-line helpers read one lane's value](../../../docs/reference/shaders.md#subgroup-inputs-passed-by-reference-to-out-of-line-helpers-read-one-lanes-value)). The [PR #3169](https://github.com/seedds/nxnative/pull/3169) author reported 62 of 64 wrong lanes by reference and zero by value on an M4 Pro using the scan helpers from mesh `a76e46990e6799ba`. With all 44 modified libraries overlaid, the game reached frame 7,608 in the Ice Cavern with no hangs, page faults, revocations or out-of-range mesh groups. The exact GPU reproducer stays with the local game files. On the review M4 Pro (macOS 27.2.1, Metal 32023.922), both calling conventions passed the compute harness. Affected M1 and M2 runtime retests remain open in [#3152](https://github.com/seedds/nxnative/issues/3152).

The PR author compiled 160 mesh prewarm descriptors per target on `g13s`, `g13d`, `g14g` and `g14s` at macOS minimum 26.6 and on `g18g` at 27.0. The review also exported the exact `ac2f3feb11427426_b` pipeline from the 164-row manifest. With the task, fragment and descriptor fixed, both the main by-reference and candidate by-value mesh library compiled on `g13d`, `g14g` and `g14s` at 26.6 with AIR-TT 32023.922. Reconstructed controls with the subgroup helpers inlined, with and without the raw search out of line, failed in the backend on those same targets.

A matched Mac rebuild on the same toolchain compiled all 500 native mesh keys and the 1,000 companion keys selected by the builder on both chains (`26e1a5f38264` and `5468682c3cdf`). The only MSL differences were the expected changes to 44 mesh shaders. Reflection matched after excluding the chain stamp.

## HDR

Current: with `DM_HDR=2` (the launcher's HDR: Game's HDR) on an EDR screen the game renders HDR and the host shows it ([HDR output](../../../docs/reference/rendering.md#hdr-output), [vi HDR status](../../../docs/reference/services.md#vi-hdr-status)); `DM_HDR=1` (BT.2446) gives it the BT.2446 inverse tone map of its SDR picture instead.

- The game's path (v131072, static): `nn::vi::QueryDisplayHdrStatus` every frame from `main+0x346c6e4` while the framework byte `+0x234` is 1 (1 from boot). Extended max = min(reported peak, its preset cap 710); standard max = paper white x the preset scale at `+0x240`. Before each present it sets the standard and extended content luminance ranges, content gamut 0 and HDR-to-SDR tone mapping 0 (`main+0x570410`), no Bezier curve. With HDR on it recreates its window as `0x3D` (RGB10A2, 2560x1440), and back to `0x25` when vi reports SDR, both live. The final pass's fragment shader `a4200b53be47212c` (agl_common) converts BT.709 to BT.2020 times 203 (`c3[18..20]`) and writes PQ. It reads the upscaler's 2560x1440 R11G11B10F output, which in HDR mode already holds values above paper white (the game's tone map, below).
- Measured with vi reporting HDR at a fixed peak while the present stayed SDR (a test build; M5 Max): 15,600 queries by frame 15,598; standard range 0..203, extended 0..min(peak, 710), following a new peak on the same frame; UI white is PQ code 592 (about 199 nits); with a peak of 150, below paper white, the UI stays at 592 and only highlights compress. 60 fps, frame p50 16.66 ms in both modes.
- With an earlier HDR present (M5 Max, built-in XDR screen, potential headroom 16, a Dodongo's Cavern save, 2560x1440 window, one process through the three modes, 1,801 frames each):

  | Mode | fps | frame p99 | game GPU p50 | present GPU p50 |
  |---|---|---|---|---|
  | Off (`DM_HDR=0`) | 60.00 | 17.03 ms | 6.43 ms | 0.032 ms |
  | BT.2446 (`DM_HDR=1`, L_HDR held at 1000, the value for a headroom of 4.93) | 60.00 | 17.08 ms | 6.36 ms | 0.097-0.103 ms |
  | Game's HDR (`DM_HDR=2`, PQ window) | 59.97 | 17.11 ms | 6.43 ms | 0.040 ms |

  The live headroom went from 1.2 to about 15.4 within two seconds of the layer wanting EDR; vi's peak followed in 5 % steps, 235 to 3,120 nits, and the game kept its extended max at 710. A `DM_CTL` `shot` of the PQ window is converted to SDR and matches the SDR picture's colours. With `DM_HDR` off the HDR host's shots through the present pass equalled main's (`7493ce8c`) pixel for pixel at the same frames of the Load menu. The present GPU time of BT.2446 holds for a larger L_HDR too ([HDR output](../../../docs/reference/rendering.md#hdr-output), Cost).
- Colours: the PQ window holds BT.2020 values; decoded as BT.2020 the Load menu's static UI matches the SDR window's bytes within 0.3 codes (as BT.709, 4 to 11 codes off), and no pixel of a menu or a gameplay frame lies outside BT.709. Both HDR routes write linear BT.709 into `kCGColorSpaceExtendedLinearSRGB` so Game's HDR and BT.2446 match the `kCGColorSpaceSRGB` SDR layer ([HDR colours more saturated than Off](../../../docs/reference/rendering.md#hdr-colors-more-saturated-than-off-and-off-after-hdr)).
- The HDR grade is the game's own tone map (`AglShader.sharcb` in `ApplicationPackage`): one full-screen draw of the scene and its bloom into a 1920x1080 R11G11B10F target, before the NDSR upscaler.
  - SDR: fragment `99d1ecbf2947464b`, ACES fitted `x(2.51x+0.03)/(x(2.43x+0.59)+0.14)`, clamped to 0..1.
  - HDR: fragment `774f2663242dbfcf`, the same curve, then the luminance `l` (weights 0.2989, 0.5866, 0.1144) above `t` stretched toward `M`. With `k = 1 - t`, `x = (l - t) / k`, `a = (M - t) / k`: `l' = t + k·a·x / (1 + (a - 1)(1 - x)^p)`, a saturation blend by `s`, clamped to `M`.
  - `c3[4] = (M, t, p, s)`: `M` is the extended max / 203; `t` 0.65, `p` 0.75 and `s` 0.1 are the parameter defaults at `main+0x3f269e0`.
  - agl's display mapping (`hdr_color_mapping_compute_color_lut`, `_apply_color_lut`, `_compose` in agl_technique_pfx; program table entries at `main+0x4c04af8`, `+0x4c04b08`, `+0x4c04b18`) never runs, in either mode.
- The 710 cap is the game's preset (`main+0x6502e0`): the preset index `+0x547` is the byte at `+0x546` or `+0x548`, picked by bit 3 of the word at `+0xc`; the extended max `+0x544` = min(preset cap, preset scale x `fw+0x23e`), stored to `fw+0x238`. The game imports no HDR or TV query besides `QueryDisplayHdrStatus` and `QueryDisplayHdrPaperWhite`, and the host answers both.
- Highlights stay near paper white because ACES reaches 1.0 only at about 7.24 x paper white, so only very bright scene values approach `M`. A grey input with `M` = 710 / 203:

  | Scene value (x 203 nits) | SDR nits | HDR nits |
  |---|---|---|
  | 1.0 | 163 | 177 |
  | 2.0 | 186 | 258 |
  | 2.28 | 189 | 278 |
  | 4.0 | 198 | 395 |
  | 7.24 and above | 203 | 709 |

  In a cavern frame of this save the tone map's scene input (bloom not counted) peaks at 2.28 x paper white and its output at 270 nits (278 predicted).
- Measured (M5 Max, Game's HDR, the same view in Dodongo's Cavern 2F; nits from the PQ window with BT.2020 weights; Navi moves between the two frames, so the maxima compare loosely):

  | Extended max | `c3[4].x` | Tone map max | Window max | 99.9 % | 99 % | 95 % | 50 % | Above 203 nits |
  |---|---|---|---|---|---|---|---|---|
  | 710 | 3.4975 | 698 (Navi's core) | 535 | 158 | 55 | 24 | 3.0 | 0.001 % |
  | 400 (vi's peak fixed at 400 nits in a test build) | 1.9704 | 221 | 226 | 158 | 55 | 25 | 3.0 | 0.001 % |

- Measured from macOS HDR window captures (a window capture, not a panel measurement; M5 Max, built-in XDR screen, a host from before the per-frame vi answer and the dropped drawable), linear luminance relative to SDR white, in a canyon scene:

  | Mode | Peak | 99.9 % | 99 % | Capture headroom |
  |---|---|---|---|---|
  | Game's HDR | 1.85 | 1.13 | 1.06 | |
  | BT.2446 | 8.22 | | 5.56 | 8.22 |

- iPhone (iPhone 17 Pro Max, iPhone18,2, A19 Pro, iOS 27.2.1 24B156; an Xcode build of the final host, per-frame vi answer and dropped drawable included, with the bundled `applegpu_g18p` pipeline archive and Metal 4 pipelines), one run in each mode; by eye all three looked right (Off as before, BT.2446 brighter and never darker, Game's HDR close to Off with brighter highlights) at about the same frame rate. From the logs:
  - The screen's EDR headroom is 8.00 at most, 1.20 at the start. BT.2446 took L_HDR 235 nits at the start (headroom taken as 1.16), then 1,120 to 1,296 nits at a taken headroom of 5.52 to 6.39.
  - Game's HDR: the first window (format 70) takes the inverse tone map until the game, told HDR, recreates its swap chain as `0x3D`; that window (format 90) takes the PQ route. vi's peak follows the headroom: 331 to 1,576 nits outside Low Power Mode, 203 during it.
  - In the Game's HDR run, Low Power Mode on: the screen goes from 120 to 60 Hz, the headroom is taken as 1.00 and vi reports HDR with a peak of 203 nits; the picture looked like the SDR one. Off again, the headroom and the peak come back. The same run went to the background five times and came back four times (graphics suspended and resumed); its log ends in the background.
  - One `a drawable of format 80 after the layer changed to 115: not presented` line at the layer switch in each HDR run. The only `[RED]` lines are `slow residency commit`, in all three runs including Off. The Off run has no HDR line.
  - Not measured there: frame times, GPU time, power.
- Current: no host input is missing; Game's HDR shows the game's HDR as the game grades it.
- Open: brighter outdoor scenes, where more of the picture should pass paper white, are not measured; an iPad, a TV attached to the phone, and an external HDR screen on the Mac; measured frame time and GPU and panel power (`powermetrics` needs root).

## Open

- Root cause confirmed on M4 Pro (2026-11-08): [ignored event waits](../../../docs/reference/nvn-objects.md#gpu-event-waits-order-work-across-queues) let lighting consumers run before their producers. The game issues about 25 waits and 19 signals per frame. All 297 complete traced frames submit queue 5's ambient-cache consumer `9e6b00b050e30801` before queue 1's SH producer `21d9f83e6027c565`, despite the explicit dependency. Queue 1 also waits for the CPU frame-ready event after the CPU clears the lighting buffer. At frame 3872 the consumer ran at 0.686 ms, the clear at 0.966–0.968 ms, and the producer at 1.282 ms; its release followed at 4.467 ms. Exposure writer `1bba09ec4bc8ff67` has another event dependency. The native SDK's flush/invalidate functions are no-ops for these coherent pools.
- The pale outline around Link is produced before fog, bloom and upscaling, by task `efaa4fa6a80ba719`, mesh `066f5daf12e43c71`, fragment `5ad65c0eefd09c7f`. An offline replay matches both 768x432 RGBA16F targets byte for byte. Removing shared-buffer bytes 48–111 makes direct SH lighting agree with the cached ambient lookup (affected-pixel mean RGB error 0.100/0.136/0.218 falls to 0.0034/0.0020/0.0008): the cache lacked the SH contribution available to the later direct draw. Honoring the event dependency removes the outline, confirmed by the player and later captures.
- A repeating patchy pale layer remained after event ordering was fixed, including with optional attachment discard disabled. [Conditional rendering state lost across queue continuations](../../../docs/reference/rendering.md#conditional-rendering-survives-queue-continuations) caused repeated clears: disabled draws and pending timestamp counter values must survive physical Metal submission boundaries. Fixing both removes the layer in 2,000 asynchronous frames covering a stationary view, loading, camera rotation and movement to the village floor. The loading peak is the normal black-to-scene fade; the camera peak is a foreground branch crossing the view. These bounded samples do not establish every later area is unaffected. Synchronous screenshots wait for the GPU and can hide the original race, so validation uses asynchronous present copies. The rebased delivery subset passes the focused queue, descriptor, continuation, completion, residency and mesh-first-use checks. The current-main shader rebuild and five-game regression are still running at the visual-fix push.
- Diagnostic caveat: earlier shader probes used fragment buffer 30, which conflicts with alpha-test state, then buffer 28 with added atomics that can move depth testing late. Visual conclusions from those instrumented runs are inconclusive. The event trace, offline producer comparison and combined validation above use the original uninstrumented fragment libraries. The scene flash predates those probes.
- Regression reach is uncertain because every NVN submission now passes through logical queue scheduling. The five selected checks are Ocarina (the original dependency), Three Houses (multiple queues), Octopath Traveler 0 (command-buffer fences and Unreal RHI), Octopath Traveler II (an available boot route), and Okami HD (an older NVN path). The run is in progress; its unfinished rebuild is not a passing result. The focused tests pass with Metal validation: event/receipt 80, descriptor lifetime 38, continuation 38, native mesh first use 42 and storage-writer state 34 checks per encoding mode; capture 91, suspend 22, NVN 245, alias residency 28, completion ordering 36 in each of three configurations, and counter-overlap 42 per mode. The older CPU-post report/GPU-byte ordering limitation remains open as described in the rendering reference.

- Current on M4 Pro (20-core GPU, 2026-11-08, the `kokiri-deck` route in [`bench.tsv`](bench.tsv), the partial shader set): GPU p50 12.6 / p95 13.6 ms, 51.8 fps, frame p50 16.69 ms (60 fps most of the time; two runs). Before, the main pass sat at the game's floor, 683x384, and the frame step held 30 fps at 16.3 / 18.6 ms (a hold of one vsync needs a cost under 1.1 vsyncs, a probe back to it 0.85). The time was geometry: per frame about 9 ms in the vertex and mesh stages, 5 ms compute, 4 ms fragment (Metal System Trace); the foliage task/mesh pass 4.6 ms of vertex-stage time against 0.2 ms of fragment. Two causes, both general: the mesh shaders read their 128-bit raw loads a word at a time ([128-bit raw global loads read one word at a time](../../../docs/reference/shaders.md#128-bit-raw-global-loads-read-one-word-at-a-time), about 3.1 ms), and occlusion conditions were never read ([Occlusion conditions read once landed](../../../docs/reference/rendering.md#occlusion-conditions-read-once-landed), 0.6 ms). Ruled out by A/B: the mesh shaders' threadgroup memory (folding it 50-77% smaller did not help), its zero fill, the pool table reads, their primitive output (0.3 ms) and missing `c1_full.tsv` / `cb_extent.tsv`. Open: compute is still about 5 ms of the frame (the NDSR upscaler `d99fbeeb53d38847` writing 2048x1152, a fixed cost at any internal resolution, and a culling group), not looked into.

- Resolved: the build left 9 shaders out. Six foliage compute shaders used `ATOMG.CAS` ([Global memory: descriptors, ATOMG.CAS, INC / DEC](../../../docs/reference/shaders.md#global-memory-descriptors-atomgcas-inc--dec)); `1f78730053feb036` and `e172bd7ec218ab8e` nest 259 brackets ([Bracket nesting past the front end's 256](../../../docs/reference/shaders.md#bracket-nesting-past-the-front-ends-256)); `68bbe98b3bfd9876` (`Ampere instruction 481 at 0x0`) and five more map rows were no shaders at all ([A control section's words read as a BAHS entry](../../../docs/reference/shaders.md#a-control-sections-words-read-as-a-bahs-entry)), now gone from the map. None of the eight real ones was used on the walk to Kokiri Forest.
- Open: [the movie network](https://github.com/seedds/nxnative/issues/1375) took 35 ms a frame on an M1 Max, so movies and the title ran at about 28 fps there; on this M6 it takes 11.4 ms since [HMMA chains keep their matrices in the SIMD-group](../../../docs/reference/shaders.md#hmma-chains-keep-their-matrices-in-the-simd-group) (from 14.8), not measured on an M1 Max since.
- Current: against a frame of console video of Navi's close-up the picture matches: hair and sign within 1–2 % in red and green. The causes, each general: [float atomics](../../../docs/reference/shaders.md#float-atomics-in-storage-memory) (too bright, yellow skin, a pale veil: the exposure read back from buffers that stayed 0), the terrain's CPU-written maps (holes, wrong materials; the profile keys above), [the gather offsets](../../../docs/reference/shaders.md#texturegatheroffsets-and-a-loop-over-its-offsets) (the dotted rows in blurred areas, born in the NDSR upscaler, three pictures from one input), and [image atomics on RGBA8](../../../docs/reference/shaders.md#image-atomics-on-a-32-bit-colour-texture) (the anti-aliasing's blend weights).
- Current: the grass no longer flickers. Its blades shifted at 10 Hz because the wind's pressure solve read one neighbour at an undefined row ([dead-code removal](../../../docs/reference/shaders.md#dead-code-removal-dropped-a-coordinate-of-a-multi-output-instruction)), so the velocity field (512x512 RGBA16F, a two-buffer ring) held strong stripes up to ±11 with a 6-frame cycle. In the moss on the bridge, the mean difference between adjacent frames fell from 5.97 to 0.70 of 255, and it now grows smoothly with the lag.
- Open: [PR #2226](https://github.com/seedds/nxnative/pull/2226) reports intermittent holes in Hyrule Castle's courtyard bushes on an M1 Max. On `5a4e23a2`, chain `d254f45e8002`, M6 / macOS 27.2 (2026-11-14), a fixed Kokiri Forest view exercised the same five foliage cull kernels: in 33,841 nonzero indirect dispatches, with and without the proposed encoder boundary, the sampled native grid and, where read, the shader's driver counts matched the GPU's argument record. All five received an intra-encoder barrier without the split. This checks count reads, not every foliage-list entry; the probes change GPU work and cannot rule out a timing-sensitive race. With probes disabled, the medians across the alternating 300-frame phases were 13.14 ms GPU span without the boundary and 13.32 ms with it (one session). No courtyard save, courtyard capture or M1 Max run was available. Host ordering is unchanged; the failing read remains unidentified.
- Resolved in the log, to be eye-checked at the spots it showed: flat blue holes in the ground with grass and rocks floating over them (Kokiri Forest, the village floor, the Deku Tree) after an hour of play: [textures made for GPU use kept from their CPU rewrites](../../../docs/reference/nvn-objects.md#textures-made-for-gpu-use-kept-from-their-cpu-rewrites). The terrain tiles' height, blend and hole maps are rewritten from the CPU as tile slots are reused, and the dirty-page poll dropped every uncompressed one; with the fix, about 250 of them upload in the first 160 s of the Kokiri Forest autosave and a walk onto the village floor (M4 Pro), and the normal tiles the GPU draws stay, or become again, the GPU's.
- Open, small differences from that same console frame: Navi's core has a harder edge and a narrower glow here (the bloom texture peaks at 0.44; the ball's HDR is about 0.9 with a tiny spot at 45); shadows are less blue, and the far grass about 1.4 times brighter. One frame of compressed video is weak evidence for either. The falling leaves look dark near the camera, not compared.
- Resolved in the host (UI transition visual recheck and Switch-sampling check open): a red `texture type mismatch` on UI merge shader `9b310b3349825e9a` (and `c0aff0eee66cda0f` / `09ab31c69af710c9` reported in [PR #2311](https://github.com/seedds/nxnative/pull/2311)), where a 3D texture was left bound in slot 7 declared as a 2D array while the active branch did not sample it: [A 3D texture in a 2D array slot binds the zero 2D array](../../../docs/reference/rendering.md#a-3d-texture-in-a-2d-array-slot-binds-the-zero-2d-array). An older host with the fallback ran 2,295 frames without a mismatch report; the three UI transitions on current `main` and Switch behaviour if sampled remain open.
- `nn::codec AV1: busy (result 3603), a packet refused with 0 pictures waiting for a released buffer and 12 packets to decode` (4 lines a run, at the title movie's start, where the reader sends ahead of the decoder): the decoder's queue is full and the movie library retries, as it is written to ([a refusal is no fault](../../../docs/reference/movies.md#the-submission-ready-event-counted-as-packets)); movies play. It was a red line until then.
- The `pipeline archive` red line is [issue 342](https://github.com/seedds/nxnative/issues/342), a limit of this system build. `c1_full.tsv is stale` holds on partial libraries, which no full build has stamped.
- The "Navi" name label in the Great Deku Tree scene was missing on an earlier chain and has not been checked since. Not played yet: the Deku Tree dungeon, combat, later areas. Sound opens with no red line; movies and speech were not listened to. Physics issues reported in PR 1299 were not seen on this route (walking, the ladder, the camera).
- Resolved: dotted horizontal rows across the picture in play, in fog and light (GitHub issue 1537): the agl_ndsr_vr networks' HMMA calls outside a chain overwrote an accumulator a chain held ([An HMMA outside a chain overwrote the chain's accumulator](../../../docs/reference/shaders.md#an-hmma-outside-a-chain-overwrote-the-chains-accumulator)), since chain 23a1ea1db092; found by bisecting chains on the Kokiri Forest autosave (0f510fd5's chain clean, bd9f422d's not). Under the game's upscaler they had also grown into white blotches: [LDSM reads rows other lanes stored](../../../docs/reference/shaders.md#ldsm-reads-rows-other-lanes-stored).
- Open: GPU hangs in play ([#1326](https://github.com/seedds/nxnative/issues/1326), [#1605](https://github.com/seedds/nxnative/issues/1605)), repeatable in a Kokiri Forest conversation and the Impa escort on an M2 Pro and gone with the pipelines of task `a5288d0a6c4971fd` dropped ([#2011](https://github.com/seedds/nxnative/issues/2011)). They are not [threads returning before a barrier](../../../docs/reference/shaders.md#compute-threads-that-return-before-a-barrier): that task, the culling tasks `47f9b38490dcf9a2` and `99280b7b8aae78df` and mesh `3439aaa071d868ae` have no barrier in their bodies (none of the game's 520 task and mesh shaders has one). The lead in #2011 is pixel shader `bd09ab5fc4fd7680`'s light loop, which runs `min(count, 1000) + 1` times per pixel with per-tile counts the GPU reads.
- Historical initial bring-up: no iOS build or iPhone run had been done then. Later iPhone 17 results and remaining matched-device validation are recorded under [Offline pipeline bundle](#offline-pipeline-bundle).

### Native GPU hang regression reports (open)

- **M2 Air, Saria cutscene (2026-11-09).** On a 16 GB M2 MacBook Air (macOS 27.2, v131072, host `1794a35a`), all six runs from the autosave before Saria gives Link the ocarina hit a GPU hang and lost GPU access within 158–241 s. With `DM_NVN_ISOLATE_TASK=1` on the experimental branch from [PR #1842](https://github.com/seedds/nxnative/pull/1842), runs of about 8 min at render scale 1.0 and 12 min at 0.75 logged 100,001 and 480,001 isolated draws of task `a5288d0a6c4971fd` with no `ErrorHang`. A separate comparison at 0.75 averaged the 300-frame GPU medians over 3,600 cutscene frames: 47.7 ms with isolation off and 52.2 ms on. Two slow windows accounted for the gap, one during pipeline compilation. The other ten differed by about 0.01 ms each. Both runs stopped before the area change. The baseline also logged three first-use pipeline compiles of 7.0, 7.1 and 10.5 s. The isolation switch remains experimental and the cause of the hang is open. [Report #1994](https://github.com/seedds/nxnative/pull/1994) · [Hang thread #1326](https://github.com/seedds/nxnative/issues/1326)
- **M1 Pro, newer-build comparison:** [the comments on #2777](https://github.com/seedds/nxnative/issues/2777#issuecomment-6920018004) report no hangs in 614,400 frames on `f644af4` (chain `d254f45e8002`), against first hangs at frames 62,367 and 28,091 on `43e816d` (chain `bd23f9ff1f64`). A rebuilt older version also completed the same final boss fight cleanly. Both builds carried SDK compatibility guards; the newer build needed one more. Task `a5288d0a6c4971fd` ran on both sides, so its presence in failed command buffers does not identify the fault. The proposed mesh-spill revert has not been tested.
- **M2 Air, modified builds:** [#2909](https://github.com/seedds/nxnative/issues/2909) reports nine hangs in about 121,000 frames on `44d67fbe` plus seven PRs, against about 700,000 clean frames on `0def324d` plus carries and 154,000 on `b06f4e0e`. Its 108-commit range is not a clean-main bisect. The reported `DM_RT_PRESENT` and `DM_FRAME_WG` switches are absent from upstream `43e816d`; the exact walk loop and raw fault reports are not attached. Recovered hangs count as failures too, independently of exit status.
- **Conditional overlap:** if those M1 Pro and M2 regressions share an introduction, their intervals overlap in 52 commits, `0def324d..43e816d`. Mesh spilling (`d7877c50`), initial vertex pulling (`69e7b11b`) and the raw lookup change (`43e816d`) are inside it. MSL 3.2 (`6dad3406`), attributes 16–31 pulling (`c8c58e6c`) and arena rollover (`44d67fbe`) came after the M1 Pro's bad endpoint, so cannot introduce a shared regression. This does not exclude a separate M2 failure or an interaction with its extra changes. No responsible commit or runtime cause is established.
- **M1 Max, kept separate:** the original [#2777](https://github.com/seedds/nxnative/issues/2777) attachments identify chain `89f44f9b6bb0`, which predates those comparisons, but no host commit. The latest run first logs a hang at fence 815034, frame 24,313. Its ten GPU reports contain three firmware lockups, six BIF0 page faults and one MMU interrupt, all timestamped in one second; the lockups have lower command-buffer trace IDs. That does not prove the near-null reads caused the first hang, or link it to the newer regression. Both attached runs already stop through the [access-revocation handler](../../../docs/reference/rendering.md#a-gpu-whose-access-macos-revoked-stops-the-game). A similar firmware signature alone is insufficient to merge the diagnoses.
- **Local scope check (2026-11-17):** clean `43e816d818ba`, all 42,848 shaders rebuilt as chain `bd23f9ff1f64`, with its matching host and three rewritten modules, reached frame 46,663 on an M4 Pro (Mac16,7, 20 GPU cores, macOS 27.2.1, Xcode 27.2). The bounded 1,600 s run used a fresh copy of the local Kokiri save and an empty runtime archive, handheld mode, a 30 fps cap and guest files on. Frame-based A presses loaded gameplay, confirmed by a screenshot; the native task/mesh path and 4,096-slice mesh scratch pool were active. No GPU hang, page fault, compiler interruption or red line appeared. This standing view is not either reporter's route, and neither affected M1/M2 Mac was available: the result is inconclusive, not a good bisect endpoint.
- **Offline target comparison (2026-11-17):** the manifest contains the M1 Pro's reported triple, task `a5288d0a6c4971fd`, mesh `b903546b6b988e5f`, fragment `643b2701681955f6`. Its task and fragment MSL and metallibs are byte-identical between `f644af4` and `43e816d`; only the mesh output changes. The historical host exported that recorded prewarm descriptor (32-thread object and mesh groups, 256-byte payload, RG11B10Float), then `metal-tt` / AIR-TT 32023.922 compiled both versions for `applegpu_g13s` and `applegpu_g14g`, minimum macOS 26.6, with disk caching disabled. All four succeeded without diagnostics. Front-end executable SHA-256: `865e81066086c61e37bd18fe3f3510096859bc8fee60e1102e1d8983121a963a`; native backend SHA-256: `b97fbbb30abf2d70f9634b599da9e9708591d4555adddf46684064437287d441`. This mesh-only compilation A/B does not execute the shaders or establish their runtime correctness on M1/M2. No causal test yet supports a compiler workaround, a mesh-spill revert, or a link to the separate M1 Max failures.
- **Follow-up M1/M2 and M5/M6 reports on [#2909](https://github.com/seedds/nxnative/issues/2909) (2026-11-18 to 2026-11-26):** on an M2 Pro (macOS 26.6.2), rebuilding the failing `e2869c41` fork with `SPILL_MIN=10**9` still hung on the Hyrule Castle / Impa escort route (frames 2,266 and 2,274, signature 579, `fw_ta_state` busy), ruling out mesh spilling (`d7877c50`) there; clean `0def324d` (>6,600 frames), `a3663659` (~18,900 frames, same route) and `38507975` (110,232 frames, different route, 0 compiler errors) held with `DM_PSO_MTL4=0` and `DM_GUEST_FILE=0`. Clean `84e63860` hung in 3/3 runs on an M2 Max (macOS 27.2.1; firmware lockups, signatures 577 and 579), and clean `c8d312c00dbd` (chain `5468682c3cdf`, after `c4c1ffda` and `6dc27632` and before `685d2aecf` and `b89b2feed`) hung twice around Death Mountain on an M1 Pro (macOS 27.2.1; frames 37,917 and 2,961, 0 page faults, `a5288d0a6c4971fd_b` in failed CB #1). Three newer M5 Pro / M6 hangs reported in the same thread (`0293739d` Death Mountain Trail, `73150dd9` Jabu-Jabu's Belly with `DM_NVN_MESH_PREFETCH` active, and `be38b7dadd21` Spirit Temple where `DM_PSO_MTL4=0` avoided the hang) all fall in `685d2aecf..8ecae8c41~1` and belong to the separate [Metal 4 specialized mesh pipeline hang](../../../docs/reference/shaders.md#metal-4-specialized-mesh-pipeline-bases-hang-the-gpu) already fixed in `8ecae8c41`. For the open M1/M2 hang, `GetRawFindFunction` (`43e816d81`) is unrolled with no runtime loop (though `dmsh_raw_find` remains `noinline` in `vs`/`ts` after `c4c1ffda`), and affected-device retests on current `main` (including `b89b2feed` `KK9`/`KK3`) or a clean `0def324d..43e816d` bisect remain pending.
- **Post-`8ecae8c41` / `b89b2feed` M1/M2 follow-ups on [#2909](https://github.com/seedds/nxnative/issues/2909) (2026-11-26):** on an M2 MacBook Air (`Mac14,2`, 10-core GPU, 24 GB, macOS 26.6.2, Xcode 27.2 / Metal 32023.922), the Death Mountain Crater / Sheik Bolero of Fire route passed 2/2 on clean `48dca7a4a` (chain `79cbe4f14ef5`, 148 commits before `0def324d5`, native resolution, 0 `ErrorHang`) and hung in 7/7 sessions across clean `9e889a862` (3/3) and `b0c7928b8` (4/4, chain `2ff185fb26ea`, containing both `8ecae8c41` whole Metal 4 mesh pipelines and `b89b2feed` KK3/KK9 guards), including `DM_PSO_MTL4=0`; every `gpuEvent` logged `firmware-detected lockup`, signature 577, `guilty_dm=1`, `fw_ta_state` busy (`slot0=1, slot1=1`), `fw_3d_state` and `fw_cl_state` idle, with 0 zero GPU addresses and intermittent stretched vertices on skinned models before hangs. In the attached `b0c7928b8` pass-dump run (session 7, hang at frame 1,845), 0 pulling pipelines and 0 sparse-pool stand-ins ran, while vertex shaders `da10f4a200c24a06_b`, `b1f06157308e3b22_b`, `05f25687bc19a289_b` and task shader `47f9b38490dcf9a2_b` bound `gmem` (keeping `dmsh_raw_find` `noinline`). A second base M2 (`Mac14,7`, `applegpu_g14g`, macOS 27.2.1, clean `01ee10dbb`, chain `2ff185fb26ea`, also post-`8ecae8c41`/`b89b2feed`) reproduced the same crater signature-577 lockup ~48 s in, confirming it reproduces on both macOS 26.6.2 and 27.2.1. On the M2 Pro (`Mac14,9`, macOS 26.6.2, clean `38507975`, `DM_PSO_MTL4=0`, `DM_GUEST_FILE=0`), session 3 hit one recovered `ErrorHang` (signature 577, `guilty_dm=1`, `fw_ta_state slot1=1`) at frame 582,079 (~9.4 h). Separately, an M1 Max (64 GB, macOS 26.7.3, NX2Apple 1.5.1-rc3 `b680dbb9e`, chain `2ff185fb26ea`) confirmed the #3152 intro page fault is gone but hit `ErrorHang` / `PageFault` in play with a `BIF0 page fault`, signature 561 (`guilty_dm=1`, `fw_ta_state slot0=1`; clean `main` and `DM_PSO_MTL4=0` untested). Runtime `main` stays unchanged pending the offered narrow M2 Air bisect starting at `0def324d5` and `43e816d81` (then `25b9d2fe7`, `83a74d7dd` vs `063fd073c`, and `4e1d7394c` vs `44b8ab17b`).
- **Bisect to `43e816d81`, task/vertex A/B and offline AIR analysis on [#2909](https://github.com/seedds/nxnative/issues/2909) (2026-11-27 to 2026-11-30):** on the M2 MacBook Air (`Mac14,2`, macOS 26.6.2, same pre-Bolero Death Mountain Crater save and fresh pipeline archives), clean `0def324d5` (chain `66eab9c9a6b4`) passed 2/2 and clean `25b9d2fe7` (`43e816d81~1`, chain `c8534cfd0552`) passed 2/2, while clean `43e816d81` (`dmsh_raw_find` `noinline`, chain `bd23f9ff1f64`) hung at the same Bolero moment with `da10f4a200c24a06_b`, `b1f06157308e3b22_b` and `47f9b38490dcf9a2_b` in all 4 failed buffers (matching the M2 Air `DM_RES_CB=1` clean runs on `0def324d`, where a separate `?E` exit hang inside `IOGPUResourceGroupUpdateResources` is tracked apart). On clean `2caac44f4` (chain `7c0c514fde33`, post-`8d2f6b576`), an M2 Pro (`Mac14,9`, macOS 27.2.1) still lost GPU access ~39 s (`DM_PSO_MTL4=1`, frame 1,601) and ~35 s (`DM_PSO_MTL4=0`, frame 1,774) after loading a crater save with `da10f4a200c24a06_b`, `b1f06157308e3b22_b` and `47f9b38490dcf9a2_b` in all 4 failed buffers, versus 97 clean minutes (~348,000 frames) on a different save. On an M1 Pro (macOS 27.2.1, post-`43e816d81` NX2Apple builds), 11 recovered `ErrorHang`s with brief corrupted geometry included `da10f4a200c24a06_b` and `47f9b38490dcf9a2_b` in 11/11 failed buffers and `a5288d0a6c4971fd_b` in 9/11 (`a5288d0a6c4971fd_b` has 0 `dmsh_raw_find` calls). Keeping `dmsh_raw_find` inline in `('ms', 'ts')` passed Bolero on an M2 Max (macOS 27.0, with later recovered errors), but on the base M2 (`Mac14,7`, macOS 27.2.1, `7bc66e5a` + `('ms', 'ts')` inline) still hit fatal `signature 577` / `fw_ta_state` lockups (frame 1,881 in session 1; recovered frame 4,195 and fatal frame 139,893 in session 2) with the still-`noinline` vertex shaders `da10f4a200c24a06_b`, `b1f06157308e3b22_b` and `05f25687bc19a289_b` in every failed buffer. Separately, the M1 Max `signature 561` (`BIF0 page fault`) report did not reproduce on clean `main` `9657b82c`, and the base M4 Mac mini Kakariko graveyard report (`5dfc86ae80c5`, chain `d1d792adc17b`, plus its local all-stage-inline rebuild `1c1d95ab313d` on that same base, with `DM_PSO_MTL4=1` and native mesh shaders `842d6cfcc9e9df67_b` / `a80a03d4747a70c7_b`) falls in the pre-`8ecae8c41` `685d2aecf..8ecae8c41~1` window of the already-fixed [#3274](https://github.com/seedds/nxnative/issues/3274) Metal 4 specialized mesh pipeline hang, so both remain distinct from the M1/M2 `43e816d81` lockup. Offline on the M4 Pro (`Mac16,7`, Metal 32023.922 / `metalfe-32023.922.4`, HEAD chain `289e751de886`, targeting `applegpu_g13s`, `applegpu_g14g`, `applegpu_g16s` at `-macos-version-min 26.6` and `27.0`), `da10f4a200c24a06_b`, `b1f06157308e3b22_b` and `05f25687bc19a289_b` have 0 loops and 0 subgroup ops; `dmsh_raw_find` is their only `noinline` function, and keeping SPIRV-Cross's `thread const int&` parameters emits 426 stack `alloca i32`s across 213 call sites in `da10f4a200c24a06_b` (16 in `47f9b38490dcf9a2_b`) versus 0 `alloca`s when passed by value (`int, int`). All offline compiles succeeded; on `applegpu_g14g` (`26.6`), `da10f4a200c24a06` + `b46a0c4b417a2cc7` took 0.39 s / 328 KB (`noinline`), 0.37 s / 305 KB (`noinline` by-value) and 1.13 s / 560 KB (`inline`), while `47f9b38490dcf9a2` + `bc9d26e29a45e6b6` + `c56d958147f5abd3` took 1.47 s / 722 KB, 1.37 s / 719 KB and 1.44 s / 745 KB (only 11 `ts` vs 485 `vs`, 508 `ps` and 321 `cs` shaders in the game call `dmsh_raw_find`). Offline compiles do not execute on M1/M2; runtime `main` stays unchanged pending a matched same-save M1/M2 crater A/B comparing by-value `noinline`, `('ms', 'ts', 'vs')` inline, and (if needed) all-stage inline.
- **M2 Pro `raw_noinline` A/B on [#2909](https://github.com/seedds/nxnative/issues/2909) (2026-12-01):** on the same 16 GB M2 Pro (`Mac14,9`, macOS 27.2.1, `81fc90be309a` post-`c4c63f588`/`83493e948`/`8d2f6b576`, docked 60 fps, dynamic resolution on, MetalFX, `DM_HDR=2`, `DM_PSO_MTL4=1`, `DM_PRESENT_QUEUE=1`, fresh shaders and pipeline archives), all three `raw_noinline` variants still hit `ErrorHang` and `GPU access revoked` (exit 70) on the Death Mountain Crater save: Test 1 (by-value `noinline`, chain `facfea5afaf0`, bundled `applegpu_g14s.mtl4a` `4783.2 MB`, `-57.1 MB` vs `2caac44f4`'s `4840.3 MB`) hit 3 failed buffers from frame ~4,311 after warping to the crater (`gpuEvent` `firmware-detected lockup`, `signature 577`, `restart_reason 4`, `guilty_dm=1`, `fw_ta_state slot1=1`, `fw_3d_state slot2=1`); Test 2 (`('ms', 'ts', 'vs')` inline, chain `a2bc11af6521`, `5266.5 MB`) hit 12 failed buffers from frame ~1,675 (~30 s, footprint `7016 MiB`); Test 3 (all stages inline, chain `e83f6668d5cb`, `5516.5 MB`, prepare `25.6 → 46.4 s`) hit 4 failed buffers from frame ~973 (~20 s, footprint `7757 MiB`). Across all 23 failed buffers of the five M2 Pro crater runs (`2caac44f4` + Tests 1–3), 0 zero GPU addresses and 0 page faults appeared, and 38 shaders are common to every failed buffer (including vertex `da10f4a200c24a06`, `b1f06157308e3b22`, task `47f9b38490dcf9a2`, `a5288d0a6c4971fd`, and native mesh `bc9d26e29a45e6b6`, `5ed1828b780767fd`, `6033ffd78eac7406`, which still carry `mesh_subgroup_noinline`). Because every M2 Air bisect run was pre-`c4c63f588` and every M2 Pro run was post-`c4c63f588`, runtime `main` stays unchanged pending a `25b9d2fe7` (`43e816d81~1`) check on the M2 Pro crater save (plus a zero-rebuild `DM_PRESENT_QUEUE=0` / `DM_HDR=0` check on Test 3) and a `43e816d81` all-inline check on the M2 Air Bolero save.
- **Matched `25b9d2fe7` pass, M2 Air / M2 Max follow-ups, and 39-buffer offline AIR check on [#2909](https://github.com/seedds/nxnative/issues/2909) (2026-12-02):** on the M2 Pro (`Mac14,9`, macOS 27.2.1), clean `25b9d2fe7` (`43e816d81~1`, chain `c8534cfd0552`, fresh pipeline archive) passed the crater save 2/2 (5,826 frames / ~140 s and 22,893 frames / ~490 s, 0 hangs, exit 0, no stretched geometry), while the existing `81fc90be309a` Test 3 all-stage-inline app (chain `e83f6668d5cb`) with `DM_PRESENT_QUEUE=0` and `DM_HDR=0` still hit `ErrorHang` at frame ~870 (~35 s, 2 failed buffers, exit 70), ruling out both the present queue and HDR. On the M2 Air (`Mac14,2`, macOS 26.6.2, same pre-Bolero save and fresh archives), `edae8fafb` Tests 1 (by-value `noinline`, chain `64f9c1e70831`) and 2 (`('ms', 'ts', 'vs')` inline, chain `bf7f09d02f43`) both locked up as Sheik appears (exit 70), earlier in the cutscene than `43e816d81` did. On an M2 Max (`Mac14,5`, 30-core GPU, 32 GB, macOS 27.2.1, Xcode 27.2 / Metal 32023.922, `DM_NVN_ENC_THREAD=1`), clean `26e7a282e062` (chain `b91ab434df2e`) hit `ErrorHang` → exit 70 in 2/2 sessions (frame 679,391 / ~3 h 20 and frame 4,645 / ~100 s on the same save; all 5 `gpuEvent-dmhost` reports are `firmware-detected lockup`, `signature 577`, `restart_reason 4`, `guilty_dm=1`, `fw_ta_state` busy, 0 zero GPU addresses), whereas a 2026-11-22 `main` snapshot ran ~9 h (~1.43 M frames) without a hang on the same Mac and save; all four `26e7a282e062` failed command buffers are segment 0 with only 36 game shaders. Intersecting all 39 attached failed buffers across the M2 Max (4 × 36), M2 Pro (21), M2 Air `b0c7928b8` (3) and M1 Pro (11) logs narrows the shared set to 5 shaders across 2 pipelines: Foliage task/mesh/fragment (`47f9b38490dcf9a2`, `bc9d26e29a45e6b6`, `c56d958147f5abd3`) and skinned-model vertex/fragment (`da10f4a200c24a06`, `b46a0c4b417a2cc7`). Offline on `Mac18,5` (macOS `27.2.1` `26B131`, `Apple metal version 32023.922 / metalfe-32023.922.4`, `AIR-TT 32023.922`, `MTL_SHADER_CACHE_DISABLE=1`, HEAD chain `c41610ac1049`), compiling the core TA/mesh shaders to LLVM AIR with `raw_noinline` forced `always_inline` everywhere drops `47f9b38490dcf9a2` (`ts`) and `da10f4a200c24a06` (`vs`, `main0`/`main0_z`) to 0 `noinline` functions / 0 `alloca`s (`a5288d0a6c4971fd`, `5ed1828b780767fd` and `6033ffd78eac7406` also have 0 `noinline` functions), whereas `bc9d26e29a45e6b6` (`ms`, 39/39) still retains 3 `noinline` functions (`_146`, `_147`, `_160` from `mesh_subgroup_noinline`, added in `32fe34ef`/`6dc27632`), 138 stack `alloca`s and 29 out-of-line calls passing 20 `thread const int&` / `thread int&` stack pointers in nested calls. In offline `metal-tt`, `47f9b38490dcf9a2` + `bc9d26e29a45e6b6` + `c56d958147f5abd3` compiled with exit 0 on `applegpu_g14g` (`26.6`, `27.0`), `applegpu_g14s` (`27.0`) and `applegpu_g16s` (`27.0`) both with and without `mesh_subgroup_noinline` (`__mesh` `140,952 → 138,448` bytes on `g14g`/`g14s` at `27.0`; other foliage mesh shaders such as `ac2f3feb11427426` still require `mesh_subgroup_noinline` at `26.6`). Offline compiles do not execute on M1/M2; runtime `main` stays unchanged pending the M2 Air `43e816d81` all-inline check and an M2 Pro crater A/B disabling `mesh_subgroup_noinline` on `81fc90be` Test 3 (and, if that still hangs, bisecting `25b9d2fe7..81fc90be` with all-inline `raw_noinline` starting at `b0c7928b8`).
- **`43e816d81` all-inline causal pass and M1 Pro Death Mountain follow-ups on [#2909](https://github.com/seedds/nxnative/issues/2909) (2026-12-02 to 2026-12-03):** on the M2 Air (`Mac14,2`, macOS 26.6.2, same pre-Bolero save, fresh archive, `--no-prebake`), clean `43e816d81` with only `raw_noinline` changed to return `msl` unchanged (keeping SPIRV-Cross's `always_inline`, chain `bd23f9ff1f64` → `79c7172ef666`) passed 2/2 (~5,700 and ~8,400 frames, including the Fire Temple Darunia cutscene, 0 `ErrorHang`, exit 0, no stretched geometry), against clean `43e816d81` (`--no-prebake`) hanging at Bolero — proving that `dmsh_raw_find` `noinline` alone caused the `25b9d2fe7` → `43e816d81` flip (and ruling out `--no-prebake` and `GlobalToStorage.cs`), while confirming a post-`43e816d81` trigger keeps current `main` hanging even with `raw_noinline` disabled. Two M1 Pro (`MacBookPro18,3`, 16 GB, macOS 26.6.2) reports add corroborating Death Mountain data: an NX2Apple 1.5.3 fork build (`2b67b381940b` plus fork patches, chain `da51882ee408`, `DM_PSO_MTL4=0`, `DM_HDR=0`, `DM_NVN_TEX_MIP_SKIP=1`, handheld 30 fps) hit 3 fatal exit-70 hangs across both `metalfx`/fullscreen (frame 3,781 → 3,791) and `game`/windowed (frame 2,083 → 2,095), with all 6 `gpuEvent` reports showing `firmware-detected lockup`, `signature 577`, `restart_reason 4`, `guilty_dm=1`, `fw_ta_state` busy, 0 zero GPU addresses, 0 memory pressure (~10.4 GB), and all 5 intersection shaders (`47f9b38490dcf9a2`, `bc9d26e29a45e6b6`, `c56d958147f5abd3`, `da10f4a200c24a06`, `b46a0c4b417a2cc7`) in 4/4 failed buffers (extending the cross-machine match to 43/43 failed buffers across 5 M1/M2 Macs); and a clean `0fbc0cc9d` build (NX Play 2.7.0, fresh 42,847-shader rebuild and prebuild, default `DM_PSO_MTL4=1`) reproducibly hung entering Death Mountain Crater via Goron City → Darunia's room (~30 s, frame ~1,712, exit 70; two `gpuEvent` reports `firmware-detected lockup`, `signature 579`, `guilty_dm=3`, `fw_ta_state` busy `slot0=1, slot1=1`, after 8 `signature 577` / `guilty_dm=1` reports on `76da975ef`; first failed buffer's shader list was truncated). Runtime `main` stays unchanged pending the offered M2 Air `b0c7928b8` all-inline bisect midpoint and the M2 Pro `81fc90be` Check A (`mesh_subgroup_noinline` disabled).
- **M2 Pro Fire Temple corroboration ([#3747](https://github.com/seedds/nxnative/issues/3747), 2026-12-05):** on an M2 Pro (`Mac14,12`, `applegpu_g14s`, 32 GB, macOS `27.2.1` `26B131`, Xcode `27.2`, Metal `32023.922`, docked 60 fps, `DM_PSO_MTL4=1`, `DM_NVN_ENC_THREAD=1`, `DM_UPSCALER=metalfx` and also reported with `game`), genuine upstream `89db2fb596c0` (chain `10a16563458b`) hit a burst of `kIOGPUCommandBufferCallbackErrorHang` lockups in the Fire Temple (~frame 55,700–55,818) ending in `GPU access revoked` at fence `1,250,670` (frame ~55,826), with all five `gpuEvent-dmhost` reports matching [#2909](https://github.com/seedds/nxnative/issues/2909)'s TA firmware lockup (`restart_reason: 4`, `signature 579` / `guilty_dm=3` then four `signature 577` / `guilty_dm=1`, `fw_ta_state` busy, 3D/CL idle, 0 page faults, 0 memory pressure). The comparison log from `eed6ffc95a0f` (chain `343aa69bfb7a`, 636 commits after `43e816d81`, `DM_UPSCALER=game`, no encode thread) is not a clean endpoint: it hit two recovered `kIOGPUCommandBufferCallbackErrorHang` errors (frames 1,613 and 4,720; 0 zero GPU addresses), both containing all 5/5 [#2909](https://github.com/seedds/nxnative/issues/2909) intersection shaders (`47f9b38490dcf9a2`, `bc9d26e29a45e6b6`, `c56d958147f5abd3`, `da10f4a200c24a06`, `b46a0c4b417a2cc7`), extending the cross-machine match to 45/45 failed buffers across 6 M1/M2 Macs. On `89db2fb596c0`, merged Metal 4 commits packed both `ErrorHang` and trailing `InnocentVictim` discards into `NSMultipleUnderlyingErrorsKey`, which caused flat `InnocentVictim` substring checks to drop the failed-shader and submission-state logs ([Naming the shaders of a GPU fault](../../../docs/reference/rendering.md#naming-the-shaders-of-a-gpu-fault)); fixed in `nvn_mtl.m` (`gpu_err_only_victim`).
- **M1 Max follow-up on [#2777](https://github.com/seedds/nxnative/issues/2777#issuecomment-7176142027) (2026-11-25):** on a 64 GB M1 Max (`MacBookPro18,2`, `applegpu_g13s`, macOS 27.2.1, Xcode 27.2 / Metal 32023.922), three runs from the same post-intro save failed loading Kokiri Forest: `ErrorHang` at frame 10,034 (Metal 4), `ErrorPageFault` at frame 9,843 after an earlier `InnocentVictim` at fence 39478 (Metal 4), and `ErrorHang` then `ErrorPageFault` at frame 9,503 with `DM_PSO_MTL4=0` (`gpuEvent` `guilty_dm=1`/`2` MMU interrupts and `guilty_dm=1` BIF0 read fault at address 0). Although the follow-up comment attributed the app to `9ae4907a` (which was only `bug_report.py`'s collector checkout, chain `f91c9c0a78e3`), the attached logs identify a non-upstream/pre-`6dc27632` build: shader chain `e52917b72fcf` (never in upstream history), `nvn_mtl.m` `res_add` call-site lines (`2413`, `3648`/`3660`, `5231`, `5506`/`5514`) matching Nov 20–21 before `6dc27632` (`2456`, `5523`/`5531`), `b63368763` (`2788`, `6548`/`6556`) and `9ae4907a` (`2818`, `6670`/`6678`), non-upstream `DM_TEX_RELEASE=0`, `DM_NVN_TEX_MIP_SKIP=0` and `DM_NVN_DISPATCH_CLAMP`, and pre-`5fc927d5e` whole-vsync frame stepping. The post-intro Kokiri Forest failure with `DM_PSO_MTL4=0` and spilled foliage meshes (`eb021183bf9b0092_b`) matches the [#3152](https://github.com/seedds/nxnative/issues/3152) bug fixed in `6dc27632`. Offline on the M4 Pro review host (macOS 27.2.1, Xcode 27.2 / Metal 32023.922, `MTL_SHADER_CACHE_DISABLE=1`), rebuilding `ac2f3feb11427426` through current `main`'s post-`b89b2feed` chain (`3b559c4b8d80`) and compiling its recorded prewarm descriptor with `metal-tt` for `applegpu_g13s` and `applegpu_g14s` at macOS 26.6 (`dm_mwa3_fc=True`) and 27.0 (`dm_mwa3_fc=False`) succeeded with 0 diagnostics; offline compilation does not execute the shaders, and a clean current-`main` M1 Max retest remains open.
- **Post-`8ecae8c41` / `b89b2feed` M1 Max final-boss and fork follow-ups on [#2777](https://github.com/seedds/nxnative/issues/2777#issuecomment-7215642560) (2026-11-27 to 2026-12-03):** on a 32 GB M1 Max (`Mac13,1`, macOS 27.2, `DM_PSO_MTL4=1`, `DM_FPS_TARGET=60`, `DM_OPMODE=1`, `DM_UPSCALER=game`, `DM_PRESENT_UPSCALE=off`, windowed), genuine upstream `c264119cfdd5` (matching chain `3ed4ea8baaaa`, containing `6dc276325`, `8ecae8c41` and `b89b2feed`, and predating `ab44edaba`, `f7f128a42`, `6c402c401` and `04308104d`) hit seven recovered `kIOGPUCommandBufferCallbackErrorHang` errors during phase 1 of the final boss fight (frames 3,532, 4,193, 4,238, 4,265, 4,323, 4,350 and 4,525; first fence 56,355; session reached frame 114,165 without GPU-access revocation). All seven `gpuEvent-dmhost` reports show `MMU interrupt` (`restart_reason=10`), `signature 673`, `guilty_dm=1` with TA active and 3D/compute idle — matching the earlier M1 Max TA `signature 673` report and showing an M1 Max TA fault survives `6dc276325`, `8ecae8c41` and `b89b2feed`, while remaining distinct from [#2909](https://github.com/seedds/nxnative/issues/2909)'s `signature 577`/`579` `firmware-detected lockup` (`restart_reason=4`); no host log, failed-buffer shader list or raw `.ips` files were attached yet. Two other replies do not establish current-`main` status: a 32 GB M1 Max Mac Studio report ([`#issuecomment-7228743222`](https://github.com/seedds/nxnative/issues/2777#issuecomment-7228743222), macOS 27.2.1, Xcode 27.2) ran a non-upstream fork (`94d1895ccfdd+dirty`, non-upstream `DM_WIDE_VIEW`/`DM_NVN_TEX_MIP_SKIP`/`DM_SW2`, pre-`5fc927d5e` whole-vsync stepping) on old pre-`c4c1ffdab` chain `5ea15f2c8240` with four startup `XPC_ERROR_CONNECTION_INTERRUPTED` task/mesh prewarm failures (including `ac2f3feb11427426_b`) and 11 `signature 577` `firmware-detected lockup` reports (`restart_reason=4`, `guilty_dm=1`, `fw_ta_state` slot0/slot1 busy, 0 zero GPU addresses, frame 31,828 → exit 70); and a 32 GB M1 Pro report ([`#issuecomment-7207236606`](https://github.com/seedds/nxnative/issues/2777#issuecomment-7207236606), macOS 27.2.1) contrasted a mismatched third-party fork (`d2fd78b4` with `main0_u` errors) against a clean pre-`43e816d81` upstream `f644af4` pass through Hyrule Castle and the Impa escort without testing current `main`. Runtime `main` stays unchanged pending separate clean current-`main` (`97bdc2c1a` or newer, chain `76c93812c3a8`) `scripts/bug_report.py` bundles for the final-boss route and the original Kokiri post-intro save so first failing dispatches and GPU-event units can be compared alongside [#2909](https://github.com/seedds/nxnative/issues/2909).
- **M1 MacBook Air Bolero of Fire / Death Mountain Crater on `efdac60a0a3c` ([#3790](https://github.com/seedds/nxnative/issues/3790), 2026-12-06):** on an Apple M1 16 GB MacBook Air (`MacBookAir10,1`, `applegpu_g13g`, macOS `27.2` `26B123`, Xcode `27.2`, Metal `32023.922`, `DM_PSO_MTL4=1`, `DM_FPS_TARGET=30`, `DM_RENDER_SCALE=0.75`, `DM_OPMODE=0`, `DM_UPSCALER=metalfx`, `DM_SCREEN_ASPECT=1.43`, `DM_NVN_ENC_THREAD=0`, `DM_FPS_HOLD=off`), genuine upstream `efdac60a0a3c` (matching chain `dc8b73ebcd7b`, full 42,847-shader rebuild `dmsh_build.log` with 0 failures, bundled `applegpu_g13g.mtl4a` `4,414.9 MB`) hit one recovered `kIOGPUCommandBufferCallbackErrorHang` before warping (frame 1,234, fence `11532`) and then three rapid hangs ~2 s after teleporting via Bolero of Fire to Death Mountain Crater (frames 3,725 and 3,738, fences `61323`/`61648`, and fence `61723` segment 0) ending in `GPU access revoked` at frame 3,742 (`exit 70`), with the Crater warp autosave reproducing the same crash; the attached previous run on `2a0dddc7c853` (chain `cc1c1efb85f2`, pre-`efdac60a0`) also hit one recovered hang at frame 1,947 (fence `18523`, exited 0). All five failed command buffers have 0 zero GPU addresses, 0 hybrid/pulling pipelines, 0 sparse-pool stand-ins, 0 pre-revocation memory pressure, and all 5/5 [#2909](https://github.com/seedds/nxnative/issues/2909) intersection shaders (`47f9b38490dcf9a2_b`, `bc9d26e29a45e6b6_b`, `c56d958147f5abd3_b`, `da10f4a200c24a06_b`, `b46a0c4b417a2cc7_b`), extending that match to 50/50 failed buffers across 7 M1/M2 Macs and showing `efdac60a0`'s `raw_cache_by_value` ([#3524](https://github.com/seedds/nxnative/issues/3524)) does not resolve the Crater TA hang. All five `gpuEvent-dmhost` reports show `MMU interrupt` (`restart_reason=10`), `fw_ta_state` busy and 3D/compute idle (`signature 673` / `guilty_dm=1` on all four `efdac60a0a3c` hangs; `signature 675` / `guilty_dm=3` on `2a0dddc7c853`), matching [#2777](https://github.com/seedds/nxnative/issues/2777)'s M1 macOS 27.2 TA `MMU interrupt` on [#2909](https://github.com/seedds/nxnative/issues/2909)'s Crater route; the three attached `MTLCompilerService` crashes (`AGCLLVMUserMeshShaderSW::getBasePointer`) are five days older (`2026-12-01`) and unrelated. Runtime `main` stays unchanged pending a `DM_PSO_MTL4=0` check and (if still failing) a `25b9d2fe7` (`43e816d81~1`) check on the crashing Crater autosave.
- **`b0c7928b8` all-inline fail and `noinline_refs_by_value` A/B on [#2909](https://github.com/seedds/nxnative/issues/2909) (2026-12-05 to 2026-12-06):** on the M2 MacBook Air (`Mac14,2`, macOS 26.6.2, same pre-Bolero Death Mountain Crater save, fresh pipeline archive, `--no-prebake`), `b0c7928b8` with `raw_noinline` returning `msl` unchanged (`always_inline` kept, chain `1a0eeb9cd36f`) hung in session 1 at the start of Sheik's Bolero cutscene (4 `kIOGPUCommandBufferCallbackErrorHang`, exit 70, first failed submission at frame 1,164; 2 failed buffers out of 14,491, 0 zero GPU addresses, both containing `bc9d26e29a45e6b6`, `47f9b38490dcf9a2_b`, `da10f4a200c24a06_b`, `b1f06157308e3b22_b` and `05f25687bc19a289_b`), narrowing the post-`43e816d81` second trigger to `43e816d81..b0c7928b8` (632 commits, 2026-11-16 to 2026-11-26) and ruling out the Nov 28–29 raw-cache / coalescing / host changes (`c4c63f588`, `c0fdbda57`, `83493e948`, `8d2f6b576`). A follow-up diagnostic patch (`noinline_refs_by_value`, scoped via `DMSH_REFS_BY_VALUE=bc9d26e29a45e6b6`) that kept `bc9d26e29a45e6b6`'s three `mesh_subgroup_noinline` helpers (`_88`, `_79`, `_80`) out of line while passing their `thread const int&` inputs by value and buffering `thread int&` outputs in locals on entry/return (halving `alloca`s from 138 to 69; applying it to all 44 foliage meshes on an M2 Pro `applegpu_g14s` macOS 27.2.1 also re-triggered [#3524](https://github.com/seedds/nxnative/issues/3524)-style flat trees and cream flower tips) still hung on the M2 Air on `b0c7928b8` + `raw_noinline` no-op (chain `c5bcf7dd13ac`, `--no-prebake`, 12 `kIOGPUCommandBufferCallbackErrorHang`, exit 70 near the end of Bolero; recovered at frames 1,899, 1,927, 1,997, 2,865 and 3,328 before dying at frames 3,342–3,346; 6 failed buffers out of ~22,500, all 6 containing `bc9d26e29a45e6b6`, `47f9b38490dcf9a2_b`, `da10f4a200c24a06_b` and `b1f06157308e3b22_b`, 0/6 with `05f25687bc19a289_b`, 0 zero GPU addresses). Because `noinline_refs_by_value` left all three helpers `noinline` with `thread int&` output parameters, it does not rule out `mesh_subgroup_noinline`; runtime `main` stays unchanged pending an M2 Air `b0c7928b8` run with both `raw_noinline` and `mesh_subgroup_noinline` made no-ops (`--no-prebake`) and, if that still hangs, bisecting `43e816d81..b0c7928b8` with `raw_noinline` disabled starting at `6fc64d8a0` (`32fe34ef2~1`).
- **`mesh_subgroup_noinline` isolated as the Crater trigger and replaced by `const_subgroup_shuffle` on [#2909](https://github.com/seedds/nxnative/issues/2909) / [#3790](https://github.com/seedds/nxnative/issues/3790) (2026-12-07 to 2026-12-09):** matched M2 Pro (`Mac14,9`, macOS `27.2.1`, clean `efdac60a0`) and M1 MacBook Air (`MacBookAir10,1`, macOS `27.2`, clean `efdac60a0`) A/B runs showed `DM_PSO_MTL4=0` still hung on both GPUs (`MMU interrupt`, signature 673/675, `exit 70`), while making `mesh_subgroup_noinline` a no-op (inlining `bc9d26e29a45e6b6` alone or all 44 foliage meshes) cleared the Crater hang and black flicker on both M2 Pro (11,400 / 8,400 frames, 0 hangs, trees/grass correct; matched control hung at frame ~1,392) and M1 Air (`TEST B`, 2,426 frames, 0 hangs, `exit 0`). A candidate keeping only the pure-value leaf `SHFL` helper `noinline` (returning `vec<int, 2>`, 0 `thread&` parameters) still failed on both M1 and M2 Pro (28 Crater GPU hangs plus flickering grass and distant trees), while restricting `mesh_subgroup_noinline` to the 4 offline-crashing meshes passed on both M2 Pro (0 hangs across Crater and all warp songs, ~29,750 frames) and M1 Air (Crater, Hyrule Field, Sacred Forest). Offline comparison of all 44 meshes and controlled `metal-tt` A/B (`32023.922`, `applegpu_g14s`, macOS `26.6` and `27.0`) isolated the `#2825` `SIGBUS` (`llvm::MachineOperand::setReg`) in all 4 crashing meshes (`ac2f3feb11427426` at `26.6`; `3953b535c839bc86`, `a3c98f4d9ed1a8a4`, `f987b1d87956318b` at `26.6`/`27.0`/`27.2`) to 32 `spvSubgroupShuffle(2.8025969286496341418474591665798e-45, 0u..31u)` calls passing a small-immediate constant (`0`, `1`, `2`, `0.0f` fail; `0x12345678`, `1.0f`, `2.0f` and folded literals pass). Chain `9f5440deef3b` removes `mesh_subgroup_noinline` completely and adds general constant-shuffle folding (`dmsh_rewrite.const_subgroup_shuffle`, [Inlining mesh helpers with subgroup inputs can crash the Metal compiler](../../../docs/reference/shaders.md#inlining-mesh-helpers-with-subgroup-inputs-can-crash-the-metal-compiler)): 38 of 44 meshes (including `bc9d26e29a45e6b6` and `4c7d6be5a7717c8d`) are byte-identical to the verified all-inline build, the 6 meshes with constant shuffles drop 64 `air.simd_shuffle` ops (`ac2f3feb11427426` archive `-17.7 KB` on M1/M2 and `-17.6 KB` on M4 Pro; `3953b535c839bc86` `-17.8 KB`), and offline `metal-tt` passes all 46 `mesh_pairs.tsv` triples (44/44 meshes) across all 6 M1/M2 targets at macOS 26.6/27.0/27.2 (18/18 with production `MAC_METAL` flags), M3–M6 (`g15g`/`g15s`/`g16s`/`g17s`/`g18g`), `DMSH_MWA_FC=true`, iOS (`g15p`–`g18p` at 26.6), and the `#2825` repro (`d768f10fce673a03` + `ac2f3feb11427426` + `eddc12907cefc9af`, 27/27). Remaining open: M1/M2 runtime confirmation on chain `9f5440deef3b` for Hyrule Field distant trees (`ac2f3feb11427426`, `f85bb2e8d78b864c`) and a macOS 26.6.2 Crater/Bolero run (and separate check of whether `#2777`'s M1 Max final-boss fault is also resolved).

## Unused border corrections

Specialize unused sampler border corrections away ([mechanism](../../../docs/reference/rendering.md#unused-border-corrections-retain-sample-registers)). No sampler of this game needs a twin (no "border colour … Metal lacks" line, the mask 0 in every draw of a profiled frame), so every draw takes the specialization and the picture does not change. Measured on a MacBook Air M4, docked at render scale 0.75 (1920×1080), whole GPU, a window, in the fixed view of Hyrule Field with the most grass (`still.sh`), with the 264 render-stage shaders of that scene that sample through the corrections rebuilt in the new form beside the chain `971e0669b443` image and a host of that chain:

- In-process A/B (`DM_AB DM_NVN_BORDER_KEEP=ab`, the same process, scene and temperature): GPU per frame 25.20 ms specialized against 26.69 and 26.79 ms with the corrections, about 1.5 ms, in the render stages; with the kernels too, a mean of 24.73 ms over five phases against 26.54 ms over four, 1.8 ms.
- Separate runs, interleaved: 26.48 and 27.10 ms with the corrections, 26.00 and 25.46 ms specialized (thermal drift between runs is about 0.6 ms).
- The earlier test-only experiment, every twin sample removed from all 301 shaders including 37 kernels, gave 24.97 ms against a four-run mean of 26.36 ms.

The prewarm built the 551 specialized bases of that scene in 11 s at the start, on background threads, before the measured frames. The offline archive of a full conversion holds them (`pso_offline.py`): a test archive of 24 scene pairs, 20 of them with a specialized pixel function, served all 24 to the host's descriptors.

Its 37 kernels that correct samples, NDSR's network among them, gave about 0.25 ms more (GPU per frame 25.09 and 25.24 ms with their corrections, 24.97 and 24.86 ms without, interleaved runs; their compute encoders 0.3 ms faster in the profiled frames). Chain `da29694f3f98` contains the change for every stage; a full shader conversion with it is pending, and so is the target of at least 55 fps at these settings.

## Found on this game

- [Reusing matching shaders across chains](../../../docs/reference/packing.md#old-chains-compiles-stayed-in-the-one-compile-cache-file). On the same M5 update below, the Mac shader stage took 491 s with zero shader hits. Replaying that stage with the previous chain's cache and library, the current split package and table memos took 184 s with 42,847 of 42,847 hits. All 98,106 Metal libraries and 42,847 sources matched byte for byte. Of 183,803 files, only 33,202 JSON files differed in serialization, all with equal parsed values. The comparison ran after the timed stage.

- [Appending prewarm rows recompiles earlier pipeline batches](../../../docs/reference/shaders.md#appending-prewarm-rows-recompiles-earlier-pipeline-batches). From `3d60c90` to `fd1c065` all 54,395 old pipeline keys remained among 57,055, yet the first insertion at position 427 shifted every batch. On an M5, the original update took 2,624 s for prewarm including export, about 2,616 s from the start of batch processing to publication. Replaying the batch phase alone with the saved new export took 216 s, serially. The old cache was reconstructed from the earlier app’s 55 archives and indexes using the old exporter, matching shader library and original batch hash function. All 54,395 old keys matched their saved indexes in order. The old grouping matched 0 of 58 full input digests and the new grouping matched 54. The 395 keys from the partial batch and 2,660 new keys needed four compiles. All 57,055 keys matched the clean build, with no failed pipelines. This measures one update’s batch phase, not a full rebuild.

- [Storage takeovers pinned evicted render targets in `g_retire_wait`](../../../docs/reference/memory.md#storage-takeovers-pinned-evicted-render-targets-in-g_retire_wait): resolved in `nvn_owner.m` / `nvn_mtl.m` ([issue #3719](https://github.com/seedds/nxnative/issues/3719)); on Apple M5 Pro (48 GB, Kakariko Village / House of Skulltula save), baseline hit the 24 GB memory watchdog (`exit 86`) at frame 2,400 (`retire_wait 2,384`, `GPU 19,295 MB`, `0.72` whole pool rebuilds/frame) while the fix held `retire_wait 0`, `GPU 5.95–9.12 GB`, `0.00` whole pool rebuilds/frame, and ran past frame 8,100 cleanly.
- [A floating window on another Space is measured as covered](../../../docs/reference/frame-rate.md#a-floating-window-on-another-space-is-measured-as-covered): resolved in `front_mac.m`; `DM_WINDOW_TOP=1` runs on M2 Max (`slot_02`, 130 s, [PR #3624](https://github.com/seedds/nxnative/pull/3624)) dropped to 101–1,041 presents with 0 screenshots on another Space vs. 5,668–6,093 presents when joining every Space (`CanJoinAllSpaces | FullScreenAuxiliary`).
- [Trig pre-multiplies rounded differently in two shaders](../../../docs/reference/shaders.md#trig-pre-multiplies-rounded-differently-in-two-shaders): resolved; floor debris pebbles (Shadow Temple B4 and elsewhere) drew solid white and flickered with the camera (depth pre-pass mesh `e6df2f14035e7be7` vs `EQUAL` colour mesh `bc9d26e29a45e6b6`), and foliage flakes appeared on Kakariko Graveyard pillars and Gerudo Valley palms (vertex shader `63fb99177cdae909` on M4 Max / M6, [issue #3524](https://github.com/seedds/nxnative/issues/3524), [PR #3672](https://github.com/seedds/nxnative/pull/3672)).
- [Read marks changed the picture of probe frames](../../../docs/reference/shaders.md#read-marks-changed-the-picture-of-probe-frames): resolved; Lens of Truth surfaces in the Shadow Temple (B3's wooden block, lens-revealed walls) flickered with a grid of dots or diagonal dashes in each texture-read probe frame ([GitHub issue #2788](https://github.com/seedds/nxnative/issues/2788), [PR #3642](https://github.com/seedds/nxnative/pull/3642)).
- [Pre-step screen intervals and failed probes cascade the hold up](../../../docs/reference/frame-rate.md#pre-step-screen-intervals-and-failed-probes-cascade-the-hold-up): with `DM_PRESENT_SNAP=2` on M2 Max, pre-step screen intervals 8 presents back cascaded `2 → 4 → 6` within 3–6 presents on `main` ([PR #3550](https://github.com/seedds/nxnative/pull/3550)); fixed in `nvn_fstep.h` / `hle_nvn.c` with an unconditional hold-change epoch gate (`pn <= k_at`, covering the straddling `P − 1 → P` interval) and a failed-probe `pk` clamp. Open: 60 Hz / 120 fps `hold 1 → 2` cascade observation.
- [A stale or CPU-poisoned GPU ratio keeps the frame step at a longer hold](../../../docs/reference/frame-rate.md#a-stale-or-cpu-poisoned-gpu-ratio-keeps-the-frame-step-at-a-longer-hold): CPU-failed probes (`GPU 1.48` / `1.30` against hold `2` ticks on M5 Max clean `main` at 60 fps, [issue #3083](https://github.com/seedds/nxnative/issues/3083)) poisoned `nvn_fgpu.ratio_at`, and constant-occupancy (~78% busy) GPU DVFS trapped loads at hold 2 indefinitely; fixed in `nvn_fstep.h` (`g->post > kmin` isolation with `uhold` backoff, bounded 16–120 s ratio re-probes, and clearing contradicted ratios after 8 s at `kmin`). M5 Max gameplay retest open.

- [The prebuild's own flushes left files the next start compacts](../../../docs/reference/rendering.md#the-prebuilds-own-flushes-left-files-the-next-start-compacts): `pre_warm_lists` left dozens of partial run files (68 on `25c5566a`), making the next start compact thousands of bases before frame 0 (no frame in 400 s → prepare 2.76 s / first frame 7.6 s on M3 Max, [PR #3491](https://github.com/seedds/nxnative/pull/3491); also [the 2 s wait](../../../docs/reference/rendering.md#the-prebuild-dropped-a-finished-period-behind-one-slow-compile)).
- [A game that asks for an amiibo never finds one](../../../docs/reference/services.md#a-game-that-asks-for-an-amiibo-never-finds-one): virtual amiibo scanning from raw NTAG215 `.bin` dumps (`hle_sdk16.c`, Mac Amiibo menu, `DM_AMIIBO`, `DM_CTL`; [PR #2151](https://github.com/seedds/nxnative/pull/2151)).
- [Small renderer reads can repeatedly enter Mach](../../../docs/reference/memory.md#small-renderer-reads-can-repeatedly-enter-mach). The iPadOS 16.1 classic renderer reached Mach while reading material indices and texture-pool headers during submission replay.

- [The Switch 2's device values](../../../docs/reference/nvn-objects.md#the-switch-2s-device-values) and [Classic AudioOut reads a host queue entry as a guest buffer](../../../docs/reference/audio.md#classic-audioout-reads-a-host-queue-entry-as-a-guest-buffer) blocked the merged iPadOS 16.1 build from reaching the title menu. Both fixes passed the village walk on the M2 iPad.
- [A reused Mac app reports an earlier source commit](../../../docs/reference/packing.md#a-reused-mac-app-reports-an-earlier-source-commit): candidate packaging reused an earlier `DMCommit` after a documentation-only change; source identity now participates in the pack key, with synthetic cache-transition coverage.
- [A bug report for an NSP folder left out the Mac app packed there](../../../docs/reference/packing.md#a-bug-report-for-an-nsp-folder-left-out-the-mac-app-packed-there): resolved, `bug_report.py` on this game's NSP folder gave the commit and shader chain as unknown; it now takes them from the folder's one Mac app (`786715256f37`, `ded41f8d62ed`).
- [A copy's Finalize took the texture out of the CPU-write poll](../../../docs/reference/nvn-objects.md#a-copys-finalize-took-the-texture-out-of-the-cpu-write-poll): found by reading the code for [GitHub issue #2975](https://github.com/seedds/nxnative/issues/2975); not shown to be that issue's residency growth. Checked on an Apple M4 Pro (55 s Hyrule Field drawbridge + pause-menu A/B, ~2,880–3,000 frames at 60 fps, prebuilt `8870984a02ba` shaders): `g_nft` 249 (64.1 MB) and `nvn_ft_poll` 3.12 vs 3.32 µs/call (~0.04 ms/frame), with 0 copy-finalizes on that short route.
- [A scaler the ring gave up left the residency set at once](../../../docs/reference/rendering.md#a-scaler-the-ring-gave-up-left-the-residency-set-at-once): a possible cause of the GPU address faults with `DM_UPSCALER=metalfx` and dynamic resolution ([GitHub issue #1810](https://github.com/seedds/nxnative/issues/1810)), found by reading the code; not run on the game.
- [Center and back channels silent on an audio interface](../../../docs/reference/audio.md#center-and-back-channels-silent-on-an-audio-interface): ocarina notes were almost silent on a 22-output interface treated as 5.1 (issue #3263). The fix is in the host, not yet confirmed on that hardware.
- [The power line read the pool tables while they were rebuilt](../../../docs/reference/nvn-objects.md#the-power-line-read-the-pool-tables-while-they-were-rebuilt): a `SIGSEGV` in `mtl_pool_stats` every 10-15 minutes of play (GitHub issue #3300), from the reporter's backtrace. The fix is in the host, not yet run on the game.
- [An IPA without prewarm files since absent attributes read offset 16](../../../docs/reference/rendering.md#an-ipa-without-prewarm-files-since-absent-attributes-read-offset-16). Resolved: on host `62f65f7` an iPhone 17 Pro build got no prewarm files and its first start compiled 5,832 bases in a 446 s prepare step; with slot 30 at a stride of 32, `metal-tt` built all 13 files for `applegpu_g18p`.
- [Valve's Steam Controller is a keyboard and a mouse](../../../docs/reference/services.md#valves-steam-controller-is-a-keyboard-and-a-mouse): the host reads it on its own now (a wired controller on an M1 Pro, macOS 27.2.1). Started from Steam with Steam Input, the game read Steam's `GamePad-1` and its first press joined player 1 (2026-11-24). Started on its own with Steam quit, the host read the controller (`read from its own reports, in gamepad mode`) and its first press joined player 1; the left pad's clicks were the d-pad (`DM_HID_LOG=1`: up, down, left and right), up and down moved the title menu's cursor. Over Bluetooth LE the controller needs Input Monitoring for the game; with it allowed, it was read over Bluetooth and worked (2026-11-24).
- [One pad that needs Input Monitoring left every raw HID pad unread](../../../docs/reference/services.md#one-pad-that-needs-input-monitoring-left-every-raw-hid-pad-unread): a keyboard-class HID device refused by macOS (`0xe00002e2`) caused global `IOHIDManagerOpen` to take every raw HID pad offline ([PR #3386](https://github.com/seedds/nxnative/pull/3386)); each pad is now opened and scheduled independently.
- [A scene that fits 30 fps but not 60 kept at 20 fps](../../../docs/reference/frame-rate.md#a-scene-that-fits-30-fps-but-not-60-kept-at-20-fps): on an M1 Pro (docked, full resolution, Dynamic resolution off), a place that held 30 fps went to 20 for minutes after three late frames, at a controller's join, after a trial from a lighter moment and as a new area streamed in (2026-11-24). The frame step now probes hold 2 from hold 3 when the scene's GPU time at hold 1's clock fits it, and its GPU reference learns only the frames hold 1 holds. Resolved (2026-11-25, two hours at a 60 fps cap, the controller over Bluetooth): 30 fps came back after each step to 20 in that place, and the player reported it working; 51% of frames at 30 fps, 32% at 20 in heavier places (GPU p50 34.4 ms there, 29.7 ms at 30), 17% at 60.
- [Face buttons by position, not by an Xbox pad's letters](../../../docs/reference/services.md#face-buttons-by-position-not-by-an-xbox-pads-letters): with the Steam Controller X swung the sword and Y jumped; Buttons by letter (`DM_PAD_LETTERS=1`) maps them by letter (2026-11-24).
- [Autoreleased temporaries collect during background pipeline builds](../../../docs/reference/memory.md#autoreleased-temporaries-collect-during-background-pipeline-builds). The audit finding is resolved in the host.
- [The display link started before fullscreen's mode switch](../../../docs/reference/frame-rate.md#the-display-link-started-before-fullscreens-mode-switch): startup silences and rescues on a variable-refresh screen, and repeated fullscreen mode switches / stale variable-refresh flags ([Fullscreen switches the screen to a rate the frame rate divides](../../../docs/reference/frame-rate.md#fullscreen-switches-the-screen-to-a-rate-the-frame-rate-divides)).
- [Code patches of mods rewritten with the module](../../../docs/reference/rewriter.md#code-patches-of-mods-rewritten-with-the-module) and [SD card mounts (`MountSdCard`)](../../../docs/reference/services.md#sd-card-mounts-mountsdcard): Fast Travel 1.4.0's `blendMask` (`main+0x1dced28`) keeps glyph height in `w18` (truncated glyphs until rewritten offline) and mounts the SD card (PR #3158, issue #2294; on-device iOS validation and non-imported SDK call redirection remain open).
- [Upload retirement can block Metal 4 feedback](../../../docs/reference/memory.md#upload-retirement-can-block-metal-4-feedback). NX18 reported a freeze on an iPhone 18 Pro Max after loading a save. A synthetic lock stall reproduced the feedback blockage. The cause of the device freeze remains open.
- [Going to the background while graphics do not drain](../../../docs/reference/nvn-objects.md#going-to-the-background-while-graphics-do-not-drain): NX18's iPhone 18 Pro Max run froze before the background transition. The host now bounds the transition's graphics wait and starts persistence independently. The cause of the initial freeze and the revised iOS behavior are open.

- [An app packed without control data says version 1.0](../../../docs/reference/packing.md#an-app-packed-without-control-data-says-version-10). The local NUP has no NACP or display label. The registered v131072 build row supplies 1.1.1 to the packer and the host. On an Apple M6 with macOS 27.2.1, the rebuilt host reached the title menu and the game called `GetDisplayVersion` during boot.
- [Inlining mesh helpers with subgroup inputs can crash the Metal compiler](../../../docs/reference/shaders.md#inlining-mesh-helpers-with-subgroup-inputs-can-crash-the-metal-compiler). Superseded `mesh_subgroup_noinline` (which triggered the M1/M2 Crater GPU hangs in [#2909](https://github.com/seedds/nxnative/issues/2909) / [#3790](https://github.com/seedds/nxnative/issues/3790)) with `const_subgroup_shuffle` folding small-immediate `spvSubgroupShuffle*` constants; clears all 46 offline foliage mesh triples across M1–M6 and iOS while keeping all subgroup helpers inline.
- [Missing required functions at the render pipeline API](../../../docs/reference/rendering.md#missing-required-functions-at-the-render-pipeline-api). The device API now returns an error for missing functions. The abort inside a bundled archive lookup remains open.
- [Draw passes without fragment order read unfinished attachments, and the damage persists](../../../docs/reference/rendering.md#draw-passes-without-fragment-order-read-unfinished-attachments-and-the-damage-persists). A diagnostic build showed a growing patch in Castle Town and Zora's Domain. The corruption carried into the baseline phases of an in-run A/B.
- [HDR output](../../../docs/reference/rendering.md#hdr-output) and [vi HDR status](../../../docs/reference/services.md#vi-hdr-status): the first game that renders HDR when vi reports it; its PQ window, paper white and per-frame peak query set the present's routes and the EDR anchor at 203 nits ([HDR](#hdr)).

- [Masked color targets store back during depth-only draws](../../../docs/reference/rendering.md#masked-color-targets-store-back-during-depth-only-draws). The depth prepass loaded a 1440×810 RG11B10F color target in eight passes per frame with all channels masked off. The author reported 35.5 MB/frame less attachment-store volume in the first A/B and 29.5 MB/frame less in the follow-up on an M2 MacBook Air. GPU and frame-time results were inconclusive. [PR #2771](https://github.com/seedds/nxnative/pull/2771)

  On an Apple M6 with macOS 27.2, the extracted fix saved 55.4 MiB of attachment stores at frame 3600 against `a3e5ec1e`, standing on the Kokiri Forest deck in docked mode. Seven 1920×1080 passes each dropped an 8,100 KiB color store. Both captures had 128 render passes and the same total attachment load bytes. Screenshots at frames 3000 and 3600 showed the same scene with moving leaves and fairies in different positions.

- Device loads from read-only storage buffers cost GPU time in several of its hottest fragment shaders. The PR's three benchmark shaders still promote their buffers and compile after the rebase. The in-game measurement comes from the author's earlier cut9p test build. [Device loads from read-only storage buffers](../../../docs/reference/shaders.md#device-loads-from-read-only-storage-buffers)

- [Raw global memory through a pointer read when the draw is bound](../../../docs/reference/shaders.md#raw-global-memory-through-a-pointer-read-when-the-draw-is-bound): the reported isolated culling-loop hang from an omitted pointer target; discovery now populates the existing raw table. On an Apple M6 (macOS 27.2, 2026-11-17), `f75708d176bb6591`, `47f9b38490dcf9a2` and `99280b7b8aae78df` compile with source `[0, 0]` (task storage slot 0, byte 0); their MSL is byte-identical to main `2925d7af`. These are partial three-shader builds, not stamped full libraries or a gameplay retest. The separate whole-mesh GPU hang is not established as fixed by this change.

  After rebasing on main `7124b0ad` (2026-11-18), all three compile on chain `a9bfaeb9fa8c` with the same pointer metadata; their translator SPIR-V is byte-identical to that main revision's translator. This preserves main's newer translator and mesh-compilation fixes; the full two-game regression results remain those recorded for chain `039676b4017a` in the Sports Resort and Resident Evil 4 notes.

- [Live BUFFER ordering and mapping](../../../docs/reference/rendering.md#sampled-buffer-reads-follow-source-writes-and-mappings): synthetic source-review proof for issue #2247. No Ocarina floor/glow artifact or performance improvement is attributed to this change.

- [Private buffer texture fallback API guards](../../../docs/reference/rendering.md#private-buffer-texture-fallbacks-must-not-query-cpu-contents): synthetic source-review tests reproduce a validation abort when the existing unsupported-storage fallback queries private buffer contents. The guard preserves that fallback; GPU snapshot ordering and Ocarina artifact reachability remain open.

- [A patched pool table copied whole](../../../docs/reference/nvn-objects.md#a-patched-pool-table-copied-whole): resolved on the Mac (2026-11-17). Walking through Kokiri Forest the game patches 16-24 of its 33,025-entry pool tables a frame; a patch now writes the logged entries into a finished spare of its table, 0.015-0.025 ms a frame on an Apple M6 against 0.13-0.18 ms for whole copies. Open: an iPhone run, where the copies cost more.
- [DualShock 4 over Bluetooth advertises motion but sends zeroes](../../../docs/reference/services.md#dualshock-4-over-bluetooth-advertises-motion-but-sends-zeroes): fixed on the Mac for every game; slingshot aiming follows a DualShock 4 v1 over Bluetooth (M2 Pro, macOS 27.2, [PR #2087](https://github.com/seedds/nxnative/pull/2087)). Open: a v2 (`09CC`) on a pad, and drift at rest.
- [A texture object finalized after its pool kept the pool's memory](../../../docs/reference/memory.md#a-texture-object-finalized-after-its-pool-kept-the-pools-memory): resolved on the Mac (2026-11-16). The game finalizes its 12288x12288 shadow target's 288 MB pool at the load into Hyrule Field but the texture object only after making the target again at the next load, and the object's live entry kept the old 300 MB heap through the field and beside the new one. With the fix (PR #2775's version), the set in the field is 361 MB smaller and the village load's peak 233 MB lower. Open: an iPhone 17 run through the castle-grounds load, where the phone was ended for memory on 2026-11-14.
- [Occlusion counting for draws no report can see](../../../docs/reference/rendering.md#occlusion-counting-for-draws-no-report-can-see): resolved for every game; the draws between its own report and next reset no longer count ([PR #2574](https://github.com/seedds/nxnative/pull/2574)).
- [An app packed from a NUP's update has no icon](../../../docs/reference/packing.md#an-app-packed-from-a-nups-update-has-no-icon): fixed in the NUP packer. This game's NUP has its icon on the base record and the profile builds from the update alone, so the Mac app had the blank application icon; the update now takes its base game's icon.
- [Two captures of one shader function crash in Metal's binary cache](../../../docs/reference/rendering.md#two-captures-of-one-shader-function-crash-in-metals-binary-cache): resolved in the host; the prebuild crashed in three runs of three on an M2 Max ([#815](https://github.com/seedds/nxnative/issues/815)) and one of five on an M4 Pro; with the fix the tool prebuild took 493-496 s against 644-664 s on main.
- [HDR presented through an extended dynamic range layer](../../../docs/reference/rendering.md#hdr-output) (experimental: content gamut 0, BT.709 content in a BT.2020 signal, colours checked against SDR)
- [GPU frame captures need pipelines built through the device](../../../docs/reference/shaders.md#gpu-frame-captures-need-pipelines-built-through-the-device): fixed for every game ([PR #2688](https://github.com/seedds/nxnative/pull/2688)). An M1 session with `MTL_CAPTURE_ENABLED=0` left set ran without the Metal 4 pipelines: `hybrid pipelines off`, 467 pipeline stalls of about 170 ms and one 84 s freeze. The host now asks Metal whether the run can capture.
- [A scene that does not fit the shorter hold probed against another scene's GPU time](../../../docs/reference/frame-rate.md#a-scene-that-does-not-fit-the-shorter-hold-probed-against-another-scenes-gpu-time): fixed in the frame step for every game. Hyrule Field at night on an M2 Pro (22 failed probes a minute, 159 frames at 20 fps, PR [#2611](https://github.com/seedds/nxnative/pull/2611)) and Kokiri Forest at each turn of the camera on an Android port. On an M4 Pro at render scale 1.333, standing at the Hyrule Field save point: 9 and 13 failed probes a run before, 2 after; the M2 Pro retest is open.
- [The callback took the frame queued after the previous tick](../../../docs/reference/frame-rate.md#the-callback-took-the-frame-queued-after-the-previous-tick): the queue wait fixed, the callback's lead open ([issue #2648](https://github.com/seedds/nxnative/issues/2648)). With the display link at frame latency 1 on a fixed 120 Hz screen, the game's present reached the screen 40.3 ms later in a window and 40.4 ms in fullscreen, one link tick more than without the link (31.7 ms); with the late latch, 23.9-24.1 ms. On a built-in ProMotion screen, 48.3 → 31.8 ms in fullscreen (the fixed 60 Hz mode) and 65.2 → 48.8 ms in a window, with no dropped frames: a first version that took its present over a standing frame dropped 74-92 frames in 25 s there.
- [A frame's submissions queued behind its first one while the iPhone's GPU clock is low](../../../docs/reference/frame-rate.md#a-frames-submissions-queued-behind-its-first-one-while-the-iphones-gpu-clock-is-low): the stalls resolved by holding the submissions that end behind running work and committing them together, each in its own command buffer ([PR #2645](https://github.com/seedds/nxnative/pull/2645)); the low clock itself open. On the iPhone 17 at the 30 fps cap (2026-11-14) the game fell to 5-10 fps in Hyrule Field and Kakariko Village by night and to 12 fps in a fairy fountain (640 draws), also after a restart, for no more work than by day. With the fix (the owner's play, about 30 minutes): about 17 fps in those places by night against about 9, 30 fps in most of the rest (frame p50 33.3 ms, `GPU p50` 29-30 ms), and none of the first version's pink and dark flashes or GPU errors. The slow windows left are no longer GPU-bound (`GPU p50` 13-20 ms, the submit thread 11-24 ms at 1.3-1.7 GHz, pipeline bases compiling in the background): separate work, open. That session ended in a memory kill (`JetsamEvent`, the app at 4.2 GB) at the village's entrance to the castle grounds, in a frame that loaded 301 new textures (204 MB): not attributed, open. On the M6 (2026-11-15, `save_village` with the encode thread on, two runs a side against main `f226affd`): `NVN submit+present` p50 3.2-3.4 ms against 4.1-5.5 ms, `GPU p50` and the locked 60 fps unchanged, no `[RED]` line. Open: this version's frame-by-frame numbers on the iPhone, and what releasing held work on the GPU's own event saves there (`DM_NVN_SUB_MERGE=ab:1,2/3 DM_NVN_SUB_IDLE_FB=ab:1/3 DM_AB=900`).
- [Metal's build folders left by pipeline archive flushes](../../../docs/reference/shaders.md#metals-build-folders-left-by-pipeline-archive-flushes): fixed, the built Mac app's `org.nxnative.0400486024dec000/com.apple.gpuarchiver` held 4,016 folders, about 285 GB, 6 more (560 MB) each start of the Castle Town route ([issue #2680](https://github.com/seedds/nxnative/issues/2680)); an app now removes its earlier runs' folders at start.
- [A run that ends in its prewarm loses what it compiled](../../../docs/reference/rendering.md#a-run-that-ends-in-its-prewarm-loses-what-it-compiled): fixed for runs without a window ([PR #2625](https://github.com/seedds/nxnative/pull/2625)): each warm-up run ended with 400–500 bases not written, and the next one compiled 57–167 again at area loads; not run in game with this host.
- [Save path failures could still commit](../../../docs/reference/services.md#a-failed-save-path-operation-still-allowed-the-save-to-commit): fixed for every game; the lead came from [issue #1692](https://github.com/seedds/nxnative/issues/1692), and whether it caused that report's area-transition crash and black screen is open (not reproduced on this game).
- [The frame step follows a movie's picture rate](../../../docs/reference/frame-rate.md#the-frame-step-follows-a-movies-picture-rate): fixed, its 60-picture `nn::codec` movies at half speed at a 30 fps cap.
- [Render targets drawn over stayed while their texture objects lived](../../../docs/reference/rendering.md#render-targets-drawn-over-stayed-while-their-texture-objects-lived): fixed on the Mac (footprint 5.4 → 3.7 GB on the village route); the iPhone retest is open.
- [A long render pass split while the GPU has nothing](../../../docs/reference/frame-rate.md#a-long-render-pass-split-while-the-gpu-has-nothing): the GPU idled about 0.3 ms a frame inside the scene passes (500–800 draws) on an M1 ([PR #2560](https://github.com/seedds/nxnative/pull/2560), measured in another tree); not measured with this host.
- [The residency commit froze over the guest's files](../../../docs/reference/memory.md#the-residency-commit-froze-over-the-guests-files): fixed for the driver-wire path by `mlock`ing file-backed buffers outside `g_res_mu` before `res_commit` (M1 iPad Deku Tree 32-minute runs clean; Mac `DM_GUEST_FILE=1` CPU-fault case remains open).
- [Shader-code pools wired by the raw pool table](../../../docs/reference/memory.md#shader-code-pools-wired-by-the-raw-pool-table): fixed for every game (223 pools, 317 MB left out on iPhone 17; Kokiri Forest 14–17 → 27–30 fps, page-ins 6,000–15,600 → 100–400 per 10 s).
- [GPU-only render-target physical pool wired whole by texture addresses and small lookups](../../../docs/reference/memory.md#gpu-only-render-target-physical-pool-wired-whole-by-texture-addresses-and-small-lookups): fixed for every game (block-linear `CPU_NO_ACCESS` texture/virtual addresses stay out of `gmem_map` and `BIG_MIN` lowered to 256 MB, wiring ~31 MB instead of 305 MB on iPhone 17).
- [Idle uploaded textures, re-upload spares, and memory-pressure trims](../../../docs/reference/memory.md#idle-uploaded-textures-re-upload-spares-and-memory-pressure-trims): fixed for every game (`mem_trim` on OS memory pressure, 3 s idle spare retirement, and 30 s idle uploaded-texture eviction swept every 10 s on `< 6 GB` working-set devices).
- [A read through a pointer to a buffer outside the residency set returns zeros](../../../docs/reference/memory.md#a-read-through-a-pointer-to-a-buffer-outside-the-residency-set-returns-zeros): measured on an M4 Mac and iPhone 17 for its 3,344–3,563 raw-table-only pools (892–1,210 MB on iPhone 17), so those pools stay resident ([PR #2270](https://github.com/seedds/nxnative/pull/2270)).
- [The census counted a resolution family's textures each at its own size](../../../docs/reference/memory.md#the-census-counted-a-resolution-familys-textures-each-at-its-own-size): fixed for every game (1,131 MB reported vs 78–122 MB by allocation, [PR #2270](https://github.com/seedds/nxnative/pull/2270)).
- [The residency set's breakdowns counted each texture over a buffer at the buffer's size](../../../docs/reference/memory.md#the-residency-sets-breakdowns-counted-each-texture-over-a-buffer-at-the-buffers-size): fixed for every game (the iPhone 17's 512 MB of linear targets over one 8 MB pool, [PR #2270](https://github.com/seedds/nxnative/pull/2270)).
- [Late frames with an idle GPU stepped the hold up and unpaced holds did not probe](../../../docs/reference/frame-rate.md#late-frames-with-an-idle-gpu-stepped-the-hold-up-and-unpaced-holds-did-not-probe): fixed in the frame step for every game.
- [Late frames at a 30 fps cap on the 30 Hz display link](../../../docs/reference/frame-rate.md#late-frames-at-a-30-fps-cap-on-the-30-hz-display-link): fixed for every game (M1 iPad 66.7 ms gaps 22.8 → 0.2 per 300, p99 66.7 → 50.0 ms; iPhone 17 ~30/300 → 1/2,096).
- [A bundled pipeline archive read a page at a time when it opens](../../../docs/reference/shaders.md#a-bundled-pipeline-archive-read-a-page-at-a-time-when-it-opens): resolved. On an M4 Max the app's `applegpu_g16s` archive (4.4 GB) opened in 8 s, a gray screen before the pipeline progress screen, while an M1 Pro, which has no bundled file for its GPU, started fast. Now it opens in about 1.6 s with the file not in memory.
- [A frame standing in the present queue after a late frame](../../../docs/reference/frame-rate.md#a-frame-standing-in-the-present-queue-after-a-late-frame): fixed. With the display link on an M2 Pro's ProMotion screen, the title screen at the 30 fps cap in a window showed frames 115.4 ms after the game queued them, 65.4 ms with the drain and the 60 Hz link; in game at the 60 setting, 82-102 ms became 65-70 ms.
- [Frames pile up for the screen at a cap the game holds, without the display link](../../../docs/reference/frame-rate.md#frames-pile-up-for-the-screen-at-a-cap-the-game-holds-without-the-display-link): fixed. With `DM_PRESENT_LINK=0` on the M2 Air, fullscreen, at the 30 fps cap frames reached the screen 109-155 ms after the game queued them; with the screen wait, 57-65 ms, with frame times unchanged (33.3 ms).
- [A game's own upscaler drawn by MetalFX](../../../docs/reference/rendering.md#a-games-own-upscaler-drawn-by-metalfx): resolved. `DM_UPSCALER=metalfx` did nothing here, because its networks are in `agl_ndsr_vr.pck` and `agl_ndsr_vr_light.pck`, which the profile's upscaler keys left out ([issue #1911](https://github.com/seedds/nxnative/issues/1911)). They are named now, as every NDSR pack's compute shaders are: 61 keys, 22 of them `agl_ndsr.pck`'s, which the game ships and does not run, and 2 of the pack inside the movie file, which their code keeps. The network the game runs reads square roots in RGB9E5 and writes R11G11B10F (1440x810 → 1920x1080 handheld), so both copies around MetalFX stay. On an M2 Air the upscale took 1.31-1.38 ms instead of 2.50, and the frame p50 25.5-26.7 ms instead of 27.5-28.2 ([PR #1459](https://github.com/seedds/nxnative/pull/1459), a host before PR #2559). On the M4 Pro (`kokiri-deck`, one run a side, a host on chain `0c434f1b68df` with this change, 2026-11-14) the GPU p50 went from 17.15 to 15.79 ms (mean 16.47 to 15.43), both held at 30 fps by the frame step; the picture's means at the same spot, on frames a little apart, were 38.5 / 33.8 / 16.8 of 255 with the network and 41.1 / 37.4 / 19.4 with MetalFX (darkest 5 %: 4.3 against 7.0), not washed out. The edges are softer than the network's, as the spatial scaler draws them; the game's network stays the default.
- [A game's own upscaler drawn by MetalFX's temporal scaler](../../../docs/reference/rendering.md#a-games-own-upscaler-drawn-by-metalfxs-temporal-scaler): current, experimental. The camera's motion, jitter and reactive mask from this game's profile keys (see Temporal upscaling): 10.73 ms of GPU at 2560x1440 → 4K against native's 14.15, steadier than native, sharper than the spatial scaler only with the sharpen.
- [An upscaler's colour read from its code](../../../docs/reference/rendering.md#an-upscalers-colour-read-from-its-code): resolved, the square-rooted shape. Of the 37 compute shaders of the `_vr` packs, 18 networks (`fa3033d05c0a41d6`, `d99fbeeb53d38847`, `04135bb812a0d66e`, `aad7ea7e5c02f41d`, `b106afba1a18faa9` among them) are drawn with their input squared; 12 networks that encode after the square and 7 pre-passes keep their shader. Only the `_vr_light` networks have been seen in play; the colour of the 10 in `_vr` is read from their code only.
- [Pipeline archive files left behind by a major system update](../../../docs/reference/shaders.md#pipeline-archive-files-left-behind-by-a-major-system-update): resolved ([pull request #2539](https://github.com/seedds/nxnative/pull/2539)). After macOS 26.6.2 to 27.2.1 on an M1 Pro, 57 archive files (1.68 GB) were refused at every start and the prebuild was taken as done, so its bases were built at the draws (53 stalls, 39 s, in 24 minutes); the refused files and the stamp now go, and the next start runs the prebuild again (13.4 minutes for the 34,649 pairs on an empty archive, once).
- [A submission's commit read the whole storage-write page set](../../../docs/reference/frame-rate.md#a-submissions-commit-read-the-whole-storage-write-page-set): resolved. About 30 commits a frame each read the 16,384-slot set of pages its storage buffers wrote (256 KB); standing on the Kokiri Forest deck the submit thread went from 42.8–43.9k to 38.7–39.3k instructions per draw (M4 Pro, 640 draws a frame), with no change in frame time, which waits for the GPU there.
- [Sparse mappings under cached texture bindings](../../../docs/reference/nvn-objects.md#sparse-mappings-under-cached-texture-bindings): found in an audit of the host's caches (PR #1721); a mapping under a texture with no serial change after it left the texture's old pages in its cached bindings.
- [Captures still queued on the harvest queue left out of a waiting flush](../../../docs/reference/rendering.md#captures-still-queued-on-the-harvest-queue-left-out-of-a-waiting-flush): resolved, the prebuild tool trapped at exit in one Mac app build of two and the app was packed without its prewarm files ([GitHub issue #2498](https://github.com/seedds/nxnative/issues/2498)).
- [A fence after every shared memory store crashes Apple's compiler](../../../docs/reference/shaders.md#a-fence-after-every-shared-memory-store-crashes-apples-compiler): fixed on the Mac side, retest on an M2 open ([GitHub issue #2481](https://github.com/seedds/nxnative/issues/2481)). The foliage pipeline (task `a7f22b4a795ff4d1`, mesh `f85bb2e8d78b864c`) crashed the M2's compiler in 39 of 39 runs with the fence after every store. The translator now fences only loads that follow a store with no barrier between: the fenced shaders went from 25,108 fences to 1,566, and the mesh shaders have none. Whether the GPU hangs seen with the old fences (7 of 9 long runs) are gone is also open.
- [Warp-synchronous shared-memory fences emit no instruction on AGX1](../../../docs/reference/shaders.md#warp-synchronous-shared-memory-fences-emit-no-instruction-on-agx1): fixed in `dmsh_rewrite.TG_FENCE` (`mem_device | mem_threadgroup`); full-chain M1/M2 retest open ([GitHub issue #3945](https://github.com/seedds/nxnative/issues/3945)). On M2 Pro (macOS 27.2.1), `agl_ndsr_vr_light.pck` kernel `fa3033d05c0a41d6` flickered at `x mod 64 = 14, 15`, `y mod 8 = 1` (795 → 8–9 pixels with `mem_device` added; 4-dispatch NDSR compute encoder unchanged at 5.14 ms median).
- [Compute dispatches past the pipeline's thread limit](../../../docs/reference/shaders.md#compute-dispatches-past-the-pipelines-thread-limit): resolved, the haze, mist and light shafts of Kokiri Forest, the Lost Woods and Hyrule Field were gone on M1 and M2 Macs since 918e9f34 (fine on the M3 and M4): eight 8x8x8 froxel kernels of `AglShader.sharcb` (`9ed48d1011f1b48b` and seven more) took 124 to 128 registers there, which allows 384 threads a threadgroup, and their 512-thread dispatches ran nothing ([GitHub issue #2425](https://github.com/seedds/nxnative/issues/2425), [PR #2487](https://github.com/seedds/nxnative/pull/2487)). Confirmed fixed on an M2 Pro (full rebuild) and an M1 Pro (the eight kernels overlaid); with the effects drawing, footprint in Kokiri Forest was about 2 GB higher on the M1 Pro (11 to 13 GB, handheld).
- [Frame threads with no deadline of their own run on efficiency cores at 30 fps](../../../docs/reference/frame-rate.md#frame-threads-with-no-deadline-of-their-own-run-on-efficiency-cores-at-30-fps): resolved for the normal GPU state, Kakariko on an iPhone 17 at the 30 fps cap 26.4 → 29.1 fps with the replay and encode threads declaring the frame's deadline; open, a state of the phone where the GPU takes 2-3 times as long (9-13 fps with or without the change).
- [A time-constraint computation sampled per acquire or across acquire threads](../../../docs/reference/frame-rate.md#a-time-constraint-computation-sampled-per-acquire-or-across-acquire-threads): resolved in the host, found by synthetic tests; not shown on this game ([GitHub issue #1985](https://github.com/seedds/nxnative/issues/1985) open).
- [Texture views made again for render targets initialized again every frame](../../../docs/reference/frame-rate.md#texture-views-made-again-for-render-targets-initialized-again-every-frame): resolved. The game initializes about 40 render targets again every frame over the same storage, and their views (depth read as (R, 0, 0, 1), RGBX with alpha 1, sRGB and image views) were made again each frame on the submit thread: about 40 views a frame on the Kokiri Forest deck with the finalized textures' sets kept, about 1.5 once views are kept by the Metal texture they view (M4 Pro, `kokiri-deck`, frame time unchanged).
- [A commit switched and back, or another worktree, rebuilds every shader](../../../docs/reference/packing.md#a-commit-switched-and-back-or-another-worktree-rebuilds-every-shader): resolved, its Mac shaders were translated again (46 minutes, all from the compile cache) after the checkout went to a newer `main` and back with the same translator bytes ([PR #2496](https://github.com/seedds/nxnative/pull/2496)).
- [A clear pass on a large depth texture fails with `Insufficient Memory`](../../../docs/reference/memory.md#a-clear-pass-on-a-large-depth-texture-fails-with-insufficient-memory): resolved, its save load makes a 12288x12288 Depth16 (296 MB) and a 4096x4096 Depth32F, and on an M3 Pro the clear pass that zeroed them failed with `kIOGPUCommandBufferCallbackErrorOutOfMemory` and took the queue with it: about half the loads ended at the 32-failures stop (PR #2306). Depth textures are now zeroed by copies; the author's 203 runs on its build with copies (and a retry throttle not landed here) had no failure. Not seen on an M4 Pro.
- [More finalized textures in use than their table held](../../../docs/reference/nvn-objects.md#more-finalized-textures-in-use-than-their-table-held): resolved; the reporters' long-session retest is open ([GitHub issue #2213](https://github.com/seedds/nxnative/issues/2213), [PR #2389](https://github.com/seedds/nxnative/pull/2389)). Frames of 100 to 490 ms for about ten seconds at a streamed area transition, 50 to 55 fps for five seconds after the pause menu, and in long sessions slow motion for a minute or two (10 to 25 fps, riding into Hyrule Field, Kakariko): the table of finalized textures thrashed at 512 entries on the submit thread, with the GPU at its usual time.
- [Regression shader compilations grow the normal build cache](../../../docs/reference/packing.md#regression-shader-compilations-grow-the-normal-build-cache): resolved in cache and harness tests. Its normal build's `cas.db` held 40.8 GB; future regression writes use a separate bounded cache, while the existing mixed cache is preserved.
- [Unused files had no one place in the build folder](../../../docs/reference/packing.md#unused-files-had-no-one-place-in-the-build-folder): its `run/pso_archive` held 13.9 GB, about 33,700 indexed pipelines against a prewarm of under 10,000; unused archive files and retired build files now go to `<id>_build/obsolete/`. Resolved in tests; this folder's first start after it not yet run.
- [Old chains' compiles stayed in the one compile cache file](../../../docs/reference/packing.md#old-chains-compiles-stayed-in-the-one-compile-cache-file): its `cas.db` held 52 GB, 10.3 GB of it used by the current Mac library; each chain now has its own file, and the next build moves the old one to `obsolete/`. Resolved in tests; the move of this folder's cache not yet run.
- [A reuse build spends a minute and a half on the c1 and uniform extent tables](../../../docs/reference/packing.md#a-reuse-build-spends-a-minute-and-a-half-on-the-c1-and-uniform-extent-tables): resolved, 95 s of every build that restored its 42,848 shaders from the compile cache, 6.5 s from the memo.
- [Every second build signs the whole Mac app again](../../../docs/reference/packing.md#every-second-build-signs-the-whole-mac-app-again): resolved, `Mac app` 3:33 in every second build (36 GB signed again), 1:00 after a chain change and 0:01 in a build that changed nothing.
- [A Mac app packed with the library's image names it `b-<chain>.img.img`](../../../docs/reference/packing.md#a-mac-app-packed-with-the-librarys-image-names-it-b-imgimg): resolved in packing tests.
- [A build that changes nothing takes a minute and three quarters](../../../docs/reference/packing.md#a-build-that-changes-nothing-takes-a-minute-and-three-quarters): resolved, 1:45 to 0:10.
- [After a chain change the steps behind the last shader take three minutes](../../../docs/reference/packing.md#after-a-chain-change-the-steps-behind-the-last-shader-take-three-minutes): resolved, the tables 13 to 19 s (1:26), the library image 40 to 49 s (0:56 to 1:10).
- [The shader step stands at 99% after the last shader](../../../docs/reference/packing.md#the-shader-step-stands-at-99-after-the-last-shader): resolved, the progress line stood at 42,811 of 42,848 through the library-image and table steps; `dmsh_build.py` now reports mesh libraries, single/dual library image writes and both table steps through `DMSH_PROGRESS`.

- [Draw passes that wait for each other again while images share memory](../../../docs/reference/frame-rate.md#draw-passes-that-wait-for-each-other-again-while-images-share-memory): resolved, `draw_barriers game` was off whenever family heaps existed, and fragment-only barriers forced full ones; M1 Max gameplay frame 23.4 → 21.7 ms.
- [Draw passes whose alias flush waits like a full barrier](../../../docs/reference/frame-rate.md#draw-passes-whose-alias-flush-waits-like-a-full-barrier): resolved, every relaxed pass began with a `ResourceAlias` barrier, which waits like a full one; it now flushes only where a pass touches heap memory another texture wrote (Kokiri still −1.08 ms, Castle Town −1.63 ms frame p50).
- [Single frames over the fit keep a longer hold](../../../docs/reference/frame-rate.md#single-frames-over-the-fit-keep-a-longer-hold): 20 fps for 24.5 s after an area load in windowed play, then 60 again; fixed in the frame step. The castle town market, at the edge of the fit, could still stay at 30 fps after its load: fixed by the next entry, not measured here since.
- [A scene that fits hold 1 kept at 30 fps by the fit's margin](../../../docs/reference/frame-rate.md#a-scene-that-fits-hold-1-kept-at-30-fps-by-the-fits-margin): fixed in the frame step for every game. Scenes at 0.86–1.0 vsyncs of GPU time on Macs whose clock barely follows the hold (an M4 Pro at full resolution, 15 ms: 48 fps; the market) stayed at 30. Issue [#2400](https://github.com/seedds/nxnative/issues/2400)'s base M5 walk in Kokiri Forest is not one: 1.06 vsyncs of GPU time and 19 ms frames, 53 fps with the hold off, so 30 is right there; Dynamic resolution holds 60 on it (GPU 14.5 ms). Not measured in the game with the change yet.
- [A new compile cache on an exFAT drive is "a readonly database"](../../../docs/reference/packing.md#a-new-compile-cache-on-an-exfat-drive-is-a-readonly-database): resolved, its first Mac app build from the NUP onto an external exFAT drive (macOS 26.6.2) stopped at the shader step with `attempt to write a readonly database` ([GitHub issue #2434](https://github.com/seedds/nxnative/issues/2434)); open, why SQLite's own guard for such drives missed there.
- [A shader build's Python finishes one shader at a time](../../../docs/reference/shaders.md#a-shader-builds-python-finishes-one-shader-at-a-time): resolved, the whole Mac map's cold build took 58 minutes on an M3 Max with 4 to 5 of its 16 cores busy; 30 minutes with worker processes.
- [Reads past a uniform binding's size](../../../docs/reference/shaders.md#reads-past-a-uniform-bindings-size): open ([GitHub issue #2218](https://github.com/seedds/nxnative/issues/2218)), long white streaks from the horses at Lon Lon Ranch and from Link's slingshot, and flickering parts of the slingshot and of the ReDeads' faces, reported with the uniform read bound on. The bound now takes the size the driver gives the GPU, rounded up to 256 bytes; the game binds sizes that are not multiples of 256. Not reproduced here before or after (the slingshot at Link's house, the ReDeads of adult Castle Town), so the reporters' retest decides.
- [The blend helper's output reference on iOS](../../../docs/reference/shaders.md#the-blend-helpers-output-reference-on-ios): resolved, 22,296 of 42,848 Mac shaders failed to compile on macOS 26 ([GitHub issue #2272](https://github.com/seedds/nxnative/issues/2272)); the Mac compile now names the host's minimum macOS.
- [A NaN colour under a zero blend weight](../../../docs/reference/shaders.md#a-nan-colour-under-a-zero-blend-weight): resolved, white clouds over the ground mist between Kokiri Forest and Hyrule Field and over the ferns at the camera in Kokiri Forest ([issue #1839](https://github.com/seedds/nxnative/issues/1839)). The mist shader `5ad65c0eefd09c7f` writes NaN at alpha 0 where its layer has density 0; NVIDIA's blender, with the option NVN's driver sets, adds nothing there, Apple's stored the NaN.
- [A first start builds every base of the prewarm list before the first frame](../../../docs/reference/rendering.md#a-first-start-builds-every-base-of-the-prewarm-list-before-the-first-frame): the 450-475 s first-start prepare on an M5 Max; the Mac app now bundles the list's pipelines (`--prebake`, on by default) and it took 4.3 s.
- [An iPhone builds its prewarm lists' pipelines again after an iOS update](../../../docs/reference/rendering.md#an-iphone-builds-its-prewarm-lists-pipelines-again-after-an-ios-update): the general IPA packaging connection; [this game's offline bundle measurements and validation](#offline-pipeline-bundle).
- [The 60 Hz link at 40 fps in fullscreen on a ProMotion screen](../../../docs/reference/frame-rate.md#the-60-hz-link-at-40-fps-in-fullscreen-on-a-promotion-screen): 40 fps in fullscreen on an M5 Pro MacBook Pro with the GPU at 10 ms of the 16.7, every present one 120 Hz refresh late and every other display-link tick skipped; the screen's fixed 60 Hz mode held 60.0 fps there, and the 120 Hz link 59 fps. In gameplay on an M5 Max the 120 Hz link in variable refresh showed frames ~16 ms sooner than fixed 60 Hz with fewer late frames (the entry's "Measured for the default"), so 120 Hz ProMotion fullscreen keeps its variable mode across 60 and 30 fps without display-mode switches; plain 60/30 fps now bypass `CAMetalDisplayLink` to avoid macOS 27.2.1's ~100 s cadence shift ([The 120 Hz link shifts cadence after ~100 s in ProMotion fullscreen](../../../docs/reference/frame-rate.md#the-120-hz-link-shifts-cadence-after-100-s-in-promotion-fullscreen), [issue #3816](https://github.com/seedds/nxnative/issues/3816)).
- [The fallback pacer slept a lead the display link built up](../../../docs/reference/frame-rate.md#the-fallback-pacer-slept-a-lead-the-display-link-built-up): resolved in the host's replay, not rerun on the TV: 29 freezes of 0.5 to 27.6 s in 55 minutes in fullscreen on an LG TV's 120 Hz variable-refresh link ([PR #2590](https://github.com/seedds/nxnative/pull/2590)).
- [The shader package and the shader map come from different splits](../../../docs/reference/packing.md#the-shader-package-and-the-shader-map-come-from-different-splits): resolved, a black screen with sound in a build through NX2Apple ([issue #1841](https://github.com/seedds/nxnative/issues/1841)); the present pass was translated from a terrain shader's record. Records now carry their keys, and the shader build finds them by key.
- [Native mesh pipelines compiled at their first draw](../../../docs/reference/shaders.md#native-mesh-pipelines-compiled-at-their-first-draw): resolved. The foliage, shadows and enemies drawn with task and mesh shaders stalled at their first draw on a cold Metal cache (59.5 s of builds at the Kokiri Forest entry on an M5 Max, one frame of 42.9 s), as nothing recorded or kept their pipelines; `pso_manifest.tsv` now carries 164 `M` rows (Kokiri Forest, Hyrule Field, Castle Town, Hyrule Castle, and 41 from later play, Death Mountain Trail among it), and with the prepare step they are built before the first frame. Pipelines outside the list still stall once, then go into `pso_user.tsv`. With the first 123 alone, a cold first start (empty Metal cache and pipeline archive, M4 Pro) on a Death Mountain Trail save built 9 and 10 at their first draw in two runs, 2.7 and 4.2 s, frames of 1,775 and 1,657 ms; with all 164, none, worst frame 25.6 and 18.5 ms, the prepare step 29.6 and 29.3 s → 32.1 and 31.0 s.
- [Metal 4 specialized mesh pipeline bases hang the GPU](../../../docs/reference/shaders.md#metal-4-specialized-mesh-pipeline-bases-hang-the-gpu): resolved by workaround (external Apple Metal 4 driver defect, [issue #3274](https://github.com/seedds/nxnative/issues/3274) Kakariko Graveyard, [issue #3275](https://github.com/seedds/nxnative/issues/3275) Jabu-Jabu's Belly). Specializing unspecialized Metal 4 mesh bases (`685d2aecf`) caused `exit 70` GPU hangs (`guilty_dm: 1`, `MMU interrupt` / `firmware-detected lockup`) across M3 Pro, M4 Pro, M5 Max and M6 on macOS 26.6 and 27.2.x; restoring whole archived `MTL4MeshRenderPipelineDescriptor` pipelines passed our 45-second Kakariko Graveyard replay on M4 Pro (`Mac16,7`, macOS `27.2.1`) on both cold write and warm archive reload (33 mesh archive hits, 0 GPU errors).
- [Early fragment tests from the control section](../../../docs/reference/shaders.md#early-fragment-tests-from-the-control-section): 746 of its 22,352 pixel shaders set the NVN2 flag (control +0x5b), none of them writes depth; before, no NVN2 shader got the attribute.
- [Visibility buffers made and dropped for each counting submission](../../../docs/reference/frame-rate.md#visibility-buffers-made-and-dropped-for-each-counting-submission): resolved, 8-12 fps in Kakariko Village and Hyrule Field on an iPhone 17 at the 30 fps cap (25-30 fps with the fix), the main thread waiting in `nvnSyncWait` while each counting submission made and dropped a visibility buffer.
- [Texture views re-made for finalized textures every submission](../../../docs/reference/rendering.md#texture-views-re-made-for-finalized-textures-every-submission): resolved. About 310 of the 330–347 views made a frame in Kokiri Forest were made again for finalized textures; now 38 a frame, −1.72 M submit cycles a frame.
- [Archive searches repeated while the build table is full](../../../docs/reference/frame-rate.md#archive-searches-repeated-while-the-build-table-is-full): the castle town market at about 12 fps while the GPU had time to spare.
- [Pulling stand-ins made for predicted keys that are never drawn](../../../docs/reference/frame-rate.md#pulling-stand-ins-made-for-predicted-keys-that-are-never-drawn): resolved, frames of 50–170 ms on entering the castle town in every run, with one new pipeline or none.
- [Predictions replayed every submission of an area's stand-in warm-up](../../../docs/reference/frame-rate.md#predictions-replayed-every-submission-of-an-areas-stand-in-warm-up): resolved, about 2 ms a frame of submit CPU in the village arrival's stand-in warm-up (issue #2438).
- [Predicted keys' bases looked up on the submit thread](../../../docs/reference/frame-rate.md#predicted-keys-bases-looked-up-on-the-submit-thread): resolved in host tests; iPhone testing was waived for landing, with the phone performance benefit unverified. The earlier iPhone play spent up to 3.5 s per 300 frames in predictions on first visits to Hyrule Field and Castle Town (batch OoT-30, C-3).
- [A draw that came during another thread's archive lookup compiled its base](../../../docs/reference/frame-rate.md#a-draw-that-came-during-another-threads-archive-lookup-compiled-its-base): resolved in the host's lookup-wait fixture; iPhone testing with corrected background lookups was waived for landing ([PR #2770](https://github.com/seedds/nxnative/pull/2770), [PR #2677](https://github.com/seedds/nxnative/pull/2677)), with the phone performance benefit unverified. The earlier stacked build had 0.3–1.8-second draw waits on an iPhone 17; the Mac measurements do not establish a significant gain.
- [A storage takeover looked at a spared entry once per 64 KB cell](../../../docs/reference/frame-rate.md#a-storage-takeover-looked-at-a-spared-entry-once-per-64-kb-cell): resolved; 6% of the submit thread's busy time on a Mac in the Temple of Time (batch OoT-30, C-1).
- [A texture written while it is drawn read whole at every use](../../../docs/reference/frame-rate.md#a-texture-written-while-it-is-drawn-read-whole-at-every-use): resolved, frames of 31–59 ms on entering Hyrule Castle Town, a 1800x1380x8 R16 array (38.5 MB) and three block-compressed textures re-uploaded 31–52 times while the loader wrote them, the array 16–17 times whole; 16–17 re-uploads after, the array's 7–9 at 4.7–14.2 MB, one frame of 25 ms at most.
- [A pipeline a hybrid draw stood in for listed only once built](../../../docs/reference/shaders.md#a-pipeline-a-hybrid-draw-stood-in-for-listed-only-once-built): on an iPhone 18 Pro Max, found by HookLink, the pipelines Castle Town asked for last were not in `pso_user.tsv` for the next start; they are listed when first asked for (`DM_PSO_DEMAND_RECORD=0` restores the old order). Synthetic hybrid-lookup tests now cover pending compilation, canonical persistence/reload, completion deduplication and recording limits; the iPhone timing claim is not locally reproduced.
- [Invalid GPU completion times inflate frame diagnostics](../../../docs/reference/frame-rate.md#invalid-gpu-completion-times-inflate-frame-diagnostics): resolved in host tests (`t_gpu_timing`); the timing accumulators reject corrupt endpoints, while the intermittent GPU address fault in [issue #1737](https://github.com/seedds/nxnative/issues/1737) remains open.
- [One Pro Controller read as two players](../../../docs/reference/services.md#one-pro-controller-read-as-two-players): resolved, no music in Kokiri Forest gameplay and its cutscenes; the controller applet opened over and over and the game kept its music suspended while it had focus.
- [An analog trigger at rest read as ZL held](../../../docs/reference/services.md#an-analog-trigger-at-rest-read-as-zl-held): resolved in the author's Xbox/M4/macOS 27.2 gameplay test (v131072, PR #2504). The second-controller threshold and control check passed with a physical DualSense on an M6 Mac with macOS 27.2 (2026-11-18), through the Mac input conversion in an AppKit probe; no local gameplay run was made.
- [A keyboard receiver that declares a gamepad takes player 1](../../../docs/reference/services.md#a-keyboard-receiver-that-declares-a-gamepad-takes-player-1): current until the reporter retests ([issue #1657](https://github.com/seedds/nxnative/issues/1657)). A Keychron Link receiver was player 1 and the Pro Controller player 2, so the game took no input; a raw HID pad is now a player from its first button press.
- [The controller applet leaves out the players past the maximum](../../../docs/reference/services.md#the-controller-applet-leaves-out-the-players-past-the-maximum): resolved in the host's tests, not run on the game. One Bluetooth Pro Controller came back as players 1 and 2 after a long disconnect, and the game opened the controller applet 1,671 times with no input ([issue #2237](https://github.com/seedds/nxnative/issues/2237)); the second player's controller now feeds player 1.
- [A HID entry that sends nothing counted as a second pad](../../../docs/reference/services.md#a-hid-entry-that-sends-nothing-counted-as-a-second-pad): resolved in the host's tests, not run on the game: the second entry of that Pro Controller (USB location 0, `0x10000003` to its calibration request) no longer counts as a pad, so the pad stays one player read by GameController ([issue #2237](https://github.com/seedds/nxnative/issues/2237)).
- [Compute bindings prepare texture copies before the dispatch encoder](../../../docs/reference/rendering.md#compute-bindings-prepare-texture-copies-before-the-dispatch-encoder): resolved, `DM_NVN_DISPATCH_OWN=1` (and `DM_NVN_PASSGPU`, both since removed) crashed in the Metal driver (`AGX::ComputeContext::prepareForEnqueue`) during the Kokiri Forest load ([issue #1743](https://github.com/seedds/nxnative/issues/1743)); on an M2 Pro 5 of 5 runs crashed before the fix and 3 of 3 loaded the forest after it.
- [A fixed frame step plays in slow motion on a slow Mac](../../../docs/reference/frame-rate.md#a-fixed-frame-step-plays-in-slow-motion-on-a-slow-mac): the frame-ratio division.
- [Frame-step stubs placed by their function](../../../docs/reference/rewriter.md#frame-step-stubs-placed-by-their-function)
- [Repository patches missing under bracketed paths](../../../docs/reference/rewriter.md#repository-patches-missing-under-bracketed-paths): resolved, a build in a folder named with brackets lost this game's frame-step stubs and cuts without an error.
- [Retired pool buffers pile up while a game submits nothing](../../../docs/reference/memory.md#retired-pool-buffers-pile-up-while-a-game-submits-nothing): out of focus GPU allocated went from 11 to 20 GB in 12 s with swap following (PR #1392); the likely cause of a session that stayed frozen after a window switch. Not reproduced on the village-deck route (2026-11-09, M6): 40 s out of focus, during the load or standing on the deck, made no pool deletions at all, so the scene that remakes a virtual pool's runs out of focus is still to be found.
- [The pool walk's statistics made chunks of a large pool](../../../docs/reference/memory.md#the-pool-walks-statistics-made-chunks-of-a-large-pool): resolved, GPU allocated 3.3 to 15.8 GB in the area load on a 16 GB Mac (issue #2068); 77 overlapping 80 MB chunks of the 2,432 MB pool, made by two log statistics.
- [Models black for one frame when a streaming step replaces their textures](../../../docs/reference/rendering.md#models-black-for-one-frame-when-a-streaming-step-replaces-their-textures): resolved, the castle town wall, Hyrule Castle, rocks and trees near the town and Lon Lon Ranch's barn black for one frame, twice, 4-5 frames apart, at the streaming steps that replace their material sets (PR #2022; seen on an M4 Pro and an M5 Max).
- [A streamed texture's first read drew its surface dark for one frame](../../../docs/reference/rendering.md#a-streamed-textures-first-read-drew-its-surface-dark-for-one-frame): resolved, the cliff beside the castle town wall in Hyrule Field darker for one frame as the game streamed it a sharper texture set ([issue #1969](https://github.com/seedds/nxnative/issues/1969), PR #2075); the first read now samples the texture's own colours, coarse, for that frame. Seen also in Kakariko Village and its graveyard on a MacBook Air M5 (three flashes in 8 minutes before, none in 4 after, by eye).
- [Vertex shaders with layer entry points left out of the prebuild](../../../docs/reference/shaders.md#vertex-shaders-with-layer-entry-points-left-out-of-the-prebuild): resolved, a 230 ms frame at a camera turn in Hyrule Field. The effect vertex shaders (no stage inputs, layer entry points of their own) had no base in the bundled archive and were compiled at their first draw; with the fix (measured with PR #2065's form of it, the same bases as the reflection's `layer_out` gives) the archive holds 33,365 bases instead of 30,690, and the worst frame on the `field-run` route is 39 ms (M6).
- [Unused border corrections retain sample registers](../../../docs/reference/rendering.md#unused-border-corrections-retain-sample-registers): about 1.5 ms of GPU a frame at 1080p ([measurements](#unused-border-corrections)).
- [A DualSense's microphone over Bluetooth](../../../docs/reference/audio.md#a-dualsenses-microphone-over-bluetooth): not usable on a Mac. GameController reads the controller's mic frames as button presses and sticks, and the Mac's 15 ms Bluetooth polling carries 43 of its 100 frames a second, so the launcher offers the controller's mic only over USB, where its matched USB HID device is selected and unmuted before capture (verified on a DualSense over USB on M5 Pro / macOS 27.2 with #1822's capture; retest on `main`, multi-DualSense hardware, and DualSense Edge remain open).

- [Position invariance across shaders](../../../docs/reference/shaders.md#position-invariance-across-shaders): white shapes on plants and bushes for single frames in Kokiri Forest, from the foliage's mesh pre-pass and mesh colour pass rounding the position apart.
- [gl_FragCoord.z against the depth stored for its own surface](../../../docs/reference/shaders.md#gl_fragcoordz-against-the-depth-stored-for-its-own-surface): the dark specks flickering in the ground mist (long-standing). The mist's own depth test (`5ad65c0eefd09c7f`, against its depth-only pass `4757b5b373a5406e`) rejected its own surface where Apple's GPU stored the depth one ulp under the fragment's z. Bisected by dropping fragment shaders: after mesh draws took the drop too (`skip_fs_draw`), the specks went with the mist or its depth-only pass, and when that pass wrote `[[position]].z` as depth. Resolved by the rewrite: no specks in play with its 39 rewritten shaders as an overlay (the player's check, 2026-11-09); a full library build on the new chain has not been run.
- [Signed integer overflow in translated shaders](../../../docs/reference/shaders.md#signed-integer-overflow-in-translated-shaders): resolved, a bright band on one section of a dark wall in Gohma's room in the Deku Tree, shimmering as the camera moved. The mesh shader `35785cddc971290c` sign-extends a packed 16-bit lightmap / probe coordinate through a multiply by 65536, which the compiler folded as if it could not overflow (found by nawangwe, PR #1844). Not rechecked: the pale patch on the ground at the Kokiri Forest exit, which the PR puts down to the same term on another prop.
- [GPU event waits order work across queues](../../../docs/reference/nvn-objects.md#gpu-event-waits-order-work-across-queues): the lighting producer-to-consumer dependency is proven in native SDK code and 297 live traced frames; the halo disappears when it is honored.
- [Raw global lookups built once for every call](../../../docs/reference/shaders.md#raw-global-lookups-built-once-for-every-call): the foliage mesh shader `3439aaa071d868ae` built its pool table search at each of its 141 raw accesses; with one search per shader its mesh pipeline compiles in 0.66 s instead of 1.67 s for the M2 (offline), and the still Kokiri Forest scene's GPU time is unchanged (15.2 → 14.9 ms on an M4 Pro). Building the whole lookup once cost 2.5 ms of GPU time a frame.
- [128-bit raw global loads read one word at a time](../../../docs/reference/shaders.md#128-bit-raw-global-loads-read-one-word-at-a-time): the foliage mesh shaders read 464 of their 506 raw words as pieces of 116 `LDG.128`s, one lookup and one load each; GPU p50 16.3 → 12.6 ms with the occlusion fix below.
- [Occlusion conditions read once landed](../../../docs/reference/rendering.md#occlusion-conditions-read-once-landed): 213 conditions on its occlusion queries in a dumped frame, all landed at replay and 42% false over the route, were drawn anyway; GPU p50 17.06 → 16.44 ms on an M4 Pro.
- [Conditional rendering survives queue continuations](../../../docs/reference/rendering.md#conditional-rendering-survives-queue-continuations): event/fence splits lost disabled draws and pending counter values, causing the remaining patchy scene flashes.
- [Native mesh draws omitted while their pipeline compiles](../../../docs/reference/shaders.md#native-mesh-draws-omitted-while-their-pipeline-compiles): compile the first demanded native mesh pipeline before its draw; the prior background path omitted geometry and depth while loading.
- [Depth sampled in the pass that writes it](../../../docs/reference/rendering.md#depth-sampled-in-the-pass-that-writes-it): light-blue dashes and blocks over the dark rock at Death Mountain Trail's cave entrance, painted after the walls by a full-screen pass (25a8adc977ff813d) and the decals after it, each sampling the scene depth while writing it. The snow's holes and black blocks in adult Zora's Domain and on frozen walls (issue #1932, PR #1995) are the same kind: its shaders sample the depth they write through texture slot 6, which the same copy covers (not yet run on main).

- [An old NUP cache stamp makes the build unpack again](../../../docs/reference/packing.md#an-old-nup-cache-stamp-makes-the-build-unpack-again): after a packer update the v131072 image is checked against the NUP in 21.6 s and kept, instead of unpacked again.
- [GPU writes dropped by a pool buffer made over write-protected pages](../../../docs/reference/nvn-objects.md#gpu-writes-dropped-by-a-pool-buffer-made-over-write-protected-pages): resolved. The first fix counted the pages it opened as written: 34 textures read again on the village walk (main at 9983d659, two runs) though nothing wrote them, none with the pages compared instead; its load opens 12,032 pages once, none changed. Lunks measured 4,038 re-uploads and a GPU median of 22.4 ms instead of 13.3 in Hyrule Field on a downstream build that makes chunk and whole-pool buffers here ([issue #1591](https://github.com/seedds/nxnative/issues/1591)).
- [GPU textures in storage the CPU can read](../../../docs/reference/nvn-objects.md#gpu-textures-in-storage-the-cpu-can-read): the crossing-stripe ("plaid") ground of Dodongo's Cavern and other areas after several dungeon entries and exits (GitHub issue #1865). The terrain defragmentation moves the normal tiles the GPU drew (260x260 RG8, 9 levels) with `memcpy`; their storage held zeros, as the drawing lived in the host texture alone. Resolved: what the GPU draws into them is written into their storage on the GPU, in the same submission.
- [Uncompressed storage beside storage the GPU writes](../../../docs/reference/nvn-objects.md#uncompressed-storage-beside-storage-the-gpu-writes): resolved, the ground opening in holes after walking out of a cave and back (the terrain's height and blend maps came out as zeros once the first normal map had been drawn into their pool); a reload had hidden it.
- [A span's sliver inside a texture](../../../docs/reference/nvn-objects.md#a-spans-sliver-inside-a-texture): resolved, whole terrain tiles missing or showing another tile's surface after some walking (a grass square across the path from Castle Town, a grass patch on Death Mountain Trail; [issue #1566](https://github.com/seedds/nxnative/issues/1566)'s reports of this kind); the height and hole maps came out as zeros when less than a page of another span lay in their storage.
- [A damaged file in a NUP or a dump has no hash to fail](../../../docs/reference/packing.md#a-damaged-file-in-a-nup-or-a-dump-has-no-hash-to-fail): a contributor's NUP held three `.zs` textures beginning with zeros, and the background loader reloaded the fairy fountain model for ever (412% CPU); this repository's copy has none.
- [A build that allows damaged files splits and restores every shader again](../../../docs/reference/packing.md#a-build-that-allows-damaged-files-splits-and-restores-every-shader-again): resolved, builds with `--allow-damaged` (kept on after the NUP above was replaced by an undamaged one) split again and restored all 42,848 shaders each time (about ten minutes).
- [A control section's words read as a BAHS entry](../../../docs/reference/shaders.md#a-control-sections-words-read-as-a-bahs-entry): six map rows that were no shaders, one of them failing the build; `tera_common` gave its variation pairs once its row was gone. The record-based split of [PR #2943](https://github.com/seedds/nxnative/pull/2943) drops one more candidate, from payload outside the record entry slots: `ce0eba6c3584814d` at `AglShader.sharcb@0x1b41cc`, inside a fragment record. The 3,022 `vs_shader.bin` rows after it moved down one index, and the v131072 split now matches the registered map ([issue #3008](https://github.com/seedds/nxnative/issues/3008)). The other 42,847 shaders, `shader_facts.tsv`, `shader_pairs.tsv` and `pso_pairs.tsv` did not change; the profile's prewarm and pair lists contain no reference to the removed key.
- [Freeing a memory pool during a texture ID walk](../../../docs/reference/nvn-objects.md#freeing-a-memory-pool-during-a-texture-id-walk): the `-[NvPkg buffer]: unrecognized selector` crash after a save or a scene change.
- [Extended products behind spirv-cross's optnone helper](../../../docs/reference/shaders.md#extended-products-behind-spirv-crosss-optnone-helper): 348,587 constant divisions left as unoptimized calls; the Kokiri Forest deck 54.0 → 59.1 fps on an M4 Pro.
- [HMMA chains keep their matrices in the SIMD-group](../../../docs/reference/shaders.md#hmma-chains-keep-their-matrices-in-the-simd-group): the NDVE movie networks behind the title and the opening, 14.8 → 11.4 ms of compute a frame on this M6. Its NDSR upscaler's next layers take A from the two D before them: the `_vr` network's encoder 1,690 → 1,560 µs a frame on an M4 Pro (snow save).
- [Raw global memory lookups that start from their last entry](../../../docs/reference/shaders.md#raw-global-memory-lookups-that-start-from-their-last-entry): the foliage, vertex and compute shaders read structures word by word through loaded addresses; about 2 ms less GPU a frame at the spawn point. The shorter load check from [PR #1833](https://github.com/seedds/nxnative/pull/1833) took GPU p50 from 8.05 to 7.85 ms in the standing Kokiri Forest scene on an M6 (macOS 27.2, v131072, 1440×810 with MetalFX spatial to 1920×1080, two clean runs per build from the `c22f30a3` baseline). Presentation timing was unavailable. Retest on the affected M4 is open.
- [Two-entry raw cache PHI ordering and coalesced raw loads in M1 and M2 mesh shaders](../../../docs/reference/shaders.md#two-entry-raw-cache-phi-ordering-and-coalesced-raw-loads-in-m1-and-m2-mesh-shaders): flat distant trees (`ac2f3feb11427426`, `f85bb2e8d78b864c`) and cream flower tips (`4c7d6be5a7717c8d`) in Hyrule Field on M1/M2 Macs ([issue #3524](https://github.com/seedds/nxnative/issues/3524)); Slot B is now allocated before Slot A and raw load coalescing is skipped on native Ampere task/mesh stages. Offline `applegpu_g14s`/`g16s` checks pass; M1/M2 gameplay retest open.
- [The GPU idles with the next command buffer already committed](../../../docs/reference/frame-rate.md#the-gpu-idles-with-the-next-command-buffer-already-committed): the 25-40 ms frames.
- [The uniform copy thread's hand-off convoys on its mutex](../../../docs/reference/frame-rate.md#the-uniform-copy-threads-hand-off-convoys-on-its-mutex): resolved. On one host build (M4 Pro) the replay thread spent half its busy samples in `ubc_wait`, 221-333k instructions a draw and 23-57 ms of submit CPU a frame against 38.9k and 7.1 ms with `DM_NVN_UB_COPY_THREAD=0`; about 35 shadows a frame that `um_overlay` writes into are now copied on the submit thread (PR #2078).
- [The 30 Hz display link in fullscreen on a fixed-rate screen](../../../docs/reference/frame-rate.md#the-30-hz-display-link-in-fullscreen-on-a-fixed-rate-screen): 66.7 ms frames at a 30 fps cap in fullscreen on a MacBook Air M4, with the frame-delta change that applies the cap.
- [Presents miss their target in fixed-rate external fullscreen](../../../docs/reference/frame-rate.md#presents-miss-their-target-in-fixed-rate-external-fullscreen): `DM_PRESENT_QUEUE=auto` (macOS default; `0` on iOS; `0`/`1`/`ab` overrides) now automatically uses `g_pq4` in NVN external opaque fullscreen, resolving both the LG TV 30 fps drops (M5 Max, 5/5 `cfdb5e3b` A/B pairs) and the Mi Monitor stutter (M5 Pro, 22/22 `e693bb89` A/B pairs, `20.2% → 0.0%` > 25 ms, `53 → 60 fps`, unchanged enqueue-to-screen) while skipping Vulkan/GL external producers and freeing `g_pring` on exit. Open: Mi Monitor with `DM_PRESENT_SNAP=1`, M5 MacBook Air built-in fixed-60 Hz retest with `DM_PRESENT_QUEUE=1`, and iOS/8 GB A/B; the +1-refresh external residual is isolated to macOS direct scanout plus `CAMetalLayer`'s 3-drawable cap.
- [Pool tables and readback buffers made anew each frame](../../../docs/reference/memory.md#pool-tables-and-readback-buffers-made-anew-each-frame): about 1,500 residency changes per 300 frames.
- [Pool tables patched instead of built whole](../../../docs/reference/nvn-objects.md#pool-tables-patched-instead-of-built-whole): the game registers something between most of its draws, its streamed textures map and unmap virtual pool runs dozens of times a second, finalized descriptors stay registered and textures take over each other's storage; each of these walked the 33,025-entry texture table again, about 53 s of a seven-minute walk.
- [Pool shaders taken as depth readers](../../../docs/reference/rendering.md#pool-shaders-taken-as-depth-readers): about 80 extra passes a frame, and half the frames over budget.
- [A pipeline archive on an external drive is read into memory](../../../docs/reference/memory.md#a-pipeline-archive-on-an-external-drive-is-read-into-memory): 3.5 GB of swapped memory, now mapped.
- [A texture in a sparse pool came out CPU-written at its first use](../../../docs/reference/memory.md#a-texture-in-a-sparse-pool-came-out-cpu-written-at-its-first-use): found by the unit test, on this profile's `tex_dirty_upload`.
- [Textures made for GPU use kept from their CPU rewrites](../../../docs/reference/nvn-objects.md#textures-made-for-gpu-use-kept-from-their-cpu-rewrites): the terrain tiles' height, blend and hole maps rewritten as tile slots are reused; flat blue holes in the ground after an hour of play.
- [`EventFd` needs no network](../../../docs/reference/services.md#eventfd-needs-no-network)
- [Virtual audio input streams](../../../docs/reference/audio.md#virtual-audio-input-streams-sdk-2122): enable Microphone in the Mac launcher and use the game’s Ocarina Mic Input setting for humming or playing an instrument; `DM_MIC_GAIN` now defaults to `1` so laptop ambient noise does not block Humming mode's end-of-phrase silence detector (physical MacBook mic and USB reconnect retests open).
- [Late audio producer wakeups despite fast rendering](../../../docs/reference/audio.md#late-audio-producer-wakeups-despite-fast-rendering): host scheduling fix for static with output underruns ([issue #3059](https://github.com/seedds/nxnative/issues/3059)); the reporter's M4 A/B reached zero underruns on speakers and AirPods. iOS device and power validation remain open.
- [`nn::ndve`'s movie enhancement file](../../../docs/reference/shaders.md#nnndves-movie-enhancement-file)
- [Task and mesh shaders in BNSH, and indirect mesh draws](../../../docs/reference/shaders.md#task-and-mesh-shaders-in-bnsh-and-indirect-mesh-draws)
- [Indirect task / mesh draws on the encode thread](../../../docs/reference/rendering.md#indirect-task--mesh-draws-on-the-encode-thread): the iOS app aborted when a save loaded.
- [Mesh draws with no task shader above 1024 workgroups](../../../docs/reference/rendering.md#mesh-draws-with-no-task-shader-above-1024-workgroups): GPU page faults 30-40 s after a save loaded (issue #1326), from foliage mesh draws of up to 1,771 workgroups.
- [F2IP](../../../docs/reference/shaders.md#f2ip)
- [A pixel shader's depth after a partly written target](../../../docs/reference/shaders.md#a-pixel-shaders-depth-after-a-partly-written-target): 46 depth-writing pixel shaders read their depth from the wrong register, agl_common's depth pass among them.
- [An HMMA outside a chain overwrote the chain's accumulator](../../../docs/reference/shaders.md#an-hmma-outside-a-chain-overwrote-the-chains-accumulator): dotted rows across fog and light in play.
- [HMMA rounds its f16 accumulator once per 8 products](../../../docs/reference/shaders.md#hmma-rounds-its-f16-accumulator-once-per-8-products): resolved, its NDSR upscaler and NDVE movie network were a few f16 steps off the console in about half of each HMMA's outputs (nothing visible).
- [The NDVE movie network by the host](../../../docs/reference/shaders.md#the-ndve-movie-network-by-the-host): the title and movies' network as the host's kernels, bound to nn::ndve's model (on by default; `DM_NDVE_ENGINE=check` compares it with the game's in the run).
- [An interrupted compute compile broke the NDVE sequence](../../../docs/reference/shaders.md#an-interrupted-compute-compile-broke-the-ndve-sequence): fixed in the host. On an M2 MacBook Air the opening movie showed green striped blocks after the compiler service died (issue #2920). On an M4 Pro with macOS 27.2.1, NDVE stayed active through the `title-movie` route and the captured frames showed no stripes.
- [LDSM reads rows other lanes stored](../../../docs/reference/shaders.md#ldsm-reads-rows-other-lanes-stored): white blotches over Kokiri Forest through agl's upscaler on an M4 Pro.
- [A shader that writes a whole frame through raw global memory](../../../docs/reference/frame-rate.md#a-shader-that-writes-a-whole-frame-through-raw-global-memory)
- [Stage memory byte stores through a compare-and-swap loop](../../../docs/reference/shaders.md#stage-memory-byte-stores-through-a-compare-and-swap-loop): 515 shaders, the foliage mesh shaders among them; pull request #1503 measured the foliage pass at 8.3-8.6 ms on an M3 Pro with the loop, while on an M6 the loop, the store and AND / OR measure the same.
- [Memory pools nothing gave an address to stay out of the raw pool table](../../../docs/reference/memory.md#memory-pools-nothing-gave-an-address-to-stay-out-of-the-raw-pool-table)
- [Shaders report which textures they read through a pool](../../../docs/reference/memory.md#shaders-report-which-textures-they-read-through-a-pool)
- [Repeated GPU out-of-memory failures end the game](../../../docs/reference/memory.md#repeated-gpu-out-of-memory-failures-end-the-game)
- [Upload staging keeps its largest blocks after a load](../../../docs/reference/memory.md#upload-staging-keeps-its-largest-blocks-after-a-load).
- [Large render targets over-allocate recycled heaps](../../../docs/reference/memory.md#large-render-targets-over-allocate-recycled-heaps), [a full colour texture grew the shared zero buffer](../../../docs/reference/memory.md#a-full-colour-texture-grew-the-shared-zero-buffer), and [guest texture source buffers accumulate within an upload batch](../../../docs/reference/memory.md#guest-texture-source-buffers-accumulate-within-an-upload-batch). The isolated iPhone comparisons are open.
- [Pools that hold shader code made resident to key the shaders](../../../docs/reference/memory.md#pools-that-hold-shader-code-made-resident-to-key-the-shaders): first reported here (222 pools, 334 MB on a build with other changes); on main the raw pool table makes those pools resident anyway (4,276 resident pools before the fix, 4,277 after, on the village walk).
- [Guest files keep the blocks of memory the game gave back](../../../docs/reference/memory.md#guest-files-keep-the-blocks-of-memory-the-game-gave-back): the iPad stopped at 5.0 GB free with 6.6 GB of guest files.
- [A GPU whose access macOS revoked stops the game](../../../docs/reference/rendering.md#a-gpu-whose-access-macos-revoked-stops-the-game): after a GPU hang or page faults (issue #1326), nothing was drawn for about 70 s before the game aborted, and in full screen WindowServer's watchdog killed it.
- [A texture ID with no texture kept its cached view](../../../docs/reference/rendering.md#a-texture-id-with-no-texture-kept-its-cached-view): the page faults at f3,677 and f4,851 with the render-target reclaim on.
- [Compute pipelines compiled at first use](../../../docs/reference/shaders.md#compute-pipelines-compiled-at-first-use): the offline archive holds a compute pipeline for each of the 4,125 compute shaders (480 MB, 204 s on an `applegpu_g18g` Mac). From `save_ref` to the village with an empty prewarm list, all 103 compute pipelines came from it and none were built. PR #1522 measured what that saves with the Metal cache cold: 195 s of pipelines on the submit thread before, 155 s of it in the title movie's twelve kernels.
- [Compute pipelines outside the bundled archive built at every start](../../../docs/reference/shaders.md#compute-pipelines-outside-the-bundled-archive-built-at-every-start): without the bundle, the first start's flushes wrote 88 compute pipelines into the device's archive, and the second start took 88 from it.
- [Every start after play captures the whole pipeline archive again](../../../docs/reference/rendering.md#every-start-after-play-captures-the-whole-pipeline-archive-again): 9 files of play beside a compaction's 5 made the next start capture 8,543 bases again, 713 s before the first frame on an M4 with 16 GB; by tier, 23.6 s (the 262 bases new to the list) and 2.4 s after.
- [Metal's archiver store filled by one flush period](../../../docs/reference/rendering.md#metals-archiver-store-filled-by-one-flush-period): a compacting prewarm of 40,000 rows filled the archiver's store, Kakariko drawn without 1,502 pipelines (PR #1735).
- [An archive period written after the compiler service died](../../../docs/reference/rendering.md#an-archive-period-written-after-the-compiler-service-died): resolved in the host (2026-11-16). A period written after compiler-service death made later starts abort in archive lookup (`meshFunction must not be nil`); previously poisoned files still need separate recovery. The compiler trigger and its chain workaround are recorded in the next entry.
- [A noinline raw lookup crashes the M1 and M2 mesh compiler](../../../docs/reference/shaders.md#a-noinline-raw-lookup-crashes-the-m1-and-m2-mesh-compiler): current chain workaround for the later M1/M2 reports in #2825 and #2911. Final mesh searches stay inline; other stages keep the optimization. [Validation and remaining checks](#mesh-compiler-workaround-validation).
- [A cold start leaves a file per timer flush, and the next start compacts them all](../../../docs/reference/rendering.md#a-cold-start-leaves-a-file-per-timer-flush-and-the-next-start-compacts-them-all): a cold start wrote 80 run files and the next start captured 8,859 pipelines again, 762 s before the first frame on an M4 with 16 GB; with the change 5 files, and 3.3 s (issue #1747).
- [Archive lookups asked every file, so a few files made a start compile every base again](../../../docs/reference/rendering.md#archive-lookups-asked-every-file-so-a-few-files-made-a-start-compile-every-base-again): 9 files of play beside a compaction's 5 made the next start capture 8,543 bases again, 713 s before the first frame (PR #1880); an index beside each file makes a lookup ask one file whatever the number of files.
- [Texture IDs of one storage share one packaged texture](../../../docs/reference/nvn-objects.md#texture-ids-of-one-storage-share-one-packaged-texture)
- [A write missed while opening shared pool pages](../../../docs/reference/nvn-objects.md#a-write-missed-while-opening-shared-pool-pages): a tracker race reproduced with synthetic memory while investigating issue #2086. The race is fixed; it reaches only host pages two pools share, so it does not by itself explain that issue's stale terrain map (about 33 pages), whose cause is open.
- [A texture shared by its packaged texture's serials left the residency set with one of them](../../../docs/reference/nvn-objects.md#a-texture-shared-by-its-packaged-textures-serials-left-the-residency-set-with-one-of-them): GPU page faults 15-45 minutes into play (issue #1326), on 260x260 terrain tiles made GPU textures at the GPU's first write.
- [Finalizing a copy of a texture object](../../../docs/reference/nvn-objects.md#finalizing-a-copy-of-a-texture-object)
- [Dynamic resolution that never moves, and draw passes that wait for each other](../../../docs/reference/frame-rate.md#dynamic-resolution-that-never-moves-and-draw-passes-that-wait-for-each-other)
- [Dynamic resolution at its floor while the GPU has time to spare](../../../docs/reference/frame-rate.md#dynamic-resolution-at-its-floor-while-the-gpu-has-time-to-spare): a stale frame-start timestamp, and event waits that idled the GPU
- [A full table of running GPU writes ends passes for nothing](../../../docs/reference/frame-rate.md#a-full-table-of-running-gpu-writes-ends-passes-for-nothing)
- [Float atomics in storage memory](../../../docs/reference/shaders.md#float-atomics-in-storage-memory)
- [Uniform float atomic adds crash Apple's AGX3 compiler](../../../docs/reference/shaders.md#uniform-float-atomic-adds-crash-apples-agx3-compiler): compute shader `278f48371bcf0d58_b` crashed `MTLCompilerService` on M5 / M5 Pro (`applegpu_g17g`/`g17s`, macOS 26.6.2) in [#2825](https://github.com/seedds/nxnative/issues/2825); reproduced offline down to `%175` and worked around in `float_add_msl` via `dm_atomic_add_f32` (16/16 offline macOS/iOS targets pass; affected-M5 runtime retest open).
- [textureGatherOffsets and a loop over its offsets](../../../docs/reference/shaders.md#texturegatheroffsets-and-a-loop-over-its-offsets)
- [Runtime per-texel gathers wrap wide offsets on Metal](../../../docs/reference/shaders.md#runtime-per-texel-gathers-wrap-wide-offsets-on-metal): `55fcda025feae496` and `ce8270569d33a7af` compute offsets in 0…19. In `d17eefaff4f0bc23`, each runtime gather is guarded by the predicate that loads its packed offsets, which are literals in -4…4.
- [Image atomics on a 32-bit colour texture](../../../docs/reference/shaders.md#image-atomics-on-a-32-bit-colour-texture)
- [A host's own store in a fragment shader moves its depth test](../../../docs/reference/frame-rate.md#a-hosts-own-store-in-a-fragment-shader-moves-its-depth-test)
- [Dead-code removal dropped a coordinate of a multi-output instruction](../../../docs/reference/shaders.md#dead-code-removal-dropped-a-coordinate-of-a-multi-output-instruction)
- [Mesh stage memory reserves the primitive index bytes for every primitive block](../../../docs/reference/shaders.md#mesh-stage-memory-reserves-the-primitive-index-bytes-for-every-primitive-block): the white blotches over Kokiri Forest's foliage and ground (light tiles drawn with corrupt triangles).
- [Mesh attributes: every vertex block before the primitive blocks](../../../docs/reference/shaders.md#mesh-attributes-every-vertex-block-before-the-primitive-blocks): the Poe Sisters and Phantom Ganon paintings' per-primitive colours (pull request #1590), and the point size of the 5 point mesh shaders.
- [One command allocator for each of a frame's submissions](../../../docs/reference/frame-rate.md#one-command-allocator-for-each-of-a-frames-submissions): reported from two iPhones, where the submit thread waited for the GPU up to 17 times a frame with the pool of 8 in flight (PR #2090); a frame's submissions now share an allocator. Open: no run of the game with it yet.
- [The alias flush on every encoder's end barrier](../../../docs/reference/frame-rate.md#the-alias-flush-on-every-encoders-end-barrier): the main submission's 8 command allocators at 36-80 MB each and 6-15 ms a frame in scenes of about 150 passes before main's Ocarina fixes; on main at 2eb71820, CPU-visible Metal memory 392 → 298 MB and no measurable frame-time change (M3 Pro, 18 GB).
- [Live resolution variants share physical image storage](../../../docs/reference/rendering.md#live-resolution-variants-share-physical-image-storage): the dynamic-resolution depth buffer (`COMPRESSIBLE` alone) kept 15-16 live sizes at one offset, 14.5 MB each, as separate Metal textures (GPU allocation 7,710 → 7,520 MB in Kokiri Forest before main's Ocarina fixes; the 17 sizes still form on main at 2eb71820, where all Depth32Float textures take 225 MB with them shared).
- [A resolution family member reads another size's compressed blocks as garbage](../../../docs/reference/rendering.md#a-resolution-family-member-reads-another-sizes-compressed-blocks-as-garbage): resolved follow-up ([issue #3301](https://github.com/seedds/nxnative/issues/3301), [PR #3331](https://github.com/seedds/nxnative/pull/3331)). Matched-resource bisect isolated `4015ce2c0`: unbounded `NvImageHeap.pool_sers` growth overflowed `SER_LOG` (`not: too many`) into 2–3.5 whole texture-pool rebuilds/frame by frame 3,000–4,800, and per-bind `fam_owner` ObjC lookups added steady-state submit CPU; pruning unregistered serials in `fam_track_pool_serial` (`930aa5971`) and `fam_set_valid`, plus caching `view_fam`/`view_fam_wh` on `treg_t` (`cde54c161`), kept `built=0.00`, `not: too many = 0` and `resized 6` through 9,000 Hyrule Field frames on M4 Pro while cutting submit CPU from `139.4 M` (`main`) / `80.7–81.9 M` (PR #3331 alone) to `73.7–74.7 M` instr/frame. Reporters' M2 Max gameplay retests remain open.
- [Render targets that move with the dynamic resolution get new Metal memory each time](../../../docs/reference/rendering.md#render-targets-that-move-with-the-dynamic-resolution-get-new-metal-memory-each-time): the targets in the 305 MB pool, recycled since #1831.
- [Pixel shader inputs the mesh shader does not write](../../../docs/reference/shaders.md#pixel-shader-inputs-the-mesh-shader-does-not-write): the foliage point meshes' pipelines (pixel shaders reading generic attribute 5 that no mesh output writes).
- [Mesh outputs as wide as their pixel shaders read](../../../docs/reference/shaders.md#mesh-outputs-as-wide-as-their-pixel-shaders-read): the foliage mesh `626fbf48041cb82b`, padded to 35,840 bytes of mesh output, past Metal's 32 KB.
- [AV1 movies stop an M1 iPad with SIGILL in dav1d](../../../docs/reference/movies.md#av1-movies-stop-an-m1-ipad-with-sigill-in-dav1d): the title movie on an M1 iPad Pro.
- [`nn::codec` packets decoded inside the submission](../../../docs/reference/movies.md#nncodec-packets-decoded-inside-the-submission): resolved, movies stuttering at a steady 60 fps; its player feeds the decoder and gives the shown pictures back on one thread.
- [VideoToolbox session invalidation consumes the rest of a movie](../../../docs/reference/movies.md#videotoolbox-session-invalidation-consumes-the-rest-of-a-movie): reproduced on iPhone 18 Pro Max, iOS 27.2, installed build `34ada0283e7d`: a full background/foreground round trip during the opening gave `-12903`, then end of stream after 840 pictures despite 9,255 decoded packets. The host restores the decoder's reference state from compressed input for every game, without a profile key or skipped pictures. Candidate H.264/AV1 codec and worker tests passed on this phone in the synthetic Decoder Check app. Open: full-game movie/narration synchronization after recovery; a panel-only inactive/active transition passed in the same baseline run.
- [dav1d decoded one frame at a time](../../../docs/reference/movies.md#dav1d-decoded-one-frame-at-a-time): resolved, the title movie's heavy packets on an M2 Pro; and the drain that must go to its end.
- [A player limited to one picture a frame falls behind its sound](../../../docs/reference/movies.md#a-player-limited-to-one-picture-a-frame-falls-behind-its-sound): resolved for frames of two vsyncs, the opening's silent scenes; a cut in its movie player's constructor.
- [A movie's frame counts frames drawn, not pictures](../../../docs/reference/movies.md#a-movies-frame-counts-frames-drawn-not-pictures): resolved, the opening's subtitles, voice lines and logo behind the picture once it took two pictures a frame; a cut in the movie's two draws.
- [`devicectl` copies a large RomFS image through the Mac's memory](../../../docs/reference/packing.md#devicectl-copies-a-large-romfs-image-through-the-macs-memory): the 26.2 GB image's pushes to an iPad filled a 16 GB Mac's swap and failed; now sent over AFC.
- [`devicectl`'s `--remove-existing-content` empties the app's whole container](../../../docs/reference/packing.md#devicectls---remove-existing-content-empties-the-apps-whole-container): the first complete copy of the image, deleted by the DLC step after it.
- [Mac menu bar over the fullscreen game](../../../docs/reference/services.md#mac-menu-bar-over-the-fullscreen-game).
- [Pro Controller rumble through its rumble report](../../../docs/reference/services.md#pro-controller-rumble-through-its-rumble-report): resolved ([PR #2607](https://github.com/seedds/nxnative/pull/2607), [issue #2804](https://github.com/seedds/nxnative/issues/2804), [PR #2787](https://github.com/seedds/nxnative/pull/2787)). Switch-mode pads (8BitDo, GameSir Nova, XTRE041) stayed silent under Core Haptics and a genuine Switch Pro Controller lost stereo and dual-band HD rumble; the Mac host now drives `057E:2009` controllers through report `0x10` via `pad_jc1.h` (49 bytes over Bluetooth, 64 bytes over USB, 15 ms peak-hold pacing and 30 ms refresh). Hardware retest of the unified route remains open.
- [Rumble strength for games written for the Switch 2's actuators](../../../docs/reference/services.md#rumble-strength-for-games-written-for-the-switch-2s-actuators): resolved for a genuine Pro Controller on its rumble report ([issue #2148](https://github.com/seedds/nxnative/issues/2148)). The game authors hits and swings at 0.02-0.07 over about 60 ms and its charged spin attack at 0.23; a genuine Pro Controller felt right at `DM_RUMBLE_GAIN=12`, above the old top of 3. Rumble strength now goes to 16. Open: controllers with rotating motors, Xbox, DualShock 4 and iOS controllers.
- [An 8BitDo Ultimate 2 Wireless with no rumble on the Mac](../../../docs/reference/services.md#an-8bitdo-ultimate-2-wireless-with-no-rumble-on-the-mac): resolved ([PR #2763](https://github.com/seedds/nxnative/pull/2763)). Over Bluetooth LE GameController reports zero haptics localities for `2DC8:6012`; the Mac host now drives it through HID output report `0x05` using the linear `0.85/0.15` dual-ERM band split, 20 ms peak-hold pacing and 50 ms refresh. Hardware retest of the revised linear route remains open.
- [Stadia controller with no rumble on the Mac](../../../docs/reference/services.md#stadia-controller-with-no-rumble-on-the-mac): resolved ([PR #1819](https://github.com/seedds/nxnative/pull/1819)). GameController reports zero haptics localities for a Stadia Controller rev. A (`18D1:9400`); the Mac host now drives it through the shared dual-ERM HID output report `0x05` route (16-bit LE motor levels, 20 ms peak-hold pacing, three zero stops over Bluetooth LE and `DM_RUMBLE_LOG=1` transition tracing). Hardware retest of the revised paced/multi-stop route over USB and Bluetooth LE remains open.
- [8BitDo Ultimate 2 Wireless over Bluetooth has no motion on the Mac](../../../docs/reference/services.md#8bitdo-ultimate-2-wireless-over-bluetooth-has-no-motion-on-the-mac): resolved ([issue #2997](https://github.com/seedds/nxnative/issues/2997)). GameController exposes no `GCMotion` for `2DC8:6012`; `motion_pro_mac.h` now decodes firmware 1.03+'s passive 34-byte input report `0x01` in the shared passive HID model table. Hardware retest of the unified route on the reporter's controller remains open.
- [The driver wires memory tens of thousands of times a second with residency sets on the queues](../../../docs/reference/frame-rate.md#the-driver-wires-memory-tens-of-thousands-of-times-a-second-with-residency-sets-on-the-queues): resolved by naming the residency sets on each command buffer; the driver's cause is open. 0 of 20 launches in the state on a 16 GB M4 and 0 of 4 on a 16 GB M2, against 10 of 20 and 5 of 5.
- [Subgroup inputs passed by reference to out-of-line helpers read one lane's value](../../../docs/reference/shaders.md#subgroup-inputs-passed-by-reference-to-out-of-line-helpers-read-one-lanes-value). The scan helpers of the subgroup workaround gave every lane one prefix sum, and the GPU hung or faulted after a save loaded.
- [Purple band flickers in native fullscreen on mirrored HDMI displays](../../../docs/reference/rendering.md#purple-band-flickers-in-native-fullscreen-on-mirrored-hdmi-displays): Mac host scopes `CAMetalLayer.opaque = NO` to native fullscreen on mirrored displays (`DM_MAC_COMPOSITED=1|0` overrides) and clamps present output alpha to `1.0` ([issue #1821](https://github.com/seedds/nxnative/issues/1821)); physical mirrored-HDMI retest of automatic detection open.
- [Writes into an uncompressed alias of another format](../../../docs/reference/rendering.md#writes-into-an-uncompressed-alias-of-another-format): version 1.0.0 (v0) drew a black 3D world under a working HUD because its NDSR upscaler writes `R8` (4W×H) over `RGBA8` (W×H) and `R32UI` over `RGB9E5` ([PR #3318](https://github.com/seedds/nxnative/pull/3318)). Resolved with demand-driven copy-on-read uncompressed alias sync (`ua_*`), keeping compressed-partner selection separate and performing 0 alias copies in version 1.1.1 (`run_hyrule`, Apple M4 Pro; matched pass count 100 and render-target load `405.92 MB`). Open: runtime retest on version 1.0.0 with the demand-driven implementation.
- [Identical shader files repeated inside library images](../../../docs/reference/packing.md#identical-shader-files-repeated-inside-library-images): `b-13b3bdb97e7e.img` (`9.250 GiB`, `173,316` files) held `3.86%` duplicate bytes overall (`0.357 GiB`) and `4.20%` in the app subset (`0.199 GiB` of `4.732 GiB`); `publish_library`, `subset`, and repacks now preserve shared ranges from `cas-<chain>.db` and existing images.
- [A ballot under divergent control flow sees every lane (macOS 26)](../../../docs/reference/shaders.md#a-ballot-under-divergent-control-flow-sees-every-lane-macos-26): on M2 Max / macOS 26.7.3 (`DM_PSO_MTL4=0`, chain `3ed4ea8baaaa`, all 42,847 shaders rebuilt fresh), leaving KK3 on by default caused scattered coloured lights and a black vertical geometry column, while `DM_NVN_METALWA=0` ran 21,300 frames clean ([issue #3405](https://github.com/seedds/nxnative/issues/3405)); 16 `FoliageShader.sharcb` compute shaders had `@_Z13dm_mwa_ballotbj` left out-of-line in AIR. `dm_mwa_ballot` is now `always_inline` and KK3 defaults off (`DM_NVN_METALWA=1` opts in); local M4 Pro / macOS 27.2.1 Hyrule Field and Castle Town runs with `DM_NVN_METALWA=1` were clean; macOS 26.7.3 / M2 Max retest with `DM_NVN_METALWA=1` remains open.
- [A depth texture drawn through a colour view](../../../docs/reference/rendering.md#a-depth-texture-drawn-through-a-colour-view): one historical `R` row with `cfmt[0] = 252` (`MTLPixelFormatDepth32Float`, `fb1ed54be1baced1_b` / `247836a7c2c52254_b`) imported into `pso_manifest.tsv` in `045c179f1` aborted iOS launch prewarm under `DM_PSO_MTL4=0` ([issue #3462](https://github.com/seedds/nxnative/issues/3462)); removed from `pso_manifest.tsv`, and the host, prewarm parser, and seed importer now guard against non-color-renderable colour attachments. iOS device retest under `DM_PSO_MTL4=0` remains open.
- [Unbounded iOS startup prewarm and copied-library prefetch exhaust memory and AGX's variant limit](../../../docs/reference/memory.md#unbounded-ios-startup-prewarm-and-copied-library-prefetch-exhaust-memory-and-agxs-variant-limit): 35,470–61,242 manifest rows on 12 GB iPhones (`DM_PSO_MTL4=0`) ran 137–360 s before frame 1, tripped `AGX: exceeded compiled variants footprint limit`, copied ~1.9–2.1 GB of `.metallib` data into `malloc`, and ended in jetsam OOM ([issue #3494](https://github.com/seedds/nxnative/issues/3494), [issue #3561](https://github.com/seedds/nxnative/issues/3561)); `DM_PSO_WARM_MAX` is exposed as the launcher's **Startup shader limit** setting (default `0` = no row cap so higher-memory devices such as iPad Pro M5 are not throttled, [issue #3625](https://github.com/seedds/nxnative/issues/3625)), while `pso_user.tsv`-first ordering and the headroom/OS-pressure early-stop guard run on every live launch regardless of `DM_PSO_WARM_MAX`. On an iPhone Duo with the full 7.95 GB Xcode limit (`e99012d29eea+dirty`), the 25% (`~2.01 GB`) prewarm floor still stopped `No limit`/`30k`/`20k` at 17,487–19,999 rows (`2.03–2.25 GB` permanent compressed footprint) and all three OOMed during Castle Town / Temple of Time loads (`7,863–8,142 MB` resident while `critical` trims freed 0 MB of textures idle < 30 s), whereas `12k` (`1.51–1.65 GB` compressed) completed the full loop (`7.70 GB` peak, 73.9 ms total in-game compiles); `warm_budget_floor` now keeps up to a 7 GiB reserve (12.5% spend on <= 8 GiB iOS devices) and `critical`-pressure trims/sweeps use a 5 s idle texture cutoff (`PKG_IDLE_CRIT_DS`). Physical iPhone Duo retest with default `DM_PSO_WARM_MAX=0` remains open.
- [A route's screenshots compared different points of the game between two runs of one revision](../../../docs/reference/frame-rate.md#a-routes-screenshots-compared-different-points-of-the-game-between-two-runs-of-one-revision): this route's title screen moves its camera, so `shots 350,385` landed elsewhere on that path whenever startup prepare held frame 1 for minutes. Resolved: `scripts/regress.py` counts route seconds from the first presented frame with a separate startup cap ([issue #3513](https://github.com/seedds/nxnative/issues/3513)).
- [A capture lists each large memory pool whole and stores large regions sparsely](../../../docs/reference/nvn-objects.md#a-capture-lists-each-large-memory-pool-whole-and-stores-large-regions-sparsely): frame-600 replay with `DM_NVN_GMEM_RES=0` refused 1,025 pointers in untouched parts of chunked `g_big` pools ([PR #1574](https://github.com/seedds/nxnative/pull/1574)); `cap_pools` now lists `g_big` whole and large regions stream non-zero 4 KiB blocks in bounded 16 MiB `CAP_RSPA` chunks. Live frame-600 footprint re-measurement remains open.
- [A 3D texture in a 2D array slot binds the zero 2D array](../../../docs/reference/rendering.md#a-3d-texture-in-a-2d-array-slot-binds-the-zero-2d-array): UI merge shaders leaving a 3D volume in slot 7 declared as `texture2d_array` ([PR #2311](https://github.com/seedds/nxnative/pull/2311)); single-slot `tex_fit` binds a typed zero 2D array with an informational log, and handle-array callers use pure `tex_fit_view`. UI transition recheck on current `main` and Switch sampling behaviour remain open.
- [Program switches, task/mesh draws, bindless pool patching, and serial-note overflow](../../../docs/reference/frame-rate.md#program-switches-taskmesh-draws-bindless-pool-patching-and-serial-note-overflow): resolved ([PR #3554](https://github.com/seedds/nxnative/pull/3554)).
- [An unbound uniform slot reads the zero bank](../../../docs/reference/rendering.md#an-unbound-uniform-slot-reads-the-zero-bank): `stage 5 cb3` (or `cb2`) of the foliage compute shader `a039399e6336de1b` at a save's load; the report is now once per shader, stage, slot and reason instead of once a run.


## TonTon Mac integration (2026-11-17)

Validated locally on the Apple M5 Max Mac: v131072, main build
`e0f3ccfaf50065ae4ea01eb5aeb13b1a`. The ninja8170 `4k-hdr-temporal`
branch at `30eb9960` and preset recipes at `532cf2da` were reused.
The self-contained Mac packer checks the build ID and WINDOW_SIZE fixup,
generates overlays from the player's own RomFS, validates original values
and reads edits back. Defaults load after player choices; bundle-relative
overlay paths survive moving the app. HDR remains off by default.

Isolated copies of the player save reached the first controllable forest
scene using both SDR and HDR, with 2560x1440 scene rendering and 3840x2160
MetalFX temporal output, camera motion, depth, jitter and reactive mask
active. Last 1800 SDR frames averaged 16.871 ms, median 16.669 ms;
HDR averaged 16.861 ms, median 16.662 ms (p95 16.806 ms). These short
scene tests do not establish performance in every fight or area. Source
save content hashes stayed unchanged. Physical display remained 120 Hz.

GPU tests: temporal scaler 2165 checks passed; HDR present/crop, VI HDR,
window-size and extra heap probes passed. The temporal pan test compares
reconstructed motion with its measured exact-vector reference on this
GPU, rather than assuming another GPU's absolute error.

Full five-game `scripts/regress.py check` is pending: this machine has no
configured harness root or matching NSP/game-build directory. The two
pre-existing Arceus frame-generation settings tests still fail on the
unchanged settings table (the tested rows are absent in base main).
Protected Fate shader caches, saves and the installed Hyrule Warriors
app are excluded from this installation.

Pre-push validation: 61 focused Python tests and the version-gated preset
packaging check passed. Python lint/type diagnostics were compared with a
clean worktree at `47c64627`: no new findings (the full ratchet already
fails on that base). Both Arceus settings failures also reproduce on the
clean base. C compilation-database generation passed; clang-tidy was not
available on this Mac, so the C lint ratchet remains unchecked.

## Merged runtime on M2 iPadOS 16.1

Build 60.470 combines the `2caac44f` upstream merge with the retained
classic title renderer and its matching `70fa6008c58d` shader chain. It
loaded the existing 10:29 save through an isolated session directory.
Link descended the treehouse ladder, passed through the village and creek,
and returned to the treehouse side. Input and the sampled foliage and water
views worked. The process stayed alive, the renderer reported no GPU
address error, and the original save and installed game fingerprints
matched after the run.

The 18,219-frame route sample includes stops and dialogue. It averaged
23.74 fps, with a 55.13 ms 95th-percentile frame time. On the footpath,
queue 1 node 22 was the longest contributor to all five captured slow
submission waits. Physical submission 497060 took 23.38 ms of CPU time
for 827 draws, including 13.61 ms encoding arguments and 8.18 ms within
that time declaring texture residency. The fence was published after
37.77 ms, with another 6.67 ms until GPU completion. Combining the existing
dirty-interval, lazy-allocator and exact-fragment-pool options measured
20.89 fps, with 21.00 and 20.92 fps in the controls on the same view.

The same view also exposed a synchronous depth readback in queue 1 node 6.
Six of 150 sampled physical submissions recorded that wait, at 2.55–4.22 ms.
The 960×540 pass capture included both foliage geometry stages. Restoring
the verified GPU indirect foliage configuration left both stages active
and recorded zero blocking color or depth readbacks in 100 sampled
submissions. The same footpath view averaged 22.74 fps with a 48.78 ms
95th-percentile frame time. Stable 30 fps at 540p remains open.

Build 60.474 tested exact texture residency for sixteen fragment programs.
The renderer checked both compiled entry points and matched the shader and
reflection digests before using the narrower set. The warm treehouse run
measured 24.80 fps with exact residency enabled and 24.80 and 25.01 fps in
the controls. The sampled declaration of 5,771 indirect textures was gone
when enabled. The exact runs recorded 1.22–1.44 ms declaring residency in
queue 1 node 22, compared with 2.14–2.25 ms in the captured controls. In one
slow sample node 20 occupied 10.22 ms of wall time and used 3.91 ms of CPU
time. A separate sample of 100 physical submissions contained both foliage
stages and recorded no blocking depth or color readback.
The 12,422-frame village circuit with exact residency enabled averaged
23.66 fps at a 55.21 ms 95th percentile. Movement, dialogue and creek
rendering worked. The committed save and game-image fingerprints matched
with no Metal command-buffer error.
On a separate heavy-footpath capture, physical submission 613649 of
queue 1 node 20 contained 480×270 and 60×34 offscreen passes. Its GPU
span was 0.50 ms and its replay span was 5.93 ms, with zero blocking
foliage readback recorded for that submission.

Build 60.476 tested using the same proof before constructing a texture
table, with at most four extra table allocations per frame and with the
original descriptor path as the fallback. The warmed treehouse table
trial averaged 24.73 fps, matching the restored control. The 95th-percentile
frame times were 45.17 and 44.96 ms. Of three slow submissions with the
option active, one queue 1 node 22 spent 0.05 ms in table work and another
spent 2.81 ms. A third spent 7.74 ms replaying render-target and clear
commands, separate from its 2.14 ms of table work. The new path remained
off after the comparison.
The live submission cadence comparison stayed between 24.15 and
24.71 fps. Stack sampling placed repeated `vm_read_overwrite` calls below
material-index reads and render-target texture resolution. The local
classic renderer now skips attachment resolution for the preliminary
scissor check when the rectangle contains the target origin. Its clipping
comparison and iPadOS 16.1 build passed, and the device timing for this
change remains open.

Build 60.480 measured 26.70 fps on the same treehouse view at 960×540,
with a 42.33 ms 95th-percentile frame time over 486 frames. The preceding
60.476 control averaged 23.94 fps, with a 47.77 ms 95th percentile over
446 frames. The candidate used guarded mapped reads and preclassified
shader bindings in the classic renderer. Of 530 replay stack samples
after the change, the Mach trap stacks no longer led to material-index
or attachment-pool-header reads. In one remaining slow capture, queue 1
node 22 spent 14.52 ms on the CPU for 563 draws. Texture table work was
6.72 ms and argument encoding was 4.04 ms. Material and pool-header reads
together took 0.11 ms. Several 240-frame samples recorded roughly 180–210
dirty-descriptor interval rebuilds and 1.1–1.3 million inspected candidates.
The 10,835-frame circuit, including dialogue and stops, averaged 24.06 fps
with a 52.64 ms 95th percentile. A continuous creek-approach segment
averaged 22.68 fps. On the return footpath, five slow queue 1 node 22
captures used 14.27–16.80 ms of CPU time. Argument encoding took
7.58–9.02 ms, including 3.75–4.36 ms declaring texture residency.
The normal GPU samples in that view captured 960×540 scene passes and
14.38–14.68 ms of GPU work in node 22, with zero blocking color or depth
readbacks in the sampled submissions. The renderer logged no GPU address
error, and the original save and installed game fingerprints matched.

Two fragment programs, `7f846afab2207192` and `9f36b8ee91e736c6`, accounted
for declarations of about 6,000 textures each. The compiled programs
restrict their possible material indices to two and six accesses,
respectively. The cumulative local renderer uses this proof only after
verifying the loaded library and reflection and resolving readable input
words. It retains the existing descriptor tables and broad declaration
when a proof cannot be resolved. It also returns a previously invalidated
descriptor to the dirty interval index after checking that the valid
upload still watches the same page range.

Build 60.484 admitted the bounded proof 8,113 times in its first 8,192
attempts in the village. The matched treehouse view averaged 26.44 fps
(42.64 ms at the 95th percentile). The separate circuit with movement,
dialogue, creek swimming and a return to the treehouse side averaged
24.44 fps over 8,612 frames, with a 53.31 ms 95th percentile. The original
save and game image fingerprints matched and no Metal command-buffer error
occurred. Device telemetry attributed roughly 150 rebuilds per 240 frames
to the growing retry set. A subsequent local build can add or move a
verified descriptor watch without sorting the entire base index.

Build 60.486 tested adding and moving watches in a second index. It
reduced full index rebuilds to 31–41 per 240 frames in two warmed windows,
but checked roughly 1.5 million candidates in each window. The matched
treehouse run averaged 25.30 fps with a 45.96 ms 95th percentile, slower
than the 60.484 comparison. The next local revision restores the smaller
candidate set and reuses sort order solely for records whose freshly
verified ID and page range match. A 120-case comparison checked the
published index against rebuilding and independently sorting all records.

Build 60.490 reused the address order of 863,907 intervals and sorted 977
changed intervals in one 240-frame sample. The matched treehouse control
averaged 26.51 fps over 485 frames, with a 43.56 ms 95th percentile. At
an open path near Saria, 278 frames averaged 21.32 fps with a 56.56 ms
95th percentile. Four slow queue 1 node 22 submissions had 780–787 draws
and took 17.77–24.89 ms of CPU time. Argument encoding took 9.48–12.98 ms,
including 4.06–5.11 ms declaring residency. Texture-table work in these
samples took 1.14–2.28 ms. The subsequent candidate avoids verifying the
same immutable descriptor IDs repeatedly within one encoder and adds a
verified 96-byte light-record layout for the remaining large shadow table.

Build 60.492 ran at 26.73 fps on the matched treehouse view with a 43.50 ms
95th percentile. The full 9,504-frame circuit averaged 24.10 fps with a
52.49 ms 95th percentile. A continuous creek approach measured 24.26 fps.
Movement, dialogue, foliage and water worked, and the original save and
game-image fingerprints matched. Three later samples near the village
path measured 7.55–8.48 ms CPU and 14.94–15.26 ms GPU work in queue 1
node 22 for 356–365 draws, with zero blocking color or depth readbacks.
Replay sampling still placed `IOGPUResourceListAddResource` and
`MTLResourceListAddResource` at the top. Across those stacks, the raw NVN
address map had a second declaration path for buffers already tracked by
the ordinary binding path. The next local build shares the encoder's
resource access set for the two paths and keeps the complete raw map.

Facing into the village from Saria's path, 60.492 averaged 23.79 fps
over 434 frames, with a 49.86 ms 95th percentile. Five slow frame
receipts waited 22.10–24.36 ms before publication and 12.24–15.59 ms
after. Queue 1 node 22 processed 659–672 draws and took 12.82–14.32 ms
CPU, including 6.60–7.20 ms for arguments and 3.11–3.40 ms within that
for texture declarations. Three aligned GPU captures for the same view
recorded 17.20–17.49 ms of node 22 GPU work with zero blocking foliage
readback. The node's first pass began 1.51–1.95 ms after the last pass of
the preceding queue 5 node 20. Once node 22 started, its GPU segments
followed with gaps of roughly 0.02–0.04 ms. Across the full sampled
submissions, GPU pass timestamps covered 32.20–32.68 ms of activity.

Descriptor logging in this view identified `27a4ab655dce8200`,
`06391f2e8fb464d4` and `0e78a972eb6a45ef` declaring 6,070, 6,038 and
6,036 textures. Their 18 compiled variants access at most six, two and
two candidate indices respectively. The combined local candidate applies
the existing exact-residency mechanism to those verified base libraries
and reflections, with the full texture set still used when lookup fails.

Build 60.496 installed from a 3,880,238-byte program update and loaded the
same 10:29 save. The matched treehouse sample averaged 25.72 fps over
480 frames, with a 45.27 ms 95th-percentile frame time. The shared raw
buffer declaration path reused 28,564–48,339 entries in 240-frame windows
that still submitted 9.88–10.67 million entries. The extra scan has little
overlap to exploit. The next local candidate can retain the exact texture
proofs and restore the original single batch for raw pool buffers.
The 9,194-frame circuit, including dialogue and stops, averaged 24.14 fps
with a 54.02 ms 95th percentile. The continuous creek segment averaged
23.72 fps over 419 frames. Movement, dialogue, foliage and water worked,
and the original save and game-image fingerprints matched. The next
local build also retains descriptor ownership once per physical command
buffer and returns an argument arena's CPU view, GPU address and offset
together. Local tests covered collisions, two command completions, and
arena rollover and reuse after a fence.

Near Saria after the circuit, the broader camera view gave 22.39 fps
with a 52.33 ms 95th percentile. Five slow node 22 samples contained
697–703 draws. Argument encoding took 6.64–7.65 ms, of which 3.05–3.46 ms
was texture residency. Total replay ranged from 13.75–15.06 ms except
for one descriptor-table miss that raised it to 18.66 ms. The three new
fragment proofs resolved on 4,603/4,608, 1,023/1,024 and 5,099/5,120
attempts. In the same view two other fragment programs still declared
5,985 and 5,983 textures. Three aligned GPU traces measured 19.17–19.68 ms
of node 22 work and 34.47–34.99 ms of total GPU pass activity, with no
blocking color or depth readback. The first large 960×540 scene pass
spent about 3.0 ms in its vertex stage. A separate 128×128 draw pass in
node 2 spent 3.54–3.70 ms in fragments.

A diagnostic capture isolated two ordinary 960×540 draws of 52,356 and
53,646 elements in the heavy scene submission. Both used vertex program
`b1f06157308e3b22` with fragment program `560bba8ac990993d`. Their vertex
stages took 1.38 and 1.48 ms. The same capture isolated a separate
74-draw group whose vertex stage took 1.92 ms. These diagnostics split
selected draws for attribution and are kept separate from normal timings.
The next combined CPU build also carries proofs for `f5b8ae3386caee5d`,
whose material can reach two indices, and `e463cac4c0d5cd27`, whose depth
samples read only word zero of 96-byte light records in readonly storage 1.

Build 60.500 applied a 3,880,324-byte program update to the M2 test iPad.
The original save and game-image fingerprints matched. The treehouse
view from the 10:29 save averaged 26.36 fps over 484 frames, with a
43.86 ms 95th percentile and no GPU error in that window. A full circuit
at stable 30 fps remains open.

In the device-only 60.500 package, the launch glue required the
diagnostic controller and its isolated save directory even from the
ordinary library. After a fresh app launch, the library displayed
`The protected M2 test save is missing.` in the game log and returned to
the shelf before starting the guest. The checked-in framework builder
uses the standard launch glue, so rebuilding the same renderer removes
this dependency from ordinary game launches. The 60.501 in-place update
transferred a 3,882,068-byte program delta and left the installed game
images intact. On the M2 iPad with iPadOS 16.1, an ordinary library
launch reached the title. A separate input-controlled launch loaded the
existing 10:29 save and exercised movement at the treehouse and ladder.

The 60.501 treehouse HUD showed 21–22 fps. In that replay, queue 1 node
31 took 9.71–10.85 ms on the CPU, while node 22 took 1.16–1.43 ms.
After restoring the previous session's renderer settings, four ladder
samples measured 6.44–11.04 ms on node 31. Argument encoding accounted
for 3.46–5.53 ms, including 2.09–2.86 ms for resource residency. The
queue ordinal depends on the frame's command stream. Stable 30 fps at
540p remains open.

Build 60.502 retained all 3,401 raw address ranges in the first village
snapshot and reduced the number of Metal buffers declared per encoder from
891 to 764. Small ordinary pools still qualify under the original per-pool
limit. The larger shared buffer wraps only contiguous, existing guest pages
from one verified mapping. A separate local test checked dirty ranges,
overlapping queries and slot reuse with the page journal disabled.

The M2 iPad running iPadOS 16.1 loaded the same 10:29 save through the game
library. The renderer logged 960×540 scene attachments. Warm treehouse
samples averaged 23.9–24.0 fps. At the ladder, three slow receipts still
waited 22.18–24.20 ms for publication and 11.82–12.78 ms for GPU completion.
Queue 1 node 3 accounted for 5.75–7.44 ms of CPU time in those captures.
Node 22 took 0.77–0.82 ms in the two captures that recorded it. After
forwarding exact GPU event writes in Metal queue order, two 300-frame
windows beside the tree averaged 30.0 fps. Their frame-time 95th percentile
was 42.07–43.20 ms. Stable 30 fps on the full village route remains open.

Build 60.503 measured 26.6–26.7 fps at the treehouse after warm-up,
with 19–26 dropped frames per 300. It also loaded the existing 10:30
Kokiri Forest save near Saria. Dialogue accepted input, and the heavy
look down the road fell to 20.0 fps over 300 frames while the iPad reported
thermal state 2. The alternate vertex and fragment declaration did not
match the sampled draws and was removed. The following build ports the
upstream constant-buffer bank allocation to the iPadOS 16.1 renderer.
Every shader that needs an exclusive 64 KiB region keeps that byte range
and its zero padding within a shared Metal buffer.

Build 60.504 loaded the existing 10:29 save. Warm treehouse windows
averaged 25.5–26.0 fps, with 39–51 dropped frames per 300 and a
46.61–47.20 ms 95th percentile. The comparative 60.503 windows averaged
26.6–26.7 fps. The candidate bank allocation was removed from the local
renderer. At 960×540 after loading the 10:30 save, the main road's HUD
reported 25 fps during movement. Three slow queue 1 node 22 samples
without a draw dump took 14.23–18.60 ms CPU for 731–814 draws. Argument
encoding took 4.82–7.44 ms, including 2.21–4.05 ms for residency, and
the receipt still waited 22.73–24.79 ms for publication. A recorded
frame's pass 64 was compute and its pass 112 loaded both attachments.
Those frame-specific ordinals do not identify the earlier faulting passes.

A fresh 60.504 library launch of the existing 10:30 save reached Saria
with all draw diagnostics disabled. Several fragment programs declared
about 5,800 indirect textures on an encoder, and the exact binding for
`27a4ab655dce8200` admitted none of its first 4,096 attempts. At the same
camera, enabling the existing exact material residency path and write
journal admitted 512 of the next complete 512-attempt block. Two frame
windows with the path active had medians of 45.99–46.49 ms, compared with
47.76–47.91 ms before and 48.27–48.47 ms after restoring the controls.
Submit medians fell from 32.94–33.27 ms to 30.96–31.03 ms. Several large
descriptor passes still fell back to broad declarations, and GPU p50
was 38.60–38.64 ms in the active windows. The local candidate enables
the verified residency path by default for `70fa6008c58d`, with the
original range, completion, alias and shader identity checks. Stable
30 fps remains open.

A same-process 60.504 comparison on iPadOS 16.1 and the same village
camera compared exact materials alone, exact materials with light-table
projection, and exact materials alone again. Each phase recorded two
300-frame windows. Light-table projection used 15 depth texture IDs
from 98,368 light bytes. Submit medians fell from 32.04–32.12 ms to
29.93–30.13 ms and returned to 31.86–31.87 ms. The frame medians were
46.42–46.48, 46.02–46.22, and 46.33–46.34 ms respectively. This saves
CPU submission time on this camera, while the change in frame time is
under half a millisecond.

The next local iPadOS 16.1 build covers five dense fragment programs
verified against their installed AIR and reflection. Each material
handle chooses its own row or row zero. The renderer now checks only
the selected words, keeps an independently proven pool exact when a
second pool fails its writer check, and keeps full residency for any
unproven pool. The compatible framework build passed. Build 60.507
installed as a 3,883,979-byte program update with the ROMFS fingerprints
matching. On the 16.1 M2 iPad it loaded the existing 10:30 Kokiri Forest
slot and ran at 960×540 through a circuit from Saria, across the creek,
around the treehouse path and back to Saria. Controls, foliage and water
worked, and the log contained no Metal command-buffer error. The HUD
varied from 20 to 27 fps on this route. Near the end, three 300-frame
windows had medians of 40.02–40.12 ms and 95th percentiles of
52.57–52.94 ms. The tested launch included light-table projection.

Three creek captures spent 0.77–0.88 ms in queue 1 node 22. In three
later creek captures, node 3 instead used 9.01–13.67 ms CPU and
registered 19,271–44,306 resources across 13–16 passes. The guest
waited 24.06–29.08 ms for a submitted receipt to publish and another
8.67–9.23 ms after publication. A separate replay thread capture traced
the Metal resource list work to both the explicit descriptor lists and
the raw address map. At the return camera, the remaining broad fragment
`8c9918f14dc7b061` declared 6,160 textures. Its checked AIR reads just
one selected material index. The local renderer extends the same
row-selection proof to this library and expands slow capture to cover
the varying scene submission ordinals. Stable 30 fps remains open.

The village trace accumulated about 297,000 indirect-conversion batches
and 261,000 render-encoder splits. Of the first 128 tagged conversions,
all were meshes and 123 used the no-task grid. The combined 60.510 build
uses the existing completed-writer checks to read a no-task grid's two
words on the CPU when the same replay can prove the read. That draws
with the existing object/mesh companion and avoids opening a compute
encoder for the record. Pending, aliased or unmapped inputs keep the
GPU conversion. A dedicated mesh conversion entry uses the same
bounds and removes the unused 2,560-byte driver constant block from
mesh conversion. The production kernels compiled for iPadOS 16.1
and passed 21 dispatches on the Mac covering zero, overflow, grid
boundaries and ordinary indexed base-instance behavior.

60.510 ran the existing 10:30 Kokiri slot at 960×540 on the iPadOS 16.1
M2. The three installed game images matched their previous fingerprints.
At Saria, 20,308 of the first 20,480 eligible grids used the completed
record. A live A/B in the same process measured 600 frames per arm. The
two windows' median frame time went from 45.37–45.65 to 42.12–42.43 ms,
and p95 went from 57.31–57.36 to 53.64–53.79 ms. Submit medians went from
28.52–28.70 to 27.79–27.88 ms. The 33.33 ms frame budget remains open.
Four captured queue 1 node 22 samples were 0.28–0.33 ms. Its node 31
took 8.62–9.93 ms CPU and declared 20,725–20,832 resources; two heavy
node 3 samples took 8.28 and 10.60 ms. A sampled scene submission at
frame 4560 had seven intermediate commits and 15.01 ms of GPU passes.
The renderer's 96-draw cut policy reopened the 540p attachments within
that submission. The descriptor trace still showed a full declaration of
5,818 textures for `8c9918f14dc7b061` on a fallback encoder, despite the
exact selector admitting over 98% of its attempts.
Suppressing only cuts inside that scene encoder increased median frame
time from 43.36 to 44.89 ms and p95 from 55.75 to 56.94 ms. Delaying
optional cuts while the GPU was busy moved the median from 43.41 to
42.94 ms and p95 from 55.33 to 55.77 ms. Both live comparisons used
600 frames per arm and restored the 96-draw policy. The 540p attachment
reloads are measurable, but removing them in this way loses CPU/GPU
overlap and does not recover the frame budget.

60.512 applied those completed-writer checks to eight village vertex
programs and seven additional fragment programs. The verified vertex
entries and non-point variants index words 4 and 6 in a selected
material row. The fragment entries read at most three IDs from two rows,
with index zero also admitted where a guarded storage read can return
zero. The AIR index expressions passed 4,720 row cases over 59 functions.
The update matched all three installed ROMFS fingerprints. At Saria in
the original 10:30 slot, 960×540 at 24 fps, four 300-frame windows ending
at frames 4500–5400 recorded 40.78–41.34 ms median and 45.06–46.38 ms
p95. Queue 1 node 31 used 2,271–2,348 registrations and 5.66–7.11 ms of
CPU over four captures. One node 3 sample still declared 30,963
resources and took 10.74 ms CPU, with zero completed CPU material reads.
60.513 compared cross-job descriptor checkpoints on and off in the same
process, 600 frames per arm, at the same save and the device's original
material plan 3. Median frame time was 41.20 ms with the cross-job check
off and 41.41 ms with it on. The respective p95 values were 44.69 and
44.67 ms. The change was removed from the candidate source. Four later
receipt samples with the check off measured node 22 at 0.24–0.29 ms CPU
and node 31 at 8.08–8.99 ms CPU. Node 31 declared 19,515–20,051 resources
with material plan 3. Of its CPU work, argument encoding used
4.60–5.26 ms, including 2.07–2.36 ms for texture declarations. None of
those node 22 or node 31 samples spent time in the indirect mesh, foliage
depth or foliage color readback waits. Compared with the plan 4 samples,
the plan 3 numbers include broad declarations for the shadow table.

A synchronized 60.513 capture correlated counter intervals and queue
receipts by submission ID. The two node 31 submissions used 14.98 and
14.78 ms of render and compute pass time across nine and eight Metal
command buffers. From the preceding present's GPU completion through the
last node receipt, the 43.91 and 44.87 ms intervals contained 31.71 and
31.64 ms of sampled GPU pass activity, counting overlapping timestamps
once. The last observed gap before node 31 was 2.07 and 2.20 ms.
The unmeasured portions can contain work outside the sampled encoders.
The first node 31 command buffer was committed 2.85 and 2.77 ms after
the replay worker became ready. The preceding submission still had
about 0.9 ms of sampled GPU work at that time. The first command buffer
held both the early scene passes and the first 96 draws of the long
scene pass. Once its GPU work started, the following buffers were
already available and each of their first seven hand-offs was under
0.04 ms.

The longest render pass was outside node 31. The 128×128 reflection
probe pass drew 193 times and used 2.94–3.00 ms, of which 2.67–2.73 ms
was fragment time. The pass dump identified the probe color target
4313 and depth target 25984. In the same probe update, the preceding
single-draw passes used 0.50–1.05 ms each. The largest node 31 pass was
foliage color geometry compute `eb021183bf9b0092` at 2.21–2.30 ms,
followed by its 0.77–0.78 ms raster pass. A separate seven-draw 540p
pass cost about 1.19 ms, including 1.01 ms of vertex work. It began
with `1e85a147a97f7ebd` and `e2f868a2799ed178`.
The existing depth-seed eligibility check rejected the probe passes
while they were accumulating samples for an occlusion counter. The
test left draw execution unchanged and restored all runtime flags.

Submitting the already ended scene passes ahead of the long render
pass moved the first node 31 commit to 0.77–0.88 ms after the worker
was ready in three captures. The existing split path kept the same
guest fence, queries and arena. In a same-process off/on/off comparison
at the same save and with 600 frames per arm, averages of the two
300-frame medians were 42.71, 41.44 and 42.84 ms. The corresponding
p95 averages were 47.74, 46.57 and 48.25 ms. The next local framework
enables the early prefix by default for the eligible scene passes.
It targets iPadOS 16.1 and preserves all six guest sections and twelve
guest tables. The frame budget and final on-device circuit remain open.

The same trace found the remaining synchronous foliage depth readback
in queue 1 node 12. In a second comparison with early submission active,
eight node 12 samples waited 1.68–1.87 ms in the control and all eight
recorded zero wait with the checked GPU-resident indirect path for both
foliage stages. The frame median averaged 41.43 and 41.64 ms over two
300-frame windows per arm. The p95 averaged 46.87 and 47.22 ms.
That option was restored to off.

The iPadOS 16.1 device installed 60.514 from a 3,887,521-byte renderer
delta and loaded the original 10:30 save. All three ROMFS fingerprints
and the save digest matched. The default early scene commit executed
and the scene rendered at 960×540. In a 600-frame-per-arm off/depth/off
comparison, median frame time averaged 40.01, 41.72 and 40.10 ms, with
p95 averages of 43.74, 46.40 and 43.82 ms. The depth-only option removed
the node 12 wait in all eight samples. Node 31 then waited 5.63–6.80 ms
for the color record in all eight matching samples. Seven of fourteen
control samples had a color wait. Removing the normal depth checkpoint
made that wait more frequent. The depth-only option was disabled on
the device and removed from the candidate.

60.514 also compared GPU-resident records for both stages against the
default, with 600 frames per arm. Median frame time averaged 40.21 and
40.25 ms, and p95 averaged 44.81 and 45.34 ms. Four synchronized samples
showed a reduction in node 31 color wait from 5.23 ms median to zero.
The median GPU span of the node's counted passes fell from 17.19 to
15.74 ms, with summed pass durations remaining about 14.9 ms. The CPU
wait spans overlapping GPU work, limiting the improvement to physical
completion. The alternative ordered-record path also removed both
waits in most captured nodes, but measured 40.79 ms median and 46.47 ms
p95 against the restored 40.89 and 45.72 ms. Both experiments restored
the default. Sustained 30 fps still requires shortening the GPU work
or overlapping more of the remaining submission time.

In matched captures on 60.514, node 31's last 540p scene segment did
0.55–0.57 ms of vertex work and 0.14–0.15 ms of fragment work before
the foliage color stage. On one control frame, the next Metal command
buffer started 2.68 ms after the previous one ended, and was committed
2.36 ms after that end. The paired GPU indirect path brought the same
handoff to 0.03 ms in one capture. Across the two 300-frame windows in
each arm, the whole-frame GPU span p50 averaged 35.22 ms in the control
and 36.10 ms on the paired path. The shorter handoff did not reduce
the whole frame's GPU span. Between the end of the preceding present
and this part of the frame, the replay receipt accounts for additional
commands absent from the physical-commit log. That log previously
filtered out completed buffers whose GPU timestamp preceded the CPU
commit timestamp, and stage sampling omitted replay blits entirely.

At the same position and without relaunching the game, the reflection
copy option measured 40.69, 40.77 and 40.74 ms median over 600 frames
per arm (off/on/off). The respective p95 values were 44.84, 45.16 and
45.09 ms. The option was restored to off. The run did not emit the
incremental copy counter, so it does not establish how many copies used
the incremental path. The local profiler now samples replay blits and
retains successful physical commits regardless of timestamp ordering.
This provides coverage for work between the render and compute samples.

At the same village position in 60.514, forwarding exact GPU event writes
released over 7,200 queue waits in the active arm. Over 600 frames per
arm, median frame time was 41.40, 41.87 and 41.84 ms (off/on/off). The
corresponding p95 values were 48.27, 45.28 and 46.00 ms. Whole-frame GPU
medians averaged 35.81, 36.53 and 36.55 ms. The setting was restored.
The local iPadOS 16.1 build now samples replay receipts, GPU
passes and physical commits every 241 frames so both phases of the
alternating reflection update enter the trace.

Build 60.515 installed from a 3,887,795-byte renderer delta. The M2 stayed
on iPadOS 16.1, the three ROMFS file identities matched, and the original
10:30 save digest matched before and after installation. At the original
Kokiri village position, the 960×540 capture recorded 2,570 Metal passes
including copies. Over the five 300-frame windows ending at 6000–7200,
the frame medians were 39.61–40.02 ms and p95 was 43.62–50.45 ms.

The seven joined samples of queue 1 node 31 used 14.77–15.86 ms of GPU
pass activity, with about 0.09 ms of sampled copies. Six had neither a
foliage color readback nor any physical segment gap above 0.20 ms. The
remaining sample waited 5.68 ms for the color record and had a 2.71 ms
segment gap. Its color geometry pass still took 2.22 ms. Queue 1 node 3
varied between 0.17 ms and 5.91 ms across the same capture. Its biggest
128×128 reflection pass took 4.98 ms for 185 draws, including 4.82 ms of
fragment work. The six phase samples with no color wait put the next
performance work in the scene and reflection render passes.

A controller input moved Link past Saria in the running village. The
paired screenshots show the movement and the sampled foliage colors.
The original save digest still matched after the check. With the early
scene prefix active, preserving one scene render encoder reduced GPU
median from 35.80 to 34.13 ms but raised frame median from 40.80 to
43.88 ms. Restoring the 96-draw segments brought the frame median back to
41.22 ms. Each arm used two 300-frame windows in the same session.

Queue 1 node 22 now uses 0.20–0.29 ms CPU in all seven sampled phases.
Node 7 makes no draws and signals one event. It waited 1.31–5.29 ms
during submission setup in six of those phases, exactly eight physical
submissions after node 3. Setup returned 0.24–0.77 ms after the last
sampled node 3 GPU pass. The single phase with the short reflection
update had no setup wait. The iOS 16 renderer eagerly took one of eight
allocator slots per physical submission, including these event-only
pieces. Requesting the same ring only when an encoder needed it reduced
the submit/present median from 28.70 to 27.09 ms, with the frame median
unchanged at about 41 ms. The restored arm measured 28.86 ms for
submit/present and a 41.30 ms frame median.

The local compatibility renderer now has a separate, demand-sized
visibility ring, sized for the two submission windows that can keep
query draws and reports alive. Color and depth replay ordering are
preserved. On a Mac Metal buffer fixture, nineteen in-flight draws
acquire distinct storage, completed counts accumulate across slot reuse,
and an outstanding report keeps its source slots until the report fence.

60.516 installed on the M2 from a 3,888,602-byte signed renderer delta.
The three ROMFS identities and the original 10:30 save digest matched.
Link moved past Saria at 960×540 and the paired images showed the
surrounding foliage as expected. In the five 300-frame village windows
ending at frames 3900–5100, frame p50 was 39.48–40.16 ms, p95 was
43.49–44.85 ms and GPU p50 was 34.42–34.99 ms. The submit/present
median was 24.74–25.14 ms. Eleven of twelve queue 1 node 7 samples
began encoding within 0.022 ms of preparation; the remaining sample
took 5.99 ms. That sample overlapped the preceding reflection work and
returned 0.26 ms after node 3's final GPU segment. A matched allocator
trace is needed to attribute the residual wait. Node 31 still used
14.91 ms median of counted GPU time. The slowest 185-draw reflection
pass used 5.27 ms, with 5.12 ms between the fragment timestamps.
Stable 30 fps and the final route on this renderer remain open.

The 60.516 follow-up pass dump found base reflection faces on alternating
targets 4313 and 4314. In the traced side-face update on target 4314,
the reflection passes contained no sample-count report or reset. The
first later counter operation in the nearby trace was a reset. The
compatibility scheduler now records the first sample-count operation
in each immutable continuation, so the renderer can prove a reset on
the same logical queue before omitting an unused count. An earlier
report in the current command stream still keeps counting enabled.
The local buffer fixture also found that queue switches must retain
folded sample totals and fold out counts held by a parked queue before
reusing its storage. That case now passes on Mac Metal. The 60.516
session returned to its previous allocator mode before device
validation of the combined changes.

60.517 used the original 10:30 village save on iPadOS 16.1 at 960×540.
It omitted more than 240,000 unobservable reflection sample counts
during the captured session. Across the six 300-frame windows ending
at 3000–4500, the frame median was 39.42–39.96 ms and p95 was
43.02–45.04 ms. All ten sampled node 7 setup intervals were at most
0.016 ms. The 185-draw reflection pass still took 5.28 ms at its peak,
and node 31's sampled GPU work had a 14.86 ms median. Omitting those
counts did not shorten the heaviest reflection pass.

The player walked from Saria along the main road, swam across the creek,
and moved and turned near the treehouse. Water, foliage and input
responded on this route and the save digest matched afterward. The
lighter views briefly held 30 fps. Along the treehouse side, the five
300-frame windows ending at 20100–21300 had medians of 32.66–33.40 ms
and p95 values of 33.62–47.67 ms. A full route at a sustained 30 fps
remains open.

The depth-seed audit can now reach the reflection draws with proven
unobservable queries. It stopped after 0–16 eligible draws in the
sample because the next material used a pool binding without an
attachment-alias proof. The audit did not issue a depth prepass and
restored the diagnostic settings.

Near the treehouse, ten 60.517 slow receipts stalled the replay worker
for 5.86–8.74 ms at queue 5 node 5. Its event was pending on the earlier
queue 1 node 3 command buffer. Node 22 used 0.116–0.141 ms CPU in these
captures. Replaying exact event waits in Metal queue order brought the
two 300-frame p95s from 47.12–48.35 ms to 35.28–37.22 ms. Both active
windows reported zero on-screen drops, against seven per baseline
window. The restored p95s were 41.05–43.80 ms. The local queue candidate
gives runnable queues precedence and forwards an exact pending wait
when the replay worker would otherwise sleep.

At the same 30 fps cap, the independent 60.517 engine was still running
the guest's original fixed division at `main+0x6e6cc4`. The retained
framework included the state page for render scale, and the host logged
whole-vsync steps, but the guest never consumed a host step. The retained
framework builder now checks the v131072 ratio function and installs the
existing upstream ratio body against its 60 Hz state page. The 80-byte
guest text change uses the same build ID, state page and render scale.
Seven native ARM64 checks covered disabled and startup fallback, 30 fps
and late-frame steps, both guest base rates and unit selection.
60.518 installed from a 3,888,716-byte signed delta. The iPad stayed on
16.1, the existing 10:30 village save opened at 960×540, and the save
digest and three game-image identities matched. On the first 1,800-frame
window spanning loading, the game clock advanced 65.82 seconds in 69.85
wall seconds. In the next 1,800 frames entirely in the village, including
movement and camera input, it advanced 64.25 seconds in 64.28 wall
seconds. The application stayed live during the route segment, and the
camera and walking responded. Heavy views still missed the 30 fps frame
budget.

60.519 retained the corrected game clock and exercised the idle-only
queue path on the same iPad and save. During two warm 1,800-frame
windows, the game clock advanced 75.27 and 74.63 seconds in 75.27 and
74.65 wall seconds. A walk through the main path, creek approach and
treehouse side remained controllable. In one moving window the ratio
fell to 0.987 as frames ran long. The original save digest matched.
In the stationary start, three windows ending at frames 2400–3000 had
frame p50 of 39.94–40.31 ms and p95 of 43.14–43.95 ms, with 21–35 drops
per 300 presented frames. Four slow receipts spent 22.07–22.50 ms waiting
for publication and 6.32–6.68 ms in the following fence wait. Node 22
itself took 0.23–0.28 ms CPU, and node 31 took 8.56–9.45 ms CPU.
A stage-scoped render ordering trial at the same position reduced
GPU p50 from 36.44 to 35.95 ms, relative to 36.20 ms after restoring
the control. Frame p95 rose from 45.82 to 47.48 ms versus 45.62 ms
after restoration. A later matched trial near the treehouse compared
idle-only forwarding, the control, and idle-only again. Frame p50 was
39.59, 40.76, and 39.80 ms, with p95 at 52.73, 52.38, and 51.24 ms.
Both options were restored to the normal settings. Stable 30 fps is
still open.

60.520 tested a depth seed for independently verified opaque runs in
the reflection pass. The proof identified runs of 83 eligible draws
and 60 of 63 eligible draws. The control, depth seed, and restored runs
each covered 600 frames at the same village position. Frame p50 was
43.33, 46.03, and 44.34 ms, while GPU p50 was 37.28, 38.65, and 37.70 ms.
The added geometry cost more than the saved fragment work. The trial
settings were reset and its source changes were removed. The game
clock in the installed build advanced 77.28 seconds over 77.34 wall
seconds in a later sample. The original save digest still matched.
At the same position, the exact MetalFX spatial replacement ran with
the 960×540 input and 1280×720 output. Over 600 frames per arm, the
control, replacement, and restored frame p50s were 43.41, 42.72, and
43.42 ms. The p95s were 47.70, 47.13, and 47.17 ms. The GPU p50s were
37.64, 37.02, and 37.71 ms. The replacement was disabled after the
comparison. The main scene still exceeded the 30 fps budget.
With both trial paths off, a later movement check covered the village
road, creek bank, and treehouse side with camera input. The moving
window advanced 76.42 game seconds over 76.98 wall seconds. Screens
along the route showed 22–26 fps. The original save digest and the
running process matched at the end of the check.

Twelve queue receipts from the 60.520 treehouse view measured node 31
at 14.45 ms median CPU time, including 4.66 ms for resource declarations
and 37,882 declared uses. Node 22 was 0.45 ms median. In six matched
GPU captures, node 31 used 15.38 ms median of sampled GPU work. Three
color readbacks took 4.04–4.81 ms on the CPU and delayed the next
geometry pass by 1.51–1.67 ms. The other three had no color readback.
At the same view, the broad texture path declared about 5,800 textures
per encoder for several fragment programs. The local renderer now
matches the library and reflection of seven additional programs whose
ordinary and integer-output entries use the known storage-3 material
rows. It also applies the row-selection proof to two more existing
entries. A failed proof retains the normal texture declarations.
60.521 installed from a 3,889,296-byte program delta on iPadOS 16.1.
The original 10:30 save and all three ROMFS identities matched. Every
new proof ran during the village check, including 1,014 of 1,024
attempts for `489886478ebd2d3b`, 5,086 of 5,120 for `a1c546f8e6814bda`
and 2,048 of 2,048 for `b80b9104de0a3073`. The later creek-side sample
had a median of 211 node-31 draws, 13,656 resource uses and 5.65 ms CPU
time. The preceding heavy view had 864 median draws, so these receipt
totals describe different workloads. The window ending at frame 4500
had 33.15 ms frame p50, 46.11 ms p95, and five on-screen drops. The
30 fps full-village target remains open.

Seven slow receipts at the creek-side view put the replay worker's
largest gap at queue 5 node 5, pending the event written by queue 1
node 3. These gaps were 5.88–8.17 ms. Three of the seven node 3
receipts also spent 7.98–9.49 ms preparing descriptor tables. At the
same view, ordinary handling, same-queue forwarding, and restoration
gave frame p95 of 46.70, 39.56, and 47.13 ms over 600 frames per arm.
The two forwarding windows recorded no on-screen drops, while the
control and restored windows recorded 8/16 and 10/10 respectively.
The experimental switch was restored after the comparison. The local
candidate limits forwarding to exact signals after a densely drawn
128×128 cube-face pass. The GPU completion callback publishes the
guest event. The final warm game
clock on 60.521 advanced 64.18 seconds in 64.17 wall seconds and the
original save digest matched.

60.522 installed from a 3,889,752-byte program delta and loaded the
same slot. Its reflection policy forwarded the identified queue 5
node 5 wait in all eight initial activation reports. At the village
entrance the 600-frame windows measured p95 of 43.86, 46.82, and
46.89 ms in the control, forwarding, and restored arms. The first
control started before thermal state 2. At thermal state 2 the GPU
p50 was 37.25 ms in both the active and restored arms. The village
entrance still exceeds the 30 fps budget with the scoped wait removed.
At a second creek-side view on 60.522, the corresponding p95 values
were 44.56, 45.27, and 45.05 ms. A separate run at that same position
with all exact same-queue waits forwarded reached 42.62 ms p95, with
44.78 ms after restoring the control. The diagnostic options were
restored. The final clock advanced 65.78 game seconds in 65.75 wall
seconds. No GPU faults appeared in the movement and comparison logs.

Six joined 60.522 captures at the creek-side rock measured queue 1
node 31 at 6.10 ms median CPU and 10.78 ms of sampled GPU work. The
197-draw cube face in node 3 took 5.49 ms, including 5.32 ms of fragment
work. Three physical captures measured 2.55, 2.18, and 1.14 ms of GPU
idle time before node 31. The commits arrived 2.26, 1.91, and 1.05 ms
after the previous measured buffer ended. At those positions the three
prefix render passes contained 20 to 22 draws, so the early submission
check for exactly 49 draws did not fire.

60.523 installed with the original save digest and all three ROMFS
identities matching. Its descriptor patch walks the exact owner journal
for up to five additional retry rounds when they require at most 96
additional lookups in total. Dirty-write retries retain the earlier
bound. The pass dump also identifies barriers and target binds that end
a render encoder. The 60.524 candidate keeps the checked early-submit
guards and uses the 540p boundary opened by the known village mesh,
independently of the number of preceding draws. Its iPadOS 16.1 build
and signature were verified locally.

60.524 installed as a program-only delta. The original save digest and
all three ROMFS identities matched again. At the road checkpoint,
five joined captures committed the prefix 0.57–0.94 ms after node 31
became runnable. Each prefix contained 34–38 draws. The observed GPU
gaps before that node were 0.01–0.26 ms. This checkpoint had more draws
than the earlier creek captures. Node 31 still took 15.07 ms median GPU
time, and one 185-draw reflection pass took 5.68 ms. The heavy road
windows measured 41.48–46.97 ms frame medians and 35.01–37.36 ms GPU
medians. The warm game clock advanced 77.77 seconds in 77.86 wall
seconds. The controller circuit went from Saria down the road, across
the creek, past the treehouse, and back to Saria, where her dialogue
opened. The process stayed live and the save digest still matched.
Visible frame rates were 22–28 fps during the circuit.
Two road frames also recorded 107 fragment/texture barriers that ended
an active render encoder. Only four led immediately to the same observed
attachment set. Eighteen identical target rebinds ended an encoder, and
ten were followed by the same attachment set.
At the return to Saria, the 600-frame exact queue event forwarding
comparison measured frame p95 of 49.11 ms active and 49.08 ms after
restoring the regular path. The GPU medians were 36.02 and 35.51 ms.
The ordinary queue path was restored and the current save was checked
again after the circuit.

60.526 added stage-counter samples for the 128×128 reflection face,
with its color and depth stored across each diagnostic encoder boundary
and the draw order preserved. On the same 10:30 village save on the
M2, the unsplit 185-draw face spent 6.12 ms in the fragment stage.
The separate background triangles measured 0.13–0.17 ms each. The
heaviest 16-draw group measured 3.74 ms of fragment work. It contained
the model variants `183428b7ad33a3e4`, `9e0fe6dcac81a741` and
`d3bcaa28dad87c2b`. The heaviest group on
the preceding face measured 2.71 ms and used four of the same model
family's variants. Diagnostic encoder boundaries can change fragment
work, so these split times locate the expensive groups.

Five model variants each contain 253 equivalent 32-bit address-table
search loops. The local 60.527 candidate caches the last selected
row inside its original address range and keeps the existing loads
and bounds checks. It selects each companion by the digests of its
reflection, original library and replacement. The five libraries
compile for iPadOS 16.1 with the original fragment entry interface.
The GPU captures on 60.526 left the original 10:30 save digest
unchanged. A warm clock sample in that session advanced 88.32 game
seconds in 88.26 wall seconds.

On 60.527, all five checked model replacements loaded in the same
village view. Over 600 frames per arm, the median frame times were
49.75 ms for the control, 47.85 ms with the cache, and 49.62 ms after
restoring the ordinary path. GPU medians were 40.10, 38.61 and 40.28 ms.
The cache was disabled after the comparison. The simulation advanced
88.72 seconds in 95.73 wall seconds in the window covering these GPU
captures. In three subsequent warm windows it advanced within 0.1%
of wall time. The retained whole-vsync payback tops out at 50 ms per
update, while some gameplay
updates in this window exceeded that interval. The elapsed gameplay
clock candidate uses the existing upstream microsecond branch with the
same 100 ms bound, and retains the render cap and the movie clock.

60.528 installed the elapsed clock on the M2 while retaining iPadOS
16.1 and the game's 960×540 internal resolution. A direct read of the
consumed microsecond counter during controller movement measured
17.49 game seconds in 17.79 wall seconds. Longer in-village windows
measured 80.83 in 80.83 seconds and 77.63 in 77.73 seconds. The player
walked from Saria through the shop and village paths, swam across the
creek, and returned to reopen Saria's dialogue. Movement, camera and
dialogue controls responded, and water and foliage rendered throughout
the circuit. The original save digest and the three game-image
identities matched. Heavy village views still miss the 30 fps budget.

After returning to Saria in 60.528, four samples put queue 1 node 22
at 0.57–0.75 ms CPU and node 31 at 15.14 ms median CPU and 12.56 ms
median sampled GPU time. Node 31 spent 3.23–7.48 ms declaring
resources. Four fragment programs each made about 5,700 explicit
texture declarations on their broad fallback. The existing exact
material paths for `27a4ab655dce8200` and `09bdc3e13d9f2461` also
reported successful CPU reads for roughly nine out of ten attempts.
The installed material plan did not project the light tables for
`e2f868a2799ed178` and `74a006f0005b2f7a`. The next candidate declares
the digest-verified light textures through the ordinary descriptor
buffer when the writer checks pass. The ordinary full declaration
remains the fallback.

In three of those four captures the first node-31 commit arrived
5.41–5.71 ms after the node became runnable, leaving 5.03–5.24 ms
between the measured end of node 29 and the next GPU start. The
fourth capture committed at the existing mesh boundary in 1.04 ms.
The three late captures already had three completed 960×540 render
passes before compute `93b8cf2a4840b5f2`. The following local change
uses that dispatch as an earlier boundary for those passes, with
the original texture contents, draw order, and submission fence.

60.529 installed from a 3,892,279-byte program delta. The installed
game-image identities and original save digest matched. In the
starting village view, the checked light records yielded 13–15
distinct IDs. Seven node-31 receipts with 682–780 draws declared
8,056–8,517 resources and spent 1.15–1.31 ms declaring residency.
One 725-draw receipt declared 32,347 and spent 4.72 ms. The descriptor
trace identified the remaining mixed material and light program's
argument 43 at 5,795 declarations. Both entries of its installed
library have the same sampling body and descriptor layout. The
integer entry bitcasts the final color. The local candidate uses
the existing light proof for both entries.

At the 60.529 start view, four joined node-31 captures had 10.69 ms
median CPU and 17.77 ms of GPU passes. The starting camera had more
draws than the 60.528 return samples. Three warmed frame windows
ending at 4,200–4,800 had frame p50 of 48.73–49.16 ms and GPU p50 of
40.91–41.08 ms. The directly measured game clock advanced 16.93
seconds during 17.26 wall seconds of the movement test. The save
digest still matched. The GPU still exceeds the 30 fps budget in this view.
The separately noted truncating reader at `main+0xa682ec` reaches
the `mc_CountUpEnd` animation when its integer counter reaches the
target. The literal was read from the original game mapping on the
M2. The elapsed clock change targets the shared gameplay ratio.

60.530 installed as a program-only delta and loaded the same slot.
Five captured node-31 submissions committed their first segment
0.44–0.48 ms after becoming runnable, compared with 0.72–0.93 ms at
the 60.529 start view. Across ten 60.530 receipts, the median texture
residency time was 0.09 ms and median resource-use count was 2,272.
The remaining broad fallback still reached 26,751 uses in one sample.
The five warmed windows ending at 4,800–6,000 had frame p50 of
48.76–49.86 ms. Reported command-buffer GPU time p50 was 41.11–41.80
ms. The frame rate at this view remained below 30 fps. The
elapsed-time counter advanced 16.97 seconds over
17.45 wall seconds during direct movement, with an unchanged save
digest.

The 60.515 and 60.530 captures have the same starting camera and
about 697 draws per queue-1 node-31 receipt. The median sampled
GPU activity in that node rose from 14.91 to 18.18 ms. The same
foliage-color compute entry took 2.22 and 2.80 ms, the upscaler
took 1.19 and 1.48 ms, and the ambient-light compute took 0.71 and
0.85 ms. The 60.530 device reported thermal state 2 and 90% tiler
and renderer utilization while playing. The versions were measured in
separate sessions. A fixed-camera thermal comparison in one session
can quantify the thermal contribution.

On 60.530 the same running process stayed at one village camera
while the game menu was open. It went from thermal state 2 to 0.
Before pausing, four 300-frame windows had 41.67–42.28 ms frame
p50, 32.61–32.80 ms GPU p50, and 60–69 missed on-screen intervals.
After resuming, two complete windows at thermal 0 had 35.49–36.07 ms
frame p50, 28.10–28.65 ms GPU p50, and four misses each. The next
window reported thermal state 2 again. The elapsed-time counter had
advanced 76.14 seconds over 76.13 wall seconds in the preceding warm
gameplay window.

60.531 tested the optional raw-address directory in ten checked Metal
programs on the same iPadOS 16.1 device and 960×540 save. The original
range table remains the fallback. The device loaded all ten companions
and the village rendered. Four warmed 300-frame windows at the initial
camera had frame p50 of 47.44–48.36 ms, p95 of 51.45–52.00 ms, and
reported GPU p50 of 40.13–40.46 ms at thermal state 2. Five joined
queue-1 node-31 samples had a median of 17.66 ms of sampled GPU work,
compared with 18.18 ms in the preceding build. The sustained 30 fps
target remains open. During a separate controller movement check the
consumed game clock advanced 16.99 seconds over 17.28 wall seconds,
and the original save digest and game-image identities matched. Warm
gameplay windows subsequently measured 79.59 in 79.64 wall seconds
and 80.10 in 80.10 wall seconds.

At the same starting view, a projection-only check of the
`d47c0bf264c40ee4` draw classified 25,793 of 33,279 triangles as
fully clipped. Its measured vertex work was only 0.053–0.056 ms.
The `b1f06157308e3b22` draw spent 0.552–0.558 ms in vertices,
and the corresponding check classified 1,383 of 7,170 triangles
as fully clipped. These counts came from captured geometry and
camera data at the same angle. The separate Metal prototype did
not enter the device renderer because the measured vertex costs
do not justify another encoder for this work.

The 60.531 snapshot-lock comparison kept the same village view and
thermal state 2. The controller collected 600 presented frames per arm.
Moving the command snapshots off the replay lock changed measured
snapshot waits from approximately 1.0 ms/frame to zero. Frame p50
was 44.68 ms in the control, 44.60 ms with parallel snapshots and
44.61 ms after restoring the original route. The device used a
three-image swapchain, so the next candidate can use the first
present that replaces the reacquired image as the sync's exact
completion target once the image's own read has finished.

60.532 tested this exact successor sync on the same game process and
original 10:30 Kokiri save. It took the candidate path at least 600
times. The 300-frame window medians were 39.96 and 41.77 ms before,
42.28 and 42.19 ms with the candidate, and 41.07 and 41.15 ms after
switching it off. The first control window spanned the transition out
of nominal thermal state. The later control and both candidate
windows ended in thermal state 2. The candidate was disabled on the
device and removed from the next build's source.

Three matched normal-replay captures at 960×540 put queue 1 node 22
at 0.31–0.35 ms of CPU encoding and 0.23 ms of GPU work. Node 31 had
16.19–16.34 ms of measured GPU passes. Node 3's reflection work
varied by frame and reached 5.45 ms in the captures. The present
blit itself took 0.31–0.33 ms over the last twelve sampled tickets.
The gameplay clock advanced 71.98 seconds in 71.97 wall seconds.
The original save and three game-image fingerprints matched. The
stable 30 fps target is still open.

The 60.532 physical-commit log omitted final Metal buffers for 10, 14,
and 11 of the 37 replay nodes in three sampled frames. The queued game
thread advanced the renderer frame at present while the replay worker
was still processing earlier jobs. That could also change the frame
used to match the two foliage draws. The 60.533 build keeps the
renderer frame under the replay worker's ownership in queued mode.
The guest present counter is shared atomically with submission threads.
In the complete neighboring segments that could already be joined,
the node 31 foliage color readback blocked replay for 6.04 and 6.55 ms,
with 1.97 and 2.06 ms between neighboring sampled GPU segments. The
regular commit log did not include the command buffers committed by
the mesh-readback paths themselves.

On the M2, 60.533 attributed all 37 final command buffers to the
correct frame in each of six joined village captures. All six had
zero color readback wait in node 31. The same node still took a median
of 15.92 ms of GPU work, and the hot 300-frame medians were 42.40–43.06 ms.
Two heavy queue-1 node-3 receipts encoded 288 and 298 draws, spent
4.44 and 5.06 ms on the CPU, and left 4.62 and 5.26 ms before the next
GPU work in the matched timeline. Their 128×128 reflection faces
accounted for 182 and 199 of those draws. The next candidate submits
one segment from a long reflection face when the GPU has no earlier
work and the visibility result is unused. It keeps the original
attachments, draw order and guest fence.

The same candidate opens a new descriptor-ownership epoch whenever
an explicit mesh readback starts a new Metal command buffer. A host
fixture reproduced the missing retain on a reused table after the
old checkpoint path and verified that the next buffer now holds it.

60.534 installed a 3,894,350-byte renderer delta on iPadOS 16.1.
The same 960×540 village save produced six matched frames with all
37 logical submissions identified. The four node-3 captures with at
least 265 draws started their first split command 1.20–1.57 ms after
the preceding buffer finished. Two similarly heavy 60.533 captures
had gaps of 4.62 and 5.26 ms. The runs had different thermal states.
Node 12's newly timed mesh-record readback had only 0.001–0.003 ms
of GPU work and waited 1.54–2.26 ms from commit to GPU start. Node 22
took 0.26–0.32 ms of CPU encoding. Node 31 still had 15.03 ms of
GPU work at the median and zero color readback across all six captures.

Six 300-frame village windows at nominal thermal state had frame p50
of 38.49–38.97 ms, p95 of 42.67–44.82 ms, and 7–18 late on-screen
intervals. During a controller movement check the game's consumed
clock advanced 17.07 seconds in 17.14 wall seconds. A warm 69-second
sample reported 1.000 of wall time. The controls moved the player
away from Saria, and the original save digest matched after the check.
Stable 30 fps at the starting village view is still open.

### M2 follow-up with the merged host (2026-12-14)

60.580 in Kokiri Forest with the 1152x648 to 1536x864 MetalFX path ran
at 27.4–27.8 fps during a short walk. GPU time was about 32 ms. A separate
trial with a 60 fps target, fixed 0.75 render scale and dynamic resolution
disabled reached 60 fps on the title screen but only showed the HUD over
black in the village. The device profile was restored. That combination
is unsuitable for play.

The iPadOS 16.1 compatible framework uses the independent shelf lifecycle
with the current touch overlay. Its button labels and input bits both use
the launcher face mapping. The quit menu, prompt and status read the
current language each session. The frame counter distinguishes game
presents from generated display frames.

On build 60.561, a 960×540 Kokiri circuit returned to Saria with controls
working. One 1,800-frame window advanced the game 68.36 seconds in
68.36 wall seconds. A second advanced 67.58 seconds in 71.10 wall seconds
and included a long stall. The sustained 30 fps target remains open.

Build 60.564 sampled six queue 1 receipts at the same save near the village
entrance, with three corresponding GPU captures. Logical node 22 had a
median 717 draws and 6.42 ms CPU time, including 2.64 ms in arguments,
1.00 ms in tables and 0.05 ms in residency. Its GPU segments totalled
14.15 ms at the median. Node 6 waited 2.76 ms at the depth checkpoint.
No matching node 22 waited for the color record. The CPU and GPU intervals
overlap. Frame 6507, physical submission 40924, included a 2.34 ms
foliage dispatch after the 192- and 195-draw scene passes. The 300-frame
window ending at frame 6300 measured 34.51 ms p50 and 38.68 ms p95.

Build 60.566 on the M2 (iPadOS 16.1) returned to the shelf twice in
the same process. Between exits the Continue menu listed the original
10:10 Kokiri save again, and the player moved using the touch stick
after loading it. The committed save tree had the same SHA-256 before
and after both returns. The bottom A selected the save and the right B
went back under the shelf's swapped face mapping.

During the walk, a 1,800-frame window advanced 62.28 game seconds in
62.45 wall seconds. Frame 3813 took 392.1 ms including 353.0 ms in
nine pipeline builds. Two non-point vertex variants were unavailable
in pass 298389. At the tree and sign, frames 8400–9600 held 25.1–25.2
fps at thermal state 2, with GPU p50 33.22–33.29 ms. The game clock
kept pace (71.40 seconds in 71.40 wall seconds) even at that cadence.

Build 60.567 also releases the cached descriptor snapshots, asset heaps
and foliage address maps before returning to the library. On 60.566,
Metal allocations reached 10,989, 17,014 and 22,665 MiB across three
loads. On 60.567 two successive exits in one process took the allocation
counter from 10,279 to 227 MiB and from 11,167 to 392 MiB, respectively.
Longer runs are still needed to measure residual growth.

At the 10:10 save by Saria, the first two complete 300-frame windows
after loading (frames 1201–1800, thermal state 0) measured as follows.
Both runs used handheld mode, the MetalFX NDSR replacement, a 30 fps cap,
no frame generation and no second MetalFX upscale at presentation.

| Graphics tier | Scene | MetalFX output | Game fps | Frame p50 (ms) |
| --- | --- | --- | --- | --- |
| 2 | 960×540 | 1280×720 | 29.2, 28.9 | 33.92, 34.31 |
| 1 | 1152×648 | 1536×864 | 27.5, 27.7 | 36.06, 36.03 |

Tier 1 also allowed touch movement to the lamp. The original tier 2
configuration was restored byte for byte. These stationary samples
do not establish 30 fps on a full route.

#### M2 on iPadOS 16.1, Kokiri at 1152×648 (60.568–60.571)

Tier 1 renders 1152×648 and presents the 1536×864 MetalFX result.
Keep frame generation off when measuring. Check actual presents and
the thermal state as well as the on-screen counter. The classic replay
worker now uses the upstream 120-frame CPU sampler (4c71083c9) on its
own thread. The acquire thread supplies the period. DM_RT_FRAME=0 leaves
the worker on its original QoS and DM_RT=0 disables both declarations.

On 60.569 the first two running jumps started on frames 1404 and 1497.
Frames 1407 and 1500 took 114.5 and 74.8 ms, including 80.5 and 50.6 ms
building render pipelines. In the creek, frame 5076 spent 1087.4 of
1137.8 ms building 12 pipelines. Frame 5514 instead took 309.8 ms with
61.4 ms in submit/present and no new pipelines. The GPU interval can
overlap CPU work. These samples do not explain the full guest-side delay.

Classic prewarm already normalizes the serialized key. Live and predicted
draws now call the same pso_key_norm at the end of pso_key_fill, following
2ef0a17e1. Of 3258 local render rows, 3055 changed on parsing, including
58 of the 62 rows added in the first 60.569 run. This measures key
differences, not compiler invocations. Merged passes keep their logical
attachment bits. Run t_oot_pso and t_oot_targets in dm/gfx/tests.

The local device also has individually built 00210975976c overlay
variants for the reported non-point vertex failures. Preserve the
original point entry and use the companion only for non-point draws.
The 69-row supplemental warmup file uses observed triangle shader pairs
and attachment formats, matching upstream pairs to normalized 448-byte
device templates. Never feed 504/512-byte modern keys to the classic
renderer. Generated libraries, game inputs, traces and device-specific
cache files stay outside the repository.

On 60.570, 187 warmup rows referred to 36 generated mesh readers. The
ordinary loader expected reflection JSON for each _bk key. The raster
entry main0_kv is in the companion library. 60.571 resolves that entry
directly and uses the same reader identity on replay. The mesh dispatch
still checks the record layout and the compute ABI. For the same 5278
rows, startup went from 187 failures to zero and prepared 3371 render
pipelines instead of 3184. In the first 1200 frames 60.571 created six
pipelines during play compared with 964 on 60.569. The local cache also
grew between these runs, so this comparison combines the effects.

The 60.571 circuit went from Saria to the creek, stone platforms, tree
houses and back to Saria. The first two running jumps fell in a 300-frame
window with a 47.4 ms maximum, the first swim in one with a 50.5 ms
maximum. Near the steps, frame 5735 still took 1170.5 ms, with 1061.5 ms
building nine pipelines. Three previously unseen non-point shaders
failed during the circuit. At frame 6900 the previous 300 frames had a
43.48 ms median, with 26.21 ms submit/present and 37.80 ms GPU medians
and no pipeline builds. Across 18 complete 300-frame windows at thermal
state 2 after loading, median throughput was 23.65 fps (20.1 to 30.1).

After compiling the three remaining vertex companions with the observed
fragment pairs and adding five more compatible seed rows, all 5304
warmup records succeeded on relaunch. A touch-only check in the village
with the same save had no render pipeline errors. The two windows ending
at 1800 and 2100 measured 27.9 and 27.5 fps. Both runs returned to the
library in the same process. The final circuit after the resource update again
started and ended beside Saria and included the creek and repeated jumps
at the tree-house steps. No pipelines failed. The only six new pipelines
were created on loading frames 877 and 878. Across frames 1201–5700,
including the first two running jumps, 4500 frame intervals averaged
25.37 fps (p50 37.75 ms, p95 52.12 ms). All 15 complete windows reported
thermal state 2. The 300-frame window ending at 1500 peaked at 51.93 ms.
For comparison with the previous circuit, frames 1501–5700 averaged
25.23 fps. Frame 3076 was the only frame over 80 ms on the route. Of
186.56 ms, the guest spent 170.23 ms waiting for CPU-side publication
of GPU fences and 4.96 ms waiting for the GPU. No new pipelines or
shader libraries were built in that frame. These are cumulative waits
within a frame and do not identify a single queue job.

At frames 5401–5700, median GPU time reached 41.27 ms and median submit
wall time was 32.07 ms. Those intervals can overlap. This part of the
route averaged 20.39 fps. The final return released Metal allocations
from 11495 to 579 MiB. Save hashes were identical before and after.
Sustained 30 fps at 648p remains open.

#### Kokiri circuit on 60.572, same M2 and 1152x648

The route from Saria through the creek, stone platforms, tree-house steps
and back ran at 25.55 fps over frames 2100 through 11100. This includes
stops for position checks. The last 300 frames averaged 21.19 fps at
thermal state 2. The per-frame trace medians were 38.69 ms GPU, 34.17 ms
submission wall time and 30.75 ms submission thread CPU time. Do not add
these intervals. The save digest was unchanged after returning to TonTon.

With DM_NVN_OOT_SLOW_RECEIPT_TRACE=2, frame 5132 during water entry spent
128.34 ms awaiting publication and 5.78 ms waiting for GPU completion.
The corresponding capture 5131, queue 1, job 41061, node 22, submission
92540 spent 123.77 ms in replay but only 12.21 ms on CPU for the node.
The frame built no pipeline or library and spent 0.28 ms uploading textures.
A second crossing had a separate 70.19 ms execution interval on node 6
in capture 8042. Investigate both nodes before attributing all waits to
one draw. During the return the 15 sampled node 22 submissions after
frame 9400 had median 660 draws and 18.35 ms GPU time. The color foliage
compute in frame 11086 took 2.04 ms within that submission.

The original address-fault attribution is recorded on the iOS 16/17
compatibility branch at `117bfe2bc`. At 960×540, 60.235 isolated draw
142345, which matched operation 3 of the original 1440×810 p64:
task `a5288d0a6c4971fd`, mesh `3439aaa071d868ae`, fragment
`bd09ab5fc4fd7680`, 12 groups from zero. In 60.236 the isolated depth
clear of texture 21027 completed. Draw 151049, mesh `3500af98dd8372cb`
with fragment `4757b5b373a5406e`, was the faulting operation from the
old p112. The separate `066f5daf12e43c71` draw also faulted.

In the 60.233 foreground RGB capture, the initial bright pixels came
from the full-screen fragment `943d8c0ece545cc8` in pass 52250. Some
survived the opaque pass because the native depth mesh and compute
color mesh disagreed on coverage. Matching their replay paths restored
the foliage cover. A subsequent sky marker showed another surviving
sky-edge case; 60.237 restored early tests for the eligible opaque
fragments and eliminated that bright foreground region before bloom.

The TonTon compatibility framework builder includes the 60.500 renderer
sources, texture layout, and iPadOS memory profile. For a local 1.1.1
(v131072) framework using `b-70fa6008c58d`, run the builder with
`--retained-framework` to reuse the guest sections and their tables.

```sh
python3 scripts/build_tonton_compatible_framework.py --engine . \
    --retained-framework /path/to/DmGame0400486024DEC000.framework \
    --work /path/to/build --title 0400486024DEC000 --modules main subsdk0 sdk \
    --min-ios 16.1 --name 'The Legend of Zelda: Ocarina of Time' \
    --version 1.1.1 --package-version v131072
```

The resulting framework uses the installed game's matching shader resources
and per-game settings. The builder also accepts `--patched` instead of
`--retained-framework` with `--shader-chain b-70fa6008c58d` when the
matching rewritten modules are available locally. It builds without
installing to a device or taking a save directory as input.

## Fork: M2 iPadOS 16.1 checkpoint, 2026-11-17

Current, not passed: the verified v131072 replacement reused the installed
ROM image, changed nine resource files and its index, and preserved the
original save fingerprints. Classic chain `70fa6008c58d` remains pinned.
Build 60.128 rebuilt only the renderer object; the guest-code section hashes
match the previous framework.

The opening movie and first 3D sequence render. Transitioning into the first
controllable village scene still causes a Metal command-buffer GPU address
fault, initially reported in pass `p283 128x128 ccfff02a d130`. Its mesh
signposts record at most 13 groups, so this capture does not establish the
known above-1024 mesh-grid fault. Splitting ordinary render passes at deferred
release pressure lowered the pending-object count from 72,052 to 28 near
the fault, but did not remove the fault. The exact bad resource access remains
open; this is not an out-of-memory or stable-frame-rate pass.

All tests used scratch saves with cloud synchronization disabled. Diagnostic
overrides were removed afterward and the original save fingerprints matched.
The shader-validation retry reached the same `p283` GPU address fault and
later returned to SpringBoard. No precise shader-validation access report
was captured, so the invalid resource access remains unidentified. A separate
fragment-isolation run is diagnostic only and must not be presented as a fix.

The 60.161 M2 reload reproduced the village fault from a copy of the
existing save. An isolated check rebuilt only the two suspect classic
`70fa6008c58d` mesh libraries with index storage for 128 triangles in
threadgroup memory while keeping the declared 126-primitive mesh output
and reflection. The GPU still reported an address fault during the 3D
load, this time with faulted 1440×810 passes. The two original libraries
were restored and verified, and the original save fingerprints remained
unchanged.

A separate replay requested graphics scale tier 2 and a 960×540 window
using the original libraries. The faulted scene pass still measured
1440×810. Both replays reported a fault in a pass whose first two draws
paired `d9f51f9a3918a59b` with `792f87d4fb3b972d` and
`22a12b15649c3bfe`. The matching classic source and reflection are
available for those stages. The original game settings and save hashes
matched after the replay.
