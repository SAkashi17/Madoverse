// Packs, GLB meshes, images and the built scene (SPEC 6.1-6.10): the rain pack's own manifest, what the iPad leaves
// out, paths that leave the pack, and a small pack written here (PNG images and a GLB) built into W.
import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers
import XCTest
import simd
@testable import MadoverseWindowKit

func fixture(_ name: String) throws -> Data {
    let url = try XCTUnwrap(Bundle.module.url(forResource: "Fixtures/\(name)", withExtension: nil))
    return try Data(contentsOf: url)
}

func temporaryDirectory() throws -> URL {
    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("madoverse-window-\(UUID().uuidString)")
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    return dir
}

func manifest(_ edit: (inout [String: Any]) -> Void) throws -> Data {
    var root = try XCTUnwrap(JSONSerialization.jsonObject(with: try fixture("manifest.json")) as? [String: Any])
    edit(&root)
    return try JSONSerialization.data(withJSONObject: root)
}

/// A PNG of w x h pixels, RGBA, straight alpha, from a function of the pixel.
func writePNG(_ url: URL, width w: Int, height h: Int, alpha: Bool = true, _ pixel: (Int, Int) -> (UInt8, UInt8, UInt8, UInt8)) throws {
    var bytes = [UInt8](repeating: 0, count: w * h * 4)
    for y in 0..<h { for x in 0..<w {
        let p = pixel(x, y)
        bytes.replaceSubrange((y * w + x) * 4..<(y * w + x) * 4 + 4, with: [p.0, p.1, p.2, p.3])
    } }
    let provider = try XCTUnwrap(CGDataProvider(data: Data(bytes) as CFData))
    let info: CGImageAlphaInfo = alpha ? .last : .noneSkipLast
    let image = try XCTUnwrap(CGImage(width: w, height: h, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: w * 4,
                                      space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGBitmapInfo(rawValue: info.rawValue),
                                      provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent))
    let dest = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
    CGImageDestinationAddImage(dest, image, nil)
    XCTAssertTrue(CGImageDestinationFinalize(dest))
}

/// A GLB with one triangle under a translated node: positions, COLOR_0 and indices.
func makeGlb(translation: SIMD3<Float> = SIMD3(0, 0, -0.5)) -> Data {
    var bin = Data()
    func put<T>(_ values: [T]) { values.withUnsafeBytes { bin.append(contentsOf: $0) } }
    put([Float(-0.1), -0.1, 0, 0.1, -0.1, 0, 0, 0.1, 0])                // 36 bytes
    put([Float(1), 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0.5])                    // 48 bytes
    put([UInt16(0), 1, 2, 0])                                            // 8 bytes (padded)
    let json: [String: Any] = [
        "asset": ["version": "2.0"],
        "buffers": [["byteLength": bin.count]],
        "bufferViews": [["buffer": 0, "byteOffset": 0, "byteLength": 36], ["buffer": 0, "byteOffset": 36, "byteLength": 48],
                        ["buffer": 0, "byteOffset": 84, "byteLength": 6]],
        "accessors": [["bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"],
                      ["bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC4"],
                      ["bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR"]],
        "meshes": [["primitives": [["attributes": ["POSITION": 0, "COLOR_0": 1], "indices": 2]]]],
        "nodes": [["children": [1]], ["mesh": 0, "translation": [translation.x, translation.y, translation.z]]],
        "scenes": [["nodes": [0]]], "scene": 0,
    ]
    var j = try! JSONSerialization.data(withJSONObject: json)
    while j.count % 4 != 0 { j.append(0x20) }
    var out = Data()
    func u32(_ v: UInt32) { withUnsafeBytes(of: v.littleEndian) { out.append(contentsOf: $0) } }
    u32(0x4654_6C67); u32(2); u32(UInt32(12 + 8 + j.count + 8 + bin.count))
    u32(UInt32(j.count)); u32(0x4E4F_534A); out.append(j)
    u32(UInt32(bin.count)); u32(0x004E_4942); out.append(bin)
    return out
}

final class PackTests: XCTestCase {
    func testRainPackReads() throws {
        let p = try WindowPack.parse(manifest: try fixture("manifest.json"), directory: URL(fileURLWithPath: "/x"))
        XCTAssertEqual(p.id, "door_rain")
        XCTAssertEqual(p.title, "雨の山里")
        XCTAssertEqual(p.experience, "window")
        XCTAssertTrue(p.showable, "\(p.unsupported)")
        XCTAssertNil(p.eyeZMode)
        XCTAssertEqual(p.nodes.map(\.id), ["sky", "far", "railing", "plants"])
        XCTAssertEqual(p.nodes[0].geometry, .background)
        XCTAssertFalse(p.nodes[1].opaque)
        XCTAssertTrue(p.nodes[2].opaque)
        XCTAssertEqual(p.motionFile, "motion.json")
        XCTAssertEqual(p.soundFile, "sound.json")
        XCTAssertEqual(p.asset("far")?.alpha, "straight")
        // T_W_S tilts the scene 4 degrees about +x: the far plate's centre drops below the eye's level.
        XCTAssertEqual(p.scale, 1, accuracy: 1e-9)
        let w = p.toWorld(SIMD3(0, 0, -1500))
        XCTAssertEqual(w.y, -1500 * 0.06975647374, accuracy: 1e-6)
        let back = p.worldToSource * simd_normalize(w)
        XCTAssertEqual(back.x, 0, accuracy: 1e-9)
        XCTAssertEqual(back.y, 0, accuracy: 1e-9)
        XCTAssertEqual(back.z, -1, accuracy: 1e-9)
    }

    func testWhatTheIPadLeavesOut() throws {
        let stereo = try WindowPack.parse(manifest: try manifest { $0["experience"] = ["mode": "stereo", "game_file": "trick.json"] }, directory: URL(fileURLWithPath: "/x"))
        XCTAssertFalse(stereo.showable)
        XCTAssertTrue(stereo.unsupported[0].contains("立体視"))
        let video = try WindowPack.parse(manifest: try manifest {
            var assets = $0["assets"] as! [[String: Any]]
            assets[1]["kind"] = "video"
            $0["assets"] = assets
        }, directory: URL(fileURLWithPath: "/x"))
        XCTAssertFalse(video.showable)
        XCTAssertTrue(video.unsupported.contains { $0.contains("動画") })
        let meshFile = try WindowPack.parse(manifest: try manifest {
            var nodes = $0["nodes"] as! [[String: Any]]
            nodes[2]["mesh"] = "meshes/railing.mesh"
            $0["nodes"] = nodes
        }, directory: URL(fileURLWithPath: "/x"))
        XCTAssertFalse(meshFile.showable)
    }

    func testBadManifestsAreRefused() throws {
        let dir = URL(fileURLWithPath: "/x")
        for edit: (inout [String: Any]) -> Void in [
            { $0["schema_version"] = 5 },
            { var a = $0["assets"] as! [[String: Any]]; a[0]["path"] = "../sky.png"; $0["assets"] = a },
            { var a = $0["assets"] as! [[String: Any]]; a[0]["path"] = "/etc/sky.png"; $0["assets"] = a },
            { $0["T_W_S"] = [[2, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]] },
            { $0["T_W_S"] = [[-1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]] },
            { var n = $0["nodes"] as! [[String: Any]]; n[1]["asset_id"] = "nothing"; $0["nodes"] = n },
            { var n = $0["nodes"] as! [[String: Any]]; n.append(n[0]); n[4]["id"] = "sky2"; $0["nodes"] = n },
            { var n = $0["nodes"] as! [[String: Any]]; n[1]["corners_m"] = ["bottom_left": [0, 0, -1], "bottom_right": [1, 0, -1], "top_left": [0.5, 1, -1]]; $0["nodes"] = n },
        ] {
            XCTAssertThrowsError(try WindowPack.parse(manifest: try manifest(edit), directory: dir))
        }
    }

    func testFindsTheNewestVersions() throws {
        let root = try temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: root) }
        for path in ["door_rain/1", "door_rain/2", "loose", "empty/1"] {
            try FileManager.default.createDirectory(at: root.appendingPathComponent(path), withIntermediateDirectories: true)
        }
        for path in ["door_rain/1", "door_rain/2", "loose"] {
            try Data("{}".utf8).write(to: root.appendingPathComponent(path).appendingPathComponent("manifest.json"))
        }
        XCTAssertEqual(findPackDirectories(in: root).map { $0.pathComponents.suffix(2).joined(separator: "/") }, ["door_rain/2", "\(root.lastPathComponent)/loose"])
    }

    func testGlbReadsNodesColoursAndIndices() throws {
        let m = try parseGlb(makeGlb())
        XCTAssertEqual(m.positions.count, 3)
        XCTAssertEqual(m.positions[2], SIMD3(0, 0.1, -0.5))
        XCTAssertEqual(m.colours[2], SIMD4(0, 0, 1, 0.5))
        XCTAssertEqual(m.indices, [0, 1, 2])
        XCTAssertThrowsError(try parseGlb(Data(repeating: 0, count: 40)))
        var broken = makeGlb()
        broken[12] = 0xFF  // the JSON chunk's length past the end
        XCTAssertThrowsError(try parseGlb(broken))
    }

    func testImagesBecomeLinearPremultiplied() throws {
        let dir = try temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: dir) }
        let url = dir.appendingPathComponent("a.png")
        try writePNG(url, width: 4, height: 2) { x, y in
            y == 0 ? (188, 188, 188, x == 0 ? 128 : 255) : (UInt8(x * 60), 0, 255, x == 3 ? 0 : 255)
        }
        let straight = try loadLinearImage(url, alpha: .straight)
        XCTAssertEqual(straight.width, 4)
        XCTAssertEqual(straight.height, 2)
        // sRGB 188 is linear 0.5029; times alpha 0.502 is 0.2524, which codes as sRGB 137 or 138.
        XCTAssertTrue((137...138).contains(straight.rgba[0]), "\(straight.rgba[0])")
        XCTAssertEqual(straight.rgba[3], 128)
        XCTAssertEqual(straight.rgba[4], 188)        // opaque: as it was
        XCTAssertEqual(Array(straight.rgba[(4 + 3) * 4..<(4 + 3) * 4 + 4]), [0, 0, 0, 0])  // fully transparent
        XCTAssertEqual(straight.rgba[4 * 4 + 2], 255) // row 1 (the image's second row) follows row 0
        let opaque = try loadLinearImage(url, alpha: .none)
        XCTAssertEqual(opaque.rgba[0], 188)           // alpha ignored
        XCTAssertEqual(opaque.rgba[3], 255)
    }

    func testASmallPackBuildsIntoW() throws {
        let dir = try temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: dir) }
        try FileManager.default.createDirectory(at: dir.appendingPathComponent("media"), withIntermediateDirectories: true)
        try FileManager.default.createDirectory(at: dir.appendingPathComponent("meshes"), withIntermediateDirectories: true)
        try writePNG(dir.appendingPathComponent("media/sky.png"), width: 8, height: 4, alpha: false) { _, _ in (90, 120, 200, 255) }
        try writePNG(dir.appendingPathComponent("media/far.png"), width: 8, height: 4) { _, y in (40, 120, 40, y == 0 ? 0 : 255) }
        try makeGlb().write(to: dir.appendingPathComponent("meshes/railing.glb"))
        try makeGlb(translation: SIMD3(0, 0, -0.3)).write(to: dir.appendingPathComponent("meshes/plants.glb"))
        for name in ["motion.json", "sound.json"] { try fixture(name).write(to: dir.appendingPathComponent(name)) }
        try Data().write(to: dir.appendingPathComponent("rain.wav"))
        try (try manifest { _ in }).write(to: dir.appendingPathComponent("manifest.json"))
        let pack = try WindowPack.load(directory: dir)
        let scene = try buildScene(pack)
        XCTAssertEqual(scene.nodes.map(\.kind), [.background, .plane, .mesh, .mesh])
        XCTAssertEqual(scene.textures.count, 2)
        XCTAssertTrue(scene.textures[0].wrapU)
        XCTAssertFalse(scene.textures[1].wrapU)
        // The far plate's bottom-left corner went through T_W_S; v = 1 is the image's bottom row.
        let far = scene.nodes[1]
        let bl = pack.toWorld(SIMD3(-1258.649447, -628.5161033, -1534.997652))
        XCTAssertEqual(SIMD3<Double>(far.vertices[0].position).x, bl.x, accuracy: 1e-3)
        XCTAssertEqual(SIMD3<Double>(far.vertices[0].position).y, bl.y, accuracy: 1e-3)
        XCTAssertEqual(far.vertices[0].uv, SIMD2(0, 1))
        XCTAssertEqual(far.vertices[2].uv, SIMD2(0, 0))
        XCTAssertNotNil(scene.motion?.glassDrops)
        XCTAssertEqual(scene.sound?.beds.first?.id, "rain_bed")
        XCTAssertTrue(scene.notes.isEmpty, "\(scene.notes)")
        // The nearest mesh is 0.3 m behind an iPad's window: the eye's depth is tracked.
        let window = Surface.centred(width: 0.227, height: 0.158)
        let eyes = EyeBox(min: SIMD3(-0.3, -0.25, 0.2), max: SIMD3(0.3, 0.25, 0.8))
        let z = chooseZMode(scene, window: window, eyes: eyes)
        XCTAssertEqual(z.mode, .tracked)
        XCTAssertEqual(z.distance ?? 0, 0.3, accuracy: 0.02)
    }
}
