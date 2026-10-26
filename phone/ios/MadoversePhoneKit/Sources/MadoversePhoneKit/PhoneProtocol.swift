// The messages between the phone and the Window (SPEC 13.6, docs/madoverse/phone-app.md "通信の形"). Version 1:
// one JSON object per WebSocket text frame, UTF-8, at most 4096 bytes, each with "v": 1 and "type".
import Foundation

public enum PhoneProtocol {
    public static let version = 1
    public static let path = "/phone"
    public static let defaultPort: UInt16 = 8767
    public static let maxMessageBytes = 4096
    public static let maxMarkersPerFrame = 24
    /// The Window rejects more than 120 messages a second; the phone keeps below it.
    public static let windowMessagesPerSecond = 120
    public static let maxMarkersMessagesPerSecond = 60
    public static let maxSentMessagesPerSecond = 110
    /// Shots of the light arrow (the trick-art game's `clear: shoot`, 2026-10-26): the phone sends at most this many a
    /// second; the Window ignores more than 5.
    public static let maxShotsPerSecond = 4
    public static let dictionaries: Set<String> = ["aruco_4x4_50", "aruco_4x4_100", "aruco_5x5_100", "aruco_6x6_250", "apriltag_36h11"]
    public static let defaultDictionary = "aruco_4x4_50"
}

/// WebSocket close codes the Window uses to say why it ends a connection.
public enum CloseCode: UInt16, Sendable {
    case protocolViolation = 4000
    case pairingCodeRejected = 4001
    case deviceUnknown = 4002
    case busy = 4003
    case modeClosed = 4004
}

// MARK: - Phone → Window

public enum Credential: Equatable, Sendable {
    case deviceToken(String)
    case pairingCode(String)
}

public struct Hello: Equatable, Sendable {
    public var appVersion: String
    public var deviceName: String
    public var credential: Credential
    public var cameraWidth: Int
    public var cameraHeight: Int
    public var dictionary: String

    public init(appVersion: String, deviceName: String, credential: Credential, cameraWidth: Int, cameraHeight: Int,
                dictionary: String) {
        self.appVersion = appVersion
        self.deviceName = deviceName
        self.credential = credential
        self.cameraWidth = cameraWidth
        self.cameraHeight = cameraHeight
        self.dictionary = dictionary
    }
}

/// The last `pong` the phone received and when (the phone's clock): the Window's t4 for the round trip and clock offset.
public struct LastPong: Equatable, Sendable {
    public var seq: UInt64
    public var phoneReceiveNs: Int64

    public init(seq: UInt64, phoneReceiveNs: Int64) {
        self.seq = seq
        self.phoneReceiveNs = phoneReceiveNs
    }
}

public enum OutgoingMessage: Equatable, Sendable {
    case hello(Hello)
    case markers(seq: UInt64, frame: MarkerFrame)
    case ping(seq: UInt64, phoneTimeNs: Int64, lastPong: LastPong?)
    /// The user shot the light arrow through the sight (only while the Window's `game` says `clear: shoot`).
    case shoot(seq: UInt64, phoneTimeNs: Int64)
}

public enum EncodeError: Error, Equatable {
    case invalid(String)
    case tooLarge(Int)
}

extension OutgoingMessage {
    /// Compact, deterministic JSON. Corners and intrinsics have two decimals (0.005 px), so 24 markers stay near 2.4 KB.
    public func encoded() throws -> Data {
        var w = JSONWriter()
        switch self {
        case .hello(let hello):
            guard hello.cameraWidth > 0, hello.cameraHeight > 0 else { throw EncodeError.invalid("camera") }
            w.begin(type: "hello")
            w.key("app_version"); w.string(String(hello.appVersion.prefix(32)))
            w.key("device_name"); w.string(String(hello.deviceName.prefix(64)))
            switch hello.credential {
            case .deviceToken(let token):
                guard Hex.isLowercaseHex(token, length: 64) else { throw EncodeError.invalid("device_token") }
                w.key("device_token"); w.string(token)
            case .pairingCode(let code):
                guard Hex.isLowercaseHex(code, length: 32) else { throw EncodeError.invalid("pairing_code") }
                w.key("pairing_code"); w.string(code)
            }
            w.key("camera"); w.raw("{\"width\":\(hello.cameraWidth),\"height\":\(hello.cameraHeight)}")
            w.key("dictionary"); w.string(hello.dictionary)
            w.end()
        case .markers(let seq, let frame):
            guard frame.image.isValid else { throw EncodeError.invalid("image") }
            guard frame.intrinsics.isValid else { throw EncodeError.invalid("intrinsics") }
            guard frame.markers.count <= PhoneProtocol.maxMarkersPerFrame else { throw EncodeError.invalid("markers") }
            w.begin(type: "markers")
            w.key("seq"); w.raw(String(seq))
            w.key("t_capture_ns"); w.raw(String(frame.captureTimeNs))
            w.key("image")
            w.raw("{\"width\":\(frame.image.width),\"height\":\(frame.image.height),\"orientation_deg\":\(frame.image.orientationDegrees)}")
            let k = frame.intrinsics
            w.key("intrinsics")
            w.raw("{\"fx\":\(fixed2(k.fx)),\"fy\":\(fixed2(k.fy)),\"cx\":\(fixed2(k.cx)),\"cy\":\(fixed2(k.cy))}")
            w.key("markers")
            var list = "["
            for (i, marker) in frame.markers.enumerated() {
                guard marker.isValid else { throw EncodeError.invalid("marker") }
                if i > 0 { list += "," }
                list += "{\"id\":\(marker.id),\"corners\":["
                for (j, p) in marker.corners.enumerated() {
                    if j > 0 { list += "," }
                    list += "[\(fixed2(p.x)),\(fixed2(p.y))]"
                }
                list += "]}"
            }
            list += "]"
            w.raw(list)
            w.end()
        case .ping(let seq, let phoneTimeNs, let lastPong):
            w.begin(type: "ping")
            w.key("seq"); w.raw(String(seq))
            w.key("t_phone_ns"); w.raw(String(phoneTimeNs))
            if let lastPong {
                w.key("last_pong"); w.raw("{\"seq\":\(lastPong.seq),\"t_phone_rx_ns\":\(lastPong.phoneReceiveNs)}")
            }
            w.end()
        case .shoot(let seq, let phoneTimeNs):
            w.begin(type: "shoot")
            w.key("seq"); w.raw(String(seq))
            w.key("t_phone_ns"); w.raw(String(phoneTimeNs))
            w.end()
        }
        let data = Data(w.text.utf8)
        guard data.count <= PhoneProtocol.maxMessageBytes else { throw EncodeError.tooLarge(data.count) }
        return data
    }
}

private func fixed2(_ value: Double) -> String {
    // String(format:) without a locale always writes '.' as the decimal separator.
    let text = String(format: "%.2f", value)
    return text == "-0.00" ? "0.00" : text
}

private struct JSONWriter {
    var text = ""
    private var needsComma = false

    mutating func begin(type: String) {
        text = "{\"v\":\(PhoneProtocol.version),\"type\":\"\(type)\""
        needsComma = true
    }

    mutating func key(_ name: String) {
        if needsComma { text += "," }
        text += "\"\(name)\":"
        needsComma = true
    }

    mutating func raw(_ value: String) { text += value }

    mutating func string(_ value: String) {
        text += "\""
        for scalar in value.unicodeScalars {
            switch scalar {
            case "\"": text += "\\\""
            case "\\": text += "\\\\"
            case "\n": text += "\\n"
            case "\r": text += "\\r"
            case "\t": text += "\\t"
            default:
                if scalar.value < 0x20 || scalar.value == 0x2028 || scalar.value == 0x2029 {
                    text += String(format: "\\u%04x", scalar.value)
                } else {
                    text.unicodeScalars.append(scalar)
                }
            }
        }
        text += "\""
    }

    mutating func end() { text += "}" }
}

// MARK: - Window → phone

public struct Welcome: Equatable, Sendable {
    public var dictionary: String
    public var markerIDs: [Int]
    public var mode: String
    public var state: String
    /// Present only in answer to a pairing code.
    public var deviceToken: String?
}

public struct PoseStatus: Equatable, Sendable {
    public var ok: Bool
    /// "" or no_markers, too_few_inliers, residual, distance, ambiguous, out_of_range (others are shown as they are).
    public var reason: String
    public var markersUsed: Int
    public var rmsPx: Double?
    /// tracking, phone_stale or phone_lost.
    public var state: String
}

public struct GameState: Equatable, Sendable {
    public var figuresTotal: Int
    public var figuresCleared: Int
    public var figureID: String?
    /// How much of the hold time the current figure has been kept in the sight (0...1).
    public var hold: Double
    /// Hint strength (0...1).
    public var hint: Double
    /// How a figure is cleared: "hold" (keep it in the sight for hold_s) or "shoot" (shoot the light arrow while it
    /// forms; 2026-10-26). Absent from older Windows: "hold".
    public var clear: String = "hold"
    /// With "shoot": the figure forms in the sight now, a shot would hit it.
    public var ready: Bool = false
    /// The island's stage in a run (2026-10-26): its number and how many there are; nil when not a stage.
    public var stageNumber: Int?
    public var stageCount: Int?

    public init(figuresTotal: Int, figuresCleared: Int, figureID: String?, hold: Double, hint: Double, clear: String = "hold", ready: Bool = false,
                stageNumber: Int? = nil, stageCount: Int? = nil) {
        self.figuresTotal = figuresTotal
        self.figuresCleared = figuresCleared
        self.figureID = figureID
        self.hold = hold
        self.hint = hint
        self.clear = clear
        self.ready = ready
        self.stageNumber = stageNumber
        self.stageCount = stageCount
    }
}

/// The Window's answer to one `shoot`: whether the arrow hits a figure (its clear follows as `cleared`).
public struct Shot: Equatable, Sendable {
    public var seq: UInt64
    public var hit: Bool
    public var figureID: String?
}

public struct Cleared: Equatable, Sendable {
    public var figureID: String
    public var label: String?
    public var figuresCleared: Int?
    public var figuresTotal: Int?
}

public struct Notice: Equatable, Sendable {
    /// phone_lost, out_of_range, show_markers, mode_ending, ... ; "none" clears the notice.
    public var code: String
    public var text: String?
}

public struct Pong: Equatable, Sendable {
    public var seq: UInt64
    public var phoneTimeNs: Int64
    public var windowTimeNs: Int64
}

public enum IncomingMessage: Equatable, Sendable {
    case welcome(Welcome)
    case poseStatus(PoseStatus)
    case game(GameState)
    case cleared(Cleared)
    case notice(Notice)
    case pong(Pong)
    case shot(Shot)

    public var type: String {
        switch self {
        case .welcome: return "welcome"
        case .poseStatus: return "pose_status"
        case .game: return "game"
        case .cleared: return "cleared"
        case .notice: return "notice"
        case .pong: return "pong"
        case .shot: return "shot"
        }
    }
}

public enum DecodeError: Error, Equatable, CustomStringConvertible {
    case tooLarge(Int)
    case notJSONObject
    case wrongVersion
    case unknownType(String)
    case missing(String)
    case badValue(String)

    public var description: String {
        switch self {
        case .tooLarge(let n): return "message of \(n) bytes"
        case .notJSONObject: return "not a JSON object"
        case .wrongVersion: return "wrong or missing version"
        case .unknownType(let t): return "unknown type \(t.prefix(32))"
        case .missing(let k): return "missing \(k)"
        case .badValue(let k): return "bad value for \(k)"
        }
    }
}

extension IncomingMessage {
    /// Strict on the type, the required fields and their types; extra keys of a known type are ignored.
    public static func decode(_ data: Data) throws -> IncomingMessage {
        guard data.count <= PhoneProtocol.maxMessageBytes else { throw DecodeError.tooLarge(data.count) }
        guard let object = try? JSONSerialization.jsonObject(with: data), let o = object as? [String: Any] else {
            throw DecodeError.notJSONObject
        }
        let r = FieldReader(o)
        guard let v = try? r.int("v"), v == PhoneProtocol.version else { throw DecodeError.wrongVersion }
        let type = try r.string("type")
        switch type {
        case "welcome":
            let dictionary = try r.string("dictionary")
            guard PhoneProtocol.dictionaries.contains(dictionary) else { throw DecodeError.badValue("dictionary") }
            let ids = try r.intArray("marker_ids")
            guard ids.count <= 1000, ids.allSatisfy({ $0 >= 0 && $0 < 100_000 }) else { throw DecodeError.badValue("marker_ids") }
            let token = try r.optionalString("device_token")
            if let token, !Hex.isLowercaseHex(token, length: 64) { throw DecodeError.badValue("device_token") }
            return .welcome(Welcome(dictionary: dictionary, markerIDs: ids, mode: try r.string("mode"),
                                    state: try r.string("state"), deviceToken: token))
        case "pose_status":
            let used = try r.int("markers_used")
            guard used >= 0 else { throw DecodeError.badValue("markers_used") }
            let rms = try r.optionalDouble("rms_px")
            if let rms, !(rms >= 0) { throw DecodeError.badValue("rms_px") }
            return .poseStatus(PoseStatus(ok: try r.bool("ok"), reason: try r.string("reason"), markersUsed: used,
                                          rmsPx: rms, state: try r.string("state")))
        case "game":
            let total = try r.int("figures_total"), cleared = try r.int("figures_cleared")
            guard total >= 0, cleared >= 0 else { throw DecodeError.badValue("figures") }
            let hold = try r.optionalDouble("hold") ?? 0, hint = try r.optionalDouble("hint") ?? 0
            guard (0...1).contains(hold) else { throw DecodeError.badValue("hold") }
            guard (0...1).contains(hint) else { throw DecodeError.badValue("hint") }
            // An unknown way to clear (a newer Window) is shown as holding: the phone never shoots then.
            let clear = try r.optionalString("clear") ?? "hold"
            // The stage (2026-10-26): {"number": n, "count": m}, 1 <= n <= m; absent when the island is not a stage.
            var stageNumber: Int?, stageCount: Int?
            if let stage = r.object["stage"] {
                guard let o = stage as? [String: Any] else { throw DecodeError.badValue("stage") }
                let s = FieldReader(o)
                let n = try s.int("number"), m = try s.int("count")
                guard n >= 1, n <= m, m <= 99 else { throw DecodeError.badValue("stage") }
                stageNumber = n
                stageCount = m
            }
            return .game(GameState(figuresTotal: total, figuresCleared: cleared, figureID: try r.optionalString("figure_id"),
                                   hold: hold, hint: hint, clear: clear == "shoot" ? "shoot" : "hold", ready: try r.optionalBool("ready") ?? false,
                                   stageNumber: stageNumber, stageCount: stageCount))
        case "cleared":
            return .cleared(Cleared(figureID: try r.string("figure_id"), label: try r.optionalString("label"),
                                    figuresCleared: try r.optionalInt("figures_cleared"),
                                    figuresTotal: try r.optionalInt("figures_total")))
        case "notice":
            return .notice(Notice(code: try r.string("code"), text: try r.optionalString("text")))
        case "pong":
            let seq = try r.int("seq")
            guard seq >= 0 else { throw DecodeError.badValue("seq") }
            return .pong(Pong(seq: UInt64(seq), phoneTimeNs: try r.int64("t_phone_ns"), windowTimeNs: try r.int64("t_window_ns")))
        case "shot":
            let seq = try r.int("seq")
            guard seq >= 0 else { throw DecodeError.badValue("seq") }
            return .shot(Shot(seq: UInt64(seq), hit: try r.bool("hit"), figureID: try r.optionalString("figure_id")))
        default:
            throw DecodeError.unknownType(type)
        }
    }
}

/// Typed access to a decoded JSON object. JSON booleans and numbers are told apart (both arrive as NSNumber).
private struct FieldReader {
    let object: [String: Any]

    init(_ object: [String: Any]) { self.object = object }

    private func number(_ key: String) throws -> NSNumber? {
        guard let value = object[key] else { return nil }
        guard let n = value as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID() else { throw DecodeError.badValue(key) }
        return n
    }

    func int(_ key: String) throws -> Int {
        guard let v = try optionalInt(key) else { throw DecodeError.missing(key) }
        return v
    }

    func optionalInt(_ key: String) throws -> Int? {
        guard let n = try number(key) else { return nil }
        let d = n.doubleValue
        guard d.isFinite, d == d.rounded(), abs(d) < 9.0e15 else { throw DecodeError.badValue(key) }
        return n.intValue
    }

    func int64(_ key: String) throws -> Int64 {
        guard let n = try number(key) else { throw DecodeError.missing(key) }
        // Large nanosecond counts must be integers; JSONSerialization keeps them exact as Int64.
        guard n.doubleValue.isFinite, n.doubleValue == n.doubleValue.rounded() else { throw DecodeError.badValue(key) }
        return n.int64Value
    }

    func optionalDouble(_ key: String) throws -> Double? {
        guard let n = try number(key) else { return nil }
        guard n.doubleValue.isFinite else { throw DecodeError.badValue(key) }
        return n.doubleValue
    }

    func bool(_ key: String) throws -> Bool {
        guard let value = object[key] else { throw DecodeError.missing(key) }
        guard let n = value as? NSNumber, CFGetTypeID(n) == CFBooleanGetTypeID() else { throw DecodeError.badValue(key) }
        return n.boolValue
    }

    func optionalBool(_ key: String) throws -> Bool? {
        guard object[key] != nil else { return nil }
        return try bool(key)
    }

    func string(_ key: String) throws -> String {
        guard let v = try optionalString(key) else { throw DecodeError.missing(key) }
        return v
    }

    func optionalString(_ key: String) throws -> String? {
        guard let value = object[key] else { return nil }
        guard let s = value as? String, s.utf8.count <= 512 else { throw DecodeError.badValue(key) }
        return s
    }

    func intArray(_ key: String) throws -> [Int] {
        guard let value = object[key] else { throw DecodeError.missing(key) }
        guard let list = value as? [Any] else { throw DecodeError.badValue(key) }
        return try list.map { item in
            guard let n = item as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID(),
                  n.doubleValue == n.doubleValue.rounded() else { throw DecodeError.badValue(key) }
            return n.intValue
        }
    }
}

enum Hex {
    static func isLowercaseHex(_ text: String, length: Int) -> Bool {
        text.utf8.count == length && text.utf8.allSatisfy { (0x30...0x39).contains($0) || (0x61...0x66).contains($0) }
    }

    static func string(_ bytes: some Sequence<UInt8>) -> String {
        bytes.map { String(format: "%02x", $0) }.joined()
    }

    static func bytes(_ text: String) -> [UInt8]? {
        let utf8 = Array(text.utf8)
        guard utf8.count % 2 == 0 else { return nil }
        var out = [UInt8]()
        out.reserveCapacity(utf8.count / 2)
        var i = 0
        while i < utf8.count {
            guard let hi = nibble(utf8[i]), let lo = nibble(utf8[i + 1]) else { return nil }
            out.append(hi << 4 | lo)
            i += 2
        }
        return out
    }

    private static func nibble(_ c: UInt8) -> UInt8? {
        switch c {
        case 0x30...0x39: return c - 0x30
        case 0x61...0x66: return c - 0x61 + 10
        case 0x41...0x46: return c - 0x41 + 10
        default: return nil
        }
    }
}
