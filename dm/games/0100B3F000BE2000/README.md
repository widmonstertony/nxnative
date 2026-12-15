# Pokkén Tournament DX (`0100B3F000BE2000`)

The Switch update `v458752` displays version 1.3.3. The [profile](game.tsv) loads `main`, `subsdk0` (GLSLC), `subsdk1` (NintendoSDK_movie), and `sdk`. The game uses Bandai Namco's engine, Nintendo SDK 4.4.1 and NVN 53.313.

## What it needs

- The game requests a 3.14 GiB heap, which fits in the profile's 3.25 GiB heap region. Its NPDM declares no system resource for virtual address memory. The rewriter applies the existing SDK 4 VammManager rules. The game module needs no cuts.
- The game sets NVN depth to near zero. The profile uses the same convention for pipeline prebuilds. It keeps the game's own present interval.
- The two supplied Battle Pack licenses were recognized and mounted by the existing add-on handling.

## Found on this game

- [GLSLC outputs in Bandai Namco DRP archives](../../../docs/reference/shaders.md#glslc-outputs-in-bandai-namco-drp-archives) (resolved). The shaders in `NX/shader/effect.drp`, `NX/shader/shader.drp` and `NX/font/font.drp` restore the opening movie and the startup dialog text. All 201 shader stages built for the Mac.
- [An unbound uniform slot reads the zero bank](../../../docs/reference/rendering.md#an-unbound-uniform-slot-reads-the-zero-bank) (open). The host reports slot 8 unbound for several opening and title shaders and supplies its zero bank. The Switch-side binding values and any visual effect remain unverified.

## Mac testing

The development build ran on an Apple M6 Mac mini with macOS 27.2.1 and Xcode 27.2 (27B52), using a 1280×720 window, the Metal HUD and a 60 Hz display. The opening movie averaged **59.7 FPS** over 13.4 seconds, the title averaged **59.7 FPS** over 7.6 seconds and the 3D partner selection averaged **59.7 FPS** over 12.6 seconds. Measurements use on-screen display intervals.

The run covered trainer dialogue, the name-entry applet, avatar registration, 3D partner selection and arrival at the Ferrum Region map with audio enabled. Combat, the base version and the iOS runtime remain unverified. Final Mac and iOS packages were skipped.

## Running on the Mac

Pass the game's NSP folder to [`scripts/build_ipa_from_nsp.py`](../../../scripts/build_ipa_from_nsp.py) with `--platform mac`. Add `DM_METAL_HUD=1` to its launch command to show the Metal HUD. The title screen prompts for **L + R**.

## TonTon iPad compatibility

- [Legacy depth prediction](../../../docs/reference/rendering.md#legacy-depth-prediction-and-secondary-blend-sources): fragment `6d348d1e77602543_b` reports the same invalid-depth error for both depth-less and Depth16 descriptors. The shared precompile guard is GPU-regression tested.
- The A10X log also records unbound vertex constant bank 1 and an address fault. The unified zero uniform bank prevents the unbound read from sharing the writable storage sink; installation alone does not prove the game is fixed.
- [Missing captured stages](../../../docs/reference/shaders.md#captured-nvn-stages-missing-from-the-offline-map): M2 captures `7f80dae1c4528abc`, `c0eb687c3323a8ea`, `2e5f3ae7af089b5c`, and `264c9a364b6ad468` have verified control/code identities. Only the first shares an exact code area with existing static programs; no alias to a similar shader is used. All 158 stages in the augmented external profile translate successfully. Rebuild and device installation are tracked separately from gameplay, which the user tests.

The minimum-16.1 legacy host `20261029.2` was installed on both iPads with code/version readback. The augmented-resource `20261029.3` update is installed on both devices. The user still reports black on M2; the new log no longer reports those four missing stages but still reports unbound constants. Resource completion alone did not fix the picture.

### Compact binding replay repair (2026-10-29)

[Compact buffer bindings](../../../docs/reference/rendering.md#compact-buffer-bindings-lost-by-legacy-replay)
were silently discarded by this game's frozen legacy host. The production
recorder/replay regression passes 252 checks; the old host fails all 112 compact
binding checks. Minimum-16.1 build `20261029.5` includes the shared host repair
without changing the frozen shader chain. Packaging and device installation are
in progress; this does not establish a corrected picture or gameplay.

Device confirmation: both iPads have `20261029.5` installed with code/version
and saved-state readback. The user confirmed that M2's picture is restored after
relaunch and Start. This confirms the compact binding repair for that scene;
full gameplay, A10X rendering and performance remain unverified. The next M2 log
still exposes additional runtime stages, so coverage is not complete. Five
additional exact captures were saved and validated outside the repository. The
expanded matching 163-stage macOS/iOS set compiles successfully; a later host
rebuild and package must carry it. The installed `.5` still contains 158 stages,
and the user's current game was not interrupted.

### Classic Metal encoder ordering (2026-11-21)

An A10X iPad running Gamebox 60.120 aborted at `enc_r_begin` after 9,000
frames. Metal reported an encoder already active on the command buffer.
The classic renderer could open a blit after the initial pass boundary while
preparing textures. Render encoder creation now ends that outstanding blit
through the existing fence path. The Metal validation regression copies a
pixel to the attachment then verifies a load/store pass preserves it. The
classic suite passed 299 checks on macOS and the renderer compiled for iOS
16.1. Packaging for the deployed shader chain and the A10X scene retest are
still open.

On the A10X iPad running iPadOS 17.7.11 and Gamebox 60.172, the
training arena loaded and attack input registered damage. The arena
and health bars drew at 43–48 fps. Both fighters were invisible, so
the arena does not yet pass gameplay validation.
