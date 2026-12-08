import Compression
import CoreGraphics
import CryptoKit
import ImageIO
import XCTest
@testable import inkyFrame

/// The app's arithmetic against values computed by the frame's Python code (Vectors.swift).
final class CoreTests: XCTestCase {
    private func pattern(_ width: Int, _ height: Int) -> [UInt8] {
        var out = [UInt8](repeating: 0, count: width * height)
        for y in 0..<height {
            for x in 0..<width {
                out[y * width + x] = UInt8((x * 7 + y * 13 + (x * y) % 5) % 6)
            }
        }
        return out
    }

    func testFrameBytesForEveryHang() {
        for hang in Hang.allCases {
            let frame = PhotoFile.frame(inks: pattern(hang.width, hang.height), hang: hang)
            XCTAssertEqual(frame.count, Panel.frameBytes)
            XCTAssertEqual(PhotoFile.sha256(Data(frame)), Vectors.frameSHA[hang.rawValue], hang.rawValue)
        }
    }

    func testDither() {
        var rgba = [UInt8](repeating: 255, count: 16 * 12 * 4)
        for y in 0..<12 {
            for x in 0..<16 {
                rgba[(y * 16 + x) * 4] = UInt8((x * 16) % 256)
                rgba[(y * 16 + x) * 4 + 1] = UInt8((y * 21) % 256)
                rgba[(y * 16 + x) * 4 + 2] = UInt8((x * y * 3) % 256)
            }
        }
        XCTAssertEqual(Dither.inks(rgba: rgba, width: 16, height: 12, colour: 0.5), Vectors.ditherHalf)
        XCTAssertEqual(Dither.inks(rgba: rgba, width: 16, height: 12, colour: 1.0), Vectors.ditherPure)
    }

    func testEffects() {
        let width = 120, height = 90
        var rgba = [UInt8](repeating: 255, count: width * height * 4)
        for y in 0..<height {
            for x in 0..<width {
                rgba[(y * width + x) * 4] = UInt8((x * 16) % 256)
                rgba[(y * width + x) * 4 + 1] = UInt8((y * 21) % 256)
                rgba[(y * width + x) * 4 + 2] = UInt8((x * y * 3) % 256)
            }
        }
        for effect in Effect.allCases where effect != .none {
            let inks = Effects.inks(rgba: rgba, width: width, height: height, effect: effect, colour: 0.5)
            XCTAssertEqual(PhotoFile.sha256(Data(inks)), Vectors.effectSHA[effect.rawValue], effect.rawValue)
        }
        // a plain photo is the dither alone
        XCTAssertEqual(Effects.inks(rgba: rgba, width: width, height: height, effect: .none, colour: 0.5),
                       Dither.inks(rgba: rgba, width: width, height: height, colour: 0.5))
    }

    func testPhotoFile() throws {
        let frame = PhotoFile.frame(inks: pattern(1600, 1200), hang: .landscape)
        let thumbnail = Data([0xFF, 0xD8, 1, 2, 3])
        let file = try XCTUnwrap(PhotoFile.build(frame: frame, thumbnail: thumbnail))
        XCTAssertEqual(file.prefix(4), Data("IFP1".utf8))
        XCTAssertEqual([UInt8](file[4..<8]), [0x40, 0x06, 0xB0, 0x04])  // 1600, 1200
        XCTAssertEqual([UInt8](file[8..<12]), [5, 0, 0, 0])
        let length = Int(file[12]) | Int(file[13]) << 8 | Int(file[14]) << 16 | Int(file[15]) << 24
        XCTAssertEqual(file.count, 16 + 5 + length)
        XCTAssertEqual(file.subdata(in: 16..<21), thumbnail)
        // raw DEFLATE that inflates back to the frame
        let deflated = [UInt8](file.suffix(length))
        var inflated = [UInt8](repeating: 0, count: Panel.frameBytes + 16)
        let count = compression_decode_buffer(&inflated, inflated.count, deflated, deflated.count, nil, COMPRESSION_ZLIB)
        XCTAssertEqual(count, Panel.frameBytes)
        XCTAssertEqual(Array(inflated.prefix(count)), frame)
        XCTAssertEqual(PhotoFile.id(of: file).count, 16)
        XCTAssertEqual(PhotoFile.thumbnail(of: file), thumbnail)
        XCTAssertNil(PhotoFile.thumbnail(of: file.dropLast(1)))
        XCTAssertNil(PhotoFile.thumbnail(of: Data("junk".utf8)))
        XCTAssertNil(PhotoFile.build(frame: frame, thumbnail: Data(count: PhotoFile.thumbnailMax + 1)))
    }

    func testPictureOfAPhotoFile() throws {
        for hang in Hang.allCases {
            let inks = pattern(hang.width, hang.height)
            let frame = PhotoFile.frame(inks: inks, hang: hang)
            let file = try XCTUnwrap(PhotoFile.build(frame: frame, thumbnail: Data([0xFF, 0xD8])))
            XCTAssertEqual(PhotoFile.panel(of: file), frame)
            // upright again, ink for ink
            let codes = try XCTUnwrap(Picture.codes(frame: frame, hang: hang))
            XCTAssertEqual(codes, inks.map { Panel.codes[Int($0)] }, hang.rawValue)
        }
        XCTAssertNil(PhotoFile.panel(of: Data("junk".utf8)))
        XCTAssertNil(Picture.codes(frame: [1, 2, 3], hang: .landscape))
    }

    func testPictureHasNoDots() throws {
        let width = 40, height = 30
        // one ink all over stays exactly that ink's colour, up to the edges
        for (index, code) in Panel.codes.enumerated() {
            let flat = Picture.smooth(codes: [UInt8](repeating: code, count: width * height), width: width, height: height)
            let colour = Picture.colours[index]
            for pixel in 0..<(width * height) {
                XCTAssertEqual(Array(flat[(pixel * 4)..<(pixel * 4 + 4)]), [colour.0, colour.1, colour.2, 255])
            }
        }
        // black and white dots in turn, the finest pattern a dither makes, become one even grey (away from the
        // edges, where a dot has no neighbours on one side)
        var dots = [UInt8](repeating: 0, count: width * height)
        for y in 0..<height {
            for x in 0..<width where (x + y) % 2 == 0 {
                dots[y * width + x] = 1
            }
        }
        let grey = Picture.smooth(codes: dots, width: width, height: height)
        let white = Picture.colours[1]
        for y in 3..<(height - 3) {
            for x in 3..<(width - 3) {
                let at = (y * width + x) * 4
                XCTAssertEqual(Int(grey[at]), (Int(white.0) + 1) / 2, "red at \(x), \(y)")
                XCTAssertEqual(Int(grey[at + 1]), (Int(white.1) + 1) / 2, "green at \(x), \(y)")
                XCTAssertEqual(Int(grey[at + 2]), (Int(white.2) + 1) / 2, "blue at \(x), \(y)")
            }
        }
        // a whole frame as a JPEG that the system's own reader opens, upright and in the ink's colour
        let hang = Hang.portrait
        let frame = PhotoFile.frame(inks: [UInt8](repeating: 2, count: hang.width * hang.height), hang: hang)
        let jpeg = try XCTUnwrap(Picture.jpeg(frame: frame, hang: hang))
        XCTAssertEqual([UInt8](jpeg.prefix(2)), [0xFF, 0xD8])
        let source = try XCTUnwrap(CGImageSourceCreateWithData(jpeg as CFData, nil))
        let image = try XCTUnwrap(CGImageSourceCreateImageAtIndex(source, 0, nil))
        XCTAssertEqual(image.width, hang.width)
        XCTAssertEqual(image.height, hang.height)
        var rgba = [UInt8](repeating: 0, count: image.width * image.height * 4)
        rgba.withUnsafeMutableBytes { buffer in
            let context = CGContext(data: buffer.baseAddress, width: image.width, height: image.height, bitsPerComponent: 8,
                                    bytesPerRow: image.width * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
            context?.draw(image, in: CGRect(x: 0, y: 0, width: image.width, height: image.height))
        }
        let yellow = Picture.colours[2]
        let middle = (image.height / 2 * image.width + image.width / 2) * 4
        XCTAssertEqual(Int(rgba[middle]), Int(yellow.0), accuracy: 6)
        XCTAssertEqual(Int(rgba[middle + 1]), Int(yellow.1), accuracy: 6)
        XCTAssertEqual(Int(rgba[middle + 2]), Int(yellow.2), accuracy: 6)
    }

    func testFragments() {
        let body = Data((0..<1000).map { UInt8($0 % 251) })
        let fragments = Wire.fragments(of: body, encrypted: true, size: 182)
        XCTAssertEqual(fragments.count, 6)
        XCTAssertTrue(fragments.allSatisfy { $0.count <= 182 })
        XCTAssertEqual(fragments.first?.first, Wire.first | Wire.encrypted)
        XCTAssertEqual(fragments.last?.first, Wire.last | Wire.encrypted)
        var joiner = Wire.Joiner()
        var whole: (body: Data, encrypted: Bool)?
        for fragment in fragments {
            XCTAssertNil(whole)
            whole = joiner.add(fragment)
        }
        XCTAssertEqual(whole?.body, body)
        XCTAssertEqual(whole?.encrypted, true)
        let short = Wire.fragments(of: Data("{}".utf8), encrypted: false, size: 20)
        XCTAssertEqual(short, [Data([Wire.first | Wire.last]) + Data("{}".utf8)])
    }

    func testOpensWhatTheFrameSeals() throws {
        let key = SymmetricKey(data: Data(0..<32))
        let kid = Data([0x0A, 0x0B, 0x0C, 0x0D])
        let sealed = try XCTUnwrap(Data(base64Encoded: Vectors.sealedReply))
        let body = try Wire.open(sealed, key: key, kid: kid, request: false)
        let parts = try XCTUnwrap(Wire.split(body))
        XCTAssertEqual(parts.json["i"] as? Int, 3)
        XCTAssertEqual((parts.json["r"] as? [String: Any])?["photos"] as? Int, 2)
        XCTAssertEqual(parts.blob, Data([1, 2, 3]))
        XCTAssertThrowsError(try Wire.open(sealed, key: key, kid: kid, request: true))  // a reply is not a request
        XCTAssertThrowsError(try Wire.open(sealed, key: SymmetricKey(data: Data(1..<33)), kid: kid, request: false))
        // and its own sealing opens again
        let mine = try Wire.seal(Data("hello".utf8), key: key, kid: kid, request: true)
        XCTAssertEqual(try Wire.open(mine, key: key, kid: kid, request: true), Data("hello".utf8))
    }

    func testPairingKey() throws {
        let mine = try Curve25519.KeyAgreement.PrivateKey(rawRepresentation: Data(1..<33))
        let theirs = try XCTUnwrap(Data(base64Encoded: Vectors.framePublic))
        let key = try Wire.pairingKey(mine: mine, theirs: theirs, frameID: "abc123def456")
        XCTAssertEqual(key.withUnsafeBytes { Data($0) }, Wire.hex(Vectors.pairedKey))
    }

    func testCrop() {
        let wide = Crop().rect(image: CGSize(width: 4000, height: 2000), frame: CGSize(width: 1600, height: 1200))
        XCTAssertEqual(wide, CGRect(x: -400, y: 0, width: 2400, height: 1200))
        let left = Crop(zoom: 1, x: -1, y: 0).rect(image: CGSize(width: 4000, height: 2000), frame: CGSize(width: 1600, height: 1200))
        XCTAssertEqual(left.minX, 0)
        let zoomed = Crop(zoom: 2, x: 1, y: 1).rect(image: CGSize(width: 1600, height: 1200), frame: CGSize(width: 1600, height: 1200))
        XCTAssertEqual(zoomed, CGRect(x: -1600, y: -1200, width: 3200, height: 2400))
    }
}
