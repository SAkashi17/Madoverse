// The phone's link against the mock Window on 127.0.0.1 (SPEC T64, automated items): pairing, one-time codes,
// reconnection with the device token, revoked tokens, certificate pinning, a busy Window, the shape, rate and size
// of what the phone sends, and how it treats a Window that breaks the protocol.
import Foundation
import XCTest
@testable import MadoversePhoneKit

final class Recorder: @unchecked Sendable {
    private let lock = NSLock()
    private var events: [LinkEvent] = []

    func append(_ event: LinkEvent) { lock.withLock { events.append(event) } }

    var all: [LinkEvent] { lock.withLock { events } }
    var states: [LinkState] { all.compactMap { if case .state(let s) = $0 { return s } else { return nil } } }
    var lastState: LinkState? { states.last }
    var connectedCount: Int { states.filter { $0 == .connected }.count }
    var messages: [IncomingMessage] { all.compactMap { if case .message(let m) = $0 { return m } else { return nil } } }
    var paired: [PairingRecord] { all.compactMap { if case .paired(let r) = $0 { return r } else { return nil } } }
    var forgotten: Int { all.filter { if case .forgotten = $0 { return true } else { return false } }.count }
    var stats: [LinkStats] { all.compactMap { if case .stats(let s) = $0 { return s } else { return nil } } }
    var waitingReasons: [String] { states.compactMap { if case .waiting(_, let r) = $0 { return r } else { return nil } } }
}

func waitUntil(_ timeout: Double = 5, _ condition: () -> Bool) async -> Bool {
    let deadline = Date().addingTimeInterval(timeout)
    while Date() < deadline {
        if condition() { return true }
        try? await Task.sleep(nanoseconds: 10_000_000)
    }
    return condition()
}

/// Every link a test makes is stopped when the test ends, so none keeps retrying into a later test's mock Window.
final class LinkBag: @unchecked Sendable {
    private let lock = NSLock()
    private var links: [PhoneLink] = []

    func add(_ link: PhoneLink) { lock.withLock { links.append(link) } }

    func stopAll() {
        let all = lock.withLock { () -> [PhoneLink] in
            defer { links.removeAll() }
            return links
        }
        for link in all { link.stop() }
        Thread.sleep(forTimeInterval: 0.1)
    }
}

private let sharedIdentity: Result<TestIdentity, Error> = Result { try TestIdentity.make() }

final class LinkTests: XCTestCase {
    private let links = LinkBag()

    override func tearDown() {
        links.stopAll()
        super.tearDown()
    }

    private func startWindow() async throws -> MockWindow {
        let window = MockWindow(identity: try sharedIdentity.get())
        try await window.start()
        return window
    }

    private func makeLink(_ store: PairingStore, _ recorder: Recorder) -> PhoneLink {
        var configuration = PhoneLink.Configuration()
        configuration.backoff = Backoff(initial: 0.05, maximum: 0.2)
        configuration.helloTimeout = 2
        let link = PhoneLink(store: store, app: AppInfo(appVersion: "0.1.0-test", deviceName: "test phone"),
                             configuration: configuration, eventQueue: DispatchQueue(label: "link-events"),
                             onEvent: { recorder.append($0) })
        links.add(link)
        return link
    }

    private func newCode() -> String { Hex.string((0..<16).map { _ in UInt8.random(in: 0...255) }) }

    private func pairing(_ window: MockWindow, code: String, fingerprint: String? = nil) -> PairingInfo {
        PairingInfo(host: "127.0.0.1", port: window.port, certSHA256: fingerprint ?? window.fingerprint, code: code, name: "mock")
    }

    /// Pairs a new phone and waits for the connection.
    private func pairedLink(_ window: MockWindow, store: MemoryPairingStore = MemoryPairingStore(),
                            recorder: Recorder = Recorder()) async throws -> (PhoneLink, MemoryPairingStore, Recorder) {
        let code = newCode()
        window.addPairingCode(code)
        let link = makeLink(store, recorder)
        link.pair(pairing(window, code: code))
        let ok = await waitUntil { recorder.lastState == .connected }
        XCTAssertTrue(ok, "not connected: \(recorder.states)")
        return (link, store, recorder)
    }

    private func hellos(_ window: MockWindow) -> [[String: Any]] {
        window.allReceived.filter { $0.type == "hello" }.map(\.object)
    }

    func testPairsThenReconnectsWithTheToken() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        let (link, store, recorder) = try await pairedLink(window)
        let record = try XCTUnwrap(store.load())
        XCTAssertTrue(window.knownTokens.contains(record.deviceToken))
        XCTAssertEqual(recorder.paired, [record])
        XCTAssertEqual(record.host, "127.0.0.1")
        XCTAssertEqual(record.certSHA256, window.fingerprint)
        XCTAssertNotNil(hellos(window).first?["pairing_code"])
        XCTAssertNil(hellos(window).first?["device_token"])

        // A dropped connection (no close frame): the phone comes back by itself with its token.
        window.dropActive()
        var ok = await waitUntil { recorder.connectedCount >= 2 }
        XCTAssertTrue(ok, "no reconnection: \(recorder.states)")
        XCTAssertEqual(hellos(window).count, 2)
        XCTAssertEqual(hellos(window).last?["device_token"] as? String, record.deviceToken)
        XCTAssertNil(hellos(window).last?["pairing_code"])

        // The Window closing for the end of the stereo mode: also retried.
        window.closeActive(code: CloseCode.modeClosed.rawValue)
        ok = await waitUntil { recorder.connectedCount >= 3 }
        XCTAssertTrue(ok, "no reconnection after mode_closed: \(recorder.states)")
        XCTAssertTrue(recorder.waitingReasons.contains("stereo mode closed"))

        // Another start of the app: the stored token is enough.
        link.stop()
        let ok2 = await waitUntil { recorder.lastState == .stopped(.byUser) }
        XCTAssertTrue(ok2)
        let recorder2 = Recorder()
        let link2 = makeLink(store, recorder2)
        link2.start()
        ok = await waitUntil { recorder2.lastState == .connected }
        XCTAssertTrue(ok, "\(recorder2.states)")
        XCTAssertEqual(hellos(window).last?["device_token"] as? String, record.deviceToken)
        XCTAssertTrue(window.phoneCloseCodes.contains(1000), "a stop sends a normal close")
        link2.stop()
        XCTAssertEqual(window.allViolations, [])
    }

    func testPairingCodeIsOneTimeAndExpires() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        let code = newCode()
        window.addPairingCode(code)
        let first = Recorder()
        let linkA = makeLink(MemoryPairingStore(), first)
        linkA.pair(pairing(window, code: code))
        var ok = await waitUntil { first.lastState == .connected }
        XCTAssertTrue(ok)
        linkA.stop()

        let second = Recorder(), storeB = MemoryPairingStore()
        let linkB = makeLink(storeB, second)
        linkB.pair(pairing(window, code: code))
        ok = await waitUntil { second.lastState == .stopped(.pairingRejected) }
        XCTAssertTrue(ok, "\(second.states)")
        XCTAssertNil(storeB.load())

        let expired = newCode()
        window.addPairingCode(expired)
        window.expireCode(expired)
        let third = Recorder()
        let linkC = makeLink(MemoryPairingStore(), third)
        linkC.pair(pairing(window, code: expired))
        ok = await waitUntil { third.lastState == .stopped(.pairingRejected) }
        XCTAssertTrue(ok, "\(third.states)")
        XCTAssertEqual(window.allViolations, [])
        _ = linkB
        _ = linkC
    }

    func testRevokedTokenDeletesThePairing() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        let (_, store, recorder) = try await pairedLink(window)
        let token = try XCTUnwrap(store.load()?.deviceToken)
        window.revoke(token)
        window.dropActive()
        let ok = await waitUntil { recorder.lastState == .stopped(.deviceUnknown) }
        XCTAssertTrue(ok, "\(recorder.states)")
        XCTAssertNil(store.load())
        XCTAssertEqual(recorder.forgotten, 1)
    }

    func testWrongCertificateIsRefusedBeforeAnythingIsSent() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        let code = newCode()
        window.addPairingCode(code)
        let recorder = Recorder(), store = MemoryPairingStore()
        let link = makeLink(store, recorder)
        link.pair(pairing(window, code: code, fingerprint: String(repeating: "0", count: 64)))
        let ok = await waitUntil { recorder.lastState == .stopped(.certificateMismatch) }
        XCTAssertTrue(ok, "\(recorder.states)")
        XCTAssertEqual(window.allReceived.count, 0, "nothing (not even the pairing code) reaches an unpinned server")
        XCTAssertNil(store.load())
    }

    func testBusyWindowIsRetried() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        window.setBusy(true)
        let code = newCode()
        window.addPairingCode(code)
        let recorder = Recorder()
        let link = makeLink(MemoryPairingStore(), recorder)
        link.pair(pairing(window, code: code))
        var ok = await waitUntil { recorder.waitingReasons.contains("another phone is connected") }
        XCTAssertTrue(ok, "\(recorder.states)")
        window.setBusy(false)
        ok = await waitUntil { recorder.lastState == .connected }
        XCTAssertTrue(ok, "\(recorder.states)")
        link.stop()
    }

    func testMarkersShapeRateAndLimits() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        let (link, _, recorder) = try await pairedLink(window)

        // A frame with 40 markers is cut to 24; the layout's ids (0...3) are kept although they are the smallest.
        var crowded = sampleFrame(markers: 40)
        for i in 0..<crowded.markers.count { crowded.markers[i].id = i < 4 ? i : 10 + i }
        link.send(crowded)
        var ok = await waitUntil { window.allReceived.contains { $0.type == "markers" } }
        XCTAssertTrue(ok)
        let firstMarkers = try XCTUnwrap(window.allReceived.first { $0.type == "markers" })
        let ids = (firstMarkers.object["markers"] as? [[String: Any]] ?? []).compactMap { $0["id"] as? Int }
        XCTAssertEqual(ids.count, 24)
        XCTAssertTrue(Set([0, 1, 2, 3]).isSubset(of: Set(ids)))
        XCTAssertLessThanOrEqual(firstMarkers.bytes, PhoneProtocol.maxMessageBytes)

        // 200 frames a second for 2 seconds: at most 60 markers messages in any second, about 60 a second sent.
        try await Task.sleep(nanoseconds: 1_100_000_000)
        let start = HostClock.seconds()
        var offered = 0
        while HostClock.seconds() - start < 2.0 {
            link.send(sampleFrame(markers: offered % 4, time: HostClock.nowNs()))
            offered += 1
            try await Task.sleep(nanoseconds: 5_000_000)
        }
        try await Task.sleep(nanoseconds: 300_000_000)
        let received = window.allReceived
        let markers = received.filter { $0.type == "markers" && $0.time >= start }
        func maxInOneSecond(_ list: [MockWindow.Received]) -> Int {
            var best = 0, j = 0
            for i in 0..<list.count {
                while list[i].time - list[j].time >= 1.0 { j += 1 }
                best = max(best, i - j + 1)
            }
            return best
        }
        XCTAssertGreaterThan(offered, 250)
        XCTAssertLessThanOrEqual(maxInOneSecond(markers), 61, "at most 60 a second (one of slack for the loopback's jitter)")
        XCTAssertGreaterThanOrEqual(markers.count, 100, "about 60 a second over 2 s")
        XCTAssertLessThanOrEqual(maxInOneSecond(received), 111)
        let seqs = received.filter { $0.type == "markers" }.compactMap { $0.object["seq"] as? Int }
        XCTAssertEqual(seqs, seqs.sorted())
        XCTAssertEqual(Set(seqs).count, seqs.count)
        XCTAssertGreaterThan(seqs.last ?? 0, markers.count, "dropped frames still advance seq")
        XCTAssertEqual(window.allViolations, [])

        // Pings every second, each after the first answering the last pong (t4 for the Window's clock offset).
        let pings = received.filter { $0.type == "ping" }
        XCTAssertGreaterThanOrEqual(pings.count, 3)
        XCTAssertNil(pings.first?.object["last_pong"])
        let lastPong = try XCTUnwrap(pings.last?.object["last_pong"] as? [String: Any])
        XCTAssertEqual(lastPong["seq"] as? Int, (pings.last?.object["seq"] as? Int ?? 0) - 1)
        ok = await waitUntil { recorder.stats.contains { $0.roundTripMs != nil } }
        XCTAssertTrue(ok)
        XCTAssertTrue(recorder.stats.contains { $0.markersPerSecond >= 50 && $0.markersPerSecond <= 61 }, "\(recorder.stats.map(\.markersPerSecond))")
        XCTAssertTrue(recorder.stats.contains { $0.droppedForRate > 0 })
        link.stop()
    }

    func testWindowMessagesReachTheApp() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        let (link, _, recorder) = try await pairedLink(window)
        window.send("{\"v\":1,\"type\":\"pose_status\",\"ok\":false,\"reason\":\"no_markers\",\"markers_used\":0,\"state\":\"phone_stale\"}")
        window.send("{\"v\":1,\"type\":\"game\",\"figures_total\":3,\"figures_cleared\":0,\"figure_id\":\"drop\",\"hold\":0.5,\"hint\":0.2}")
        window.send("{\"v\":1,\"type\":\"cleared\",\"figure_id\":\"drop\",\"label\":\"雫\",\"figures_cleared\":1,\"figures_total\":3}")
        window.send("{\"v\":1,\"type\":\"notice\",\"code\":\"phone_lost\",\"text\":\"箱のまわりの印をスマートフォンで映してください\"}")
        let ok = await waitUntil { recorder.messages.filter { $0.type != "pong" }.count >= 5 }
        XCTAssertTrue(ok)
        XCTAssertEqual(recorder.messages.map(\.type).filter { $0 != "pong" }, ["welcome", "pose_status", "game", "cleared", "notice"])
        if case .welcome(let welcome) = recorder.messages.first {
            XCTAssertEqual(welcome.markerIDs, [0, 1, 2, 3])
            XCTAssertNotNil(welcome.deviceToken)
        } else { XCTFail("no welcome") }
        link.stop()
    }

    func testShotsAreSentWithinTheirLimitAndAnswered() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        let (link, _, recorder) = try await pairedLink(window)
        for _ in 0..<10 { link.shoot() } // at once: only maxShotsPerSecond leave
        let ok = await waitUntil { recorder.messages.filter { $0.type == "shot" }.count >= PhoneProtocol.maxShotsPerSecond }
        XCTAssertTrue(ok)
        try await Task.sleep(nanoseconds: 300_000_000)
        let shots = window.allReceived.filter { $0.type == "shoot" }
        XCTAssertEqual(shots.count, PhoneProtocol.maxShotsPerSecond)
        XCTAssertEqual(shots.map { $0.object["seq"] as? Int }, Array(0..<PhoneProtocol.maxShotsPerSecond))
        XCTAssertEqual(window.allViolations, [])
        let answers = recorder.messages.compactMap { if case .shot(let s) = $0 { return s } else { return nil } }
        XCTAssertEqual(answers.map(\.seq), (0..<UInt64(PhoneProtocol.maxShotsPerSecond)).map { $0 })
        XCTAssertTrue(answers.allSatisfy { !$0.hit })
        link.stop()
    }

    func testNoShotBeforeTheConnection() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        let link = makeLink(MemoryPairingStore(), Recorder())
        link.shoot()
        try await Task.sleep(nanoseconds: 200_000_000)
        XCTAssertTrue(window.allReceived.isEmpty)
        link.stop()
    }

    func testWindowBreakingTheProtocolIsCutAndThenGivenUp() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        let (_, _, recorder) = try await pairedLink(window)
        for round in 1...3 {
            let ok = await waitUntil { recorder.connectedCount >= round && window.hasActive }
            XCTAssertTrue(ok, "round \(round): \(recorder.states)")
            window.send("{\"v\":1,\"type\":\"show_markers\"}")
            let closed = await waitUntil { window.phoneCloseCodes.filter { $0 == CloseCode.protocolViolation.rawValue }.count >= round }
            XCTAssertTrue(closed, "round \(round): \(window.phoneCloseCodes)")
        }
        let ok = await waitUntil { recorder.lastState == .stopped(.protocolErrors) }
        XCTAssertTrue(ok, "\(recorder.states)")
    }

    func testOversizedAndFloodingWindowIsCut() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        let (link, _, recorder) = try await pairedLink(window)
        window.send("{\"v\":1,\"type\":\"notice\",\"code\":\"x\",\"pad\":\"" + String(repeating: "a", count: 5000) + "\"}")
        var ok = await waitUntil { recorder.connectedCount >= 2 }
        XCTAssertTrue(ok, "a message over 4096 bytes ends the connection, then the phone reconnects: \(recorder.states)")
        XCTAssertFalse(recorder.messages.contains { if case .notice(let n) = $0 { return n.code == "x" } else { return false } })

        for _ in 0..<130 { window.send("{\"v\":1,\"type\":\"notice\",\"code\":\"none\"}") }
        ok = await waitUntil { window.phoneCloseCodes.contains(CloseCode.protocolViolation.rawValue) }
        XCTAssertTrue(ok, "more than 120 messages a second is a protocol violation: \(window.phoneCloseCodes)")
        link.stop()
    }

    /// The close code decides even when the Window ends the connection right after its close frame, or when the
    /// connection's end is reported before the close frame (the real Window's 4004, docs/madoverse/phone-gateway.md 9.1).
    func testCloseCodesWinOverAnAbruptEnd() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        window.setAbruptClose(true)
        for round in 0..<5 {
            // 4004 right behind messages the phone has not read yet (the real Window sends a notice first).
            let (link, store, recorder) = try await pairedLink(window)
            for _ in 0..<3 { window.send("{\"v\":1,\"type\":\"notice\",\"code\":\"mode_ending\",\"text\":\"立体視モードを終わります\"}") }
            window.closeActive(code: CloseCode.modeClosed.rawValue)
            var ok = await waitUntil { recorder.waitingReasons.contains("stereo mode closed") }
            XCTAssertTrue(ok, "round \(round), 4004: \(recorder.states)")
            XCTAssertTrue(recorder.messages.contains(.notice(Notice(code: "mode_ending", text: "立体視モードを終わります"))),
                          "round \(round): the notice before the close is read too")
            ok = await waitUntil { recorder.connectedCount >= 2 }
            XCTAssertTrue(ok, "round \(round), back after 4004: \(recorder.states)")
            // 4002: forget and stop.
            window.revoke(try XCTUnwrap(store.load()?.deviceToken))
            window.dropActive() // the phone comes back with its token, which the Window now refuses
            ok = await waitUntil { recorder.lastState == .stopped(.deviceUnknown) }
            XCTAssertTrue(ok, "round \(round), 4002: \(recorder.states)")
            XCTAssertNil(store.load())
            link.stop()
        }
        // 4001: a used code is refused, and the phone says so instead of retrying.
        let code = newCode()
        window.addPairingCode(code)
        let first = Recorder()
        let linkA = makeLink(MemoryPairingStore(), first)
        linkA.pair(pairing(window, code: code))
        var ok = await waitUntil { first.lastState == .connected }
        XCTAssertTrue(ok)
        linkA.stop()
        let second = Recorder()
        let linkB = makeLink(MemoryPairingStore(), second)
        linkB.pair(pairing(window, code: code))
        ok = await waitUntil { second.lastState == .stopped(.pairingRejected) }
        XCTAssertTrue(ok, "4001: \(second.states)")
        XCTAssertEqual(window.allViolations, [])
    }

    func testForgetDeletesThePairing() async throws {
        let window = try await startWindow()
        defer { window.stop() }
        let (link, store, recorder) = try await pairedLink(window)
        link.forget()
        let ok = await waitUntil { recorder.lastState == .unpaired }
        XCTAssertTrue(ok)
        XCTAssertNil(store.load())
        link.start()
        try await Task.sleep(nanoseconds: 300_000_000)
        XCTAssertEqual(recorder.lastState, .unpaired, "nothing to connect with")
    }
}
