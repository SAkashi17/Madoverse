// Raindrops on the glass (SPEC 6.7 glass_drops, 12.8, F58), the Window's evaluation (src/madoverse/glass_drops.cpp)
// line for line: the drops sit on the screen's glass (fixed to it, no parallax), and where they are, how large and how
// they run is a pure function of the content time, the seed and the rain's strength. Time is cut into 0.5 s slots,
// each slot's drops come from a hash of the seed, the surface and the slot; a running drop follows gravity on the glass,
// takes in the drops on its way and leaves small ones behind.
import Foundation
import simd

private let slotS = 0.5
private let lookBackS = 120.0
private let meanLifeS = 45.0
private let maxRestS = 65.0
private let densityPerCm2 = 0.8
private let impactS = 0.15, dryS = 2.0
private let maxTrail = 30

/// One surface's glass, in mm from its bottom-left corner: x along the bottom edge, y along the left edge.
public struct GlassSurface: Sendable, Equatable {
    public var widthMm = 0.0, heightMm = 0.0
    public var gravity = SIMD2<Double>(0, -1)  // W -Y on the glass; its length is the slope (0 level .. 1 upright)
    public var key: UInt64 = 0                 // the surface's own drops: a hash of its id

    public init(widthMm: Double, heightMm: Double, gravity: SIMD2<Double>, key: UInt64) {
        self.widthMm = widthMm
        self.heightMm = heightMm
        self.gravity = gravity
        self.key = key
    }

    /// down: gravity in W (the iPad's own, or (0, -1, 0) for an upright window).
    public init(surface s: Surface, id: String, down: SIMD3<Double> = SIMD3(0, -1, 0)) {
        widthMm = s.width * 1000
        heightMm = s.height * 1000
        gravity = SIMD2(simd_dot(down, s.right), simd_dot(down, s.up))
        key = mix64(hashText(id))
    }
}

public struct GlassDrop: Sendable, Equatable {
    public var xMm = 0.0, yMm = 0.0
    public var radiusMm = 0.0
    public var stretch = 1.0
    public var flow = SIMD2<Double>(0, -1)
    public var alpha = 1.0
    public var kind = 0                       // 0 resting, 1 running, 2 left behind
    public var id: UInt64 = 0
}

public struct GlassDropsFrame: Sendable {
    public var drops: [GlassDrop] = []
    public var dropped = 0
    public var strength = 0.0
}

private struct Seed {
    var born = 0.0, x = 0.0, y = 0.0, diameter = 0.0, life = 0.0
    var runs = false
    var hold = 0.0, accel = 0.0, vmax = 0.0, wanderMm = 0.0, wanderWaveMm = 1.0, wanderPhase = 0.0, trailStepMm = 4.0
    var base: UInt64 = 0
}

private func runDistance(_ d: Seed, _ tau: Double) -> Double {
    if tau <= 0 { return 0 }
    let t1 = d.vmax / d.accel
    return tau < t1 ? 0.5 * d.accel * tau * tau : 0.5 * d.vmax * t1 + d.vmax * (tau - t1)
}
private func runTime(_ d: Seed, _ s: Double) -> Double {
    let t1 = d.vmax / d.accel, s1 = 0.5 * d.vmax * t1
    return s < s1 ? (2 * s / d.accel).squareRoot() : t1 + (s - s1) / d.vmax
}
private func wander(_ d: Seed, _ s: Double) -> Double {
    d.wanderMm * (sin(2 * .pi * s / d.wanderWaveMm + d.wanderPhase) - sin(d.wanderPhase))
}

/// The lens of a drop: for a point at (rx, ry) of its normalised radius, the tangent of the refracted view.
public func glassDropRefraction(_ rx: Double, _ ry: Double) -> SIMD2<Double> {
    let eta = 1 / 1.33, sinEdge = sin(Double.pi / 3)
    let nx = rx * sinEdge, ny = ry * sinEdge, nz = max(0.0, 1 - nx * nx - ny * ny).squareRoot()
    let cosi = nz
    let k = 1 - eta * eta * (1 - cosi * cosi)
    let c = eta * cosi - k.squareRoot()
    let tx = c * nx * 1.33, ty = c * ny * 1.33
    let tz = max(1e-6, 1 - tx * tx - ty * ty).squareRoot()
    return SIMD2(tx / tz, ty / tz)
}
public let glassDropVirtualDepthMm = 40.0

public func evaluateGlassDrops(_ g: MotionEffect, wind: MotionWind, timeS t: Double, surface: GlassSurface, userScale: Double = 1) -> GlassDropsFrame {
    var f = GlassDropsFrame()
    f.strength = rainStrength(g, wind, t, userScale)
    if surface.widthMm <= 0 || surface.heightMm <= 0 || g.maxDrops <= 0 { return f }
    let slope = (surface.gravity.x * surface.gravity.x + surface.gravity.y * surface.gravity.y).squareRoot()
    let down = slope > 1e-6 ? surface.gravity / slope : SIMD2<Double>(0, -1)
    let across = SIMD2(-down.y, down.x)
    let runs = g.flow && slope > 0.25
    let seed = mix64(mix64(wind.seed) ^ hashText(g.id) ^ surface.key)
    let dMin = g.sizeMm.x, dMax = g.sizeMm.y

    let areaCm2 = surface.widthMm * surface.heightMm / 100
    var seeds: [Seed] = []
    let lastSlot = Int64((t / slotS).rounded(.down))
    let firstSlot = max(Int64(0), lastSlot - Int64(lookBackS / slotS))
    if firstSlot <= lastSlot {
        for k in firstSlot...lastSlot {
            let slotBase = mix64(seed ^ mix64(UInt64(bitPattern: k) &* 0x9e37_79b9_7f4a_7c15 &+ 1))
            let strength = rainStrength(g, wind, (Double(k) + 0.5) * slotS, userScale)
            let steady = min(densityPerCm2 * areaCm2 * strength, 1.5 * Double(g.maxDrops))
            let expected = steady / meanLifeS * slotS
            let count = Int((expected + unit(mix64(slotBase ^ 0x51))).rounded(.down))
            if count <= 0 { continue }
            for j in 0..<count {
                var d = Seed()
                d.base = mix64(slotBase ^ (UInt64(j + 1) << 20))
                let b = d.base
                func h(_ m: Int) -> Double { unit(mix64(b ^ UInt64(m))) }
                d.born = (Double(k) + h(1)) * slotS
                if d.born > t { continue }
                d.x = h(2) * surface.widthMm
                d.y = h(3) * surface.heightMm
                let size = pow(h(4), 1.8)
                d.diameter = dMin + (dMax - dMin) * size
                d.life = 25 + 40 * h(5)
                d.runs = runs && size > 0.7 && h(6) < 0.6
                if !d.runs && t - d.born >= maxRestS { continue }
                if d.runs {
                    d.hold = 0.5 + 6 * h(7)
                    d.accel = (6 + 14 * h(8)) * slope
                    d.vmax = (8 + 27 * h(9)) * slope
                    d.wanderMm = (0.3 + 1.2 * h(10)) * d.diameter / max(dMax, 1e-6)
                    d.wanderWaveMm = 6 + 14 * h(11)
                    d.wanderPhase = 2 * .pi * h(12)
                    d.trailStepMm = 2.5 + 3 * h(13)
                }
                seeds.append(d)
            }
        }
    }

    func along(_ d: Seed, _ s: Double) -> SIMD2<Double> {
        let w = wander(d, s)
        return SIMD2(d.x + down.x * s + across.x * w, d.y + down.y * s + across.y * w)
    }
    func exitDistance(_ d: Seed) -> Double {
        let r = d.diameter
        var s = 1e9
        for axis in 0..<2 {
            let p = axis == 1 ? d.y : d.x, lim = axis == 1 ? surface.heightMm : surface.widthMm, v = down[axis]
            if v > 1e-9 { s = min(s, (lim + r - p) / v) }
            if v < -1e-9 { s = min(s, (-r - p) / v) }
        }
        return s + 3 * d.wanderMm
    }

    struct Runner {
        var seed: Int
        var s = 0.0, sEnd = 0.0, startS = 0.0
        var area = 0.0
    }
    var runners: [Runner] = []
    for (i, d) in seeds.enumerated() where d.runs {
        var r = Runner(seed: i)
        r.startS = d.born + d.hold
        r.s = runDistance(d, t - r.startS)
        r.sEnd = exitDistance(d)
        r.area = 0.25 * .pi * d.diameter * d.diameter
        runners.append(r)
    }

    var drops: [GlassDrop] = []
    func fadeOf(_ age: Double, _ life: Double) -> (Double, Double) {
        (min(max(age / impactS, 0), 1), min(max((life - age) / dryS, 0), 1))
    }
    for d in seeds where !d.runs {
        let age = t - d.born
        if age < 0 || age >= d.life { continue }
        let r = 0.5 * d.diameter
        var taken = false
        for ri in runners.indices {
            let q = seeds[runners[ri].seed]
            if q.born >= d.born + d.life { continue }
            let rx = d.x - q.x, ry = d.y - q.y
            let s = rx * down.x + ry * down.y
            if s <= 0 || s > runners[ri].sEnd { continue }
            let off = rx * across.x + ry * across.y - wander(q, s)
            if abs(off) > 0.5 * q.diameter + r { continue }
            let passed = runners[ri].startS + runTime(q, s)
            if passed < d.born || passed > t { continue }
            if passed >= d.born + d.life { continue }
            runners[ri].area += .pi * r * r
            taken = true
            break
        }
        if taken { continue }
        let (fin, fout) = fadeOf(age, d.life)
        var o = GlassDrop()
        o.xMm = d.x
        o.yMm = d.y
        o.radiusMm = r * (0.6 + 0.4 * fin) * (0.7 + 0.3 * fout) * (1 + 0.15 * min(1.0, age / 20))
        o.alpha = fout
        o.flow = down
        o.id = d.base
        drops.append(o)
    }
    for run in runners {
        let d = seeds[run.seed]
        let age = t - d.born
        if age < 0 || run.s >= run.sEnd { continue }
        let tau = t - run.startS
        let speed = tau <= 0 ? 0 : min(d.vmax, d.accel * tau)
        let p = along(d, run.s)
        var o = GlassDrop()
        o.xMm = p.x
        o.yMm = p.y
        o.radiusMm = (run.area / .pi).squareRoot() * (0.6 + 0.4 * min(max(age / impactS, 0), 1))
        o.stretch = 1 + 0.6 * speed / max(d.vmax, 1e-6)
        o.radiusMm /= o.stretch.squareRoot()
        o.flow = down
        o.kind = 1
        o.id = d.base
        let ds = 0.5, w0 = wander(d, run.s), w1 = wander(d, run.s + ds)
        let tx = down.x * ds + across.x * (w1 - w0), ty = down.y * ds + across.y * (w1 - w0), tl = (tx * tx + ty * ty).squareRoot()
        if tl > 1e-9 { o.flow = SIMD2(tx / tl, ty / tl) }
        drops.append(o)
        let trails = min(maxTrail, Int(run.s / d.trailStepMm))
        if trails >= 1 {
            for j in 1...trails {
                func h(_ m: Int) -> Double { unit(mix64(d.base ^ (UInt64(j) << 32) ^ UInt64(m))) }
                if h(1) < 0.35 { continue }
                let s = Double(j) * d.trailStepMm
                let born = run.startS + runTime(d, s), life = 8 + 17 * h(2), tage = t - born
                if tage < 0 || tage >= life { continue }
                let q = along(d, s)
                let jitter = (h(3) - 0.5) * 0.4 * d.diameter
                var m = GlassDrop()
                m.xMm = q.x + across.x * jitter
                m.yMm = q.y + across.y * jitter
                m.radiusMm = 0.5 * d.diameter * (0.18 + 0.15 * h(4)) * (0.7 + 0.3 * fadeOf(tage, life).1)
                m.alpha = fadeOf(tage, life).1
                m.flow = down
                m.kind = 2
                m.id = mix64(d.base ^ (UInt64(j) << 40))
                drops.append(m)
            }
        }
    }
    drops.sort { a, b in
        let pa = a.kind == 1 ? 0 : a.kind == 0 ? 1 : 2, pb = b.kind == 1 ? 0 : b.kind == 0 ? 1 : 2
        if pa != pb { return pa < pb }
        if a.radiusMm != b.radiusMm { return a.radiusMm > b.radiusMm }
        if a.xMm != b.xMm { return a.xMm < b.xMm }
        return a.yMm < b.yMm
    }
    if drops.count > g.maxDrops {
        f.dropped = drops.count - g.maxDrops
        drops.removeLast(drops.count - g.maxDrops)
    }
    f.drops = drops
    return f
}
