import AppKit
import SwiftUI
import NXCore
import NXLauncher
import NXModel

enum TonTonDefaults {
    static let swipe = "TonTonSwipeCamera"
    static let controls = ["DM_TOUCH_GAMEPAD", swipe, "DM_PAD_SWAP_AB", "DM_PAD_SWAP_XY"]
    static let keys = controls + [MacGameMode.optionEnv]
    static let enabled = Bundle.main.bundleIdentifier == "com.tonytan.nxgamelibrary.mac"
    static func key(_ env: String) -> String { "tonton.defaults." + env }
    static func on(_ env: String) -> Bool { UserDefaults.standard.object(forKey: key(env)) as? Bool ?? true }
    static func marker(_ env: String) -> String { "tonton.inherited." + env }
    static func follows(value: String?, last: String?, reset: Bool) -> Bool {
        reset || value == nil || (last != nil && last == value)
    }
}

extension SavedChoices {
    // Mirror inherited values into the same domain used by the standalone app.
    // A change from the in-game gear takes precedence at the next reconciliation.
    func inheritControls(_ rows: [LaunchSetting], reset: Bool = false) {
        guard TonTonDefaults.enabled, domain.hasPrefix("org.nxnative.") else { return }
        CFPreferencesAppSynchronize(domain as CFString)
        var changed = false
        for name in TonTonDefaults.controls {
            let swipe = name == TonTonDefaults.swipe
            let env = swipe ? "DM_TOUCH_GAMEPAD" : name
            guard rows.contains(where: { $0.env == env && $0.storeBacked }) else { continue }
            let key = (swipe ? name : Self.key(name)) as CFString
            let tag = TonTonDefaults.marker(name) as CFString
            let old = CFPreferencesCopyAppValue(key, domain as CFString)
            let current = swipe ? (old as? NSNumber)?.stringValue : old as? String
            let last = CFPreferencesCopyAppValue(tag, domain as CFString) as? String
            if !TonTonDefaults.follows(value: current, last: last, reset: reset) {
                if last != nil { CFPreferencesSetAppValue(tag, nil, domain as CFString); changed = true }
                continue
            }
            let on = TonTonDefaults.on(name)
            let desired = on ? "1" : "0"
            if current == desired && last == desired { continue }
            if swipe { CFPreferencesSetAppValue(key, on ? kCFBooleanTrue : kCFBooleanFalse, domain as CFString) }
            else { CFPreferencesSetAppValue(key, desired as CFString, domain as CFString) }
            CFPreferencesSetAppValue(tag, desired as CFString, domain as CFString)
            changed = true
        }
        if changed { CFPreferencesAppSynchronize(domain as CFString) }
    }
}

extension GameLibrary {
    func updateTonTonDefaults(_ id: UUID? = nil, reset: Bool = false, mode: Bool = true) {
        guard TonTonDefaults.enabled else { return }
        let running = Set(NSWorkspace.shared.runningApplications.compactMap { $0.bundleURL?.standardizedFileURL.path })
        for var game in games where (id == nil || game.id == id) && !game.appPath.isEmpty {
            guard let settings = LaunchSetting.read(app: game.appPath) else { continue }
            let store = SavedChoices(app: game.appPath, titleID: game.titleID)
            guard store.domain.hasPrefix("org.nxnative.") else { continue }
            store.inheritControls(settings, reset: reset)
            if reset { game.launchOptions[MacGameMode.optionEnv] = nil; upsert(game) }
            guard mode, game.launchOptions[MacGameMode.optionEnv] == nil,
                  !running.contains(URL(fileURLWithPath: game.appPath).standardizedFileURL.path),
                  MacGameMode.canConfigure(app: game.appPath) else { continue }
            let desired = TonTonDefaults.on(MacGameMode.optionEnv)
            if MacGameMode.isEnabled(inApp: game.appPath) != desired {
                applyMacGameModeOption(enabled: desired, for: game.id, appPath: game.appPath)
            }
        }
    }
}

struct TonTonDefaultsCard: View {
    @ObservedObject var library: GameLibrary
    @EnvironmentObject var loc: Localizer
    @State private var values = Dictionary(uniqueKeysWithValues: TonTonDefaults.keys.map { ($0, TonTonDefaults.on($0)) })
    private func set(_ env: String, _ on: Bool) {
        values[env] = on
        UserDefaults.standard.set(on, forKey: TonTonDefaults.key(env))
        library.updateTonTonDefaults(mode: env == MacGameMode.optionEnv)
    }
    var body: some View {
        CardGroup(loc.t("tonton.defaults.title"), footnote: loc.t("tonton.defaults.note")) {
            ForEach(TonTonDefaults.keys, id: \.self) { env in
                if env != TonTonDefaults.keys.first { CardDivider() }
                let label = loc.t("launch.set." + env)
                CardRow(label) {
                    Toggle(label, isOn: Binding(get: { values[env] ?? true }, set: { set(env, $0) }))
                        .labelsHidden().toggleStyle(LauncherSwitchStyle())
                        .padTarget("set.tonTon." + env, scope: "main") { set(env, !(values[env] ?? true)) }
                }
            }
        }
    }
}
