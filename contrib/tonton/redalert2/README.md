# TonTon Red Alert 2 on macOS

These adapters add native screen input and two artwork slots to an existing private Mac build. They use the same [reviewed host and toolkit revisions](../../../dm/ios/RA2Native/README.md) as the iPad bridge. Keep the retail launcher, generated images, executable code, lifted sources, local build folders and user data outside this repository.

## Integrate the host

Start with the private host's clean macOS project and its existing SDL2 and media dependencies. Use a fresh build directory per edition. For example, from this repository's root, with absolute paths in `HOST`, `PCRECOMP`, `BUILD` and `RETAIL`, configure the base edition with

```sh
adapter="$PWD/contrib/tonton/redalert2"
cmake -S "$HOST" -B "$BUILD" -G Ninja \
  -DPCRECOMP="$PCRECOMP" -DRA2_TARGET=game \
  -DCMAKE_PROJECT_ra2_INCLUDE="$adapter/TonTon.cmake" \
  -DTONTON_RA2_LAUNCHER="$RETAIL/RA2Launcher.exe"
cmake --build "$BUILD"
```

For Yuri's Revenge use `-DRA2_TARGET=gamemd`. The include checks the toolkit's SDL source and creates a build-local copy with a direct-touch recognizer on the Cocoa content view. Use an unmodified toolkit checkout. Existing mouse and trackpad input still goes through SDL. AppKit delivers points and the host applies its Retina and letterbox transform once.

| Direct input | Game input |
| --- | --- |
| Tap or drag | Left click or selection box |
| Two-finger tap | Right click at the midpoint |
| Two fingers moving together | Right drag for map scrolling |
| Losing focus, resizing or cancelling | Release any held button |

## Package the artwork

The optional launcher argument adds a `tonton_covers` build target. It reads the owner's launcher as data, verifies the three embedded PNGs by digest and renders two 1280 by 720 JPEGs. Unknown artwork fails before rendering. To regenerate only the covers, run `cmake --build "$BUILD" --target tonton_covers`.

Copy `TonTonResources/TonTonHero.jpg` and `TonTonResources/TonTonBanner.jpg` from the build folder into the corresponding app's staging `Contents/Resources` before signing. The hero reserves space for the launcher's own title. The card includes a Chinese title. The library respects player artwork choices and can use the bundled files without a network connection or a populated artwork cache. The local library identifiers are `5241322D42415345` for the base game and `5241322D59555249` for the expansion.

## Tests

Run these commands in this directory. The second test needs a desktop session and SDL2 available through pkg-config. It opens a hidden window, checks registration and sends synthetic contacts through the SDL queue. Actual finger tracking still needs a touch screen.

```sh
tmp="$(mktemp -d)"
clang -std=c11 -Wall -Wextra -Werror test.c -o "$tmp/gestures"
"$tmp/gestures"
clang -fobjc-arc -framework Cocoa Smoke.m -o "$tmp/window" $(pkg-config --cflags --libs sdl2)
"$tmp/window"
```

The TonTon front-end test is `RedAlertArtworkTests` in the adjacent NX2Apple package.
