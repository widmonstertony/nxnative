// swift Covers.swift <RA2Launcher.exe> <redalert2|yurisrevenge> <staging Resources directory>
// The original launcher stays on the owner's machine. Never run it.
import AppKit
import CryptoKit

enum Edition: String {
    case redalert2, yurisrevenge

    var title: String { self == .redalert2 ? "\u{7EA2}\u{8272}\u{8B66}\u{6212} 2" : "\u{5C24}\u{91CC}\u{7684}\u{590D}\u{4EC7}" }
    var subtitle: String { self == .redalert2 ? "RED ALERT 2" : "YURI\u{2019}S REVENGE" }
    var poster: String {
        self == .redalert2
            ? "a2e9ef8ae6f63f4e596f5623c6b5a90f9916163cfccfcd46d38d01df3774be85"
            : "b039fc62bde89922a293b0d9cca27050edcb5967ef4f44e034a1d15d52c2343f"
    }
}

let background = "3ce7f648ffad82962f08156b018526a8a89ab9dfdc027e404fa9dbadbe71eee2"

func fail(_ message: String) -> Never {
    fputs("TonTon covers: \(message)\n", stderr)
    exit(1)
}

// Some releases contain several copies of the same art, including hover
// variants. Identify the two still images by content, independent of offsets.
func images(in file: URL, edition: Edition) throws -> (NSImage, NSImage) {
    let data = try Data(contentsOf: file, options: .mappedIfSafe)
    let signature = Data([137, 80, 78, 71, 13, 10, 26, 10])
    let end = Data([73, 69, 78, 68, 174, 66, 96, 130])
    var found = [String: NSImage]()
    var offset = 0
    while let start = data.range(of: signature, in: offset..<data.endIndex),
          let finish = data.range(of: end, in: start.upperBound..<data.endIndex) {
        offset = finish.upperBound
        let png = data[start.lowerBound..<offset]
        let digest = SHA256.hash(data: png).map { String(format: "%02x", $0) }.joined()
        if digest == background || digest == edition.poster {
            found[digest] = NSImage(data: png)
        }
        if let back = found[background], let poster = found[edition.poster] { return (back, poster) }
    }
    fail("This launcher does not contain the expected artwork for \(edition.rawValue).")
}

func render(_ edition: Edition, _ back: NSImage, _ poster: NSImage, hero: Bool) -> Data {
    guard let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 1280, pixelsHigh: 720,
                                        bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                                        colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0),
          let context = NSGraphicsContext(bitmapImageRep: bitmap) else { fail("Cannot create drawing context.") }
    NSGraphicsContext.saveGraphicsState()
    defer { NSGraphicsContext.restoreGraphicsState() }
    NSGraphicsContext.current = context
    context.imageInterpolation = .high
    let rect = NSRect(x: 0, y: 0, width: 1280, height: 720)
    NSColor.black.setFill()
    rect.fill()
    back.draw(in: NSRect(x: 0, y: -200, width: 1280, height: 960))
    NSGradient(starting: NSColor(white: 0, alpha: hero ? 0.3 : 0.73),
               ending: NSColor(white: 0, alpha: 0.03))?.draw(in: rect, angle: 0)
    if hero {
        // TonTon draws its own localized title and controls over this slot.
        poster.draw(in: NSRect(x: 760, y: 56, width: 408, height: 612))
    } else {
        let accent = NSColor(red: 0.99, green: 0.79, blue: 0.47, alpha: 1)
        func label(_ text: String, _ y: CGFloat, _ face: String, _ size: CGFloat, _ spacing: CGFloat, _ color: NSColor) {
            let font = NSFont(name: face, size: size) ?? NSFont.boldSystemFont(ofSize: size)
            let line = NSAttributedString(string: text, attributes: [.font: font, .foregroundColor: color, .kern: spacing])
            line.draw(at: NSPoint(x: 390 - line.size().width / 2, y: y - line.size().height / 2))
        }
        label("COMMAND & CONQUER", 511, "AvenirNext-Bold", 32, 4, accent)
        accent.setFill()
        NSRect(x: 151, y: 468, width: 478, height: 2).fill()
        label(edition.title, 366, "PingFangSC-Semibold", 112, 1, .white)
        label(edition.subtitle, 232, "AvenirNextCondensed-HeavyItalic", 60, 3, accent)
        poster.draw(in: NSRect(x: 770, y: 0, width: 480, height: 720))
    }
    guard let data = bitmap.representation(using: .jpeg, properties: [.compressionFactor: 0.96]) else {
        fail("Cannot encode JPEG.")
    }
    return data
}

let args = CommandLine.arguments
guard args.count == 4, let edition = Edition(rawValue: args[2]) else {
    fail("Usage: swift Covers.swift <RA2Launcher.exe> <redalert2|yurisrevenge> <staging Resources directory>")
}
do {
    let (back, poster) = try images(in: URL(fileURLWithPath: args[1]), edition: edition)
    let output = URL(fileURLWithPath: args[3], isDirectory: true)
    try FileManager.default.createDirectory(at: output, withIntermediateDirectories: true)
    for hero in [false, true] {
        let url = output.appendingPathComponent(hero ? "TonTonHero.jpg" : "TonTonBanner.jpg")
        try render(edition, back, poster, hero: hero).write(to: url, options: .atomic)
    }
} catch {
    fail(error.localizedDescription)
}
