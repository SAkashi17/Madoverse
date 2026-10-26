// Procedural motion (SPEC 5.6, 6.7, 12.7, 12.8) as the Window evaluates it (src/madoverse/motion.cpp): a function of
// the content time, the wind and the seed only, so the same time gives the same picture. The iPad draws the window
// mode's effects (particles, light_drift, glass_drops); the image-based ones (sky_drift, cloud_shadow, water_ripple,
// foliage_sway, mist, video_patch, glow) are read and listed in `notDrawn`, never silently dropped from the file.
import Foundation
import simd

// SplitMix64 and FNV-1a, as in motion.cpp: the same inputs give the same numbers on every platform.
@inline(__always) func mix64(_ x0: UInt64) -> UInt64 {
    var x = x0 &+ 0x9e37_79b9_7f4a_7c15
    x = (x ^ (x >> 30)) &* 0xbf58_476d_1ce4_e5b9
    x = (x ^ (x >> 27)) &* 0x94d0_49bb_1331_11eb
    return x ^ (x >> 31)
}
func hashText(_ s: String) -> UInt64 {
    var h: UInt64 = 1_469_598_103_934_665_603
    for c in s.utf8 { h = (h ^ UInt64(c)) &* 1_099_511_628_211 }
    return h
}
@inline(__always) func unit(_ h: UInt64) -> Double { Double(h >> 11) * (1.0 / 9_007_199_254_740_992.0) }

/// 1D value noise in [0, 1] with smooth interpolation (gusts, the rain's swell).
func noise1(_ x: Double, _ seed: UInt64) -> Double {
    let f = x.rounded(.down)
    let t = x - f
    let i = Int64(f)
    let a = unit(mix64(seed ^ UInt64(bitPattern: i))), b = unit(mix64(seed ^ UInt64(bitPattern: i &+ 1)))
    let s = t * t * (3 - 2 * t)
    return a + (b - a) * s
}

func wrap(_ x: Double, _ period: Double) -> Double {
    let r = fmod(x, period)
    return r < 0 ? r + period : r
}

public func srgbToLinear(_ c: Double) -> Double { c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4) }

public struct MotionWind: Sendable, Equatable {
    public var directionDeg = 0.0
    public var speed = 0.3
    public var gustStrength = 0.2
    public var seed: UInt64 = 1
}

public struct MotionEffect: Sendable, Equatable {
    public var id: String
    public var type: String
    public var enabled = true
    // particles
    public var kind = "birds", path = "soaring"
    public var count = 6
    public var depthM = SIMD2<Double>(20, 80)
    // light_drift
    public var periodMin = 30.0, amplitude = 0.05
    // glass_drops
    public var intensity = 0.5
    public var sizeMm = SIMD2<Double>(0.5, 4)
    public var maxDrops = 400
    public var flow = true
    public var rainLink: [String] = []
}

public struct MotionSpec: Sendable {
    public var wind = MotionWind()
    public var effects: [MotionEffect] = []
    /// Effects of the file the iPad does not draw (their ids and types).
    public var notDrawn: [String] = []
    public var glassDrops: MotionEffect? { effects.first { $0.type == "glass_drops" } }
}

public let maxParticles = 500
public let maxRainScale = 2.0

private let knownTypes: Set<String> = ["sky_drift", "cloud_shadow", "water_ripple", "foliage_sway", "mist", "particles", "light_drift",
                                       "video_patch", "glass_drops", "glow"]
private let drawnTypes: Set<String> = ["particles", "light_drift", "glass_drops"]

public func parseMotion(_ data: Data) throws -> MotionSpec {
    guard let root = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { throw PackError("motion.json がJSONのオブジェクトではありません") }
    guard (root["schema_version"] as? NSNumber)?.intValue == 1 else { throw PackError("motion.json: schema_version が1ではありません") }
    func num(_ o: [String: Any], _ key: String, _ lo: Double, _ hi: Double, _ out: inout Double, _ w: String) throws {
        guard let v = o[key] else { return }
        guard let n = v as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID(), n.doubleValue >= lo, n.doubleValue <= hi else {
            throw PackError("motion.json: \(w).\(key) が \(lo)〜\(hi) の数ではありません")
        }
        out = n.doubleValue
    }
    var m = MotionSpec()
    if let w = root["wind"] as? [String: Any] {
        try num(w, "direction_deg", -360, 720, &m.wind.directionDeg, "wind")
        try num(w, "speed", 0, 1, &m.wind.speed, "wind")
        try num(w, "gust_strength", 0, 1, &m.wind.gustStrength, "wind")
        if let s = w["seed"] {
            guard let n = s as? NSNumber, n.doubleValue >= 0, n.doubleValue < 1e15, n.doubleValue.rounded() == n.doubleValue else {
                throw PackError("motion.json: wind.seed が10^15未満の0以上の整数ではありません")
            }
            m.wind.seed = n.uint64Value
        }
    }
    guard let list = root["effects"] as? [Any] else { throw PackError("motion.json: effects が配列ではありません") }
    var ids = Set<String>()
    var particles = 0
    for (i, item) in list.enumerated() {
        let w = "effects[\(i)]"
        guard let e = item as? [String: Any], let id = e["id"] as? String, let type = e["type"] as? String else {
            throw PackError("motion.json: \(w) に id と type がありません")
        }
        guard ids.insert(id).inserted else { throw PackError("motion.json: 効果 \(id) が2つあります") }
        guard knownTypes.contains(type) else { throw PackError("motion.json: 知らない種類 \(type)") }
        var x = MotionEffect(id: id, type: type)
        if let v = e["enabled"] as? Bool { x.enabled = v }
        if !drawnTypes.contains(type) {
            m.notDrawn.append("\(id)（\(type)）")
            m.effects.append(x)
            continue
        }
        switch type {
        case "particles":
            guard let kind = e["kind"] as? String, ["birds", "snow", "rain", "petals", "fireflies"].contains(kind) else {
                throw PackError("motion.json: \(w).kind")
            }
            x.kind = kind
            x.path = ["birds": "soaring", "snow": "falling", "rain": "falling", "petals": "falling", "fireflies": "drifting"][kind]!
            if let p = e["path"] as? String { x.path = p }
            var count = Double(x.count)
            try num(e, "count", 1, Double(maxParticles), &count, w)
            guard count.rounded() == count else { throw PackError("motion.json: \(w).count が整数ではありません") }
            x.count = Int(count)
            guard let d = e["depth_m"] as? [NSNumber], d.count == 2, d[0].doubleValue >= 0.5, d[1].doubleValue <= 1000,
                  d[0].doubleValue < d[1].doubleValue else { throw PackError("motion.json: \(w).depth_m") }
            x.depthM = SIMD2(d[0].doubleValue, d[1].doubleValue)
            particles += x.count
        case "light_drift":
            try num(e, "period_min", 1, 240, &x.periodMin, w)
            try num(e, "amplitude", 0, 0.2, &x.amplitude, w)
        default: // glass_drops
            try num(e, "intensity", 0, 1, &x.intensity, w)
            if let s = e["size_mm"] {
                guard let a = s as? [NSNumber], a.count == 2, a[0].doubleValue >= 0.2, a[1].doubleValue <= 10, a[0].doubleValue <= a[1].doubleValue else {
                    throw PackError("motion.json: \(w).size_mm")
                }
                x.sizeMm = SIMD2(a[0].doubleValue, a[1].doubleValue)
            }
            var drops = Double(x.maxDrops)
            try num(e, "max_drops", 1, 2000, &drops, w)
            x.maxDrops = Int(drops)
            if let f = e["flow"] as? Bool { x.flow = f }
            x.rainLink = (e["rain_link"] as? [String]) ?? []
        }
        m.effects.append(x)
    }
    guard particles <= maxParticles else { throw PackError("motion.json: 粒子が\(maxParticles)を超えます") }
    guard m.effects.filter({ $0.type == "glass_drops" }).count <= 1 else { throw PackError("motion.json: glass_drops は1つまでです") }
    return m
}

/// The wind's gust at a time, 0 .. gustStrength (shared by motion and sound, SPEC 6.8).
public func windGust(_ wind: MotionWind, _ timeS: Double) -> Double {
    let raw = noise1(timeS * 0.12, mix64(wind.seed) ^ 0x6a5d_39ea_e116_3b2b)
    let shape = min(max((raw - 0.55) / 0.35, 0), 1)
    return wind.gustStrength * shape * shape * (3 - 2 * shape)
}

public func userIntensity(_ g: MotionEffect, _ userScale: Double) -> Double {
    min(max(g.intensity * min(max(userScale, 0), maxRainScale), 0), 1)
}

/// The rain's strength at a time (SPEC 12.8): 0.55 .. 1 of the intensity, swelling over about a minute and a half.
public func rainStrength(_ g: MotionEffect, _ wind: MotionWind, _ timeS: Double, _ userScale: Double = 1) -> Double {
    let swell = noise1(timeS / 80.0, mix64(wind.seed) ^ 0x2545_f491_4f6c_dd1d)
    return userIntensity(g, userScale) * (0.55 + 0.45 * swell)
}

/// For an id in rain_link: the rain's strength relative to the glass_drops intensity; 1 when not linked.
public func rainLinkScale(_ m: MotionSpec, _ id: String, _ timeS: Double, _ userScale: Double = 1) -> Double {
    guard let g = m.glassDrops, g.intensity > 0, g.rainLink.contains(id) else { return 1 }
    return rainStrength(g, m.wind, timeS, userScale) / g.intensity
}

public struct Particle: Sendable, Equatable {
    public var positionW: SIMD3<Double>
    public var size: Double                // metres
    public var colour: SIMD4<Double>       // sRGB-coded, straight alpha
    public var stretch = 1.0               // rain: the streak's length factor along -Y
}

public struct MotionFrame: Sendable {
    public var timeS = 0.0
    public var gust = 0.0
    public var lightScale = SIMD3<Double>(1, 1, 1)
    public var particles: [Particle] = []
}

/// One cycle's motion (enabled effects only). origin: where particles are placed around (the pack's S origin in W).
public func evaluateMotion(_ m: MotionSpec, timeS t: Double, origin eye: SIMD3<Double>, rainScale: Double = 1) -> MotionFrame {
    var f = MotionFrame()
    f.timeS = t
    let seed = mix64(m.wind.seed)
    f.gust = windGust(m.wind, t)
    let twoPi = 2 * Double.pi
    for e in m.effects where e.enabled {
        switch e.type {
        case "light_drift":
            let s = sin(twoPi * wrap(t / (e.periodMin * 60), 1))
            f.lightScale = SIMD3(1 + e.amplitude * s, 1 + 0.8 * e.amplitude * s, 1 + 0.5 * e.amplitude * s)
        case "particles":
            let base = mix64(seed ^ hashText(e.id))
            let share = rainLinkScale(m, e.id, t, rainScale)
            for i in 0..<e.count {
                func h(_ k: Int) -> Double { unit(mix64(base ^ (UInt64(i) << 8) ^ UInt64(k))) }
                if share < 1 && h(11) >= share { continue }
                let az = (h(1) - 0.5) * (twoPi * 100 / 360), d = e.depthM.x + (e.depthM.y - e.depthM.x) * h(2)
                var p = Particle(positionW: .zero, size: 0.1, colour: SIMD4(0, 0, 0, 1))
                if e.kind == "birds" {
                    let el = (5 + 20 * h(3)) * twoPi / 360, r = d * 0.06, omega = twoPi / (18 + 20 * h(4))
                    let a = wrap(omega * t + twoPi * h(5), twoPi) * (e.path == "gliding" ? 0.5 : 1.0)
                    let c = SIMD3(eye.x + d * sin(az) * cos(el), eye.y + d * sin(el), eye.z - d * cos(az) * cos(el))
                    p.positionW = SIMD3(c.x + r * cos(a), c.y + 0.15 * r * sin(2 * a), c.z + r * sin(a))
                    p.size = 0.012 * d
                    p.colour = SIMD4(0.12, 0.12, 0.14, 0.95)
                } else if e.kind == "fireflies" {
                    let c = SIMD3(eye.x + d * sin(az), eye.y - 0.8 + 1.6 * h(3), eye.z - d * cos(az))
                    let s1 = wrap(0.31 * t + twoPi * h(4), twoPi), s2 = wrap(0.23 * t + twoPi * h(5), twoPi)
                    let s3 = wrap(0.17 * t + twoPi * h(6), twoPi), blink = wrap(1.7 * t + twoPi * h(7), twoPi)
                    p.positionW = SIMD3(c.x + 0.5 * sin(s1), c.y + 0.3 * sin(s2), c.z + 0.5 * sin(s3))
                    p.size = 0.01 * d + 0.01
                    p.colour = SIMD4(1.0, 0.95, 0.55, 0.35 + 0.65 * (0.5 + 0.5 * sin(blink)))
                } else {
                    // Falling: a band from 1.5 m below to 4 m above the eye, wrapped (the wrap is outside the view).
                    let speed = e.kind == "rain" ? 6.0 : e.kind == "snow" ? 0.6 : 0.4, band = 5.5
                    let y = eye.y + 4 - wrap(speed * t + band * h(3), band)
                    let sway = e.kind == "rain" ? 0 : 0.3 * sin(wrap(0.5 * t + twoPi * h(4), twoPi))
                    p.positionW = SIMD3(eye.x + d * sin(az) + sway, y, eye.z - d * cos(az))
                    p.size = e.kind == "rain" ? 0.004 * d + 0.004 : 0.006 * d + 0.01
                    p.stretch = e.kind == "rain" ? 8 : 1
                    p.colour = e.kind == "rain" ? SIMD4(0.75, 0.78, 0.82, 0.55)
                        : e.kind == "snow" ? SIMD4(0.97, 0.97, 1.0, 0.9) : SIMD4(0.96, 0.76, 0.82, 0.9)
                }
                f.particles.append(p)
            }
        default: break
        }
    }
    return f
}

/// A vertex of the scene: position in W, the node's uv, linear straight colour.
public struct SceneVertex: Sendable, Equatable {
    public var position: SIMD3<Float>
    public var uv: SIMD2<Float>
    public var colour: SIMD4<Float>
    public init(position: SIMD3<Float>, uv: SIMD2<Float>, colour: SIMD4<Float>) {
        self.position = position
        self.uv = uv
        self.colour = colour
    }
}

/// Particles as quads in W, each facing `faceW` (the scene's origin), so every eye sees the same rain with parallax.
public func particleQuads(_ particles: [Particle], faceW: SIMD3<Double>) -> (vertices: [SceneVertex], indices: [UInt32]) {
    var v: [SceneVertex] = []
    var idx: [UInt32] = []
    v.reserveCapacity(particles.count * 4)
    idx.reserveCapacity(particles.count * 6)
    for p in particles {
        let toOrigin = simd_normalize(faceW - p.positionW)
        var r = simd_cross(SIMD3(0, 1, 0), toOrigin)
        if simd_length(r) < 1e-6 { r = SIMD3(1, 0, 0) }
        r = simd_normalize(r)
        let up = simd_cross(toOrigin, r)
        let bird = p.colour.x < 0.2
        let w = p.size * (bird ? 1.0 : 0.5) / (p.stretch > 1 ? 4 : 1), h = p.size * (bird ? 0.25 : 0.5) * p.stretch
        let base = UInt32(v.count)
        let c = SIMD4<Float>(Float(srgbToLinear(p.colour.x)), Float(srgbToLinear(p.colour.y)), Float(srgbToLinear(p.colour.z)), Float(p.colour.w))
        for (sx, sy) in [(-1.0, -1.0), (1.0, -1.0), (-1.0, 1.0), (1.0, 1.0)] {
            let q = p.positionW + r * (sx * w) + up * (sy * h)
            v.append(SceneVertex(position: SIMD3<Float>(q), uv: .zero, colour: c))
        }
        idx.append(contentsOf: [base, base + 1, base + 3, base, base + 3, base + 2])
    }
    return (v, idx)
}
