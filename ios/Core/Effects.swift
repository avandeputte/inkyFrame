import Foundation

/// A look a photo can be given before it becomes inks.
enum Effect: String, CaseIterable, Identifiable {
    case none
    case popDots
    case redBlue

    var id: String { rawValue }

    var title: String {
        switch self {
        case .none: return "Plain"
        case .popDots: return "Pop dots"
        case .redBlue: return "Red and blue"
        }
    }
}

/// The effects, in whole numbers only, so the tests can hold them against the same steps written in Python
/// (Tests/effects_reference.py). They are tuned for a picture of the panel's full size.
enum Effects {
    private static let black: UInt8 = 0, white: UInt8 = 1, yellow: UInt8 = 2, red: UInt8 = 3, blue: UInt8 = 4

    /// One ink index per pixel (into `Panel.codes`) of `rgba` (width * height * 4 bytes, alpha ignored).
    /// `colour` only matters for a plain photo.
    static func inks(rgba: [UInt8], width: Int, height: Int, effect: Effect, colour: Double) -> [UInt8] {
        precondition(rgba.count == width * height * 4)
        switch effect {
        case .none:
            return Dither.inks(rgba: rgba, width: width, height: height, colour: colour)
        case .popDots:
            // red dots on yellow, the darkest parts solid blue
            let light = softLuma(rgba: rgba, width: width, height: height)
            var out = [UInt8](repeating: yellow, count: light.count)
            for y in 0..<height {
                for x in 0..<width {
                    let value = light[y * width + x]
                    if value < 77 {
                        out[y * width + x] = blue
                    } else if dot(x, y, light: min(value * 23 / 20, 255), period: 20) {
                        out[y * width + x] = red
                    }
                }
            }
            return out
        case .redBlue:
            // dots on white, blue and red in six upright bands, the darkest parts solid black
            let light = softLuma(rgba: rgba, width: width, height: height)
            var out = [UInt8](repeating: white, count: light.count)
            for y in 0..<height {
                for x in 0..<width {
                    let value = light[y * width + x]
                    if value < 56 {
                        out[y * width + x] = black
                    } else if dot(x, y, light: min(value * 11 / 10, 255), period: 14) {
                        out[y * width + x] = (x * 6 / width) % 2 == 0 ? blue : red
                    }
                }
            }
            return out
        }
    }

    /// Brightness from 0 to 255, a little blurred, with the darkest 2% at 0 and the brightest 2% at 255.
    static func softLuma(rgba: [UInt8], width: Int, height: Int) -> [Int32] {
        var light = [Int32](repeating: 0, count: width * height)
        for index in 0..<light.count {
            let r = Int32(rgba[index * 4]), g = Int32(rgba[index * 4 + 1]), b = Int32(rgba[index * 4 + 2])
            light[index] = (299 * r + 587 * g + 114 * b + 500) / 1000
        }
        light = box(light, width: width, height: height, radius: 2)
        var counts = [Int](repeating: 0, count: 256)
        for value in light { counts[Int(value)] += 1 }
        var seen = 0
        var low: Int?
        var high = 255
        for value in 0..<256 {
            seen += counts[value]
            if low == nil && seen * 100 > 2 * light.count { low = value }
            if seen * 100 >= 98 * light.count {
                high = value
                break
            }
        }
        let lo = low ?? 0
        let span = max(high, lo + 1) - lo
        let table: [Int32] = (0..<256).map { value in
            value > lo ? Int32(min(((value - lo) * 255 + span / 2) / span, 255)) : 0
        }
        return light.map { table[Int($0)] }
    }

    /// Mean over a square of 2 * radius + 1, edges repeated, rounded to nearest.
    static func box(_ plane: [Int32], width: Int, height: Int, radius: Int) -> [Int32] {
        var across = [Int32](repeating: 0, count: plane.count)
        for y in 0..<height {
            let row = y * width
            var sum = Int32(radius + 1) * plane[row]
            for step in stride(from: 1, through: radius, by: 1) { sum += plane[row + min(step, width - 1)] }
            for x in 0..<width {
                across[row + x] = sum
                sum += plane[row + min(x + 1 + radius, width - 1)] - plane[row + max(x - radius, 0)]
            }
        }
        var sums = [Int32](repeating: 0, count: width)
        for x in 0..<width { sums[x] = Int32(radius + 1) * across[x] }
        for step in stride(from: 1, through: radius, by: 1) {
            let row = min(step, height - 1) * width
            for x in 0..<width { sums[x] += across[row + x] }
        }
        let side = Int32(2 * radius + 1)
        let count = side * side
        var out = [Int32](repeating: 0, count: plane.count)
        for y in 0..<height {
            let row = y * width
            let enters = min(y + 1 + radius, height - 1) * width
            let leaves = max(y - radius, 0) * width
            for x in 0..<width {
                out[row + x] = (sums[x] + count / 2) / count
                sums[x] += across[enters + x] - across[leaves + x]
            }
        }
        return out
    }

    /// A screen of round dots at 45 degrees; the darker `light`, the larger the dot. True inside a dot.
    static func dot(_ x: Int, _ y: Int, light: Int32, period: Int) -> Bool {
        let half = period / 2
        let ax = (x + half) % period - half, ay = (y + half) % period - half
        let bx = x % period - half, by = y % period - half
        let nearest = min(ax * ax + ay * ay, bx * bx + by * by)
        return nearest * 255_000 < (255 - Int(light)) * period * period * 249
    }
}
