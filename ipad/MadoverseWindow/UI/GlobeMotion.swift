// The globe's motion (the Mac's library globe): the view eases towards its target (0.12 a frame at 30 Hz), the target
// spins slowly when nothing is chosen and no finger is on it, a drag turns it, a chosen place is brought to the front.
// With Reduce Motion it neither spins nor eases: it is where it is asked to be.
import Foundation
import MadoverseWindowKit
import Observation
import QuartzCore

@Observable
final class GlobeMotion {
    var view = GlobeView()
    var selected: String?               // the chosen scene's pack id
    var time = 0.0                      // seconds, for the stars
    @ObservationIgnored var target = GlobeView()
    @ObservationIgnored var dragStart: GlobeView?
    @ObservationIgnored var reduceMotion = false
    @ObservationIgnored private var timer: Timer?
    @ObservationIgnored private var last = 0.0

    func start() {
        guard timer == nil else { return }
        last = CACurrentMediaTime()
        let t = Timer(timeInterval: 1.0 / 30, repeats: true) { [weak self] _ in self?.tick() }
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
        if dragStart == nil && selected == nil && !reduceMotion {
            target.lon0 = wrapLongitude(target.lon0 + globeSpinDegPerS * dt)
        }
        view = reduceMotion ? target : globeStep(view, target, rate: 1 - pow(0.88, dt * 30))
    }

    /// Bring a place to the front (a little above it).
    func focus(_ p: LatLon) {
        target = globeFocus(p)
        if reduceMotion { view = target }
    }

    func drag(dx: Double, dy: Double, radius: Double) {
        if dragStart == nil { dragStart = view }
        target = globeDrag(dragStart!, dx: dx, dy: dy, radiusPoints: radius)
        view = target
    }

    func endDrag() { dragStart = nil }
}
