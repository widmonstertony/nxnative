# NARUTO SHIPPUDEN: ULTIMATE NINJA STORM 4 ROAD TO BORUTO (`01003F800CF5C000`)

Switch update 1.1.0 (v65536), SDK 8.2.1, NVN API 53.312, `main` build `d3016fc0c0402dfb70fba6b826ea772f`. CyberConnect2's engine presents through NVN and uses OpenGL ES 3.0 for the UI. The two renderers share textures and fences.

## What it needs

| Setting | Where | Why |
|---|---|---|
| 5 GiB reservation, 2.375 GiB alias region, 32 MiB system resource | [`game.tsv`](game.tsv) | The NPDM enables virtual address memory. A Mac boot measured a 2.03 GiB heap request. The configured heap region is 2.125 GiB. |
| NVN and GLSL libraries | [`gl_capture.tsv`](gl_capture.tsv) | The standard splitter finds 463 NVN stages, including 25 compute shaders. The game's OpenGL renderer compiles 387 GLSL stages at startup. |
| Modules `main`, `subsdk0`, `sdk` | [`game.tsv`](game.tsv) | `subsdk0` is NintendoSDK_movie. The host answers the GL imports. |

## Found on this game

- [An NVN sync fenced again exports a null GL fence](../../../docs/reference/rendering.md#an-nvn-sync-fenced-again-exports-a-null-gl-fence). The fix restores the title logo and button prompt.
- [A generated profile omits the OpenGL library from the app](../../../docs/reference/packing.md#a-generated-profile-omits-the-opengl-library-from-the-app). Both bundles need the OpenGL library for the game's UI.
- [A shorter mip chain lost the uploaded levels](../../../docs/reference/rendering.md#a-shorter-mip-chain-lost-the-uploaded-levels). The character colour maps are BGR565, which the view of the longer texture did not cover; characters drew black in battles and cutscenes.

### Retained iPadOS 16.1 build

On the M2, the provisional profile allowed 128 MiB for a 2,078 MiB heap
request. The compatible builder provides 2,176 MiB for that profile.
60.577 fetched the cloud save and reached the opening movie with skipped
draws. On 60.580 the picture was still black at frame 1,200 after the
intro despite a running frame counter. The installed OpenGL table had
337 stages. The matching 387-stage set reached the title on the older
iPad. On 60.587 the M2 loaded all 387 stages and accepted input through
Free Battle, team selection and stage selection. The screen flickered
between black and the game, and the characters lacked colour maps.
The retained version here is the regional build 010020100CF62000.

The classic renderer now checks the same physical pool, offset, descriptor
and block tiling before sharing a longer texture through a shorter view.
The `--encoder-order` test in `t_legacy_pipeline` covers uploads to the parent
after the view is created. For a flash investigation, `DM_NVN_TEST_SHIELD`
with `DM_CTL` keeps the drawable dark while `DM_NVN_REGLUM` and `shot` inspect
the game image before presentation.

With `DM_NVN_PIXEL_HISTORY_RANGE=298,5`, the 60.589 trace first diverged
at the four-vertex triangle strip using vertex shader `8fc304f4a52e0b8b_b`.
Frame 299 pass 4145 left colour 29 black and depth 31 at 1.0. Frame 300
pass 4163 wrote both before the copy to GL. Sharing a Metal queue did
not resolve the alternation. The last 900 presents contained 450 black
centre samples even though the counter reported 30 fps.

The vertex streams use a 36-byte stride and offsets of 0, 12 and 20
within each vertex. Both slots advertise 10 MiB even at a nonzero
offset. If the capacity extends beyond the last slot, 60.590 uses the
classic renderer's base-address lookup for the Metal binding. CPU copies
still require a valid range. The regression test covers all six bindings,
an unmapped base and an overflowing size.

On 60.590, frames 299 and 300 produced the same three colour samples
in the title sequence. The first 8,541 presentations included no isolated
black centre sample between two bright neighbours. In Free Battle against
the CPU, both teams rendered in colour. Movement, attacks and pause
worked on Hidden Leaf Village (After the Great Ninja War). The last
900 samples averaged 29.93 fps with no black centre samples. Early
battle windows averaged 27.6 and 28.3 fps.

The second run used normal display output without shader capture or
pixel history. The on-screen A button advanced through the download
warning. Offline play worked. A ten-hit combo and the on-screen pause
button were verified. Across 7,937 presents there were no isolated dark
samples. Frames 6,300 through 7,499 averaged 30.00 fps with no dark
centre samples. Entry still hit a 624.6 ms frame at 6,218, with 616.5 ms
in submit and present, 7.1 ms of GPU time and no new pipeline reported.

A repeat of the same stage on 60.590 measured 628.07 ms at frame 3,867.
The submit thread used 619.40 ms of CPU in 619.41 ms of wall time, with
no new shaders or pipelines. See [linear BC uploads](../../../docs/reference/rendering.md#linear-bc-uploads-stall-the-classic-submission-thread).

On 60.591 the GPU converted large linear BC uploads to ASTC. Across
261 frames around entry with the same teams and stage, peak frame time
fell from 628.07 to 53.32 ms and the 99th percentile from 106.3 to 34.6 ms.
The longest gap between displayed frames fell from 625.36 to 58.37 ms.
Peak submission CPU time fell to 13.49 ms. Movement and an eight-hit
combo worked. Frames 3,380 through 4,279 averaged 30 fps and the longest
frame in that interval took 34.54 ms.

On the M2 running iPadOS 16.1 and TonTon 60.594, the regional build
(`010020100CF62000`) kept the effective picture at 1600 × 900 in the
same offline battle with the per-game Docked setting. With only
`DM_OPMODE=1` in env.txt, the library applied its global Handheld
setting and the picture settled at 1120 × 630. Check the last
window crop after entering the match. Frames 4,701–8,100 averaged
29.95 displayed fps with four gaps above 50 ms (maximum 133.41 ms).
The first effects built pipelines and libraries on the submission
thread. Frames 6,001–8,100 averaged 30.00 fps with a longest gap of
41.69 ms, matching the earlier handheld sample. No frames were discarded
in either interval. The download warning still appeared.

## Frame rate

Storm 4 runs unpatched at its stock 30 fps (30.0 fps, 33.26 ms median in a 300-frame 1600 × 900 VS Battle sample on an Apple M4 Pro with macOS 27.2.1). The game already asks NVN to present on every refresh, while its display thread waits for two vertical blanks derived from the 30 fps content rate (`60 / 30`).

An earlier unconditional `patches.py` halved that display wait to one vertical blank while keeping the engine's 30 fps content rate and clamping Scaleform movie advances to at least one 30 fps tick on pad events. While the battle countdown clock stayed real-time (`98 → 90` in 8.01 s), combat, animations, and menus ran at roughly double speed, and because the patch was unconditional with no `FPS_CUT_MODE` / `FPS_STATE_OFF` hook, `DM_FPS_TARGET=30` could not restore 30 fps ([discussion #3475](https://github.com/seedds/nxnative/discussions/3475)). That patch has been removed; restoring 60 fps remains open pending a timing-scaled patch that also respects `DM_FPS_TARGET`.

## Mac gameplay

The packaged Mac app reached active offline combat on an Apple M4 Pro with macOS 27.2.1 at 1600 × 900. The match showed both Naruto fighters, their Sasuke and Sakura support portraits, and the village arena. The app exited cleanly. From Game Mode Select, open **Free Battle**, choose an offline versus match against the CPU, then pick both teams and a stage. On the Mac keyboard, J confirms and K goes back. The game presents its license on first launch before opening the mode menu.

The 500-frame window around the battle capture had a median frame time of 41.78 ms (23.9 fps). A later 300-frame window in the same run had a median of 33.28 ms (30.0 fps). The title ran at about 24 fps before and after the fence fix.

The Mac app and unsigned IPA for 1.1.0 both contain the NVN and OpenGL libraries and the full RomFS. See the separate iPad results above.

Startup logs a rejected GL sync deletion, a skipped NVN upload at mip level 6 on a texture with six levels, and a missing pipeline prewarm list. The pictured battle rendered with these warnings present.
