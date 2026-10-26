// Binary glTF 2.0 (.glb) meshes as the Window reads them (src/madoverse/pack.cpp loadGlb): triangle primitives of
// every node with a mesh, positions through the node's world transform, TEXCOORD_0 and COLOR_0 (linear, times the
// material's base colour factor), and the first embedded base colour image. Buffers must be inside the file.
import Foundation
import simd

public struct MeshData: Sendable {
    public var positions: [SIMD3<Float>] = []
    public var uvs: [SIMD2<Float>] = []
    public var colours: [SIMD4<Float>] = []   // linear, straight alpha
    public var indices: [UInt32] = []
    public var baseColourImage: Data?          // PNG or JPEG bytes (sRGB)
}

public func loadGlb(_ url: URL) throws -> MeshData {
    let data: Data
    do { data = try Data(contentsOf: url, options: .mappedIfSafe) } catch { throw PackError("\(url.lastPathComponent) を読めません") }
    return try parseGlb(data, name: url.lastPathComponent)
}

private typealias Object = [String: Any]

public func parseGlb(_ data: Data, name: String = "GLB") throws -> MeshData {
    func fail(_ m: String) -> PackError { PackError("\(name): \(m)") }
    func u32(_ o: Int) -> UInt32 { data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: o, as: UInt32.self) }.littleEndian }
    guard data.count >= 20, u32(0) == 0x4654_6C67 else { throw fail("GLBではありません") }
    guard u32(4) == 2 else { throw fail("glTF 2.0 ではありません") }
    guard Int(u32(8)) <= data.count else { throw fail("長さが合いません") }
    // Chunks: JSON first, then an optional BIN.
    var offset = 12
    var json: Data?
    var bin: Data?
    while offset + 8 <= data.count {
        let length = Int(u32(offset)), type = u32(offset + 4)
        let start = offset + 8
        guard length >= 0, start + length <= data.count else { throw fail("チャンクが壊れています") }
        if type == 0x4E4F_534A, json == nil { json = data.subdata(in: start..<start + length) }
        else if type == 0x004E_4942, bin == nil { bin = data.subdata(in: start..<start + length) }
        offset = start + ((length + 3) & ~3)
    }
    guard let jsonData = json, let root = (try? JSONSerialization.jsonObject(with: jsonData)) as? Object else { throw fail("JSONチャンクがありません") }
    let buffers = root["buffers"] as? [Object] ?? []
    let views = root["bufferViews"] as? [Object] ?? []
    let accessors = root["accessors"] as? [Object] ?? []
    let meshes = root["meshes"] as? [Object] ?? []
    let nodes = root["nodes"] as? [Object] ?? []
    let materials = root["materials"] as? [Object] ?? []
    let textures = root["textures"] as? [Object] ?? []
    let images = root["images"] as? [Object] ?? []
    for b in buffers where b["uri"] != nil { throw fail("外部のバッファは使えません") }

    func int(_ v: Any?) -> Int? { (v as? NSNumber)?.intValue }

    func viewBytes(_ index: Int) throws -> (Data, stride: Int) {
        guard index >= 0, index < views.count else { throw fail("bufferView \(index) がありません") }
        let v = views[index]
        guard int(v["buffer"]) == 0, let body = bin else { throw fail("BINチャンクのバッファではありません") }
        let off = int(v["byteOffset"]) ?? 0, len = int(v["byteLength"]) ?? 0
        guard off >= 0, len >= 0, off + len <= body.count else { throw fail("bufferView \(index) がバッファの外です") }
        return (body.subdata(in: off..<off + len), int(v["byteStride"]) ?? 0)
    }

    // Reads an accessor as `width` floats a row, flat (normalised integers scaled to 0..1; a missing 4th is 1).
    func floats(_ index: Int, width: Int) throws -> [Float] {
        guard index >= 0, index < accessors.count else { throw fail("accessor \(index) がありません") }
        let a = accessors[index]
        let count = int(a["count"]) ?? 0
        let type = a["type"] as? String ?? ""
        let components = ["SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4][type] ?? 0
        guard components > 0, count >= 0 else { throw fail("accessor \(index) の型 \(type)") }
        guard a["sparse"] == nil else { throw fail("sparse accessor は使えません") }
        let componentType = int(a["componentType"]) ?? 0
        let size = [5126: 4, 5121: 1, 5123: 2, 5125: 4][componentType] ?? 0
        guard size > 0 else { throw fail("accessor \(index) の componentType \(componentType)") }
        let normalised = (a["normalized"] as? Bool) ?? false
        guard let viewIndex = int(a["bufferView"]) else { return [Float](repeating: 0, count: count * width) }
        let (bytes, stride0) = try viewBytes(viewIndex)
        let base = int(a["byteOffset"]) ?? 0
        let stride = stride0 > 0 ? stride0 : size * components
        guard count == 0 || base + stride * (count - 1) + size * components <= bytes.count else { throw fail("accessor \(index) がbufferViewの外です") }
        var out = [Float](repeating: 0, count: count * width)
        if width == 4 { for i in 0..<count { out[i * 4 + 3] = 1 } }
        bytes.withUnsafeBytes { raw in
            for i in 0..<count {
                for k in 0..<min(components, width) {
                    let o = base + i * stride + k * size
                    let v: Float
                    switch componentType {
                    case 5126: v = Float(bitPattern: raw.loadUnaligned(fromByteOffset: o, as: UInt32.self).littleEndian)
                    case 5121: let x = Float(raw.load(fromByteOffset: o, as: UInt8.self)); v = normalised ? x / 255 : x
                    case 5123: let x = Float(raw.loadUnaligned(fromByteOffset: o, as: UInt16.self).littleEndian); v = normalised ? x / 65535 : x
                    default: let x = Float(raw.loadUnaligned(fromByteOffset: o, as: UInt32.self).littleEndian); v = normalised ? Float(Double(x) / 4_294_967_295) : x
                    }
                    out[i * width + k] = v
                }
            }
        }
        return out
    }

    func indexList(_ index: Int) throws -> [UInt32] {
        guard index >= 0, index < accessors.count else { throw fail("accessor \(index) がありません") }
        let a = accessors[index]
        let count = int(a["count"]) ?? 0
        let componentType = int(a["componentType"]) ?? 0
        let size = [5121: 1, 5123: 2, 5125: 4][componentType] ?? 0
        guard size > 0, (a["type"] as? String) == "SCALAR", let viewIndex = int(a["bufferView"]) else { throw fail("indices accessor \(index)") }
        let (bytes, _) = try viewBytes(viewIndex)
        let base = int(a["byteOffset"]) ?? 0
        guard base + size * count <= bytes.count else { throw fail("indices がbufferViewの外です") }
        return bytes.withUnsafeBytes { raw in
            (0..<count).map { i in
                let o = base + i * size
                switch size {
                case 1: return UInt32(raw.load(fromByteOffset: o, as: UInt8.self))
                case 2: return UInt32(raw.loadUnaligned(fromByteOffset: o, as: UInt16.self).littleEndian)
                default: return raw.loadUnaligned(fromByteOffset: o, as: UInt32.self).littleEndian
                }
            }
        }
    }

    func localMatrix(_ n: Object) -> simd_float4x4 {
        if let m = n["matrix"] as? [NSNumber], m.count == 16 {
            let f = m.map { $0.floatValue }
            return simd_float4x4(columns: (SIMD4(f[0], f[1], f[2], f[3]), SIMD4(f[4], f[5], f[6], f[7]),
                                           SIMD4(f[8], f[9], f[10], f[11]), SIMD4(f[12], f[13], f[14], f[15])))
        }
        var m = matrix_identity_float4x4
        if let s = n["scale"] as? [NSNumber], s.count == 3 {
            m = simd_float4x4(diagonal: SIMD4(s[0].floatValue, s[1].floatValue, s[2].floatValue, 1))
        }
        if let r = n["rotation"] as? [NSNumber], r.count == 4 {
            let q = simd_quatf(ix: r[0].floatValue, iy: r[1].floatValue, iz: r[2].floatValue, r: r[3].floatValue)
            m = simd_float4x4(q) * m
        }
        if let t = n["translation"] as? [NSNumber], t.count == 3 {
            var tm = matrix_identity_float4x4
            tm.columns.3 = SIMD4(t[0].floatValue, t[1].floatValue, t[2].floatValue, 1)
            m = tm * m
        }
        return m
    }

    // World transforms: walk from the roots (nodes nobody lists as a child).
    var parent = [Int?](repeating: nil, count: nodes.count)
    for (i, n) in nodes.enumerated() {
        for c in (n["children"] as? [NSNumber]) ?? [] where c.intValue >= 0 && c.intValue < nodes.count { parent[c.intValue] = i }
    }
    func world(_ i: Int, depth: Int = 0) -> simd_float4x4 {
        guard depth < 64 else { return matrix_identity_float4x4 }
        let local = localMatrix(nodes[i])
        if let p = parent[i] { return world(p, depth: depth + 1) * local }
        return local
    }

    var out = MeshData()
    for (ni, node) in nodes.enumerated() {
        guard let meshIndex = int(node["mesh"]) else { continue }
        guard meshIndex >= 0, meshIndex < meshes.count else { throw fail("mesh \(meshIndex) がありません") }
        let m = world(ni)
        for prim in (meshes[meshIndex]["primitives"] as? [Object]) ?? [] {
            guard (int(prim["mode"]) ?? 4) == 4 else { throw fail("三角形だけが使えます") }
            guard let attrs = prim["attributes"] as? Object, let pos = int(attrs["POSITION"]) else { throw fail("POSITIONがありません") }
            var factor = SIMD4<Float>(1, 1, 1, 1)
            if let mi = int(prim["material"]), mi >= 0, mi < materials.count, let pbr = materials[mi]["pbrMetallicRoughness"] as? Object {
                if let f = pbr["baseColorFactor"] as? [NSNumber], f.count == 4 { factor = SIMD4(f.map { $0.floatValue }) }
                if let tex = pbr["baseColorTexture"] as? Object, let ti = int(tex["index"]), ti >= 0, ti < textures.count,
                   let si = int(textures[ti]["source"]), si >= 0, si < images.count, out.baseColourImage == nil {
                    guard let bv = int(images[si]["bufferView"]) else { throw fail("GLBに埋め込まれていない画像は使えません") }
                    out.baseColourImage = try viewBytes(bv).0
                }
            }
            let p = try floats(pos, width: 3)
            let uv = try int(attrs["TEXCOORD_0"]).map { try floats($0, width: 2) }
            let colour = try int(attrs["COLOR_0"]).map { try floats($0, width: 4) }
            let base = UInt32(out.positions.count)
            let vertexCount = p.count / 3
            out.positions.reserveCapacity(out.positions.count + vertexCount)
            for v in 0..<vertexCount {
                let w = m * SIMD4(p[3 * v], p[3 * v + 1], p[3 * v + 2], 1)
                guard w.x.isFinite, w.y.isFinite, w.z.isFinite else { throw fail("有限でない位置があります") }
                out.positions.append(SIMD3(w.x, w.y, w.z))
                if let uv, 2 * v + 1 < uv.count { out.uvs.append(SIMD2(uv[2 * v], uv[2 * v + 1])) } else { out.uvs.append(.zero) }
                if let colour, 4 * v + 3 < colour.count {
                    out.colours.append(SIMD4(colour[4 * v], colour[4 * v + 1], colour[4 * v + 2], colour[4 * v + 3]) * factor)
                } else { out.colours.append(factor) }
            }
            if let ii = int(prim["indices"]) {
                for k in try indexList(ii) {
                    guard Int(k) < vertexCount else { throw fail("頂点の外を指すindexがあります") }
                    out.indices.append(base + k)
                }
            } else {
                out.indices.append(contentsOf: (0..<UInt32(vertexCount)).map { base + $0 })
            }
        }
    }
    guard !out.indices.isEmpty else { throw fail("三角形がありません") }
    return out
}
