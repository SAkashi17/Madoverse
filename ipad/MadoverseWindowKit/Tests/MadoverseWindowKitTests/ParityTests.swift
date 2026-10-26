// The same numbers as the Window (src/madoverse/glass_drops.cpp, motion.cpp, geometry.cpp). The expected values were
// printed on 2026-10-27 by a program linking those files, for the rain pack's motion.json and an iPad Air (4th
// generation) screen of 227.06 x 157.79 mm with the surface id "A".
import Foundation
import XCTest
import simd
@testable import MadoverseWindowKit

final class ParityTests: XCTestCase {
    var motion: MotionSpec!
    let surface = Surface(a: SIMD3(-0.11353, -0.078895, 0), b: SIMD3(0.11353, -0.078895, 0), c: SIMD3(-0.11353, 0.078895, 0))

    override func setUpWithError() throws {
        motion = try parseMotion(try fixture("motion.json"))
    }

    func testGlassSurface() {
        let g = GlassSurface(surface: surface, id: "A")
        XCTAssertEqual(g.widthMm, 227.06, accuracy: 1e-9)
        XCTAssertEqual(g.heightMm, 157.79, accuracy: 1e-9)
        XCTAssertEqual(g.gravity, SIMD2(0, -1))
        XCTAssertEqual(g.key, 10_296_733_624_335_244_565)
    }

    struct Expected {
        var t: Double, count: Int, strength: Double
        var first: [(Double, Double, Double, Double, Double, Double, Double, Int, UInt64)]
    }

    func testGlassDropsAsTheWindowDrawsThem() throws {
        let g = try XCTUnwrap(motion.glassDrops)
        let expected = [
            Expected(t: 0.7, count: 5, strength: 0.792928889, first: [
                (219.690307, 84.375665, 0.897039, 1, 0, -1, 1, 0, 8_311_094_514_437_684_212),
                (61.067956, 142.337611, 0.893368, 1, 0, -1, 1, 0, 6_982_786_927_900_516_368),
                (10.996052, 90.368387, 0.386318, 1, 0, -1, 1, 0, 582_819_475_050_390_688),
                (53.179679, 76.185126, 0.353172, 1, 0, -1, 1, 0, 3_339_802_135_819_147_410)]),
            Expected(t: 37.3, count: 164, strength: 0.717878982, first: [
                (49.701089, 88.906283, 1.861152, 1.6, 0.089801, -0.995960, 1, 1, 17_104_383_121_050_206_216),
                (185.770542, 25.011841, 1.452565, 1.6, -0.257954, -0.966157, 1, 1, 10_739_938_358_305_229_628),
                (66.927246, 106.818611, 1.440029, 1, 0.239190, -0.970973, 1, 1, 5_147_920_422_987_022_901),
                (221.448640, 21.958652, 1.403178, 1.6, -0.225421, -0.974261, 1, 1, 2_154_801_381_047_449_681)]),
            Expected(t: 301.1, count: 164, strength: 0.634256801, first: [
                (86.463480, 82.912040, 2.246345, 1, 0.659002, -0.752141, 1, 1, 7_397_535_596_200_874_095),
                (40.497083, 132.193593, 1.820150, 1.438152, -0.036307, -0.999341, 1, 1, 113_952_713_917_597_365),
                (188.037672, 25.247002, 1.589320, 1.6, 0.328423, -0.944531, 1, 1, 5_630_848_973_077_659_645),
                (156.430892, 45.821630, 1.407976, 1.469032, 0.331560, -0.943434, 1, 1, 14_233_813_524_477_453_674)]),
        ]
        let glass = GlassSurface(surface: surface, id: "A")
        for e in expected {
            let f = evaluateGlassDrops(g, wind: motion.wind, timeS: e.t, surface: glass)
            XCTAssertEqual(f.drops.count, e.count, "t=\(e.t)")
            XCTAssertEqual(f.dropped, 0)
            XCTAssertEqual(f.strength, e.strength, accuracy: 1e-9)
            for (d, x) in zip(f.drops, e.first) {
                XCTAssertEqual(d.xMm, x.0, accuracy: 1e-5)
                XCTAssertEqual(d.yMm, x.1, accuracy: 1e-5)
                XCTAssertEqual(d.radiusMm, x.2, accuracy: 1e-5)
                XCTAssertEqual(d.stretch, x.3, accuracy: 1e-5)
                XCTAssertEqual(d.flow.x, x.4, accuracy: 1e-5)
                XCTAssertEqual(d.flow.y, x.5, accuracy: 1e-5)
                XCTAssertEqual(d.alpha, x.6, accuracy: 1e-5)
                XCTAssertEqual(d.kind, x.7)
                XCTAssertEqual(d.id, x.8)
            }
        }
    }

    func testRainParticlesLightAndWind() throws {
        let f = evaluateMotion(motion, timeS: 12.5, origin: .zero)
        XCTAssertEqual(f.particles.count, 237)
        // The Window keeps the light's scale in single precision.
        XCTAssertEqual(f.lightScale.x, 1.002616167, accuracy: 1e-7)
        XCTAssertEqual(f.lightScale.y, 1.002092957, accuracy: 1e-7)
        XCTAssertEqual(f.lightScale.z, 1.001308084, accuracy: 1e-7)
        XCTAssertEqual(f.gust, 0, accuracy: 1e-12)
        let expected: [(Double, Double, Double, Double)] = [(-10.128877, 0.372436, -18.589934, 0.088681), (-8.283754, 1.403052, -16.945256, 0.079447),
                                                            (-1.358750, 0.301649, -23.739024, 0.099112)]
        for (p, e) in zip(f.particles, expected) {
            XCTAssertEqual(p.positionW.x, e.0, accuracy: 1e-5)
            XCTAssertEqual(p.positionW.y, e.1, accuracy: 1e-5)
            XCTAssertEqual(p.positionW.z, e.2, accuracy: 1e-5)
            XCTAssertEqual(p.size, e.3, accuracy: 1e-5)
            XCTAssertEqual(p.stretch, 8)
        }
        let g = try XCTUnwrap(motion.glassDrops)
        XCTAssertEqual(windGust(motion.wind, 100), 0.2, accuracy: 1e-9)
        XCTAssertEqual(windGust(motion.wind, 777.7), 0, accuracy: 1e-9)
        XCTAssertEqual(rainStrength(g, motion.wind, 100), 0.608814505, accuracy: 1e-9)
        XCTAssertEqual(rainStrength(g, motion.wind, 2000), 0.831751629, accuracy: 1e-9)
        XCTAssertEqual(rainLinkScale(motion, "rain_bed", 100), 0.608814505 / 0.85, accuracy: 1e-9)
        XCTAssertEqual(rainLinkScale(motion, "unlinked", 100), 1)
        XCTAssertEqual(evaluateMotion(motion, timeS: 12.5, origin: .zero, rainScale: 0).particles.count, 0)
    }

    func testParticleQuadsFaceTheOrigin() {
        let p = Particle(positionW: SIMD3(0, 0, -10), size: 0.04, colour: SIMD4(0.75, 0.78, 0.82, 0.55), stretch: 8)
        let q = particleQuads([p], faceW: .zero)
        XCTAssertEqual(q.vertices.count, 4)
        XCTAssertEqual(q.indices, [0, 1, 3, 0, 3, 2])
        // A streak: 0.005 m wide, 0.16 m long, upright, in the plane facing the origin.
        XCTAssertEqual(Double(q.vertices[1].position.x - q.vertices[0].position.x), 0.01, accuracy: 1e-6)
        XCTAssertEqual(Double(q.vertices[2].position.y - q.vertices[0].position.y), 0.32, accuracy: 1e-6)
        XCTAssertEqual(Double(q.vertices[0].position.z), -10, accuracy: 1e-6)
        XCTAssertEqual(Double(q.vertices[0].colour.w), 0.55, accuracy: 1e-6)
        XCTAssertEqual(Double(q.vertices[0].colour.x), srgbToLinear(0.75), accuracy: 1e-6)
    }

    func testWindowProjectionAsTheWindowMakesIt() throws {
        // geometry.cpp makeWindowProjection for the eye (0.05, -0.03, 0.42): OpenGL clip rows x, y and w.
        let p = try XCTUnwrap(windowProjection(surface, eye: SIMD3(0.05, -0.03, 0.42)))
        let m = p.viewProjection
        let rows: [(Int, SIMD4<Double>)] = [(0, SIMD4(3.699462697, 0, -0.440412226, 0)), (1, SIMD4(0, 5.323531276, 0.380252234, 0)), (3, SIMD4(0, 0, -1, 0.42))]
        for (r, expected) in rows {
            for c in 0..<4 { XCTAssertEqual(m[c][r], expected[c], accuracy: 1e-8, "row \(r) column \(c)") }
        }
        XCTAssertEqual(p.distance, 0.42, accuracy: 1e-12)
        // Reversed depth: 1 just behind the glass, falling towards 0 far away; in front of the glass is clipped.
        let eye = SIMD3<Double>(0.05, -0.03, 0.42)
        func depth(_ w: SIMD3<Double>) -> Double {
            let c = m * SIMD4(w, 1)
            return c.z / c.w
        }
        XCTAssertEqual(depth(SIMD3(0, 0, -1e-6)), 1, accuracy: 1e-3)
        XCTAssertGreaterThan(depth(SIMD3(0, 0, 0.01)), 1)
        XCTAssertLessThan(depth(SIMD3(0, 0, -1500)), 1e-3)
        XCTAssertGreaterThan(depth(SIMD3(0, 0, -1500)), 0)
        XCTAssertGreaterThan(depth(SIMD3(0, 0, -1)), depth(SIMD3(0, 0, -2)))
        // The screen's corners land on the picture's corners, whatever the eye.
        for e in [eye, SIMD3(-0.2, 0.15, 0.3), SIMD3(0, 0, 1.0)] {
            let q = try XCTUnwrap(windowProjection(surface, eye: e))
            let a = try XCTUnwrap(projectToPixel(q, width: 2360, height: 1640, world: surface.a))
            let b = try XCTUnwrap(projectToPixel(q, width: 2360, height: 1640, world: surface.b + (surface.c - surface.a)))
            XCTAssertEqual(a.x, 0, accuracy: 1e-6)
            XCTAssertEqual(a.y, 0, accuracy: 1e-6)
            XCTAssertEqual(b.x, 2360, accuracy: 1e-6)
            XCTAssertEqual(b.y, 1640, accuracy: 1e-6)
        }
        XCTAssertNil(windowProjection(surface, eye: SIMD3(0, 0, -0.1)))
        XCTAssertNil(windowProjection(surface, eye: SIMD3(0, 0, 0.01)))
    }
}
