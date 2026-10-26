// Drives MadoversePhoneKit's PhoneLink from stdin commands; prints JSON lines (never the device token).
// Written by the M14 Window session for its interop check (docs/madoverse/phone-gateway.md 9.1) and kept here so the
// phone app can run it again: phone/ios/InteropTests/run-window-interop.py starts the Window and feeds the commands.
import Foundation
import MadoversePhoneKit

setvbuf(stdout, nil, _IOLBF, 0)
func out(_ dict: [String: Any]) {
    let data = try! JSONSerialization.data(withJSONObject: dict, options: [.sortedKeys])
    print(String(data: data, encoding: .utf8)!)
}
func describe(_ s: LinkState) -> String {
    switch s {
    case .unpaired: return "unpaired"
    case .connecting: return "connecting"
    case .connected: return "connected"
    case .waiting(_, let reason): return "waiting:" + reason
    case .stopped(let r): return "stopped:\(r)"
    }
}

final class Log: @unchecked Sendable {
    let lock = NSLock()
    var states: [String] = []
    var types: [String: Int] = [:]
    var lastPose: [String: Any] = [:]
    var notices: [String] = []
    var paired = 0, forgotten = 0, connected = 0
    var rttMs: Double = -1
    var welcomeHadToken = false
    var games = 0
    var maxHint = 0.0, maxHold = 0.0
    var heldFigures: Set<String> = []
    var lastGame: [String: Any] = [:]
    var cleared: [[String: Any]] = []
    var clears: Set<String> = []                // the "clear" of every game (hold, shoot)
    var readyFigures: Set<String> = []          // figures a game said were ready to be shot
    var shots: [[String: Any]] = []             // the Window's answers to shoot
    var lastState = "unpaired"
    var mark = 0 // waits look at the states after this index
}
let log = Log()

// Synthetic frames: marker corners projected by interop_common.py (the mock phone's camera model).
func loadFrames(_ path: String) -> (width: Int, height: Int, intrinsics: CameraIntrinsics, frames: [[DetectedMarker]]) {
    let data = try! Data(contentsOf: URL(fileURLWithPath: path))
    let root = try! JSONSerialization.jsonObject(with: data) as! [String: Any]
    let k = CameraIntrinsics(fx: root["fx"] as! Double, fy: root["fy"] as! Double, cx: root["cx"] as! Double, cy: root["cy"] as! Double)
    let frames: [[DetectedMarker]] = (root["frames"] as! [[String: Any]]).map { f in
        (f["markers"] as! [[String: Any]]).map { m in
            DetectedMarker(id: m["id"] as! Int, corners: (m["corners"] as! [[Double]]).map { DetectedMarker.Point(x: $0[0], y: $0[1]) })
        }
    }
    return (root["width"] as! Int, root["height"] as! Int, k, frames)
}
var (width, height, intrinsics, frames) = loadFrames(CommandLine.arguments[1])

let events = DispatchQueue(label: "interop.events")
let link = PhoneLink(store: MemoryPairingStore(), app: AppInfo(appVersion: "interop", deviceName: "PhoneLink interop"), eventQueue: events) { event in
    log.lock.lock()
    defer { log.lock.unlock() }
    switch event {
    case .state(let s):
        let d = describe(s)
        log.states.append(d)
        log.lastState = d
        if case .connected = s { log.connected += 1 }
        out(["event": "state", "state": d])
    case .message(let m):
        log.types[m.type, default: 0] += 1
        switch m {
        case .welcome(let w): log.welcomeHadToken = w.deviceToken != nil
        case .poseStatus(let p):
            log.lastPose = ["ok": p.ok, "reason": p.reason, "markers_used": p.markersUsed, "state": p.state, "rms_px": p.rmsPx ?? -1]
        case .notice(let n):
            log.notices.append(n.code)
            out(["event": "notice", "code": n.code])
        case .game(let g):
            log.games += 1
            log.maxHint = max(log.maxHint, g.hint)
            log.maxHold = max(log.maxHold, g.hold)
            if g.hold > 0, let id = g.figureID { log.heldFigures.insert(id) }
            log.clears.insert(g.clear)
            if g.ready, let id = g.figureID { log.readyFigures.insert(id) }
            log.lastGame = ["figures_total": g.figuresTotal, "figures_cleared": g.figuresCleared, "figure_id": g.figureID ?? "",
                            "hold": g.hold, "hint": g.hint]
        case .cleared(let c):
            let entry: [String: Any] = ["figure_id": c.figureID, "label": c.label ?? "", "figures_cleared": c.figuresCleared ?? -1,
                                        "figures_total": c.figuresTotal ?? -1]
            log.cleared.append(entry)
            out(["event": "cleared"].merging(entry) { a, _ in a })
        case .shot(let shot):
            let entry: [String: Any] = ["seq": shot.seq, "hit": shot.hit, "figure_id": shot.figureID ?? ""]
            log.shots.append(entry)
            out(["event": "shot"].merging(entry) { a, _ in a })
        default: break
        }
    case .paired: log.paired += 1; out(["event": "paired"])
    case .forgotten: log.forgotten += 1; out(["event": "forgotten"])
    case .stats(let s): if let r = s.roundTripMs { log.rttMs = r }
    }
}
link.setCamera(width: width, height: height)

/// The next frame of the current file for "send-on", which goes on along the path where the last one stopped.
var nextFrame = 0

@MainActor func sendFrames(seconds: Double, empty: Bool, from first: Int = 0) -> Int {
    let start = Date()
    var i = first
    while Date().timeIntervalSince(start) < seconds {
        let markers = empty ? [] : frames[i % frames.count]
        link.send(MarkerFrame(captureTimeNs: HostClock.nowNs(), image: ImageGeometry(width: width, height: height, orientationDegrees: 90),
                              intrinsics: intrinsics, markers: markers))
        i += 1
        Thread.sleep(forTimeInterval: 1.0 / 60)
    }
    nextFrame = i
    return i - first
}

func waitState(_ prefix: String, _ timeout: Double) -> Bool {
    let deadline = Date().addingTimeInterval(timeout)
    while Date() < deadline {
        log.lock.lock()
        let seen = log.states[log.mark...].contains { $0.hasPrefix(prefix) }
        log.lock.unlock()
        if seen { return true }
        Thread.sleep(forTimeInterval: 0.02)
    }
    return false
}
func setMark() {
    log.lock.lock()
    log.mark = log.states.count
    log.lock.unlock()
}

out(["event": "ready", "frames": frames.count])
while let line = readLine() {
    let parts = line.split(separator: " ", maxSplits: 1).map(String.init)
    guard let command = parts.first else { continue }
    switch command {
    case "mark": setMark(); out(["done": "mark"])
    case "pair":
        setMark()
        do {
            link.pair(try PairingInfo.parse(parts[1]))
            out(["done": "pair"])
        } catch { out(["done": "pair", "error": "\(error)"]) }
    case "start": link.start(); out(["done": "start"])
    case "frames":
        (width, height, intrinsics, frames) = loadFrames(parts[1])
        nextFrame = 0
        out(["done": "frames", "frames": frames.count])
    case "wait":
        let a = parts[1].split(separator: " ").map(String.init)
        out(["done": "wait", "state": a[0], "ok": waitState(a[0], Double(a[1])!)])
    case "send": out(["done": "send", "frames": sendFrames(seconds: Double(parts[1])!, empty: false)])
    case "send-on": out(["done": "send-on", "frames": sendFrames(seconds: Double(parts[1])!, empty: false, from: nextFrame)])
    case "shoot": link.shoot(); out(["done": "shoot"])
    case "empty": out(["done": "empty", "frames": sendFrames(seconds: Double(parts[1])!, empty: true)])
    case "quiet":
        Thread.sleep(forTimeInterval: Double(parts[1])!)
        out(["done": "quiet"])
    case "summary":
        log.lock.lock()
        out(["done": "summary", "states": log.states, "types": log.types, "last_pose": log.lastPose, "notices": log.notices, "paired": log.paired,
             "forgotten": log.forgotten, "connected": log.connected, "rtt_ms": log.rttMs, "welcome_had_token": log.welcomeHadToken,
             "last_state": log.lastState, "games": log.games, "max_hint": log.maxHint, "max_hold": log.maxHold,
             "held_figures": Array(log.heldFigures).sorted(), "last_game": log.lastGame, "cleared": log.cleared,
             "clears": Array(log.clears).sorted(), "ready_figures": Array(log.readyFigures).sorted(), "shots": log.shots])
        log.lock.unlock()
    case "stop":
        link.stop()
        Thread.sleep(forTimeInterval: 0.3)
        out(["done": "stop"])
        exit(0)
    default: out(["error": "unknown command " + command])
    }
}
