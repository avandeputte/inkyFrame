import Foundation

/// A picture that any app can open, made from what a frame stores: the six inks as a PNG. Backups keep one beside
/// each photo file.
enum Picture {
    /// The colour each ink is drawn in: between how the inks really look and the pure colours, like the app's
    /// own small pictures of a look.
    static let colours: [(UInt8, UInt8, UInt8)] = (0..<6).map { index in
        let (pr, pg, pb) = Panel.pure[index]
        let (sr, sg, sb) = Panel.seen[index]
        let bright = 0.6
        return (UInt8((pr * bright + sr * (1 - bright)).rounded()), UInt8((pg * bright + sg * (1 - bright)).rounded()),
                UInt8((pb * bright + sb * (1 - bright)).rounded()))
    }

    /// The PNG of a panel frame (the 960,000 bytes inside a photo file), upright for a frame that hangs `hang`.
    /// Four bits a pixel with a palette, so it is hardly larger than the photo file itself.
    static func png(frame: [UInt8], hang: Hang) -> Data? {
        guard frame.count == Panel.frameBytes else { return nil }
        let width = hang.width, height = hang.height
        let line = width / 2 + 1  // a filter byte, then two pixels a byte
        let half = Panel.frameBytes / 2
        let run = Panel.height / 4  // bytes of one row in one half of the frame: 600 pixels
        var rows = [UInt8](repeating: 0, count: line * height)
        switch hang {
        case .portrait:
            // the frame is this picture already: 1600 rows, the left 600 pixels of each in the first half
            for row in 0..<height {
                let at = row * line + 1
                for index in 0..<run {
                    rows[at + index] = frame[row * run + index]
                    rows[at + run + index] = frame[half + row * run + index]
                }
            }
        case .landscape:
            // the frame is the picture turned a quarter clockwise: pixel (x, y) is in its row x, column 1199 - y
            func ink(_ row: Int, _ column: Int) -> UInt8 {
                let side = column / 600, inside = column % 600
                let byte = frame[side * half + row * run + inside / 2]
                return inside % 2 == 0 ? byte >> 4 : byte & 0x0F
            }
            for y in 0..<height {
                let at = y * line + 1
                var x = 0
                while x < width {
                    rows[at + x / 2] = ink(x, Panel.height - 1 - y) << 4 | ink(x + 1, Panel.height - 1 - y)
                    x += 2
                }
            }
        }
        guard let deflated = PhotoFile.deflate(rows) else { return nil }
        // the palette is indexed by ink code, which is what the frame's nibbles are
        var palette = [UInt8](repeating: 0, count: 7 * 3)
        for (index, code) in Panel.codes.enumerated() {
            palette[Int(code) * 3] = colours[index].0
            palette[Int(code) * 3 + 1] = colours[index].1
            palette[Int(code) * 3 + 2] = colours[index].2
        }
        var out = Data([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A])
        out.append(chunk("IHDR", bigEndian(UInt32(width)) + bigEndian(UInt32(height)) + Data([4, 3, 0, 0, 0])))
        out.append(chunk("PLTE", Data(palette)))
        // a zlib stream: its two header bytes, the raw DEFLATE, the Adler-32 of what was deflated
        out.append(chunk("IDAT", Data([0x78, 0x9C]) + deflated + bigEndian(adler32(rows))))
        out.append(chunk("IEND", Data()))
        return out
    }

    private static func chunk(_ type: String, _ body: Data) -> Data {
        let typed = Data(type.utf8) + body
        return bigEndian(UInt32(body.count)) + typed + bigEndian(crc32(typed))
    }

    private static func bigEndian(_ value: UInt32) -> Data {
        withUnsafeBytes(of: value.bigEndian) { Data($0) }
    }

    private static let crcTable: [UInt32] = (0..<256).map { number in
        var value = UInt32(number)
        for _ in 0..<8 {
            value = value & 1 != 0 ? 0xEDB8_8320 ^ (value >> 1) : value >> 1
        }
        return value
    }

    static func crc32(_ data: Data) -> UInt32 {
        var value: UInt32 = 0xFFFF_FFFF
        for byte in data {
            value = crcTable[Int((value ^ UInt32(byte)) & 0xFF)] ^ (value >> 8)
        }
        return value ^ 0xFFFF_FFFF
    }

    static func adler32(_ bytes: [UInt8]) -> UInt32 {
        var low: UInt32 = 1, high: UInt32 = 0
        for byte in bytes {
            low = (low + UInt32(byte)) % 65521
            high = (high + low) % 65521
        }
        return high << 16 | low
    }
}
