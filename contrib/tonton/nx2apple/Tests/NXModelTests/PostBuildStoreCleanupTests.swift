import Combine
import XCTest
@testable import NXModel
@testable import NXCore

@MainActor final class PostBuildStoreCleanupTests: XCTestCase {
    private final class FakeRepo: RepoLocation {
        var path = "/repo"
        var isRepo = true
        var isGit = true
    }

    private final class FakeDeps: DependencyInstalling {
        var pythonPath = "/usr/bin/python3"
        var dotnetPath = "/usr/bin/true"
        var checked = true
        var allPresent = true
        var deps: [Dep] = []
        func isInstalling(_ id: String) -> Bool { false }
        func install(_ dep: Dep) -> Task<Void, Never> { Task {} }
    }

    private final class FakeEngine: EngineSyncing {
        func syncEngine(then: ((Bool) -> Void)?) -> Task<Void, Never> { then?(true); return Task {} }
    }

    private final class FakeDevices: InstallTarget {
        var installDevice = ""
        var signingTeam = ""
        var exportIPA = false
        var exportOneGame = false
        var driveFolder = ""
        var devices: [AppleDevice] = []
        var xcrun = "/usr/bin/true"
        var readTeams: @Sendable () -> [SigningTeam] = { [] }
        func deviceName(_ udid: String) -> String { "iPhone" }
        nonisolated func askCopy(_ plan: ShellCopyPlan) -> ShellCopyDecision { .skip }
        nonisolated func setWaiting(_ on: Bool) {}
        nonisolated var waitCancelled: Bool { false }
        func copyEnded() {}
    }

    private var defaults: UserDefaults!
    private var temporary: URL!
    private let fm = FileManager.default
    private let repo = FakeRepo()
    private let deps = FakeDeps()
    private let engine = FakeEngine()
    private let devices = FakeDevices()

    override func setUpWithError() throws {
        defaults = TestDefaults.make("nxmodel-post-build-cleanup")
        temporary = fm.temporaryDirectory.appendingPathComponent("nxmodel-cleanup-" + UUID().uuidString)
        try fm.createDirectory(at: temporary, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        try? fm.removeItem(at: temporary)
    }

    private func makeStore(runner: ProcessRunner = FakeProcessRunner()) -> BuildStore {
        let store = BuildStore(localizer: Localizer(.en), runner: runner, repo: repo, deps: deps, engine: engine,
                               devices: devices, defaults: defaults)
        store.home = temporary.appendingPathComponent("home").path
        store.outDir = temporary.appendingPathComponent("out").path
        return store
    }

    private func write(_ rel: String, in base: URL? = nil, _ text: String = "data") throws -> String {
        let url = (base ?? temporary).appendingPathComponent(rel)
        try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data(text.utf8).write(to: url)
        return url.path
    }

    private func macFixture(_ id: String, out: URL) throws -> MacAppOutput {
        let work = out.appendingPathComponent(id + "_build")
        let output = MacAppOutput(workDir: work, key: id, titleID: id, preferred: "")
        for (name, content) in [("game", ""), ("dmhost", "")] {
            let p = try write("Contents/MacOS/" + name, in: output.builderURL, content)
            try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: p)
        }
        let info: [String: Any] = ["DMTitleID": id, "CFBundleExecutable": "game", "CFBundleName": "Odyssey",
                                   "DMChain": "834363068ced", "DMPackageVersion": "v0", "CFBundleIdentifier": "test.game"]
        try PropertyListSerialization.data(fromPropertyList: info, format: .binary, options: 0)
            .write(to: output.builderURL.appendingPathComponent("Contents/Info.plist"))
        _ = try write("Contents/Resources/romfs.img", in: output.builderURL, "packed-image")
        _ = try write("Contents/Resources/romfs.img.id", in: output.builderURL, "{\"title\":\"\(id.lowercased())\"}\n")

        _ = try write("nsp/base.nsp", in: work)
        return output
    }

    private let retired = "obsolete/2026-12-14 112841 build/shader/"

    func testFinishMacAppCleansWorkDirectoryAfterPlacingApp() async throws {
        let id = "0100000000010000"
        let store = makeStore()
        defaults.set(false, forKey: MacPreflight.defaultsKey)
        let out = temporary.appendingPathComponent("out")
        let output = try macFixture(id, out: out)
        let work = output.workDirectoryURL
        _ = try write("Contents/PlugIns/ShaderLibraries.bundle/Contents/Resources/msl/b-834363068ced.img", in: output.builderURL)
        let old = try [retired + "cache/b-fd1c390200f7.img", retired + "mac-b-fd1c390200f7.key",
                       retired + "cache/b-000000000001.img.part"].map { try write($0, in: work) }
        let keep = try ["shader/cache/b-834363068ced.img", "shader/cache/cas.zstd.db", "profile/config.json",
                        "run/save", "backup.app/Contents/data", "obsolete/backup/shader/cache/b-fd1c390200f7.img",
                        retired + "cache/b-834363068ced.img", retired + "cache/b-fd1c390200f7.img.backup",
                        "ipa/build/ios/pso/work/batches.test/item"].map { try write($0, in: work) }
        _ = try write("extract/v0/RomFS.img", in: work)
        _ = try write("extract/v0/ExeFS/main", in: work)
        _ = try write("pso/mac-work/batches.applegpu_g15g/0/a.mtl4a", in: work)
        _ = try write("pso/mac-work/key.applegpu_g15g", in: work)

        store.running = true
        await store.finishMacApp(output).value

        XCTAssertTrue(store.done)
        for path in old { XCTAssertFalse(fm.fileExists(atPath: path), path) }
        for path in keep { XCTAssertTrue(fm.fileExists(atPath: path), path) }
        XCTAssertEqual(store.macAppPath, out.appendingPathComponent("Odyssey.app").path)
        XCTAssertFalse(fm.fileExists(atPath: work.appendingPathComponent("nsp").path))
        XCTAssertFalse(fm.fileExists(atPath: work.appendingPathComponent("extract/v0/RomFS.img").path))
        XCTAssertFalse(fm.fileExists(atPath: work.appendingPathComponent("pso/mac-work/batches.applegpu_g15g").path))
        XCTAssertTrue(fm.fileExists(atPath: work.appendingPathComponent("extract/v0/ExeFS/main").path))
        XCTAssertTrue(fm.fileExists(atPath: work.appendingPathComponent("pso/mac-work/key.applegpu_g15g").path))
        XCTAssertEqual(
            RomFSArchive.reusableImages(root: out.path, key: id),
            [out.appendingPathComponent("Odyssey.app/Contents/Resources/romfs.img").path]
        )
    }

    func testFateBuildsUseNormalCleanupAndKeepCurrentShaders() async throws {
        defaults.set(false, forKey: MacPreflight.defaultsKey)
        for id in ["0100B0701AA78000", "010070E022546000", "010023301E41C000"] {
            let store = makeStore()
            let output = try macFixture(id, out: temporary.appendingPathComponent(id))
            let work = output.workDirectoryURL
            let old = try write(retired + "cache/b-93fe95d66b10.img", in: work)
            let current = try write("shader/cache/b-834363068ced.img", in: work)
            let capture = try write("shader/gl/capture.bin", in: work)
            _ = try write("Contents/Resources/msl/b-834363068ced.img", in: output.builderURL)
            store.running = true
            await store.finishMacApp(output).value
            XCTAssertTrue(store.done, id)
            XCTAssertFalse(fm.fileExists(atPath: old), id)
            XCTAssertFalse(fm.fileExists(atPath: work.appendingPathComponent("nsp/base.nsp").path), id)
            XCTAssertTrue(fm.fileExists(atPath: current), id)
            XCTAssertTrue(fm.fileExists(atPath: capture), id)
        }
    }

    func testMacCleanupSkipsDisabledFailedAndStoppedBuilds() async throws {
        for mode in ["disabled", "failed", "stopped", "missing"] {
            let store = makeStore()
            let id = "0100B0701AA78000"
            let output = try macFixture(id, out: temporary.appendingPathComponent(mode))
            let old = try write(retired + "cache/b-fd1c390200f7.img", in: output.workDirectoryURL)
            _ = try write("shader/cache/b-834363068ced.img", in: output.workDirectoryURL)
            _ = try write("Contents/Resources/msl/b-834363068ced.img", in: output.builderURL)
            defaults.set(mode != "disabled", forKey: MacBuildCleanup.defaultsKey)
            defaults.set(mode == "failed", forKey: MacPreflight.defaultsKey)
            store.preflightSupported = { _ in true }
            store.preflightApp = { _, end in end(CocoaError(.fileReadCorruptFile)) }
            if mode == "missing" { try fm.removeItem(at: output.builderURL) }
            store.running = true
            store.stoppedByPlayer = mode == "stopped"
            await store.finishMacApp(output).value
            XCTAssertTrue(fm.fileExists(atPath: old), mode)
            XCTAssertTrue(fm.fileExists(atPath: output.workDirectoryURL.appendingPathComponent("nsp/base.nsp").path), mode)
        }
    }

    func testMacCleanupRequiresVerifiedChainAndDoesNotFollowLinks() throws {
        let id = "0100000000010000"
        let output = try macFixture(id, out: temporary.appendingPathComponent("out"))
        let work = output.workDirectoryURL
        let outside = try write("outside/RomFS.img")
        let old = try write(retired + "cache/b-fd1c390200f7.img", in: work)
        _ = try write("shader/cache/b-834363068ced.img", in: work)
        try fm.createDirectory(at: work.appendingPathComponent("extract"), withIntermediateDirectories: true)
        try fm.createSymbolicLink(at: work.appendingPathComponent("extract/v0"), withDestinationURL: temporary.appendingPathComponent("outside"))
        let app = try output.finish()
        func clean(_ source: String = "", config: String? = nil) -> Int {
            MacBuildCleanup.run(app: app, workDir: work.path, expectedID: id, inputs: [source], configFile: config)
        }
        XCTAssertEqual(clean(work.path + "/nsp"), 0)
        XCTAssertEqual(clean(config: try write("invalid.json")), 0)
        XCTAssertEqual(clean(), 1)
        XCTAssertTrue(fm.fileExists(atPath: old))
        XCTAssertTrue(fm.fileExists(atPath: outside))
        _ = try write("Contents/Resources/msl/b-834363068ced.img", in: app)
        try fm.moveItem(at: work.appendingPathComponent("obsolete"), to: temporary.appendingPathComponent("other"))
        try fm.createSymbolicLink(at: work.appendingPathComponent("obsolete"), withDestinationURL: temporary.appendingPathComponent("other"))
        XCTAssertEqual(clean(), 0)
        XCTAssertTrue(fm.fileExists(atPath: old))
    }

    func testMacCleanupChecksRegisteredVersionAndPreservesRebuildInputs() throws {
        let id = "0100000000010000"
        let out = temporary.appendingPathComponent("out")
        let output = try macFixture(id, out: out)
        let work = output.workDirectoryURL
        let app = try output.finish()
        let file = temporary.appendingPathComponent("local-mac-builds.json")
        let source = try write("originals/base.nsp")
        let cache = try write("extract/v0/RomFS.img", in: work)
        func config(_ version: Int, _ path: String) throws -> Data {
            let build = LocalMacBuild(sourceDirectory: path, workDirectory: work.path, outputDirectory: out.path,
                                      version: version, name: "Odyssey", bundleID: "test.game", language: "zh-Hans",
                                      icon: "", profileDirectories: [])
            let bytes = try JSONEncoder().encode([id: build])
            try bytes.write(to: file)
            return bytes
        }
        func clean() -> Int {
            MacBuildCleanup.run(app: app, workDir: work.path, expectedID: id, inputs: [source], configFile: file.path)
        }
        _ = try config(1, source)
        XCTAssertEqual(clean(), 0)
        _ = try config(0, cache)
        XCTAssertEqual(clean(), 0)
        let bytes = try config(0, source)
        XCTAssertEqual(clean(), 2)
        XCTAssertEqual(clean(), 0)
        XCTAssertTrue(fm.fileExists(atPath: source))
        XCTAssertEqual(try Data(contentsOf: file), bytes)
    }

    func testFinishOneGameIPACleansWorkDirectoryOnlyWhenIPAExists() throws {
        let id = "0100000000010000"
        let store = makeStore()
        let work = temporary.appendingPathComponent("out/\(id)_build")
        _ = try write("nsp/base.nsp", in: work)
        _ = try write("extract/v0/RomFS.img", in: work)
        store.effectiveWorkDir = work.path
        store.oneGameIPAPath = temporary.appendingPathComponent("out/\(id).ipa").path

        let missingEnded = expectation(description: "missing IPA")
        let sub1 = store.$running.dropFirst().filter { !$0 }.prefix(1).sink { _ in missingEnded.fulfill() }
        store.finishOneGameIPA()
        wait(for: [missingEnded], timeout: 5)
        withExtendedLifetime(sub1) {}
        XCTAssertFalse(store.done)
        XCTAssertTrue(fm.fileExists(atPath: work.appendingPathComponent("extract/v0/RomFS.img").path),
                      "failed export must not wipe extracted files")

        _ = try write("out/\(id).ipa", "ipa-bytes")
        let madeEnded = expectation(description: "made IPA")
        let sub2 = store.$running.dropFirst().filter { !$0 }.prefix(1).sink { _ in madeEnded.fulfill() }
        store.finishOneGameIPA()
        wait(for: [madeEnded], timeout: 5)
        withExtendedLifetime(sub2) {}
        XCTAssertTrue(store.done)
        XCTAssertFalse(fm.fileExists(atPath: work.appendingPathComponent("nsp").path))
        XCTAssertFalse(fm.fileExists(atPath: work.appendingPathComponent("extract/v0/RomFS.img").path))
    }

    func testPackArchiveMovesNewestImageDeletesOlderExtractedImagesAndKeepsShellFrameworkForNextStep() throws {
        let id = "0100535012974000"
        let store = makeStore()
        let work = temporary.appendingPathComponent("out/\(id)_build")
        _ = try write("nsp/base.nsp", in: work)
        _ = try write("extract/v0/RomFS.img", in: work, "base-only")
        _ = try write("extract/v0/ExeFS/main", in: work)
        _ = try write("extract/v65536/RomFS.img", in: work, "merged-image")
        _ = try write("extract/v65536/RomFS.img.id", in: work, "{\"title\":\"\(id.lowercased())\"}\n")
        _ = try write("extract/v65536/ExeFS/main", in: work)
        _ = try write("aoc/0.img", in: work, "dlc0")
        _ = try write("aoc.key", in: work, "key")
        _ = try write("shell-framework/DmGame\(id).framework/game.manifest.json", in: work, "{}")

        var archiveDest = ""
        let doneExp = expectation(description: "packArchive")
        store.packArchive(workDir: work.path, titleID: id) { dest in
            archiveDest = dest
            doneExp.fulfill()
        }
        wait(for: [doneExp], timeout: 5)

        XCTAssertEqual(archiveDest, temporary.appendingPathComponent("out/games/\(id)").path)
        XCTAssertEqual(try String(contentsOfFile: archiveDest + "/romfs.img", encoding: .utf8), "merged-image")
        XCTAssertEqual(try String(contentsOfFile: archiveDest + "/romfs.img.id", encoding: .utf8), "{\"title\":\"\(id.lowercased())\"}\n")
        XCTAssertEqual(try String(contentsOfFile: archiveDest + "/aoc/0.img", encoding: .utf8), "dlc0")
        XCTAssertFalse(fm.fileExists(atPath: work.appendingPathComponent("extract/v65536/RomFS.img").path))
        XCTAssertFalse(fm.fileExists(atPath: work.appendingPathComponent("extract/v0/RomFS.img").path))
        XCTAssertFalse(fm.fileExists(atPath: work.appendingPathComponent("nsp").path))
        XCTAssertFalse(fm.fileExists(atPath: work.appendingPathComponent("aoc").path))
        XCTAssertTrue(fm.fileExists(atPath: work.appendingPathComponent("extract/v65536/ExeFS/main").path))
        XCTAssertTrue(fm.fileExists(atPath: work.appendingPathComponent("shell-framework/DmGame\(id).framework/game.manifest.json").path))
    }

    func testDeferredShellExportCleansExportProductsAndStagedFrameworksOnlyAfterExportSucceeds() throws {
        guard fm.isExecutableFile(atPath: "/usr/bin/python3") else { throw XCTSkip("System Python is required") }
        let id1 = "0100535012974000"
        let id2 = "01007EF00011E000"
        let xcrun = try write("xcrun", """
        #!/usr/bin/python3
        import os, sys
        a = sys.argv[1:]
        def val(flag): return a[a.index(flag) + 1] if flag in a else None
        if a[0] == 'xcodebuild':
            if os.path.exists('\(temporary.path)/fail-xcode'):
                print('error: xcodebuild failed', flush=True)
                sys.exit(65)
            dd = val('-derivedDataPath')
            app = dd + '/Build/Products/Release-iphoneos/DmShell.app'
            os.makedirs(dd + '/Build/Intermediates.noindex/DmShell.build', exist_ok=True)
            open(dd + '/Build/Intermediates.noindex/DmShell.build/main.o', 'w').write('obj')
            os.makedirs(app + '/Frameworks', exist_ok=True)
            open(app + '/DmShell', 'w').write('exe')
            open(app + '/Info.plist', 'w').write('plist')
            sys.exit(0)
        sys.exit(0)
        """)
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: xcrun)

        let fakeRepo = temporary.appendingPathComponent("repo")
        let shellSh = try write("frontend-ios/Shell/build_shell.sh", in: fakeRepo, """
        #!/bin/bash
        mkdir -p "$SHELL_DIR/DmShell.xcodeproj" "$SHELL_DIR/Gen"
        exit 0
        """)
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: shellSh)
        _ = try write("frontend-ios/Package.swift", in: fakeRepo, "// swift-tools-version: 5.9\n")

        repo.path = fakeRepo.path
        devices.xcrun = xcrun
        devices.exportIPA = true
        let store = makeStore(runner: SystemProcessRunner())
        let shellRoot = store.shellRoot
        _ = try write("derived-data/Build/Products/Release-iphoneos/DmShell.app/embedded.mobileprovision",
                      in: URL(fileURLWithPath: shellRoot), "signed")

        let fw1 = temporary.appendingPathComponent("out/\(id1)_build/shell-framework/DmGame\(id1).framework")
        let fw2 = temporary.appendingPathComponent("out/\(id2)_build/shell-framework/DmGame\(id2).framework")
        for (id, fw) in [(id1, fw1), (id2, fw2)] {
            _ = try write("game.manifest.json", in: fw, "{}")
            _ = try write("DmGame\(id)", in: fw, "bin")
        }

        // First attempt fails xcodebuild: staged shell-framework directories stay so retry can still mirror or inspect them.
        _ = try write("fail-xcode", "1")
        store.deferShellPackage(framework: fw1.path, titleID: id1, name: "Hades")
        store.deferShellPackage(framework: fw2.path, titleID: id2, name: "BotW")
        XCTAssertTrue(fm.fileExists(atPath: fw1.path))
        XCTAssertTrue(fm.fileExists(atPath: fw2.path))

        let failedExp = expectation(description: "failed export")
        let sub1 = store.$running.dropFirst().filter { !$0 }.prefix(1).sink { _ in failedExp.fulfill() }
        store.packageDeferred()
        wait(for: [failedExp], timeout: 10)
        withExtendedLifetime(sub1) {}
        XCTAssertFalse(store.done)
        XCTAssertTrue(fm.fileExists(atPath: fw1.deletingLastPathComponent().path))
        XCTAssertTrue(fm.fileExists(atPath: fw2.deletingLastPathComponent().path))

        // Retry succeeds: export Products and staged shell-framework containers go, while mirrored frameworks and signed DmShell.app stay.
        try fm.removeItem(atPath: temporary.appendingPathComponent("fail-xcode").path)
        store.deferShellPackage(framework: fw1.path, titleID: id1, name: "Hades")
        store.deferShellPackage(framework: fw2.path, titleID: id2, name: "BotW")
        let okExp = expectation(description: "ok export")
        let sub2 = store.$running.dropFirst().filter { !$0 }.prefix(1).sink { _ in okExp.fulfill() }
        store.packageDeferred()
        wait(for: [okExp], timeout: 10)
        withExtendedLifetime(sub2) {}

        XCTAssertTrue(store.done, store.doneNote)
        XCTAssertTrue(fm.fileExists(atPath: ShellInstall.ipaPath(root: shellRoot)))
        XCTAssertFalse(fm.fileExists(atPath: ShellInstall.exportDerivedData(root: shellRoot) + "/Build/Products"))
        XCTAssertTrue(fm.fileExists(atPath: ShellInstall.exportDerivedData(root: shellRoot) + "/Build/Intermediates.noindex/DmShell.build/main.o"))
        XCTAssertTrue(fm.fileExists(atPath: shellRoot + "/derived-data/Build/Products/Release-iphoneos/DmShell.app/embedded.mobileprovision"))
        XCTAssertTrue(fm.fileExists(atPath: shellRoot + "/frameworks/DmGame\(id1).framework/game.manifest.json"))
        XCTAssertTrue(fm.fileExists(atPath: shellRoot + "/frameworks/DmGame\(id2).framework/game.manifest.json"))
        XCTAssertFalse(fm.fileExists(atPath: fw1.deletingLastPathComponent().path))
        XCTAssertFalse(fm.fileExists(atPath: fw2.deletingLastPathComponent().path))
    }
}
