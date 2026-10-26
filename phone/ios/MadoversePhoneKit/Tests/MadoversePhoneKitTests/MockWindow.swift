// A mock Window for the phone app's tests (SPEC T64): a TLS 1.3 WebSocket listener bound to 127.0.0.1 only, with a
// throwaway self-signed certificate made for each test run (deleted afterwards). It checks every message the phone
// sends against the protocol (shape, keys, size, order) and answers like the Window's PhoneGateway would.
import CryptoKit
import Foundation
import Network
import Security
@testable import MadoversePhoneKit

/// A self-signed P-256 identity made with the system's openssl in a temporary directory and imported in memory only.
struct TestIdentity: @unchecked Sendable { // SecIdentity is an immutable CF object
    let identity: SecIdentity
    let fingerprint: String

    static func make() throws -> TestIdentity {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("madoverse-mock-window-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let key = dir.appendingPathComponent("key.pem").path
        let cert = dir.appendingPathComponent("cert.pem").path
        let p12 = dir.appendingPathComponent("id.p12").path
        try run(["ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", key])
        try run(["req", "-new", "-x509", "-key", key, "-out", cert, "-days", "2", "-sha256", "-subj", "/CN=madoverse-mock-window"])
        try run(["pkcs12", "-export", "-inkey", key, "-in", cert, "-out", p12, "-passout", "pass:mock",
                 "-certpbe", "PBE-SHA1-3DES", "-keypbe", "PBE-SHA1-3DES", "-macalg", "sha1"])
        let data = try Data(contentsOf: URL(fileURLWithPath: p12))
        var items: CFArray?
        let options: [String: Any] = [kSecImportExportPassphrase as String: "mock", kSecImportToMemoryOnly as String: true]
        let status = SecPKCS12Import(data as CFData, options as CFDictionary, &items)
        guard status == errSecSuccess, let list = items as? [[String: Any]], let first = list.first,
              let identityRef = first[kSecImportItemIdentity as String] else {
            throw NSError(domain: "TestIdentity", code: Int(status))
        }
        let identity = identityRef as! SecIdentity
        var certificate: SecCertificate?
        SecIdentityCopyCertificate(identity, &certificate)
        return TestIdentity(identity: identity, fingerprint: PhoneLink.fingerprint(of: certificate!))
    }

    private static func run(_ arguments: [String]) throws {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/openssl")
        process.arguments = arguments
        process.standardOutput = FileHandle.nullDevice
        process.standardError = FileHandle.nullDevice
        try process.run()
        process.waitUntilExit()
        guard process.terminationStatus == 0 else {
            throw NSError(domain: "openssl", code: Int(process.terminationStatus), userInfo: ["args": arguments.joined(separator: " ")])
        }
    }
}

final class MockWindow: @unchecked Sendable {
    struct Received {
        let type: String
        let object: [String: Any]
        let bytes: Int
        let time: Double
    }

    let fingerprint: String
    private let identity: SecIdentity
    private let queue = DispatchQueue(label: "mock-window")
    private var listener: NWListener?
    private(set) var port: UInt16 = 0

    // Everything below is touched on `queue` only; tests read it through `sync`.
    private var received: [Received] = []
    private var violations: [String] = []
    private var closeCodesFromPhone: [UInt16] = []
    private var accepted = 0
    private var validCodes = Set<String>()
    private var usedCodes = Set<String>()
    private var tokens = Set<String>()
    private var busy = false
    /// End the TCP connection right after the close frame (no wait for the phone's reply).
    private var abruptClose = false
    private var active: NWConnection?
    private var connections: [Int: NWConnection] = [:]
    private var nextConnectionID = 0
    private var greeted = Set<Int>()
    private var markerIDs = [0, 1, 2, 3]

    init(identity: TestIdentity) {
        self.identity = identity.identity
        self.fingerprint = identity.fingerprint
    }

    func start() async throws {
        let tls = NWProtocolTLS.Options()
        let sec = tls.securityProtocolOptions
        sec_protocol_options_set_local_identity(sec, sec_identity_create(identity)!)
        sec_protocol_options_set_min_tls_protocol_version(sec, .TLSv13)
        let ws = NWProtocolWebSocket.Options()
        ws.autoReplyPing = true
        ws.maximumMessageSize = 1 << 20 // the mock measures sizes itself
        let parameters = NWParameters(tls: tls)
        parameters.defaultProtocolStack.applicationProtocols.insert(ws, at: 0)
        // Loopback only: the automated tests never bind a listener to a LAN interface (AGENTS.md).
        parameters.requiredLocalEndpoint = .hostPort(host: "127.0.0.1", port: .any)
        parameters.allowLocalEndpointReuse = true
        let listener = try NWListener(using: parameters)
        self.listener = listener
        listener.newConnectionHandler = { [weak self] conn in self?.accept(conn) }
        let ready = AsyncStream<Bool> { continuation in
            listener.stateUpdateHandler = { state in
                switch state {
                case .ready: continuation.yield(true); continuation.finish()
                case .failed, .cancelled: continuation.yield(false); continuation.finish()
                default: break
                }
            }
        }
        listener.start(queue: queue)
        for await ok in ready {
            guard ok, let port = listener.port?.rawValue else { throw NSError(domain: "MockWindow", code: 1) }
            self.port = port
        }
    }

    func stop() {
        queue.sync {
            for conn in connections.values { conn.cancel() }
            connections.removeAll()
            active = nil
            listener?.cancel()
        }
    }

    // MARK: Test controls

    func addPairingCode(_ code: String) { queue.sync { _ = validCodes.insert(code) } }
    func expireCode(_ code: String) { queue.sync { _ = validCodes.remove(code) } }
    func revoke(_ token: String) { queue.sync { _ = tokens.remove(token) } }
    func setBusy(_ value: Bool) { queue.sync { busy = value } }
    func setAbruptClose(_ value: Bool) { queue.sync { abruptClose = value } }
    func setMarkerIDs(_ ids: [Int]) { queue.sync { markerIDs = ids } }

    var allReceived: [Received] { queue.sync { received } }
    var allViolations: [String] { queue.sync { violations } }
    var phoneCloseCodes: [UInt16] { queue.sync { closeCodesFromPhone } }
    var acceptedConnections: Int { queue.sync { accepted } }
    var hasActive: Bool { queue.sync { active != nil } }
    var knownTokens: Set<String> { queue.sync { tokens } }

    /// Sends raw text to the connected phone.
    func send(_ text: String) {
        queue.sync {
            guard let conn = active else { return }
            Self.sendText(text, on: conn)
        }
    }

    /// Ends the connection without a close frame (a dropped Wi-Fi link or a crashed Window).
    func dropActive() {
        queue.sync {
            active?.cancel()
            active = nil
        }
    }

    func closeActive(code: UInt16) {
        queue.sync {
            guard let conn = active else { return }
            Self.close(conn, code: code, abrupt: abruptClose)
            active = nil
        }
    }

    // MARK: Connection handling (on `queue`)

    private func accept(_ conn: NWConnection) {
        accepted += 1
        let id = nextConnectionID
        nextConnectionID += 1
        connections[id] = conn
        conn.stateUpdateHandler = { _ in }
        conn.start(queue: queue)
        receive(on: conn, id: id)
    }

    private func receive(on conn: NWConnection, id: Int) {
        conn.receiveMessage { [weak self] data, context, _, error in
            guard let self else { return }
            if error != nil { self.ended(conn, id: id); return }
            guard let metadata = context?.protocolMetadata(definition: NWProtocolWebSocket.definition) as? NWProtocolWebSocket.Metadata else {
                if data == nil { self.ended(conn, id: id) }
                return
            }
            switch metadata.opcode {
            case .close:
                switch metadata.closeCode {
                case .privateCode(let c), .applicationCode(let c): self.closeCodesFromPhone.append(c)
                case .protocolCode(let d): self.closeCodesFromPhone.append(d.rawValue)
                @unknown default: break
                }
                self.ended(conn, id: id)
                return
            case .binary:
                self.violations.append("binary frame")
            case .text:
                self.handle(data ?? Data(), from: conn, id: id)
            default:
                break
            }
            self.receive(on: conn, id: id)
        }
    }

    private func ended(_ conn: NWConnection, id: Int) {
        if active === conn { active = nil }
        connections[id] = nil
        conn.cancel()
    }

    private func handle(_ data: Data, from conn: NWConnection, id: Int) {
        let now = HostClock.seconds()
        guard let object = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else {
            violations.append("not a JSON object")
            return
        }
        let type = object["type"] as? String ?? "?"
        violations.append(contentsOf: Self.check(object, bytes: data.count).map { "\(type): \($0)" })
        received.append(Received(type: type, object: object, bytes: data.count, time: now))
        if !greeted.contains(id) {
            guard type == "hello" else {
                violations.append("\(type) before hello")
                return
            }
            greeted.insert(id)
            hello(object, on: conn)
            return
        }
        switch type {
        case "hello":
            violations.append("second hello")
        case "ping":
            let seq = object["seq"] as? Int ?? -1
            let t = (object["t_phone_ns"] as? NSNumber)?.int64Value ?? 0
            let tw = HostClock.nowNs()
            Self.sendText("{\"v\":1,\"type\":\"pong\",\"seq\":\(seq),\"t_phone_ns\":\(t),\"t_window_ns\":\(tw),\"t_window_rx_ns\":\(Int64(now * 1e9)),\"t_window_tx_ns\":\(tw)}", on: conn)
        case "shoot":
            // Every shot misses here; the real Window judges it against the figures.
            let seq = object["seq"] as? Int ?? -1
            Self.sendText("{\"v\":1,\"type\":\"shot\",\"seq\":\(seq),\"hit\":false}", on: conn)
        default:
            break
        }
    }

    private func hello(_ object: [String: Any], on conn: NWConnection) {
        if busy || (active != nil && active !== conn) {
            Self.close(conn, code: CloseCode.busy.rawValue, abrupt: abruptClose)
            return
        }
        let ids = markerIDs.map(String.init).joined(separator: ",")
        if let code = object["pairing_code"] as? String {
            guard validCodes.contains(code), !usedCodes.contains(code) else {
                Self.close(conn, code: CloseCode.pairingCodeRejected.rawValue, abrupt: abruptClose)
                return
            }
            usedCodes.insert(code)
            let token = Hex.string((0..<32).map { _ in UInt8.random(in: 0...255) })
            tokens.insert(token)
            active = conn
            Self.sendText("{\"v\":1,\"type\":\"welcome\",\"dictionary\":\"aruco_4x4_50\",\"marker_ids\":[\(ids)],\"mode\":\"stereo\",\"state\":\"running\",\"device_token\":\"\(token)\"}", on: conn)
        } else if let token = object["device_token"] as? String {
            guard tokens.contains(token) else {
                Self.close(conn, code: CloseCode.deviceUnknown.rawValue, abrupt: abruptClose)
                return
            }
            active = conn
            Self.sendText("{\"v\":1,\"type\":\"welcome\",\"dictionary\":\"aruco_4x4_50\",\"marker_ids\":[\(ids)],\"mode\":\"stereo\",\"state\":\"running\"}", on: conn)
        }
    }

    private static func sendText(_ text: String, on conn: NWConnection) {
        let metadata = NWProtocolWebSocket.Metadata(opcode: .text)
        let context = NWConnection.ContentContext(identifier: "text", metadata: [metadata])
        conn.send(content: Data(text.utf8), contentContext: context, isComplete: true, completion: .idempotent)
    }

    private static func close(_ conn: NWConnection, code: UInt16, abrupt: Bool = false) {
        let metadata = NWProtocolWebSocket.Metadata(opcode: .close)
        metadata.closeCode = code >= 4000 ? .privateCode(code) : .applicationCode(code)
        let context = NWConnection.ContentContext(identifier: "close", metadata: [metadata])
        conn.send(content: nil, contentContext: context, isComplete: true, completion: .contentProcessed { _ in
            if abrupt { conn.forceCancel() } else { DispatchQueue.global().asyncAfter(deadline: .now() + 0.2) { conn.cancel() } }
        })
    }

    // MARK: The Window's view of a phone message (strict: exactly these keys)

    static func check(_ o: [String: Any], bytes: Int) -> [String] {
        var problems = [String]()
        if bytes > PhoneProtocol.maxMessageBytes { problems.append("\(bytes) bytes") }
        if !isInt(o["v"], equalTo: 1) { problems.append("v") }
        func keys(_ object: [String: Any], _ allowed: Set<String>, _ label: String) {
            let extra = Set(object.keys).subtracting(allowed)
            let missing = allowed.subtracting(object.keys)
            if !extra.isEmpty { problems.append("\(label) extra keys \(extra.sorted())") }
            if !missing.isEmpty { problems.append("\(label) missing \(missing.sorted())") }
        }
        switch o["type"] as? String {
        case "hello":
            let credential = o["device_token"] != nil ? "device_token" : "pairing_code"
            if o["device_token"] != nil && o["pairing_code"] != nil { problems.append("both credentials") }
            keys(o, ["v", "type", "app_version", "device_name", credential, "camera", "dictionary"], "hello")
            if let token = o["device_token"] { if !isHex(token, 64) { problems.append("device_token") } }
            if let code = o["pairing_code"] { if !isHex(code, 32) { problems.append("pairing_code") } }
            if let camera = o["camera"] as? [String: Any] {
                keys(camera, ["width", "height"], "camera")
                if !isInt(camera["width"]) || !isInt(camera["height"]) { problems.append("camera size") }
            } else { problems.append("camera") }
            if !PhoneProtocol.dictionaries.contains(o["dictionary"] as? String ?? "") { problems.append("dictionary") }
        case "markers":
            keys(o, ["v", "type", "seq", "t_capture_ns", "image", "intrinsics", "markers"], "markers")
            if !isInt(o["seq"]) || !isInt(o["t_capture_ns"]) { problems.append("seq/t_capture_ns") }
            if let image = o["image"] as? [String: Any] {
                keys(image, ["width", "height", "orientation_deg"], "image")
                if !isInt(image["width"]) || !isInt(image["height"]) { problems.append("image size") }
                if ![0, 90, 180, 270].contains((image["orientation_deg"] as? NSNumber)?.intValue ?? -1) { problems.append("orientation_deg") }
            } else { problems.append("image") }
            if let k = o["intrinsics"] as? [String: Any] {
                keys(k, ["fx", "fy", "cx", "cy"], "intrinsics")
                for key in ["fx", "fy", "cx", "cy"] where !isNumber(k[key]) { problems.append("intrinsics.\(key)") }
            } else { problems.append("intrinsics") }
            if let markers = o["markers"] as? [Any] {
                if markers.count > PhoneProtocol.maxMarkersPerFrame { problems.append("\(markers.count) markers") }
                for case let m as [String: Any] in markers {
                    keys(m, ["id", "corners"], "marker")
                    if !isInt(m["id"]) { problems.append("marker id") }
                    let corners = m["corners"] as? [[Any]] ?? []
                    if corners.count != 4 || !corners.allSatisfy({ $0.count == 2 && isNumber($0[0]) && isNumber($0[1]) }) {
                        problems.append("marker corners")
                    }
                }
            } else { problems.append("markers") }
        case "ping":
            keys(o, o["last_pong"] == nil ? ["v", "type", "seq", "t_phone_ns"] : ["v", "type", "seq", "t_phone_ns", "last_pong"], "ping")
            if !isInt(o["seq"]) || !isInt(o["t_phone_ns"]) { problems.append("ping fields") }
            if let last = o["last_pong"] {
                if let l = last as? [String: Any] {
                    keys(l, ["seq", "t_phone_rx_ns"], "last_pong")
                    if !isInt(l["seq"]) || !isInt(l["t_phone_rx_ns"]) { problems.append("last_pong fields") }
                } else { problems.append("last_pong") }
            }
        case "shoot":
            keys(o, ["v", "type", "seq", "t_phone_ns"], "shoot")
            if !isInt(o["seq"]) || !isInt(o["t_phone_ns"]) { problems.append("shoot fields") }
        default:
            problems.append("unknown type")
        }
        return problems
    }

    private static func isNumber(_ value: Any?) -> Bool {
        guard let n = value as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID() else { return false }
        return n.doubleValue.isFinite
    }

    private static func isInt(_ value: Any?, equalTo expected: Int? = nil) -> Bool {
        guard isNumber(value), let n = value as? NSNumber, n.doubleValue == n.doubleValue.rounded() else { return false }
        return expected.map { n.intValue == $0 } ?? true
    }

    private static func isHex(_ value: Any, _ length: Int) -> Bool {
        guard let s = value as? String else { return false }
        return Hex.isLowercaseHex(s, length: length)
    }
}
