import Foundation
import NXCore

/// Which library games were built with different tools than the selected engine (LNPANDY/NX2Apple#65): a finished build
/// records the engine's commit (LibraryGame.toolsCommit); once the engine has moved on, a game is marked when files a build uses
/// changed between that commit and the engine's HEAD. Only a change that can alter the built game counts, so a docs-only
/// pull marks nothing. The engine is `engine/` of the checkout (EngineLayout.root), a git repository whose HEAD is the pin plus the
/// patch series (tools/engine.py sync), so the diff is exactly what a new pin or a changed patch did to the build's files, and
/// the launcher's own commits never count (#214, step 2: the checkout itself holds no engine files).
/// A Mac game's bundle can also name the shader chain it was built with. This detects a chain change even when the release
/// engine has no Git history or the library has no build commit.
final class ToolsAge: ObservableObject {
    /// The games whose build tools differ from the current engine.
    @Published private(set) var older: Set<UUID> = []
    private var generation = 0

    init(older: Set<UUID> = []) { self.older = older }

    /// Runs git off the main thread; a check started later wins over one still running (the repository may move in between).
    func check(games: [LibraryGame], repo: String) {
        generation += 1
        let mine = generation
        DispatchQueue.global(qos: .utility).async {
            let engines = LocalMacBuild.configurations().compactMapValues(\.engine)
            let result = Self.differences(games, repo: repo, engines: engines)
            DispatchQueue.main.async {
                guard mine == self.generation, result != self.older else { return }
                self.older = result
            }
        }
    }

    /// A Mac app carries its own build metadata, even if a bridge chose a different engine than the launcher recorded.
    nonisolated static func differences(_ games: [LibraryGame], repo: String, engines: [String: LocalMacBuild.Engine]) -> Set<UUID> {
        let pattern = #"\A[0-9a-f]{12}\z"#
        // A registered, self-contained app runs the host and shaders inside that app.
        // Check them even if the checkout is unavailable or the pinned commit has moved.
        var marked: Set<UUID> = []
        let apps = games.map { game in (game: game, bundle: game.playableMacBundle) }.filter { item in
            guard engines[item.game.titleID] != nil, let bundle = item.bundle,
                  let compatible = InstalledShaders.matches(bundle, appPath: item.game.appPath) else { return true }
            if !compatible { marked.insert(item.game.id) }
            return false
        }
        let groups = Dictionary(grouping: apps) { item in
            item.bundle == nil ? nil : engines[item.game.titleID]
        }
        for (engine, items) in groups {
            let checkout = engine?.path ?? repo
            let currentCommit = head(repo: checkout)
            if let engine, currentCommit != engine.commit { continue }
            let builds = items.map { item in
                // Older routed Mac builds can carry a library stamp from the unrelated launcher checkout.
                let commit = item.bundle?.toolsCommit ?? (engine == nil ? item.game.toolsCommit : "")
                return (id: item.game.id, titleID: item.game.titleID, commit: commit)
            }
            if let currentCommit {
                marked.formUnion(olderGames(builds, repo: checkout, currentCommit: currentCommit))
            }
            if let localHost = engine?.hostRevision {
                marked.formUnion(items.filter { $0.bundle?.hostRevision != localHost }.map { $0.game.id })
            }
            // A missing shader stamp is normal for graphics backends other than NVN.
            if let currentChain = EngineLayout.shaderChain(repo: checkout),
               currentChain.range(of: pattern, options: .regularExpression) != nil {
                for item in items {
                    if let chain = item.bundle?.shaderChain, chain != currentChain,
                       chain.range(of: pattern, options: .regularExpression) != nil {
                        marked.insert(item.game.id)
                    }
                }
            }
        }
        return marked
    }

    /// The engine's folders and files a build reads (scripts/build_ipa_from_nsp.py's `repo / …` paths): the host, the
    /// graphics layers and their shader chain, the rewriter and extraction tools, the iOS and Mac app shells, the third-party
    /// libraries, the build script itself, and the profile code (game.py, profile_guess.py, the launch settings).
    nonisolated static let buildInputs = ["dm/host/", "dm/gfx/", "dm/tools/", "dm/ios/", "dm/mac/", "dm/third_party/",
                                          "scripts/build_ipa_from_nsp.py", "dm/games/game.py", "dm/games/profile_guess.py",
                                          "dm/games/settings."]

    /// Whether a changed file (a path relative to the engine) can change what a build of this game makes: a build input,
    /// or a file of the game's own profile (dm/games/<title ID>/). Notes (*.md) and tests are read by no build.
    nonisolated static func affects(_ path: String, titleID: String) -> Bool {
        if path.hasSuffix(".md") || path.contains("/tests/") { return false }
        if path.hasPrefix("dm/games/" + titleID + "/") { return true }
        return buildInputs.contains { path.hasPrefix($0) }
    }

    /// What identifies the engine a build used. A git engine: its commit (the pin plus the series). A release engine tree has no
    /// history but names itself (`.engine-id`, `<pin>-<12 hex of the series>`): `engine:<id>` then, so a game built with it can
    /// tell that the engine moved on (LNPANDY/NX2Apple#944). nil when the engine says neither.
    nonisolated static func head(repo: String, git: GitCheckout = SystemGitCheckout()) -> String? {
        let engine = EngineLayout.root(repo)
        guard !engine.isEmpty else { return nil }
        if FileManager.default.fileExists(atPath: engine + "/.git"), git.binary != nil {
            let r = git.run(engine, ["rev-parse", "HEAD"])
            let commit = r.out.trimmingCharacters(in: .whitespacesAndNewlines)
            if r.ok && !commit.isEmpty { return commit }
        }
        return EngineStore.identity(of: URL(fileURLWithPath: engine)).map { releasePrefix + $0 }
    }

    nonisolated static let releasePrefix = "engine:"

    /// The files changed between a recorded commit and the engine's HEAD; nil when git cannot tell (a commit the engine does not
    /// have, as for a game built before step 2 or after engine/ was made anew), which marks nothing rather than everything.
    nonisolated static func changedFiles(since commit: String, repo: String, git: GitCheckout = SystemGitCheckout()) -> [String]? {
        guard git.binary != nil else { return nil }
        let r = git.run(EngineLayout.root(repo), ["diff", "--name-only", "--no-renames", commit, "HEAD", "--"])
        guard r.ok else { return nil }
        return r.out.split(separator: "\n").map(String.init).filter { !$0.isEmpty }
    }

    /// The games marked: one `git diff` per distinct recorded commit, then each game's files are filtered by its title ID.
    nonisolated static func olderGames(_ builds: [(id: UUID, titleID: String, commit: String)], repo: String, currentCommit: String? = nil) -> Set<UUID> {
        let recorded = builds.filter { !$0.commit.isEmpty }
        guard !recorded.isEmpty, let head = currentCommit ?? head(repo: repo) else { return [] }
        var diffs: [String: [String]] = [:]
        var marked: Set<UUID> = []
        for build in recorded where build.commit != head {
            // A release engine tree has no history to diff: any other engine than the one the game was built with counts, and the
            // note says "different tools", never that a fix is in it. The files that changed are unknown there.
            if build.commit.hasPrefix(releasePrefix) || head.hasPrefix(releasePrefix) { marked.insert(build.id); continue }
            if diffs[build.commit] == nil { diffs[build.commit] = changedFiles(since: build.commit, repo: repo) ?? [] }
            if diffs[build.commit]!.contains(where: { affects($0, titleID: build.titleID) }) { marked.insert(build.id) }
        }
        return marked
    }
}
