import Darwin
import XCTest
@testable import NX2Apple

/// Real parent, Process termination, and session lock. No app launch, user home or cloud adapter.
@MainActor final class GameboxCloudLaunchTests: XCTestCase {
    private var root: URL!
    private let title = "0100000000000000"
    private var session: GameboxCloud.Session {
        .init(support: root, title: title, overrides: ["DM_TEST": "keep"], settings: [:])
    }
    private var slot: URL { root.appendingPathComponent("save/slot") }
    private var events: [String] = []

    override func setUpWithError() throws {
        root = FileManager.default.temporaryDirectory.appendingPathComponent("cloud launch \(UUID())")
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        try FileManager.default.removeItem(at: root)
    }

    private func child(_ script: String) -> Process {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/bin/sh")
        p.currentDirectoryURL = root
        p.environment = ["HOME": root.path]
        p.arguments = ["-c", script]
        return p
    }

    private func lock() throws -> Int32 {
        let fd = Darwin.open(root.appendingPathComponent(".tonton-cloud.lock").path,
                             O_CREAT | O_RDWR | O_CLOEXEC, 0o600)
        guard fd >= 0 else { throw CocoaError(.fileWriteUnknown) }
        return fd
    }

    private func assertLocked() throws {
        let fd = try lock()
        defer { close(fd) }
        let result = flock(fd, LOCK_EX | LOCK_NB)
        let reason = errno
        XCTAssertEqual(result, -1)
        XCTAssertEqual(reason, EWOULDBLOCK)
    }

    private func attempt(_ process: Process, failLaunch: Bool = false, activateOn: Int? = nil) async throws {
        var checks = 0
        try await session.launch(activateExisting: {
            checks += 1
            return checks == activateOn
        }, preflight: {
            self.events.append("prepare")
            return process
        }, unavailable: {
            self.events.append("paused")
        }, play: { env in
            XCTAssertFalse(process.isRunning)
            try self.assertLocked()
            XCTAssertEqual(env, ["DM_SAVE": self.session.save, "DM_SAVE_SYNC": "0", "DM_TEST": "keep"])
            self.events.append("play")
            if failLaunch { throw CocoaError(.fileReadUnknown) }
            let bytes = try Data(contentsOf: self.slot)
            try (bytes + Data("+play".utf8)).write(to: self.slot)
            self.events.append("exit")
        }, afterExit: { save, title in
            XCTAssertEqual(save, self.session.save)
            XCTAssertEqual(title, self.title)
            do {
                try self.assertLocked()
                self.events.append("send")
                try Data(contentsOf: self.slot).write(to: self.root.appendingPathComponent("sent"))
            } catch { XCTFail("mock send failed: \(error)") }
        })
    }

    func testUnavailableThenDeferredThenComparedOnReconnect() async throws {
        // Literal statuses are the wire contract, independent of the Swift enum.
        try await attempt(child("exit 22"))
        XCTAssertEqual(events, ["prepare", "paused"])
        XCTAssertFalse(FileManager.default.fileExists(atPath: session.save))
        try FileManager.default.createDirectory(at: slot.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data("local".utf8).write(to: slot)
        events.removeAll()
        try await attempt(child("test -f save/slot || exit 22; exit 21"))
        XCTAssertEqual(events, ["prepare", "play", "exit"])
        XCTAssertEqual(try String(contentsOf: slot, encoding: .utf8), "local+play")
        XCTAssertFalse(FileManager.default.fileExists(atPath: root.appendingPathComponent("sent").path))
        events.removeAll()
        try await attempt(child("read -r value < save/slot; test \"$value\" = local+play || exit 22; exit 20"))
        XCTAssertEqual(events, ["prepare", "play", "exit", "send"])
        XCTAssertEqual(try String(contentsOf: root.appendingPathComponent("sent"), encoding: .utf8), "local+play+play")
    }

    func testInvalidReceiptsSignalAndMissingChildNeverPlayOrSend() async throws {
        let missing = child("exit 20")
        missing.executableURL = root.appendingPathComponent("missing")
        for p in [child("exit 0"), child("exit 1"), child("exit 23"), child("kill -KILL $$"), missing] {
            events.removeAll()
            do { try await attempt(p); XCTFail("invalid receipt accepted") }
            catch {
                if p !== missing { XCTAssertEqual((error as NSError).domain, "TonTonCloud") }
            }
            XCTAssertEqual(events, ["prepare"])
            XCTAssertFalse(FileManager.default.fileExists(atPath: session.save))
        }
    }

    func testContendedSessionAndBusyMountAllowLaterRetry() async throws {
        let fd = try lock()
        do {
            defer { close(fd) }
            XCTAssertEqual(flock(fd, LOCK_EX | LOCK_NB), 0)
            try await attempt(child("exit 20"))
            XCTAssertTrue(events.isEmpty)
        }
        // A busy store or an incomplete recovery returns from child main without a receipt.
        for busy: Int32 in [1, -1] {
            let receipt = GameboxCloud.preparation(mount: { busy }, readiness: { XCTFail(); return 1 },
                                                  flush: { _ in XCTFail(); return 1 })
            XCTAssertNil(receipt)
            events.removeAll()
            do { try await attempt(child("exit \(receipt?.rawValue ?? 0)")); XCTFail("busy store started") }
            catch { XCTAssertEqual((error as NSError).domain, "TonTonCloud") }
            XCTAssertEqual(events, ["prepare"])
        }
        events.removeAll()
        try await attempt(child("mkdir save && printf ready > save/slot || exit 1; exit 20"))
        XCTAssertEqual(events, ["prepare", "play", "exit", "send"])
    }

    func testNoSendIfLaunchThrowsOrExistingGameWinsRace() async throws {
        do { try await attempt(child("exit 20"), failLaunch: true); XCTFail("missing launch error") }
        catch { XCTAssertEqual((error as? CocoaError)?.code, .fileReadUnknown) }
        XCTAssertEqual(events, ["prepare", "play"])
        events.removeAll()
        try await attempt(child("exit 20"), activateOn: 2)
        XCTAssertEqual(events, ["prepare"])
        events.removeAll()
        try await attempt(child("exit 20"), activateOn: 1)
        XCTAssertTrue(events.isEmpty)
    }

    func testChildStatusMappingAndFlushTimeout() async throws {
        for (state, flushed, expected) in [(-1, 0, 22), (0, 0, 21), (1, 0, 21), (1, 1, 20)] {
            var calls = 0
            let receipt = GameboxCloud.preparation(mount: { 0 }, readiness: { Int32(state) }, flush: { timeout in
                XCTAssertEqual(timeout, 18_000)
                calls += 1
                return Int32(flushed)
            })
            XCTAssertEqual(calls, state > 0 ? 1 : 0)
            XCTAssertEqual(receipt?.rawValue, Int32(expected))
        }
    }

    func testGameTerminationIsDistinctFromPreparationFailure() async throws {
        // NSWorkspace reports termination even after a game crash. A completed
        // comparison still permits sending committed data, a deferred one does not.
        try FileManager.default.createDirectory(at: slot.deletingLastPathComponent(), withIntermediateDirectories: true)
        for receipt in [21, 20] {
            events.removeAll()
            try await session.launch(activateExisting: { false }, preflight: { self.child("exit \(receipt)") },
                                     unavailable: { XCTFail() }, play: { _ in
                let game = self.child("printf committed > save/slot && kill -KILL $$")
                try game.run()
                game.waitUntilExit()
                XCTAssertEqual(game.terminationReason, .uncaughtSignal)
                self.events.append("exit")
            }, afterExit: { _, _ in
                self.events.append("send")
                XCTAssertEqual(try? String(contentsOf: self.slot, encoding: .utf8), "committed")
            })
            XCTAssertEqual(events, receipt == 20 ? ["exit", "send"] : ["exit"])
        }
    }

    func testUnopenableLockFailsBeforeChildOrGame() async throws {
        let target = root.appendingPathComponent("other")
        try Data("untouched".utf8).write(to: target)
        try FileManager.default.createSymbolicLink(at: root.appendingPathComponent(".tonton-cloud.lock"),
                                                  withDestinationURL: target)
        do { try await attempt(child("exit 20")); XCTFail("followed a symbolic link") }
        catch { XCTAssertEqual((error as NSError).domain, NSPOSIXErrorDomain) }
        XCTAssertTrue(events.isEmpty)
        XCTAssertEqual(try Data(contentsOf: target), Data("untouched".utf8))
    }

    func testCustomSaveLaunchDoesNotStartBrokerOrOverrideSave() async throws {
        let custom = ["DM_SAVE": root.appendingPathComponent("custom").path]
        let other = GameboxCloud.Session(support: root, title: title, overrides: custom, settings: [:])
        try await other.launch(activateExisting: { false }, preflight: { XCTFail(); return self.child("exit 20") },
                               unavailable: { XCTFail() }, play: { env in
            XCTAssertEqual(env, custom)
            self.events.append("play")
        }, afterExit: { _, _ in XCTFail() })
        XCTAssertEqual(events, ["play"])
    }
}
