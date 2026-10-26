// A pack turned into what the renderer draws (src/madoverse/scene.cpp prepareScene): every node's vertices already in
// W (through T_W_S), images in linear premultiplied light, the direction background's W -> S rotation, the motion and
// the sound. Built off the main thread; the renderer only uploads.
import Foundation
import simd

public enum SceneNodeKind: Sendable {
    case background, plane, mesh
}

public struct SceneNode: Sendable {
    public var id: String
    public var kind: SceneNodeKind
    public var opaque: Bool
    public var vertices: [SceneVertex] = []
    public var indices: [UInt32] = []
    public var texture: String?            // an id in BuiltScene.textures
    public var centroid = SIMD3<Double>(0, 0, 0)
    public var worldToSource = matrix_identity_double3x3
}

public struct SceneTexture: Sendable {
    public var id: String
    public var image: LinearImage
    public var wrapU: Bool                 // equirectangular: repeats around the azimuth
}

public struct BuiltScene: Sendable {
    public var pack: WindowPack
    public var nodes: [SceneNode]
    public var textures: [SceneTexture]
    public var motion: MotionSpec?
    public var sound: SoundSpec?
    public var motionOrigin: SIMD3<Double>  // the pack's S origin in W: particles are placed around it and face it
    public var notes: [String]              // what the iPad leaves out of this pack (effects, sounds)
}

public func buildScene(_ pack: WindowPack, images: Bool = true) throws -> BuiltScene {
    guard pack.showable else { throw PackError(pack.unsupported.joined(separator: "、")) }
    var textures: [SceneTexture] = []
    var notes: [String] = []
    func imageTexture(_ a: PackAsset) throws -> String {
        let id = "image:\(a.id)"
        if !textures.contains(where: { $0.id == id }) {
            let image = images ? try loadLinearImage(pack.file(a.path), transfer: a.transfer, alpha: ImageAlpha(rawValue: a.alpha) ?? .none)
                : LinearImage(width: 1, height: 1, rgba: [255, 255, 255, 255])
            textures.append(SceneTexture(id: id, image: image, wrapU: a.projection == "equirectangular_360x180"))
        }
        return id
    }
    var nodes: [SceneNode] = []
    let white = SIMD4<Float>(1, 1, 1, 1)
    for n in pack.nodes {
        var out = SceneNode(id: n.id, kind: .mesh, opaque: n.opaque)
        switch n.geometry {
        case .background:
            out.kind = .background
            out.worldToSource = pack.worldToSource
            out.texture = try imageTexture(pack.asset(n.assetId!)!)
            nodes.append(out)
            continue
        case let .plane(bl, br, tl, r):
            out.kind = .plane
            let tr = br + (tl - bl)
            func v(_ p: SIMD3<Double>, _ u: Double, _ w: Double) -> SceneVertex {
                SceneVertex(position: SIMD3<Float>(pack.toWorld(p)), uv: SIMD2(Float(u), Float(w)), colour: white)
            }
            out.vertices = [v(bl, r.x, r.w), v(br, r.z, r.w), v(tl, r.x, r.y), v(tr, r.z, r.y)]
            out.indices = [0, 1, 3, 0, 3, 2]
            out.texture = try imageTexture(pack.asset(n.assetId!)!)
        case let .mesh(path):
            let m = try loadGlb(pack.file(path))
            out.vertices.reserveCapacity(m.positions.count)
            for i in m.positions.indices {
                out.vertices.append(SceneVertex(position: SIMD3<Float>(pack.toWorld(SIMD3<Double>(m.positions[i]))), uv: m.uvs[i], colour: m.colours[i]))
            }
            out.indices = m.indices
            if let bytes = m.baseColourImage {
                let id = "glb:\(n.id)"
                let image = images ? try loadLinearImage(data: bytes, name: "\(path) の画像") : LinearImage(width: 1, height: 1, rgba: [255, 255, 255, 255])
                textures.append(SceneTexture(id: id, image: image, wrapU: false))
                out.texture = id
            }
        }
        var sum = SIMD3<Double>(0, 0, 0)
        for v in out.vertices { sum += SIMD3<Double>(v.position) }
        out.centroid = sum / Double(max(out.vertices.count, 1))
        nodes.append(out)
    }
    var motion: MotionSpec?
    if let f = pack.motionFile {
        let m = try parseMotion(try Data(contentsOf: pack.file(f)))
        if !m.notDrawn.isEmpty { notes.append("iPadではまだ描かない動き：" + m.notDrawn.joined(separator: "、")) }
        motion = m
    }
    var sound: SoundSpec?
    if let f = pack.soundFile {
        let s = try parseSound(try Data(contentsOf: pack.file(f)))
        for bed in s.beds where pack.asset(bed.assetId)?.kind != "audio" { throw PackError("sound.json: \(bed.id) の資産 \(bed.assetId) が音ではありません") }
        if !s.notPlayed.isEmpty { notes.append("iPadではまだ鳴らさない音：" + s.notPlayed.joined(separator: "、")) }
        sound = s
    }
    return BuiltScene(pack: pack, nodes: nodes, textures: textures, motion: motion, sound: sound, motionOrigin: pack.toWorld(.zero), notes: notes)
}

/// The z rule for a scene seen through `window`: the pack's eye_z_mode, else from its nearest visible geometry.
public func chooseZMode(_ scene: BuiltScene, window: Surface, eyes: EyeBox) -> (mode: ZAxisMode, distance: Double?) {
    if let m = scene.pack.eyeZMode { return (m, nil) }
    var box = eyes
    if let v = scene.pack.supportedEyeVolume {
        let both = eyes.intersect(v)
        box = both.isEmpty ? v : both
    }
    var best = Double.infinity
    for n in scene.nodes where n.kind != .background {
        best = nearestVisibleDepth(positions: n.vertices.map(\.position), indices: n.indices, window: window, eyes: box, limit: best)
    }
    return (zModeForDistance(best), best.isFinite ? best : nil)
}
