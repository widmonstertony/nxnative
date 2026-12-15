# iOS 16 / iOS 17 compatibility status

## M2 on iPadOS 16.1 (2026-12-15)

The TonTon 60.586 test covered [Mario Kart World](../dm/games/0400C3F00006E000/README.md#m2-ipados-161-v0-moo-moo-meadows).
The repaired ground textures were visible on Moo Moo Meadows. The kart
crossed the lap line and the gear menu returned to the library. With 3,500
local draw records, 16,800 frames averaged 39.68 fps at thermal state 2.
There were 70 frames over 100 ms. Of those, 69 involved no new pipelines
or libraries. The run included an off-course black transition followed
by recovery. Sustained 60 fps and the long CPU stalls remain open. The
device-specific draw list is not part of the source tree.

The first three games below were retested on 60.587 through 60.594. The other rows retain the 60.580 results. A ready entry alone does not verify play.

| Game | Last observed result on M2 | Still open |
|---|---|---|
| [Storm 4](../dm/games/01003F800CF5C000/README.md#retained-ipados-161-build) | 60.591 reached offline combat in the Hidden Leaf Village. The longest entry frame fell from 628 to 53 ms | Download warning, other modes |
| [Fate/stay night](../dm/games/010023301E41C000/README.md#classic-ipad-renderer) | 60.588 rendered the prologue and advanced through 38 confirm presses | Later chapters |
| Fate/EXTELLA LINK | 60.594 averaged 29.99 fps over 9,000 Story frames, including a 99-hit combo | Cold start with expanded seed, later battles and thermal throttling |
| Grand Theft Auto V | Mode selection | Sandbox play |
| Ocarina of Time | Kokiri Forest movement at 648p, 27.4–27.8 fps in three windows | Sustained 30 fps when hot |
| Pokémon Legends: Arceus | Walking in Jubilife Village at 30 fps | Verify the timing update on device |
| Pokémon Legends: Z-A | Walking in the city at 60 fps in five windows | Combat and extended thermal testing |
| Pokémon Pokopia | Walking after reload at 59.9 fps in seven windows | A 3.63 s loading hitch |

### Fate/EXTELLA LINK first attack

On 60.591, a 266-entry list prepared successfully, but the renderer
still built 46 pipelines during 160 frames of movement and attacks.
On frame 4,558 it built ten in 200.7 ms. The frame took 234.57 ms.
The old renderer counted differences in inactive blend state that the
preparation step had already discarded.

The 60.592 build retains the 1.0.2 game modules and uses the merged
classic renderer for consistent pipeline keys. The installer verifies
the shader map, translation inputs and module tables. It can seed an
empty manifest without replacing a custom list or user learning data.
All 267 entries prepared in 254 ms with a fresh learning file.
Repeating the same movement and light/heavy attacks created no new
pipelines or libraries. Frame 3,449 still took 68.16 ms, including
36.79 ms for eleven first uploads. The longest interval between
displayed frames fell from 212.62 to 45.86 ms across the two samples.

60.593 adds up to three spare upload slots only for LINK. Each slot
waits for its own command buffer to complete before reuse. A burst of
cube conversions used all three spares during the first combo. Peak
upload time fell to 6.09 ms. The 160-frame sample (3,659–3,818) had
a 59.68 ms maximum frame time, a 41.69 ms maximum presentation interval
and no new pipelines or libraries. Over 900 frames from the same start,
combat averaged 28.75 fps. The game still pauses during stage loading
and opening the pause menu can exhaust the spare slots.

### Fate/EXTELLA LINK crowd rendering on 60.594

The classic renderer ended a render pass before reading each freshly
uploaded vertex palette as a storage buffer. One crowd frame bound 252
palettes of 912 bytes and 19 of 5,232 bytes. LINK now binds the latest
complete update directly from its submission ring when Metal confirms
a read-only vertex storage pointer at slot zero. Partial overwrites and
unverified access still require the original barrier. The pending
copies still land in order when the render pass ends.

In two 259-frame crowd samples, 60.593 frames 3,400–3,658 and 60.594
frames 2,101–2,359, average render passes fell from 386 to 20 and median
GPU time from 35.54 to 8.11 ms. Both ran in handheld mode with the
same 720p crop and MetalFX. The second sample averaged 1,020 draws
per frame compared with 978 in the first.

Frames 2,101–11,100 included tutorials, movement, active skills and Moon
Drive. Mean throughput was 29.99 fps and the 99th percentile display
interval was 37.52 ms. One first-use pipeline on frame 2,670 took
48.1 ms to compile. The longest display interval was 50.03 ms and the
longest internal frame was 82.32 ms. No frames were discarded. This
run used the 267-entry seed at thermal state 0. The updated 304-entry
seed includes the additional observed states. Its next-launch behaviour
has not been measured.

## Local M2 checks on iPadOS 16.1 (2026-12-14)

### Fate/EXTELLA LINK on 60.588

The 1.0.2 build (010051400B17A000) had 11 of 298 vertex sources.
The missing four observed during startup were 056ca78665001618,
576e84570df892ef, 680fb433e2a74aff and f0be84f08ce9219e. We kept
the originals and added the other 287 after reproducing each installed
Metal library byte for byte. The local translation inputs and outputs
are not distributed. To verify candidates, use
`dm/ios/tools/recover_nonpoint_sources.py BASE OUTPUT --source-dir DIRECTORY`.
Repeat the option for additional translator versions.

The M2 loaded the title menu, the save list, the story selection screen
and the opening battle. Movement and both attack buttons worked.
At frame 9,900 the reported rate was 29.0 fps. A first-use pipeline
and two libraries coincided with a 162 ms frame. The pipeline cache also
reported a serialization failure and retained the previous archive.

### TonTon 60.580

The retained M2 installation now includes the 1.4.3 Tears of the Kingdom
scene wrapper and the Animal Crossing 3.0.3 timing patch. All 28 library
entries reported ready. Only these two games were run on this build.
Checks of file contents in five save directories and image metadata
matched before and after the update. No game image was transferred.

- **Tears of the Kingdom.** Reloaded the same castle basement autosave.
  The jump vertex variant took 0.2 ms with launch-time source warming.
  With the original hold policy, loading changed the hold to two refreshes
  from present 2762 to 4497. With extra holds off, the first complete
  window after loading reached 60.0 FPS. Across frames 3601–42300, 129
  windows measured 59.9–60.1 FPS, zero display drops and a worst window
  display p99 of 20.85 ms. Each of the last 21 game-time samples measured
  1.000 times wall time. Scene scale went from 0.72 to 0.66 and then
  0.60. System thermal pressure remained nominal. This run included
  stick movement, jumps and stationary observation. It does not cover
  sustained serious thermal pressure, surface exploration or combat.
  Loading still took 352.5 ms at frame 3399 with 321.9 ms of pipeline
  creation. Compressed texture, index buffer and pipeline archive warnings
  remain.
- **Animal Crossing.** At the airport, frames 1201–8100 measured
  59.9–60.0 FPS in 23 windows with one display drop. A advanced the
  Chinese dialogue. A separate read trace matched the sizes and FNV-1a
  hashes of all four SpeedFix files. Save sync reported no local or cloud
  save. No island was created, so island movement remains untested.

Device build 60.577 listed 28 ready entries. Readiness checks packaging.
It does not establish sustained gameplay. The Z-A profile uses a 16:9 camera
and HUD for a fitted 16:9 MetalFX picture. The same city save on 60.575 and
60.576 showed a circular minimap after disabling the second aspect correction.

The classic Metal upload path reuses a shared buffer of up to 4 MiB per
completed upload slot. In the Arceus village check the counter reached 6,144
reuses and 5,550 MiB of cumulative allocations avoided. These are allocation
counts, not a change in peak memory or a sustained frame-rate measurement.

The original Storm 4 v1 profile left 128 MiB for a 2,078 MiB heap request.
The isolated build profile now provides 2,176 MiB. It loaded a cloud save
and reached the opening movie. Missing GL shaders still cause skipped draws.
Fate/hollow retains its GL manifest field and reached slot selection after
cloud fetch. The slots displayed START. Emiya reached its title screen with
the original matching shader inputs, and Witch reached story text using the
matching retained module layout. Ocarina's 648p thermal target remains
unverified with this update.

Follow-up on the same M2 and build, with no game image replacement:

- [Animal Crossing](../dm/games/01006F8002326000/README.md) rendered the
  airport and advanced Chinese dialogue with A after restoring 3,735
  verified raster sources. No new character was created.
- [Mario Kart World](../dm/games/0400C3F00006E000/README.md) passed the
  frame 176 GPU fault and reached the animated title with per-game
  manifest replay off. A cold compilation stall remains. The corresponding
  source default was compiled separately for iOS 16.1 and 17.0.
- Samurai Remnant reached the title at the 42-second sample and still
  displayed 30 FPS at 87 and 147 seconds. No code change was needed to
  reach the title. Battle was not tested in this run.
- [Tears of the Kingdom](../dm/games/0100F2C0115B6000/README.md) reached
  the underground opening, then reloaded the autosave after a six-shader
  repair. The touch stick moved Link down the stairs. This triggered an
  in-game autosave and exposed one more missing pixel shader, since restored.

### M2 frame pacing on 60.577

Tears of the Kingdom 1.4.3 used a per-title target of 60, 60 Hz presentation
and fixed 0.72 scene scale. At Hyrule Castle's underground stairs, 105
successive 300-frame windows (4201–35700) measured 59.9–60.0 FPS with one
display drop. Loading at frame 4063 took 736 ms. At present 35745 the OS
reported serious thermal pressure and the host capped at 30. The second run
started capped and recovered to 60 at present 3984.

Two missing jump-effect shaders were restored between runs. On the second
run, frame 5853 took 432.6 ms, including 414.9 ms of pipeline and library work.
Frames 6001–14100 included repeated movement and jumps and measured 60.0 FPS
in all 27 windows with zero display drops. This covers the opening area only.
The native adaptive controller and offline vertex variant require a new
host. The 60.580 route above uses a separate per-game controller and
launch-time shader warming on the retained host.

## Published source

[`main`](https://github.com/widmonstertony/nxnative/tree/main) is the default branch for
all platforms. It includes the history of `ios16-ios17-compat`, the iOS 16.1 and
17 classic renderer, and the optional modern Metal 4 target.
The [README game table](../README.md#tonton-gamebox-game-fixes-and-verification)
has the current device evidence.
Start with the [build and installation guide](ios16-ios17.md).

## Upstream integration and resource compatibility

Upstream `372a8d8a0404bd0d0bdc9928a674b0d9c0104b5e` was fetched and fully merged
on 2026-11-01, including the previous full integration through `8ea27784`.
The merged upstream changes include the bounded Need for Speed Bundle 2 reader
and independent mmap/mprotect failure fixtures; the fork retains its alias
exposure checks.
This is a merge, not a rebase or a claim that merely fetching updated the fork.
Use isolated, pinned upstream builds for new releases. Do not update a deployed
game's shader chain merely because the fork's source branches are synchronized.

The full integration preserves signed executable mappings and per-game
frameworks, legacy shader reflection/atomic companions, input semantics,
Chinese settings and exact-build observation IDs. Existing frozen builds and
installed resources retain their original identities. The merged shader chain
is `aefa4b269cfc`: **complete matching resources must be rebuilt per game before
shipping a new host from this source**. Old `ea90` resources cannot be relabelled.
The source merge itself did not replace installed applications.

## Build targets

| Setting | Deployment minimum | Capability boundary |
|---|---|---|
| `DM_IOS_RENDERER=legacy` | iOS/iPadOS 16.1 | Traditional Metal; strict per-game resource checks |
| `DM_LEGACY_TARGET=a10x` | Inherits legacy minimum | Older-GPU companions required; unsupported layered/sampler/image operations block delivery |
| `DM_LEGACY_TARGET=m2` | Inherits legacy minimum | Tested M2 iPad capability selection; not an A10X fallback |
| `DM_IOS_RENDERER=metal4` | iOS/iPadOS 26.0 | Modern backend on compatible hardware; experimental optical-flow interpolation |

Source for other platforms is retained. Later Switch 2 phone and iPad results
are recorded per game in the README; upstream Mac results are not device proof.

## Device evidence and open work — 2026-11-01

The following are user/device observations from this fork, not a blanket list
of supported titles. Installation, shader compilation and successful gameplay
are recorded separately. Older [renderer checkpoints](ios16-compatibility.md)
remain available as historical evidence.

| Game / target | Confirmed evidence | Remaining limits |
|---|---|---|
| Need for Speed / M2 and Air | User confirms gameplay after missing runtime shader resources were delivered | Intermittent scenery artifacts and audio stalls reported; no complete performance/stability pass |
| Pokken / M2 | User confirms picture restored after matching runtime stages were supplied | Broader scenes, A10X and long-run stability not certified |
| Animal Crossing / M2 | User confirms playable | Air executable-image repair installed; post-update gameplay unconfirmed |
| Witcher 3 / M2, iPadOS 16.1 | User now confirms playable after full SDK, shader companion, binding and installed entitlement repairs | 30 FPS and remaining picture anomalies reported; frame timing and rendering still under investigation |
| Arceus / Air | User confirms third-person picture restored in the unified app | Reproducible task-end null-object crash remains open; diagnostic tracing is not a root-cause fix |
| Arceus / A10X, iPadOS 17.7 | Not installed | Two layered vertex and eighteen sampler-limit paths fail the resource audit |
| Z-A / iPhone/iPad | Multiple device packages installed with code/table/save readback | Do not infer all scenes or older-GPU combinations are stable from installation |
| Tsukihime / M2 and Air | Matching resources audited and hosts compiled | Complete resource delivery and gameplay not verified |
| Other newly built titles | Several shader builds completed | Per-device resource audit, signed host/table binding, delivery and user testing still required |

Full-game performance and correctness need the actual game/version/device.
A successful source build, IPA, cover, directory or FPS counter is not a
playability result. Broad frame-rate removal is still being validated against
each game's simulation clock; no stable 120 FPS is promised.

## Non-Switch runtimes in TonTon

GTA uses a separate native engine, not the Nintendo conversion pipeline.
The current Dawn integration requires iOS 17 or newer; an iOS 16 renderer port
is still open. Air engine packaging does not establish complete data delivery.

Full Red Alert 2 and Yuri's Revenge are being integrated through a separate
static x86 recompilation/Win32 compatibility route. Both native engine
frameworks compile for iOS 16.1. M2 non-game probes verify memory, fonts,
storage and framework loading without calling the game entry. SDL lifecycle,
return-to-library, input, suspend/resume and full campaigns still need work.
The existing browser/Wine route can start but has severe performance problems;
it is not presented as the finished native solution.

## Validation scope

The full upstream merge passed 110 tool/iOS Python test files (1,020 cases),
37 graphics Python files (189 cases), the production host suite and 284 real
legacy GPU checks. Optional dependency skips remain. Five-profile unified-host
Xcode builds passed for both deployment targets, iOS 16.1 and modern Metal 4.
Those are unsigned synthetic fixtures without commercial assets; they were not
installed or presented as working game releases. The five-game regression
harness was attempted but blocked by missing local game builds, so no complete
five-game gameplay result is claimed.

Screen XBAY layout and Backbone printed-letter semantics are preserved.
Keyboard J=A / K=B / U=X / I=Y and Return=A / Backspace=B are retained; hardware
keyboard/controller presence hides touch controls. Chinese labels preserve
underlying configuration values. Frame generation is experimental image optical
flow, not native MetalFX frame interpolation. Game assets, extracted code,
shader libraries, keys, saves and signing credentials are not distributed here.

## M2 original-chain recovery — 2026-11-17

M2 build 60.128 targets iPadOS 16.1. The device reconnect changed its network
address; it did not justify resending existing ROMs. The refreshed shelf
reports 26 of 28 entries ready. This is a resource preflight, not a gameplay
pass. Emiya and Arceus remain blocked by incompatible frameworks.

- **Fate/Samurai Remnant:** original chain `a3a5cfdab59c`, profile inputs
  `27b06696f9dc`. The continuation's 10,391 queued keys are complete; this
  excludes historically completed libraries that are not physically recovered.
  The installed Half2 adapter and a hash-bound source companion removed the
  observed vertex-input/source failures. Fourteen actual scene-requested groups
  were built with the frozen chain for 16.1 and installed as 63 small files.
  The retest reached the first assassin battle with the player, enemies and
  terrain visible at about 30 FPS. A prior isolated run also checked movement
  and an attack advancing the stance tutorial. Full-log review found five
  additional cutscene keys: these were compiled and installed as 19 small
  files, with SHA-256 readback; the subsequent visual retest is pending.
  Buffer-texture alignment, texture-type and integer-vertex warnings remain.
- **Tears of the Kingdom:** same original chain, profile inputs
  `ed3afea18bbf`. Its 8,306 queued continuation keys are complete. The 60.127
  isolated run reached the underground stairs, showing Link, Zelda and the
  environment; controller input moved Link. Later scenes and sustained frame
  rate have not been certified.
- **Ocarina of Time:** the v131072 replacement reused the installed ROM, with
  nine resource changes and an index update. Its first controllable village
  scene still causes a GPU address fault on 60.128. Shader-validation and
  fragment-isolation attempts did not produce a root-cause fix. See the
  [device finding](../dm/games/0400486024DEC000/README.md#fork-m2-ipados-161-checkpoint-2026-11-17).

Samurai and Tears retain conservative bindings generated from their exact
original-profile maps: every C1 bank is exclusive/full and CB extents are not
narrowed. Their identity stamps explicitly describe partial libraries. No
modern-chain table or library was relabelled. All completed isolated runs
used scratch saves with cloud sync disabled; original save fingerprints
matched after cleanup. New scene-only deltas do not reset the primary build
checkpoints. The Mac build page records installation and scene tests separately.

## iPad launch audit — 2026-11-21

The installed M2 build 60.128 reports 26 of 28 entries ready. Emiya and
Arceus are blocked at framework preflight: their signed manifests identify
chains `11f9fb19e60d` and `ea90ed511690`, while the shared renderer expects
`a3a5cfdab59c`. Samurai and another ready title report missing or mismatched
non-point sources. The first controllable Ocarina scene remains open.

The A10X build 60.120 reports 14 of 24 entries ready. Its retained logs
show distinct failures: Mario Kart World lacks its signed title framework
and the embedded fallback aborts on missing `__DM0LmainW`. Naruto requests
a `0x81e00000` heap against a `0x8000000` cap. Need for Speed Hot Pursuit
crashes in `objc_retain` after rendering a scene. Pokken's command-buffer
assertion has an [encoder-ordering candidate](../dm/games/0100B3F000BE2000/README.md#classic-metal-encoder-ordering-2026-11-21).
Each requires its own device check. The audit read the current shelf and
the last retained game logs. It did not launch games or change saves.

After the audit, three Samurai non-point sources were recovered from the
original 16.1 build. The installed library and reflection files matched the
backup by SHA-256 for every recovered source. The source files and their
manifest were verified after import. The subsequent launch did not produce
a fresh title log. Diagnostic overrides were restored and the original save
fingerprint matched.

The M2's 60.128 app still shows the legacy shelf. That release reused the
60.127 host executable and replaced only the Ocarina framework. The A10X
60.120 app already shows the wide banner and vertical artwork grid. The shared
library source for that layout compiles for an ARM64 iPadOS 16.1 deployment
target with availability checks. A follow-up confirmed that the M2 bundle
already contains the previously shipped artwork library. Its entry in the
executable's dynamic-library list was lost when the legacy host was reused.
The re-linked 60.129 candidate restores that one entry to the original M2
executable while preserving its 37 file-backed sections byte for byte.
The installed app's developer team signed the candidate for iPadOS 16.1.
The app-only delta reused the M2's existing installation cache. On 2026-11-22
the M2 registered 60.129 and opened the wide artwork banner and vertical game
grid, which matched the old iPad's 60.120 shelf. The installed app files,
run-time frameworks, game files and original save fingerprints were checked
before and after the update.

## Upstream integration and iPad crash fixes — 2026-11-22

The source now includes upstream `3dd1f7a6`. The legacy renderer keeps its
shader chain, and the modern chain is `aa98ae5541fa`. The merge combines
Ocarina's render-scale and GPU-only memory-pool changes with the fork's
window sizing and real-time clock support. The memory-pool and capture
fixtures ran on Mac. The iPad village-scene GPU fault still needs a device
retest. The disk-full shader cache tests verified removal of partial outputs
and preservation of an existing complete image.

- **Pokkén on A10X** — End texture blits before starting the render encoder,
  preserving the command-buffer fence between them.
- **Need for Speed Hot Pursuit on A10X** — Retain transient texture views
  through resource declaration to address the recorded `objc_retain` crash.

The classic GPU suite passed 299 checks, and the modified renderer compiled
for iOS 16.1. On the old iPad's existing 60.120 installation, scratch-save
tests reached the Need for Speed opening video after about 78 seconds and
the Pokkén title sequence after about 54 seconds without reproducing an
exit. The tests did not cover a race or battle, and the two new renderer
fixes still need an in-game test after installation. The original saves
matched their fingerprints after both tests.

On M2 60.129, Ocarina reached its opening movie with a scratch save. The
retest did not reach the village GPU-fault checkpoint. Crisis Core
reproduced an immediate abort before rendering: its main module has
`PATCH_OFF=-0x2000000`, and the signed execute mapping returned read-only
permissions on iPadOS 16.1. The experimental `DM_IOS_SIGNED_FRONT=1` legacy
layout places the front patch and code in one signed image and maps only the
data hole writable. A local iOS 16.1 link and code-signing check preserved the
exact original code, patch and writable-section bytes for all three modules.
This layout requires its matching loader and shader chain before delivery.

The later M2 60.130 test reproduced an allocation failure when replacing
pages inside the signed image. Build 60.132 changed the protection of the
reserved data hole in place. It passed that abort and ran through video
decode, but rendered black because its retained renderer looked for loose
shader files while the existing 3.15 GB library is an image. Build 60.133
restores the image reader without changing the image, the guest modules or
the iPad's saved data. Fourteen legacy vertex companions were verified
against the exact Metal libraries in that image. With the companions, the
title screen and new-game setup render on the M2. Ocarina's 60.132 retest
reached the village transition with MetalFX and a 0.5 render scale. The GPU
still faulted in a 128×128 pass using fragment shader `ccfff02a2829b620`.
The village is unverified.

The old iPad finally registered 60.131 after its installer had already
reported failure. Both runtime frameworks and the original game images and
saves passed read-back checks. The Need for Speed 60.120 race log showed
eleven missing shader keys and an omitted vertex draw. Those stages were
rebuilt at iPadOS 16.1 on the retained `a3a5cfdab59c` translation chain.
The final signed 60.131 package and its 697-entry map verified on-device.
Four additional vertex companions removed the observed variant warnings. A
[single fragment library update](../dm/games/010029B0118E8000/README.md#menu-text-on-older-apple-gpus-2026-11-22)
restored the text prompts and labels on the old iPad. The original game image
and saves passed read-back checks. The 3D car preview has a separate issue.

### A10X launch audit after 60.134 (2026-11-22)

All 21 installed game images had a corresponding signed framework in the
old iPad's 60.134 installation. The previously missing Mario Kart World
framework was the only framework added in this update. The existing game
images, save fingerprints and both Need for Speed patches verified afterward.

[Mario Kart World](../dm/games/0400C3F00006E000/README.md#a10x-launch-boundary-2026-11-22)
and Pokopia both load their signed modules, then fault at an authenticated
return in their Switch 2 SDKs. The Pokopia device log reports SIGILL at
`sdk+0x1520bc` and the instruction word is `d65f0fff`.
The other 20 locally inspected framework packages had no matches for those
return instructions in their guest text sections. This inventory verifies the
signed components and distinguishes the known Mario Kart fault. Individual
gameplay results for other titles still require a device run.

The in-place A10X updates lowered both instruction families. Mario Kart
World 60.137 and Pokopia 60.140 then reached Metal pool initialization.
Their respective 2.37 GiB and 3.42 GiB buffers exceeded the device's 1 GiB
single-buffer limit. Neither run reached its title screen. The cached
game images and original save fingerprints verified on both updates.

The classic renderer now registers oversized pools logically and creates
page-aligned zero-copy views only as a binding needs them. On the Mac, 100
classic Metal checks and 12 depth/stencil checks passed. The renderer also
compiled for iPadOS 16.1 with an A10 target. The Pokopia 60.144 device build
was relinked on the installed `a432daafc3d0` chain with all six A10X guest
sections unchanged. Installation completed after the device bridge timed
out, as confirmed by MobileInstallation and by reading back the new
framework. The original game image and save fingerprints matched.

60.144 passed that pool initialization on the A10X and rendered more than
600 frames. The system then moved the app out of the foreground. The
matching Jetsam report names `DmIOS` and gives `per-process-limit`. The
same termination recurred with 540p and handheld mode requested. The log
recorded the settings, though it did not confirm a game-side scene cap.
There was no second oversized-buffer assertion in either test.

60.146 tested file-backed guest memory on the same Pokopia chain. The
isolated run stayed in the foreground for more than two minutes and passed
3,500 frames, without the earlier Jetsam termination. The screen still
showed only black behind the controls. This mode was diagnostic and the
temporary override was removed. A second run without MetalFX remained
black after 5,100 frames. Its log names 60 missing per-slice shaders. The
original sources and libraries were recovered for those 60 keys, but all
failed the current exporter's proof rules for per-slice execution. No
unproven sources were installed. Mario Kart World on the same installed
bundle still used its own renderer and reproduced the 2.37 GiB buffer
registration failure. Naruto loaded the signed framework and entered the
guest. Its 2,078 MiB `SetHeapSize` request exceeded the retained 128 MiB
heap region. The guest then terminated during a write with `SIGBUS` at
`sdk+0x50a380`, before drawing. The installed images and original saves
verified after both isolated runs.

60.149 replaced only Mario Kart World's framework with an independent
renderer on the existing `b88c9e5f457c` shader chain. Its six signed guest
sections matched the previous build. This run registered the 2.37 GiB pool
and then hit `SIGILL` at `main+0x343b4a4`. That instruction was `LDSET` in
an old address-rewrite stub. The current rewriter lowers atomics in newly
generated stubs, but the archived image still contained 141 such instructions
across its three modules.

60.150 lowered those retained instructions and registered in place after
MobileInstallation finished its 501.52-second install. The isolated game
got through that instruction and opened its audio renderer. It then aborted
when Metal refused a separate 64.625 MiB no-copy pool that spanned multiple
guest VM regions. The same refusal occurred with file-backed memory disabled,
at the same reported Metal allocation of 4,041.73 MiB. Neither run reached
the title screen. Installed image identities and original save hashes
verified.

60.151 registered classic-renderer pools lazily on A10X and lowered the
window granule to 64 KiB. On the iPad the same Mario Kart World installation
got past the 64.625 MiB pool and submitted more than 212 frames. It stopped
when the first NVN2 mesh draw required a GPU with native mesh shaders
(Apple7 or Mac2). No race was verified on A10X. The game image and original
saves verified after the run. The classic renderer's 113 GPU checks passed
on the Mac.

60.153 kept Pokopia on `a432daafc3d0` and checked its layered companion
index against that embedded chain. On the A10X the game drew its opening
animation and reached the Simplified Chinese language confirmation screen
at about 35 FPS. Three sampler compatibility companions were later
installed after their original library and reflection hashes matched.
The first playable map remains unverified.

The same old iPad build gave Naruto a 2.12 GiB guest heap region. Its
2.03 GiB allocation succeeded and it drew four frames. It then aborted
when the retained host reached OpenGL texture sharing and NVN/GL sync
functions it did not implement. Animal Crossing cleared framework
preflight with an exact-match guest image, shaders and runtime tables.
Adding the shared fonts took the game further, to graphics initialization
and a GPU fault before readable gameplay. The shelf increased from 14 to
15 launchable entries. Game images and original save hashes verified.

60.156 backported OpenGL texture sharing and cross-queue synchronization
into the old iPad Naruto framework. The same startup replay showed the
opening movie and submitted at least 2,700 frames. The final measured
interval ran at 30 FPS. Combat remains unverified. Animal Crossing's
companion index and six matching libraries let the renderer reach frame
95. Metal then rejected a set of render targets requiring 48 bytes of
pixel storage on this device, which supports 32 bytes. Some non-point
and Tier 1 sampler companions are still missing. Both runs restored
their diagnostic settings and verified the original saves.

A subsequent isolated Naruto test loaded 337 rebuilt OpenGL shader entries
from the game data directory. More fragment variants were requested after
that initial batch. Metal then aborted in the OpenGL upload path when
it encountered BC3 on the A10X. The classic GL renderer now uses the
existing CPU BC decoder on hardware without native BC textures, keeping
the original GL format for upload validation and preserving sRGB and alpha.
60.160 verified the signed framework and passed the same BC3 upload on
the old iPad. Naruto reached the title and the initial save-creation dialog
at about 30 FPS with an isolated save, then reached the game's first-run
agreement. Combat was outside the completed check.

Another 60.160 run captured 50 missing fragment shaders. The iPadOS 16.1
library expanded to 387 entries, with the binding reflection of all 337
existing entries unchanged. The old iPad loaded the expanded library and
rendered the title at about 30 FPS without a missing-shader message in
that replay. Combat remains unverified. The in-place update replaced two
shader files and verified the game image identity and original saves.

The next isolated 60.160 run reached the first-run BANDAI NAMCO agreement.
Declining returned to the title, before a local battle. The old iPad had
no existing local Naruto save to clone for this check.

The A10X shelf reported 14 launchable entries out of 24 on 60.146. The
other ten failed framework preflight. Nine declared a different shader
chain from the shared runtime, and the tenth also lacked a module table
matching its installed resources. Shelf availability does not exercise
the game or guarantee a successful launch.

### M2 Crisis Core first battle (2026-11-22)

On 60.133, the title, new-game setup and opening movie render. The first
battle loads additional pipelines and reaches the guest's fatal allocation
path. The abort stack passes through `main+0xdf7da8`; its enclosing code
references the Unreal out-of-memory message. Reserving 8 GiB of guest alias
address space and testing a 256 MiB texture-streaming pool still produced
the abort. Both settings were restored afterward. Sixty-five non-point
shader companions matched the existing on-device libraries and were installed
without replacing the shader image. A fresh run with all 65 installed
reproduced the same allocation abort at the first battle. The allocator
retries growing its page pool before reaching `main+0xdf7da8`. The 60.141
trace reproduced the same guest abort. The SDK page calls sampled before
it returned success, with roughly 11.5 GiB of process memory still
available.

The 60.143 device build gave Crisis Core 512 MiB more in its application
pool and reused the existing shaders. With an 8 GiB alias reservation for
the diagnostic run, it passed the allocation abort and entered the first
battle tutorial. The HUD and prompts continued to draw, but the 3D scene
behind them remained black. The test used an isolated save and restored the
previous settings afterward.

### M2 Ocarina village transition on 60.133 (2026-11-22)

The same isolated save reproduced the Metal GPU page fault at the village
transition with MetalFX and a 0.5 render scale. The binding capture for
fragment `ccfff02a2829b620` shows a 4×4 2D texture at register 8, while the
shader expects a 3D texture. The legacy adapter logged the incompatibility
and still bound the 2D texture. The faulty draw also uses a nonzero base
vertex. The capture identifies what to isolate in the next replay. The
village has yet to render successfully on this iPad.


### M2 Ocarina same-scene retest on 60.139 (2026-11-22)

The earlier 60.136 candidate used an older runtime that opened the wrong
shader directory and lacked the audio-device service. It was replaced
in place. The 60.139 build reused the six signed guest sections and the
installed `70fa6008c58d` shader chain. The build included a depth-one texture adapter for the same village load. The replay reached the same render pass, then
reported Metal command-buffer error 8. The final samples recorded about
14 GiB of GPU allocations and over 23,000 deferred releases. The village
still did not render. The original save fingerprints matched the baseline.

60.142 forced earlier submission boundaries and waited for deferred
releases between render passes. The retry still returned Metal error 8 at
the village transition. GPU allocation reached 14,791 MiB and one pass
accumulated over 85,000 pending releases before the boundary. The
experimental renderer is retained as a local candidate.

The same 60.143 runtime reproduced the failure in handheld mode with a 0.5
render scale and MetalFX. It played the opening, then returned Metal error 8
while streaming the village. The final sample reported 14,014 MiB of GPU
allocations. The diagnostic overrides were removed after the run.

60.145 also returned Metal error 8 in the same village load with an
experimental in-pass retirement option. Metal's allocation counter went
higher in that run. The option was used with an isolated save and was
removed afterward.

60.147 tested 12 GiB of file-backed guest memory in the same isolated
village transition. The render log reached Metal error 3, a GPU address
fault in pass `p283 128x128 ccfff02a d130`, after allocating 8,548 MiB of
GPU resources. It did not reach playable control. The original save
fingerprints matched after the diagnostic override was removed.

60.148 also backported strong ownership for transient Metal texture views
to the pinned renderer, preserving all six signed guest sections. The same
village transition left the game in the background before showing a usable
scene. Metal's allocation counter reached 19,579 MiB against more than
21,000 resident root textures. No matching system crash report was captured
in this run. The original save fingerprints still match.

60.152 left provably unwritten render targets unallocated in the dynamic
descriptor table. The M2 replay left 43 targets unallocated during the
transition. Metal still reported error 8 while loading the village. GPU
allocations reached 15,905 MiB with 82,268 deferred releases in the final
sample before the fault. The replay used an isolated save, and the original
save fingerprints matched afterward.

60.154 added submission boundaries after texture copies under pressure.
The same village load stayed black. The recovered log recorded 16,850 MiB
allocated and more than 114,000 deferred references in one submission.
The queue first reached a safe cut at a render-pass boundary, with 127,479
references waiting. The device service disconnected during that run.
After reconnection the diagnostic settings were restored and the original
save fingerprints matched.

60.155 filtered plain 2D descriptors out of array-texture tables before
resolving them. The same village load still returned Metal error 8.
The final allocation sample reached 18,003 MiB. Original saves verified
after the isolated replay.

60.157 coalesced repeated references to the same resource behind a fence.
The replay still hit Metal errors 8 and 3 during the village load.
60.158 also evicted idle finalized textures from the pinned renderer.
The same replay stayed black without a Metal command-buffer fault through
the observation window. The last renderer allocation sample was 8,531 MiB,
and a few of the final frames took more than two seconds. A compute shader
was absent from the installed map. The original save hashes matched after
restoring the test settings. Village control and frame rate remain unverified.

A second 60.158 replay used 128 draws between splits instead of one. The
village stayed black and the GPU still reported no command-buffer fault
during the check. The missing compute shader, `d17eefaff4f0bc23`, was
identified in the installed RomFS by its content key. The retained shader
translator reproduced it, but Metal 3 for iPadOS 16.1 rejected three image
`atomic_fetch_or` calls. The compatible image-atomic companion used by this
runtime was validated for unsigned addition. This compute shader also reads
push constants at bank 24, while the companion's reflection validator only
accepts banks 0 and 2. A buffer-backed OR variant compiled for iPadOS 16.1
and made a valid Metal 3 pipeline on the Mac. Build 60.161 installed the
signed companion in the title framework and validated its read-only uniform
binding and push constants. The external copy targets iOS 18.0. The update
verified the original game images and save fingerprints. The subsequent
village replay stopped on a Metal GPU address fault in the 128×128 render
sequence. It did not establish successful execution of the new dispatch or
reach playable control. The isolated test settings were restored.

On 60.161, temporarily dropping fragment `ccfff02a2829b620` still led to
a Metal address fault at a 720×405 render pass with zero draws. The
`d17eefaff4f0bc23` compute encoder subsequently appeared as completed in
Metal's encoder status. Its rendered output remains unverified. This replay
also restored the game settings and verified the original save hashes.

The next replay enabled Metal validation and observed the black village
transition through its capture window. That run logged frames taking
1–2.3 seconds each and produced neither a playable village nor a Metal
validation finding. The original game settings and save hashes verified.

The same build also reproduced the GPU address fault after loading a
copy of the user's locally synced Kokiri Forest autosave. The first
failing encoder was a 128×128 pass drawing meshes `65d281ec666939bc`
and `ca5e29acf2872384`. Both installed libraries matched the retained
versions with triangle-index guards. A replay with color-attachment
discard elision disabled also faulted in 128×128 passes, this time on
draws using vertex shader `d14e32c25680db7b`. Both runs restored their
temporary settings and verified the original saves.

### M2 Ocarina village transition on 60.168 (2026-11-23)

The physical M2 replay used a copy of the same Kokiri Forest save on
iPadOS 16.1. The candidate routes the faulting task family through Metal 3
compute and indexed rasterization with the original fragment stage. Its
matching task and mesh companions use the existing `70fa6008c58d` shader
chain. The replay passed the previous 128×128 fault and logged no new
Metal command-buffer page fault.

The classic renderer also adopts upstream's idle-order eviction for
finalized textures. The previous replay recreated one 576×576 texture
across thousands of uploads and hit a 14,199 MiB Metal allocation guard.
The 60.168 replay passed those repeated uploads, finished additional
submissions and stayed around 10,150 MiB in the last samples, with at least
6,500 MiB of measured process headroom over that interval. The screen
remained black through the 265-second check. The village and movement
remain unverified. The signed framework update preserved all six embedded
guest sections, existing game images and the original save hashes.

The separate predictive-pipeline replay progressed through scene
submissions but produced two Metal address faults in a 4096×4096 shadow
pass. In a 61-second frame, the measured GPU work was 0.86 seconds and
new pipeline compilation was under 10 ms. The diagnostic replay also
counted allocations around individual render operations and forced
selected draws into separate encoders. That timing prompted a further
replay with those diagnostics disabled.

Two independent thread captures, including the replay with diagnostics
disabled, resolved the presentation thread to `legacy_use_resource`.
The old overflow list scanned thousands of prior declarations for each
binding. The replacement uses an expanding hash table for each encoder
and preserves the accumulated read, write and sample flags. The 42,319
sanitizer checks and 116 real Metal reflection and readback checks passed.
In a synthetic Mac replay with 4,096 resources across 600 draws, CPU time
for this helper fell from 1.088 seconds to 0.004 seconds with the same
declarations. The signed 60.169 M2 build advanced beyond the previous
stall and rendered the hearts and movement prompt from the same save
copy. It was around 1 FPS, with a black 3D scene and no GPU address fault
in the captured run. The game image and original save hashes matched
after the test.

The 60.170 replay showed the HUD earlier. 60.171 added indirect mesh calls
and faulted on 1440×810 passes. In 60.173, a recovered non-point shader
source matched its retained Metal 3 library digest. The replay still
showed a black 3D scene and faulted in a pass using the villager and leaf
materials. The compressed target did not satisfy the BC4 render-view
candidate's constraints.

60.174 ported [the upstream object-grid split](https://github.com/seedds/nxnative/commit/09dcb627)
to seven matching Metal 3 mesh companions. A local Metal validation
fixture confirmed exact output for eight cases, including 1,771 and
3,072 workgroups, a zero count and overflow. The M2 replay still faulted
in 1440×810 render passes. The sampled input included zero-work indirect
records. 60.177 waited for the GPU-written count and issued only positive
native grids. That removed the empty-grid fault. A separate 1440×810
fault remained in the forest leaf pass (vertex `5088c9ab1ccd796e`,
fragment `c7134b77a6f0dac5`). The compressed render view was identified
as a single slice of a 3D BC4 texture. The follow-up Metal fixture rendered
its raw blocks into that slice, decoded 32 selected texels, and verified
64 texels in adjacent slices were unchanged. The fix still needs the
village check on M2. These replays verified unchanged local saves and
restored the temporary shader and game settings.

60.179 decoded the BC4 volume slice on the iPad and reached additional
village draws. It initially reported 17 missing same-chain mesh
companions. Replacing those companions for the scoped replay removed the
missing-library reports. The village still failed in GPU submission.

60.180 captured the per-encoder Metal status from the indirect-count
readback command buffer. The two faulted encoders were 1440×810 passes
immediately after issuing positive draws with object shader
`99280b7b8aae78df` and mesh shaders `65a079a285d693a0` and
`eb021183bf9b0092`. Each draw requested 413 object groups. A replay with
bounds checks on both shaders' output indices reproduced both faults.
The original Kokiri Forest save hashes and game image identities were
verified after the in-place update and the replay. A visible, operable
village remains the release criterion.

60.182 ran the two failing foliage mesh stages as Metal 3 compute and
indexed draws. The first two 413-object dispatches each expanded to 1,414
mesh groups. Both original encoder faults were absent in that scoped
replay. A heavy frame still took 51.5 seconds, including 0.64 seconds of
GPU execution, and the screen remained black. Increasing the batch size
on 60.184 did not materially reduce the longest frame. The original game
image and save hashes verified after the in-place installs.

A separate 60.184 replay used [the upstream subgroup-parameter rewrite](https://github.com/seedds/nxnative/pull/3069)
on the two same-chain native mesh libraries. The first previous fault did
not recur in that replay. The second foliage encoder and a later raster
encoder still reported address faults. Original save hashes and settings
matched after both scoped tests.

60.185 retained the upstream native mesh variant for the first draw and
used compute for the second. The scoped Kokiri Forest replay completed the
second draw without the earlier foliage encoder fault. Its CPU measurements
were 4.02 ms for the task/checkpoint and 0.79 ms for mesh and raster encoding.
A later 1440×810 raster encoder still reported an address fault across a
batch of 163 draws. The screen was still black. The replay ended at 6%
battery and verified the original save hashes and restored settings.

### M2 Pokopia cold launch on 60.143 (2026-11-22)

The installed independent runtime loaded from the game shelf with an
isolated save and reached the Chinese language-selection screen. The last
300-frame sample measured 59.9 frames per second and a 16.99 ms median frame
time. The log confirmed a 960×540 cap on the 3D scene's dynamic lists. The
present path still fed the 1920×1080 composite to MetalFX. This run covered
startup and the language menu. The first playable map, face editor and
long-run audio were outside its scope.

A 60.147 continuation reached the rendered Ditto wake-up prompt with no
application exit and no audio underruns in the captured intervals. It used
a copy of the local save, with cloud sync off. The original save hashes
matched. This run ended before the face editor and first playable map.
The archived face-fix libraries, reflection files, and tables still match
all 87 device-side hashes on 60.148.

On 60.148, an isolated run reached the face editor with the 960×540 scene
cap and spatial MetalFX enabled. It rendered the facial features, but the
preview still showed black clothing and arms. The iPad rejected two
render pipelines with an internal compiler error: `d9baed7ec28d3f7e_b` /
`45afc24df093ab72_b` and `9b42a7d8889b9cd8_b` / `8743dd823fc8e863_b`.
Both source pairs compiled in a local M4 pipeline probe. The relationship
between the rejected pipelines and the dark preview is unconfirmed.
Removing the unused point-size output from both triangle variants did not
clear either error on the M2. That diagnostic ended at the character
confirmation screen. The original companion sources and their manifest
were restored and the save hashes matched.

On 60.152, two replacement fragment libraries built specifically for
iPadOS 16.1 at Metal optimization level zero still reproduced the black
clothing and arms in the face editor. Changing the face color left the
artifact visible. The same render pipeline compilation error was recorded.
The original libraries were restored and the original save hashes matched.

An additional 60.154 trial bounded the constant arrays in those fragment
libraries and their two matching vertex source companions. It used the
highest proven static index for each shader. The same pipeline compilation
errors were logged before the replay reached the face editor. All four
temporary shader changes were reverted and the original saves verified.

On 60.161, returning a scalar float from `45afc24df093ab72_b` for the
R8Unorm render target still produced the same Metal compiler error. The
replay covered the language menu. The original library and save hashes were
verified after restoring the temporary settings.

Removing position invariance from the two triangle vertex companions on
60.161 left both pipeline errors in place. The replay advanced through
language confirmation to Ditto's opening animation. It ended before the
face editor. The original vertex sources and manifest were restored and the
original save hashes verified.

A further 60.161 replay cloned the locally available save and still
started at language selection. It reached the same beige face option in
the face editor and reproduced the white band over the eyes. The capture's
pass log showed skipped draws from both rejected pipelines, in the
768×432 single-channel target and the 1920×1080 color/depth target. The
test used an isolated save and verified the original hashes afterward.

On 60.161, the same-chain fragment rebuild with Metal optimization
disabled still reproduced the R8Unorm pipeline compilation error during
Ditto's opening and reached the character selection screen. The
original libraries, settings, and save fingerprints were verified after
the trial.
