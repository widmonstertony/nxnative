import SwiftUI

/// The symbol before each setting's row (an SF Symbol's name, or one of `drawn`), by the variable the row sets.
/// Every row of dm/games/settings.tsv (Mac and iOS) has its symbol here, verified by test_launcher_storage.py.
enum Symbols {
    static let rows: [String: String] = [
        "DM_FPS_TARGET": "fps.bitmap",
        "DM_PRESENT_INTERVAL": "fps.bitmap",
        "DM_VARIABLE_STEP": "speedometer",
        "DM_FRAMEGEN": "film.stack",
        "DM_DYNAMIC_RESOLUTION": "square.resize",
        "DM_RENDER_SCALE": "arrow.up.left.and.arrow.down.right",
        "DM_OPMODE": "console.handheld",
        "DM_DISPLAY_RES": "tv",
        "DM_PRESENT_UPSCALE": "square.arrowtriangle.4.outward",
        "DM_UPSCALER": "sparkles",
        "DM_HDR": "sun.max",
        "DM_NVN_ANISO": "square.grid.3x3",
        "DM_LANG": "globe",
        "DM_AUDIO_MUTE": "speaker.slash",
        "DM_FULLSCREEN": "macwindow",
        "DM_SCREEN_MATCH": "display",
        "DM_PAUSE_ON_FOCUS_LOSS": "pause.circle",
        "DM_VIEWPORT_CUSTOM": "rectangle.inset.filled",
        "DM_VIEWPORT_SCALE": "arrow.down.right.and.arrow.up.left",
        "DM_VIEWPORT_X": "arrow.left.and.right",
        "DM_VIEWPORT_Y": "arrow.up.and.down",
        "DM_ROTATION": "rotate.right",
        "DM_SHOW_FPS": "gauge.with.dots.needle.67percent",
        "DM_TOUCH_HAPTICS": "hand.tap",
        "DM_MENU_BUTTON": "gearshape",
        "DM_SCREEN_ASPECT": "aspectratio",
        "DM_PAD_SWAP_AB": "a.circle",
        "DM_PAD_SWAP_XY": "x.circle",
        "DM_DESKTOP_CONTROLS": "desktopcomputer",
        "DM_MOUSE_CAPTURE": "cursorarrow",
        "DM_MOUSE_LOOK": "scope",
        "DM_MOUSE_SENSITIVITY": "slider.horizontal.3",
        "DM_MOUSE_INVERT_Y": "arrow.up.arrow.down",
        "DM_KEYMAP": "keyboard",
        "DM_PAD_MAP": "gamecontroller",
        "DM_RUMBLE": "water.waves",
        "DM_RUMBLE_GAIN": "dial.medium",
        "DM_RUMBLE_MIN": "line.3.horizontal.decrease",
        "DM_PAD_PRESS_TO_JOIN": "person.badge.plus",
        "DM_PAD_LETTERS": "a.circle",
        "DM_TOUCH_GAMEPAD": "hand.tap",
        "DM_KBD_PLAYER": "keyboard",
        "DM_PAD_BACKGROUND": "macwindow.on.rectangle",
        "DM_STICK_DEADZONE_L": "l.joystick",
        "DM_STICK_DEADZONE_R": "r.joystick",
        "DM_SW2": "gamecontroller",
        "DM_NETWORK": "wifi",
        "DM_MIC": "mic",
        "DM_MIC_GAIN": "mic.and.signal.meter",
        "DM_PRESENT_SNAP": "square.3.layers.3d",
        "DM_PSO_MTL4": "bolt",
        "DM_PSO_PREBUILD": "hammer",
        "DM_PSO_WARM_MAX": "flame",
        "DM_NVN_ENC_THREAD": "cpu",
        "DM_NVN_PREFETCH": "bolt.horizontal",
        "DM_BC6H_RGB9E5": "square.stack.3d.up",
        "DM_FPS_HOLD": "timer",
        "DM_METAL_HUD": "chart.xyaxis.line",
    ]
    /// Symbols drawn here: the system has none for a frame rate, and its console symbols are a TV or a controller, not the console
    enum Drawn {
        case squares([String])   // rows of squares ("#")
        case console             // a handheld console: its body, its screen, a stick and a button
    }
    static let drawn: [String: Drawn] = [
        "fps.bitmap": .squares(["###.###.###",
                                "#...#.#.#..",
                                "##..###.###",
                                "#...#.....#",
                                "#...#...###"]),
        "console.handheld": .console,
    ]
}

/// A row's symbol: an SF Symbol, or one drawn here (Symbols.drawn), in the colour the row gives its symbol
struct RowSymbol: View {
    let name: String

    var body: some View {
        switch Symbols.drawn[name] {
        case .squares(let rows):
            let unit: CGFloat = 1.5
            Canvas { canvas, _ in
                for (y, row) in rows.enumerated() {
                    for (x, square) in row.enumerated() where square == "#" {
                        canvas.fill(Path(CGRect(x: CGFloat(x) * unit, y: CGFloat(y) * unit, width: unit, height: unit)), with: .foreground)
                    }
                }
            }
            .frame(width: CGFloat(rows.first?.count ?? 0) * unit, height: CGFloat(rows.count) * unit)
            .alignmentGuide(.firstTextBaseline) { $0[.bottom] + 0.75 }
        case .console:
            Canvas { canvas, _ in
                canvas.stroke(Path(roundedRect: CGRect(x: 0.7, y: 0.7, width: 18.6, height: 11.1), cornerRadius: 3.4), with: .foreground, style: StrokeStyle(lineWidth: 1.3))
                canvas.fill(Path(roundedRect: CGRect(x: 5.6, y: 3.2, width: 8.8, height: 6.1), cornerRadius: 1), with: .foreground)
                canvas.fill(Path(ellipseIn: CGRect(x: 2.3, y: 3.3, width: 2.2, height: 2.2)), with: .foreground)
                canvas.fill(Path(ellipseIn: CGRect(x: 15.5, y: 7, width: 2.2, height: 2.2)), with: .foreground)
            }
            .frame(width: 20, height: 12.5)
            .alignmentGuide(.firstTextBaseline) { $0[.bottom] - 1.6 }
        case nil:
            Image(systemName: name)
        }
    }
}
