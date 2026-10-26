// A window-mode scene pack as the iPad reads it (docs/madoverse/pack-format.md, SPEC 6.1-6.10): the manifest's
// placement (T_W_S), assets and nodes, the motion and sound files. The Window's parser (src/madoverse/pack.cpp) is
// the reference; this one reads the same files and says, in `unsupported`, what the iPad does not draw yet (videos,
// masks, dynamic regions, .mesh files), so the library can show why a pack is left out instead of drawing it wrong.
import Foundation
import simd

public struct PackError: Error, CustomStringConvertible, Equatable {
    public let message: String
    public init(_ message: String) { self.message = message }
    public var description: String { message }
}

public enum ZAxisMode: String, Sendable, CaseIterable {
    case fixed, smoothed, tracked
}

/// A box of eye positions in W (metres).
public struct EyeBox: Sendable, Equatable {
    public var min: SIMD3<Double>
    public var max: SIMD3<Double>
    public init(min: SIMD3<Double>, max: SIMD3<Double>) {
        self.min = min
        self.max = max
    }
    public var isEmpty: Bool { any(max .< min) }
    public func intersect(_ o: EyeBox) -> EyeBox { EyeBox(min: simd_max(min, o.min), max: simd_min(max, o.max)) }
    public var centre: SIMD3<Double> { (min + max) * 0.5 }
}

public struct PackAsset: Sendable, Equatable {
    public var id: String
    public var kind: String          // image, video, audio
    public var path: String          // relative to the pack's directory
    public var projection: String    // "" (planar) or equirectangular_360x180
    public var transfer: String      // srgb or linear
    public var alpha: String         // none, straight or premultiplied
}

public enum NodeGeometry: Sendable, Equatable {
    case background
    /// bottom_left, bottom_right, top_left in S; uv_rect u0 v0 u1 v1 (v = 0 at the image's top row).
    case plane(bottomLeft: SIMD3<Double>, bottomRight: SIMD3<Double>, topLeft: SIMD3<Double>, uvRect: SIMD4<Double>)
    case mesh(path: String)
}

public struct PackNode: Sendable, Equatable {
    public var id: String
    public var geometry: NodeGeometry
    public var assetId: String?
    public var opaque: Bool
}

public struct WindowPack: Sendable {
    public var directory: URL
    public var schemaVersion: Int
    public var id: String
    public var version: Int
    public var title: String
    public var representation: String
    public var depthLevel: String
    public var experience: String      // window or stereo (v2 and v3 are window packs)
    public var eyeZMode: ZAxisMode?
    public var tws: simd_double4x4     // S -> W: uniform scale times a rotation, plus a translation
    public var scale: Double
    public var supportedEyeVolume: EyeBox?
    public var assets: [PackAsset]
    public var nodes: [PackNode]
    public var motionFile: String?
    public var soundFile: String?
    /// Why the iPad cannot show this pack as the Window would (empty: it can).
    public var unsupported: [String]

    public func asset(_ id: String) -> PackAsset? { assets.first { $0.id == id } }
    public func file(_ relative: String) -> URL { directory.appendingPathComponent(relative) }
    public func toWorld(_ s: SIMD3<Double>) -> SIMD3<Double> {
        let w = tws * SIMD4(s, 1)
        return SIMD3(w.x, w.y, w.z)
    }
    /// W direction -> S direction (rotation only), for the direction background.
    public var worldToSource: simd_double3x3 {
        let r = simd_double3x3(SIMD3(tws.columns.0.x, tws.columns.0.y, tws.columns.0.z) / scale,
                               SIMD3(tws.columns.1.x, tws.columns.1.y, tws.columns.1.z) / scale,
                               SIMD3(tws.columns.2.x, tws.columns.2.y, tws.columns.2.z) / scale)
        return r.transpose
    }
    public var showable: Bool { unsupported.isEmpty }
}

// MARK: - parsing

private typealias Object = [String: Any]

private func bad(_ where_: String, _ message: String) -> PackError { PackError("\(where_): \(message)") }

private func string(_ o: Object, _ key: String, _ where_: String) throws -> String {
    guard let v = o[key] else { throw bad(where_, "\(key) がありません") }
    guard let s = v as? String else { throw bad("\(where_).\(key)", "文字列ではありません") }
    return s
}

private func number(_ v: Any?, _ where_: String) throws -> Double {
    // JSONSerialization gives NSNumber; a Bool is an NSNumber too, so check its type.
    guard let n = v as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID() else { throw bad(where_, "数ではありません") }
    let d = n.doubleValue
    guard d.isFinite else { throw bad(where_, "有限の数ではありません") }
    return d
}

private func vec3(_ v: Any?, _ where_: String) throws -> SIMD3<Double> {
    guard let a = v as? [Any], a.count == 3 else { throw bad(where_, "3つの数の配列ではありません") }
    return SIMD3(try number(a[0], where_), try number(a[1], where_), try number(a[2], where_))
}

private func flag(_ v: Any?, _ where_: String) throws -> Bool {
    guard let n = v as? NSNumber, CFGetTypeID(n) == CFBooleanGetTypeID() else { throw bad(where_, "真偽値ではありません") }
    return n.boolValue
}

/// A path inside the pack: relative, without "..", no backslashes.
func relativePath(_ v: Any?, _ where_: String) throws -> String {
    guard let s = v as? String, !s.isEmpty else { throw bad(where_, "パスではありません") }
    let parts = s.split(separator: "/", omittingEmptySubsequences: false)
    if s.hasPrefix("/") || s.contains("\\") || parts.contains("..") || parts.contains("") {
        throw bad(where_, "パック外を指すパス \(s)")
    }
    return s
}

private func identifier(_ v: Any?, _ where_: String) throws -> String {
    guard let s = v as? String, !s.isEmpty, s.count <= 64,
          s.unicodeScalars.allSatisfy({ CharacterSet.alphanumerics.contains($0) && $0.isASCII || "_-.".unicodeScalars.contains($0) })
    else { throw bad(where_, "識別子ではありません") }
    return s
}

extension WindowPack {
    /// Reads `manifest.json` in `directory` (a pack's version directory).
    public static func load(directory: URL) throws -> WindowPack {
        let url = directory.appendingPathComponent("manifest.json")
        let data: Data
        do { data = try Data(contentsOf: url) } catch { throw PackError("manifest.json を読めません") }
        return try parse(manifest: data, directory: directory)
    }

    public static func parse(manifest data: Data, directory: URL) throws -> WindowPack {
        guard data.count <= 4 << 20 else { throw PackError("manifest.json が大きすぎます") }
        let any: Any
        do { any = try JSONSerialization.jsonObject(with: data) } catch { throw PackError("manifest.json がJSONではありません") }
        guard let root = any as? Object else { throw PackError("manifest.json がオブジェクトではありません") }
        let schema = Int(try number(root["schema_version"], "schema_version"))
        guard (2...4).contains(schema) else { throw bad("schema_version", "2から4のどれかではありません（\(schema)）") }
        var unsupported: [String] = []

        let id = try identifier(root["id"], "id")
        let version = Int(try number(root["version"], "version"))
        let title = (root["title"] as? String) ?? id
        let representation = try string(root, "representation", "manifest")
        let depthLevel = (root["depth_level"] as? String) ?? ""
        if let units = root["world_units"] as? String, units != "meters" { throw bad("world_units", "meters ではありません") }

        var experience = "window"
        if let e = root["experience"] {
            guard schema == 4, let o = e as? Object else { throw bad("experience", "v4のオブジェクトだけです") }
            experience = try string(o, "mode", "experience")
            guard experience == "window" || experience == "stereo" else { throw bad("experience.mode", "window か stereo ではありません") }
        }
        if experience == "stereo" { unsupported.append("立体視モードのパックです") }

        var eyeZMode: ZAxisMode?
        if let v = root["eye_z_mode"] {
            guard let s = v as? String, let m = ZAxisMode(rawValue: s) else { throw bad("eye_z_mode", "fixed・smoothed・tracked のどれかではありません") }
            eyeZMode = m
        }

        // T_W_S: rows of a 4x4, uniform scale times a proper rotation, plus a translation.
        var tws = matrix_identity_double4x4
        var scale = 1.0
        if let t = root["T_W_S"] {
            guard let rows = t as? [Any], rows.count == 4 else { throw bad("T_W_S", "4行ではありません") }
            var r: [SIMD4<Double>] = []
            for (i, row) in rows.enumerated() {
                guard let a = row as? [Any], a.count == 4 else { throw bad("T_W_S[\(i)]", "4列ではありません") }
                r.append(SIMD4(try number(a[0], "T_W_S"), try number(a[1], "T_W_S"), try number(a[2], "T_W_S"), try number(a[3], "T_W_S")))
            }
            guard r[3] == SIMD4(0, 0, 0, 1) else { throw bad("T_W_S", "最後の行が 0 0 0 1 ではありません") }
            tws = simd_double4x4(rows: r)
            let c0 = SIMD3(tws.columns.0.x, tws.columns.0.y, tws.columns.0.z)
            let c1 = SIMD3(tws.columns.1.x, tws.columns.1.y, tws.columns.1.z)
            let c2 = SIMD3(tws.columns.2.x, tws.columns.2.y, tws.columns.2.z)
            scale = simd_length(c0)
            guard scale > 1e-9 else { throw bad("T_W_S", "大きさが0です") }
            for c in [c1, c2] where abs(simd_length(c) / scale - 1) > 1e-6 { throw bad("T_W_S", "大きさが一様ではありません") }
            let s2 = scale * scale
            guard abs(simd_dot(c0, c1)) / s2 < 1e-6, abs(simd_dot(c0, c2)) / s2 < 1e-6, abs(simd_dot(c1, c2)) / s2 < 1e-6 else {
                throw bad("T_W_S", "回転ではありません")
            }
            guard simd_dot(simd_cross(c0, c1), c2) > 0 else { throw bad("T_W_S", "鏡映です") }
        }

        var eyeVolume: EyeBox?
        if let v = root["supported_eye_volume"] as? Object {
            let box = EyeBox(min: try vec3(v["min_m"], "supported_eye_volume.min_m"), max: try vec3(v["max_m"], "supported_eye_volume.max_m"))
            if !box.isEmpty { eyeVolume = box }
        }

        // Assets.
        guard let assetList = root["assets"] as? [Any] else { throw bad("assets", "配列ではありません") }
        var assets: [PackAsset] = []
        for (i, a) in assetList.enumerated() {
            let w = "assets[\(i)]"
            guard let o = a as? Object else { throw bad(w, "オブジェクトではありません") }
            let asset = PackAsset(id: try identifier(o["id"], "\(w).id"), kind: try string(o, "kind", w), path: try relativePath(o["path"], "\(w).path"),
                                  projection: (o["projection"] as? String) ?? "", transfer: (o["transfer"] as? String) ?? "srgb",
                                  alpha: (o["alpha"] as? String) ?? "none")
            guard ["image", "video", "audio"].contains(asset.kind) else { throw bad("\(w).kind", "image・video・audio のどれかではありません") }
            guard ["srgb", "linear"].contains(asset.transfer) else { throw bad("\(w).transfer", "srgb か linear ではありません") }
            guard ["none", "straight", "premultiplied"].contains(asset.alpha) else { throw bad("\(w).alpha", "none・straight・premultiplied のどれかではありません") }
            if assets.contains(where: { $0.id == asset.id }) { throw bad("\(w).id", "同じidが2つあります") }
            assets.append(asset)
        }
        let assetById = Dictionary(uniqueKeysWithValues: assets.map { ($0.id, $0) })

        // Nodes.
        guard let nodeList = root["nodes"] as? [Any], !nodeList.isEmpty else { throw bad("nodes", "空でない配列ではありません") }
        var nodes: [PackNode] = []
        var backgrounds = 0
        for (i, n) in nodeList.enumerated() {
            let w = "nodes[\(i)]"
            guard let o = n as? Object else { throw bad(w, "オブジェクトではありません") }
            let nodeId = try identifier(o["id"], "\(w).id")
            if nodes.contains(where: { $0.id == nodeId }) { throw bad("\(w).id", "同じidが2つあります") }
            let geometryName = try string(o, "geometry", w)
            let assetId = try o["asset_id"].map { try identifier($0, "\(w).asset_id") }
            let opaque = try o["opaque"].map { try flag($0, "\(w).opaque") } ?? true
            if let a = assetId, assetById[a] == nil { throw bad("\(w).asset_id", "知らない資産 \(a)") }
            for key in ["dynamic_asset_id", "matte_asset_id", "dynamic_mask", "alpha_mask"] where o[key] != nil {
                unsupported.append("\(nodeId) の \(key) はiPadではまだ描けません")
            }
            if let space = o["uv_space"] as? String, space == "video" { unsupported.append("\(nodeId) は動画の座標（uv_space video）です") }
            if let a = assetId, let asset = assetById[a] {
                if asset.kind == "video" { unsupported.append("\(nodeId) は動画です（iPadではまだ再生できません）") }
                if asset.kind == "audio" { throw bad("\(w).asset_id", "音の資産は描けません") }
            }
            let geometry: NodeGeometry
            switch geometryName {
            case "infinite_direction_background":
                backgrounds += 1
                guard let a = assetId, let asset = assetById[a] else { throw bad(w, "背景に asset_id がありません") }
                guard asset.projection == "equirectangular_360x180" else { throw bad(w, "背景は equirectangular_360x180 の資産です") }
                geometry = .background
            case "plane":
                guard let c = o["corners_m"] as? Object else { throw bad(w, "corners_m がありません") }
                let bl = try vec3(c["bottom_left"], "\(w).corners_m.bottom_left")
                let br = try vec3(c["bottom_right"], "\(w).corners_m.bottom_right")
                let tl = try vec3(c["top_left"], "\(w).corners_m.top_left")
                let r = br - bl, u = tl - bl
                guard simd_length(r) > 1e-6, simd_length(u) > 1e-6 else { throw bad("\(w).corners_m", "面がつぶれています") }
                guard abs(simd_dot(r, u)) <= 1e-3 * simd_length(r) * simd_length(u) else { throw bad("\(w).corners_m", "長方形ではありません") }
                var uv = SIMD4<Double>(0, 0, 1, 1)
                if let v = o["uv_rect"] {
                    guard let a = v as? [Any], a.count == 4 else { throw bad("\(w).uv_rect", "4つの数ではありません") }
                    uv = SIMD4(try number(a[0], "uv_rect"), try number(a[1], "uv_rect"), try number(a[2], "uv_rect"), try number(a[3], "uv_rect"))
                }
                guard assetId != nil else { throw bad(w, "面に asset_id がありません") }
                geometry = .plane(bottomLeft: bl, bottomRight: br, topLeft: tl, uvRect: uv)
            case "mesh":
                let path = try relativePath(o["mesh"], "\(w).mesh")
                if !path.hasSuffix(".glb") { unsupported.append("\(nodeId) の \(path) はiPadではまだ読めません（GLBだけ）") }
                if assetId != nil { unsupported.append("\(nodeId) は画像を貼るメッシュです（iPadではまだ）") }
                geometry = .mesh(path: path)
            default:
                throw bad("\(w).geometry", "plane・mesh・infinite_direction_background のどれかではありません")
            }
            nodes.append(PackNode(id: nodeId, geometry: geometry, assetId: assetId, opaque: opaque))
        }
        guard backgrounds <= 1 else { throw bad("nodes", "背景は1つまでです") }

        let motionFile = try root["motion_file"].map { try relativePath($0, "motion_file") }
        let soundFile = try root["sound_file"].map { try relativePath($0, "sound_file") }
        return WindowPack(directory: directory, schemaVersion: schema, id: id, version: version, title: title, representation: representation,
                          depthLevel: depthLevel, experience: experience, eyeZMode: eyeZMode, tws: tws, scale: scale, supportedEyeVolume: eyeVolume,
                          assets: assets, nodes: nodes, motionFile: motionFile, soundFile: soundFile, unsupported: unsupported)
    }
}

/// The pack directories under a library root: `<root>/<id>/<version>/manifest.json` (the newest version of each id),
/// or a version directory placed directly (`<root>/<name>/manifest.json`).
public func findPackDirectories(in root: URL) -> [URL] {
    let fm = FileManager.default
    guard let names = try? fm.contentsOfDirectory(at: root, includingPropertiesForKeys: [.isDirectoryKey], options: [.skipsHiddenFiles]) else { return [] }
    var out: [URL] = []
    for dir in names.sorted(by: { $0.lastPathComponent < $1.lastPathComponent }) {
        guard (try? dir.resourceValues(forKeys: [.isDirectoryKey]))?.isDirectory == true else { continue }
        if fm.fileExists(atPath: dir.appendingPathComponent("manifest.json").path) {
            out.append(dir)
            continue
        }
        let versions = ((try? fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil, options: [.skipsHiddenFiles])) ?? [])
            .filter { Int($0.lastPathComponent) != nil && fm.fileExists(atPath: $0.appendingPathComponent("manifest.json").path) }
            .sorted { Int($0.lastPathComponent)! < Int($1.lastPathComponent)! }
        if let newest = versions.last { out.append(newest) }
    }
    return out
}
