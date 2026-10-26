// Message shapes and limits (SPEC 13.6, T64): what the phone writes, what it accepts, the pairing QR code.
import Foundation
import XCTest
@testable import MadoversePhoneKit

func square(id: Int, x: Double, y: Double, size: Double) -> DetectedMarker {
    DetectedMarker(id: id, corners: [.init(x: x, y: y), .init(x: x + size, y: y), .init(x: x + size, y: y + size), .init(x: x, y: y + size)])
}

func sampleFrame(markers count: Int, time: Int64 = 123_456_789_012_345) -> MarkerFrame {
    let markers = (0..<count).map { i in
        square(id: i, x: 1919.987654 - Double(i) * 70.123456, y: 1439.996 - Double(i) * 50.5, size: 25 + Double(i) * 0.333)
    }
    return MarkerFrame(captureTimeNs: time, image: ImageGeometry(width: 1920, height: 1440, orientationDegrees: 90),
                       intrinsics: CameraIntrinsics(fx: 1450.1234, fy: 1450.5678, cx: 959.5, cy: 719.5), markers: markers)
}

private func object(_ data: Data) throws -> [String: Any] {
    try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
}

final class ProtocolTests: XCTestCase {
    let token = String(repeating: "ab", count: 32)
    let code = String(repeating: "0f", count: 16)

    func testHelloHasExactlyTheProtocolKeys() throws {
        for credential in [Credential.deviceToken(token), .pairingCode(code)] {
            let hello = Hello(appVersion: "0.1.0", deviceName: "Sh\"iko's\niPhone\u{1}", credential: credential,
                              cameraWidth: 1920, cameraHeight: 1440, dictionary: "aruco_4x4_50")
            let data = try OutgoingMessage.hello(hello).encoded()
            let o = try object(data)
            XCTAssertEqual(MockWindow.check(o, bytes: data.count), [])
            XCTAssertEqual(o["device_name"] as? String, "Sh\"iko's\niPhone\u{1}")
        }
        let bad = Hello(appVersion: "0.1.0", deviceName: "x", credential: .deviceToken("ABC"), cameraWidth: 1920,
                        cameraHeight: 1440, dictionary: "aruco_4x4_50")
        XCTAssertThrowsError(try OutgoingMessage.hello(bad).encoded())
    }

    func testMarkersShapeSizeAndPrecision() throws {
        let data = try OutgoingMessage.markers(seq: 41, frame: sampleFrame(markers: 24)).encoded()
        let o = try object(data)
        XCTAssertEqual(MockWindow.check(o, bytes: data.count), [])
        XCTAssertLessThanOrEqual(data.count, PhoneProtocol.maxMessageBytes)
        XCTAssertLessThan(data.count, 2600, "24 markers should stay near 2.4 KB")
        let text = String(decoding: data, as: UTF8.self)
        XCTAssertTrue(text.hasPrefix("{\"v\":1,\"type\":\"markers\",\"seq\":41,\"t_capture_ns\":123456789012345,"))
        XCTAssertTrue(text.contains("\"image\":{\"width\":1920,\"height\":1440,\"orientation_deg\":90}"))
        XCTAssertTrue(text.contains("\"intrinsics\":{\"fx\":1450.12,\"fy\":1450.57,\"cx\":959.50,\"cy\":719.50}"))
        XCTAssertTrue(text.contains("{\"id\":0,\"corners\":[[1919.99,1440.00],[1944.99,1440.00],[1944.99,1465.00],[1919.99,1465.00]]}"))

        let empty = try OutgoingMessage.markers(seq: 0, frame: sampleFrame(markers: 0)).encoded()
        XCTAssertTrue(String(decoding: empty, as: UTF8.self).hasSuffix("\"markers\":[]}"))
        XCTAssertEqual(MockWindow.check(try object(empty), bytes: empty.count), [])

        XCTAssertThrowsError(try OutgoingMessage.markers(seq: 0, frame: sampleFrame(markers: 25)).encoded())
    }

    func testInvalidFramesAreNotEncoded() {
        var f = sampleFrame(markers: 2)
        f.intrinsics.fx = .nan
        XCTAssertThrowsError(try OutgoingMessage.markers(seq: 0, frame: f).encoded())
        f = sampleFrame(markers: 2)
        f.image.orientationDegrees = 45
        XCTAssertThrowsError(try OutgoingMessage.markers(seq: 0, frame: f).encoded())
        f = sampleFrame(markers: 2)
        f.markers[1].corners[2].x = .infinity
        XCTAssertThrowsError(try OutgoingMessage.markers(seq: 0, frame: f).encoded())
        f = sampleFrame(markers: 2)
        f.markers[0].corners.removeLast()
        XCTAssertThrowsError(try OutgoingMessage.markers(seq: 0, frame: f).encoded())
    }

    func testPing() throws {
        let first = try OutgoingMessage.ping(seq: 0, phoneTimeNs: 99, lastPong: nil).encoded()
        XCTAssertEqual(String(decoding: first, as: UTF8.self), "{\"v\":1,\"type\":\"ping\",\"seq\":0,\"t_phone_ns\":99}")
        let data = try OutgoingMessage.ping(seq: 3, phoneTimeNs: 99, lastPong: LastPong(seq: 2, phoneReceiveNs: 98)).encoded()
        XCTAssertEqual(String(decoding: data, as: UTF8.self),
                       "{\"v\":1,\"type\":\"ping\",\"seq\":3,\"t_phone_ns\":99,\"last_pong\":{\"seq\":2,\"t_phone_rx_ns\":98}}")
        XCTAssertEqual(MockWindow.check(try object(data), bytes: data.count), [])
        XCTAssertEqual(MockWindow.check(try object(first), bytes: first.count), [])
    }

    func testShoot() throws {
        let data = try OutgoingMessage.shoot(seq: 4, phoneTimeNs: 123456789).encoded()
        XCTAssertEqual(String(decoding: data, as: UTF8.self), "{\"v\":1,\"type\":\"shoot\",\"seq\":4,\"t_phone_ns\":123456789}")
        XCTAssertEqual(MockWindow.check(try object(data), bytes: data.count), [])
    }

    func testSelectionKeepsKnownIDsThenLargest() {
        var markers = (0..<30).map { square(id: $0, x: Double($0) * 10, y: 0, size: 10 + Double($0)) }
        markers.append(DetectedMarker(id: 99, corners: []))
        let known = Set([0, 1, 2])
        let picked = selectMarkers(markers, knownIDs: known, limit: 24)
        XCTAssertEqual(picked.count, 24)
        XCTAssertTrue(known.isSubset(of: Set(picked.map(\.id))))
        XCTAssertFalse(picked.contains { $0.id == 99 })
        // The 21 largest of the unknown ids (9...29) fill the rest, in their original order.
        XCTAssertEqual(picked.map(\.id), [0, 1, 2] + Array(9...29))
        XCTAssertEqual(selectMarkers(Array(markers.prefix(5)), knownIDs: [], limit: 24).count, 5)
    }

    func testDecodesEveryWindowMessage() throws {
        let cases: [(String, IncomingMessage)] = [
            ("{\"v\":1,\"type\":\"welcome\",\"dictionary\":\"aruco_4x4_50\",\"marker_ids\":[0,1,28],\"mode\":\"stereo\",\"state\":\"running\",\"device_token\":\"\(token)\",\"extra\":{\"a\":1}}",
             .welcome(Welcome(dictionary: "aruco_4x4_50", markerIDs: [0, 1, 28], mode: "stereo", state: "running", deviceToken: token))),
            ("{\"v\":1,\"type\":\"pose_status\",\"ok\":true,\"reason\":\"\",\"markers_used\":7,\"rms_px\":0.41,\"state\":\"tracking\"}",
             .poseStatus(PoseStatus(ok: true, reason: "", markersUsed: 7, rmsPx: 0.41, state: "tracking"))),
            ("{\"v\":1,\"type\":\"pose_status\",\"ok\":false,\"reason\":\"no_markers\",\"markers_used\":0,\"state\":\"phone_stale\"}",
             .poseStatus(PoseStatus(ok: false, reason: "no_markers", markersUsed: 0, rmsPx: nil, state: "phone_stale"))),
            ("{\"v\":1,\"type\":\"game\",\"figures_total\":3,\"figures_cleared\":1,\"figure_id\":\"drop\",\"hold\":0.4,\"hint\":0}",
             .game(GameState(figuresTotal: 3, figuresCleared: 1, figureID: "drop", hold: 0.4, hint: 0))),
            ("{\"v\":1,\"type\":\"game\",\"figures_total\":4,\"figures_cleared\":0,\"figure_id\":\"star\",\"hold\":0,\"hint\":1,\"clear\":\"shoot\",\"ready\":true}",
             .game(GameState(figuresTotal: 4, figuresCleared: 0, figureID: "star", hold: 0, hint: 1, clear: "shoot", ready: true))),
            ("{\"v\":1,\"type\":\"game\",\"figures_total\":4,\"figures_cleared\":0,\"clear\":\"juggle\"}",
             .game(GameState(figuresTotal: 4, figuresCleared: 0, figureID: nil, hold: 0, hint: 0, clear: "hold", ready: false))),
            ("{\"v\":1,\"type\":\"game\",\"figures_total\":4,\"figures_cleared\":4,\"clear\":\"shoot\",\"ready\":false,\"stage\":{\"number\":2,\"count\":5}}",
             .game(GameState(figuresTotal: 4, figuresCleared: 4, figureID: nil, hold: 0, hint: 0, clear: "shoot", ready: false, stageNumber: 2, stageCount: 5))),
            ("{\"v\":1,\"type\":\"shot\",\"seq\":2,\"hit\":true,\"figure_id\":\"drop\"}", .shot(Shot(seq: 2, hit: true, figureID: "drop"))),
            ("{\"v\":1,\"type\":\"shot\",\"seq\":3,\"hit\":false}", .shot(Shot(seq: 3, hit: false, figureID: nil))),
            ("{\"v\":1,\"type\":\"cleared\",\"figure_id\":\"drop\",\"label\":\"雫\",\"figures_cleared\":2,\"figures_total\":3}",
             .cleared(Cleared(figureID: "drop", label: "雫", figuresCleared: 2, figuresTotal: 3))),
            ("{\"v\":1,\"type\":\"notice\",\"code\":\"phone_lost\",\"text\":\"箱のまわりの印をスマートフォンで映してください\"}",
             .notice(Notice(code: "phone_lost", text: "箱のまわりの印をスマートフォンで映してください"))),
            ("{\"v\":1,\"type\":\"pong\",\"seq\":7,\"t_phone_ns\":123456789012345678,\"t_window_ns\":987654321,\"t_window_rx_ns\":987654000,\"t_window_tx_ns\":987654321}",
             .pong(Pong(seq: 7, phoneTimeNs: 123_456_789_012_345_678, windowTimeNs: 987_654_321))),
        ]
        for (text, expected) in cases {
            XCTAssertEqual(try IncomingMessage.decode(Data(text.utf8)), expected, text)
        }
    }

    func testRejectsMalformedWindowMessages() {
        let bad = [
            "[]", "not json", "{\"type\":\"notice\",\"code\":\"x\"}", "{\"v\":2,\"type\":\"notice\",\"code\":\"x\"}",
            "{\"v\":1,\"type\":\"show_markers\"}", "{\"v\":1,\"type\":\"registered\"}", "{\"v\":1}",
            "{\"v\":true,\"type\":\"notice\",\"code\":\"x\"}",
            "{\"v\":1,\"type\":\"pose_status\",\"ok\":1,\"reason\":\"\",\"markers_used\":7,\"state\":\"tracking\"}",
            "{\"v\":1,\"type\":\"pose_status\",\"ok\":true,\"reason\":\"\",\"markers_used\":-1,\"state\":\"tracking\"}",
            "{\"v\":1,\"type\":\"pose_status\",\"ok\":true,\"markers_used\":1,\"state\":\"tracking\"}",
            "{\"v\":1,\"type\":\"game\",\"figures_total\":3,\"figures_cleared\":1,\"hold\":1.5}",
            "{\"v\":1,\"type\":\"game\",\"figures_total\":\"3\",\"figures_cleared\":1}",
            "{\"v\":1,\"type\":\"welcome\",\"dictionary\":\"qr\",\"marker_ids\":[],\"mode\":\"stereo\",\"state\":\"running\"}",
            "{\"v\":1,\"type\":\"welcome\",\"dictionary\":\"aruco_4x4_50\",\"marker_ids\":[1.5],\"mode\":\"stereo\",\"state\":\"running\"}",
            "{\"v\":1,\"type\":\"welcome\",\"dictionary\":\"aruco_4x4_50\",\"marker_ids\":[],\"mode\":\"stereo\",\"state\":\"running\",\"device_token\":\"short\"}",
            "{\"v\":1,\"type\":\"cleared\"}",
            "{\"v\":1,\"type\":\"game\",\"figures_total\":3,\"figures_cleared\":1,\"clear\":\"shoot\",\"ready\":1}",
            "{\"v\":1,\"type\":\"game\",\"figures_total\":3,\"figures_cleared\":1,\"stage\":{\"number\":6,\"count\":5}}",
            "{\"v\":1,\"type\":\"game\",\"figures_total\":3,\"figures_cleared\":1,\"stage\":3}",
            "{\"v\":1,\"type\":\"shot\",\"seq\":1}",
            "{\"v\":1,\"type\":\"shot\",\"seq\":-1,\"hit\":false}",
            "{\"v\":1,\"type\":\"pong\",\"seq\":1,\"t_phone_ns\":1.5,\"t_window_ns\":2}",
            "{\"v\":1,\"type\":\"notice\",\"code\":\"x\",\"text\":\"" + String(repeating: "a", count: 600) + "\"}",
            "{\"v\":1,\"type\":\"notice\",\"code\":\"x\",\"pad\":\"" + String(repeating: "a", count: 4100) + "\"}",
        ]
        for text in bad {
            XCTAssertThrowsError(try IncomingMessage.decode(Data(text.utf8)), text)
        }
    }

    func testPairingCode() throws {
        let fp = String(repeating: "1f", count: 32)
        let text = "{\"madoverse\":\"phone-pairing\",\"v\":1,\"host\":\"192.168.1.20\",\"port\":8767,\"cert_sha256\":\"\(fp)\",\"code\":\"\(code)\",\"expires_unix\":1793001234,\"name\":\"Mac\",\"future\":1}"
        let info = try PairingInfo.parse(text)
        XCTAssertEqual(info, PairingInfo(host: "192.168.1.20", port: 8767, certSHA256: fp, code: code, expiresUnix: 1793001234, name: "Mac"))
        XCTAssertEqual(try PairingInfo.parse("{\"madoverse\":\"phone-pairing\",\"v\":1,\"host\":\"fe80::1%en0\",\"port\":1,\"cert_sha256\":\"\(fp)\",\"code\":\"\(code)\"}").host, "fe80::1%en0")
        let bad = [
            "https://example.com",
            "{\"madoverse\":\"other\",\"v\":1,\"host\":\"h\",\"port\":8767,\"cert_sha256\":\"\(fp)\",\"code\":\"\(code)\"}",
            "{\"madoverse\":\"phone-pairing\",\"v\":2,\"host\":\"h\",\"port\":8767,\"cert_sha256\":\"\(fp)\",\"code\":\"\(code)\"}",
            "{\"madoverse\":\"phone-pairing\",\"v\":1,\"host\":\"h/evil\",\"port\":8767,\"cert_sha256\":\"\(fp)\",\"code\":\"\(code)\"}",
            "{\"madoverse\":\"phone-pairing\",\"v\":1,\"host\":\"h\",\"port\":70000,\"cert_sha256\":\"\(fp)\",\"code\":\"\(code)\"}",
            "{\"madoverse\":\"phone-pairing\",\"v\":1,\"host\":\"h\",\"port\":8767,\"cert_sha256\":\"\(fp.uppercased())\",\"code\":\"\(code)\"}",
            "{\"madoverse\":\"phone-pairing\",\"v\":1,\"host\":\"h\",\"port\":8767,\"cert_sha256\":\"\(fp)\",\"code\":\"abc\"}",
            "{\"madoverse\":\"phone-pairing\",\"v\":1,\"host\":\"\",\"port\":8767,\"cert_sha256\":\"\(fp)\",\"code\":\"\(code)\"}",
        ]
        for text in bad { XCTAssertThrowsError(try PairingInfo.parse(text), text) }
    }

    func testLimiterAndBackoff() {
        var limiter = SlidingWindowLimiter(limit: 60)
        for i in 0..<60 { XCTAssertTrue(limiter.allow(now: 10 + Double(i) * 0.001)) }
        XCTAssertFalse(limiter.allow(now: 10.5))
        XCTAssertTrue(limiter.allow(now: 11.0005))
        var backoff = Backoff()
        XCTAssertEqual((0..<6).map { _ in backoff.next(random: 0.5) }, [0.5, 1, 2, 4, 5, 5])
        backoff.reset()
        XCTAssertEqual(backoff.next(random: 0.5), 0.5)
        XCTAssertEqual(backoff.next(random: 1), 1.2, accuracy: 1e-9)
    }

    func testFieldOfViewIntrinsics() {
        let k = CameraIntrinsics.fromFieldOfView(degrees: 67, width: 1920, height: 1440)
        XCTAssertEqual(k.fx, 1450, accuracy: 5)
        XCTAssertEqual(k.cx, 959.5)
        XCTAssertEqual(k.cy, 719.5)
    }
}
