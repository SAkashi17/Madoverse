// The iPad's tilt from its motion sensors: gravity in the device's portrait frame (x right, y towards the portrait top,
// z out of the screen), low-passed over about a third of a second. It tells the camera axes' check which way is up, and,
// when the landscape is kept level, how far to turn the scene against the tilt.
import CoreMotion
import Foundation
import simd

final class DeviceTilt {
    private let manager = CMMotionManager()
    private let queue = OperationQueue()
    private let lock = NSLock()
    private var down: SIMD3<Double>?
    private var time = 0.0

    var available: Bool { manager.isDeviceMotionAvailable }

    func start() {
        guard manager.isDeviceMotionAvailable, !manager.isDeviceMotionActive else { return }
        queue.maxConcurrentOperationCount = 1
        manager.deviceMotionUpdateInterval = 1.0 / 60
        manager.startDeviceMotionUpdates(to: queue) { [weak self] motion, _ in
            guard let self, let m = motion else { return }
            let g = SIMD3(m.gravity.x, m.gravity.y, m.gravity.z)
            guard simd_length(g) > 0.1 else { return }
            self.lock.lock()
            if let d = self.down, m.timestamp > self.time {
                let a = min(1, (m.timestamp - self.time) / 0.33)
                self.down = simd_normalize(d + (simd_normalize(g) - d) * a)
            } else {
                self.down = simd_normalize(g)
            }
            self.time = m.timestamp
            self.lock.unlock()
        }
    }

    func stop() { manager.stopDeviceMotionUpdates() }

    /// Gravity's direction in the device's portrait frame, if known.
    var gravity: SIMD3<Double>? {
        lock.lock(); defer { lock.unlock() }
        return down
    }
}
