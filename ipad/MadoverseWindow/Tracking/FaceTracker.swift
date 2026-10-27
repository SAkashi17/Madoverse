// The viewer's eye from the front camera (SPEC 10.1-10.6 for the iPad; the user's decision of 2026-10-27: ARKit face
// tracking): each camera frame gives the face's pose relative to the camera, the eyes' midpoint (moved 1 cm from the
// eyeballs' centres to their pupils) in the camera's space, and the face's up. CameraAxesResolver turns that into the
// device's frame, PadGeometry places the camera on the screen's edge, and the eye goes to the estimator in W.
// Nothing is saved: the camera picture is only shown, small, while the processing view is open.
import ARKit
import CoreImage
import MadoverseWindowKit
import UIKit
import simd

final class FaceTracker: NSObject, ARSessionDelegate {
    struct Snapshot {
        var running = false
        var supported = ARFaceTrackingConfiguration.isSupported
        var faceSeen = false
        var lastFrameTime = 0.0
        var cameraFps = 0.0
        var measuredEye: SIMD3<Double>?      // W
        var axesState = ""
        var axesVotes = 0
        var axesDefault = true
        var failure: String?
        var picture: CGImage?                // the camera's view (processing view only)
        var pictureEyes: [CGPoint] = []      // the eyes in that picture, normalised 0..1 from the top-left
        var eyeCamera: SIMD3<Double>?         // as ARKit gives it, in the camera's space (the console's check)
        var faceUpCamera: SIMD3<Double>?
    }

    private let session = ARSession()
    private let queue = DispatchQueue(label: "madoverse.window.face", qos: .userInteractive)
    private let lock = NSLock()
    private var snapshot = Snapshot()
    private var resolver: CameraAxesResolver
    private let estimator: EyeEstimator
    private let estimatorLock: NSLock
    private var geometry: PadGeometry
    private var orientation: ScreenOrientation = .landscapeRight
    private var deviceUp: SIMD3<Double>?
    private var frameTimes: [Double] = []
    private var lastPicture = 0.0
    private let ciContext = CIContext(options: [.cacheIntermediates: false])
    var wantsPicture = false
    private static let axesKey = "camera_axes_mirrored_"   // the mirrored candidates (2026-10-27); the old key's index meant others

    init(estimator: EyeEstimator, lock: NSLock, geometry: PadGeometry) {
        self.estimator = estimator
        self.estimatorLock = lock
        self.geometry = geometry
        let saved = UserDefaults.standard.object(forKey: Self.axesKey + geometry.modelIdentifier) as? Int
        resolver = CameraAxesResolver(locked: saved)
        super.init()
        session.delegate = self
        session.delegateQueue = queue
    }

    var current: Snapshot {
        lock.lock(); defer { lock.unlock() }
        return snapshot
    }

    func set(orientation: ScreenOrientation, deviceUp: SIMD3<Double>?) {
        queue.async {
            if orientation != self.orientation {
                self.estimatorLock.lock()
                self.estimator.reset()   // the eye's frame turned with the screen
                self.estimatorLock.unlock()
            }
            self.orientation = orientation
            self.deviceUp = deviceUp
        }
    }

    func start() {
        guard ARFaceTrackingConfiguration.isSupported else {
            update { $0.supported = false; $0.running = false }
            return
        }
        let config = ARFaceTrackingConfiguration()
        config.maximumNumberOfTrackedFaces = 1
        config.isLightEstimationEnabled = false
        session.run(config, options: [.resetTracking, .removeExistingAnchors])
        update { $0.running = true; $0.failure = nil }
    }

    func stop() {
        session.pause()
        update { $0.running = false; $0.faceSeen = false; $0.picture = nil }
    }

    func resetAxes() {
        queue.async {
            self.resolver = CameraAxesResolver()
            UserDefaults.standard.removeObject(forKey: Self.axesKey + self.geometry.modelIdentifier)
        }
    }

    private func update(_ change: (inout Snapshot) -> Void) {
        lock.lock()
        change(&snapshot)
        lock.unlock()
    }

    // MARK: ARSessionDelegate (on `queue`)

    func session(_ session: ARSession, didUpdate frame: ARFrame) {
        let t = frame.timestamp
        frameTimes.append(t)
        if frameTimes.count > 30 { frameTimes.removeFirst(frameTimes.count - 30) }
        let fps = frameTimes.count > 1 ? Double(frameTimes.count - 1) / max(frameTimes.last! - frameTimes.first!, 1e-6) : 0
        let face = frame.anchors.compactMap { $0 as? ARFaceAnchor }.first { $0.isTracked }
        var measured: SIMD3<Double>?
        var rawEye: SIMD3<Double>?, rawUp: SIMD3<Double>?
        var eyeWorld: simd_float3?
        if let face {
            let rel = simd_mul(frame.camera.transform.inverse, face.transform)
            let l = face.leftEyeTransform.columns.3, r = face.rightEyeTransform.columns.3
            var local = (l + r) * 0.5
            local.z += 0.010   // the pupils are about 1 cm in front of the eyeballs' centres
            local.w = 1
            let e = simd_mul(rel, local)
            let up = rel.columns.1
            let eyeCamera = SIMD3<Double>(Double(e.x), Double(e.y), Double(e.z))
            let faceUp = SIMD3<Double>(Double(up.x), Double(up.y), Double(up.z))
            rawEye = eyeCamera
            rawUp = faceUp
            if let deviceUp, resolver.locked == nil {
                resolver.observe(faceUpCamera: faceUp, eyeCamera: eyeCamera, deviceUp: deviceUp)
                if let locked = resolver.locked { UserDefaults.standard.set(locked, forKey: Self.axesKey + geometry.modelIdentifier) }
            }
            let portrait = resolver.axes * eyeCamera + geometry.cameraInPortrait
            let shown = orientation.fromPortrait * portrait
            let camera = geometry.camera(orientation)
            estimatorLock.lock()
            estimator.measure(shown, camera: camera, at: t)
            estimatorLock.unlock()
            measured = shown
            let w = simd_mul(face.transform, local)
            eyeWorld = simd_float3(w.x, w.y, w.z)
        }
        var picture: CGImage?
        var eyes: [CGPoint] = []
        let makePicture = wantsPicture && t - lastPicture > 0.12
        if makePicture {
            lastPicture = t
            (picture, eyes) = cameraPicture(frame, eye: eyeWorld)
        }
        let axesState = resolver.locked != nil ? "確定" : resolver.totalVotes > 0 ? "確認中" : "未確認"
        let votes = resolver.totalVotes, isDefault = resolver.isDefault
        update {
            $0.lastFrameTime = t
            $0.cameraFps = fps
            $0.faceSeen = face != nil
            $0.measuredEye = measured ?? $0.measuredEye
            $0.eyeCamera = rawEye ?? $0.eyeCamera
            $0.faceUpCamera = rawUp ?? $0.faceUpCamera
            $0.axesState = axesState
            $0.axesVotes = votes
            $0.axesDefault = isDefault
            if makePicture {
                $0.picture = picture
                $0.pictureEyes = eyes
            } else if !wantsPicture {
                $0.picture = nil
            }
        }
    }

    func session(_ session: ARSession, didFailWithError error: Error) {
        update { $0.failure = error.localizedDescription; $0.running = false }
    }

    func sessionWasInterrupted(_ session: ARSession) {
        update { $0.faceSeen = false }
    }

    /// The camera's view as ARKit would show it for the interface orientation, 320 points across, and where the
    /// eye falls in it (the same display transform for both).
    private func cameraPicture(_ frame: ARFrame, eye: simd_float3?) -> (CGImage?, [CGPoint]) {
        let buffer = frame.capturedImage
        let iw = CGFloat(CVPixelBufferGetWidth(buffer)), ih = CGFloat(CVPixelBufferGetHeight(buffer))
        let ui: UIInterfaceOrientation
        switch orientation {
        case .portrait: ui = .portrait
        case .portraitUpsideDown: ui = .portraitUpsideDown
        case .landscapeLeft: ui = .landscapeLeft
        case .landscapeRight: ui = .landscapeRight
        }
        let long: CGFloat = 320, short = (long * min(iw, ih) / max(iw, ih)).rounded()
        let view = orientation.isLandscape ? CGSize(width: long, height: short) : CGSize(width: short, height: long)
        // Core Image's origin is the bottom-left; the display transform's is the top-left of both.
        let toNormal = CGAffineTransform(a: 1 / iw, b: 0, c: 0, d: -1 / ih, tx: 0, ty: 1)
        let display = frame.displayTransform(for: ui, viewportSize: view)
        let toView = CGAffineTransform(a: view.width, b: 0, c: 0, d: -view.height, tx: 0, ty: view.height)
        let image = CIImage(cvPixelBuffer: buffer).transformed(by: toNormal.concatenating(display).concatenating(toView))
            .cropped(to: CGRect(origin: .zero, size: view))
        let cg = ciContext.createCGImage(image, from: CGRect(origin: .zero, size: view))
        var eyes: [CGPoint] = []
        if let eye {
            let p = frame.camera.projectPoint(eye, orientation: ui, viewportSize: view)
            eyes.append(CGPoint(x: p.x / view.width, y: p.y / view.height))
        }
        return (cg, eyes)
    }
}
