# GTA V on iPadOS 16

The existing GameBox engine is used on iOS 17 and newer. For iOS 16,
build the UIKit and Metal iOS port as an embedded framework. Start with
upstream gta5-ios-port v1.5.2 (commit
`60b1a226bc46a33da3d84c33007a10b6eb1be7aa`) and apply
`gta-v1.5.2-embedded.patch` there with `git apply`.

Run `python3 reuse_release_shaders.py ORIGINAL_IPA UPSTREAM_CHECKOUT` to
reuse the original release's Metal library and matching reflection data.
From the upstream `app` directory run
`python3 Scripts/prepare_tonton.py --mirror OWNED_GAME_MIRROR`, then
`xcodegen generate --spec project.yml` and build the
`TonTonGTAEmbedded` target for iphoneos. Embed and sign the resulting
framework inside the GameBox app. Existing game and save data remain
under `Documents/Games/gta5/UserData`.

The release-only GameBox touch-layout editor can be updated with
`contrib/tonton/apply_per_title_touch_layout.py RELEASE_SOURCE_ROOT`
against the version of the release source with `TouchLayoutEditor.h`.
The library host must compile using the generated multi-title profile.


For the release GameBox source with the existing Chinese mode picker,
also apply `gta-v1.5.2-gamebox-picker.patch` after the embedded patch.
Apply `contrib/tonton/gtav-release-shared-picker.patch` in the release
GameBox source snapshot that already has `TonTonGTAVModeStorage.h` and
the Air mode picker. Use these two optional overlays together; the
older checked-in host still expects the base embedded entry point.
The shared picker passes story or sandbox and the seven existing
per-game graphics values to the embedded iPadOS 16 engine. It uses
the same game directory and does not migrate or duplicate saves.

## Optional Metal 3 frame generation

After applying the embedded and mode picker patches, run
`python3 add_frame_generation.py UPSTREAM_CHECKOUT` before XcodeGen.
The script stages the same optical flow shader and midpoint encoder used by
the classic iOS presenter. For a standalone archive, pass `--gfx PATH_TO_GFX`
to point to the included `gfx` directory. Regenerate the project after
adding the new Objective-C source. The Xcode target is `PlayGTA5Native`
and its product is `TonTonGTAEmbedded.framework`.

Select 30 FPS in GameBox before starting the game. Turn on frame generation
in the embedded graphics settings. The engine retains its 30 Hz clock.
The renderer submits the producer, midpoint and original frame in order
on the same queue. The option is off by default. A source larger than
1920 × 1080 pixels, an unsupported texture or a failed compute pipeline
disables synthesis.
