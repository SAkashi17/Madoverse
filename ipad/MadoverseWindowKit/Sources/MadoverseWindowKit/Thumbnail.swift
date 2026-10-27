// A scene's picture for the globe's card: the middle of its direction background (the sky ahead) with its largest image
// plane over it (the far landscape, or the photo), made small through ImageIO (no full-size decode kept) and cached as a
// JPEG beside the app's caches, keyed by the pack's id and version.
import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

private func smallImage(_ url: URL, maxPixel: Int) -> CGImage? {
    guard let source = CGImageSourceCreateWithURL(url as CFURL, [kCGImageSourceShouldCache: false] as CFDictionary) else { return nil }
    let options: [CFString: Any] = [kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceCreateThumbnailWithTransform: true,
                                    kCGImageSourceThumbnailMaxPixelSize: maxPixel]
    return CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary)
}

/// width x height pixels: the sky ahead, then the largest plane's picture filling the frame.
public func makeThumbnail(_ pack: WindowPack, width: Int = 480, height: Int = 300) -> CGImage? {
    guard let ctx = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4,
                              space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return nil }
    ctx.setFillColor(CGColor(red: 0.08, green: 0.1, blue: 0.32, alpha: 1))
    ctx.fill(CGRect(x: 0, y: 0, width: width, height: height))
    ctx.interpolationQuality = .high
    var drew = false
    // The sky ahead: the equirectangular image's middle quarter across, from near the zenith to below the horizon.
    if let bg = pack.nodes.first(where: { $0.geometry == .background }), let id = bg.assetId, let asset = pack.asset(id), asset.kind == "image",
       let sky = smallImage(pack.file(asset.path), maxPixel: 1024) {
        let crop = CGRect(x: Double(sky.width) * 0.375, y: Double(sky.height) * 0.2, width: Double(sky.width) * 0.25, height: Double(sky.height) * 0.4)
        if let part = sky.cropping(to: crop.integral) {
            ctx.draw(part, in: CGRect(x: 0, y: 0, width: width, height: height))
            drew = true
        }
    }
    // The largest plane (by area) with an image: filled into the frame, its middle kept.
    var best: (area: Double, path: String)?
    for n in pack.nodes {
        guard case let .plane(bl, br, tl, _) = n.geometry, let id = n.assetId, let a = pack.asset(id), a.kind == "image" else { continue }
        let area = (br - bl).x * (br - bl).x + (tl - bl).y * (tl - bl).y
        if best == nil || area > best!.area { best = (area, a.path) }
    }
    if let path = best?.path, let plate = smallImage(pack.file(path), maxPixel: 900) {
        let scale = max(Double(width) / Double(plate.width), Double(height) / Double(plate.height))
        let w = Double(plate.width) * scale, h = Double(plate.height) * scale
        ctx.draw(plate, in: CGRect(x: (Double(width) - w) / 2, y: (Double(height) - h) / 2, width: w, height: h))
        drew = true
    }
    return drew ? ctx.makeImage() : nil
}

/// The cached thumbnail of a pack (made and written on first use); nil when the pack has no picture.
public func cachedThumbnail(_ pack: WindowPack, cache: URL) -> CGImage? {
    let file = cache.appendingPathComponent("\(pack.id)-\(pack.version).jpg")
    if let source = CGImageSourceCreateWithURL(file as CFURL, nil), let image = CGImageSourceCreateImageAtIndex(source, 0, nil) { return image }
    guard let image = makeThumbnail(pack) else { return nil }
    try? FileManager.default.createDirectory(at: cache, withIntermediateDirectories: true)
    if let dest = CGImageDestinationCreateWithURL(file as CFURL, UTType.jpeg.identifier as CFString, 1, nil) {
        CGImageDestinationAddImage(dest, image, [kCGImageDestinationLossyCompressionQuality: 0.85] as CFDictionary)
        CGImageDestinationFinalize(dest)
    }
    return image
}
