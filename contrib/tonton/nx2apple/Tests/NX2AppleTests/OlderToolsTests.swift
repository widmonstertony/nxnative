import Combine
import XCTest
@testable import NX2Apple
@testable import NXCore
@testable import NXLauncher

/// Games built with older build tools (ToolsAge, #65): a local git repository stands in for the checkout; a game is marked
/// only when files a build uses changed since the commit its build recorded.
final class OlderToolsTests: IsolatedDefaultsTestCase {
    private var temporary: URL!
    private let titleID = "0100535012974000"

    override func setUpWithError() throws {
        guard FileManager.default.isExecutableFile(atPath: "/usr/bin/git") else { throw XCTSkip("git is required for the fixture") }
        temporary = FileManager.default.temporaryDirectory.appendingPathComponent("nxnative-tools-" + UUID().uuidString)
        try FileManager.default.createDirectory(at: temporary, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        try? FileManager.default.removeItem(at: temporary)
    }

    @discardableResult private func git(_ args: String..., in dir: URL) throws -> String {
        let r = SystemProcessRunner().runQuiet(["/usr/bin/git", "-C", dir.path] + args, env: SystemGitCheckout.environment())
        guard r.ok else { throw NSError(domain: "git", code: 1, userInfo: [NSLocalizedDescriptionKey: "git \(args.joined(separator: " ")): \(r.out)"]) }
        return r.out.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    @discardableResult private func commit(_ files: [String: String], in repo: URL) throws -> String {
        for (path, text) in files {
            let url = repo.appendingPathComponent(path)
            try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            try text.write(to: url, atomically: true, encoding: .utf8)
        }
        try git("add", ".", in: repo)
        try git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-m", "change", in: repo)
        return try git("rev-parse", "HEAD", in: repo)
    }

    /// A checkout with the folders a build reads and a note; returns it and its first commit (the one the game was built with).
    private func fixture() throws -> (repo: URL, built: String) {
        let repo = temporary.appendingPathComponent("checkout")
        try FileManager.default.createDirectory(at: repo, withIntermediateDirectories: true)
        try git("init", "-b", "main", in: repo)
        let built = try commit(["dm/tools/nx_extract/Program.cs": "one", "dm/host/hle_fs.c": "one", "docs/development.md": "one",
                                "dm/games/\(titleID)/game.tsv": "name\tHades", "dm/games/01007EF00011E000/game.tsv": "name\tZelda"], in: repo)
        return (repo, built)
    }

    private func game(_ commit: String) -> (id: UUID, titleID: String, commit: String) { (UUID(), titleID, commit) }

    func testAChangeToTheHostMarksTheGame() throws {
        let (repo, built) = try fixture()
        try commit(["dm/host/hle_fs.c": "two"], in: repo)
        let hades = game(built)
        XCTAssertEqual(ToolsAge.olderGames([hades], repo: repo.path), [hades.id])
    }

    func testAChangeOnlyInTheDocsMarksNothing() throws {
        let (repo, built) = try fixture()
        try commit(["docs/development.md": "two", "dm/host/README.md": "notes"], in: repo)
        XCTAssertEqual(ToolsAge.olderGames([game(built)], repo: repo.path), [])
    }

    func testAGameWithNoRecordedCommitIsNotMarked() throws {
        let (repo, _) = try fixture()
        try commit(["dm/host/hle_fs.c": "two"], in: repo)
        XCTAssertEqual(ToolsAge.olderGames([game("")], repo: repo.path), [])
    }

    func testOnlyTheGamesOwnProfileCounts() throws {
        let (repo, built) = try fixture()
        try commit(["dm/games/01007EF00011E000/game.tsv": "name\tZelda 2"], in: repo)
        XCTAssertEqual(ToolsAge.olderGames([game(built)], repo: repo.path), [], "another game's profile")
        try commit(["dm/games/\(titleID)/game.tsv": "name\tHades 2"], in: repo)
        let hades = game(built)
        XCTAssertEqual(ToolsAge.olderGames([hades], repo: repo.path), [hades.id])
    }

    func testABuildAtHeadOrFromAnUnknownCommitIsNotMarked() throws {
        let (repo, _) = try fixture()
        let head = try commit(["dm/host/hle_fs.c": "two"], in: repo)
        XCTAssertEqual(ToolsAge.olderGames([game(head)], repo: repo.path), [])
        XCTAssertEqual(ToolsAge.olderGames([game(String(repeating: "0", count: 40))], repo: repo.path), [], "a commit the checkout does not have")
    }

    /// A checkout of this repository: tools/engine.py and .upstream-ref at its root, the engine in engine/ as a git repository of its own.
    /// What counts is the engine's history (the pin and the series), never the launcher's own commits (#214, step 2).
    func testTheEnginesHistoryCountsAndTheCheckoutsDoesNot() throws {
        let checkout = temporary.appendingPathComponent("nx2apple")
        let engine = checkout.appendingPathComponent("engine")
        try FileManager.default.createDirectory(at: engine, withIntermediateDirectories: true)
        try git("init", "-b", "main", in: checkout)
        try commit(["tools/engine.py": "x", ".upstream-ref": String(repeating: "a", count: 40) + "\n", "frontend/a.swift": "one"], in: checkout)
        try git("init", "-b", "main", in: engine)
        let built = try commit(["dm/tools/nx_extract/Program.cs": "one", "dm/host/hle_fs.c": "one"], in: engine)
        XCTAssertEqual(ToolsAge.head(repo: checkout.path), built, "the commit a build records is the engine's")
        try commit(["frontend/a.swift": "two", "dm/host/hle_fs.c": "launcher file with an engine-looking name"], in: checkout)
        XCTAssertEqual(ToolsAge.olderGames([game(built)], repo: checkout.path), [], "the checkout moved, the engine did not")
        try commit(["dm/host/hle_fs.c": "two"], in: engine)   // a new pin or a changed patch
        let hades = game(built)
        XCTAssertEqual(ToolsAge.olderGames([hades], repo: checkout.path), [hades.id])
    }

    func testAFolderThatIsNotAGitCheckoutMarksNothing() throws {
        let zip = temporary.appendingPathComponent("zip")
        try FileManager.default.createDirectory(at: zip.appendingPathComponent("dm/host"), withIntermediateDirectories: true)
        XCTAssertNil(ToolsAge.head(repo: zip.path))
        XCTAssertEqual(ToolsAge.olderGames([game("abc")], repo: zip.path), [])
    }

    private let currentChain = "95ba69b5403e"
    private let previousChain = "e047be1b6829"

    private func macGame(_ name: String, chain: String?, commit: String? = nil, hostRevision: String? = nil, bundleTitleID: String? = nil,
                         hasHost: Bool = true) throws -> LibraryGame {
        let app = temporary.appendingPathComponent(name + ".app")
        let executables = app.appendingPathComponent("Contents/MacOS")
        try FileManager.default.createDirectory(at: executables, withIntermediateDirectories: true)
        for executable in hasHost ? ["nxnative", "dmhost"] : ["nxnative"] {
            try FileManager.default.createSymbolicLink(at: executables.appendingPathComponent(executable),
                                                       withDestinationURL: URL(fileURLWithPath: "/usr/bin/true"))
        }
        var info = ["DMTitleID": bundleTitleID ?? titleID, "CFBundleExecutable": "nxnative"]
        info["DMChain"] = chain
        info["DMCommit"] = commit
        info["DMHostRevision"] = hostRevision
        try PropertyListSerialization.data(fromPropertyList: info, format: .xml, options: 0)
            .write(to: app.appendingPathComponent("Contents/Info.plist"))
        return LibraryGame(titleID: titleID, name: name, appPath: app.path)
    }

    private func check(_ age: ToolsAge, games: [LibraryGame], repo: URL, marks: Set<UUID>) {
        let updated = expectation(description: "Tools age is published")
        let subscription = age.$older.dropFirst().sink { result in
            XCTAssertTrue(Thread.isMainThread)
            XCTAssertEqual(result, marks)
            updated.fulfill()
        }
        age.check(games: games, repo: repo.path)
        withExtendedLifetime(subscription) { wait(for: [updated], timeout: 3) }
    }

    func testAReleaseMarksOnlyValidMacGamesWithADifferentShaderChain() throws {
        let engine = temporary.appendingPathComponent("release-engine")
        let chainHeader = engine.appendingPathComponent("dm/gfx/nvn/dmsh_chain.h")
        let marker = engine.appendingPathComponent(EngineLayout.marker)
        for file in [chainHeader, marker] {
            try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        }
        try Data().write(to: marker)
        try "#define DMSH_CHAIN \"\(currentChain)\"\n".write(to: chainHeader, atomically: true, encoding: .utf8)
        XCTAssertNil(ToolsAge.head(repo: engine.path), "a release engine has no Git history")

        var old = try macGame("Old", chain: previousChain)
        let matching = try macGame("Matching", chain: currentChain)
        let unstamped = try macGame("Unstamped", chain: nil)
        let malformed = try macGame("Malformed", chain: "not-a-shader-chain")
        let trailingNewline = try macGame("Trailing newline", chain: previousChain + "\n")
        let wrongGame = try macGame("Wrong title", chain: previousChain, bundleTitleID: "01007EF00011E000")
        let invalid = try macGame("Missing host", chain: previousChain, hasHost: false)
        let age = ToolsAge()
        check(age, games: [old, matching, unstamped, malformed, trailingNewline, wrongGame, invalid], repo: engine, marks: [old.id])

        guard age.older == [old.id] else { return }
        old.appPath = matching.appPath
        check(age, games: [old], repo: engine, marks: [])

        // Switching back to the earlier engine also makes a valid build differ from the selected tools.
        try "#define DMSH_CHAIN \"\(previousChain)\"\n".write(to: chainHeader, atomically: true, encoding: .utf8)
        check(age, games: [matching], repo: engine, marks: [matching.id])
    }

    func testRecheckingAfterAnExternalInstallUsesTheReplacementBundle() throws {
        let (repo, _) = try fixture()
        try commit(["dm/gfx/nvn/dmsh_chain.h": "#define DMSH_CHAIN \"\(currentChain)\"\n"], in: repo)
        let game = try macGame("Externally updated", chain: previousChain)
        let age = ToolsAge()
        check(age, games: [game], repo: repo, marks: [game.id])

        let plist = URL(fileURLWithPath: game.appPath).appendingPathComponent("Contents/Info.plist")
        var info = try XCTUnwrap(PropertyListSerialization.propertyList(from: Data(contentsOf: plist),
                                                                       options: [], format: nil) as? [String: String])
        info["DMChain"] = currentChain
        try PropertyListSerialization.data(fromPropertyList: info, format: .xml, options: 0)
            .write(to: plist, options: .atomic)

        check(age, games: [game], repo: repo, marks: [])
    }

    func testShaderChainAndGitMarksAreCombined() throws {
        let (repo, built) = try fixture()
        try commit(["dm/host/hle_fs.c": "two", "dm/gfx/nvn/dmsh_chain.h": "#define DMSH_CHAIN \"\(currentChain)\"\n"], in: repo)
        let changedHost = LibraryGame(titleID: titleID, name: "Older host", toolsCommit: built)
        let changedChain = try macGame("Older shader chain", chain: previousChain)
        check(ToolsAge(), games: [changedHost, changedChain], repo: repo, marks: [changedHost.id, changedChain.id])
    }

    func testRoutedMacGamesCompareTheBundleAgainstTheirOwnEngine() throws {
        let (repo, previous) = try fixture()
        let routed = temporary.appendingPathComponent("upstream")
        try git("clone", repo.path, routed.path, in: temporary)
        try commit(["dm/gfx/nvn/dmsh_chain.h": "#define DMSH_CHAIN \"\(previousChain)\"\n"], in: repo)
        let latest = try commit(["dm/host/hle_fs.c": "upstream host", "dm/gfx/nvn/dmsh_chain.h": "#define DMSH_CHAIN \"\(currentChain)\"\n"], in: routed)
        let engines = [titleID: LocalMacBuild.Engine(path: routed.path, commit: latest)]

        var current = try macGame("Current routed build", chain: currentChain, commit: String(latest.prefix(12)))
        current.toolsCommit = previous
        let oldHost = try macGame("Earlier routed host", chain: currentChain, commit: String(previous.prefix(12)))
        let oldChain = try macGame("Earlier routed shaders", chain: previousChain, commit: latest)
        XCTAssertEqual(ToolsAge.differences([current, oldHost, oldChain], repo: repo.path, engines: engines), [oldHost.id, oldChain.id])

        let unstamped = try macGame("Other graphics backend", chain: nil, commit: latest)
        XCTAssertTrue(ToolsAge.differences([unstamped], repo: repo.path, engines: engines).isEmpty)

        let hostRevision = "a0123456789b"
        let patched = try macGame("Local touch host", chain: currentChain, commit: String(latest.prefix(12)) + "+dirty", hostRevision: hostRevision)
        let patchedEngine = LocalMacBuild.Engine(path: routed.path, commit: latest, hostRevision: hostRevision)
        XCTAssertEqual(ToolsAge.differences([current, patched], repo: repo.path, engines: [titleID: patchedEngine]), [current.id])
    }

    /// Small flat shader image with two files, using the same offsets as dm/tools/romfs.py.
    private func shaderImage(_ id: String, inputs: String) -> Data {
        let stamp = Data("game\t\(id)\ninputs\t\(inputs)\n".utf8)
        let names = Data("first.metallibinputs.tsv".utf8)
        var bytes = Data("DMROMFS1".utf8)
        func put<T: FixedWidthInteger>(_ n: T) {
            withUnsafeBytes(of: n.littleEndian) { bytes.append(contentsOf: $0) }
        }
        put(UInt64(36 + stamp.count)); put(UInt64(72 + names.count)); put(UInt64(3))
        bytes.append(Data("MTLB".utf8)); bytes.append(stamp)
        put(UInt64(1)); put(UInt64(2)); put(UInt64(0))
        put(UInt64(32)); put(UInt64(4)); put(UInt32(0)); put(UInt16(14)); put(UInt16(1))
        put(UInt64(36)); put(UInt64(stamp.count)); put(UInt32(14)); put(UInt16(10)); put(UInt16(1))
        bytes.append(names)
        return bytes
    }

    func testInstalledHostAndShadersAreIndependentOfNextBuild() throws {
        let (repo, built) = try fixture()
        let latest = try commit(["dm/host/hle_fs.c": "new", "dm/gfx/nvn/dmsh_chain.h": "#define DMSH_CHAIN \"\(currentChain)\"\n"], in: repo)
        let engines = [titleID: LocalMacBuild.Engine(path: repo.path, commit: latest, hostRevision: "111111111111")]
        let installed = try macGame("Packed", chain: previousChain, commit: built, hostRevision: "222222222222")
        let root = URL(fileURLWithPath: installed.appPath).appendingPathComponent("Contents")
        let host = root.appendingPathComponent("MacOS/dmhost")
        try FileManager.default.removeItem(at: host) // remove fixture symlink before writing
        try Data(previousChain.utf8).write(to: host)
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: host.path)
        let dm = root.appendingPathComponent("Resources/dm")
        let msl = root.appendingPathComponent("PlugIns/ShaderLibraries.bundle/Contents/Resources/msl")
        let pso = root.appendingPathComponent("PlugIns/PipelineArchive.bundle/Contents/Resources/pso")
        for dir in [dm, msl, pso] { try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true) }
        try Data("{}".utf8).write(to: dm.appendingPathComponent("launcher.json"))
        let digest = "abcdef012345"
        let header = Data("# chain b-\(previousChain) inputs \(digest)\n".utf8)
        for file in ["c1_full.tsv", "cb_extent.tsv"] { try header.write(to: dm.appendingPathComponent(file)) }
        func marked() -> Bool { ToolsAge.differences([installed], repo: repo.path, engines: engines).contains(installed.id) }
        XCTAssertNotNil(installed.playableMacBundle)
        let image = msl.appendingPathComponent("b-\(previousChain).img")
        XCTAssertTrue(marked(), "missing embedded library")
        try Data("DMROMFS1".utf8).write(to: image)
        XCTAssertTrue(marked(), "truncated image")
        try shaderImage("01007EF00011E000", inputs: digest).write(to: image)
        XCTAssertTrue(marked(), "wrong title")
        try shaderImage(titleID, inputs: "111222333444").write(to: image)
        XCTAssertTrue(marked(), "tables describe different inputs")
        try shaderImage(titleID, inputs: digest).write(to: image)
        XCTAssertFalse(marked(), "self-contained runtime, optional pipeline archive absent")
        let prebuilt = pso.appendingPathComponent("prebuilt.tsv")
        try Data("chain\t\(currentChain)\n".utf8).write(to: prebuilt)
        XCTAssertTrue(marked(), "pipeline version mismatch")
        try Data("chain\t\(previousChain)\n".utf8).write(to: prebuilt)
        XCTAssertFalse(marked())
        try Data(currentChain.utf8).write(to: host)
        XCTAssertTrue(marked(), "host was replaced independently")
    }

    func testInstalledPortableLibrariesNeedNoNVNChain() throws {
        let (repo, built) = try fixture()
        let latest = try commit(["dm/tools/pack.py": "next"], in: repo)
        let engines = [titleID: LocalMacBuild.Engine(path: repo.path, commit: latest, hostRevision: "111111111111")]
        for api in ["vk", "gl"] {
            let installed = try macGame(api, chain: nil, commit: built, hostRevision: "222222222222")
            let root = URL(fileURLWithPath: installed.appPath).appendingPathComponent("Contents")
            let dm = root.appendingPathComponent("Resources/dm")
            let lib = root.appendingPathComponent("PlugIns/ShaderLibraries.bundle/Contents/Resources/msl/" + api)
            for dir in [dm, lib] { try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true) }
            try Data("{}".utf8).write(to: dm.appendingPathComponent("launcher.json"))
            try Data("table".utf8).write(to: lib.appendingPathComponent(api + "_shaders.tsv"))
            let binary = lib.appendingPathComponent(api + "_shaders.metallib")
            try Data("MTLB".utf8).write(to: binary)
            XCTAssertTrue(ToolsAge.differences([installed], repo: repo.path, engines: engines).isEmpty)
            try Data("bad".utf8).write(to: binary)
            XCTAssertEqual(ToolsAge.differences([installed], repo: repo.path, engines: engines), [installed.id])
        }
    }

    func testExternallyReferencedShadersStillUseTheCheckoutComparison() throws {
        let (repo, built) = try fixture()
        let latest = try commit(["dm/tools/pack.py": "new"], in: repo)
        let engines = [titleID: LocalMacBuild.Engine(path: repo.path, commit: latest)]
        let installed = try macGame("External", chain: previousChain, commit: built, hostRevision: "222222222222")
        let root = URL(fileURLWithPath: installed.appPath).appendingPathComponent("Contents")
        let dm = root.appendingPathComponent("Resources/dm")
        try FileManager.default.createDirectory(at: dm, withIntermediateDirectories: true)
        try Data("{}".utf8).write(to: dm.appendingPathComponent("launcher.json"))
        let file = root.appendingPathComponent("Info.plist")
        var info = try XCTUnwrap(PropertyListSerialization.propertyList(from: Data(contentsOf: file), format: nil) as? [String: String])
        info["DMExternalShaders"] = temporary.appendingPathComponent("external.img").path
        try PropertyListSerialization.data(fromPropertyList: info, format: .xml, options: 0).write(to: file, options: .atomic)
        XCTAssertNil(InstalledShaders.matches(try XCTUnwrap(installed.playableMacBundle), appPath: installed.appPath))
        XCTAssertEqual(ToolsAge.differences([installed], repo: repo.path, engines: engines), [installed.id])
    }

    func testWhatABuildReads() {
        for path in ["dm/host/hle_fs.c", "dm/gfx/nvn/dmsh_chain.h", "dm/tools/patch_nso.py", "dm/ios/tools/build_ipa.sh", "dm/mac/pack_app.py",
                     "scripts/build_ipa_from_nsp.py", "dm/games/game.py", "dm/games/settings.tsv", "dm/games/\(titleID)/shader_map.tsv"] {
            XCTAssertTrue(ToolsAge.affects(path, titleID: titleID), path)
        }
        for path in ["README.md", "docs/agents/04-graphics.md", "dm/games/\(titleID)/README.md", "dm/tools/tests/test_docs.py",
                     "dm/games/01007EF00011E000/game.tsv", "frontend/Sources/NX2Apple/LauncherView.swift", "scripts/regress.py"] {
            XCTAssertFalse(ToolsAge.affects(path, titleID: titleID), path)
        }
    }

    /// The check runs off the main thread and publishes the marked games.
    func testTheCheckPublishesTheMarkedGames() throws {
        let (repo, built) = try fixture()
        try commit(["dm/gfx/nvn/nvn.c": "new"], in: repo)
        let marked = LibraryGame(titleID: titleID, name: "Hades", toolsCommit: built)
        let unmarked = LibraryGame(titleID: titleID, name: "Old build")
        let age = ToolsAge()
        age.check(games: [marked, unmarked], repo: repo.path)
        let done = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in !age.older.isEmpty }, object: nil)
        wait(for: [done], timeout: 10)
        XCTAssertEqual(age.older, [marked.id])
    }

    /// A library file from before the commit was recorded still loads; a finished build records its commit.
    func testTheCommitIsRecordedAndOldLibrariesLoad() throws {
        let file = temporary.appendingPathComponent("library.json")
        let id = UUID()
        try #"{"games":[{"id":"\#(id.uuidString)","titleID":"\#(titleID)","name":"Hades"}],"folder":""}"#.write(to: file, atomically: true, encoding: .utf8)
        let library = GameLibrary(file: file)
        XCTAssertNil(library.error)
        XCTAssertEqual(library.games.first?.toolsCommit, "")
        let app = temporary.appendingPathComponent("DmShell.app")
        try FileManager.default.createDirectory(at: app, withIntermediateDirectories: true)
        try Data("plist".utf8).write(to: app.appendingPathComponent("Info.plist"))
        library.recordCompletedIOS(archive: "", app: app.path, commit: "abc123", for: id)
        XCTAssertEqual(GameLibrary(file: file).games.first?.toolsCommit, "abc123")
        library.recordCompletedIOS(archive: "", app: app.path, for: id)   // a build from a checkout without git: nothing to compare
        XCTAssertEqual(GameLibrary(file: file).games.first?.toolsCommit, "")
    }
}
