// A photo made into a distant view on the iPad: upright, its field of view from the 35 mm focal length, the plane
// 1500 m away spanning that view from the usual eye, the background around it, the rights in the provenance, a new
// version on a second import, no metadata copied, and the pack read back and built like any other.
import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers
import XCTest
import simd
@testable import MadoverseWindowKit

/// A JPEG of w x h stored pixels, with an EXIF 35 mm focal length, an orientation and a GPS position.
func makeJpeg(width w: Int, height h: Int, focal35: Double?, orientation: Int = 1) throws -> Data {
    var rgb = [UInt8](repeating: 0, count: w * h * 3)
    for y in 0..<h { for x in 0..<w {
        let i = 3 * (y * w + x)
        rgb[i] = UInt8(x * 255 / max(w - 1, 1)); rgb[i + 1] = UInt8(y * 255 / max(h - 1, 1)); rgb[i + 2] = 90
    } }
    let image = try rgbImage(rgb, width: w, height: h)
    let out = NSMutableData()
    let dest = try XCTUnwrap(CGImageDestinationCreateWithData(out, UTType.jpeg.identifier as CFString, 1, nil))
    var props: [CFString: Any] = [kCGImagePropertyOrientation: orientation,
                                  kCGImagePropertyGPSDictionary: [kCGImagePropertyGPSLatitude: 35.6, kCGImagePropertyGPSLongitude: 139.7]]
    if let focal35 { props[kCGImagePropertyExifDictionary] = [kCGImagePropertyExifFocalLenIn35mmFilm: Int(focal35)] }  // a SHORT in EXIF
    CGImageDestinationAddImage(dest, image, props as CFDictionary)
    XCTAssertTrue(CGImageDestinationFinalize(dest))
    return out as Data
}

final class FlatPhotoTests: XCTestCase {
    let rights = PhotoRights(own: true, author: "自分", license: "自分で撮影", confirmed: true)

    func testFieldOfView() throws {
        let landscape = try photoInfo(try makeJpeg(width: 400, height: 300, focal35: 26))
        XCTAssertEqual(landscape.width, 400)
        XCTAssertEqual(landscape.hfovSource, "metadata")
        XCTAssertEqual(landscape.hfovDeg, 2 * atan(18.0 / 26) * 180 / .pi, accuracy: 1e-9)   // 69.4
        // Stored 400 x 300, shown turned (orientation 6): upright it is 300 x 400, and narrower across.
        let turned = try photoInfo(try makeJpeg(width: 400, height: 300, focal35: 26, orientation: 6))
        XCTAssertEqual(turned.width, 300)
        XCTAssertEqual(turned.height, 400)
        XCTAssertEqual(turned.hfovDeg, 2 * atan(tan(atan(18.0 / 26)) * 0.75) * 180 / .pi, accuracy: 1e-9)
        let unknown = try photoInfo(try makeJpeg(width: 400, height: 300, focal35: nil))
        XCTAssertEqual(unknown.hfovDeg, 65)
        XCTAssertEqual(unknown.hfovSource, "estimated")
        XCTAssertThrowsError(try photoInfo(Data("not an image".utf8)))
    }

    func testRightsAreRequired() {
        XCTAssertNotNil(PhotoRights(author: "自分", confirmed: false).problem)
        XCTAssertNotNil(PhotoRights(author: " ", url: "", confirmed: true).problem)
        XCTAssertNotNil(PhotoRights(author: "自分", license: "", confirmed: true).problem)
        XCTAssertNil(PhotoRights(author: "", license: "CC BY 4.0", url: "https://example.com/p", confirmed: true).problem)
        XCTAssertNil(rights.problem)
    }

    func testAPhotoBecomesAWindowPack() throws {
        let library = try temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: library) }
        let data = try makeJpeg(width: 400, height: 300, focal35: 26, orientation: 6)
        var options = FlatPhotoOptions(title: "浜の写真", fileName: "IMG_0001.HEIC", rights: rights)
        options.backgroundWidth = 256
        XCTAssertThrowsError(try makeFlatPhotoPack(data, options: FlatPhotoOptions(title: "x", rights: PhotoRights()), library: library))

        let made = try makeFlatPhotoPack(data, options: options, library: library, now: Date(timeIntervalSince1970: 1_800_000_000))
        XCTAssertTrue(made.packId.hasPrefix("photo_"))
        XCTAssertEqual(made.version, 1)
        XCTAssertEqual(made.pixels, SIMD2(300, 400))
        XCTAssertEqual(made.hfovSource, "metadata")
        XCTAssertEqual(findPackDirectories(in: library).map(\.lastPathComponent), ["1"])

        let pack = try WindowPack.load(directory: made.directory)
        XCTAssertTrue(pack.showable)
        XCTAssertEqual(pack.title, "浜の写真")
        XCTAssertEqual(pack.representation, "planar_image")
        XCTAssertEqual(pack.experience, "window")
        XCTAssertEqual(pack.eyeZMode, .fixed)
        guard case let .plane(bl, br, tl, _) = pack.nodes[1].geometry else { return XCTFail("no plane") }
        let w = 2 * 1500.4 * tan(made.hfovDeg * .pi / 360)
        XCTAssertEqual(br.x - bl.x, w, accuracy: 1e-3)
        XCTAssertEqual(tl.y - bl.y, w * 400 / 300, accuracy: 1e-3)
        XCTAssertEqual(bl.z, -1500, accuracy: 1e-9)
        XCTAssertEqual(bl.x, -br.x, accuracy: 1e-6)

        // The photo upright and without its place or camera; the background 2:1.
        let photo = try XCTUnwrap(CGImageSourceCreateWithURL(pack.file("media/photo.jpg") as CFURL, nil))
        let props = try XCTUnwrap(CGImageSourceCopyPropertiesAtIndex(photo, 0, nil) as? [CFString: Any])
        XCTAssertEqual((props[kCGImagePropertyPixelWidth] as? NSNumber)?.intValue, 300)
        XCTAssertEqual((props[kCGImagePropertyOrientation] as? NSNumber)?.intValue ?? 1, 1)
        XCTAssertNil(props[kCGImagePropertyGPSDictionary])
        XCTAssertNil((props[kCGImagePropertyExifDictionary] as? [CFString: Any])?[kCGImagePropertyExifFocalLenIn35mmFilm])
        let background = try loadLinearImage(pack.file("media/background.png"))
        XCTAssertEqual(background.width, 256)
        XCTAssertEqual(background.height, 128)

        // The provenance: the rights, the source's hash, what was made up.
        let prov = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(contentsOf: pack.file("provenance.json"))) as? [String: Any])
        let source = try XCTUnwrap((prov["sources"] as? [[String: Any]])?.first)
        XCTAssertEqual(source["rights_confirmed"] as? Bool, true)
        XCTAssertEqual(source["origin"] as? String, "own_recording")
        XCTAssertEqual(source["author"] as? String, "自分")
        XCTAssertEqual(source["license"] as? String, "自分で撮影")
        XCTAssertEqual(source["file_name"] as? String, "IMG_0001.HEIC")
        XCTAssertEqual((source["sha256"] as? String)?.count, 64)
        XCTAssertTrue(made.packId.dropFirst(6).allSatisfy { ($0 as Character).isHexDigit })
        XCTAssertEqual(prov["approximations"] as? [String], ["flat_photo_no_depth", "extrapolated_directions"])

        // Built like any pack; the eye's depth is fixed (nothing near).
        let scene = try buildScene(pack)
        XCTAssertEqual(scene.nodes.map(\.kind), [.background, .plane])
        XCTAssertEqual(scene.textures.count, 2)

        // The same photo again: a new version beside the first, the newest listed.
        options.hfovDeg = 80
        let again = try makeFlatPhotoPack(data, options: options, library: library)
        XCTAssertEqual(again.packId, made.packId)
        XCTAssertEqual(again.version, 2)
        XCTAssertEqual(again.hfovSource, "user")
        XCTAssertEqual(findPackDirectories(in: library).map(\.lastPathComponent), ["2"])
        // No half-made pack is left behind.
        XCTAssertEqual(try FileManager.default.contentsOfDirectory(atPath: library.path).filter { $0.hasPrefix(".") }, [])
    }

    func testBackgroundCarriesThePhotoOut() {
        // A photo whose top half is white and bottom half black: straight ahead the background is the photo, far to
        // the side it is the top and bottom colours, and the blur softens the line.
        let w = 64, h = 48
        var rgb = [UInt8](repeating: 0, count: w * h * 3)
        for y in 0..<(h / 2) { for x in 0..<w { for k in 0..<3 { rgb[3 * (y * w + x) + k] = 255 } } }
        let pano = directionBackground(rgb: rgb, width: w, height: h, hfovDeg: 60, panoramaWidth: 512)
        func at(_ x: Int, _ y: Int) -> UInt8 { pano[3 * (y * 512 + x)] }
        XCTAssertGreaterThan(at(256, 64), 250)    // ahead, above the horizon: white
        XCTAssertLessThan(at(256, 192), 5)        // ahead, below: black
        XCTAssertGreaterThan(at(0, 100), 250)     // behind, above: the top colour
        XCTAssertLessThan(at(0, 160), 5)          // behind, below: the bottom colour
        let edge = at(256, 128)
        XCTAssertTrue(edge > 20 && edge < 235, "\(edge)")
    }
}
