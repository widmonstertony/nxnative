import Foundation

/// Runs only for the install that just succeeded, while the queue still owns its work directory.
/// Never sweep the library, other builds, older .app bundles or anything on the input volume.
package enum MacBuildCleanup {
    package static let defaultsKey = "tonton.cleanAfterMacInstall"
    private static let keepForRollback: Set<String> = [
        "0100B0701AA78000", "010070E022546000", "010023301E41C000" // Fate: Samurai, hollow, stay night
    ]

    /// A best-effort count of removed items. Failure to reclaim space cannot fail an install.
    @discardableResult
    package static func run(app: URL, workDir: String, expectedID: String?, inputs: [String],
                            configFile: String? = ProcessInfo.processInfo.environment["TONTON_BUILD_CONFIG"]) -> Int {
        guard workDir.hasPrefix("/"), let bundle = try? MacGameBundle.read(app) else { return 0 }
        let id = bundle.titleID.uppercased()
        guard expectedID == nil || expectedID?.uppercased() == id, !keepForRollback.contains(id),
              !LocalMacBuild.updating(titleID: id),
              let data = try? Data(contentsOf: app.appendingPathComponent("Contents/Info.plist")),
              let info = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any],
              info["DMTitleID"] as? String == id, !info.keys.contains(where: { $0.hasPrefix("DMExternal") })
        else { return 0 }

        let work = URL(fileURLWithPath: workDir, isDirectory: true).standardizedFileURL
        guard work.pathComponents.count > 2, local(work), local(app),
              !inside(app.path, work.path), !inside(work.path, app.path),
              !inputs.contains(where: { inside($0, work.path) }),
              packed(app, "romfs.img", plugin: "GameData") else { return 0 }
        let configs = LocalMacBuild.configurations(file: configFile)
        if let configFile, configs.isEmpty || inside(configFile, work.path) { return 0 }
        let leaf = work.lastPathComponent.uppercased()
        let standard = leaf == id + "_BUILD"
        if let config = configs[id] {
            let legacy = leaf == id || (leaf == "BUILD" && work.deletingLastPathComponent().lastPathComponent.uppercased() == id)
            guard standard || legacy, config.workDirectory == work.path, config.outputDirectory == app.deletingLastPathComponent().path,
                  info["CFBundleIdentifier"] as? String == config.bundleID,
                  info["DMPackageVersion"] as? String == "v\(config.version)" else { return 0 }
        } else if !standard {
            return 0
        }
        // Do not resolve input paths here: the disk may have been disconnected after packing.
        for (other, config) in configs {
            if other != id && (inside(config.workDirectory, work.path) || inside(work.path, config.workDirectory)) { return 0 }
            let inputs = [config.sourceDirectory, config.icon, config.nvnCapture ?? ""] + config.profileDirectories
            if inputs.contains(where: { inside($0, work.path) }) { return 0 }
        }

        var removed = PostBuildCleanup.cleanWorkDirectory(work.path, macOnly: true)
        // Only discard retired Mac images when both the installed and incremental copies of
        // the current chain are present. Keep active CAS, PSOs, captures and unknown files.
        guard let chain = info["DMChain"] as? String, matches(chain, "^[0-9a-f]{12}$"),
              packed(app, "msl/b-\(chain).img", plugin: "ShaderLibraries"),
              regular(work.appendingPathComponent("shader/cache/b-\(chain).img")) else { return removed }
        let obsolete = work.appendingPathComponent("obsolete")
        for stamp in children(obsolete) where matches(stamp, "^[0-9]{4}-[0-9]{2}-[0-9]{2} [0-9]{6} build$") {
            let shader = obsolete.appendingPathComponent(stamp + "/shader")
            let cache = shader.appendingPathComponent("cache")
            for name in children(cache) where matches(name, #"^b-[0-9a-f]{12}\.img(\.part)?$"#) {
                let old = String(name.dropFirst(2).prefix(12))
                guard old != chain else { continue }
                let file = cache.appendingPathComponent(name)
                guard regular(file), (try? FileManager.default.removeItem(at: file)) != nil else { continue }
                removed += 1
                let key = shader.appendingPathComponent("mac-b-\(old).key")
                if name.hasSuffix(".img"), regular(key), (try? FileManager.default.removeItem(at: key)) != nil { removed += 1 }
            }
        }
        return removed
    }

    private static func matches(_ name: String, _ pattern: String) -> Bool {
        name.range(of: pattern, options: .regularExpression) == name.startIndex..<name.endIndex
    }

    private static func inside(_ path: String, _ root: String) -> Bool {
        let candidate = path.lowercased()
        let directory = root.lowercased()
        return candidate == directory || candidate.hasPrefix(directory + "/")
    }

    private static func local(_ url: URL) -> Bool {
        url.resolvingSymlinksInPath().path == url.path &&
            (try? url.resourceValues(forKeys: [.volumeIsLocalKey]).volumeIsLocal) == true
    }

    private static func children(_ url: URL) -> [String] {
        guard local(url) else { return [] }
        return (try? FileManager.default.contentsOfDirectory(atPath: url.path)) ?? []
    }

    private static func regular(_ url: URL) -> Bool {
        guard local(url), let values = try? url.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey]) else { return false }
        return values.isRegularFile == true && (values.fileSize ?? 0) > 0
    }

    private static func packed(_ app: URL, _ file: String, plugin: String) -> Bool {
        ["Contents/PlugIns/\(plugin).bundle/Contents/Resources/", "Contents/Resources/"].contains {
            regular(app.appendingPathComponent($0 + file))
        }
    }
}
