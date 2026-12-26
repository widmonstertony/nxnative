# Frozen classic NVN backend

This is the classic NVN implementation from fork commit
`b5ac83de5c3c01ab30b3e0dbac8eaf32fe2f9b14`, kept as one coherent ABI.
All NVN translation units and headers select it together on iOS/tvOS 16/17;
`DM_NVN_MODERN_RENDERER=1` selects the current upstream implementation.
macOS uses the current upstream implementation unless a regression explicitly
sets `DM_NVN_LEGACY_RENDERER_TEST=1` for every translation unit.

The upstream owner registry, queue records, texture layout and reflection cannot
be mixed with the classic renderer's private registry. The wrappers prevent
that combination. The classic GL interop, audio lifecycle, signed image loader
and embedding tool are retained alongside this backend for the same reason.

Classic shader chain: `c6c6ac82aed1`, recorded in `dmsh_chain.h`. It is independent
of the current modern chain. Existing libraries are never relabelled or copied
into the modern chain. To compile fresh classic shader libraries, use the shader
tools and profile inputs at the pinned commit, with each title's own output.
The current root translator follows upstream and builds modern libraries.
Packing checks the backend chain and profile input stamps and refuses mismatches.
Classic multi-program embedding is not supported; use the modern renderer for
`PROGRAMS_TSV`. The retained game library uses its explicit namespace format.

Validation does not install builds on iOS devices or change existing game saves.

## Optional Metal 3 image for retained games

For the 60.599 builds of Arceus v262144, Violet v1 and The Witcher 3 v262144,
set `TONTON_CLASSIC_SHADER_BUILD=f949c23087c4` when running
`scripts/build_tonton_compatible_framework.py`. Each title retains its original
signed shader contract and its own fallback library. Leave the variable unset
for other builds.

Pack the matching iOS libraries with `dm/tools/pack_nvn_shader_image.py`.
Stage `b-f949c23087c4.img` in the game's `DM_MSL_DIR` alongside the original
library. Verify the image and companion files before publishing the directory
`b-f949c23087c4` last. It must contain the same `inputs.tsv` as the image,
the exact installed `shader_map.tsv`, the rebuilt `c1_full.tsv` and
`cb_extent.tsv`, and the companion directories from the M2 resource audit.
The renderer selects the image on the next launch. Missing or mismatched
stamps, mapping data or table headers leave the original library selected.

## Selective timing backport

The frame-step controller now follows the upstream bounded-average lateness and
clock-ramp recovery rules. The classic caller uses the loaded stub's `STEP_MAX`
contract and retains 60 Hz units; it does not enable modern 120 Hz pacing or alter
shader/reflection layouts. `t_fstep_legacy` runs the same simulated timing routes
as the modern controller. Source validation is separate from a device update.

## External presentation lifetime

The Vulkan surface bridge releases external textures after the classic present
queue and its GPU readers finish. It uses the private serial/residency registry,
without modern ownership records or the NVN-only deferred queue. The upstream
140-recreation scenario passes through both backend selections; mobile deployment
remains separate from this source check.

## Direct image acquisition and draw learning on iOS 16

In the classic direct NVN path, `DM_NVN_IMAGE_ACQUIRE=1` records the producer
fence of the first present that replaces each image, following the
[successor rule](../../../../docs/reference/frame-rate.md#an-acquired-image-comes-back-once-the-present-after-it-has-run).
Acquire waits for the image's own ticket. If the GPU read of that exact
texture serial and ticket completed, the sync still waits through the
replacement's producer fence. An absent successor or a missing, dropped,
failed or overwritten read receipt retains the global fence for the sync. The deferred queue keeps its separate acquire policy. Compare
`@exact_acq`, `@newer_acq` and `@acq_sync_ms` in the per-frame TSV. An exact
receipt by itself does not prove that the game avoided a wait.

The submit thread keeps speculative render pipelines separate until first
use. Only a draw that selects a prediction records it for later runs.
`DM_PSO_DRAW_ONLY=1` uses a separate `pso_draws.tsv` next to the default
user manifest. It warms ordinary vertex/fragment render entries only, omitting
standalone shader, compute, merged and fused replay records.
`DM_PSO_DRAW_ONLY=seed` reads only `pso_draw_seed.tsv` in the same directory
and keeps learning in `pso_draws.tsv`. This separates an approved subset
from new candidates even across application container moves. An explicit
`DM_PSO_USER` overrides the filename. `DM_PSO_MANIFEST=off` still disables
all replay. The first run with no draw list learns on demand.


## Large BC texture uploads

When the classic CPU fallback deswizzles BC6H or BC7 into a private linear
copy, `legacy_decode_staged` splits images of at least 65,536 pixels and
16 rows into four independent bands of block rows. All work joins before
cache publication or GPU upload. Small images, cache hits and direct
copies keep the previous path. The serial reference and the staging path
must agree on padding, partial blocks and both output formats for BC6H.
Run `python3 -m unittest dm.ios.tests.test_classic_kart_timing` on macOS
for these checks and the three-image acquire simulation.
