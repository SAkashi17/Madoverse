// The iPad window's state: the library and the scene shown, the settings (kept in UserDefaults), the face tracker, the
// tilt and the sound, and what each frame is drawn from. Everything here runs on the main thread except the face
// tracker's queue, which reaches the eye estimator only under its lock.
import MadoverseWindowKit
import Observation
import QuartzCore
import SwiftUI
import UIKit
import simd

enum DepthSetting: String, CaseIterable, Identifiable {
    case auto, fixed, smoothed, tracked
    var id: String { rawValue }
}

struct ProcessingStatus {
    var tracker = FaceTracker.Snapshot()
    var eyeState: EyeState = .none
    var manual = false                 // the eye from a finger (no face tracking)
    var drawnEye = SIMD3<Double>(0, 0, 0.4)
    var ruleEye: SIMD3<Double>?
    var camera = SIMD3<Double>(0, 0, 0)
    var surface = Surface.centred(width: 0.227, height: 0.158)
    var zMode: ZAxisMode = .tracked
    var zSource = ""
    var tiltDeg: Double?
    var report = FrameReport()
    var fps = 0.0
}

/// A stored setting, or a launch argument of the same name (-processing_view YES).
func storedFlag(_ key: String, _ fallback: Bool) -> Bool {
    UserDefaults.standard.object(forKey: key) == nil ? fallback : UserDefaults.standard.bool(forKey: key)
}
func storedNumber(_ key: String, _ fallback: Double) -> Double {
    UserDefaults.standard.object(forKey: key) == nil ? fallback : UserDefaults.standard.double(forKey: key)
}

/// What fills the screen: the globe (the home, the user's decision of 2026-10-27), the window, or the stereo mode's eye
/// (the phone app's screen: the back camera on the Mac's screens; one app for iPhone and iPad, 2026-10-27).
enum AppScreen {
    case globe, window, eye
}

@Observable
final class WindowModel {
    var screen: AppScreen = UserDefaults.standard.string(forKey: "MVScreen") == "window" ? .window : .globe
    var entries: [LibraryEntry] = []
    var places = PlaceBook.load(WindowModel.placesURL)
    var placing: LibraryEntry?        // the place picker's scene
    /// The stereo mode's eye (the phone app's model), made when the eye is first opened.
    var eye: AppModel?
    let globe = GlobeMotion()
    var current: LibraryEntry?
    var loading: String?
    var problem: String?
    var notes: [String] = []
    var controlsShown = true
    var settingsShown = false
    var photoImportShown = UserDefaults.standard.bool(forKey: "MVShowPhotoImport")   // the launch argument: checks in the simulator
    var deleting: LibraryEntry?
    var status = ProcessingStatus()

    // Settings.
    var trackingOn = storedFlag("tracking", true) { didSet { save("tracking", trackingOn); applyTracking() } }
    var depth = DepthSetting(rawValue: UserDefaults.standard.string(forKey: "depth") ?? "") ?? .auto { didSet { save("depth", depth.rawValue); applyZMode() } }
    var distanceCm = storedNumber("distance_cm", 40) { didSet { save("distance_cm", distanceCm); applyZMode() } }
    var keepLevel = storedFlag("keep_level", false) { didSet { save("keep_level", keepLevel) } }
    var soundOn = storedFlag("sound", true) { didSet { save("sound", soundOn) } }
    var volume = storedNumber("volume", 0.8) { didSet { save("volume", volume) } }
    var motionOn = storedFlag("motion", true) { didSet { save("motion", motionOn) } }
    var glassDropsOn = storedFlag("glass_drops", true) { didSet { save("glass_drops", glassDropsOn) } }
    var rainScale = storedNumber("rain", 1) { didSet { save("rain", rainScale) } }
    var processingView = storedFlag("processing_view", false) {
        didSet { save("processing_view", processingView); tracker.wantsPicture = processingView }
    }

    @ObservationIgnored let geometry: PadGeometry
    @ObservationIgnored let estimator = EyeEstimator()
    @ObservationIgnored let estimatorLock = NSLock()
    @ObservationIgnored let tracker: FaceTracker
    @ObservationIgnored let tilt = DeviceTilt()
    @ObservationIgnored let beds = BedPlayer()
    @ObservationIgnored weak var renderer: Renderer?
    @ObservationIgnored var scene: BuiltScene?
    @ObservationIgnored private var sceneZ: (mode: ZAxisMode, distance: Double?) = (.tracked, nil)
    @ObservationIgnored private var startTime = CACurrentMediaTime()
    @ObservationIgnored private var lastStatus = 0.0
    @ObservationIgnored private var lastSound = 0.0
    @ObservationIgnored private var lastDebugLog = 0.0
    @ObservationIgnored private var frameTimes: [Double] = []
    @ObservationIgnored private var active = false
    @ObservationIgnored var orientation: ScreenOrientation = .landscapeRight
    /// The eye moved with a finger when there is no face tracking (the simulator, or tracking off).
    @ObservationIgnored var manualEye: SIMD3<Double>?
    @ObservationIgnored private var loadTask: Task<Void, Never>?

    static let eyeBox = EyeBox(min: SIMD3(-0.3, -0.25, 0.2), max: SIMD3(0.3, 0.25, 0.8))
    /// The scenes' places: the app's private Application Support (never the shared Documents).
    static var placesURL: URL {
        FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appendingPathComponent("places.json")
    }
    static var thumbnailCache: URL {
        FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0].appendingPathComponent("thumbnails")
    }

    init() {
        var info = utsname()
        uname(&info)
        var model = withUnsafeBytes(of: &info.machine) { raw in String(decoding: raw.prefix { $0 != 0 }, as: UTF8.self) }
        if let simulated = ProcessInfo.processInfo.environment["SIMULATOR_MODEL_IDENTIFIER"] { model = simulated }
        let pixels = UIScreen.main.nativeBounds.size
        geometry = PadGeometry.forModel(model, nativePixels: SIMD2(Int(pixels.width), Int(pixels.height)))   // iPhones: 460 ppi
        tracker = FaceTracker(estimator: estimator, lock: estimatorLock, geometry: geometry)
        tracker.wantsPicture = processingView
        // Checks in the simulator (no face tracking there): -MVEye eye:x,y,z puts the eye (metres in W; the "eye:" keeps
        // a minus sign from being taken for another argument).
        if let e = UserDefaults.standard.string(forKey: "MVEye")?.replacingOccurrences(of: "eye:", with: "")
            .split(separator: ",").compactMap({ Double($0.trimmingCharacters(in: .whitespaces)) }), e.count == 3 {
            manualEye = SIMD3(e[0], e[1], e[2])
        }
        applyZMode()
    }

    /// -MVOrientation landscapeRight (or landscapeLeft, portrait, portraitUpsideDown) turns the screen at launch, for
    /// checks in the simulator.
    func applyLaunchOrientation(_ scene: UIWindowScene?) {
        guard let scene, let name = UserDefaults.standard.string(forKey: "MVOrientation") else { return }
        let mask: UIInterfaceOrientationMask
        switch name {
        case "landscapeLeft": mask = .landscapeLeft
        case "portrait": mask = .portrait
        case "portraitUpsideDown": mask = .portraitUpsideDown
        default: mask = .landscapeRight
        }
        scene.requestGeometryUpdate(.iOS(interfaceOrientations: mask))
    }

    var faceTrackingSupported: Bool { status.tracker.supported }

    private func save(_ key: String, _ value: Any) { UserDefaults.standard.set(value, forKey: key) }

    // MARK: lifecycle

    @MainActor
    func becameActive() {
        guard !active else { return }
        active = true
        UIApplication.shared.isIdleTimerDisabled = true
        tilt.start()
        applyTracking()
        if screen == .globe { globe.start() }
        if screen == .eye { eye?.becameActive() }
        // -MVScreen eye opens the eye at launch (checks in the simulator).
        if eye == nil, UserDefaults.standard.string(forKey: "MVScreen") == "eye" { openEye() }
        if entries.isEmpty {
            refreshLibrary()
            // -MVSelect PACK_ID: the globe starts turned to that scene with its card (checks in the simulator).
            if let id = UserDefaults.standard.string(forKey: "MVSelect"), let e = entries.first(where: { $0.packId == id }) {
                globe.selected = id
                if let p = place(of: e) {
                    globe.focus(p.latLon)
                    globe.view = globe.target
                }
            }
            #if DEBUG
            importDocumentAtLaunch()
            #endif
        }
    }

    #if DEBUG
    /// -MVImportDocument NAME makes the photo NAME in Documents into a view at launch, as "写真を追加" would (checks in
    /// the simulator, where the photo picker needs a finger).
    private func importDocumentAtLaunch() {
        guard let name = UserDefaults.standard.string(forKey: "MVImportDocument"),
              let data = try? Data(contentsOf: PackLibrary.documents.appendingPathComponent(name)) else { return }
        let options = FlatPhotoOptions(title: "試しの写真", fileName: name, rights: PhotoRights(author: "試し", confirmed: true))
        Task { @MainActor in
            let result = await Task.detached { Result { try makeFlatPhotoPack(data, options: options, library: PackLibrary.documents) } }.value
            switch result {
            case let .success(made):
                refreshLibrary()
                if let e = entries.first(where: { $0.directory.resolvingSymlinksInPath().path == made.directory.resolvingSymlinksInPath().path }) {
                    globe.selected = e.packId
                    if screen == .window { show(e) }
                }
            case let .failure(error):
                problem = "\(error)"
            }
        }
    }
    #endif

    @MainActor
    func becameInactive() {
        guard active else { return }
        active = false
        UIApplication.shared.isIdleTimerDisabled = false
        tracker.stop()
        tilt.stop()
        globe.stop()
        eye?.becameInactive()
        beds.update(timeS: 0, rainScale: 0, on: false)
    }

    /// The camera runs only while the window is shown.
    private func applyTracking() {
        guard active else { return }
        if trackingOn && screen == .window { tracker.start() } else { tracker.stop() }
        estimatorLock.lock()
        estimator.reset()
        estimatorLock.unlock()
    }

    private func applyZMode() {
        let mode: ZAxisMode
        switch depth {
        case .auto: mode = sceneZ.mode
        case .fixed: mode = .fixed
        case .smoothed: mode = .smoothed
        case .tracked: mode = .tracked
        }
        estimatorLock.lock()
        estimator.zMode = mode
        estimator.reference = SIMD3(0, 0, distanceCm / 100)
        estimatorLock.unlock()
    }

    var zSource: String {
        switch depth {
        case .auto:
            if scene?.pack.eyeZMode != nil { return "パックの指定" }
            if let d = sceneZ.distance { return String(format: "いちばん近いものが窓の %.2f m 奥", d) }
            return scene == nil ? "" : "窓から見える近いものがない"
        default: return "設定で指定"
        }
    }

    // MARK: library

    func refreshLibrary() {
        entries = PackLibrary.scan()
        if screen == .window, current == nil || !entries.contains(where: { $0 == current }) {
            let last = UserDefaults.standard.string(forKey: "last_pack")
            let pick = entries.first { $0.packId == last && $0.problem == nil } ?? entries.first { $0.problem == nil }
            if let pick { show(pick) }
        }
    }

    /// Removes a pack the user added (all its versions); the app's own packs stay.
    func delete(_ entry: LibraryEntry) {
        guard !entry.bundled else { return }
        let documents = PackLibrary.documents.resolvingSymlinksInPath().path
        var target = entry.directory.resolvingSymlinksInPath()
        if Int(target.lastPathComponent) != nil { target.deleteLastPathComponent() }   // <id>/<version>: the whole <id>
        guard target.deletingLastPathComponent().path == documents else { return }
        try? FileManager.default.removeItem(at: target)
        places.forget(entry.packId)
        try? places.save(WindowModel.placesURL)
        if globe.selected == entry.packId { globe.selected = nil }
        if current == entry {
            current = nil
            renderer?.scene = nil
            scene = nil
            beds.stop()
        }
        refreshLibrary()
    }

    // MARK: the globe and the window

    /// The scene's place on the globe (nil: among the scenes without a place).
    func place(of entry: LibraryEntry) -> ScenePlace? { entry.pack.flatMap { places.place(of: $0) } }

    func setPlace(_ entry: LibraryEntry, _ place: ScenePlace?) {
        places.set(entry.packId, place)
        try? places.save(WindowModel.placesURL)
    }

    /// The window for a scene: its pack loaded (unless it is the one loaded), the camera and the sound on.
    func openWindow(_ entry: LibraryEntry) {
        if entry != current || scene == nil { show(entry) }
        screen = .window
        globe.stop()
        controlsShown = false
        applyTracking()
    }

    /// The stereo mode's eye: the back camera, the link to the Mac; the screen held upright (the eye's sight and the
    /// picture's turn are the phone app's, portrait only).
    @MainActor
    func openEye() {
        if eye == nil { eye = AppModel() }
        screen = .eye
        globe.stop()
        applyTracking()
        beds.update(timeS: 0, rainScale: 0, on: false)
        OrientationLock.hold(.portrait)
        eye?.becameActive()
    }

    /// Back to the globe: the camera off, the sound silent, the drawing paused.
    @MainActor
    func goHome() {
        if screen == .eye {
            eye?.becameInactive()
            OrientationLock.hold(nil)
        }
        screen = .globe
        applyTracking()
        beds.update(timeS: 0, rainScale: 0, on: false)
        if let c = current { globe.selected = c.packId }
        globe.start()
    }

    func thumbnail(_ entry: LibraryEntry) async -> CGImage? {
        guard let pack = entry.pack else { return nil }
        let cache = WindowModel.thumbnailCache
        return await Task.detached(priority: .utility) { cachedThumbnail(pack, cache: cache) }.value
    }

    func show(_ entry: LibraryEntry) {
        if let p = entry.problem {
            problem = "\(entry.title)：iPadではまだ表示できません（\(p)）"
            return
        }
        current = entry
        UserDefaults.standard.set(entry.packId, forKey: "last_pack")
        loading = entry.title
        problem = nil
        loadTask?.cancel()
        let window = geometry.surface(orientation)
        let directory = entry.directory
        guard let device = renderer?.device, let queue = renderer?.queue else {
            loading = nil
            problem = Renderer.failure ?? "描画の準備ができていません"
            return
        }
        loadTask = Task { @MainActor [weak self] in
            // Reading, decoding and uploading off the main thread; the switch on it, at a frame boundary.
            let result = await Task.detached(priority: .userInitiated) { () -> Result<(GPUScene, BuiltScene, (mode: ZAxisMode, distance: Double?)), Error> in
                Result {
                    let pack = try WindowPack.load(directory: directory)
                    var built = try buildScene(pack)
                    let gpu = try GPUScene(built, device: device, queue: queue)
                    built.textures = []   // on the GPU now; the pictures leave memory
                    return (gpu, built, chooseZMode(built, window: window, eyes: WindowModel.eyeBox))
                }
            }.value
            guard let self, self.current == entry, !Task.isCancelled else { return }
            self.loading = nil
            switch result {
            case let .success((gpu, built, z)):
                self.scene = built
                self.sceneZ = z
                self.applyZMode()
                self.renderer?.scene = gpu
                self.notes = built.notes
                self.startTime = CACurrentMediaTime()
                self.beds.load(built)
                if let f = self.beds.failure { self.notes.append(f) }
            case let .failure(error):
                self.problem = "\(error)"
            }
        }
    }

    // MARK: frames

    /// What the next frame is drawn from (main thread, once a frame).
    /// region: the part of the screen the app covers (x, y, width, height from the top-left, fractions).
    func frameInputs(orientation o: ScreenOrientation, region: SIMD4<Double> = SIMD4(0, 0, 1, 1)) -> FrameInputs {
        let now = CACurrentMediaTime()
        if o != orientation { orientation = o }
        frameTimes.append(now)
        if frameTimes.count > 60 { frameTimes.removeFirst(frameTimes.count - 60) }
        let surface = geometry.surface(o, region: region)
        let gravityPortrait = tilt.gravity
        let tracking = trackingOn && status.tracker.supported
        tracker.set(orientation: o, deviceUp: gravityPortrait.map { -$0 })
        var eye: SIMD3<Double>
        var state: EyeState = .none
        var rule: SIMD3<Double>?
        if tracking {
            estimatorLock.lock()
            eye = estimator.eye(at: now + 0.025)   // the frame shows about 1.5 frames from now
            state = estimator.state
            rule = estimator.lastRuleEye
            estimatorLock.unlock()
        } else {
            eye = manualEye ?? SIMD3(0, 0, distanceCm / 100)
        }
        var turn = matrix_identity_double3x3
        var tiltDeg: Double?
        if keepLevel, let g = gravityPortrait {
            let shown = simd_normalize(o.fromPortrait * g)
            var q = simd_quatd(rotation(from: SIMD3(0, -1, 0), to: shown))
            let limit = 45.0 * .pi / 180
            if q.angle > limit { q = simd_slerp(simd_quatd(angle: 0, axis: SIMD3(0, 0, 1)), q, limit / q.angle) }
            turn = simd_double3x3(q)
            tiltDeg = q.angle * 180 / .pi
        }
        let t = now - startTime
        if now - lastSound > 0.1 {
            lastSound = now
            beds.volume = Float(volume)
            beds.update(timeS: t, rainScale: rainScale, on: soundOn && motionOn && screen == .window)
        }
        #if DEBUG
        // Once a second to the console (devicectl --console): what the eye is drawn from, no pictures.
        if now - lastDebugLog > 1 {
            lastDebugLog = now
            let t = tracker.current
            func f(_ v: SIMD3<Double>?) -> String { v.map { String(format: "(%+.3f %+.3f %+.3f)", $0.x, $0.y, $0.z) } ?? "-" }
            estimatorLock.lock()
            let mode = estimator.zMode
            estimatorLock.unlock()
            print("madoverse-window: pack=\(scene?.pack.id ?? "-") z=\(mode)(\(zSource)) o=\(o) tracking=\(tracking) running=\(t.running) supported=\(t.supported) face=\(t.faceSeen) fps=\(Int(t.cameraFps)) " +
                  "measured=\(f(t.measuredEye)) rule=\(f(rule)) eye=\(f(eye)) state=\(state) axes=\(t.axesState)/\(t.axesVotes)/\(t.axesDefault ? "default" : "other") " +
                  "up=\(f(gravityPortrait.map { -$0 })) cam_eye=\(f(t.eyeCamera)) cam_faceup=\(f(t.faceUpCamera)) failure=\(t.failure ?? "-")")
        }
        #endif
        if processingView, now - lastStatus > 0.2 {
            lastStatus = now
            var s = status
            s.tracker = tracker.current
            s.eyeState = state
            s.manual = !tracking
            s.drawnEye = eye
            s.ruleEye = rule
            s.camera = geometry.camera(o)
            s.surface = surface
            estimatorLock.lock()
            s.zMode = estimator.zMode
            estimatorLock.unlock()
            s.zSource = zSource
            s.tiltDeg = tiltDeg
            s.report = renderer?.report ?? FrameReport()
            s.fps = frameTimes.count > 1 ? Double(frameTimes.count - 1) / max(frameTimes.last! - frameTimes.first!, 1e-6) : 0
            status = s
        } else if now - lastStatus > 1.0 {
            lastStatus = now
            status.tracker = tracker.current   // supported or not, failures
        }
        return FrameInputs(surface: surface, eye: eye, sceneTurn: turn, motionTimeS: t, motionOn: motionOn, glassDropsOn: glassDropsOn, rainScale: rainScale)
    }

    /// A finger on the screen moves the eye (when there is no face tracking): the eye looks from where the finger is,
    /// at the usual distance, as if the screen's own position were the head's.
    func moveManualEye(to point: CGPoint, in size: CGSize) {
        let s = geometry.surface(orientation)
        let x = (Double(point.x / max(size.width, 1)) - 0.5) * s.width * 2.5
        let y = (0.5 - Double(point.y / max(size.height, 1))) * s.height * 2.5
        manualEye = SIMD3(x, y, distanceCm / 100)
    }
}
