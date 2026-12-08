import Compression
import CryptoKit
import Foundation

/// The photo file a frame stores (.ifp, docs/PROTOCOL.md).
enum PhotoFile {
    static let thumbnailMax = 16384
    static let fileMax = 2 * 1024 * 1024

    /// The 960,000 bytes the panel takes, from ink indexes of a photo seen upright (`hang.width` by `hang.height`).
    static func frame(inks: [UInt8], hang: Hang) -> [UInt8] {
        let width = Panel.width, height = Panel.height
        precondition(inks.count == width * height)
        let seenWidth = hang.width
        // the ink at column x, row y of the picture as the panel is addressed lying landscape
        func ink(_ x: Int, _ y: Int) -> UInt8 {
            switch hang {
            case .landscape: return inks[y * seenWidth + x]
            // the panel's own top edge is on the right of a frame that hangs upright
            case .portrait: return inks[x * seenWidth + (seenWidth - 1 - y)]
            }
        }
        var out = [UInt8](repeating: 0, count: Panel.frameBytes)
        var position = 0
        // turned a quarter clockwise: 1600 rows of 1200; first the left 600 of every row, then the right 600
        for half in 0..<2 {
            for row in 0..<width {
                var column = half * (height / 2)
                let end = column + height / 2
                while column < end {
                    let high = Panel.codes[Int(ink(row, height - 1 - column))]
                    let low = Panel.codes[Int(ink(row, height - 2 - column))]
                    out[position] = (high << 4) | low
                    position += 1
                    column += 2
                }
            }
        }
        return out
    }

    /// The whole file: header, thumbnail (a small JPEG), deflated frame.
    static func build(frame: [UInt8], thumbnail: Data) -> Data? {
        guard frame.count == Panel.frameBytes, thumbnail.count <= thumbnailMax, let deflated = deflate(frame) else {
            return nil
        }
        var file = Data("IFP1".utf8)
        file.append(littleEndian(UInt16(Panel.width)))
        file.append(littleEndian(UInt16(Panel.height)))
        file.append(littleEndian(UInt32(thumbnail.count)))
        file.append(littleEndian(UInt32(deflated.count)))
        file.append(thumbnail)
        file.append(deflated)
        return file.count <= fileMax ? file : nil
    }

    /// The thumbnail inside a photo file, or nil when the file is not one.
    static func thumbnail(of file: Data) -> Data? {
        let bytes = Data(file)  // indexes from zero
        guard bytes.count >= 16, bytes.prefix(4) == Data("IFP1".utf8) else { return nil }
        func number(_ at: Int) -> Int {
            Int(bytes[at]) | Int(bytes[at + 1]) << 8 | Int(bytes[at + 2]) << 16 | Int(bytes[at + 3]) << 24
        }
        let thumbnail = number(8), frame = number(12)
        guard thumbnail <= thumbnailMax, 16 + thumbnail + frame == bytes.count else { return nil }
        return bytes.subdata(in: 16..<(16 + thumbnail))
    }

    /// The 960,000 bytes for the panel inside a photo file, or nil when the file is not one.
    static func panel(of file: Data) -> [UInt8]? {
        guard let thumbnail = thumbnail(of: file) else { return nil }
        let deflated = [UInt8](Data(file).dropFirst(16 + thumbnail.count))
        var out = [UInt8](repeating: 0, count: Panel.frameBytes + 16)
        let count = compression_decode_buffer(&out, out.count, deflated, deflated.count, nil, COMPRESSION_ZLIB)
        return count == Panel.frameBytes ? Array(out.prefix(count)) : nil
    }

    /// A photo's id: the first 8 bytes of the SHA-256 of its file, in hex.
    static func id(of file: Data) -> String {
        String(sha256(file).prefix(16))
    }

    static func sha256(_ data: Data) -> String {
        SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
    }

    /// Raw DEFLATE, which is what Apple calls COMPRESSION_ZLIB.
    static func deflate(_ bytes: [UInt8]) -> Data? {
        let capacity = bytes.count + 65536
        let buffer = UnsafeMutablePointer<UInt8>.allocate(capacity: capacity)
        defer { buffer.deallocate() }
        let written = compression_encode_buffer(buffer, capacity, bytes, bytes.count, nil, COMPRESSION_ZLIB)
        return written > 0 ? Data(bytes: buffer, count: written) : nil
    }

    static func littleEndian<T: FixedWidthInteger>(_ value: T) -> Data {
        withUnsafeBytes(of: value.littleEndian) { Data($0) }
    }
}
