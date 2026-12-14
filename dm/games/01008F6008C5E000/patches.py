"""Select Trinity's native 60 fps default for Pokémon Violet."""
from engine_patches import trinity_refresh_rate

MATCH_CUTS = {'main': trinity_refresh_rate}
BINDING = [{
    'what': 'Trinity 60 fps refresh rate', 'now': 'engine', 'goal': 'engine', 'purpose': 'frame rate',
    'why': "Violet opts into Trinity's FPS60 default. The host already honors the interval the engine requests",
    'checked': 'the refreshRate parser matches Violet 1.0.0 and 4.0.0 and Scarlet 4.0.0. Violet 4.0.0 selects a one-refresh interval and a 16.67 ms engine step on Mac',
}, {
    'what': 'Scarlet and Violet indoor movement accumulators', 'now': 'game', 'goal': 'game', 'purpose': 'frame rate',
    'why': 'Two game-owned Lua loops use a fixed 30 Hz step during indoor motion. The packer matches their typed constants and aligns them with the 60 Hz engine cadence.',
    'checked': 'both loops match on Scarlet and Violet 1.0.0 and 4.0.0. Scarlet 4.0.0 no longer flickers in the Mac bedroom while the player moves and the camera follows',
}]

# Exact original instructions verified in the owned Violet 4.0.0 main NSO.
# Reference: Fl4sh9174/Switch-Emulator-Ultrawide-FPS-Mods; no code-cave writes.
OBS = {"709bfd66115298640155fcc4979dba15": [
    # Same Trinity duration and clock ABI as Z-A; the interval setter is inlined.
    (0x2b7a784, 26, "fd400400", "Violet base-clock record: original ldr d0,[x0,#8]"),
    (0x2b7a868, 27, "39430109", "Violet interval: w20 is the display code, w22 the adaptive clock candidate"),
    (0xcf11ec, 33, "6ea7e406", "Device camera scale in saved S16 after the original LDR"),
    (0x192bd30, 34, "2d408500", "Device HUD rectangle through saved x8; original LDPs retained"),
]}

BINDING += [{"what": 'Violet 4.0 clock and interval observation sites', "now": "build", "goal": "unreviewed", "purpose": 'frame rate', "why": "Both original instructions, the interval context and the duration table must match this exact build."},
           {"what": 'Violet 4.0 camera and HUD observation sites', "now": "build", "goal": "unreviewed", "purpose": 'rendering', "why": "Exact instructions and offsets are verified only for the registered builds; general matching has not been reviewed."}]
