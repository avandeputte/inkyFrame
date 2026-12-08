import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

/// A picture that any app can open, made from what a frame stores. It shows a photo the way the frame does at
/// arm's length: the dots of the six inks run together into shades. Backups keep one beside each photo file.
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

    /// How far each dot spreads into its neighbours, across and down. These weights cancel the finest pattern a
    /// dither makes, two inks in turn, completely, so no grid of dots is left however the picture is scaled.
    static let weights = [1, 6, 15, 20, 15, 6, 1]

    /// The JPEG of a panel frame (the 960,000 bytes inside a photo file), upright for a frame that hangs `hang`.
    static func jpeg(frame: [UInt8], hang: Hang) -> Data? {
        guard let inks = codes(frame: frame, hang: hang) else { return nil }
        let width = hang.width, height = hang.height
        let rgba = smooth(codes: inks, width: width, height: height)
        guard let provider = CGDataProvider(data: Data(rgba) as CFData),
              let space = CGColorSpace(name: CGColorSpace.sRGB),
              let image = CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                                  bytesPerRow: width * 4, space: space,
                                  bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                                  provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent)
        else { return nil }
        let out = NSMutableData()
        guard let destination = CGImageDestinationCreateWithData(out as CFMutableData, UTType.jpeg.identifier as CFString, 1, nil)
        else { return nil }
        CGImageDestinationAddImage(destination, image, [kCGImageDestinationLossyCompressionQuality: 0.9] as CFDictionary)
        guard CGImageDestinationFinalize(destination) else { return nil }
        return out as Data
    }

    /// The ink code of every pixel of a panel frame, row by row, upright for a frame that hangs `hang`.
    static func codes(frame: [UInt8], hang: Hang) -> [UInt8]? {
        guard frame.count == Panel.frameBytes else { return nil }
        let width = hang.width, height = hang.height
        let half = Panel.frameBytes / 2
        let run = Panel.height / 4  // bytes of one row in one half of the frame: 600 pixels
        var out = [UInt8](repeating: 0, count: width * height)
        frame.withUnsafeBufferPointer { source in
            out.withUnsafeMutableBufferPointer { codes in
                // the frame is 1600 rows of 1200 pixels: the left 600 of every row, then the right 600 of every row
                func code(_ row: Int, _ column: Int) -> UInt8 {
                    let side = column / 600, inside = column % 600
                    let byte = source[side * half + row * run + inside / 2]
                    return inside % 2 == 0 ? byte >> 4 : byte & 0x0F
                }
                for y in 0..<height {
                    for x in 0..<width {
                        switch hang {
                        // the frame is this picture already
                        case .portrait: codes[y * width + x] = code(y, x)
                        // the frame is the picture turned a quarter clockwise
                        case .landscape: codes[y * width + x] = code(x, Panel.height - 1 - y)
                        }
                    }
                }
            }
        }
        return out
    }

    /// The picture of `codes` (an ink code per pixel) with its dots run together: four bytes a pixel, red, green,
    /// blue and 255. Whole-number arithmetic: every dot is spread by `weights` across, then down.
    static func smooth(codes: [UInt8], width: Int, height: Int) -> [UInt8] {
        precondition(codes.count == width * height)
        // the colour of each ink code, which is what a frame's nibbles are
        var table = [UInt8](repeating: 0, count: 8 * 3)
        for (index, code) in Panel.codes.enumerated() {
            table[Int(code) * 3] = colours[index].0
            table[Int(code) * 3 + 1] = colours[index].1
            table[Int(code) * 3 + 2] = colours[index].2
        }
        let taps = weights.count, reach = weights.count / 2
        let total = weights.reduce(0, +)  // 64, so both passes together divide by 4096
        var across = [UInt16](repeating: 0, count: width * height * 3)
        var rgba = [UInt8](repeating: 255, count: width * height * 4)
        weights.withUnsafeBufferPointer { weight in
            codes.withUnsafeBufferPointer { source in
                table.withUnsafeBufferPointer { colour in
                    across.withUnsafeMutableBufferPointer { out in
                        for y in 0..<height {
                            let row = y * width
                            for x in 0..<width {
                                var red = 0, green = 0, blue = 0
                                for tap in 0..<taps {
                                    let from = min(max(x + tap - reach, 0), width - 1)
                                    let at = Int(source[row + from] & 7) * 3
                                    red += weight[tap] * Int(colour[at])
                                    green += weight[tap] * Int(colour[at + 1])
                                    blue += weight[tap] * Int(colour[at + 2])
                                }
                                let to = (row + x) * 3
                                out[to] = UInt16(red)
                                out[to + 1] = UInt16(green)
                                out[to + 2] = UInt16(blue)
                            }
                        }
                    }
                }
            }
            across.withUnsafeBufferPointer { source in
                rgba.withUnsafeMutableBufferPointer { out in
                    let round = total * total / 2
                    for y in 0..<height {
                        for x in 0..<width {
                            var red = 0, green = 0, blue = 0
                            for tap in 0..<taps {
                                let from = min(max(y + tap - reach, 0), height - 1)
                                let at = (from * width + x) * 3
                                red += weight[tap] * Int(source[at])
                                green += weight[tap] * Int(source[at + 1])
                                blue += weight[tap] * Int(source[at + 2])
                            }
                            let to = (y * width + x) * 4
                            out[to] = UInt8((red + round) / (total * total))
                            out[to + 1] = UInt8((green + round) / (total * total))
                            out[to + 2] = UInt8((blue + round) / (total * total))
                        }
                    }
                }
            }
        }
        return rgba
    }
}
