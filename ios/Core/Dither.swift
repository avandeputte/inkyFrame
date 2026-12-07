import Foundation

/// Turns a picture into inks. Pure arithmetic, so it runs the same in the app and in the tests.
enum Dither {
    /// Floyd-Steinberg error diffusion of `rgba` (width * height * 4 bytes, alpha ignored) onto the six inks.
    /// `colour` from 0 to 1 slides the palette that is matched against from how the inks really look (flat,
    /// most faithful) to the pure colours (strongest), like the saturation of Pimoroni's library. Returns one
    /// index per pixel into `Panel.codes`.
    static func inks(rgba: [UInt8], width: Int, height: Int, colour: Double) -> [UInt8] {
        precondition(rgba.count == width * height * 4)
        let mix = min(max(colour, 0), 1)
        var palette = [Int32](repeating: 0, count: 18)
        for index in 0..<6 {
            let (pr, pg, pb) = Panel.pure[index]
            let (sr, sg, sb) = Panel.seen[index]
            palette[index * 3] = Int32((pr * mix + sr * (1 - mix)).rounded())
            palette[index * 3 + 1] = Int32((pg * mix + sg * (1 - mix)).rounded())
            palette[index * 3 + 2] = Int32((pb * mix + sb * (1 - mix)).rounded())
        }
        var out = [UInt8](repeating: 0, count: width * height)
        // the error carried into this row and the next, times 16, three channels, one pixel of margin each side
        var here = [Int32](repeating: 0, count: (width + 2) * 3)
        var below = [Int32](repeating: 0, count: (width + 2) * 3)
        rgba.withUnsafeBufferPointer { source in
            out.withUnsafeMutableBufferPointer { target in
                palette.withUnsafeBufferPointer { inks in
                    for y in 0..<height {
                        here.withUnsafeMutableBufferPointer { now in
                            below.withUnsafeMutableBufferPointer { next in
                                for index in 0..<next.count { next[index] = 0 }
                                for x in 0..<width {
                                    let pixel = (y * width + x) * 4
                                    let slot = (x + 1) * 3
                                    let r = min(max(Int32(source[pixel]) + now[slot] / 16, 0), 255)
                                    let g = min(max(Int32(source[pixel + 1]) + now[slot + 1] / 16, 0), 255)
                                    let b = min(max(Int32(source[pixel + 2]) + now[slot + 2] / 16, 0), 255)
                                    var best = 0
                                    var bestDistance = Int32.max
                                    for ink in 0..<6 {
                                        let dr = r - inks[ink * 3], dg = g - inks[ink * 3 + 1], db = b - inks[ink * 3 + 2]
                                        let distance = dr * dr + dg * dg + db * db
                                        if distance < bestDistance {
                                            bestDistance = distance
                                            best = ink
                                        }
                                    }
                                    target[y * width + x] = UInt8(best)
                                    let er = r - inks[best * 3], eg = g - inks[best * 3 + 1], eb = b - inks[best * 3 + 2]
                                    now[slot + 3] += er * 7; now[slot + 4] += eg * 7; now[slot + 5] += eb * 7
                                    next[slot - 3] += er * 3; next[slot - 2] += eg * 3; next[slot - 1] += eb * 3
                                    next[slot] += er * 5; next[slot + 1] += eg * 5; next[slot + 2] += eb * 5
                                    next[slot + 3] += er; next[slot + 4] += eg; next[slot + 5] += eb
                                }
                            }
                        }
                        swap(&here, &below)
                    }
                }
            }
        }
        return out
    }

    /// RGBA bytes of inks as they will look on the panel, for a preview. `bright` from 0 to 1 moves the colours
    /// from how the inks really look towards the pure ones.
    static func preview(inks: [UInt8], bright: Double = 0) -> [UInt8] {
        let colours: [(UInt8, UInt8, UInt8)] = (0..<6).map { index in
            let (pr, pg, pb) = Panel.pure[index]
            let (sr, sg, sb) = Panel.seen[index]
            return (UInt8((pr * bright + sr * (1 - bright)).rounded()), UInt8((pg * bright + sg * (1 - bright)).rounded()),
                    UInt8((pb * bright + sb * (1 - bright)).rounded()))
        }
        var out = [UInt8](repeating: 255, count: inks.count * 4)
        for (index, ink) in inks.enumerated() {
            let (r, g, b) = colours[Int(ink)]
            out[index * 4] = r
            out[index * 4 + 1] = g
            out[index * 4 + 2] = b
        }
        return out
    }
}
