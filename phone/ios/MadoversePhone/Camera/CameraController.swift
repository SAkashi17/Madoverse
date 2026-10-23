// The back wide camera at 60 fps: frames go to the marker detector and only their ids and corners, the intrinsics
// and the capture time leave this file (SPEC 10.7, 13.6). No frame is stored, copied or sent. While pairing, the
// same session reads the QR code on the three screens.
import AVFoundation
import CoreMedia
import MadoversePhoneKit
import simd

struct CameraInfo: Sendable, Equatable {
    var width: Int
    var height: Int
    var frameRate: Double
    var intrinsicsFromCamera: Bool
}

enum CameraError: Error, Sendable, Equatable {
    case denied
    case unavailable(String)
}

/// Per-frame timing for the diagnostics overlay.
struct FrameTiming: Sendable {
    var detectMs: Double
    var markers: Int
}

final class CameraController: NSObject, @unchecked Sendable {
    let session = AVCaptureSession()
    private let sessionQueue = DispatchQueue(label: "local.madoverse.phone.camera")
    private let videoQueue = DispatchQueue(label: "local.madoverse.phone.video", qos: .userInteractive)
    private let videoOutput = AVCaptureVideoDataOutput()
    private let metadataOutput = AVCaptureMetadataOutput()
    private var configured = false

    // Touched on videoQueue only.
    private let detector: MarkerDetecting
    private var fallbackIntrinsics: CameraIntrinsics?
    private var syncClock: CMClock?
    private var pendingDictionary: String?

    private let lock = NSLock()
    private var _onFrame: (@Sendable (MarkerFrame, FrameTiming) -> Void)?
    private var _onQRCode: (@Sendable (String) -> Void)?
    /// How the sensor image is turned to be shown: the app is portrait only, so 90° clockwise for the back camera.
    let orientationDegrees = 90

    init(detector: MarkerDetecting) {
        self.detector = detector
        super.init()
    }

    var detectorLabel: String { detector.label }
    var detectorAvailable: Bool { detector.isAvailable }

    /// Called on the camera's video queue.
    func setFrameHandler(_ handler: @escaping @Sendable (MarkerFrame, FrameTiming) -> Void) {
        lock.withLock { _onFrame = handler }
    }

    /// Called on the main queue.
    func setQRCodeHandler(_ handler: @escaping @Sendable (String) -> Void) {
        lock.withLock { _onQRCode = handler }
    }

    func setDictionary(_ name: String) {
        videoQueue.async { [self] in pendingDictionary = name }
    }

    func setScanningQRCode(_ scanning: Bool) {
        sessionQueue.async { [self] in
            guard configured else { return }
            let types: [AVMetadataObject.ObjectType] = scanning && metadataOutput.availableMetadataObjectTypes.contains(.qr) ? [.qr] : []
            metadataOutput.metadataObjectTypes = types
        }
    }

    // MARK: Session

    static func requestAccess() async -> Bool {
        switch AVCaptureDevice.authorizationStatus(for: .video) {
        case .authorized: return true
        case .notDetermined: return await AVCaptureDevice.requestAccess(for: .video)
        default: return false
        }
    }

    func start(completion: @escaping @Sendable (Result<CameraInfo, CameraError>) -> Void) {
        sessionQueue.async { [self] in
            guard AVCaptureDevice.authorizationStatus(for: .video) == .authorized else {
                completion(.failure(.denied))
                return
            }
            do {
                let info = try configureIfNeeded()
                if !session.isRunning { session.startRunning() }
                let clock = session.synchronizationClock
                videoQueue.async { [self] in syncClock = clock }
                completion(.success(info))
            } catch let error as CameraError {
                completion(.failure(error))
            } catch {
                completion(.failure(.unavailable(error.localizedDescription)))
            }
        }
    }

    func stop() {
        sessionQueue.async { [self] in
            if session.isRunning { session.stopRunning() }
        }
    }

    private var info = CameraInfo(width: 0, height: 0, frameRate: 0, intrinsicsFromCamera: false)

    private func configureIfNeeded() throws -> CameraInfo {
        if configured { return info }
        guard let device = AVCaptureDevice.default(.builtInWideAngleCamera, for: .video, position: .back) else {
            throw CameraError.unavailable("背面の広角カメラがありません")
        }
        let (format, rate) = try Self.chooseFormat(device)
        session.beginConfiguration()
        defer { session.commitConfiguration() }
        session.sessionPreset = .inputPriority
        let input = try AVCaptureDeviceInput(device: device)
        guard session.canAddInput(input) else { throw CameraError.unavailable("カメラを使えません") }
        session.addInput(input)

        try device.lockForConfiguration()
        device.activeFormat = format
        let duration = CMTime(value: 1, timescale: CMTimeScale(rate.rounded()))
        device.activeVideoMinFrameDuration = duration
        device.activeVideoMaxFrameDuration = duration
        if device.isFocusModeSupported(.continuousAutoFocus) { device.focusMode = .continuousAutoFocus }
        if device.isAutoFocusRangeRestrictionSupported { device.autoFocusRangeRestriction = .near }
        if device.isExposureModeSupported(.continuousAutoExposure) { device.exposureMode = .continuousAutoExposure }
        device.unlockForConfiguration()

        videoOutput.videoSettings = [kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_420YpCbCr8BiPlanarFullRange]
        videoOutput.alwaysDiscardsLateVideoFrames = true
        videoOutput.setSampleBufferDelegate(self, queue: videoQueue)
        guard session.canAddOutput(videoOutput) else { throw CameraError.unavailable("映像の出力を作れません") }
        session.addOutput(videoOutput)

        var intrinsicsFromCamera = false
        if let connection = videoOutput.connection(with: .video) {
            // The corners and the intrinsics refer to the sensor's image, not rotated and not stabilised.
            if connection.isVideoRotationAngleSupported(0) { connection.videoRotationAngle = 0 }
            if connection.isVideoStabilizationSupported { connection.preferredVideoStabilizationMode = .off }
            if connection.isCameraIntrinsicMatrixDeliverySupported {
                connection.isCameraIntrinsicMatrixDeliveryEnabled = true
                intrinsicsFromCamera = true
            }
        }
        if session.canAddOutput(metadataOutput) {
            session.addOutput(metadataOutput)
            metadataOutput.setMetadataObjectsDelegate(self, queue: .main)
            metadataOutput.metadataObjectTypes = []
        }

        let dims = CMVideoFormatDescriptionGetDimensions(format.formatDescription)
        let fallback = CameraIntrinsics.fromFieldOfView(degrees: Double(format.videoFieldOfView), width: Int(dims.width),
                                                        height: Int(dims.height))
        videoQueue.async { [self] in fallbackIntrinsics = fallback }
        info = CameraInfo(width: Int(dims.width), height: Int(dims.height), frameRate: rate, intrinsicsFromCamera: intrinsicsFromCamera)
        configured = true
        return info
    }

    /// 1920×1440 (4:3, the full field of the wide camera) at 60 fps if there is one, then 1920×1080 at 60 fps,
    /// then the largest at the highest rate. Full-range YUV.
    private static func chooseFormat(_ device: AVCaptureDevice) throws -> (AVCaptureDevice.Format, Double) {
        func maxRate(_ f: AVCaptureDevice.Format) -> Double { f.videoSupportedFrameRateRanges.map(\.maxFrameRate).max() ?? 0 }
        let candidates = device.formats.filter {
            CMFormatDescriptionGetMediaSubType($0.formatDescription) == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange
        }
        func find(_ w: Int32, _ h: Int32) -> AVCaptureDevice.Format? {
            candidates.first {
                let d = CMVideoFormatDescriptionGetDimensions($0.formatDescription)
                return d.width == w && d.height == h && maxRate($0) >= 60 && !$0.isVideoBinned
            } ?? candidates.first {
                let d = CMVideoFormatDescriptionGetDimensions($0.formatDescription)
                return d.width == w && d.height == h && maxRate($0) >= 60
            }
        }
        if let f = find(1920, 1440) ?? find(1920, 1080) { return (f, 60) }
        let best = candidates.max { a, b in
            let da = CMVideoFormatDescriptionGetDimensions(a.formatDescription)
            let db = CMVideoFormatDescriptionGetDimensions(b.formatDescription)
            let ra = min(maxRate(a), 60), rb = min(maxRate(b), 60)
            return ra != rb ? ra < rb : Int(da.width) * Int(da.height) < Int(db.width) * Int(db.height)
        }
        guard let best else { throw CameraError.unavailable("使える映像の形式がありません") }
        return (best, min(maxRate(best), 60))
    }
}

extension CameraController: AVCaptureVideoDataOutputSampleBufferDelegate {
    func captureOutput(_ output: AVCaptureOutput, didOutput sampleBuffer: CMSampleBuffer, from connection: AVCaptureConnection) {
        guard let pixelBuffer = CMSampleBufferGetImageBuffer(sampleBuffer) else { return }
        if let name = pendingDictionary {
            _ = detector.setDictionary(name)
            pendingDictionary = nil
        }
        let width = CVPixelBufferGetWidth(pixelBuffer), height = CVPixelBufferGetHeight(pixelBuffer)
        var pts = CMSampleBufferGetPresentationTimeStamp(sampleBuffer)
        if let clock = syncClock { pts = CMSyncConvertTime(pts, from: clock, to: CMClockGetHostTimeClock()) }
        let captureNs = CMTimeConvertScale(pts, timescale: 1_000_000_000, method: .roundHalfAwayFromZero).value

        var intrinsics: CameraIntrinsics?
        if let data = CMGetAttachment(sampleBuffer, key: kCMSampleBufferAttachmentKey_CameraIntrinsicMatrix, attachmentModeOut: nil) as? Data,
           data.count >= MemoryLayout<matrix_float3x3>.size {
            let m = data.withUnsafeBytes { $0.loadUnaligned(as: matrix_float3x3.self) }
            intrinsics = CameraIntrinsics(fx: Double(m.columns.0.x), fy: Double(m.columns.1.y),
                                          cx: Double(m.columns.2.x), cy: Double(m.columns.2.y))
        }
        guard let k = intrinsics ?? fallbackIntrinsics else { return }

        let started = HostClock.nowNs()
        let markers = detector.detect(pixelBuffer)
        let detectMs = Double(HostClock.nowNs() - started) / 1e6

        let frame = MarkerFrame(captureTimeNs: captureNs,
                                image: ImageGeometry(width: width, height: height, orientationDegrees: orientationDegrees),
                                intrinsics: k, markers: markers)
        let handler = lock.withLock { _onFrame }
        handler?(frame, FrameTiming(detectMs: detectMs, markers: markers.count))
    }
}

extension CameraController: AVCaptureMetadataOutputObjectsDelegate {
    func metadataOutput(_ output: AVCaptureMetadataOutput, didOutput metadataObjects: [AVMetadataObject],
                        from connection: AVCaptureConnection) {
        let handler = lock.withLock { _onQRCode }
        for case let code as AVMetadataMachineReadableCodeObject in metadataObjects where code.type == .qr {
            if let text = code.stringValue { handler?(text) }
        }
    }
}
