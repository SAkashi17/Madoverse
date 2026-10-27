// The eye (SPEC 10.4-10.6) and the iPad's geometry: the filter, the prediction's speed weight, the z rules along the
// camera's ray, losing the face, the screen and camera per orientation, and finding the camera's axes from synthetic
// frames (no camera is opened).
import Foundation
import XCTest
import simd
@testable import MadoverseWindowKit

final class EyeTests: XCTestCase {
    func testKalmanFollowsASteadyMove() {
        var k = AxisKalman()
        for i in 0...120 {
            let t = Double(i) / 60
            k.update(0.1 + 0.2 * t, at: t, noise: 0.003, accel: 2)
        }
        XCTAssertEqual(k.p, 0.5, accuracy: 0.002)
        XCTAssertEqual(k.v, 0.2, accuracy: 0.02)
        // A gap longer than 0.25 s starts again at the measurement.
        k.update(0.0, at: 5, noise: 0.003, accel: 2)
        XCTAssertEqual(k.p, 0)
        XCTAssertEqual(k.v, 0)
    }

    func testPredictionOnlyWhenTheEyeMoves() {
        let e = EyeEstimator()
        let camera = SIMD3<Double>(-0.119, 0, 0)
        for i in 0...60 { e.measure(SIMD3(0.02, 0.01, 0.4), camera: camera, at: Double(i) / 60) }
        let still = e.eye(at: 1.05)
        XCTAssertEqual(still.x, 0.02, accuracy: 1e-3)
        XCTAssertEqual(e.state, .tracking)
        let moving = EyeEstimator()
        for i in 0...60 { moving.measure(SIMD3(0.3 * Double(i) / 60, 0, 0.4), camera: camera, at: Double(i) / 60) }
        // 0.3 m/s, 50 ms ahead of the last measurement: about 1.5 cm further.
        XCTAssertEqual(moving.eye(at: 1.05).x, 0.315, accuracy: 0.003)
        XCTAssertEqual(moving.eye(at: 1.25).x, 0.3 + 0.3 * moving.config.predictionCap, accuracy: 0.004, "capped")
    }

    func testZRulesMoveAlongTheCameraRay() {
        let e = EyeEstimator()
        e.reference = SIMD3(0, 0, 0.4)
        let camera = SIMD3<Double>(0, 0.12, 0)
        let measured = SIMD3<Double>(0.1, 0.02, 0.5)
        e.zMode = .tracked
        XCTAssertEqual(e.applyZRule(measured, camera: camera, at: 0), measured)
        e.zMode = .fixed
        let fixed = e.applyZRule(measured, camera: camera, at: 0)
        XCTAssertEqual(fixed.z, 0.4, accuracy: 1e-12)
        // On the ray from the camera: the same direction, 0.8 of the way.
        XCTAssertEqual(fixed.x, 0.08, accuracy: 1e-12)
        XCTAssertEqual(fixed.y, 0.12 + (0.02 - 0.12) * 0.8, accuracy: 1e-12)
        e.zMode = .smoothed
        e.reset()
        var last = SIMD3<Double>.zero
        for i in 0...600 { last = e.applyZRule(measured, camera: camera, at: Double(i) / 60) }
        // Settled: halfway between the reference and the measured distance.
        XCTAssertEqual(last.z, 0.45, accuracy: 1e-3)
    }

    func testLosingTheFace() {
        let e = EyeEstimator()
        e.reference = SIMD3(0, 0, 0.4)
        XCTAssertEqual(e.eye(at: 0), e.reference)
        XCTAssertEqual(e.state, .none)
        for i in 0...30 { e.measure(SIMD3(0.1, 0.05, 0.5), camera: .zero, at: Double(i) / 60) }
        let seen = e.eye(at: 0.5)
        XCTAssertEqual(seen.x, 0.1, accuracy: 1e-3)
        XCTAssertEqual(e.eye(at: 1.5), seen)
        XCTAssertEqual(e.state, .holding)
        let back = e.eye(at: 0.5 + 0.3 + 1.5 + 1.5 + 1)
        XCTAssertEqual(e.state, .returning)
        XCTAssertEqual(back.x, 0, accuracy: 1e-9)
        XCTAssertEqual(back.z, 0.4, accuracy: 1e-9)
    }

    func testAirScreenAndCamera() {
        let g = PadGeometry.forModel("iPad13,1", nativePixels: SIMD2(1640, 2360))
        XCTAssertFalse(g.estimated)
        XCTAssertEqual(g.longM, 0.22706, accuracy: 1e-5)
        XCTAssertEqual(g.shortM, 0.15779, accuracy: 1e-5)
        let land = g.surface(.landscapeRight)
        XCTAssertEqual(land.width, g.longM, accuracy: 1e-12)
        XCTAssertEqual(land.height, g.shortM, accuracy: 1e-12)
        XCTAssertEqual(g.surface(.portrait).width, g.shortM, accuracy: 1e-12)
        // Home button side on the right: the camera (the portrait top) is on the left edge.
        let c = g.camera(.landscapeRight)
        XCTAssertEqual(c.x, -(g.longM / 2 + 0.0055), accuracy: 1e-9)
        XCTAssertEqual(c.y, 0, accuracy: 1e-9)
        XCTAssertEqual(g.camera(.landscapeLeft).x, g.longM / 2 + 0.0055, accuracy: 1e-9)
        XCTAssertEqual(g.camera(.portrait).y, g.longM / 2 + 0.0055, accuracy: 1e-9)
        XCTAssertEqual(g.camera(.portraitUpsideDown).y, -(g.longM / 2 + 0.0055), accuracy: 1e-9)
        XCTAssertTrue(PadGeometry.forModel("iPad99,1", nativePixels: SIMD2(1640, 2360)).estimated)
    }

    func testAnIPhone() {
        // iPhone 17 Pro Max: 2868 x 1320 at 460 ppi, the camera inside the display's top, right of the middle.
        let g = PadGeometry.forModel("iPhone18,2", nativePixels: SIMD2(1320, 2868))
        XCTAssertFalse(g.estimated)
        XCTAssertEqual(g.longM, 2868 / 460 * 0.0254, accuracy: 1e-9)
        XCTAssertEqual(g.shortM, 1320 / 460 * 0.0254, accuracy: 1e-9)
        let c = g.camera(.portrait)
        XCTAssertEqual(c.x, 0.008, accuracy: 1e-9)
        XCTAssertLessThan(c.y, g.longM / 2, "inside the display")
        XCTAssertEqual(g.surface(.portrait).width, g.shortM, accuracy: 1e-12)
        XCTAssertTrue(PadGeometry.forModel("iPhone99,9", nativePixels: SIMD2(1206, 2622)).estimated)
    }

    func testAWindowedApp() {
        let g = PadGeometry.forModel("iPad13,1", nativePixels: SIMD2(1640, 2360))
        XCTAssertEqual(g.surface(.landscapeRight, region: SIMD4(0, 0, 1, 1)), g.surface(.landscapeRight))
        // The right half of the screen, lower 60%: W keeps the screen's centre as its origin.
        let s = g.surface(.landscapeRight, region: SIMD4(0.5, 0.4, 0.5, 0.6))
        XCTAssertEqual(s.a.x, 0, accuracy: 1e-12)
        XCTAssertEqual(s.a.y, -g.shortM / 2, accuracy: 1e-12)
        XCTAssertEqual(s.width, g.longM / 2, accuracy: 1e-12)
        XCTAssertEqual(s.height, 0.6 * g.shortM, accuracy: 1e-12)
        XCTAssertEqual(s.c.y, 0.1 * g.shortM, accuracy: 1e-12)
    }

    func testAxisRotations() {
        XCTAssertEqual(axisRotations.count, 24)
        for r in axisRotations { XCTAssertEqual(simd_determinant(r), 1, accuracy: 1e-12) }
        XCTAssertEqual(cameraAxisCandidates.count, 24)
        for r in cameraAxisCandidates { XCTAssertEqual(simd_determinant(r), -1, accuracy: 1e-12) }   // face tracking's mirror
        XCTAssertTrue(simd_equal(cameraAxisCandidates[CameraAxesResolver.defaultIndex], defaultCameraAxes))
        // The documented camera space is the displayed frame when the camera is on the left (landscapeRight).
        let shown = ScreenOrientation.landscapeRight.fromPortrait * documentedCameraAxes
        XCTAssertTrue(simd_almost_equal_elements(shown, matrix_identity_double3x3, 1e-9))
    }

    /// Frames of a viewer in front of an upright iPad turned to `orientation`, seen by a camera whose axes are `truth`.
    func frames(truth: simd_double3x3, orientation: ScreenOrientation, count: Int) -> [(SIMD3<Double>, SIMD3<Double>, SIMD3<Double>)] {
        let toPortrait = orientation.fromPortrait.transpose   // displayed -> portrait
        return (0..<count).map { i in
            let eyeShown = SIMD3(0.05 * sin(Double(i)), 0.03 * cos(Double(i)), 0.4)    // in front of the displayed screen
            let upShown = simd_normalize(SIMD3(0.1 * sin(Double(i) * 0.3), 1, 0.15))    // a little lean, the iPad a little back
            let eyePortrait = toPortrait * eyeShown, upPortrait = toPortrait * upShown
            let faceUpPortrait = simd_normalize(upPortrait + SIMD3(0.05, 0, 0))         // the head not quite upright
            return (truth.transpose * faceUpPortrait, truth.transpose * eyePortrait, upPortrait)
        }
    }

    func testResolverConfirmsTheDefaultAxes() {
        var r = CameraAxesResolver()
        XCTAssertTrue(r.isDefault)
        for o in [ScreenOrientation.landscapeRight, .landscapeLeft] {
            for f in frames(truth: defaultCameraAxes, orientation: o, count: 40) { r.observe(faceUpCamera: f.0, eyeCamera: f.1, deviceUp: f.2) }
        }
        XCTAssertEqual(r.locked, CameraAxesResolver.defaultIndex)
    }

    func testResolverFindsOtherAxes() {
        // A camera turned half a turn about its own z (the other landscape as its native one).
        let truth = defaultCameraAxes * simd_double3x3(columns: (SIMD3(-1, 0, 0), SIMD3(0, -1, 0), SIMD3(0, 0, 1)))
        var r = CameraAxesResolver()
        for f in frames(truth: truth, orientation: .portrait, count: 70) { r.observe(faceUpCamera: f.0, eyeCamera: f.1, deviceUp: f.2) }
        XCTAssertNotNil(r.locked)
        XCTAssertTrue(simd_equal(r.axes, truth))
        XCTAssertFalse(r.isDefault)
        // Once locked it stays (kept across launches by the app).
        XCTAssertNil(r.observe(faceUpCamera: SIMD3(0, 1, 0), eyeCamera: SIMD3(0, 0, 0.4), deviceUp: SIMD3(1, 0, 0)))
    }

    func testResolverOnAnIPadLeaningBack() {
        // The iPad Air of 2026-10-27: leaning back 55 degrees, face tracking's mirrored axes.
        let truth = defaultCameraAxes
        let a = 55.0 * .pi / 180
        let toPortrait = ScreenOrientation.landscapeRight.fromPortrait.transpose
        var r = CameraAxesResolver()
        for i in 0..<70 {
            let eyeShown = SIMD3(0.03 * sin(Double(i)), 0.02, 0.3)
            let upShown = SIMD3(0, cos(a), sin(a))      // world up seen from the screen: its top edge and out of it
            let eye = truth.transpose * (toPortrait * eyeShown), faceUp = truth.transpose * (toPortrait * upShown)
            r.observe(faceUpCamera: faceUp, eyeCamera: eye, deviceUp: toPortrait * upShown)
        }
        XCTAssertNotNil(r.locked)
        XCTAssertTrue(simd_equal(r.axes, truth))
    }

    func testAViewerInFrontOfTheIPadAir() {
        // ARKit's numbers on the iPad Air (2026-10-27, landscapeRight, the viewer sitting in front of the screen): the
        // eye at (+0.135, +0.013, -0.303) m in face tracking's camera space. With the mirrored default it is in front of
        // the screen, near its middle; with the documented axes it would be behind the glass.
        let g = PadGeometry.forModel("iPad13,1", nativePixels: SIMD2(1640, 2360))
        let eyeCamera = SIMD3(0.135, 0.013, -0.303)
        let o = ScreenOrientation.landscapeRight
        let shown = o.fromPortrait * (defaultCameraAxes * eyeCamera + g.cameraInPortrait)
        XCTAssertEqual(shown.x, 0.016, accuracy: 0.002)
        XCTAssertEqual(shown.y, 0.013, accuracy: 0.002)
        XCTAssertEqual(shown.z, 0.303, accuracy: 0.002)
        XCTAssertLessThan((o.fromPortrait * (documentedCameraAxes * eyeCamera)).z, 0)
    }

    func testResolverIgnoresAFlatIPad() {
        var r = CameraAxesResolver()
        for _ in 0..<100 { r.observe(faceUpCamera: SIMD3(0, 1, 0), eyeCamera: SIMD3(0, 0.1, 0.4), deviceUp: SIMD3(0, 0.2, 1)) }
        XCTAssertEqual(r.totalVotes, 0)
        XCTAssertNil(r.locked)
    }

    func testLevelRotation() {
        // An iPad leaning back 20 degrees: down on its screen points partly into it; the level turn undoes it.
        let a = 20.0 * .pi / 180
        let down = SIMD3(0, -cos(a), -sin(a))
        let r = rotation(from: down, to: SIMD3(0, -1, 0))
        let d = r * down
        XCTAssertEqual(d.y, -1, accuracy: 1e-12)
        XCTAssertEqual(simd_determinant(r), 1, accuracy: 1e-12)
        let m = turnAbout(r.transpose, pivot: SIMD3(0, 0, 0))
        XCTAssertEqual(m.point(SIMD3(0, -1, 0)).z, -sin(a), accuracy: 1e-12)
    }
}
