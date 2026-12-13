import XCTest
@testable import NX2Apple

final class TonTonDefaultsTests: XCTestCase {
    func testOnlyMissingOrStillInheritedSettingsFollowChanges() {
        for value in ["0", "1"] {
            let opposite = value == "1" ? "0" : "1"
            XCTAssertTrue(TonTonDefaults.follows(value: nil, last: value, reset: false))
            XCTAssertTrue(TonTonDefaults.follows(value: value, last: value, reset: false))
            XCTAssertFalse(TonTonDefaults.follows(value: value, last: nil, reset: false))
            XCTAssertFalse(TonTonDefaults.follows(value: value, last: opposite, reset: false))
            XCTAssertTrue(TonTonDefaults.follows(value: value, last: opposite, reset: true))
        }
    }

    func testGlobalKeysAreLimitedToInputAndGameMode() {
        XCTAssertEqual(TonTonDefaults.keys, ["DM_TOUCH_GAMEPAD", "TonTonSwipeCamera", "DM_PAD_SWAP_AB", "DM_PAD_SWAP_XY", "MAC_GAME_MODE"])
        for key in TonTonDefaults.keys {
            XCTAssertNotEqual(TonTonDefaults.marker(key), SavedChoices.key(key))
        }
    }
}
