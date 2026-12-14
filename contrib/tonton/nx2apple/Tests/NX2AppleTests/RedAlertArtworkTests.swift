import AppKit
import XCTest
@testable import NX2Apple

@MainActor final class RedAlertArtworkTests: IsolatedDefaultsTestCase {
    func testBundledSlotsSurviveAnEmptyCacheAndRespectUserChoices() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        for id in ["5241322D42415345", "5241322D59555249"] {
            var game = LibraryGame(titleID: id, name: id)
            let app = root.appendingPathComponent(id + ".app")
            game.appPath = app.path
            let resources = app.appendingPathComponent("Contents/Resources")
            let card = resources.appendingPathComponent("TonTonBanner.jpg")
            let hero = resources.appendingPathComponent("TonTonHero.jpg")
            let custom = ArtworkStore.customDirectory(for: game.id, in: root).appendingPathComponent("mine.jpg")
            func picks(_ slot: ArtworkSlot) -> [URL] {
                GameLibrary.artworkURLs(for: game, slot: slot, repo: root.path, banners: root)
            }
            try FileManager.default.createDirectory(at: resources, withIntermediateDirectories: true)
            XCTAssertTrue(picks(.hero).isEmpty)
            try Data().write(to: card)
            XCTAssertEqual(picks(.hero).first, card)
            try Data().write(to: hero)
            XCTAssertEqual(picks(.hero).first, hero)
            XCTAssertEqual(picks(.thumbnail).first, card)
            try FileManager.default.createDirectory(at: custom.deletingLastPathComponent(), withIntermediateDirectories: true)
            try Data().write(to: custom)
            game.artwork.hero = ArtworkChoice(source: .imported("mine.jpg"))
            XCTAssertEqual(picks(.hero).first, custom)
            XCTAssertEqual(picks(.thumbnail).first, custom)
            game.artwork.thumbnail = ArtworkChoice(source: .banner)
            XCTAssertEqual(picks(.thumbnail).first, card)
            let cached = root.appendingPathComponent(id + ".jpg")
            try Data().write(to: cached)
            XCTAssertEqual(picks(.thumbnail).first, cached)
        }
    }
}
