// Pack images to what the renderer samples (SPEC 12.1; src/madoverse/pack.cpp toLinear): linear light, premultiplied
// by the alpha, so blending and filtering happen in linear light. Stored as sRGB-coded 8-bit RGBA (the GPU's sRGB
// texture format decodes it back to linear when sampled), row 0 at the top. A straight-alpha image is unpremultiplied
// exactly when ImageIO hands its pixels over as they are in the file, else from CoreGraphics' premultiplied pixels.
import CoreGraphics
import Foundation
import ImageIO

public struct LinearImage: Sendable {
    public var width: Int
    public var height: Int
    public var rgba: [UInt8]   // sRGB-coded linear premultiplied light, row 0 at the top
}

/// sRGB-coded value (0..255) -> linear (0..1).
let decodeTable: [Float] = (0..<256).map { Float(srgbToLinear(Double($0) / 255)) }
/// Linear 0..1 in 4096 steps -> sRGB-coded 0..255 (rounded).
let encodeTable: [UInt8] = (0..<4096).map { i in
    let l = Double(i) / 4095
    let c = l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1 / 2.4) - 0.055
    return UInt8(max(0, min(255, (c * 255).rounded())))
}

@inline(__always) func encode(_ linear: Float) -> UInt8 {
    encodeTable[Int(max(0, min(1, linear)) * 4095 + 0.5)]
}

public enum ImageAlpha: String, Sendable {
    case none, straight, premultiplied
}

/// Decodes an image file (PNG, JPEG, ...). transfer: "srgb" or "linear" (8-bit values that are linear already).
public func loadLinearImage(_ url: URL, transfer: String = "srgb", alpha: ImageAlpha = .none) throws -> LinearImage {
    guard let source = CGImageSourceCreateWithURL(url as CFURL, [kCGImageSourceShouldCache: false] as CFDictionary),
          let image = CGImageSourceCreateImageAtIndex(source, 0, [kCGImageSourceShouldCacheImmediately: true] as CFDictionary)
    else { throw PackError("\(url.lastPathComponent) を画像として読めません") }
    return try linearImage(image, transfer: transfer, alpha: alpha, name: url.lastPathComponent)
}

public func loadLinearImage(data: Data, name: String) throws -> LinearImage {
    guard let source = CGImageSourceCreateWithData(data as CFData, nil), let image = CGImageSourceCreateImageAtIndex(source, 0, nil) else {
        throw PackError("\(name) を画像として読めません")
    }
    return try linearImage(image, transfer: "srgb", alpha: .straight, name: name)
}

public func linearImage(_ image: CGImage, transfer: String, alpha: ImageAlpha, name: String) throws -> LinearImage {
    let w = image.width, h = image.height
    guard w > 0, h > 0, w <= 16384, h <= 16384 else { throw PackError("\(name) の大きさ \(w)x\(h) は使えません") }
    var out = [UInt8](repeating: 0, count: w * h * 4)
    let linearIn = transfer == "linear"
    // The file's own 8-bit RGBA or RGB, unpremultiplied (PNG): read as it is.
    let info = image.alphaInfo
    let byteOrder = image.bitmapInfo.intersection(.byteOrderMask)
    let plain = image.bitsPerComponent == 8 && (byteOrder == [] || byteOrder == .byteOrder32Big || byteOrder == .byteOrderDefault)
    if plain, let provider = image.dataProvider, let data = provider.data,
       (image.bitsPerPixel == 32 && (info == .last || info == .noneSkipLast || info == .premultipliedLast)) || (image.bitsPerPixel == 24 && info == .none) {
        let bpp = image.bitsPerPixel / 8, rowBytes = image.bytesPerRow
        let hasAlpha = bpp == 4 && info != .noneSkipLast && alpha != .none
        let premultipliedIn = info == .premultipliedLast || alpha == .premultiplied
        nonisolated(unsafe) let bytes = CFDataGetBytePtr(data)!
        guard CFDataGetLength(data) >= rowBytes * (h - 1) + w * bpp else { throw PackError("\(name) の画素が足りません") }
        out.withUnsafeMutableBufferPointer { dst in
            nonisolated(unsafe) let dp = dst.baseAddress!
            DispatchQueue.concurrentPerform(iterations: h) { y in
                convertRow(bytes + y * rowBytes, dp + y * w * 4, width: w, bpp: bpp, hasAlpha: hasAlpha, premultipliedIn: premultipliedIn, linearIn: linearIn)
            }
        }
        return LinearImage(width: w, height: h, rgba: out)
    }
    // Anything else: CoreGraphics draws it into premultiplied sRGB RGBA (premultiplied in the coded values).
    let space = CGColorSpace(name: linearIn ? CGColorSpace.linearSRGB : CGColorSpace.sRGB)!
    var drawn = [UInt8](repeating: 0, count: w * h * 4)
    let ok = drawn.withUnsafeMutableBytes { raw -> Bool in
        guard let ctx = CGContext(data: raw.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4, space: space,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return false }
        ctx.draw(image, in: CGRect(x: 0, y: 0, width: w, height: h))
        return true
    }
    guard ok else { throw PackError("\(name) を描けません") }
    drawn.withUnsafeBufferPointer { src in
        out.withUnsafeMutableBufferPointer { dst in
            nonisolated(unsafe) let sp = src.baseAddress!, dp = dst.baseAddress!
            DispatchQueue.concurrentPerform(iterations: h) { y in
                convertRow(sp + y * w * 4, dp + y * w * 4, width: w, bpp: 4, hasAlpha: alpha != .none, premultipliedIn: true, linearIn: linearIn)
            }
        }
    }
    return LinearImage(width: w, height: h, rgba: out)
}

/// One row: coded (straight or premultiplied in the coded values) -> sRGB-coded linear premultiplied.
@inline(__always)
func convertRow(_ src: UnsafePointer<UInt8>, _ dst: UnsafeMutablePointer<UInt8>, width: Int, bpp: Int, hasAlpha: Bool, premultipliedIn: Bool, linearIn: Bool) {
    decodeTable.withUnsafeBufferPointer { lut in
        for x in 0..<width {
            let s = src + x * bpp, d = dst + x * 4
            let a8 = hasAlpha ? s[3] : 255
            let a = Float(a8) / 255
            if a8 == 0 {
                d[0] = 0; d[1] = 0; d[2] = 0; d[3] = 0
                continue
            }
            for k in 0..<3 {
                var c = s[k]
                if premultipliedIn && a8 < 255 { c = UInt8(min(255, (Float(c) / a).rounded())) }
                let l = linearIn ? Float(c) / 255 : lut[Int(c)]
                d[k] = encode(l * a)
            }
            d[3] = a8
        }
    }
}
