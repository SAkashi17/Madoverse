// The connection to the Window (SPEC 13.6): WebSocket over TLS 1.3 pinned to the certificate's SHA-256 from the
// pairing QR code, `hello` with the device token (or the one-time pairing code), `markers` for every camera frame,
// `ping` every second, and automatic reconnection with the device token after a disconnection.
//
// All state lives on one serial queue. Events reach the app on `eventQueue` (the main queue by default).
import CryptoKit
import Foundation
import Network
import Security

public struct AppInfo: Sendable {
    public var appVersion: String
    public var deviceName: String

    public init(appVersion: String, deviceName: String) {
        self.appVersion = appVersion
        self.deviceName = deviceName
    }
}

public enum StopReason: Equatable, Sendable {
    case byUser
    /// The Window refused the pairing code (expired, used or unknown): scan a new QR code.
    case pairingRejected
    /// The Window does not know (or revoked) this phone's token; the pairing was deleted.
    case deviceUnknown
    /// The server's certificate is not the one in the QR code.
    case certificateMismatch
    /// The Window kept rejecting our messages, or kept sending malformed ones.
    case protocolErrors
}

public enum LinkState: Equatable, Sendable {
    case unpaired
    case connecting(attempt: Int)
    case connected
    case waiting(seconds: Double, reason: String)
    case stopped(StopReason)
}

public struct LinkStats: Equatable, Sendable {
    /// `markers` messages sent in the last second.
    public var markersPerSecond = 0
    public var droppedForRate = 0
    public var droppedForBacklog = 0
    public var droppedInvalid = 0
    public var roundTripMs: Double?
}

public enum LinkEvent: Sendable {
    case state(LinkState)
    case message(IncomingMessage)
    case paired(PairingRecord)
    /// The stored pairing was deleted (the Window does not know this phone any more).
    case forgotten
    case stats(LinkStats)
}

public final class PhoneLink: @unchecked Sendable {
    public struct Configuration: Sendable {
        public var connectTimeout: Double = 5
        public var helloTimeout: Double = 5
        public var pingInterval: Double = 1
        /// No message from the Window for this long (it answers every ping) ends the connection.
        public var silenceTimeout: Double = 4
        /// More unfinished sends than this and new `markers` are dropped instead of queued (latest wins).
        public var maxPendingSends = 2
        public var maxProtocolErrors = 3
        /// A connection that stays without a protocol error this long clears the count of errors.
        public var protocolErrorsForgetAfter: Double = 10
        /// After the connection is reported lost, how long a close frame still on its way may decide what to do.
        public var closeGrace: Double = 0.3
        public var backoff = Backoff()

        public init() {}
    }

    private enum Target {
        case token(PairingRecord)
        case code(PairingInfo)

        var host: String {
            switch self { case .token(let r): return r.host; case .code(let i): return i.host }
        }
        var port: UInt16 {
            switch self { case .token(let r): return r.port; case .code(let i): return i.port }
        }
        var fingerprint: String {
            switch self { case .token(let r): return r.certSHA256; case .code(let i): return i.certSHA256 }
        }
    }

    private let store: PairingStore
    private let app: AppInfo
    private let configuration: Configuration
    private let eventQueue: DispatchQueue
    private let queue = DispatchQueue(label: "local.madoverse.phone.link")
    private let handler: @Sendable (LinkEvent) -> Void

    private var target: Target?
    private var connection: NWConnection?
    private var generation = 0
    private var state: LinkState = .unpaired
    private var welcomed = false
    private var pinFailed = false
    /// The generation whose loss is waiting for `closeGrace` (a close code in that time decides instead).
    private var lossPending = -1
    private var backoff: Backoff
    private var protocolErrors = 0
    private var retryWork: DispatchWorkItem?
    private var pingTimer: DispatchSourceTimer?

    private var cameraWidth = 1920
    private var cameraHeight = 1440
    private var dictionary = PhoneProtocol.defaultDictionary
    private var knownIDs = Set<Int>()
    private var frameSeq: UInt64 = 0
    private var pingSeq: UInt64 = 0
    private var shotSeq: UInt64 = 0
    private var pendingSends = 0
    private var lastReceive = 0.0
    private var connectedAt = 0.0
    private var lastPong: LastPong?
    private var markerLimiter = SlidingWindowLimiter(limit: PhoneProtocol.maxMarkersMessagesPerSecond)
    private var sendLimiter = SlidingWindowLimiter(limit: PhoneProtocol.maxSentMessagesPerSecond)
    private var receiveLimiter = SlidingWindowLimiter(limit: PhoneProtocol.windowMessagesPerSecond)
    private var shotLimiter = SlidingWindowLimiter(limit: PhoneProtocol.maxShotsPerSecond)
    private var stats = LinkStats()
    private var markersThisSecond = 0

    public init(store: PairingStore, app: AppInfo, configuration: Configuration = Configuration(),
                eventQueue: DispatchQueue = .main, onEvent: @escaping @Sendable (LinkEvent) -> Void) {
        self.store = store
        self.app = app
        self.configuration = configuration
        self.eventQueue = eventQueue
        self.handler = onEvent
        self.backoff = configuration.backoff
    }

    // MARK: Public API (any thread)

    /// The sensor-oriented size of the camera images, sent in `hello`.
    public func setCamera(width: Int, height: Int) {
        queue.async { [self] in
            cameraWidth = width
            cameraHeight = height
        }
    }

    /// Connects with the stored device token, if there is one.
    public func start() {
        queue.async { [self] in
            if case .connected = state { return }
            if case .connecting = state { return }
            if let record = store.load() {
                target = .token(record)
            } else if case .code? = target {
                // keep the pairing code that is being used
            } else {
                target = nil
            }
            restart()
        }
    }

    /// Pairs with the code from a scanned QR code (replaces the stored pairing once the Window accepts it).
    public func pair(_ info: PairingInfo) {
        queue.async { [self] in
            target = .code(info)
            restart()
        }
    }

    public func stop() {
        queue.async { [self] in
            close(code: .protocolCode(.normalClosure))
            setState(.stopped(.byUser))
        }
    }

    /// Deletes the stored pairing and disconnects.
    public func forget() {
        queue.async { [self] in
            close(code: .protocolCode(.normalClosure))
            store.clear()
            target = nil
            emit(.forgotten)
            setState(.unpaired)
        }
    }

    /// Offers one camera frame. Dropped (but counted in `seq`) unless connected and within the limits.
    public func send(_ frame: MarkerFrame) {
        queue.async { [self] in sendFrame(frame) }
    }

    /// Shoots the light arrow through the sight (the trick-art game's `clear: shoot`): sent only while connected and
    /// at most `maxShotsPerSecond`, otherwise dropped. The Window answers with `shot` (and `cleared` on a hit).
    public func shoot() {
        queue.async { [self] in
            guard welcomed, lossPending != generation, shotLimiter.allow(now: HostClock.seconds()) else { return }
            if transmit(.shoot(seq: shotSeq, phoneTimeNs: HostClock.nowNs()), isMarkers: false) { shotSeq += 1 }
        }
    }

    // MARK: Connection

    private func restart() {
        backoff.reset()
        protocolErrors = 0
        connect()
    }

    private func connect() {
        retryWork?.cancel()
        retryWork = nil
        teardown()
        guard let target else {
            setState(.unpaired)
            return
        }
        guard let pin = Hex.bytes(target.fingerprint), pin.count == 32 else {
            setState(.stopped(.certificateMismatch))
            return
        }
        generation += 1
        let gen = generation
        pinFailed = false
        welcomed = false

        let tls = NWProtocolTLS.Options()
        let sec = tls.securityProtocolOptions
        sec_protocol_options_set_min_tls_protocol_version(sec, .TLSv13)
        sec_protocol_options_set_max_tls_protocol_version(sec, .TLSv13)
        sec_protocol_options_set_verify_block(sec, { [weak self] _, trust, complete in
            // Runs on `queue`. Only the pinned certificate counts; names, dates and chains are not used.
            let ok = PhoneLink.leafMatches(trust: trust, pin: pin)
            if !ok, let self, gen == self.generation { self.pinFailed = true }
            complete(ok)
        }, queue)

        let ws = NWProtocolWebSocket.Options()
        ws.autoReplyPing = true
        ws.maximumMessageSize = PhoneProtocol.maxMessageBytes
        let tcp = NWProtocolTCP.Options()
        tcp.noDelay = true
        tcp.connectionTimeout = max(1, Int(configuration.connectTimeout.rounded()))
        let parameters = NWParameters(tls: tls, tcp: tcp)
        parameters.defaultProtocolStack.applicationProtocols.insert(ws, at: 0)
        parameters.includePeerToPeer = false
        // Wi-Fi's voice access category (WMM AC_VO): small messages that must arrive now. It did not change the
        // stops measured on 2026-10-26 (about 95 ms every 520 ms): those were the Mac's Wi-Fi leaving its channel
        // for AWDL (docs/madoverse/phone-markers.md 10.5), which no setting here can change.
        parameters.serviceClass = .interactiveVoice

        var host = target.host.replacingOccurrences(of: "%", with: "%25")
        if host.contains(":") { host = "[\(host)]" }
        guard let url = URL(string: "wss://\(host):\(target.port)\(PhoneProtocol.path)") else {
            setState(.stopped(.protocolErrors))
            return
        }
        let conn = NWConnection(to: .url(url), using: parameters)
        conn.stateUpdateHandler = { [weak self] newState in
            guard let self, gen == self.generation else { return }
            self.connectionStateChanged(newState, conn: conn, gen: gen)
        }
        connection = conn
        setState(.connecting(attempt: backoff.attempt + 1))
        conn.start(queue: queue)
    }

    private func connectionStateChanged(_ newState: NWConnection.State, conn: NWConnection, gen: Int) {
        switch newState {
        case .ready:
            lastReceive = HostClock.seconds()
            sendHello()
            receiveNext(conn, gen: gen)
            queue.asyncAfter(deadline: .now() + configuration.helloTimeout) { [weak self] in
                guard let self, gen == self.generation, !self.welcomed else { return }
                self.retry("no welcome")
            }
        case .waiting(let error), .failed(let error):
            if pinFailed {
                teardown()
                setState(.stopped(.certificateMismatch))
            } else {
                lost("network: \(error.localizedDescription)", gen: gen)
            }
        default:
            break
        }
    }

    private func receiveNext(_ conn: NWConnection, gen: Int, draining: Int = 0) {
        conn.receiveMessage { [weak self] data, context, _, error in
            guard let self, gen == self.generation else { return }
            // The close frame first: when the connection ends right after it, the same completion also carries an
            // error ("Socket is not connected"), and the code must still decide (4001, 4002, 4004).
            let metadata = context?.protocolMetadata(definition: NWProtocolWebSocket.definition) as? NWProtocolWebSocket.Metadata
            if let metadata, metadata.opcode == .close {
                self.serverClosed(metadata.closeCode)
                return
            }
            if let error {
                // The WebSocket layer answers the Window's close frame and ends the connection by itself, while the
                // messages sent before it (a notice, then the close) are still waiting to be read: the first of them
                // arrives with the error. Read it and the rest, so that the close code still decides.
                self.lost("receive: \(error.localizedDescription)", gen: gen)
                guard let data, !data.isEmpty, metadata?.opcode == .text, draining < PhoneLink.maxDrained else { return }
                self.received(data)
                if gen == self.generation { self.receiveNext(conn, gen: gen, draining: draining + 1) }
                return
            }
            guard let metadata else {
                if data == nil { self.retry("closed") }
                else { self.violation("frame without WebSocket metadata") }
                return
            }
            switch metadata.opcode {
            case .close:
                self.serverClosed(metadata.closeCode)
                return
            case .binary:
                self.violation("binary frame")
                return
            case .text:
                self.received(data ?? Data())
            default:
                break // ping and pong frames are answered by the WebSocket layer
            }
            if gen == self.generation { self.receiveNext(conn, gen: gen) }
        }
    }

    private func received(_ data: Data) {
        let receivedNs = HostClock.nowNs()
        let now = Double(receivedNs) / 1e9
        lastReceive = now
        guard receiveLimiter.allow(now: now) else {
            violation("more than \(PhoneProtocol.windowMessagesPerSecond) messages a second")
            return
        }
        let message: IncomingMessage
        do {
            message = try IncomingMessage.decode(data)
        } catch {
            violation("\(error)")
            return
        }
        if !welcomed {
            guard case .welcome(let welcome) = message else {
                violation("\(message.type) before welcome")
                return
            }
            accept(welcome)
            return
        }
        switch message {
        case .welcome:
            violation("second welcome")
            return
        case .pong(let pong):
            stats.roundTripMs = Double(receivedNs - pong.phoneTimeNs) / 1e6
            lastPong = LastPong(seq: pong.seq, phoneReceiveNs: receivedNs)
        default:
            break
        }
        emit(.message(message))
    }

    private func accept(_ welcome: Welcome) {
        switch target {
        case .code(let info):
            guard let token = welcome.deviceToken else {
                violation("welcome without device_token after pairing")
                return
            }
            let record = PairingRecord(host: info.host, port: info.port, certSHA256: info.certSHA256, deviceToken: token,
                                       windowName: info.name, pairedAtUnix: Int64(Date().timeIntervalSince1970))
            try? store.save(record)
            target = .token(record)
            emit(.paired(record))
        case .token(var record):
            if let token = welcome.deviceToken, token != record.deviceToken {
                record.deviceToken = token
                try? store.save(record)
                target = .token(record)
            }
        case nil:
            violation("welcome without a target")
            return
        }
        welcomed = true
        connectedAt = HostClock.seconds()
        backoff.reset()
        frameSeq = 0
        pingSeq = 0
        shotSeq = 0
        lastPong = nil
        dictionary = welcome.dictionary
        knownIDs = Set(welcome.markerIDs)
        markerLimiter.reset()
        shotLimiter.reset()
        receiveLimiter.reset()
        startPing()
        setState(.connected)
        emit(.message(.welcome(welcome)))
    }

    private func serverClosed(_ code: NWProtocolWebSocket.CloseCode) {
        var value: UInt16?
        switch code {
        case .privateCode(let c), .applicationCode(let c): value = c
        case .protocolCode(let defined): value = defined.rawValue
        @unknown default: value = nil
        }
        teardown()
        switch value.flatMap(CloseCode.init(rawValue:)) {
        case .pairingCodeRejected?:
            target = store.load().map { .token($0) }
            setState(.stopped(.pairingRejected))
        case .deviceUnknown?:
            store.clear()
            target = nil
            emit(.forgotten)
            setState(.stopped(.deviceUnknown))
        case .protocolViolation?:
            protocolErrors += 1
            if protocolErrors >= configuration.maxProtocolErrors { setState(.stopped(.protocolErrors)) }
            else { scheduleRetry("rejected by the Window") }
        case .busy?:
            scheduleRetry("another phone is connected")
        case .modeClosed?:
            scheduleRetry("stereo mode closed")
        case nil:
            scheduleRetry("closed (\(value.map(String.init) ?? "no code"))")
        }
    }

    /// The Window sent something outside the protocol: close with 4000 and try again later (or stop).
    private func violation(_ reason: String) {
        close(code: .privateCode(CloseCode.protocolViolation.rawValue))
        protocolErrors += 1
        if protocolErrors >= configuration.maxProtocolErrors { setState(.stopped(.protocolErrors)) }
        else { scheduleRetry("protocol: \(reason)") }
    }

    private func retry(_ reason: String) {
        teardown()
        scheduleRetry(reason)
    }

    /// The connection ended without a close code (yet). A close frame can still be in a receive completion, so the
    /// retry waits `closeGrace`; `serverClosed` in that time tears the connection down and this does nothing.
    private func lost(_ reason: String, gen: Int) {
        guard gen == generation, lossPending != gen else { return }
        lossPending = gen
        pingTimer?.cancel()
        pingTimer = nil
        queue.asyncAfter(deadline: .now() + configuration.closeGrace) { [weak self] in
            guard let self, gen == self.generation else { return }
            self.retry(reason)
        }
    }

    private func scheduleRetry(_ reason: String) {
        guard target != nil else {
            setState(.unpaired)
            return
        }
        let delay = backoff.next()
        setState(.waiting(seconds: delay, reason: reason))
        let work = DispatchWorkItem { [weak self] in self?.connect() }
        retryWork = work
        queue.asyncAfter(deadline: .now() + delay, execute: work)
    }

    /// Sends a close frame (when connected) and drops the connection; later callbacks of it are ignored.
    private func close(code: NWProtocolWebSocket.CloseCode) {
        retryWork?.cancel()
        retryWork = nil
        if let conn = connection, case .ready = conn.state {
            let metadata = NWProtocolWebSocket.Metadata(opcode: .close)
            metadata.closeCode = code
            let context = NWConnection.ContentContext(identifier: "close", metadata: [metadata])
            conn.send(content: nil, contentContext: context, isComplete: true, completion: .contentProcessed { _ in conn.cancel() })
            queue.asyncAfter(deadline: .now() + 0.5) { conn.cancel() }
            connection = nil
        }
        teardown()
    }

    private func teardown() {
        generation += 1
        pingTimer?.cancel()
        pingTimer = nil
        connection?.cancel()
        connection = nil
        welcomed = false
        pendingSends = 0
    }

    // MARK: Sending

    private func sendHello() {
        guard let target else { return }
        let credential: Credential
        switch target {
        case .token(let record): credential = .deviceToken(record.deviceToken)
        case .code(let info): credential = .pairingCode(info.code)
        }
        let hello = Hello(appVersion: app.appVersion, deviceName: app.deviceName, credential: credential,
                          cameraWidth: cameraWidth, cameraHeight: cameraHeight, dictionary: dictionary)
        if !transmit(.hello(hello), isMarkers: false) { retry("could not send hello") }
    }

    private func startPing() {
        let timer = DispatchSource.makeTimerSource(queue: queue)
        timer.schedule(deadline: .now(), repeating: configuration.pingInterval)
        let gen = generation
        timer.setEventHandler { [weak self] in
            guard let self, gen == self.generation, self.welcomed else { return }
            let now = HostClock.seconds()
            if now - self.lastReceive > self.configuration.silenceTimeout {
                self.retry("no answer from the Window")
                return
            }
            if self.protocolErrors > 0, now - self.connectedAt > self.configuration.protocolErrorsForgetAfter {
                self.protocolErrors = 0
            }
            _ = self.transmit(.ping(seq: self.pingSeq, phoneTimeNs: HostClock.nowNs(), lastPong: self.lastPong), isMarkers: false)
            self.pingSeq += 1
            self.stats.markersPerSecond = self.markersThisSecond
            self.markersThisSecond = 0
            self.emit(.stats(self.stats))
        }
        pingTimer = timer
        timer.resume()
    }

    private func sendFrame(_ frame: MarkerFrame) {
        guard welcomed, lossPending != generation else { return }
        let seq = frameSeq
        frameSeq += 1
        var selected = frame
        selected.markers = selectMarkers(frame.markers, knownIDs: knownIDs, limit: PhoneProtocol.maxMarkersPerFrame)
        if transmit(.markers(seq: seq, frame: selected), isMarkers: true) { markersThisSecond += 1 }
    }

    /// Sends one message within the limits. `markers` are dropped when the link is backed up or too fast.
    @discardableResult
    private func transmit(_ message: OutgoingMessage, isMarkers: Bool) -> Bool {
        guard let conn = connection else { return false }
        let now = HostClock.seconds()
        if isMarkers {
            guard pendingSends < configuration.maxPendingSends else {
                stats.droppedForBacklog += 1
                return false
            }
            guard markerLimiter.wouldAllow(now: now), sendLimiter.wouldAllow(now: now) else {
                stats.droppedForRate += 1
                return false
            }
        } else if !sendLimiter.wouldAllow(now: now) {
            return false
        }
        let data: Data
        do {
            data = try message.encoded()
        } catch {
            stats.droppedInvalid += 1
            return false
        }
        if isMarkers { markerLimiter.record(now: now) }
        sendLimiter.record(now: now)
        pendingSends += 1
        let gen = generation
        let metadata = NWProtocolWebSocket.Metadata(opcode: .text)
        let context = NWConnection.ContentContext(identifier: "text", metadata: [metadata])
        conn.send(content: data, contentContext: context, isComplete: true, completion: .contentProcessed { [weak self] error in
            guard let self, gen == self.generation else { return }
            self.pendingSends -= 1
            if let error { self.lost("send: \(error.localizedDescription)", gen: gen) }
        })
        return true
    }

    // MARK: Helpers

    private func setState(_ newState: LinkState) {
        guard newState != state else { return }
        state = newState
        emit(.state(newState))
    }

    private func emit(_ event: LinkEvent) {
        let handler = self.handler
        eventQueue.async { handler(event) }
    }

    /// Messages read after the connection is reported lost, looking for the close frame behind them.
    static let maxDrained = 32

    static func leafMatches(trust: sec_trust_t, pin: [UInt8]) -> Bool {
        let secTrust = sec_trust_copy_ref(trust).takeRetainedValue()
        guard let chain = SecTrustCopyCertificateChain(secTrust) as? [SecCertificate], let leaf = chain.first else { return false }
        let digest = Array(SHA256.hash(data: SecCertificateCopyData(leaf) as Data))
        guard digest.count == pin.count else { return false }
        var difference: UInt8 = 0
        for i in 0..<digest.count { difference |= digest[i] ^ pin[i] }
        return difference == 0
    }

    /// SHA-256 of a certificate's DER, lowercase hex: the `cert_sha256` of the QR code.
    public static func fingerprint(of certificate: SecCertificate) -> String {
        Hex.string(SHA256.hash(data: SecCertificateCopyData(certificate) as Data))
    }
}
