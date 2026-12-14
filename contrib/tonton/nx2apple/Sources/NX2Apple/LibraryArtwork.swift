import AppKit
import NXCore

/// Which file a game's hero or thumbnail shows, the same for the library, the panel's live preview and console mode.
extension GameLibrary {
    /// The artwork files there are for a slot, best first. The hero: the player's own choice, then bundled artwork and the game's eShop key art
    /// (ArtworkStore, or its first screenshot when it has no banner, as the panel's default), then an existing repository gameplay
    /// screenshot, then the app icon. A thumbnail can have its own bundled banner.
    static func artworkURLs(for game: LibraryGame, slot: ArtworkSlot = .hero, repo: String, banners: URL = ArtworkStore.shared.directory) -> [URL] {
        var urls: [URL] = []
        if slot == .thumbnail, let url = file(for: game.artwork.thumbnail, of: game, banners: banners) { urls.append(url) }
        if let url = file(for: game.artwork.hero, of: game, banners: banners) { urls.append(url) }
        if !game.artworkPath.isEmpty, FileManager.default.fileExists(atPath: game.artworkPath) { urls.append(URL(fileURLWithPath: game.artworkPath)) }   // not copied yet
        // Native TonTon games can ship both slots. The hero leaves the title area clear.
        if let url = bundledArtwork(slot, of: game) { urls.append(url) }
        if let url = bundledArtwork(slot == .thumbnail ? .hero : .thumbnail, of: game) { urls.append(url) }
        if let url = ArtworkStore.cachedBanner(game.titleID, in: banners) { urls.append(url) }
        else if let url = ArtworkStore.cachedCandidate(.screenshot(0), titleID: game.titleID, in: banners) { urls.append(url) }   // no banner: the first screenshot, the panel's default
        func normalized(_ s: String) -> String {
            s.folding(options: [.diacriticInsensitive, .caseInsensitive], locale: Locale(identifier: "en_US_POSIX"))
                .filter { $0.isLetter || $0.isNumber }
        }
        let name = normalized(game.name)
        let images = URL(fileURLWithPath: EngineLayout.root(repo)).appendingPathComponent("docs/images")
        let files = (try? FileManager.default.contentsOfDirectory(at: images, includingPropertiesForKeys: nil)) ?? []
        let matches = files.filter {
            ["jpg", "jpeg", "png", "webp"].contains($0.pathExtension.lowercased()) && name.hasSuffix(normalized($0.deletingPathExtension().lastPathComponent))
        }.sorted { $0.lastPathComponent.count > $1.lastPathComponent.count }
        if let url = matches.first { urls.append(url) }
        let icon = game.appPath + "/Contents/Resources/AppIcon.icns"
        // Extraction icons are small; they are a fallback, never presented as high-resolution artwork.
        if !game.appPath.isEmpty, FileManager.default.fileExists(atPath: icon) { urls.append(URL(fileURLWithPath: icon)) }
        return urls
    }

    private static func bundledArtwork(_ slot: ArtworkSlot, of game: LibraryGame) -> URL? {
        guard !game.appPath.isEmpty else { return nil }
        let file = slot == .hero ? "TonTonHero.jpg" : "TonTonBanner.jpg"
        let url = URL(fileURLWithPath: game.appPath).appendingPathComponent("Contents/Resources/" + file)
        return FileManager.default.fileExists(atPath: url.path) ? url : nil
    }

    /// The file a choice shows, if it has one. A screenshot has none until it is downloaded (ArtworkStore.candidate).
    private static func file(for choice: ArtworkChoice?, of game: LibraryGame, banners: URL) -> URL? {
        let url: URL?
        switch choice?.source {
        case .banner: url = ArtworkStore.cachedBanner(game.titleID, in: banners) ?? bundledArtwork(.thumbnail, of: game)
        case .imported(let name) where name == URL(fileURLWithPath: name).lastPathComponent && name != "..":   // a name in the game's folder, never a path
            url = ArtworkStore.customDirectory(for: game.id, in: banners).appendingPathComponent(name)
        case .screenshot?: url = choice.flatMap { ArtworkStore.cachedCandidate($0.source, titleID: game.titleID, in: banners) }
        case .imported, nil: url = nil
        }
        return url.flatMap { FileManager.default.fileExists(atPath: $0.path) ? $0 : nil }
    }

    /// The hero's image for a game: the one decoded for the hero when it is this game's, else a hero-sized decode. Never a card's.
    static func heroImage(for id: UUID, decoded: (id: UUID, image: NSImage)?, decode: () -> NSImage?) -> NSImage? {
        if let decoded, decoded.id == id { return decoded.image }
        return decode()
    }

    /// The artwork, decoded no larger than `maxPixel` on its longer side. The hero needs the large default, a card or a
    /// console cover `ArtworkImages.cardPixels`.
    static func artwork(for game: LibraryGame, slot: ArtworkSlot = .hero, repo: String, banners: URL = ArtworkStore.shared.directory,
                        maxPixel: Int = ArtworkImages.heroPixels) -> NSImage? {
        // A file that is there but does not decode (a damaged download) gives way to the next one
        artworkURLs(for: game, slot: slot, repo: repo, banners: banners).lazy.compactMap { ArtworkImages.shared.image(at: $0, maxPixel: maxPixel) }.first
    }
}

/// Deliver the very same files the Mac shelf resolved, without sending a
/// framework or touching any game or save directory on the device.
enum LibraryArtworkDelivery {
    private static let work = DispatchQueue(label: "tonton.library-artwork-delivery", qos: .utility)

    static func enqueue(game: LibraryGame, repo: String, banners: URL, xcrun: String) {
        let id = game.titleID.lowercased()
        guard id.range(of: "^[0-9a-f]{16}$", options: .regularExpression) != nil, !game.installedDevice.isEmpty,
              let bundle = Bundle(path: game.iosAppPath)?.bundleIdentifier,
              ["com.tonytan.nxgamelibrary", "com.tonytan.nxgamelibrary.paid"].contains(bundle) else { return }
        let slots: [ArtworkSlot] = [.hero, .thumbnail]
        let urls = slots.map { GameLibrary.artworkURLs(for: game, slot: $0, repo: repo, banners: banners) }
        work.async {
            let fm = FileManager.default
            let temporary = fm.temporaryDirectory.appendingPathComponent("tonton-artwork-" + UUID().uuidString)
            guard (try? fm.createDirectory(at: temporary, withIntermediateDirectories: true)) != nil else { return }
            defer { try? fm.removeItem(at: temporary) }
            let ctl = DeviceControl.xcrun(xcrun, copyTimeout: 30)
            for (slot, files) in zip(slots, urls) {
                let limit = slot == .hero ? ArtworkImages.heroPixels : ArtworkImages.cardPixels
                guard let image = files.lazy.compactMap({ ArtworkImages.shared.image(at: $0, maxPixel: limit) }).first,
                      let tiff = image.tiffRepresentation, let bitmap = NSBitmapImageRep(data: tiff),
                      let jpg = bitmap.representation(using: .jpeg, properties: [.compressionFactor: 0.9]) else { continue }
                let name = slot.rawValue + ".jpg"
                let file = temporary.appendingPathComponent(name)
                guard (try? jpg.write(to: file, options: .atomic)) != nil else { continue }
                let result = ctl.run(["device", "copy", "to", "--device", game.installedDevice, "--source", file.path,
                                      "--destination", "Documents/LibraryArtwork/\(id)/\(name)",
                                      "--domain-type", "appDataContainer", "--domain-identifier", bundle])
                if !result.ok { fputs("artwork: \(id) \(slot.rawValue) could not be copied to its paired device\n", stderr); break }
            }
        }
    }
}
