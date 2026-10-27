// The globe the iPad's home is (the Mac's library globe, ui-design-brief.md 6 C, IdeaGlobe.dc.html; the user's decision
// of 2026-10-27): an orthographic view of the earth, the land it draws (Natural Earth 1:110m,
// third_party/natural-earth/), and the scenes' places. The functions of src/madoverse/globe.cpp, without a window.
// The view is the earth's rotation, so a pinch can keep the place under the fingers near the poles too (the least turn
// that carries it there, which may lean north a little); drags and flings turn it as the Mac's do, north up, by the
// latitude and longitude of the disc's middle within latitude limits (the user, 2026-10-27, after trying a free
// trackball: "回し方はさっきのに戻して"). A place is personal: nothing here logs one.
import Foundation
import simd

public struct LatLon: Sendable, Equatable, Codable {
    public var lat: Double   // -90..90, north +
    public var lon: Double   // -180..180, east +
    public init(lat: Double, lon: Double) {
        self.lat = lat
        self.lon = lon
    }
}

/// The face of the globe shown: the earth's turn, from the earth's axes (x to 0N 0E, y to 0N 90E, z to the north pole)
/// to the view's (x right, y up, z towards the viewer).
public struct GlobeView: Sendable, Equatable {
    public var rotation: simd_quatd

    /// North up, (lat0, lon0) in the middle of the disc.
    public init(lat0: Double = 24, lon0: Double = 120) {
        let p = lat0 * .pi / 180, l = lon0 * .pi / 180
        let east = SIMD3(-sin(l), cos(l), 0), north = SIMD3(-sin(p) * cos(l), -sin(p) * sin(l), cos(p))
        let up = SIMD3(cos(p) * cos(l), cos(p) * sin(l), sin(p))
        rotation = simd_normalize(simd_quatd(simd_double3x3(rows: [east, north, up])))
    }

    public init(rotation: simd_quatd) { self.rotation = simd_normalize(rotation) }

    /// The place in the middle of the disc.
    public var centre: LatLon {
        let w = rotation.inverse.act(SIMD3<Double>(0, 0, 1))
        return LatLon(lat: asin(min(max(w.z, -1), 1)) * 180 / .pi, lon: wrapLongitude(atan2(w.y, w.x) * 180 / .pi))
    }

    /// The same middle with north up, its latitude within latMin..latMax (after a pinch leaned it).
    public func northUp(latMin: Double = -90, latMax: Double = 90) -> GlobeView {
        let c = centre
        return GlobeView(lat0: min(max(c.lat, latMin), latMax), lon0: c.lon)
    }

    /// Turned about the view's own axis, by degrees.
    public func turned(about axis: SIMD3<Double>, degrees: Double) -> GlobeView {
        let l = simd_length(axis)
        guard l > 1e-12, degrees.isFinite, degrees != 0 else { return self }
        return GlobeView(rotation: simd_quatd(angle: degrees * .pi / 180, axis: axis / l) * rotation)
    }

    /// The earth spun about its own axis so the middle's longitude grows by degrees (the idle spin).
    public func spun(degrees: Double) -> GlobeView {
        GlobeView(rotation: rotation * simd_quatd(angle: -degrees * .pi / 180, axis: SIMD3(0, 0, 1)))
    }

    public static func == (a: GlobeView, b: GlobeView) -> Bool {
        abs(simd_dot(a.rotation.vector, b.rotation.vector)) > 1 - 1e-12   // q and -q are the same turn
    }
}

func earthVector(_ p: LatLon) -> SIMD3<Double> {
    let phi = p.lat * deg, lam = p.lon * deg
    return SIMD3(cos(phi) * cos(lam), cos(phi) * sin(lam), sin(phi))
}

/// A place on the disc of radius 1: x to the right, y up; on the front when z > 0.
public struct DiscPoint: Sendable, Equatable {
    public var x = 0.0, y = 0.0, z = 0.0
}

public typealias DiscPath = [SIMD2<Double>]

private let deg = Double.pi / 180
private let front = 1e-9

public func wrapLongitude(_ lon: Double) -> Double {
    guard lon.isFinite else { return 0 }
    var w = fmod(lon + 180, 360)
    if w < 0 { w += 360 }
    return w - 180
}

/// The orthographic projection, y up: the earth turned to the view, seen along its z.
public func globeProject(_ p: LatLon, _ v: GlobeView) -> DiscPoint {
    let d = v.rotation.act(earthVector(p))
    return DiscPoint(x: d.x, y: d.y, z: d.z)
}

/// The place under a point of the disc; nil outside it.
public func globeUnproject(_ x: Double, _ y: Double, _ v: GlobeView) -> LatLon? {
    let rho2 = x * x + y * y
    guard rho2 <= 1 else { return nil }
    let w = v.rotation.inverse.act(SIMD3(x, y, (1 - rho2).squareRoot()))
    return LatLon(lat: asin(min(max(w.z, -1), 1)) / deg, lon: wrapLongitude(atan2(w.y, w.x) / deg))
}

/// A ring of land (flat longitude, latitude pairs) on the disc: the ring clipped to the hemisphere in front, each run
/// that goes behind replaced by the disc's edge between where it leaves and where it comes back, the shorter way round.
/// (The Mac's globe carries hidden points to the edge along their own direction; on the iPad, 2026-10-27, that made
/// North America, mostly behind from (24N, 120E), wind once round the edge and fill the whole disc, so the even-odd
/// fill turned land into sea.) Empty when all of it is behind.
public func globeRing(_ lonLat: [Double], _ v: GlobeView) -> DiscPath {
    let n = lonLat.count / 2
    guard n >= 3 else { return [] }
    var pts: [DiscPoint] = []
    pts.reserveCapacity(n)
    for i in 0..<n { pts.append(globeProject(LatLon(lat: lonLat[2 * i + 1], lon: lonLat[2 * i]), v)) }
    guard let start = pts.firstIndex(where: { $0.z > front }) else { return [] }
    if pts.allSatisfy({ $0.z > front }) { return pts.map { SIMD2($0.x, $0.y) } }
    // Where the arc P-Q meets the edge (z = 0), on the unit circle.
    func crossing(_ p: DiscPoint, _ q: DiscPoint) -> SIMD2<Double> {
        let t = p.z / (p.z - q.z)
        let c = SIMD2(p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t)
        let l = (c.x * c.x + c.y * c.y).squareRoot()
        return l > 1e-12 ? c / l : SIMD2(1, 0)
    }
    var out: DiscPath = [SIMD2(pts[start].x, pts[start].y)]
    var exitAngle = 0.0
    for k in 0..<n {
        let i = (start + k) % n, j = (i + 1) % n
        let p = pts[i], q = pts[j]
        let pIn = p.z > front, qIn = q.z > front
        if pIn && qIn {
            if j != start { out.append(SIMD2(q.x, q.y)) }
        } else if pIn {
            let c = crossing(p, q)
            out.append(c)
            exitAngle = atan2(c.y, c.x)
        } else if qIn {
            let c = crossing(q, p)
            let entry = atan2(c.y, c.x)
            var delta = entry - exitAngle
            while delta > .pi { delta -= 2 * .pi }
            while delta <= -.pi { delta += 2 * .pi }
            let steps = max(1, Int((abs(delta) / (5 * deg)).rounded(.up)))
            for s in 1..<steps {
                let a = exitAngle + delta * Double(s) / Double(steps)
                out.append(SIMD2(cos(a), sin(a)))
            }
            out.append(c)
            if j != start { out.append(SIMD2(q.x, q.y)) }
        }
    }
    return out
}

/// A line on the disc: the runs on the front, pen up behind.
public func globePolyline(_ points: [LatLon], _ v: GlobeView) -> [DiscPath] {
    var out: [DiscPath] = []
    var run: DiscPath = []
    for p in points {
        let d = globeProject(p, v)
        if d.z > front {
            run.append(SIMD2(d.x, d.y))
        } else {
            if run.count >= 2 { out.append(run) }
            run.removeAll()
        }
    }
    if run.count >= 2 { out.append(run) }
    return out
}

/// Meridians every 20 degrees, parallels every 20 degrees to 60 without the equator (drawn on its own).
public func globeGraticule(_ v: GlobeView) -> [DiscPath] {
    var out: [DiscPath] = []
    for lon in stride(from: -180, to: 180, by: 20) {
        out += globePolyline(stride(from: -84, through: 84, by: 4).map { LatLon(lat: Double($0), lon: Double(lon)) }, v)
    }
    for lat in stride(from: -60, through: 60, by: 20) where lat != 0 {
        out += globePolyline(stride(from: -180, through: 180, by: 4).map { LatLon(lat: Double(lat), lon: Double($0)) }, v)
    }
    return out
}

public func globeEquator(_ v: GlobeView) -> [DiscPath] {
    globePolyline(stride(from: -180, through: 180, by: 4).map { LatLon(lat: 0, lon: Double($0)) }, v)
}

/// The nearest place well on the front within radius (disc units) of (x, y); nil when none.
public func globeHit(_ places: [LatLon], _ v: GlobeView, x: Double, y: Double, radius: Double) -> Int? {
    var best: Int?
    var bestD = radius * radius
    for (i, p) in places.enumerated() {
        let d = globeProject(p, v)
        if d.z <= 0.02 { continue }
        let dd = (d.x - x) * (d.x - x) + (d.y - y) * (d.y - y)
        if dd <= bestD {
            bestD = dd
            best = i
        }
    }
    return best
}

/// The view that brings a place to the front, a little above it (lat x 0.8 within -10..55).
public func globeFocus(_ p: LatLon) -> GlobeView {
    GlobeView(lat0: min(max(p.lat * 0.8, -10), 55), lon0: wrapLongitude(p.lon))
}

/// One eased step towards a target view, the shorter way round (spherical interpolation).
public func globeStep(_ from: GlobeView, _ target: GlobeView, rate r0: Double) -> GlobeView {
    let r = min(max(r0, 0), 1)
    var t = target.rotation
    if simd_dot(from.rotation.vector, t.vector) < 0 { t = simd_quatd(vector: -t.vector) }
    return GlobeView(rotation: simd_slerp(from.rotation, t, r))
}

/// A drag from a start view: dx to the right and dy downwards, in points, on a globe of radiusPoints (0.3 and 0.25
/// degrees per point at a radius of 330), north up, the middle's latitude within latMin..latMax.
public func globeDrag(_ start: GlobeView, dx: Double, dy: Double, radiusPoints: Double, latMin: Double = -30, latMax: Double = 70) -> GlobeView {
    let r = max(radiusPoints, 1)
    let c = start.centre
    return GlobeView(lat0: min(max(c.lat + dy * 82.5 / r, latMin), latMax), lon0: wrapLongitude(c.lon - dx * 99 / r))
}

public let globeSpinDegPerS = 1.2

/// A fling (2026-10-27, the user: the globe keeps turning after the finger lets go): the turning speed, in degrees a
/// second (latitude, longitude), that the finger's speed when it lets go (points a second) gave the globe while it was
/// dragging (globeDrag's scale), at most 720 degrees a second.
public func globeFlingRate(vx: Double, vy: Double, radiusPoints: Double) -> SIMD2<Double> {
    let r = max(radiusPoints, 1)
    var rate = SIMD2(vy * 82.5 / r, -vx * 99 / r)
    let speed = (rate.x * rate.x + rate.y * rate.y).squareRoot()
    if speed > 720 { rate *= 720 / speed }
    return rate.x.isFinite && rate.y.isFinite ? rate : .zero
}

/// The globe's size against its usual size after a pinch (2026-10-27, the user: two fingers zoom in): the size when
/// the pinch began times the pinch's magnification, within 0.8 (a little smaller) .. 5 (a region fills the screen).
public let globeZoomRange = 0.8...5.0
public func globeZoomed(_ start: Double, by magnification: Double) -> Double {
    guard magnification.isFinite, magnification > 0, start.isFinite else { return min(max(start.isFinite ? start : 1, globeZoomRange.lowerBound), globeZoomRange.upperBound) }
    return min(max(start * magnification, globeZoomRange.lowerBound), globeZoomRange.upperBound)
}

/// The view that shows `place` at the disc point `at` (disc units): `start` turned by the least turn that carries the
/// place from where it is to there. A pinch keeps the place under the fingers while the globe grows (2026-10-27, the
/// user: zoom where the fingers are); the same near the poles as anywhere. Nil when `at` is outside the disc.
public func globeKeep(_ place: LatLon, at: SIMD2<Double>, from start: GlobeView) -> GlobeView? {
    let rho2 = at.x * at.x + at.y * at.y
    guard rho2 <= 1 else { return nil }
    let now = simd_normalize(start.rotation.act(earthVector(place)))
    let there = SIMD3(at.x, at.y, (1 - rho2).squareRoot())
    if simd_dot(now, there) < -1 + 1e-9 { return nil }   // the place right behind: no single least turn
    return GlobeView(rotation: simd_quatd(from: now, to: there) * start.rotation)
}

/// What is left of a fling's speed after a second (it slows smoothly to a stop in about two seconds).
public let globeFlingLeftPerS = 0.08
/// Below this speed (degrees a second) a fling has stopped.
public let globeFlingStopDegPerS = 1.5

/// One step of a fling: the view turned by the rate over dt (north up), the rate slowed; at a latitude limit the rate
/// across stops there. Returns nil for the rate when the fling has stopped.
public func globeFlingStep(_ view: GlobeView, rate: SIMD2<Double>, dt: Double, latMin: Double = -30, latMax: Double = 70) -> (GlobeView, SIMD2<Double>?) {
    let k = pow(globeFlingLeftPerS, dt)
    // The distance turned over dt with the speed falling exponentially: rate x (1 - k) / ln(1 / left).
    let travel = rate * ((1 - k) / -log(globeFlingLeftPerS))
    let c = view.centre
    var lat = c.lat + travel.x
    var next = rate * k
    if lat <= latMin || lat >= latMax {
        lat = min(max(lat, latMin), latMax)
        next.x = 0
    }
    let out = GlobeView(lat0: lat, lon0: wrapLongitude(c.lon + travel.y))
    let speed = (next.x * next.x + next.y * next.y).squareRoot()
    return (out, speed < globeFlingStopDegPerS ? nil : next)
}

/// nil when the place is valid, else why not.
public func placeProblem(lat: Double, lon: Double) -> String? {
    if !lat.isFinite || !lon.isFinite { return "the place must be two numbers" }
    if lat < -90 || lat > 90 { return "the latitude must be within -90..90" }
    if lon < -180 || lon > 180 { return "the longitude must be within -180..180" }
    return nil
}

/// To 0.01 degree (about 1 km): no more is kept.
public func roundPlace(_ p: LatLon) -> LatLon {
    LatLon(lat: (p.lat * 100).rounded() / 100, lon: (p.lon * 100).rounded() / 100)
}

/// "35.40°N 138.70°E"
public func placeText(_ p: LatLon) -> String {
    let r = roundPlace(p)
    return String(format: "%.2f°%@ %.2f°%@", abs(r.lat), r.lat < 0 ? "S" : "N", abs(r.lon), r.lon < 0 ? "W" : "E")
}

/// The land (third_party/natural-earth/ne_110m_land.json), checked as untrusted: schema 1, rings of at least three
/// points, numbers within range, bounded sizes.
public struct Land: Sendable {
    public var name = "", version = "", license = ""
    public var rings: [[Double]] = []   // flat longitude, latitude pairs
    public var points: Int { rings.reduce(0) { $0 + $1.count / 2 } }
    public init() {}
}

public func parseLand(_ data: Data) throws -> Land {
    guard data.count <= 4 << 20 else { throw PackError("the land file is larger than 4 MiB") }
    guard let root = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { throw PackError("the land file is not an object") }
    guard (root["schema_version"] as? NSNumber)?.intValue == 1 else { throw PackError("the land file's schema_version must be 1") }
    var land = Land()
    land.name = root["name"] as? String ?? ""
    land.version = root["version"] as? String ?? ""
    land.license = root["license"] as? String ?? ""
    guard let rings = root["rings"] as? [Any] else { throw PackError("the land file has no rings") }
    guard rings.count <= 4000 else { throw PackError("the land file has too many rings") }
    var points = 0
    for ring in rings {
        guard let items = ring as? [Any], items.count % 2 == 0, items.count >= 6 else {
            throw PackError("a ring of the land must be at least three longitude, latitude pairs")
        }
        var flat: [Double] = []
        flat.reserveCapacity(items.count)
        for (i, item) in items.enumerated() {
            guard let n = item as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID() else { throw PackError("a ring of the land holds something that is not a number") }
            let value = n.doubleValue, limit = i % 2 == 0 ? 180.0 : 90.0
            guard value >= -limit, value <= limit else { throw PackError("a point of the land is out of range") }
            flat.append(value)
        }
        points += flat.count / 2
        guard points <= 200_000 else { throw PackError("the land file has too many points") }
        land.rings.append(flat)
    }
    return land
}
