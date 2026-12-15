import AppKit
import CloudKit
import CryptoKit
import Darwin

@_silgen_name("save_sync_mount")
private func syncMount(_ save: UnsafePointer<CChar>, _ title: UnsafePointer<CChar>) -> Int32
@_silgen_name("save_sync_launch_state")
private func syncLaunchState(_ save: UnsafePointer<CChar>) -> Int32
@_silgen_name("save_sync_flush")
private func syncFlush(_ timeout: Int32) -> Int32
@_silgen_name("save_sync_after_exit")
private func syncAfterExit(_ save: UnsafePointer<CChar>, _ title: UnsafePointer<CChar>) -> Int32
@_silgen_name("front_cloudkit_account")
private func syncAccount(_ scope: UnsafeMutablePointer<CChar>) -> Int32

@main
enum GameboxMain {
    @MainActor static func main() async {
        let args = Array(CommandLine.arguments.dropFirst())
        if args.first == "--cloud-game" {
            await GameboxCloud.run(args)
        } else if args.first == "--cloud-status", args.count <= 2 {
            await GameboxCloud.status(title: args.dropFirst().first)
        } else {
            TonTonGamebox.main()
        }
    }
}

enum GameboxCloud {
    private static var container: String? {
        (Bundle.main.object(forInfoDictionaryKey: "DMCloudSaveContainer") as? String)
            .flatMap { $0.hasPrefix("iCloud.") ? $0 : nil }
    }
    static var enabled: Bool { container != nil }

    static func usesOriginalBackups(overrides: [String: String], settings: [String: String]) -> Bool {
        // A folder transport or a different player's save owns this launch.
        // Exactly one transport may write the save during a session.
        !["DM_SAVE", "DM_ROOT", "DM_SAVE_SYNC"].contains { overrides[$0] != nil || settings[$0] != nil }
    }

    static func launchSettings(support: URL, bundle: Bundle?) -> [String: String] {
        let files = [support.appendingPathComponent("env.txt"),
                     bundle?.resourceURL?.appendingPathComponent("dm/env.txt")].compactMap { $0 }
        var settings: [String: String] = [:]
        for url in files {
            guard let value = try? String(contentsOf: url, encoding: .utf8) else { continue }
            for line in value.split(separator: "\n") {
                let parts = line.split(separator: "=", maxSplits: 1, omittingEmptySubsequences: false)
                guard parts.count == 2 else { continue }
                let key = parts[0].trimmingCharacters(in: .whitespaces)
                if settings[key] == nil { settings[key] = parts[1].trimmingCharacters(in: .whitespacesAndNewlines) }
            }
        }
        return settings
    }

    /// Read only: account identity and existing record metadata, never save assets.
    static func inspectBackups(titles: [String]) async throws -> Int {
        guard let name = container else { throw NSError(domain: "TonTonCloud", code: 2) }
        let ck = CKContainer(identifier: name)
        guard try await ck.accountStatus() == .available else { throw NSError(domain: "TonTonCloud", code: 3) }
        let user = try await ck.userRecordID()
        let hash = SHA256.hash(data: Data("\(name):\(user.recordName)".utf8))
        let scope = hash.prefix(16).map { String(format: "%02x", $0) }.joined()
        var transportScope = [CChar](repeating: 0, count: 33)
        let matches = transportScope.withUnsafeMutableBufferPointer {
            syncAccount($0.baseAddress!) != 0 && String(cString: $0.baseAddress!) == scope
        }
        guard matches else { throw NSError(domain: "TonTonCloud", code: 5) }
        let ids = Set(titles.filter(valid)).sorted().map { CKRecord.ID(recordName: "save1-\(scope)-\($0)") }
        if ids.isEmpty { return 0 }
        let records = try await ck.privateCloudDatabase.records(for: ids, desiredKeys: ["digest"])
        var count = 0
        for id in ids {
            guard let result = records[id] else { throw NSError(domain: "TonTonCloud", code: 6) }
            switch result {
            case .success(let record):
                guard record.recordType == "TonTonSaveV1", record["digest"] is String else {
                    throw NSError(domain: "TonTonCloud", code: 7)
                }
                count += 1
            case .failure(let error):
                if (error as? CKError)?.code != .unknownItem { throw error }
            }
        }
        return count
    }

    private static var home: URL { FileManager.default.homeDirectoryForCurrentUser }
    private static func valid(_ title: String) -> Bool {
        title.range(of: "^[0-9A-F]{16}$", options: .regularExpression) != nil
    }

    @discardableResult
    static func start(title: String, app: URL, skipSettings: Bool, environment: [String: String] = [:]) throws -> Process {
        guard valid(title), let exe = Bundle.main.executableURL else { throw NSError(domain: "TonTon", code: 2) }
        let logDir = home.appendingPathComponent("Library/Logs/nxnative")
        try FileManager.default.createDirectory(at: logDir, withIntermediateDirectories: true)
        let path = logDir.appendingPathComponent(title + ".icloud.log").path
        let fd = Darwin.open(path, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW, 0o600)
        guard fd >= 0 else { throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno)) }
        let log = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        let worker = Process()
        worker.executableURL = exe
        worker.arguments = ["--cloud-game", title, app.path, skipSettings ? "1" : "0"]
        var inherited = ProcessInfo.processInfo.environment
        inherited["TONTON_GAME_ENV"] = String(data: try JSONEncoder().encode(environment), encoding: .utf8)
        worker.environment = inherited
        worker.standardOutput = log
        worker.standardError = log
        try worker.run()
        return worker
    }

    static func status(title: String?) async {
        guard let name = container else { print("CloudKit not configured"); exit(2) }
        do {
            let ck = CKContainer(identifier: name)
            guard try await ck.accountStatus() == .available else { exit(3) }
            let user = try await ck.userRecordID()
            let hash = SHA256.hash(data: Data("\(name):\(user.recordName)".utf8))
            let scope = hash.prefix(16).map { String(format: "%02x", $0) }.joined()
            var transportScope = [CChar](repeating: 0, count: 33)
            let transportMatches = transportScope.withUnsafeMutableBufferPointer {
                syncAccount($0.baseAddress!) != 0 && String(cString: $0.baseAddress!) == scope
            }
            guard transportMatches else { print("CloudKit sync transport did not match the account"); exit(5) }
            if let title {
                guard valid(title) else { exit(2) }
                let id = CKRecord.ID(recordName: "save1-\(scope)-\(title)")
                let records = try await ck.privateCloudDatabase.records(for: [id], desiredKeys: ["digest"])
                guard let result = records[id] else { exit(5) }
                let record = try result.get()
                guard record.recordType == "TonTonSaveV1", record["digest"] is String else { exit(5) }
                print("Existing TonTon backup confirmed for \(title)")
            }
            print("CloudKit account available for \(name)")
        } catch {
            let e = error as NSError
            print("CloudKit error \(e.domain) \(e.code)")
            exit(4)
        }
    }

    @MainActor private static func running(_ id: String) -> NSRunningApplication? {
        NSRunningApplication.runningApplications(withBundleIdentifier: id).first { !$0.isTerminated }
    }

    // The save store is locked until the mounting process exits. Keep the
    // launcher's session lock, but let a short-lived child own the preflight
    // mount so the game and the post-exit sender can each acquire the store.
    // Use explicit receipts: an early return from main (status 0) is not success.
    enum Preparation: Int32 {
        case compared = 20
        case deferred = 21
        case unavailable = 22
    }

    static func prepareForLaunch(_ process: Process) throws -> Preparation {
        try process.run()
        process.waitUntilExit()
        guard process.terminationReason == .exit,
              let result = Preparation(rawValue: process.terminationStatus) else {
            throw NSError(domain: "TonTonCloud", code: Int(process.terminationStatus),
                          userInfo: [NSLocalizedDescriptionKey: "Save preparation did not complete. Launch stopped."])
        }
        return result
    }

    // The child returns no receipt on a failed mount. Never flush an unverified store.
    static func preparation(mount: () -> Int32, readiness: () -> Int32,
                            flush: (Int32) -> Int32) -> Preparation? {
        guard mount() == 0 else { return nil }
        let state = readiness()
        guard state >= 0 else { return .unavailable }
        guard state > 0 else { return .deferred }
        return flush(18_000) != 0 ? .compared : .deferred
    }

    /// The parent holds the session lock through the entire game and any final send.
    /// Keep actual process status handling, environment selection and locking together.
    struct Session {
        let support: URL
        let title: String
        let overrides: [String: String]
        let settings: [String: String]

        var managed: Bool { usesOriginalBackups(overrides: overrides, settings: settings) }
        var save: String { support.appendingPathComponent("save").path }

        @MainActor func launch(activateExisting: () -> Bool, preflight: () throws -> Process,
                               unavailable: () -> Void, play: ([String: String]) async throws -> Void,
                               afterExit: (String, String) -> Void) async throws {
            let lock = Darwin.open(support.appendingPathComponent(".tonton-cloud.lock").path,
                                   O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0o600)
            guard lock >= 0 else { throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno)) }
            defer { close(lock) }
            guard flock(lock, LOCK_EX | LOCK_NB) == 0, !activateExisting() else { return }
            var environment = overrides
            var compared = false
            if managed {
                switch try prepareForLaunch(preflight()) {
                case .compared: compared = true
                case .deferred: break
                case .unavailable: unavailable(); return
                }
                environment["DM_SAVE_SYNC"] = "0"
            }
            if environment["DM_SAVE"] == nil, settings["DM_SAVE"] == nil,
               environment["DM_ROOT"] == nil, settings["DM_ROOT"] == nil {
                environment["DM_SAVE"] = save
            }
            guard !activateExisting() else { return }
            try await play(environment)
            if compared { afterExit(save, title) }
        }
    }

    @MainActor static func run(_ args: [String]) async {
        guard enabled, args.count == 4, valid(args[1]), ["0", "1", "prepare"].contains(args[3]) else { return }
        let title = args[1]
        let app = URL(fileURLWithPath: args[2]).standardizedFileURL.resolvingSymlinksInPath()
        let fm = FileManager.default
        let roots = fm.urls(for: .applicationDirectory, in: [.localDomainMask, .userDomainMask])
        guard roots.contains(where: { app.path.hasPrefix($0.standardizedFileURL.resolvingSymlinksInPath().path + "/") }),
              let bundle = Bundle(url: app), let id = bundle.bundleIdentifier,
              (bundle.object(forInfoDictionaryKey: "DMTitleID") as? String)?.uppercased() == title else { return }
        if let game = running(id) { game.activate(); return }
        let support = home.appendingPathComponent("Library/Application Support/nxnative")
            .appendingPathComponent(title)
        do {
            try fm.createDirectory(at: support, withIntermediateDirectories: true)
            let settings = launchSettings(support: support, bundle: bundle)
            let launchData = ProcessInfo.processInfo.environment["TONTON_GAME_ENV"]?.data(using: .utf8)
            let overrides = launchData.flatMap { try? JSONDecoder().decode([String: String].self, from: $0) } ?? [:]
            // Custom player saves and explicit folder transports retain their own location.
            // The managed path and the standalone launcher must agree on the save location.
            let session = Session(support: support, title: title, overrides: overrides, settings: settings)
            let useCloud = session.managed
            let save = session.save
            if useCloud {
                unsetenv("DM_SAVE_SYNC")
                setenv("DM_SAVE_SYNC_CHOICE", "ask", 1)
            }
            if args[3] == "prepare" {
                guard useCloud else { return }
                guard let receipt = preparation(mount: { syncMount(save, title) },
                                                readiness: { syncLaunchState(save) },
                                                flush: { syncFlush($0) }) else {
                    fputs("TonTon: save busy or recovery incomplete, launch stopped\n", stderr)
                    return
                }
                if receipt == .unavailable {
                    fputs("TonTon: cloud comparison failed and no local save is available; launch stopped\n", stderr)
                }
                exit(receipt.rawValue)
            }
            try await session.launch(activateExisting: {
                guard let game = running(id) else { return false }
                game.activate()
                return true
            }, preflight: {
                guard let exe = Bundle.main.executableURL else { throw CocoaError(.fileNoSuchFile) }
                let child = Process()
                child.executableURL = exe
                child.arguments = ["--cloud-game", title, app.path, "prepare"]
                return child
            }, unavailable: {
                let chinese = Locale.preferredLanguages.first?.hasPrefix("zh") == true
                _ = NSApplication.shared
                let alert = NSAlert()
                alert.messageText = chinese ? "暂未启动游戏" : "Game launch paused"
                alert.informativeText = chinese
                    ? "无法核对 iCloud 备份，本机也没有可用的存档。为避免误开新游戏，请检查网络和 iCloud 后重试。"
                    : "The iCloud backup could not be checked and no local save is available. Check your connection and iCloud, then try again."
                NSApp.activate(ignoringOtherApps: true)
                alert.runModal()
            }, play: { environment in
                let configuration = NSWorkspace.OpenConfiguration()
                if args[3] == "1" { configuration.arguments = ["--no-launcher"] }
                configuration.environment = environment
                let game = try await NSWorkspace.shared.openApplication(at: app, configuration: configuration)
                while !game.isTerminated { try await Task.sleep(for: .seconds(1)) }
            }, afterExit: { _ = syncAfterExit($0, $1) })
        } catch {
            FileHandle.standardError.write(Data("TonTon: \(error.localizedDescription)\n".utf8))
        }
    }
}
