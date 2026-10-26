// A photo as a distant view, made on the iPad (SPEC 5.0, 6.1; the Mac's `madoverse-import flat-photo`,
// src/madoverse/reconstruct.cpp writeFlatPhotoPack): the photo upright (its orientation applied) on one plane
// 1500 m behind the window, as wide as its field of view seen from the usual eye, with a direction background around
// it (the photo carried out from its edges and graded to its top and bottom colours, blurred), in a manifest v4
// `planar_image` window-mode pack with its provenance (SPEC 15.5: the rights confirmed, the author or a URL, the
// terms, the source's SHA-256). The photo's metadata (place, camera) is not copied into the pack.
import CoreGraphics
import CryptoKit
import Foundation
import ImageIO
import UniformTypeIdentifiers
import simd

public struct PhotoRights: Sendable, Equatable {
    public var own: Bool                 // taken by the user (else: used with permission)
    public var author: String
    public var license: String
    public var url: String
    public var confirmed: Bool           // "my own photo, or one I may use"
    public init(own: Bool = true, author: String = "", license: String = "自分で撮影", url: String = "", confirmed: Bool = false) {
        self.own = own
        self.author = author
        self.license = license
        self.url = url
        self.confirmed = confirmed
    }
    /// Why the rights are not enough yet (nil: they are).
    public var problem: String? {
        if !confirmed { return "使う権利があることを確かめてください" }
        if author.trimmingCharacters(in: .whitespaces).isEmpty && url.trimmingCharacters(in: .whitespaces).isEmpty { return "作者かURLを入れてください" }
        if license.trimmingCharacters(in: .whitespaces).isEmpty { return "利用の条件を入れてください" }
        return nil
    }
}

public struct PhotoInfo: Sendable, Equatable {
    public var width: Int                // upright (orientation applied)
    public var height: Int
    public var hfovDeg: Double
    public var hfovSource: String        // metadata (EXIF 35 mm focal length) or estimated
}

public let defaultPhotoHfovDeg = 65.0

/// The photo's upright size and horizontal field of view: from the 35 mm equivalent focal length when it is recorded
/// (on the long side, as the Mac's import: 2 atan(18 / f)), else 65 degrees.
public func photoInfo(_ data: Data) throws -> PhotoInfo {
    guard let source = CGImageSourceCreateWithData(data as CFData, nil), CGImageSourceGetCount(source) > 0,
          let props = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any] else { throw PackError("画像として読めません") }
    var w = (props[kCGImagePropertyPixelWidth] as? NSNumber)?.intValue ?? 0
    var h = (props[kCGImagePropertyPixelHeight] as? NSNumber)?.intValue ?? 0
    guard w > 0, h > 0 else { throw PackError("画像の大きさが分かりません") }
    let orientation = (props[kCGImagePropertyOrientation] as? NSNumber)?.intValue ?? 1
    if (5...8).contains(orientation) { swap(&w, &h) }
    let exif = props[kCGImagePropertyExifDictionary] as? [CFString: Any]
    if let f = (exif?[kCGImagePropertyExifFocalLenIn35mmFilm] as? NSNumber)?.doubleValue, f > 1 {
        let long = 2 * atan(18.0 / f)
        let hfov = w >= h ? long : 2 * atan(tan(long / 2) * Double(w) / Double(h))
        let deg = hfov * 180 / .pi
        if (10...150).contains(deg) { return PhotoInfo(width: w, height: h, hfovDeg: deg, hfovSource: "metadata") }
    }
    return PhotoInfo(width: w, height: h, hfovDeg: defaultPhotoHfovDeg, hfovSource: "estimated")
}

/// Upright, at most maxLongEdge on its long side.
func uprightImage(_ data: Data, maxLongEdge: Int) throws -> CGImage {
    guard let source = CGImageSourceCreateWithData(data as CFData, nil) else { throw PackError("画像として読めません") }
    let info = try photoInfo(data)
    let options: [CFString: Any] = [kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceCreateThumbnailWithTransform: true,
                                    kCGImageSourceShouldCacheImmediately: true,
                                    kCGImageSourceThumbnailMaxPixelSize: min(maxLongEdge, max(info.width, info.height))]
    guard let image = CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary) else { throw PackError("画像を開けません") }
    return image
}

/// 8-bit RGB, row 0 at the top, drawn in sRGB.
func rgbPixels(_ image: CGImage) throws -> (width: Int, height: Int, rgb: [UInt8]) {
    let w = image.width, h = image.height
    var rgba = [UInt8](repeating: 0, count: w * h * 4)
    let ok = rgba.withUnsafeMutableBytes { raw -> Bool in
        guard let ctx = CGContext(data: raw.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else { return false }
        ctx.draw(image, in: CGRect(x: 0, y: 0, width: w, height: h))
        return true
    }
    guard ok else { throw PackError("画像を描けません") }
    var rgb = [UInt8](repeating: 0, count: w * h * 3)
    for i in 0..<(w * h) {
        rgb[3 * i] = rgba[4 * i]
        rgb[3 * i + 1] = rgba[4 * i + 1]
        rgb[3 * i + 2] = rgba[4 * i + 2]
    }
    return (w, h, rgb)
}

/// The direction background (equirectangular, width x width/2, RGB) around a picture of horizontal field of view
/// hfovDeg seen straight ahead: the picture where it reaches, carried out from its edges and graded to its top and
/// bottom colours beyond, blurred (sigma 6 px at 2048 wide). The Window's directionBackground, line for line.
public func directionBackground(rgb: [UInt8], width fw: Int, height fh: Int, hfovDeg: Double, panoramaWidth: Int) -> [UInt8] {
    let pw = panoramaWidth, ph = panoramaWidth / 2
    let focal = Double(fw) / (2 * tan(hfovDeg * .pi / 360))
    func mean(_ rows: Range<Int>) -> SIMD3<Double> {
        var s = SIMD3<Double>(0, 0, 0)
        for y in rows { for x in 0..<fw { let i = 3 * (y * fw + x); s += SIMD3(Double(rgb[i]), Double(rgb[i + 1]), Double(rgb[i + 2])) } }
        return s / Double(rows.count * fw)
    }
    let band = max(1, fh / 10)
    let top = mean(0..<band), bottom = mean((fh - band)..<fh)
    var pano = [UInt8](repeating: 0, count: pw * ph * 3)
    for y in 0..<ph {
        let lat = (0.5 - (Double(y) + 0.5) / Double(ph)) * .pi
        let cv = Double(fh) / 2 - focal * tan(min(max(lat, -1.2), 1.2))
        let row = min(max(Int(cv), 0), fh - 1)
        let g = lat >= 0 ? top : bottom
        for x in 0..<pw {
            let lon = ((Double(x) + 0.5) / Double(pw) - 0.5) * 2 * .pi
            let cu = Double(fw) / 2 + focal * tan(min(max(lon, -1.45), 1.45))
            let col = min(max(Int(cu), 0), fw - 1)
            let away = min(max((abs(lon) - hfovDeg * .pi / 360) / 0.6, 0), 1)
            let si = 3 * (row * fw + col), di = 3 * (y * pw + x)
            for k in 0..<3 { pano[di + k] = UInt8((Double(rgb[si + k]) * (1 - away) + g[k] * away).rounded()) }
        }
    }
    return gaussianBlur(pano, width: pw, height: ph, sigma: 6.0 * Double(pw) / 2048)
}

/// A separable Gaussian blur of 8-bit RGB with mirrored edges (OpenCV's default border, reflect 101).
func gaussianBlur(_ src: [UInt8], width w: Int, height h: Int, sigma: Double) -> [UInt8] {
    let r = max(1, Int((3 * sigma).rounded(.up)))
    var kernel = (-r...r).map { exp(-Double($0 * $0) / (2 * sigma * sigma)) }
    let sum = kernel.reduce(0, +)
    kernel = kernel.map { $0 / sum }
    func mirror(_ i: Int, _ n: Int) -> Int {
        guard n > 1 else { return 0 }
        var i = i
        while i < 0 || i >= n { i = i < 0 ? -i : 2 * (n - 1) - i }
        return i
    }
    var tmp = [Float](repeating: 0, count: w * h * 3)
    for y in 0..<h {
        for x in 0..<w {
            var acc = SIMD3<Double>(0, 0, 0)
            for (k, wt) in kernel.enumerated() {
                let i = 3 * (y * w + mirror(x + k - r, w))
                acc += SIMD3(Double(src[i]), Double(src[i + 1]), Double(src[i + 2])) * wt
            }
            let o = 3 * (y * w + x)
            tmp[o] = Float(acc.x); tmp[o + 1] = Float(acc.y); tmp[o + 2] = Float(acc.z)
        }
    }
    var out = [UInt8](repeating: 0, count: w * h * 3)
    for y in 0..<h {
        for x in 0..<w {
            var acc = SIMD3<Double>(0, 0, 0)
            for (k, wt) in kernel.enumerated() {
                let i = 3 * (mirror(y + k - r, h) * w + x)
                acc += SIMD3(Double(tmp[i]), Double(tmp[i + 1]), Double(tmp[i + 2])) * wt
            }
            let o = 3 * (y * w + x)
            out[o] = UInt8(min(255, max(0, acc.x.rounded())))
            out[o + 1] = UInt8(min(255, max(0, acc.y.rounded())))
            out[o + 2] = UInt8(min(255, max(0, acc.z.rounded())))
        }
    }
    return out
}

func writeImage(_ image: CGImage, to url: URL, type: UTType, quality: Double? = nil) throws {
    guard let dest = CGImageDestinationCreateWithURL(url as CFURL, type.identifier as CFString, 1, nil) else { throw PackError("\(url.lastPathComponent) を書けません") }
    var props: [CFString: Any] = [:]
    if let quality { props[kCGImageDestinationLossyCompressionQuality] = quality }
    CGImageDestinationAddImage(dest, image, props as CFDictionary)
    guard CGImageDestinationFinalize(dest) else { throw PackError("\(url.lastPathComponent) を書けません") }
}

func rgbImage(_ rgb: [UInt8], width w: Int, height h: Int) throws -> CGImage {
    var rgba = [UInt8](repeating: 255, count: w * h * 4)
    for i in 0..<(w * h) { rgba[4 * i] = rgb[3 * i]; rgba[4 * i + 1] = rgb[3 * i + 1]; rgba[4 * i + 2] = rgb[3 * i + 2] }
    guard let provider = CGDataProvider(data: Data(rgba) as CFData),
          let image = CGImage(width: w, height: h, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: w * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                              bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue), provider: provider, decode: nil,
                              shouldInterpolate: false, intent: .defaultIntent) else { throw PackError("画像を作れません") }
    return image
}

public struct FlatPhotoOptions: Sendable {
    public var title: String
    public var fileName: String          // the source's name, for the provenance ("" when the picker gives none)
    public var rights: PhotoRights
    public var hfovDeg: Double?          // nil: from the photo (photoInfo)
    public var eyeDistanceM = 0.40       // the usual eye: the plane spans the field of view from there
    public var distanceM = 1500.0
    public var maxLongEdge = 6144        // the iPad's memory: a 48 MP photo is made 6144 on its long side
    public var backgroundWidth = 2048
    public init(title: String, fileName: String = "", rights: PhotoRights, hfovDeg: Double? = nil) {
        self.title = title
        self.fileName = fileName
        self.rights = rights
        self.hfovDeg = hfovDeg
    }
}

public struct FlatPhotoResult: Sendable {
    public var directory: URL            // <library>/<id>/<version>
    public var packId: String
    public var version: Int
    public var hfovDeg: Double
    public var hfovSource: String
    public var pixels: SIMD2<Int>
}

private func num(_ v: Double) -> String {
    let s = String(format: "%.6f", v)
    var t = s
    while t.hasSuffix("0") { t.removeLast() }
    if t.hasSuffix(".") { t.removeLast() }
    return t == "-0" ? "0" : t
}

private func quote(_ s: String) -> String {
    let data = try! JSONSerialization.data(withJSONObject: [s])
    let text = String(decoding: data, as: UTF8.self)
    return String(text.dropFirst().dropLast())
}

/// Makes the pack in `library` (the app's Documents): `<library>/photo_<sha256 prefix>/<next version>/`, written in a
/// hidden folder first and moved into place, so the library never sees half a pack.
public func makeFlatPhotoPack(_ data: Data, options o: FlatPhotoOptions, library: URL, now: Date = Date()) throws -> FlatPhotoResult {
    if let p = o.rights.problem { throw PackError(p) }
    let info = try photoInfo(data)
    let hfov = o.hfovDeg ?? info.hfovDeg
    guard (10...150).contains(hfov) else { throw PackError("画角は10〜150°です") }
    let source = o.hfovDeg == nil ? info.hfovSource : "user"
    let digest = SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
    let packId = "photo_" + digest.prefix(8)
    let fm = FileManager.default
    let packRoot = library.appendingPathComponent(packId)
    let versions = ((try? fm.contentsOfDirectory(atPath: packRoot.path)) ?? []).compactMap { Int($0) }
    let version = (versions.max() ?? 0) + 1
    let work = library.appendingPathComponent(".importing-\(UUID().uuidString)")
    try fm.createDirectory(at: work.appendingPathComponent("media"), withIntermediateDirectories: true)
    defer { try? fm.removeItem(at: work) }

    // The photo, upright, without its metadata.
    let photo = try uprightImage(data, maxLongEdge: o.maxLongEdge)
    try writeImage(photo, to: work.appendingPathComponent("media/photo.jpg"), type: .jpeg, quality: 0.95)
    let small = try rgbPixels(try uprightImage(data, maxLongEdge: 640))
    let pano = directionBackground(rgb: small.rgb, width: small.width, height: small.height, hfovDeg: hfov, panoramaWidth: o.backgroundWidth)
    try writeImage(try rgbImage(pano, width: o.backgroundWidth, height: o.backgroundWidth / 2), to: work.appendingPathComponent("media/background.png"), type: .png)

    // The plane: distanceM behind the window, as wide as the field of view from the usual eye.
    let w = 2 * (o.eyeDistanceM + o.distanceM) * tan(hfov * .pi / 360), h = w * Double(photo.height) / Double(photo.width)
    let z = -o.distanceM
    func v3(_ x: Double, _ y: Double, _ z: Double) -> String { "[\(num(x)),\(num(y)),\(num(z))]" }
    var approximations = ["flat_photo_no_depth", "extrapolated_directions"]
    if source == "estimated" { approximations.append("unmeasured_hfov") }
    let manifest = """
    {
    "schema_version":4,"id":\(quote(packId)),"version":\(version),"title":\(quote(o.title.isEmpty ? packId : o.title)),
    "representation":"planar_image","depth_level":"D0","origin":"imported","world_units":"meters",
    "experience":{"mode":"window"},"eye_z_mode":"fixed",
    "source_camera":{"hfov_deg":\(num(hfov))},
    "supported_eye_volume":{"min_m":[-0.3,-0.25,0.2],"max_m":[0.3,0.25,0.8]},
    "assets":[
     {"id":"photo","kind":"image","path":"media/photo.jpg","transfer":"srgb"},
     {"id":"background","kind":"image","path":"media/background.png","projection":"equirectangular_360x180","transfer":"srgb"}
    ],
    "nodes":[
     {"id":"background","geometry":"infinite_direction_background","asset_id":"background"},
     {"id":"photo","geometry":"plane","asset_id":"photo","corners_m":{"bottom_left":\(v3(-w / 2, -h / 2, z)),"bottom_right":\(v3(w / 2, -h / 2, z)),"top_left":\(v3(-w / 2, h / 2, z))}}
    ],
    "quality":{"coverage_ratio":0,"inpainted_ratio":0,"outpainted_ratio":0,"scale_source":"unknown","approximations":[\(approximations.map(quote).joined(separator: ","))]},
    "provenance_file":"provenance.json"
    }

    """
    try Data(manifest.utf8).write(to: work.appendingPathComponent("manifest.json"))
    let day = DateFormatter()
    day.locale = Locale(identifier: "en_US_POSIX")
    day.timeZone = TimeZone.current
    day.dateFormat = "yyyy-MM-dd"
    let stamp = ISO8601DateFormatter()
    let provenance: [String: Any] = [
        "schema_version": 1,
        "sources": [[
            "origin": o.rights.own ? "own_recording" : "licensed", "file_name": o.fileName, "sha256": digest,
            "author": o.rights.author, "url": o.rights.url, "license": o.rights.license,
            "rights_confirmed": true, "rights_confirmed_on": day.string(from: now), "note": "",
        ] as [String: Any]],
        "import": [
            "app": "MadoverseWindow (iPad)", "kind": "photo",
            "field_of_view": ["hfov_deg": hfov, "hfov_source": source],
            "depth": ["provider": "none", "model": "photo as it is (D0)"],
            "scale_source": "unknown",
            "photo_px": [photo.width, photo.height],
        ] as [String: Any],
        "approximations": approximations,
        "created_at": stamp.string(from: now),
    ]
    try JSONSerialization.data(withJSONObject: provenance, options: [.prettyPrinted, .sortedKeys]).write(to: work.appendingPathComponent("provenance.json"))
    // Read back as the library will, then into place.
    let pack = try WindowPack.load(directory: work)
    guard pack.showable else { throw PackError(pack.unsupported.joined(separator: "、")) }
    try fm.createDirectory(at: packRoot, withIntermediateDirectories: true)
    let final = packRoot.appendingPathComponent(String(version))
    try fm.moveItem(at: work, to: final)
    return FlatPhotoResult(directory: final, packId: packId, version: version, hfovDeg: hfov, hfovSource: source, pixels: SIMD2(photo.width, photo.height))
}
