import XCTest
@testable import NX2Apple

final class TonTonGraphicsTests: IsolatedDefaultsTestCase {
    private let animal = "01006F8002326000"
    private let nier = "0100B8E016F76000"
    private let nfs = "010029B0118E8000"

    private func choice(_ key: String, _ values: [String]) -> LaunchSetting {
        LaunchSetting(env: key, kind: "choice", label: key, note: "", def: values[0], section: "Game",
                      options: values.map { [$0, $0] }, min: nil, max: nil, step: nil, on: nil, off: nil)
    }

    private var rows: [LaunchSetting] {
        [choice("DM_PRESENT_UPSCALE", ["off", "metalfx", "metalfx4k"]), choice("DM_OPMODE", ["0", "1"]),
         choice("DM_FRAMEGEN", ["0", "1"]), choice("DM_SCREEN_MATCH", ["0", "1"]),
         choice("DM_DYNAMIC_RESOLUTION", ["0", "1"]), choice("DM_SAVE_SYNC", ["0", "1"])]
    }

    func testRebuildDoesNotReplaceManualChoicesOrReset() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let store = SavedChoices(domain: TestPreferences.domain(in: dir, "graphics"))
        let list = rows
        let preset = try XCTUnwrap(store.graphics(animal, list))
        store.set(list[0], "metalfx")
        store.applyGraphics(preset)
        XCTAssertEqual(store.current(list[0]), "metalfx")
        XCTAssertEqual(store.current(list[2]), "1")
        store.set(list[2], "0")
        let rebuilt = SavedChoices(domain: store.domain)
        rebuilt.applyGraphics(preset)
        XCTAssertEqual(rebuilt.current(list[2]), "0")
        XCTAssertFalse(preset.matches(rebuilt))
        rebuilt.applyGraphics(preset, replace: true)
        XCTAssertTrue(preset.matches(rebuilt))
        XCTAssertNil(rebuilt.raw("DM_SCREEN_MATCH"))
        XCTAssertNil(rebuilt.raw("DM_SAVE_SYNC"))
        rebuilt.reset(list)
        rebuilt.applyGraphics(preset)
        XCTAssertFalse(preset.matches(rebuilt))
        XCTAssertEqual(rebuilt.current(list[0]), "off")
    }

    private func withGraphicsStore(_ body: (SavedChoices) throws -> Void) throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let store = SavedChoices(domain: TestPreferences.domain(in: dir, "upgrade"))
        defer {
            CFPreferencesAppSynchronize(store.domain as CFString)
            try? FileManager.default.removeItem(at: dir)
        }
        try body(store)
    }

    func testManualAndConfirmed4KSurviveRebuildButResetClearsConfirmation() throws {
        try withGraphicsStore { store in
            let preset = try XCTUnwrap(store.graphics(animal, rows))
            let key = SavedChoices.key(rows[0].env) as CFString
            CFPreferencesSetAppValue(key, "metalfx4k" as CFString, store.domain as CFString)
            store.applyGraphics(preset)
            XCTAssertNotNil(store.outputForReview(preset))
            store.reviewOutput(preset, keep4K: true)
            let reopened = SavedChoices(domain: store.domain)
            reopened.applyGraphics(preset)
            XCTAssertNil(reopened.outputForReview(preset))
            XCTAssertEqual(reopened.current(rows[0]), "metalfx4k")
            reopened.reset(rows)
            reopened.applyGraphics(preset)
            XCTAssertNil(reopened.raw(rows[0].env))
            CFPreferencesSetAppValue(key, "metalfx4k" as CFString, store.domain as CFString)
            XCTAssertNotNil(reopened.outputForReview(preset))
            reopened.set(rows[0], "off")
            reopened.reviewOutput(preset, keep4K: false)
            XCTAssertNil(reopened.raw(rows[0].env), "a stale review cannot undo a newer choice")
            reopened.set(rows[0], "metalfx4k")
            reopened.applyGraphics(preset)
            XCTAssertNil(reopened.outputForReview(preset))
            XCTAssertEqual(reopened.current(rows[0]), "metalfx4k")
        }
    }

    func testLegacyLibraryExplicit4KMatchingOldPackedDefaultIsKept() throws {
        try withGraphicsStore { store in
            var old = rows[0]
            old.def = "metalfx4k"
            let legacy = [old.env: "metalfx4k"]
            XCTAssertEqual(store.migrate(legacy, settings: [old]), [old.env])
            let preset = try XCTUnwrap(store.graphics(nier, rows))
            store.applyGraphics(preset)
            XCTAssertEqual(store.current(rows[0]), "metalfx4k")
            XCTAssertNil(store.outputForReview(preset))
            store.applyGraphics(preset, replace: true)
            XCTAssertEqual(store.current(rows[0]), "metalfx")
        }
    }

    func testUnsupportedOutputNeverPromptsOrDestroysOldValue() throws {
        try withGraphicsStore { store in
            let limited = choice("DM_PRESENT_UPSCALE", ["off", "metalfx"])
            CFPreferencesSetAppValue(SavedChoices.key(limited.env) as CFString, "metalfx4k" as CFString, store.domain as CFString)
            let preset = try XCTUnwrap(store.graphics(animal, [limited]))
            store.applyGraphics(preset)
            XCTAssertNil(store.outputForReview(preset))
            XCTAssertEqual(store.raw(limited.env) as? String, "metalfx4k")
        }
    }

    func testCapabilitiesAndExclusions() throws {
        let old = [choice("DM_PRESENT_UPSCALE", ["off", "metalfx"])]
        for title in ["0100B0701AA78000", "010023301E41C000", "010070E022546000", animal] {
            let preset = try XCTUnwrap(TonTonGraphics(title: title, settings: old))
            XCTAssertEqual(preset.choices.map { $0.value }, ["metalfx"])
        }
        XCTAssertNil(TonTonGraphics(title: "unknown", settings: rows))
        XCTAssertNil(TonTonGraphics(title: animal, settings: []))
        let limited = try XCTUnwrap(TonTonGraphics(title: animal, settings: rows, generationAvailable: false))
        XCTAssertFalse(limited.choices.contains { $0.row.env == "DM_FRAMEGEN" })
    }

    func testOutputOnlyPresetsRespectSupportAndManualChoices() throws {
        for id in ["010057A01E4D4000", "04003F40232DE000", "01008BC024FDE000",
                   "0100751018DBA000", "0100FFE0241AC000", "01003CC0253DE000"] {
            let unsupported = choice("DM_PRESENT_UPSCALE", ["off", "metalfx4k"])
            XCTAssertNil(TonTonGraphics(title: id, settings: [unsupported]), id)
            XCTAssertNil(TonTonGraphics(title: id, settings: Array(rows.dropFirst())), id)
            let displayOnly = choice("DM_PRESENT_UPSCALE", ["off", "metalfx"])
            XCTAssertEqual(TonTonGraphics(title: id, settings: [displayOnly])?.choices.map { $0.value },
                           ["metalfx"], id)
            try withGraphicsStore { store in
                let settings = rows + [choice("DM_FPS_TARGET", ["30", "60"])]
                let preset = try XCTUnwrap(store.graphics(id.lowercased(), settings))
                XCTAssertEqual(preset.choices.map { $0.row.env }, ["DM_PRESENT_UPSCALE"], id)
                store.applyGraphics(preset)
                XCTAssertEqual(store.current(settings[0]), "metalfx", id)
                for row in settings.dropFirst() { XCTAssertNil(store.raw(row.env), row.env) }

                let rebuilt = SavedChoices(domain: store.domain)
                for selection in ["metalfx", "metalfx4k", "off"] {
                    store.set(settings[0], selection)
                    rebuilt.applyGraphics(preset)
                    XCTAssertEqual(rebuilt.current(settings[0]), selection, id)
                }
            }
        }
    }

    func testNativeFPSAndGenerationAreSeparate() throws {
        let selector = choice("DM_FPS_TARGET", ["30", "60"])
        for title in [nfs, nier, "0100F43008C44000", "0400C3F00006E000"] {
            let config = try XCTUnwrap(TonTonGraphics(title: title.lowercased(), settings: rows + [selector]))
            let pairs = Dictionary(uniqueKeysWithValues: config.choices.map { ($0.row.env, $0.value) })
            XCTAssertEqual(pairs["DM_FPS_TARGET"], "60")
            XCTAssertEqual(pairs["DM_PRESENT_UPSCALE"], "metalfx")
            XCTAssertEqual(pairs["DM_DYNAMIC_RESOLUTION"], title == nier ? "1" : nil)
            XCTAssertNil(pairs["DM_FRAMEGEN"])
        }
        for title in [animal, TonTonGraphics.storm, "01001F5010DFA000", "0100B0701AA78000"] {
            let config = try XCTUnwrap(TonTonGraphics(title: title, settings: rows))
            XCTAssertTrue(config.choices.contains { $0.row.env == "DM_FRAMEGEN" && $0.value == "1" })
            let changed = try XCTUnwrap(TonTonGraphics(title: title, settings: rows + [selector]))
            XCTAssertFalse(changed.choices.contains { $0.row.env == "DM_FRAMEGEN" })
        }
    }

    func testDisplaySizedOutputAcrossTitles() throws {
        for id in ["0400A3A01EE4C000", "01008F6008C5E000", "0100B3F000BE2000", "01005E6010114000",
                   "01001F5010DFA000", animal, TonTonGraphics.storm, "0100B0701AA78000", "0100F43008C44000",
                   nfs, nier, "0400C3F00006E000", "0100F2C0115B6000", "0100D09016C6A000",
                   "010070E022546000", "010023301E41C000", "0100FD0010BD8000",
                   "010057A01E4D4000", "04003F40232DE000", "01008BC024FDE000", "0100751018DBA000",
                   "0100FFE0241AC000", "01003CC0253DE000"] {
            let preset = try XCTUnwrap(TonTonGraphics(title: id, settings: rows))
            XCTAssertEqual(preset.choices.first { $0.row.env == "DM_PRESENT_UPSCALE" }?.value, "metalfx", id)
        }
        let temporal = choice("DM_UPSCALER", ["game", "metalfx-temporal"])
        let ocarina = try XCTUnwrap(TonTonGraphics(title: "0400486024DEC000", settings: rows + [temporal]))
        XCTAssertEqual(ocarina.choices.map { $0.value }, ["metalfx-temporal"])
    }

    func testPresentationOverrideIsLimitedToTheTestedVersion() {
        func rate(_ id: String, _ version: String, _ enabled: Bool) -> String? {
            TonTonGraphics.presentationRate(title: id, version: version, settings: rows, enabled: enabled)
        }
        XCTAssertEqual(rate(TonTonGraphics.storm, "1.1.0", true), "30")
        XCTAssertNil(rate(TonTonGraphics.storm, "1.1.0", false))
        XCTAssertNil(rate(TonTonGraphics.storm, "1.0.0", true))
        XCTAssertNil(rate(animal, "1.1.0", true))
    }
}
