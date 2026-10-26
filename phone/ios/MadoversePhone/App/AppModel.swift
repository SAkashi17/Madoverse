// The app's state: the camera, the link to the Window and what the screen shows (SPEC 2.4, 6.10, 10.7, 13.6).
import AVFoundation
import MadoversePhoneKit
import Observation
import SwiftUI
import UIKit

enum CameraStatus: Equatable {
    case starting
    case running(CameraInfo)
    case denied
    case unavailable(String)
}

struct Diagnostics: Equatable {
    var cameraFPS = 0.0
    var detectMs = 0.0
    var detectMsMax = 0.0
    var markersSeen = 0
    var sentPerSecond = 0
    var roundTripMs: Double?
    var droppedForRate = 0
    var droppedForBacklog = 0
    var intrinsics: CameraIntrinsics?
}

/// Counts frames on the camera's queue; the main queue reads a summary a few times a second.
final class FrameCounter: @unchecked Sendable {
    private let lock = NSLock()
    private var frames = 0
    private var detectSum = 0.0
    private var detectMax = 0.0
    private var lastMarkers = 0
    private var lastIntrinsics: CameraIntrinsics?
    private var since = HostClock.seconds()

    func add(_ timing: FrameTiming, intrinsics: CameraIntrinsics) {
        lock.withLock {
            lastIntrinsics = intrinsics
            frames += 1
            detectSum += timing.detectMs
            detectMax = max(detectMax, timing.detectMs)
            lastMarkers = timing.markers
        }
    }

    func take() -> (fps: Double, detectMs: Double, detectMax: Double, markers: Int, intrinsics: CameraIntrinsics?) {
        lock.withLock {
            let now = HostClock.seconds()
            let dt = max(now - since, 1e-3)
            let result = (Double(frames) / dt, frames > 0 ? detectSum / Double(frames) : 0, detectMax, lastMarkers, lastIntrinsics)
            frames = 0
            detectSum = 0
            detectMax = 0
            since = now
            return result
        }
    }
}

@MainActor
@Observable
final class AppModel {
    private(set) var linkState: LinkState = .unpaired
    private(set) var pairing: PairingRecord?
    private(set) var welcome: Welcome?
    private(set) var poseStatus: PoseStatus?
    private(set) var game: GameState?
    private(set) var notice: Notice?
    private(set) var cleared: Cleared?
    private(set) var clearedCount = 0
    /// Shots of the light arrow (the game's `clear: shoot`, 2026-10-26): every shot animates, the Window answers each.
    private(set) var shotCount = 0
    private(set) var lastShot: Shot?
    private(set) var camera: CameraStatus = .starting
    private(set) var diagnostics = Diagnostics()
    var scanning = false
    private(set) var scanMessage: String?
    var showDiagnostics = false

    let cameraController: CameraController
    private let store: PairingStore
    private var link: PhoneLink!
    private let counter = FrameCounter()
    private let feedback = Feedback()
    private var diagnosticsTimer: Timer?
    private var lastHoldStep = 0
    private var active = false

    var detectorLabel: String { cameraController.detectorLabel }
    var detectorAvailable: Bool { cameraController.detectorAvailable }
    var appVersion: String { Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "?" }

    init(store: PairingStore = KeychainPairingStore()) {
        self.store = store
        self.cameraController = CameraController(detector: makeMarkerDetector())
        self.pairing = store.load()
        let app = AppInfo(appVersion: Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0",
                          deviceName: UIDevice.current.name)
        link = PhoneLink(store: store, app: app, eventQueue: .main) { [weak self] event in
            MainActor.assumeIsolated { self?.handle(event) }
        }
        let link = self.link!
        let counter = self.counter
        cameraController.setFrameHandler { frame, timing in
            counter.add(timing, intrinsics: frame.intrinsics)
            link.send(frame)
        }
        cameraController.setQRCodeHandler { [weak self] text in
            MainActor.assumeIsolated { self?.scanned(text) }
        }
        scanning = pairing == nil
    }

    // MARK: Lifecycle

    func becameActive() {
        guard !active else { return }
        active = true
        UIApplication.shared.isIdleTimerDisabled = true
        Task { [weak self] in
            let granted = await CameraController.requestAccess()
            guard let self else { return }
            guard granted else {
                self.camera = .denied
                return
            }
            self.cameraController.start { [weak self] result in
                Task { @MainActor in self?.cameraStarted(result) }
            }
        }
        diagnosticsTimer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.refreshDiagnostics() }
        }
    }

    func becameInactive() {
        guard active else { return }
        active = false
        UIApplication.shared.isIdleTimerDisabled = false
        diagnosticsTimer?.invalidate()
        diagnosticsTimer = nil
        cameraController.stop()
        link.stop()
        feedback.stopHint()
    }

    private func cameraStarted(_ result: Result<CameraInfo, CameraError>) {
        switch result {
        case .success(let info):
            camera = .running(info)
            link.setCamera(width: info.width, height: info.height)
            cameraController.setScanningQRCode(scanning)
            if active { link.start() }
        case .failure(.denied):
            camera = .denied
        case .failure(.unavailable(let reason)):
            camera = .unavailable(reason)
        }
    }

    // MARK: Pairing

    func startScanning() {
        scanning = true
        scanMessage = nil
        cameraController.setScanningQRCode(true)
    }

    func cancelScanning() {
        scanning = false
        scanMessage = nil
        cameraController.setScanningQRCode(false)
    }

    func forgetPairing() {
        link.forget()
        pairing = nil
        welcome = nil
        resetGame()
    }

    func reconnect() { link.start() }

    // MARK: The light arrow

    /// The Window's game is cleared by shooting (its `game` says `clear: shoot`) and the phone is connected.
    var canShoot: Bool { linkState == .connected && !scanning && game?.clear == "shoot" }

    /// Shoots through the sight. The Window judges the shot on the pose it draws for (a hit clears the figure).
    func shoot() {
        guard canShoot else { return }
        link.shoot()
        shotCount += 1
        feedback.shoot()
    }

    private func scanned(_ text: String) {
        guard scanning else { return }
        do {
            let info = try PairingInfo.parse(text)
            scanning = false
            scanMessage = nil
            cameraController.setScanningQRCode(false)
            feedback.tap()
            link.pair(info)
        } catch {
            scanMessage = "Madoverse のペアリングのQRコードではありません"
        }
    }

    // MARK: Events from the Window

    private func handle(_ event: LinkEvent) {
        switch event {
        case .state(let state):
            linkState = state
            if state != .connected {
                poseStatus = nil
                feedback.stopHint()
            }
        case .paired(let record):
            pairing = record
            feedback.success()
        case .forgotten:
            pairing = nil
            welcome = nil
        case .stats(let stats):
            diagnostics.sentPerSecond = stats.markersPerSecond
            diagnostics.roundTripMs = stats.roundTripMs
            diagnostics.droppedForRate = stats.droppedForRate
            diagnostics.droppedForBacklog = stats.droppedForBacklog
        case .message(let message):
            handle(message)
        }
    }

    private func handle(_ message: IncomingMessage) {
        switch message {
        case .welcome(let w):
            welcome = w
            cameraController.setDictionary(w.dictionary)
        case .poseStatus(let status):
            poseStatus = status
        case .game(let g):
            let step = Int(g.hold * 4)
            if step > lastHoldStep { feedback.holdStep() }
            lastHoldStep = step
            if g.ready && game?.ready != true { feedback.ready() }
            game = g
            feedback.hint(g.hint)
        case .cleared(let c):
            cleared = c
            clearedCount += 1
            lastHoldStep = 0
            feedback.cleared()
        case .notice(let n):
            if n.code == "none" {
                notice = nil
            } else {
                if n.code == "phone_lost" && notice?.code != "phone_lost" { feedback.warning() }
                notice = n
            }
        case .shot(let s):
            lastShot = s
            if !s.hit { feedback.miss() }
        case .pong:
            break
        }
    }

    private func resetGame() {
        game = nil
        cleared = nil
        notice = nil
        poseStatus = nil
        feedback.stopHint()
    }

    private func refreshDiagnostics() {
        let t = counter.take()
        diagnostics.cameraFPS = t.fps
        diagnostics.detectMs = t.detectMs
        diagnostics.detectMsMax = t.detectMax
        diagnostics.markersSeen = t.markers
        diagnostics.intrinsics = t.intrinsics
    }
}
