// The globe's motion (the Mac's library globe): the view eases towards its target (0.12 a frame at 30 Hz), the target
// spins slowly when nothing is chosen and no finger is on it, a drag turns it, a chosen place is brought to the front.
// A drag let go while moving flings it: it goes on turning at the finger's speed and slows to a stop in about two
// seconds (the user, 2026-10-27); a touch or a choice stops it. With Reduce Motion it neither spins, eases nor
// flings: it is where it is asked to be. Two fingers pinch it bigger or smaller (0.8 .. 5 times, the user,
// 2026-10-27); a drag turns a bigger globe less per point, so the land under the finger keeps up with it.
import CoreGraphics
import Foundation
import MadoverseWindowKit
import Observation
import QuartzCore

@Observable
final class GlobeMotion {
    var view = GlobeView()
    var selected: String?               // the chosen scene's pack id
    var time = 0.0                      // seconds, for the stars
    var zoom = 1.0                      // the globe's size against its usual size
    @ObservationIgnored var zoomStart: Double?
    @ObservationIgnored var target = GlobeView()
    @ObservationIgnored var dragStart: GlobeView?
    @ObservationIgnored var fling: SIMD2<Double>?   // degrees a second (latitude, longitude)
    @ObservationIgnored var reduceMotion = false
    @ObservationIgnored private var timer: Timer?
    @ObservationIgnored private var last = 0.0

    func start() {
        guard timer == nil else { return }
        last = CACurrentMediaTime()
        let t = Timer(timeInterval: 1.0 / 60, repeats: true) { [weak self] _ in self?.tick() }
        RunLoop.main.add(t, forMode: .common)
        timer = t
    }

    func stop() {
        timer?.invalidate()
        timer = nil
    }

    private func tick() {
        let now = CACurrentMediaTime()
        let dt = min(max(now - last, 0), 0.1)
        last = now
        time += dt
        if let rate = fling {
            (target, fling) = globeFlingStep(target, rate: rate, dt: dt)
            view = target
            return
        }
        if dragStart == nil && selected == nil && !reduceMotion {
            target.lon0 = wrapLongitude(target.lon0 + globeSpinDegPerS * dt)
        }
        view = reduceMotion ? target : globeStep(view, target, rate: 1 - pow(0.88, dt * 30))
    }

    /// Bring a place to the front (a little above it).
    func focus(_ p: LatLon) {
        fling = nil
        target = globeFocus(p)
        if reduceMotion { view = target }
    }

    func drag(dx: Double, dy: Double, radius: Double) {
        fling = nil
        if dragStart == nil { dragStart = view }
        target = globeDrag(dragStart!, dx: dx, dy: dy, radiusPoints: radius)
        view = target
    }

    /// The finger let go; velocity in points a second (SwiftUI's drag velocity).
    func endDrag(velocity: CGSize, radius: Double) {
        dragStart = nil
        guard !reduceMotion else { return }
        let rate = globeFlingRate(vx: Double(velocity.width), vy: Double(velocity.height), radiusPoints: radius)
        if (rate.x * rate.x + rate.y * rate.y).squareRoot() > 20 { fling = rate }
    }

    func pinch(_ magnification: Double) {
        if zoomStart == nil { zoomStart = zoom }
        zoom = globeZoomed(zoomStart!, by: magnification)
    }

    func endPinch() { zoomStart = nil }

    /// A touch on the globe stops it turning.
    func hold() { fling = nil }
}
