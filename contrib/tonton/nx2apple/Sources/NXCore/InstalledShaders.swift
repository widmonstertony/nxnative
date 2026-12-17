import Foundation

/// The installed Mac host opens its own libraries. The engine selected for a future build
/// is not a runtime dependency. Only inspect local metadata, never the player's data.
package enum InstalledShaders {
    /// nil preserves the checkout comparison for legacy packages and external libraries.
    package static func matches(_ bundle: MacGameBundle, appPath: String) -> Bool? {
        let contents = URL(fileURLWithPath: appPath).appendingPathComponent("Contents")
        let dm = contents.appendingPathComponent("Resources/dm")
        let fm = FileManager.default
        guard bundle.hostRevision != nil, fm.fileExists(atPath: dm.appendingPathComponent("launcher.json").path),
              let info = NSDictionary(contentsOf: contents.appendingPathComponent("Info.plist")),
              info["DMExternalShaders"] == nil else { return nil }
        let msl = contents.appendingPathComponent("PlugIns/ShaderLibraries.bundle/Contents/Resources/msl")
        var hasPortableLibrary = false
        for api in ["gl", "vk"] where fm.fileExists(atPath: msl.appendingPathComponent(api).path) {
            let base = msl.appendingPathComponent("\(api)/\(api)_shaders")
            guard prefix(base.appendingPathExtension("metallib"), 4) == Data("MTLB".utf8),
                  let table = prefix(base.appendingPathExtension("tsv"), 1), !table.isEmpty else { return false }
            hasPortableLibrary = true
        }
        guard let chain = bundle.shaderChain else { return hasPortableLibrary }
        guard chain.range(of: #"\A[0-9a-f]{12}\z"#, options: .regularExpression) != nil,
              let host = try? Data(contentsOf: contents.appendingPathComponent("MacOS/dmhost"), options: .mappedIfSafe),
              host.range(of: Data(chain.utf8)) != nil,
              let stamp = stamp(in: msl.appendingPathComponent("b-\(chain).img")),
              stamp["game"] == bundle.titleID, let inputs = stamp["inputs"],
              inputs.range(of: #"\A[0-9a-f]{12}\z"#, options: .regularExpression) != nil else { return false }
        let expected = "# chain b-\(chain) inputs \(inputs)"
        for file in ["c1_full.tsv", "cb_extent.tsv"] {
            guard let bytes = prefix(dm.appendingPathComponent(file), 256),
                  let line = String(decoding: bytes, as: UTF8.self).split(whereSeparator: \.isNewline).first,
                  line == expected || line.hasPrefix(expected + " ") else { return false }
        }
        let pso = contents.appendingPathComponent("PlugIns/PipelineArchive.bundle/Contents/Resources/pso/prebuilt.tsv")
        if fm.fileExists(atPath: pso.path) {
            guard let data = prefix(pso, 4096),
                  String(decoding: data, as: UTF8.self).split(whereSeparator: \.isNewline).contains("chain\t\(chain)") else { return false }
        }
        return true
    }

    private static func prefix(_ url: URL, _ count: Int) -> Data? {
        guard let handle = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? handle.close() }
        return try? handle.read(upToCount: count)
    }

    /// DMROMFS1 (dm/tools/romfs.py). Binary-search the sorted root for inputs.tsv.
    /// A library can be tens of GB, so never load the payload or the entire index.
    private static func stamp(in url: URL) -> [String: String]? {
        guard let file = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? file.close() }
        guard let size = try? file.seekToEnd() else { return nil }
        func read(_ offset: UInt64, _ length: Int) -> Data? {
            guard offset <= size, UInt64(length) <= size - offset,
                  (try? file.seek(toOffset: offset)) != nil,
                  let data = try? file.read(upToCount: length), data.count == length else { return nil }
            return data
        }
        func number<T: FixedWidthInteger>(_ d: Data, _ offset: Int, _ type: T.Type = UInt64.self) -> UInt64 {
            d.withUnsafeBytes { UInt64(T(littleEndian: $0.loadUnaligned(fromByteOffset: offset, as: type))) }
        }
        guard let head = read(0, 32), head.prefix(8).elementsEqual("DMROMFS1".utf8) else { return nil }
        let index = number(head, 8), length = number(head, 16), count = number(head, 24)
        guard index >= 32, index <= size, length == size - index, count >= 3, count <= length / 24,
              let root = read(index, 24), root[22] == 0, number(root, 0) == 1,
              number(root, 8) == count - 1 else { return nil }
        let names = index + count * 24
        let key = Data("inputs.tsv".utf8)
        var low: UInt64 = 1, high = count
        while low < high {
            let mid = low + (high - low) / 2
            guard let row = read(index + mid * 24, 24), row[22] == 1 else { return nil }
            let start = number(row, 16, UInt32.self), n = number(row, 20, UInt16.self)
            guard start <= size - names, n > 0, n <= 768, let name = read(names + start, Int(n)) else { return nil }
            if name.lexicographicallyPrecedes(key) { low = mid + 1; continue }
            if name != key { high = mid; continue }
            let offset = number(row, 0), bytes = number(row, 8)
            guard row[23] == 0, offset >= 32, offset < index, bytes <= index - offset,
                  bytes <= 4096, let data = read(offset, Int(bytes)) else { return nil }
            var result = [String: String]()
            for line in String(decoding: data, as: UTF8.self).split(whereSeparator: \.isNewline) {
                let fields = line.split(separator: "\t", maxSplits: 1)
                if fields.count == 2 { result[String(fields[0])] = String(fields[1]) }
            }
            return result
        }
        return nil
    }
}
