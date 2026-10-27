// The globe's motion (the Mac's library globe): the view eases towards its target (0.12 a frame at 30 Hz), the target
// spins slowly when nothing is chosen and no finger is on it, a drag turns it, a chosen place is brought to the front.
// A drag let go while moving flings it: it goes on turning at the finger's speed and slows to a stop in about two
// seconds (the user, 2026-10-27); a touch or a choice stops it. With Reduce Motion it neither spins, eases nor
// flings: it is where it is asked to be. Two fingers pinch it bigger or smaller (0.8 .. 5 times, the user,
// 2026-10-27) about the place where they began, which the globe turns to keep under them (globeKeep); a drag turns a
// bigger globe less per point, so the land under the finger keeps up with it. Drags and flings turn it north up within
// latitude limits (-30..70, -80..80 when bigger; the user went back to this from a free trackball, 2026-10-27); a pinch
// may lean north a little to keep the place under the fingers near a pole, and when it ends the globe eases back to
// north up.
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
    @ObservationIgnored var pinchPlace: LatLon?          // under the fingers when the pinch began
    @ObservationIgnored var pinchPoint: SIMD2<Double>?   // where the fingers began, from the globe's centre, in points (y up)
    @ObservationIgnored var dragSuppressed = false       // a drag that a pinch interrupted turns no more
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
            (target, fling) = globeFlingStep(target, rate: rate, dt: dt, latMin: latLimits.0, latMax: latLimits.1)
            view = target
            return
        }
        if dragStart == nil && zoomStart == nil && selected == nil && !reduceMotion {
            target = target.spun(degrees: globeSpinDegPerS * dt)
        }
        view = reduceMotion ? target : globeStep(view, target, rate: 1 - pow(0.88, dt * 30))
    }

    /// Bring a place to the front (a little above it).
    func focus(_ p: LatLon) {
        fling = nil
        target = globeFocus(p)
        if reduceMotion { view = target }
    }

    /// Latitude limits of a drag: the design's -30..70 at the usual size, further towards the poles when bigger.
    var latLimits: (Double, Double) { zoom > 1.2 ? (-80, 80) : (-30, 70) }

    func drag(dx: Double, dy: Double, radius: Double) {
        fling = nil
        if zoomStart != nil || dragSuppressed { return }
        if dragStart == nil { dragStart = view.northUp(latMin: latLimits.0, latMax: latLimits.1) }
        target = globeDrag(dragStart!, dx: dx, dy: dy, radiusPoints: radius, latMin: latLimits.0, latMax: latLimits.1)
        view = target
    }

    /// The finger let go; velocity in points a second (SwiftUI's drag velocity).
    func endDrag(velocity: CGSize, radius: Double) {
        dragStart = nil
        if dragSuppressed {
            dragSuppressed = false
            return
        }
        guard !reduceMotion else { return }
        let rate = globeFlingRate(vx: Double(velocity.width), vy: Double(velocity.height), radiusPoints: radius)
        if (rate.x * rate.x + rate.y * rate.y).squareRoot() > 20 { fling = rate }
    }

    /// A pinch: the globe grows by the magnification, turned so that the place where the fingers began stays under them
    /// (when they began over the globe). startPoint: from the globe's centre in points, y up; usualRadius: at zoom 1.
    func pinch(_ magnification: Double, startPoint: SIMD2<Double>, usualRadius: Double) {
        if zoomStart == nil {
            zoomStart = zoom
            fling = nil
            if dragStart != nil { dragSuppressed = true }
            dragStart = nil
            let r = usualRadius * zoom
            pinchPoint = startPoint
            pinchPlace = globeUnproject(startPoint.x / r, startPoint.y / r, view)
        }
        zoom = globeZoomed(zoomStart!, by: magnification)
        guard let place = pinchPlace, let point = pinchPoint else { return }
        let r = usualRadius * zoom
        var at = point / r
        let l = (at.x * at.x + at.y * at.y).squareRoot()
        if l > 0.98 { at *= 0.98 / l }   // a smaller globe: the place as near the fingers as the disc allows
        if let v = globeKeep(place, at: at, from: view) {
            view = v
            target = v
        }
    }

    func endPinch() {
        zoomStart = nil
        pinchPlace = nil
        pinchPoint = nil
        target = view.northUp(latMin: latLimits.0, latMax: latLimits.1)   // eased back to north up
        if reduceMotion { view = target }
    }

    /// A touch on the globe stops it turning.
    func hold() { fling = nil }
}
