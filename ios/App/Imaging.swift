import CoreGraphics
import ImageIO
import UIKit

/// Which part of a picture goes on the frame. `zoom` 1 fills the frame exactly; `x` and `y` from -1 to 1 slide
/// the picture across whatever sticks out.
struct Crop: Equatable {
    var zoom: CGFloat = 1
    var x: CGFloat = 0
    var y: CGFloat = 0

    /// Where the whole picture lies, in a frame of `frame` size with the origin top left.
    func rect(image: CGSize, frame: CGSize) -> CGRect {
        let scale = max(frame.width / image.width, frame.height / image.height) * max(zoom, 1)
        let size = CGSize(width: image.width * scale, height: image.height * scale)
        let spareX = size.width - frame.width, spareY = size.height - frame.height
        return CGRect(x: -spareX / 2 - x * spareX / 2, y: -spareY / 2 - y * spareY / 2, width: size.width, height: size.height)
    }
}

/// A photo ready to send.
struct Prepared {
    let id: String
    let file: Data
    let thumbnail: Data
}

enum Imaging {
    /// Reads a picture no larger than needed, turned the way it was taken.
    static func load(_ data: Data) -> CGImage? {
        guard let source = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
        let options: [CFString: Any] = [kCGImageSourceCreateThumbnailFromImageAlways: true,
                                        kCGImageSourceCreateThumbnailWithTransform: true,
                                        kCGImageSourceThumbnailMaxPixelSize: 4000]
        return CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary)
    }

    /// The cropped picture at `width` by `height`, as RGBA bytes, top row first.
    static func render(_ image: CGImage, crop: Crop, width: Int, height: Int) -> [UInt8]? {
        var bytes = [UInt8](repeating: 255, count: width * height * 4)
        let drawn: Bool = bytes.withUnsafeMutableBytes { buffer in
            guard let context = CGContext(data: buffer.baseAddress, width: width, height: height, bitsPerComponent: 8,
                                          bytesPerRow: width * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                          bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else { return false }
            context.interpolationQuality = .high
            context.setFillColor(CGColor(red: 1, green: 1, blue: 1, alpha: 1))
            context.fill(CGRect(x: 0, y: 0, width: width, height: height))
            let frame = CGSize(width: width, height: height)
            let rect = crop.rect(image: CGSize(width: image.width, height: image.height), frame: frame)
            // Core Graphics counts y from the bottom
            context.draw(image, in: CGRect(x: rect.minX, y: frame.height - rect.maxY, width: rect.width, height: rect.height))
            return true
        }
        return drawn ? bytes : nil
    }

    static func image(rgba: [UInt8], width: Int, height: Int) -> UIImage? {
        guard let provider = CGDataProvider(data: Data(rgba) as CFData),
              let image = CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width * 4,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                                  provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent) else { return nil }
        return UIImage(cgImage: image)
    }

    /// How the photo will look on the panel.
    static func preview(_ image: CGImage, crop: Crop, hang: Hang, colour: Double, effect: Effect) -> UIImage? {
        guard let rgba = render(image, crop: crop, width: hang.width, height: hang.height) else { return nil }
        let inks = Effects.inks(rgba: rgba, width: hang.width, height: hang.height, effect: effect, colour: colour)
        return self.image(rgba: Dither.preview(inks: inks), width: hang.width, height: hang.height)
    }

    /// Crop, give it its look, dither, turn, pack: the file for the frame and the small picture for lists.
    static func prepare(_ image: CGImage, crop: Crop, hang: Hang, colour: Double, effect: Effect) -> Prepared? {
        guard let rgba = render(image, crop: crop, width: hang.width, height: hang.height) else { return nil }
        let inks = Effects.inks(rgba: rgba, width: hang.width, height: hang.height, effect: effect, colour: colour)
        // a plain photo is listed as it was taken, one with an effect as its inks, a little brighter than they are
        let listed = effect == .none ? rgba : Dither.preview(inks: inks, bright: 0.6)
        guard let thumbnail = thumbnail(rgba: listed, width: hang.width, height: hang.height),
              let file = PhotoFile.build(frame: PhotoFile.frame(inks: inks, hang: hang), thumbnail: thumbnail) else { return nil }
        return Prepared(id: PhotoFile.id(of: file), file: file, thumbnail: thumbnail)
    }

    /// The cropped picture at the frame's size as a JPEG, to hand to something that redraws it.
    static func jpeg(_ image: CGImage, crop: Crop, hang: Hang) -> Data? {
        guard let rgba = render(image, crop: crop, width: hang.width, height: hang.height) else { return nil }
        return self.image(rgba: rgba, width: hang.width, height: hang.height)?.jpegData(compressionQuality: 0.9)
    }

    private static func thumbnail(rgba: [UInt8], width: Int, height: Int) -> Data? {
        guard let full = image(rgba: rgba, width: width, height: height) else { return nil }
        let scale = 320 / CGFloat(max(width, height))
        let size = CGSize(width: CGFloat(width) * scale, height: CGFloat(height) * scale)
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        format.opaque = true
        let small = UIGraphicsImageRenderer(size: size, format: format).image { _ in
            full.draw(in: CGRect(origin: .zero, size: size))
        }
        for quality in [0.7, 0.5, 0.3, 0.15] {
            if let data = small.jpegData(compressionQuality: quality), data.count <= PhotoFile.thumbnailMax { return data }
        }
        return nil
    }
}
