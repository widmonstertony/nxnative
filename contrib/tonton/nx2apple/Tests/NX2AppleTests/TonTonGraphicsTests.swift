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

    func testCapabilitiesAndExclusions() throws {
        let old = [choice("DM_PRESENT_UPSCALE", ["off", "metalfx"])]
        for title in ["0100B0701AA78000", "010023301E41C000", "010070E022546000", animal] {
            let preset = try XCTUnwrap(TonTonGraphics(title: title, settings: old))
            XCTAssertEqual(preset.choices.map { $0.value }, ["metalfx"])
        }
        XCTAssertNil(TonTonGraphics(title: "04003F40232DE000", settings: rows))
        XCTAssertNil(TonTonGraphics(title: "unknown", settings: rows))
        XCTAssertNil(TonTonGraphics(title: animal, settings: []))
        let limited = try XCTUnwrap(TonTonGraphics(title: animal, settings: rows, generationAvailable: false))
        XCTAssertFalse(limited.choices.contains { $0.row.env == "DM_FRAMEGEN" })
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
                   "010070E022546000", "010023301E41C000", "0100FD0010BD8000"] {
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
