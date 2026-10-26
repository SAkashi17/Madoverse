// The window projection (SPEC 8.2, 8.3; src/madoverse/geometry.cpp makeWindowProjection): the eye looks through the
// screen rectangle, whose axes come from its corners (never from the eye), with the near plane on the screen so
// nothing in front of the glass is drawn. On the iPad W is the screen's own frame as it is displayed: origin at the
// screen's centre, +x to the right, +y up, +z towards the viewer, metres. Metal's clip space with reversed depth
// (1 at the near plane, 0 at infinity), so the far plate 1.5 km away keeps its precision.
import Foundation
import simd

public struct Surface: Sendable, Equatable {
    public var a: SIMD3<Double>   // bottom-left
    public var b: SIMD3<Double>   // bottom-right
    public var c: SIMD3<Double>   // top-left
    public init(a: SIMD3<Double>, b: SIMD3<Double>, c: SIMD3<Double>) {
        self.a = a
        self.b = b
        self.c = c
    }
    /// A screen of width x height metres centred on the origin of W, facing +z.
    public static func centred(width: Double, height: Double) -> Surface {
        Surface(a: SIMD3(-width / 2, -height / 2, 0), b: SIMD3(width / 2, -height / 2, 0), c: SIMD3(-width / 2, height / 2, 0))
    }
    public var right: SIMD3<Double> { simd_normalize(b - a) }
    public var up: SIMD3<Double> { simd_normalize(c - a) }
    public var normal: SIMD3<Double> { simd_normalize(simd_cross(b - a, c - a)) }
    public var width: Double { simd_length(b - a) }
    public var height: Double { simd_length(c - a) }
    public var centre: SIMD3<Double> { (b + c) * 0.5 }
}

public let nearFraction = 1.0 - 1e-4

public struct WindowProjection: Sendable {
    public var viewProjection: simd_double4x4   // W -> Metal clip space (reversed depth)
    public var distance: Double                 // eye to the screen plane
}

/// nil when the eye is behind the screen or closer than minDistance.
public func windowProjection(_ s: Surface, eye: SIMD3<Double>, minDistance: Double = 0.05) -> WindowProjection? {
    let vr = s.right, vu = s.up, vn = s.normal
    let va = s.a - eye, vb = s.b - eye, vc = s.c - eye
    let d = -simd_dot(va, vn)
    guard d.isFinite, d > minDistance else { return nil }
    let n = d * nearFraction
    let l = simd_dot(vr, va) * n / d, r = simd_dot(vr, vb) * n / d
    let bottom = simd_dot(vu, va) * n / d, top = simd_dot(vu, vc) * n / d
    // Frustum with an infinite far plane and reversed depth: z_ndc = n / -z_eye.
    let p = simd_double4x4(columns: (SIMD4(2 * n / (r - l), 0, 0, 0),
                                     SIMD4(0, 2 * n / (top - bottom), 0, 0),
                                     SIMD4((r + l) / (r - l), (top + bottom) / (top - bottom), 0, -1),
                                     SIMD4(0, 0, n, 0)))
    // W -> the screen's axes, from the eye.
    let rot = simd_double4x4(rows: [SIMD4(vr, 0), SIMD4(vu, 0), SIMD4(vn, 0), SIMD4(0, 0, 0, 1)])
    var t = matrix_identity_double4x4
    t.columns.3 = SIMD4(-eye, 1)
    return WindowProjection(viewProjection: p * rot * t, distance: d)
}

/// A rotation of the scene about a pivot (the scene's turn: keeping the landscape level when the iPad tilts).
public func turnAbout(_ rotation: simd_double3x3, pivot: SIMD3<Double>) -> simd_double4x4 {
    var m = simd_double4x4(columns: (SIMD4(rotation.columns.0, 0), SIMD4(rotation.columns.1, 0), SIMD4(rotation.columns.2, 0), SIMD4(0, 0, 0, 1)))
    m.columns.3 = SIMD4(pivot - rotation * pivot, 1)
    return m
}

/// The smallest rotation taking the unit vector `from` to the unit vector `to`.
public func rotation(from: SIMD3<Double>, to: SIMD3<Double>) -> simd_double3x3 {
    let f = simd_normalize(from), t = simd_normalize(to)
    let c = simd_dot(f, t)
    if c > 1 - 1e-12 { return matrix_identity_double3x3 }
    if c < -1 + 1e-12 {
        // Half a turn about any axis across `from`.
        var axis = simd_cross(f, SIMD3(1, 0, 0))
        if simd_length(axis) < 1e-6 { axis = simd_cross(f, SIMD3(0, 1, 0)) }
        return simd_double3x3(simd_quatd(angle: .pi, axis: simd_normalize(axis)))
    }
    return simd_double3x3(simd_quatd(from: f, to: t))
}

public extension simd_double4x4 {
    var float: simd_float4x4 {
        simd_float4x4(columns: (SIMD4<Float>(columns.0), SIMD4<Float>(columns.1), SIMD4<Float>(columns.2), SIMD4<Float>(columns.3)))
    }
    func point(_ p: SIMD3<Double>) -> SIMD3<Double> {
        let w = self * SIMD4(p, 1)
        return SIMD3(w.x, w.y, w.z)
    }
    func direction(_ d: SIMD3<Double>) -> SIMD3<Double> {
        let w = self * SIMD4(d, 0)
        return SIMD3(w.x, w.y, w.z)
    }
}

/// Where a point of W lands on the screen, in pixels from the bottom-left (OpenGL's convention, SPEC 8.3).
public func projectToPixel(_ p: WindowProjection, width: Int, height: Int, world: SIMD3<Double>) -> SIMD3<Double>? {
    let clip = p.viewProjection * SIMD4(world, 1)
    guard clip.w > 0 else { return nil }
    return SIMD3((clip.x / clip.w + 1) * 0.5 * Double(width), (clip.y / clip.w + 1) * 0.5 * Double(height), clip.z / clip.w)
}
