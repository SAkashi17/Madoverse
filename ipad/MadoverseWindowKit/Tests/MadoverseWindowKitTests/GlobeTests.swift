// The globe (as the Mac's madoverse-globe-test checks it): the projection and its inverse, rings and lines on the disc,
// hits only on the front, focus, the short way round, drags, places and their text, the land file (the repo's own and
// bad ones), and where scenes sit: the user's places, a taken-away place, the provenance's, the Mac's defaults, a photo's
// GPS.
import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers
import XCTest
import simd
@testable import MadoverseWindowKit

final class GlobeTests: XCTestCase {
    func testProjection() {
        let v = GlobeView(lat0: 0, lon0: 0)
        var d = globeProject(LatLon(lat: 0, lon: 0), v)
        XCTAssertEqual(d.x, 0, accuracy: 1e-12); XCTAssertEqual(d.z, 1, accuracy: 1e-12)
        d = globeProject(LatLon(lat: 0, lon: 90), v)
        XCTAssertEqual(d.x, 1, accuracy: 1e-12)
        XCTAssertEqual(globeProject(LatLon(lat: 90, lon: 0), v).y, 1, accuracy: 1e-12)
        XCTAssertLessThan(globeProject(LatLon(lat: 0, lon: 180), v).z, -0.99)
        let tilted = GlobeView(lat0: 35, lon0: 140)
        for lat in stride(from: -60.0, through: 60, by: 15) {
            for lon in stride(from: 100.0, through: 180, by: 20) {
                let p = globeProject(LatLon(lat: lat, lon: lon), tilted)
                guard p.z > 0 else { continue }
                let back = globeUnproject(p.x, p.y, tilted)
                XCTAssertEqual(back?.lat ?? 999, lat, accuracy: 1e-7)
                XCTAssertEqual(wrapLongitude((back?.lon ?? 0) - lon), 0, accuracy: 1e-7)
            }
        }
        XCTAssertNil(globeUnproject(0.8, 0.8, tilted))
        XCTAssertEqual(wrapLongitude(190), -170, accuracy: 1e-12)
        XCTAssertEqual(wrapLongitude(-190), 170, accuracy: 1e-12)
    }

    func testRingsAndLines() {
        let v = GlobeView(lat0: 0, lon0: 0)
        XCTAssertEqual(globeRing([-10, -10, 10, -10, 10, 10, -10, 10], v).count, 4)
        XCTAssertTrue(globeRing([170, -10, 179, -10, 179, 10], v).isEmpty, "all behind")
        let across = globeRing([80, 0, 100, 0, 100, 10, 80, 10], v)
        for p in across { XCTAssertLessThanOrEqual((p.x * p.x + p.y * p.y).squareRoot(), 1 + 1e-9) }
        XCTAssertGreaterThan(across.count, 3, "the part in front, closed along the edge")
        XCTAssertLessThan(abs(area(across)), 0.05)
        let equator = stride(from: -180, through: 180, by: 10).map { LatLon(lat: 0, lon: Double($0)) }
        let runs = globePolyline(equator, v)
        XCTAssertEqual(runs.count, 1)
        XCTAssertEqual(runs[0].count, 17)
        XCTAssertEqual(globePolyline(equator, GlobeView(lat0: 0, lon0: 180)).count, 2)
        XCTAssertGreaterThan(globeGraticule(GlobeView()).count, 10)
        XCTAssertFalse(globeEquator(GlobeView()).isEmpty)
    }

    func area(_ p: DiscPath) -> Double {
        var a = 0.0
        for i in p.indices { let q = p[(i + 1) % p.count]; a += p[i].x * q.y - q.x * p[i].y }
        return a / 2
    }

    func testTheLandStaysLand() throws {
        // 2026-10-27: from (24N, 120E) North America, mostly behind, wound once round the edge and filled the disc.
        let repo = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
            .deletingLastPathComponent().deletingLastPathComponent()
        let land = try parseLand(try Data(contentsOf: repo.appendingPathComponent("third_party/natural-earth/ne_110m_land.json")))
        for lat0 in stride(from: -30.0, through: 70, by: 25) {
            for lon0 in stride(from: -180.0, to: 180, by: 30) {
                var total = 0.0
                for ring in land.rings {
                    let p = globeRing(ring, GlobeView(lat0: lat0, lon0: lon0))
                    guard p.count >= 3 else { continue }
                    let a = abs(area(p))
                    XCTAssertLessThan(a, 0.8 * Double.pi, "a ring covering the disc from (\(lat0), \(lon0))")
                    total += a
                }
                // Land is about 29% of the earth: never most of the disc.
                XCTAssertLessThan(total, 0.75 * Double.pi, "(\(lat0), \(lon0))")
            }
        }
        // Antarctica seen from the south: a cap at the bottom of the disc.
        let antarctica = try XCTUnwrap(land.rings.first { $0.enumerated().filter { $0.offset % 2 == 1 }.allSatisfy { $0.element < -60 } && $0.count > 600 })
        let cap = globeRing(antarctica, GlobeView(lat0: -30, lon0: 0))
        XCTAssertFalse(cap.isEmpty)
        XCTAssertLessThan(cap.map(\.y).max() ?? 0, 0, "below the middle of the disc")
    }

    func testHitsFocusStepsAndDrags() {
        let places = [LatLon(lat: 35.4, lon: 138.7), LatLon(lat: 34.68, lon: 135.19), LatLon(lat: 36.39, lon: 25.46)]
        let v = globeFocus(places[0])
        let fuji = globeProject(places[0], v), kobe = globeProject(places[1], v), santorini = globeProject(places[2], v)
        XCTAssertEqual(globeHit(places, v, x: fuji.x, y: fuji.y, radius: 0.02), 0)
        XCTAssertEqual(globeHit(places, v, x: kobe.x + 0.005, y: kobe.y, radius: 0.02), 1)
        XCTAssertNil(globeHit(places, v, x: 0.9, y: -0.9, radius: 0.02))
        XCTAssertLessThanOrEqual(santorini.z, 0.02)
        XCTAssertNotEqual(globeHit(places, v, x: santorini.x, y: santorini.y, radius: 0.5), 2)
        XCTAssertEqual(v.centre.lat, 35.4 * 0.8, accuracy: 1e-9)
        XCTAssertEqual(v.centre.lon, 138.7, accuracy: 1e-9)
        XCTAssertEqual(globeFocus(LatLon(lat: 80, lon: 10)).centre.lat, 55, accuracy: 1e-9)
        XCTAssertEqual(globeFocus(LatLon(lat: -60, lon: 10)).centre.lat, -10, accuracy: 1e-9)
        // Easing goes the short way round (across 180, not through 0) and arrives.
        XCTAssertEqual(abs(globeStep(GlobeView(lat0: 0, lon0: 170), GlobeView(lat0: 0, lon0: -170), rate: 0.5).centre.lon), 180, accuracy: 1e-9)
        var s = GlobeView(lat0: 0, lon0: 0)
        for _ in 0..<400 { s = globeStep(s, GlobeView(lat0: 40, lon0: 100), rate: 0.12) }
        XCTAssertEqual(s, GlobeView(lat0: 40, lon0: 100))
        // A drag across at the equator turns the middle westwards, as the Mac's.
        let d = globeDrag(GlobeView(lat0: 0, lon0: 120), dx: 330, dy: 0, radiusPoints: 330)
        XCTAssertEqual(d.centre.lon, 21, accuracy: 1e-9)
        XCTAssertEqual(d.centre.lat, 0, accuracy: 1e-9)
        // A drag down from 60N carries the middle over the north pole to the other side (2026-10-27: it stopped at 70).
        let over = globeDrag(GlobeView(lat0: 60, lon0: 0), dx: 0, dy: 660, radiusPoints: 330)   // 165 degrees
        XCTAssertEqual(over.centre.lat, -45, accuracy: 1e-9)
        XCTAssertEqual(abs(over.centre.lon), 180, accuracy: 1e-9)
        let north = globeProject(LatLon(lat: 90, lon: 0), over)
        XCTAssertLessThan(north.y, 0, "upside down: the north pole below the middle")
        // Drags at the pole itself turn smoothly: a small drag is a small turn.
        let atPole = GlobeView(lat0: 89.9, lon0: 0)
        for (dx, dy) in [(5.0, 0.0), (0.0, 5.0), (-3.0, 4.0)] {
            let t = globeDrag(atPole, dx: dx, dy: dy, radiusPoints: 330)
            let a = earthVectorOf(atPole.centre), b = earthVectorOf(t.centre)
            XCTAssertLessThan(acos(min(1, simd_dot(a, b))) * 180 / .pi, 2, "(\(dx), \(dy))")
        }
    }

    func testFling() {
        // A finger leaving at 330 points a second to the right on a globe of radius 330: 99 degrees a second about the
        // view's up (the surface goes right, the middle westwards).
        let rate = globeFlingRate(vx: 330, vy: 0, radiusPoints: 330)
        XCTAssertEqual(rate.y, 99, accuracy: 1e-9)
        XCTAssertEqual(rate.x, 0, accuracy: 1e-9)
        XCTAssertEqual(globeFlingRate(vx: 0, vy: 330, radiusPoints: 330).x, 82.5, accuracy: 1e-9)
        let capped = globeFlingRate(vx: 100_000, vy: 0, radiusPoints: 330)
        XCTAssertEqual((capped.x * capped.x + capped.y * capped.y).squareRoot(), 720, accuracy: 1e-9)
        XCTAssertEqual(globeFlingRate(vx: .nan, vy: 0, radiusPoints: 330), .zero)
        // It turns on, slows, and stops in a couple of seconds; small steps or one big step go as far.
        var v = GlobeView(lat0: 0, lon0: 0)
        var r: SIMD2<Double>? = rate
        var t = 0.0
        while let current = r, t < 10 {
            (v, r) = globeFlingStep(v, rate: current, dt: 1.0 / 60)
            t += 1.0 / 60
        }
        XCTAssertNil(r)
        XCTAssertLessThan(t, 3)
        XCTAssertLessThan(v.centre.lon, -30, "it went on westwards after the finger let go")
        let whole = 99 / -log(globeFlingLeftPerS)   // the whole distance of an endless slow-down
        XCTAssertEqual(-v.centre.lon, whole, accuracy: 2)
        let (once, _) = globeFlingStep(GlobeView(lat0: 20, lon0: 0), rate: rate, dt: 0.5)
        var steps = GlobeView(lat0: 20, lon0: 0)
        var rr: SIMD2<Double>? = rate
        for _ in 0..<30 { if let c = rr { (steps, rr) = globeFlingStep(steps, rate: c, dt: 0.5 / 30) } }
        XCTAssertEqual(once, steps)
        // A fling downwards goes on over the north pole.
        var up = GlobeView(lat0: 60, lon0: 0)
        var down: SIMD2<Double>? = SIMD2(300, 0)
        while let c = down { (up, down) = globeFlingStep(up, rate: c, dt: 1.0 / 60) }
        XCTAssertGreaterThan(abs(up.centre.lon), 90, "past the pole, on the other side")
    }

    func testZoom() {
        XCTAssertEqual(globeZoomed(1, by: 2), 2)
        XCTAssertEqual(globeZoomed(2, by: 0.5), 1)
        XCTAssertEqual(globeZoomed(4, by: 3), 5, "at most 5")
        XCTAssertEqual(globeZoomed(1, by: 0.1), 0.8, "at least 0.8")
        XCTAssertEqual(globeZoomed(2, by: .nan), 2)
        XCTAssertEqual(globeZoomed(2, by: 0), 2)
    }

    func testPinchKeepsThePlaceUnderTheFingers() throws {
        // Fingers over Kyushu on the usual globe; the globe grows twice: Kyushu half as far from the middle.
        let start = GlobeView(lat0: 24, lon0: 120)
        let kyushu = LatLon(lat: 32.8, lon: 130.7)
        let p = globeProject(kyushu, start)
        let kept = try XCTUnwrap(globeKeep(kyushu, at: SIMD2(p.x / 2, p.y / 2), from: start))
        let q = globeProject(kyushu, kept)
        XCTAssertEqual(q.x, p.x / 2, accuracy: 1e-6)
        XCTAssertEqual(q.y, p.y / 2, accuracy: 1e-6)
        XCTAssertGreaterThan(q.z, 0)
        XCTAssertNotNil(globeKeep(kyushu, at: SIMD2(0, 0), from: start), "to the middle at five times")
        // Iceland near the edge, to the middle; a place behind cannot be put on the front's edge beyond the disc.
        XCTAssertNotNil(globeKeep(LatLon(lat: 64.1, lon: -21.9), at: SIMD2(0.1, 0.1), from: GlobeView(lat0: 40, lon0: -40)))
        XCTAssertNil(globeKeep(kyushu, at: SIMD2(0.9, 0.9), from: start), "outside the disc")
        // Near the poles as anywhere (2026-10-27: a pinch near a pole went wrong): the pole itself, and a place just past it.
        for place in [LatLon(lat: 90, lon: 0), LatLon(lat: 89.5, lon: 170), LatLon(lat: -88, lon: -40)] {
            let from = globeFocus(LatLon(lat: place.lat > 0 ? 70 : -70, lon: place.lon))
            let p0 = globeProject(place, from)
            guard p0.z > 0 else { continue }
            for k in [1.5, 3.0, 5.0] {
                let kept = try XCTUnwrap(globeKeep(place, at: SIMD2(p0.x / k, p0.y / k), from: from))
                let q = globeProject(place, kept)
                XCTAssertEqual(q.x, p0.x / k, accuracy: 1e-9)
                XCTAssertEqual(q.y, p0.y / k, accuracy: 1e-9)
            }
        }
    }

    func earthVectorOf(_ p: LatLon) -> SIMD3<Double> {
        let phi = p.lat * .pi / 180, lam = p.lon * .pi / 180
        return SIMD3(cos(phi) * cos(lam), cos(phi) * sin(lam), sin(phi))
    }

    func testTheViewIsTheMacsWithNorthUp() {
        // North up, the view is the Mac's orthographic projection (Snyder 20): the same numbers.
        for (lat0, lon0) in [(24.0, 120.0), (-30.0, -170.0), (70.0, 10.0), (0.0, 0.0)] {
            let v = GlobeView(lat0: lat0, lon0: lon0)
            XCTAssertEqual(v.centre.lat, lat0, accuracy: 1e-9)
            XCTAssertEqual(wrapLongitude(v.centre.lon - lon0), 0, accuracy: 1e-9)
            for p in [LatLon(lat: 35.4, lon: 138.7), LatLon(lat: -33.9, lon: 151.2), LatLon(lat: 64.1, lon: -21.9)] {
                let phi = p.lat * .pi / 180, lam = (p.lon - lon0) * .pi / 180, phi0 = lat0 * .pi / 180
                let d = globeProject(p, v)
                XCTAssertEqual(d.x, cos(phi) * sin(lam), accuracy: 1e-12)
                XCTAssertEqual(d.y, cos(phi0) * sin(phi) - sin(phi0) * cos(phi) * cos(lam), accuracy: 1e-12)
                XCTAssertEqual(d.z, sin(phi0) * sin(phi) + cos(phi0) * cos(phi) * cos(lam), accuracy: 1e-12)
            }
        }
        // The spin: the middle's longitude grows, north stays up.
        let spun = GlobeView(lat0: 24, lon0: 120).spun(degrees: 10)
        XCTAssertEqual(spun, GlobeView(lat0: 24, lon0: 130))
    }

    func testPlaces() {
        XCTAssertNil(placeProblem(lat: 35.4, lon: 138.7))
        XCTAssertNotNil(placeProblem(lat: 90.01, lon: 0))
        XCTAssertNotNil(placeProblem(lat: 0, lon: -181))
        XCTAssertNotNil(placeProblem(lat: .nan, lon: 0))
        let r = roundPlace(LatLon(lat: 35.4123, lon: 138.7251))
        XCTAssertEqual(r.lat, 35.41, accuracy: 1e-12)
        XCTAssertEqual(r.lon, 138.73, accuracy: 1e-12)
        XCTAssertEqual(placeText(LatLon(lat: 35.4, lon: 138.7)), "35.40°N 138.70°E")
        XCTAssertEqual(placeText(LatLon(lat: -33.87, lon: -151.21)), "33.87°S 151.21°W")
        XCTAssertEqual(placeText(LatLon(lat: -0.001, lon: 0)), "0.00°N 0.00°E")
    }

    func testTheLandFile() throws {
        // The repo's own: third_party/natural-earth/ne_110m_land.json.
        let repo = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
            .deletingLastPathComponent().deletingLastPathComponent()
        let land = try parseLand(try Data(contentsOf: repo.appendingPathComponent("third_party/natural-earth/ne_110m_land.json")))
        XCTAssertEqual(land.rings.count, 128)
        XCTAssertEqual(land.points, 5001)
        XCTAssertEqual(land.version, "5.1.2")
        let small = try parseLand(Data(#"{"schema_version":1,"name":"t","rings":[[0,0,1,0,1,1],[10,10,11,10,11,11]]}"#.utf8))
        XCTAssertEqual(small.points, 6)
        for bad in [#"{"schema_version":2,"rings":[]}"#, #"{"schema_version":1}"#, #"{"schema_version":1,"rings":[[0,0,1,0]]}"#,
                    #"{"schema_version":1,"rings":[[0,0,1,0,200,0]]}"#, #"{"schema_version":1,"rings":[[0,0,1,0,1,"x"]]}"#, "[]", "nonsense"] {
            XCTAssertThrowsError(try parseLand(Data(bad.utf8)), bad)
        }
    }

    func testWhereScenesSit() throws {
        let dir = try temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: dir) }
        func pack(_ id: String, provenance: String?) throws -> WindowPack {
            let d = dir.appendingPathComponent(id)
            try FileManager.default.createDirectory(at: d, withIntermediateDirectories: true)
            if let provenance { try Data(provenance.utf8).write(to: d.appendingPathComponent("provenance.json")) }
            var p = try WindowPack.parse(manifest: try manifest { $0["id"] = id }, directory: d)
            p.id = id
            return p
        }
        let fuji = try pack("door_fuji", provenance: #"{"schema_version":1,"sources":[]}"#)
        let made = try pack("made", provenance: #"{"place":{"lat":10.123,"lon":-20.5,"source":"authored"}}"#)
        let bad = try pack("bad", provenance: #"{"place":{"lat":100,"lon":0}}"#)
        let photo = try pack("photo_1", provenance: nil)
        var book = PlaceBook()
        XCTAssertEqual(book.place(of: fuji), ScenePlace(lat: 35.51, lon: 138.76, source: .authored), "the Mac's default for an old pack")
        XCTAssertEqual(book.place(of: made), ScenePlace(lat: 10.12, lon: -20.5, source: .authored), "the provenance's, rounded")
        XCTAssertNil(book.place(of: bad))
        XCTAssertNil(book.place(of: photo))
        book.set("photo_1", ScenePlace(lat: 26.2125, lon: 127.6809, source: .exif))
        book.set("door_fuji", nil)
        book.set("made", ScenePlace(lat: 1, lon: 2, source: .manual))
        XCTAssertEqual(book.place(of: photo), ScenePlace(lat: 26.21, lon: 127.68, source: .exif))
        XCTAssertNil(book.place(of: fuji), "taken away")
        XCTAssertEqual(book.place(of: made)?.source, .manual)
        // Saved and read back; a bad entry reads as none; an authored entry is never taken from the file.
        let file = dir.appendingPathComponent("support/places.json")
        try book.save(file)
        XCTAssertEqual(PlaceBook.load(file), book)
        try Data(#"{"schema_version":1,"places":{"a":{"lat":999,"lon":0,"source":"manual"},"b":{"lat":1,"lon":1,"source":"authored"},"c":null}}"#.utf8).write(to: file)
        let read = PlaceBook.load(file)
        XCTAssertNil(read.places["a"])
        XCTAssertNil(read.places["b"])
        XCTAssertEqual(read.places["c"], .some(nil))
        XCTAssertEqual(PlaceBook.load(dir.appendingPathComponent("none.json")), PlaceBook())
        book.forget("door_fuji")
        XCTAssertEqual(book.place(of: fuji)?.source, .authored)
    }

    func testAPhotosGPS() throws {
        func jpeg(_ gps: [CFString: Any]?) throws -> Data {
            let image = try rgbImage([UInt8](repeating: 128, count: 8 * 6 * 3), width: 8, height: 6)
            let out = NSMutableData()
            let dest = try XCTUnwrap(CGImageDestinationCreateWithData(out, UTType.jpeg.identifier as CFString, 1, nil))
            CGImageDestinationAddImage(dest, image, (gps.map { [kCGImagePropertyGPSDictionary: $0] } ?? [:]) as CFDictionary)
            XCTAssertTrue(CGImageDestinationFinalize(dest))
            return out as Data
        }
        let naha = try jpeg([kCGImagePropertyGPSLatitude: 26.2125, kCGImagePropertyGPSLatitudeRef: "N", kCGImagePropertyGPSLongitude: 127.6809,
                             kCGImagePropertyGPSLongitudeRef: "E"])
        XCTAssertEqual(photoPlace(naha), LatLon(lat: 26.21, lon: 127.68))
        let sydney = try jpeg([kCGImagePropertyGPSLatitude: 33.8688, kCGImagePropertyGPSLatitudeRef: "S", kCGImagePropertyGPSLongitude: 151.2093,
                               kCGImagePropertyGPSLongitudeRef: "E"])
        XCTAssertEqual(photoPlace(sydney), LatLon(lat: -33.87, lon: 151.21))
        let lima = try jpeg([kCGImagePropertyGPSLatitude: 12.0464, kCGImagePropertyGPSLatitudeRef: "S", kCGImagePropertyGPSLongitude: 77.0428,
                             kCGImagePropertyGPSLongitudeRef: "W"])
        XCTAssertEqual(photoPlace(lima), LatLon(lat: -12.05, lon: -77.04))
        XCTAssertNil(photoPlace(try jpeg(nil)))
    }

    func testThumbnail() throws {
        let dir = try temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = dir.appendingPathComponent("lib")
        var options = FlatPhotoOptions(title: "t", rights: PhotoRights(author: "a", confirmed: true))
        options.backgroundWidth = 128
        let made = try makeFlatPhotoPack(try makeJpeg(width: 64, height: 48, focal35: 26), options: options, library: library)
        let pack = try WindowPack.load(directory: made.directory)
        let cache = dir.appendingPathComponent("cache")
        let image = try XCTUnwrap(cachedThumbnail(pack, cache: cache))
        XCTAssertEqual(image.width, 480)
        XCTAssertEqual(image.height, 300)
        XCTAssertTrue(FileManager.default.fileExists(atPath: cache.appendingPathComponent("\(pack.id)-1.jpg").path))
        XCTAssertNotNil(cachedThumbnail(pack, cache: cache), "read back from the cache")
    }
}
