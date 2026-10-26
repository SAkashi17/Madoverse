// The eye the window is drawn for (SPEC 10.4-10.6), in the screen frame W: the measured eye through the z rule of the
// scene (fixed, smoothed or tracked; along the ray from the camera, as the Window does), a constant-velocity Kalman
// filter per axis, and a prediction to the time the frame is shown, weighted by the eye's speed so a resting eye does
// not pick up velocity noise. When the face is lost the eye is held, then returns slowly to the reference eye.
import Foundation
import simd

/// A constant-velocity Kalman filter of one value with white acceleration noise.
public struct AxisKalman: Sendable {
    public private(set) var p = 0.0, v = 0.0
    var p00 = 0.0, p01 = 0.0, p11 = 0.0
    public private(set) var time = 0.0
    public private(set) var have = false

    public init() {}

    public mutating func reset() { have = false }

    /// noise: measurement standard deviation; accel: acceleration noise density (m/s^2/sqrt(Hz)).
    public mutating func update(_ z: Double, at t: Double, noise: Double, accel: Double, maxGap: Double = 0.25) {
        if !have || t <= time || t - time > maxGap {
            p = z; v = 0
            p00 = noise * noise; p01 = 0; p11 = 0.25
            time = t
            have = true
            return
        }
        let dt = t - time
        time = t
        // Predict.
        p += v * dt
        let q = accel * accel
        let n00 = p00 + dt * (2 * p01 + dt * p11) + q * dt * dt * dt / 3
        let n01 = p01 + dt * p11 + q * dt * dt / 2
        let n11 = p11 + q * dt
        // Update with the measurement.
        let s = n00 + noise * noise
        let k0 = n00 / s, k1 = n01 / s
        let innovation = z - p
        p += k0 * innovation
        v += k1 * innovation
        p00 = (1 - k0) * n00
        p01 = (1 - k0) * n01
        p11 = n11 - k1 * n01
    }
}

/// A one-pole low-pass with a cutoff in Hz (the distance of the smoothed z rule).
public struct LowPass: Sendable {
    public private(set) var value = 0.0
    var time = 0.0
    public private(set) var have = false
    public init() {}
    public mutating func reset() { have = false }
    public mutating func update(_ x: Double, at t: Double, cutoffHz: Double) -> Double {
        if !have || t <= time {
            value = x; time = t; have = true
            return value
        }
        let dt = t - time
        time = t
        let tau = 1 / (2 * .pi * cutoffHz)
        let a = dt / (tau + dt)
        value += a * (x - value)
        return value
    }
}

public enum EyeState: String, Sendable {
    case none        // nothing measured yet: the reference eye
    case tracking
    case holding     // the face was lost a moment ago: the last eye
    case returning   // lost for a while: easing back to the reference eye
}

public struct EyeFilterConfig: Sendable {
    public var noise = SIMD3<Double>(0.003, 0.003, 0.010)
    public var accel = 2.0
    public var predictionCap = 0.08          // s
    public var restSpeed = 0.04, fullSpeed = 0.12
    public var zSmoothingHz = 0.3
    public var zSmoothedGain = 0.5
    public var holdS = 1.5, returnS = 1.5
    public init() {}
}

public final class EyeEstimator: @unchecked Sendable {
    public var config = EyeFilterConfig()
    public var zMode: ZAxisMode = .tracked
    public var reference = SIMD3<Double>(0, 0, 0.40)
    public private(set) var state: EyeState = .none
    public private(set) var lastMeasured: SIMD3<Double>?
    public private(set) var lastRuleEye: SIMD3<Double>?
    private var axes = [AxisKalman](repeating: AxisKalman(), count: 3)
    private var zLow = LowPass()
    private var lastSeen = 0.0
    private var lastFiltered = SIMD3<Double>(0, 0, 0.40)

    public init() {}

    public func reset() {
        for i in 0..<3 { axes[i].reset() }
        zLow.reset()
        state = .none
        lastMeasured = nil
        lastRuleEye = nil
    }

    /// The z rule (SPEC 10.6): the eye moves along the ray from the camera to the measured eye to the plane of its z.
    public func applyZRule(_ eye: SIMD3<Double>, camera: SIMD3<Double>, at t: Double) -> SIMD3<Double> {
        let z: Double
        switch zMode {
        case .tracked: return eye
        case .fixed: z = reference.z
        case .smoothed:
            let s = zLow.update(eye.z, at: t, cutoffHz: config.zSmoothingHz)
            z = reference.z + config.zSmoothedGain * (s - reference.z)
        }
        let dz = eye.z - camera.z
        guard abs(dz) > 1e-6 else { return SIMD3(eye.x, eye.y, z) }
        return camera + (eye - camera) * ((z - camera.z) / dz)
    }

    /// A measured eye in W at its capture time (s), with the camera's position in W.
    public func measure(_ eye: SIMD3<Double>, camera: SIMD3<Double>, at t: Double) {
        guard all(eye .== eye), eye.z > 0.05 else { return }
        lastMeasured = eye
        let ruled = applyZRule(eye, camera: camera, at: t)
        lastRuleEye = ruled
        for i in 0..<3 { axes[i].update(ruled[i], at: t, noise: config.noise[i], accel: config.accel) }
        lastSeen = t
        state = .tracking
    }

    /// The eye to draw for a frame shown at time t.
    public func eye(at t: Double) -> SIMD3<Double> {
        switch state {
        case .none:
            return reference
        case .tracking, .holding, .returning:
            let since = t - lastSeen
            if since <= 0.3 {
                state = .tracking
                let p = SIMD3(axes[0].p, axes[1].p, axes[2].p), v = SIMD3(axes[0].v, axes[1].v, axes[2].v)
                let speed = simd_length(v)
                let weight = min(max((speed - config.restSpeed) / (config.fullSpeed - config.restSpeed), 0), 1)
                let ahead = min(max(t - axes[0].time, 0), config.predictionCap)
                lastFiltered = p + v * (ahead * weight)
                return lastFiltered
            }
            if since <= 0.3 + config.holdS {
                state = .holding
                return lastFiltered
            }
            state = .returning
            let k = min(max((since - 0.3 - config.holdS) / config.returnS, 0), 1)
            let s = k * k * (3 - 2 * k)
            return lastFiltered + (reference - lastFiltered) * s
        }
    }
}

/// The z rule a scene asks for (SPEC 10.6; src/madoverse/viewpoint.cpp): from the nearest geometry seen through the
/// window from the eye box, d >= 1.5 m fixed, 0.5 m <= d < 1.5 m smoothed, d < 0.5 m tracked.
public func zModeForDistance(_ d: Double) -> ZAxisMode {
    if !(d < 1.5) { return .fixed }
    if d >= 0.5 { return .smoothed }
    return .tracked
}

/// The depth behind the window of the nearest point of `triangles` (W) that an eye in `eyes` sees through it.
public func nearestVisibleDepth(positions: [SIMD3<Float>], indices: [UInt32], window s: Surface, eyes: EyeBox, limit: Double = .infinity) -> Double {
    var best = limit
    var samples: [SIMD3<Double>] = []
    for i in 0..<3 { for j in 0..<3 { for k in 0..<3 {
        samples.append(SIMD3(eyes.min.x + (eyes.max.x - eyes.min.x) * Double(i) / 2, eyes.min.y + (eyes.max.y - eyes.min.y) * Double(j) / 2,
                             eyes.min.z + (eyes.max.z - eyes.min.z) * Double(k) / 2))
    } } }
    let u = s.b - s.a, v = s.c - s.a, n = s.normal
    let uu = simd_dot(u, u), vv = simd_dot(v, v)
    func visible(_ p: SIMD3<Double>) -> Bool {
        let depth = simd_dot(s.a - p, n)
        guard depth > 0, depth < best else { return false }
        for e in samples {
            let front = simd_dot(s.a - e, n)
            guard front < 0 else { continue }
            let x = e + (p - e) * (-front / (depth - front))
            let su = simd_dot(x - s.a, u) / uu, sv = simd_dot(x - s.a, v) / vv
            if su >= 0, su <= 1, sv >= 0, sv <= 1 { return true }
        }
        return false
    }
    let spacing = 0.02
    var t = 0
    while t + 2 < indices.count {
        let a = SIMD3<Double>(positions[Int(indices[t])]), b = SIMD3<Double>(positions[Int(indices[t + 1])]), c = SIMD3<Double>(positions[Int(indices[t + 2])])
        t += 3
        let longest = max(simd_length(b - a), simd_length(c - b), simd_length(a - c))
        let steps = min(max(Int((longest / spacing).rounded(.up)), 1), 160)
        for i in 0...steps {
            for j in 0...(steps - i) {
                let p = a + (b - a) * (Double(i) / Double(steps)) + (c - a) * (Double(j) / Double(steps))
                if visible(p) { best = min(best, simd_dot(s.a - p, n)) }
            }
        }
    }
    return best
}
