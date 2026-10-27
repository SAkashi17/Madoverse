// The iPad as a window (SPEC 2.4; the user's decision of 2026-10-27): the screen's size, where the front camera sits
// on its edge, and how the camera's own axes lie on the screen. The face tracker measures the eye from the front camera;
// the screen frame W (WindowGeometry.swift) is the screen as it is displayed, which turns with the interface orientation.
//
// The camera's axes. ARKit documents its camera space as fixed to the device: x along the long axis from the front
// camera away from it, y up when the device is held with the camera on the left, z out of the screen towards the
// viewer. Face tracking's space is a mirror image of the room, as its selfie view is: on the iPad Air (4th generation,
// iPadOS 27.0.1, 2026-10-27) the eye came out with the documented x and y but behind the screen, and only the mirror
// put a viewer in front of the screen where they sat. So the candidates are the 24 axis rotations each composed with
// that mirror (z flipped), and CameraAxesResolver picks among them from what it can see: the eye is in front of the
// screen, and the face's up matches the device's up on the screen's plane. It keeps the default (the documented x and
// y, z mirrored) until a clear majority of frames says otherwise.
import Foundation
import simd

/// UIKit's UIInterfaceOrientation, without UIKit.
public enum ScreenOrientation: Int, Sendable, CaseIterable {
    case portrait = 1, portraitUpsideDown = 2, landscapeLeft = 4, landscapeRight = 3

    /// The device's portrait frame (x right, y towards the portrait top, z out of the screen) -> the displayed frame.
    public var fromPortrait: simd_double3x3 {
        switch self {
        case .portrait: return matrix_identity_double3x3
        case .portraitUpsideDown: return rotZ(.pi)
        // Home button (the portrait bottom) on the right: the portrait top is on the left, a quarter turn anticlockwise.
        case .landscapeRight: return rotZ(.pi / 2)
        case .landscapeLeft: return rotZ(-.pi / 2)
        }
    }
    public var isLandscape: Bool { self == .landscapeLeft || self == .landscapeRight }
}

func rotZ(_ a: Double) -> simd_double3x3 {
    let c = cos(a).rounded(toPlaces: 12), s = sin(a).rounded(toPlaces: 12)
    return simd_double3x3(columns: (SIMD3(c, s, 0), SIMD3(-s, c, 0), SIMD3(0, 0, 1)))
}

extension Double {
    func rounded(toPlaces p: Int) -> Double {
        let k = pow(10.0, Double(p))
        return (self * k).rounded() / k
    }
}

public enum CameraEdge: String, Sendable {
    case portraitTop      // the short edge at the top in portrait (iPad Air 4th and 5th generation)
    case portraitRight    // the long edge, top in landscape (newer iPads with a landscape front camera)
}

public struct PadGeometry: Sendable, Equatable {
    public var modelIdentifier: String
    public var name: String
    public var longM: Double              // the display's long side
    public var shortM: Double             // its short side
    public var cameraEdge: CameraEdge
    public var cameraOutsideM: Double     // from the display's edge out to the camera's centre (negative: inside it)
    public var cameraAcrossM = 0.0        // along that edge from its middle (portraitTop: towards the portrait right)
    public var estimated: Bool            // not from the table: the size from the pixels at 264 ppi

    /// iPads measured from their published display (pixels at 264 ppi) and front camera placement.
    public static let table: [String: (String, CameraEdge)] = [
        "iPad13,1": ("iPad Air（第4世代）", .portraitTop), "iPad13,2": ("iPad Air（第4世代）", .portraitTop),
        "iPad13,16": ("iPad Air（第5世代）", .portraitTop), "iPad13,17": ("iPad Air（第5世代）", .portraitTop),
    ]

    /// nativePixels: the screen's pixels (UIScreen.nativeBounds), for the size; 264 ppi unless known.
    /// iPhones (the window mode on an iPhone too, 2026-10-27): 460 ppi, the front camera in the Dynamic Island, inside
    /// the display about 5 mm from its top and 8 mm right of the middle (estimated from the published sizes).
    public static let phoneTable: [String: String] = ["iPhone18,2": "iPhone 17 Pro Max", "iPhone18,1": "iPhone 17 Pro", "iPhone18,3": "iPhone 17"]

    public static func forModel(_ identifier: String, nativePixels: SIMD2<Int>, ppi ppi0: Double? = nil) -> PadGeometry {
        if identifier.hasPrefix("iPhone") {
            let ppi = ppi0 ?? 460
            var g = PadGeometry(modelIdentifier: identifier, name: phoneTable[identifier] ?? identifier,
                                longM: Double(max(nativePixels.x, nativePixels.y)) / ppi * 0.0254,
                                shortM: Double(min(nativePixels.x, nativePixels.y)) / ppi * 0.0254, cameraEdge: .portraitTop, cameraOutsideM: -0.005,
                                estimated: phoneTable[identifier] == nil)
            g.cameraAcrossM = 0.008
            return g
        }
        let ppi = ppi0 ?? 264
        let long = Double(max(nativePixels.x, nativePixels.y)) / ppi * 0.0254
        let short = Double(min(nativePixels.x, nativePixels.y)) / ppi * 0.0254
        if let (name, edge) = table[identifier] {
            return PadGeometry(modelIdentifier: identifier, name: name, longM: long, shortM: short, cameraEdge: edge, cameraOutsideM: 0.0055,
                               estimated: false)
        }
        let edge: CameraEdge = identifier.hasPrefix("iPad13,") || identifier.hasPrefix("iPad11,") || identifier.hasPrefix("iPad12,") ? .portraitTop : .portraitRight
        return PadGeometry(modelIdentifier: identifier, name: identifier, longM: long, shortM: short, cameraEdge: edge, cameraOutsideM: 0.0055,
                           estimated: true)
    }

    /// The screen in the displayed frame.
    public func surface(_ o: ScreenOrientation) -> Surface {
        o.isLandscape ? .centred(width: longM, height: shortM) : .centred(width: shortM, height: longM)
    }

    /// The part of the screen the app's window covers (iPadOS can show an app in a window): x, y, width, height as
    /// fractions of the screen as displayed, from its top-left. W stays centred on the whole screen.
    public func surface(_ o: ScreenOrientation, region r: SIMD4<Double>) -> Surface {
        let s = surface(o)
        let w = s.width, h = s.height
        let a = SIMD3(-w / 2 + r.x * w, h / 2 - (r.y + r.w) * h, 0)
        return Surface(a: a, b: a + SIMD3(r.z * w, 0, 0), c: a + SIMD3(0, r.w * h, 0))
    }

    /// The front camera's centre in the device's portrait frame.
    public var cameraInPortrait: SIMD3<Double> {
        switch cameraEdge {
        case .portraitTop: return SIMD3(cameraAcrossM, longM / 2 + cameraOutsideM, 0)
        case .portraitRight: return SIMD3(shortM / 2 + cameraOutsideM, 0, 0)
        }
    }

    public func camera(_ o: ScreenOrientation) -> SIMD3<Double> { o.fromPortrait * cameraInPortrait }
}

/// The 24 rotations that take axes to axes (signed permutations with determinant +1).
public let axisRotations: [simd_double3x3] = {
    var out: [simd_double3x3] = []
    let axes: [SIMD3<Double>] = [SIMD3(1, 0, 0), SIMD3(-1, 0, 0), SIMD3(0, 1, 0), SIMD3(0, -1, 0), SIMD3(0, 0, 1), SIMD3(0, 0, -1)]
    for x in axes {
        for y in axes where abs(simd_dot(x, y)) < 0.5 {
            let z = simd_cross(x, y)
            out.append(simd_double3x3(columns: (x, y, z)))
        }
    }
    return out
}()

/// ARKit's documented camera space in the device's portrait frame: x towards the portrait bottom, y towards the
/// portrait right, z out of the screen.
public let documentedCameraAxes = simd_double3x3(columns: (SIMD3(0, -1, 0), SIMD3(1, 0, 0), SIMD3(0, 0, 1)))

/// Face tracking's mirror: its camera space's z points away from the viewer.
public let faceTrackingMirror = simd_double3x3(diagonal: SIMD3(1, 1, -1))

/// The candidates for face tracking's camera axes in the device's portrait frame: each axis rotation with the mirror.
public let cameraAxisCandidates: [simd_double3x3] = axisRotations.map { $0 * faceTrackingMirror }

/// The default: the documented axes, mirrored (as found on the iPad Air, 2026-10-27).
public let defaultCameraAxes = documentedCameraAxes * faceTrackingMirror

public struct CameraAxesResolver: Sendable {
    public private(set) var votes: [Int]
    public private(set) var locked: Int?
    public static let defaultIndex: Int = cameraAxisCandidates.firstIndex { simd_equal($0, defaultCameraAxes) }!
    public var lockVotes = 60
    public var lockShare = 0.95

    public init(locked: Int? = nil) {
        votes = Array(repeating: 0, count: cameraAxisCandidates.count)
        self.locked = locked.flatMap { cameraAxisCandidates.indices.contains($0) ? $0 : nil }
    }

    /// The camera axes in the device's portrait frame now.
    public var current: Int {
        if let locked { return locked }
        let total = votes.reduce(0, +)
        if let best = votes.indices.max(by: { votes[$0] < votes[$1] }), votes[best] >= 15, Double(votes[best]) >= 0.8 * Double(total) { return best }
        return Self.defaultIndex
    }
    public var axes: simd_double3x3 { cameraAxisCandidates[current] }
    public var isDefault: Bool { current == Self.defaultIndex }
    public var totalVotes: Int { votes.reduce(0, +) }

    /// One frame. faceUpCamera: the face's own up in camera space; eyeCamera: the eye in camera space (m);
    /// deviceUp: up (against gravity) in the device's portrait frame. Returns the candidate voted for, if any.
    @discardableResult
    public mutating func observe(faceUpCamera: SIMD3<Double>, eyeCamera: SIMD3<Double>, deviceUp: SIMD3<Double>) -> Int? {
        guard locked == nil else { return nil }
        // Up and the face's up compared on the screen's plane, which fixes the turn about the screen's normal: an iPad
        // leaning far back (on a stand, in the lap) still shows which edge is up (2026-10-27, the iPad Air at 55
        // degrees had no vote when only a standing screen counted). A screen lying flat says nothing.
        let up = simd_normalize(deviceUp)
        let upOnScreen = SIMD2(up.x, up.y)
        guard simd_length(upOnScreen) > 0.3, simd_length(eyeCamera) > 0.15 else { return nil }
        let faceUp = simd_normalize(faceUpCamera), eye = simd_normalize(eyeCamera)
        var best: Int?
        var bestScore = -2.0
        for (i, r) in cameraAxisCandidates.enumerated() {
            guard (r * eye).z > 0.5 else { continue }   // the eye in front of the screen, within 60 degrees
            let f = r * faceUp
            let faceOnScreen = SIMD2(f.x, f.y)
            guard simd_length(faceOnScreen) > 0.3 else { continue }
            let score = simd_dot(simd_normalize(faceOnScreen), simd_normalize(upOnScreen))
            if score > bestScore { bestScore = score; best = i }
        }
        // The head about upright (within ~35 degrees of the device's up, on the screen's plane).
        guard let chosen = best, bestScore > 0.82 else { return nil }
        votes[chosen] += 1
        let total = votes.reduce(0, +)
        if votes[chosen] >= lockVotes, Double(votes[chosen]) >= lockShare * Double(total) { locked = chosen }
        return chosen
    }
}
