import AppKit
import Foundation
import NXCore
import NXLauncher

/// What Play starts a Mac game with, in one place: the desktop launcher's Play button and the console mode both use it, so a
/// game gets the same environment from either (the saved choices for an app that does not read them itself, the mods, the Controls
/// page's layout for older builds, shared saved maps for capable builds, DM_PAD_MERGE, DM_SCREEN and DM_LAUNCHER=0). Console mode plays on a TV-sized screen with a controller, so it asks for
/// `fullscreen`, which forces DM_FULLSCREEN on whatever the game's Display setting says, and `homeMenu`, the Home menu's way back to it (#952).
enum GameStart {
    @MainActor static func environment(for game: LibraryGame, library: GameLibrary, controls: ControlLayout, repo: String,
                                       labels: (String) -> String, lang: Lang = Lang.initial(), fullscreen: Bool = false, player: PlayerProfile? = nil,
                                       saves: (global: SaveGlobalSettings, game: SaveGameOverride)? = nil,
                                       sticks: StickDeadzoneSettings? = nil, homeMenu: Bool = false, launcherBundleID: String? = Bundle.main.bundleIdentifier,
                                       screen: NSScreen? = NSApp?.keyWindow?.screen ?? NSScreen.main) -> [String: String] {
        library.migrateLaunchOptions()
        if !GameboxCloud.enabled { CloudSavesMigration.run() }
        let settings = LaunchSetting.forMac(app: game.appPath, titleID: game.titleID, repo: repo, labels: labels) ?? []
        let overrides = game.launchEnvironment(settings).merging(game.controllerLaunchOverrides) { _, manual in manual }
        let savingEnabled = game.controllerSavingEnabled(environment: overrides)
        let mappings = SavedChoices.appReadsControllerMappings(app: game.appPath) ? game.controllerPreferences() : nil
        let mods = GameMod.list(in: GameMod.folder(for: game, library: library.folder), titleID: game.titleID)
        var layout = controls.environment
        // TonTon games carry per-game desktop profiles; the upstream generic keyboard
        // layout must not replace WASD, sprint, throwing or the spatial I/J/K/L moves.
        if FileManager.default.fileExists(atPath: game.appPath + "/Contents/Resources/dm/desktop.tsv") {
            layout.removeValue(forKey: "DM_KEYMAP")
        }
        let store = SavedChoices(app: game.appPath, titleID: game.titleID)
        var environment = game.startEnvironment(controls: layout, settings: settings, mods: mods,
                                                store: store,
                                                appReadsStore: SavedChoices.appReadsStore(app: game.appPath),
                                                controllerStore: mappings, savingEnabled: savingEnabled)
        if game.titleID.uppercased() == TonTonGraphics.storm,
           let row = settings.first(where: { $0.env == "DM_FRAMEGEN" }),
           let bundle = Bundle(path: game.appPath),
           let version = bundle.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String {
            let support = FileManager.default.homeDirectoryForCurrentUser
                .appendingPathComponent("Library/Application Support/nxnative/").appendingPathComponent(game.titleID)
            let files = GameboxCloud.launchSettings(support: support, bundle: bundle)
            let enabled = environment[row.env] ?? files[row.env] ?? store.current(row)
            if environment["DM_PRESENT_HZ"] == nil, files["DM_PRESENT_HZ"] == nil,
               let rate = TonTonGraphics.presentationRate(title: game.titleID, version: version,
                                                          settings: settings, enabled: enabled == "1") {
                environment["DM_PRESENT_HZ"] = rate
            }
        }
        if fullscreen, settings.contains(where: { $0.env == "DM_FULLSCREEN" }) { environment["DM_FULLSCREEN"] = "1" }
        // Older installed bundles switch the screen by default and cannot read this saved choice themselves.
        environment["DM_SCREEN_MATCH"] = settings.first { $0.env == "DM_SCREEN_MATCH" }.map(store.current) ?? "0"
        if let id = displayID(of: screen) { environment["DM_SCREEN"] = String(id) }
        environment["DM_HOME_QUIT_TEXT"] = HomeButtonHint.promptText(gameName: game.displayName(lang), labels: labels, homeMenu: homeMenu)   // the game's Home button quit prompt in the launcher's language (#336)
        // Console mode's game: the Home menu's Back to console mode, which pauses it in the background (#952). The desktop's Play passes none.
        if homeMenu { environment.merge(HomeButtonHint.homeMenuEnvironment(launcherBundleID: launcherBundleID)) { $1 } }
        if let sticks { environment.merge(sticks.environment) { _, own in own } }   // DM_STICK_DEADZONE_L / _R: off adds nothing
        // The global setup and this game's own choices (SaveLocation.swift): a save folder and a cloud folder. A game with nothing set adds nothing.
        var base = SaveTransfer.macSave(titleID: game.titleID, appPath: game.appPath).save
        if let saves {
            let (save, saveEnv) = saveEnvironment(for: game, global: saves.global, override: saves.game)
            if let folder = saveEnv["DM_SAVE"] { try? FileManager.default.createDirectory(atPath: folder, withIntermediateDirectories: true) }
            environment.merge(saveEnv) { $1 }
            base = save.path
        }
        // The player's own save folder (PlayerProfile.swift); the default player adds nothing, so their saves stay where they were
        if let player, !player.isDefault {
            let playerEnv = player.environment(base: base, existing: environment)
            if let save = playerEnv["DM_SAVE"] { try? FileManager.default.createDirectory(atPath: save, withIntermediateDirectories: true) }
            environment.merge(playerEnv) { $1 }
        }
        return environment
    }

    static func saveEnvironment(for game: LibraryGame, global: SaveGlobalSettings,
                                override: SaveGameOverride) -> (SaveLocations.EffectiveSave, [String: String]) {
        let own = GameCloudSaves(titleID: game.titleID, appPath: game.appPath).setting
        let save = SaveLocations.effectiveSave(titleID: game.titleID, appPath: GameboxCloud.enabled ? "" : game.appPath, global: global, game: override)
        let cloud = SaveLocations.effectiveCloud(global: global, game: override, own: own)
        var environment = SaveLocations.environment(save: save, cloud: cloud)
        // The optional folder channel falls back to TonTon's original backups.
        if GameboxCloud.enabled, environment["DM_SAVE_SYNC"] == "0" { environment.removeValue(forKey: "DM_SAVE_SYNC") }
        return (save, environment)
    }

    /// The display the game's window should open on: the launcher window's screen (front_mac.m DM_SCREEN reads this NSScreenNumber).
    static func displayID(of screen: NSScreen?) -> UInt32? {
        (screen?.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value
    }
}
