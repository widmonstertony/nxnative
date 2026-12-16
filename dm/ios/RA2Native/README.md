# Native Red Alert 2 platform adapter

The native iOS adapter shares a TonTon library with other cartridges. Its
two private frameworks are separate from the BoxedWine fallback. The deployment
target of a packaged game also depends on the linked frameworks and SDK.

The reviewed engine is `sp00nznet/redalert2-recomp` at
`4ecdea4dd12729696d5fe0a4296c49202695bc3e`, with `sp00nznet/pcrecomp` at
`ef3f0da6e08a8eb7a3f869273f3df071ca8d7373`. Game executables, lifted game C,
retail assets and saves must remain outside the repository. Keep the licenses
and corresponding source requirements of each linked dependency with builds.

`prepare_runtime_overlay.py` checks the two affected source files against that
pcrecomp commit and writes an independent overlay. It never changes the
toolkit. Compile its `gdidc.c` and `kernel32.c` **instead of** those two toolkit
files, and also compile `IOSPlatform.m` with ARC and Foundation/CoreText.
All other HLE source files remain unchanged.

`MainBridge.c` supplies the native entry symbol while the reviewed desktop
entry is renamed to `ra2_desktop_main`. It checks the UIKit main thread,
arguments, and configured writable settings directory, and calls
`SDL_SetMainReady` before the engine. It rejects the desktop recorder's
subprocess option and `--args` files, which the desktop entry expands before
option parsing and could otherwise use to bypass that guard. Tests compile the
production bridge with a stub engine; they never enter the commercial game.
This is an entry guard, not the complete TonTon lifecycle
or save-file integration.

The font adapter asks CoreText for a readable system font file, preserving
game-registered fonts. It supports Latin Windows-family substitution and a
Chinese fallback without spawning `fc-match`, downloading fonts, or copying
system font assets. Failure to obtain a readable file is explicit (`NULL`).

## Building the two phone engines

From this directory run the following with local dependency checkouts, an
unmodified SDL2 tree and a new output directory.

```sh
python3 prepare_phone_overlay.py "$GAME" "$TOOLKIT" "$SDL" "$OUT"
```

The generator reads the pinned engine sources using Git and checks all three
UIKit sources by digest. In a **private copy** of SDL2, replace the three
`SDL_uikit*.m` units in `src/video/uikit` with the generated files. Add the
overlay to the header search path. Build static SDL2 for iOS with ARC.
The view calls `TTMapZoom` in the replacement renderer.

For each edition compile the generated main, mods, screen, gdidc and kernel32
instead of their desktop counterparts. Use the edition's own recomp_target.h.
Compile main.c with `-Dmain=ra2_desktop_main`. Link MainBridge.c, IOSPlatform.m,
PhoneWindow.m and Workspace.m, using ARC for Objective-C. Export
`TonTonRedAlertPrepareFiles`, `TonTonRedAlertMain`, `SDL_iPhoneSetEventPump` and
`TTBindHostWindow` from both RedAlertBase.framework and RedAlertYR.framework.
The launcher binds the presenting scene for the duration of the engine call.

Build the library with `DM_LIBRARY_HOST` and `DM_RA2_NATIVE`, compile
`Engines/TonTonRedAlert.m`, and embed and sign both frameworks. Include the
local game cards, license files, NativeRetail and NativeRetailManifest.json.
Set TonTonNativeRetailRevision to the lowercase SHA-256 of the manifest.
After signing the embedded frameworks and before signing the outer app, run
`python3 finish_phone_bundle.py "$APP" "$COVERS"`. This indexes the final
binaries and installs redalert2.jpg and yurisrevenge.jpg as card fallbacks.
Documents/LibraryArtwork overrides the bundled images.

A full bundle can reuse a previous workspace when the marker format and edition
match and every immutable retail file matches the authenticated manifest.
Only that edition's editable INI can differ. An incompatible workspace is left
in place and launch stops. A retained-only package still requires the exact
revision as described in ../Engines/README.md. No save migration is performed.

## Controls

Tap to click, drag to select, or tap with two fingers to right-click. Moving
two fingers together deflects the map cursor by 22% of travel, limited to
17.6 points. A 64 ms pause recenters it. A pinch magnifies the displayed
viewport around the fingers from fitted size to 2.25 times that size. This
does not change the game's field of view. Drawing, hit testing and pointer
warps use the same destination rectangle. macOS keeps its own drag behavior.
