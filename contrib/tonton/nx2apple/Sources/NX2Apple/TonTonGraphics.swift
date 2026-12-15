import Foundation

/// Only the game's own launch settings are persisted. No generated bundle, save
/// location, display mode, global default or shader cache belongs to a preset.
struct TonTonGraphics {
    static let storm = "010020100CF62000"
    let choices: [(row: LaunchSetting, value: String)]

    init?(title: String, settings: [LaunchSetting], generationAvailable: Bool = true) {
        let title = title.uppercased()
        var wanted: [String: String] = [:]
        let docked = ["DM_OPMODE": "1", "DM_PRESENT_UPSCALE": "metalfx"]
        let adaptive = ["DM_FPS_TARGET": "60", "DM_FPS_HOLD": "on"]
        switch title {
        case "01001F5010DFA000", "01006F8002326000", Self.storm: // Arceus, Animal Crossing, Storm 4
            wanted = docked
            if generationAvailable { wanted["DM_FRAMEGEN"] = "1" }
        case "0400A3A01EE4C000", "01008F6008C5E000", "0100B3F000BE2000", // Pokopia, Violet, Pokken
             "01005E6010114000": // Today's Menu
            wanted = docked
        case "0100F43008C44000", "010029B0118E8000", "0100B8E016F76000", "0400C3F00006E000": // Z-A, Hot Pursuit, NieR, World
            wanted = docked.merging(adaptive) { _, new in new }
            if title == "0100B8E016F76000" { wanted["DM_DYNAMIC_RESOLUTION"] = "1" }
        case "0100F2C0115B6000", "0100D09016C6A000": // TotK, Crisis Core
            wanted = adaptive
            wanted["DM_PRESENT_UPSCALE"] = "metalfx"
        case "0400486024DEC000": // Preserve the game's temporal path, no second spatial pass.
            wanted = ["DM_UPSCALER": "metalfx-temporal"]
        case "0100B0701AA78000": // Samurai Remnant: only the compatible host exposes this pair.
            wanted = ["DM_PRESENT_UPSCALE": "metalfx"]
            if generationAvailable && settings.contains(where: { $0.env == "DM_PRESENT_UPSCALE" && $0.accepts("metalfx4k") }) {
                wanted["DM_FRAMEGEN"] = "1"
            }
        case "010070E022546000", "010023301E41C000", "0100FD0010BD8000", // Fate and Re:Zero
             "010057A01E4D4000", "04003F40232DE000", // Tsukihime and Age of Imprisonment
             "01008BC024FDE000", "0100751018DBA000", // Steins;Gate Re:Boot and Witch on the Holy Night
             "0100FFE0241AC000", "01003CC0253DE000": // Study and Immortality
            wanted = ["DM_PRESENT_UPSCALE": "metalfx"]
        default: return nil
        }
        if ["01001F5010DFA000", "0100F43008C44000", "0400A3A01EE4C000",
            "01008F6008C5E000", "0100B3F000BE2000"].contains(title) {
            wanted["DM_NVN_ANISO"] = "16"
        }
        // Do not activate interpolation on a new build that added an engine FPS selector.
        if settings.contains(where: { $0.env == "DM_FPS_TARGET" }) {
            wanted["DM_FRAMEGEN"] = nil
        }
        choices = settings.compactMap { row in
            guard row.storeBacked, let v = wanted[row.env] else { return nil }
            guard row.accepts(v) else { return nil }
            return (row, v)
        }
        if choices.isEmpty { return nil }
    }

    func matches(_ store: SavedChoices) -> Bool {
        choices.allSatisfy { store.current($0.row) == $0.value }
    }

    // This build submits at 30 fps but advertises interval one. Set the host
    // period only for that build with generation on. This is not DM_SCREEN_MATCH.
    static func presentationRate(title: String, version: String, settings: [LaunchSetting],
                                 enabled: Bool) -> String? {
        guard title.uppercased() == storm, version == "1.1.0", enabled,
              settings.contains(where: { $0.env == "DM_FRAMEGEN" && $0.accepts("1") }),
              !settings.contains(where: { $0.env == "DM_FPS_TARGET" }) else { return nil }
        return "30"
    }
}

extension SavedChoices {
    static let outputEnv = "DM_PRESENT_UPSCALE"
    static let confirmed4K = "tonton.graphics.confirmed4K"

    // Old presets and manual choices wrote exactly the same value. "initialized"
    // says the option was offered, never who chose it. Only offer a decision when
    // both outputs are valid. Missing keys (including Reset) stay missing.
    func outputForReview(_ preset: TonTonGraphics) -> LaunchSetting? {
        guard let choice = preset.choices.first(where: { $0.row.env == Self.outputEnv }),
              choice.value == "metalfx", value(choice.row) == "metalfx4k",
              CFPreferencesCopyAppValue(Self.confirmed4K as CFString, domain as CFString) as? Bool != true
        else { return nil }
        return choice.row
    }

    func reviewOutput(_ preset: TonTonGraphics, keep4K: Bool) {
        // Recheck the live choice in case the game changed it while the sheet was open.
        CFPreferencesAppSynchronize(domain as CFString)
        guard let row = outputForReview(preset) else { return }
        set(row, keep4K ? "metalfx4k" : "metalfx")
    }

    func graphics(_ title: String, _ settings: [LaunchSetting]) -> TonTonGraphics? {
        let unsupported = CFPreferencesCopyAppValue("dm.framegen.unsupported" as CFString, domain as CFString) as? Bool
        return TonTonGraphics(title: title, settings: settings, generationAvailable: unsupported != true)
    }

    /// A manual switch back to a packed default removes its key. Remember which
    /// rows have already been offered so a rebuild does not undo that switch.
    func applyGraphics(_ preset: TonTonGraphics, replace: Bool = false, pending: [String: String] = [:]) {
        let key = "tonton.graphics.initialized" as CFString
        let app = domain as CFString
        var seen = Set(CFPreferencesCopyAppValue(key, app) as? [String] ?? [])
        var changed = false
        for (row, value) in preset.choices {
            // Seeding a temporary fallback would shadow a pending library choice on the next rebuild.
            guard replace || pending[row.env] == nil else { continue }
            guard seen.insert(row.env).inserted || replace else { continue }
            changed = true
            guard replace || raw(row.env) == nil else { continue }
            if row.env == Self.outputEnv { CFPreferencesSetAppValue(Self.confirmed4K as CFString, nil, app) }
            // Pin even a value equal to today's default across later repacks.
            CFPreferencesSetAppValue(Self.key(row.env) as CFString, value as CFString, app)
        }
        if changed {
            CFPreferencesSetAppValue(key, seen.sorted() as CFArray, app)
            CFPreferencesAppSynchronize(app)
        }
    }
}
