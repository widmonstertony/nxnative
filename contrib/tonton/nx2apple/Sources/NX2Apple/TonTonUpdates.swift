import AppKit
import SwiftUI
import NXCore
import NXModel

/// Maintenance receipts and installed bundle metadata. No game sources or saves are opened.
struct TonTonUpdates: View {
    @EnvironmentObject var loc: Localizer
    @State private var cancelError = false

    static var reportURL: URL? {
        guard let path = Bundle.main.object(forInfoDictionaryKey: "TonTonUpdateReport") as? String else { return nil }
        return URL(fileURLWithPath: path)
    }

    private struct Job: Decodable, Identifiable {
        let title: String
        let name: String
        let state: String
        let detail: String?
        let log: String?
        let cancelToken: UUID?
        var id: String { title }
    }
    private struct Report: Decodable { let jobs: [Job] }

    /// The report retains old successes when a different title changes. Require a newer matching
    /// local bundle as well, even when the report itself was just rewritten.
    @MainActor static func reconcile(_ url: URL, queue: BuildQueueStore, games: [LibraryGame],
                                     engineID: String, configFile: String? = ProcessInfo.processInfo.environment["TONTON_BUILD_CONFIG"]) {
        guard queue.entries.contains(where: { $0.status == .failed && $0.target == BuildTarget.mac }),
              let stamp = try? url.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate,
              let data = try? Data(contentsOf: url),
              let report = try? JSONDecoder().decode(Report.self, from: data) else { return }
        let configs = LocalMacBuild.configurations(file: configFile)
        queue.reconcileMacFailures { entry in
            guard let failed = entry.failedAt, stamp > failed,
                  report.jobs.last(where: { $0.title == entry.titleID })?.state == "installed",
                  let game = games.first(where: { $0.id == entry.gameID && $0.titleID == entry.titleID }),
                  entry.sameMacBuild(as: QueueEntry(game: game, engineID: engineID, target: BuildTarget.mac)),
                  let config = configs[entry.titleID], config.outputDirectory == entry.outputDirectory,
                  !game.appPath.isEmpty else { return false }
            let app = URL(fileURLWithPath: game.appPath).standardizedFileURL
            let plist = app.appendingPathComponent("Contents/Info.plist")
            guard app.deletingLastPathComponent().path == config.outputDirectory,
                  let built = try? plist.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate,
                  built > failed, let bundle = try? MacGameBundle.read(app), bundle.titleID == entry.titleID,
                  let bytes = try? Data(contentsOf: plist),
                  let info = try? PropertyListSerialization.propertyList(from: bytes, format: nil) as? [String: Any],
                  info["CFBundleIdentifier"] as? String == config.bundleID,
                  info["DMPackageVersion"] as? String == "v\(config.version)" else { return false }
            if let engine = config.engine {
                guard let commit = bundle.toolsCommit, engine.commit.hasPrefix(commit) else { return false }
                if let revision = engine.hostRevision, revision != bundle.hostRevision { return false }
            }
            return true
        }
    }

    private func cancelRequest(for job: Job, reportURL: URL) -> URL? {
        guard job.state == "running", let token = job.cancelToken else { return nil }
        return reportURL.deletingLastPathComponent()
            .appendingPathComponent("cancel-\(token.uuidString.lowercased())")
    }

    private func phase(_ job: Job) -> String? {
        guard job.state == "running", let path = job.log,
              let file = try? FileHandle(forReadingFrom: URL(fileURLWithPath: path)) else { return job.detail }
        defer { try? file.close() }
        guard let end = try? file.seekToEnd() else { return job.detail }
        try? file.seek(toOffset: end > 32768 ? end - 32768 : 0)
        guard let data = try? file.readToEnd(), let text = String(data: data, encoding: .utf8),
              let regex = try? NSRegularExpression(pattern: #"\[\d+/\d+\] ([^\n]+)"#),
              let match = regex.matches(in: text, range: NSRange(text.startIndex..., in: text)).last,
              let range = Range(match.range(at: 1), in: text) else { return job.detail }
        let stage = text[range]
        if stage.hasPrefix("Mac shaders") { return "shaders" }
        if stage.hasPrefix("Pipeline archive") { return "pipelines" }
        if stage.hasPrefix("Mac app") { return "packing" }
        return "building"
    }

    var body: some View {
        TimelineView(.periodic(from: .now, by: 2)) { _ in
            if let reportURL = Self.reportURL,
               let data = try? Data(contentsOf: reportURL),
               let report = try? JSONDecoder().decode(Report.self, from: data), !report.jobs.isEmpty {
                DisclosureGroup {
                  VStack(alignment: .leading, spacing: 12) {
                    Text(loc.t("tonton.updatesNote")).font(.footnote).foregroundStyle(.secondary)
                    ForEach(report.jobs) { job in
                        HStack(alignment: .top) {
                            Image(systemName: job.state == "installed" ? "checkmark.circle.fill" : job.state == "running" ? "hammer.fill" : "circle")
                                .foregroundStyle(job.state == "installed" ? Color.green : Color.secondary)
                            VStack(alignment: .leading, spacing: 3) {
                                Text(job.name)
                                Text(loc.t("tonton.state." + job.state)).font(.caption).foregroundStyle(.secondary)
                                if let detail = phase(job), !detail.isEmpty {
                                    Text(loc.t("tonton.phase." + detail)).font(.caption).foregroundStyle(.secondary)
                                }
                            }
                            Spacer()
                            if let request = cancelRequest(for: job, reportURL: reportURL) {
                                let pending = FileManager.default.fileExists(atPath: request.path)
                                Button(loc.t(pending ? "tonton.cancellingBuild" : "tonton.cancelBuild")) {
                                    do { try Data().write(to: request, options: .atomic) }
                                    catch { cancelError = true }
                                }.disabled(pending)
                            }
                            if let log = job.log, FileManager.default.fileExists(atPath: log) {
                                Button(loc.t("tonton.viewLog")) { NSWorkspace.shared.open(URL(fileURLWithPath: log)) }
                            }
                        }
                    }
                  }
                } label: {
                    Label(loc.t("tonton.updates"), systemImage: "arrow.triangle.2.circlepath").font(.headline)
                }.padding(20).background(.regularMaterial, in: RoundedRectangle(cornerRadius: 18))
            }
        }
        .alert(loc.t("tonton.cancelBuildFailed"), isPresented: $cancelError) {
            Button(loc.t("library.ok"), role: .cancel) {}
        }
    }
}
