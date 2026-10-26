// The stereo mode's phone (M14): T61 (the phone's position path), T62 (the connection's safety) and
// the T09 / T29 runs with the phone as the eye's source (SPEC 18.2, 18.1). Everything is synthetic:
// a mock phone with a known pose on the loopback interface (no LAN, no camera, no images). These are
// software results, never a real phone's pass (SPEC 0.5).
#include "madoverse/json.hpp"
#include "madoverse/phone_eye.hpp"
#include "madoverse/phone_gateway.hpp"
#include "madoverse/phone_mock.hpp"
#include "madoverse/phone_tls.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>

using namespace madoverse;
namespace fs = std::filesystem;

namespace {

int checks = 0;
std::vector<std::string> notRun;
const std::string root = PORTAL_RESOURCE_ROOT;
constexpr double kPi = 3.14159265358979323846;
constexpr int64_t kMs = 1'000'000;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
template <class F>
void expectThrows(F f, const std::string& fragment, const std::string& message) {
    ++checks;
    try {
        f();
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(fragment) == std::string::npos) throw std::runtime_error(message + ": unexpected error '" + e.what() + "'");
        return;
    }
    throw std::runtime_error(message + ": no error");
}
std::string protocolCode(const std::string& text) {
    try {
        parsePhoneMessage(text);
    } catch (const PhoneProtocolError& e) {
        return e.code;
    }
    return "ok";
}

Screens box() { return loadScreens(root + "/config/sample/madoverse/screens-stereo.json"); }
MarkerLayout layout() { return loadMarkerLayout(root + "/config/sample/madoverse/markers-stereo.json"); }
const Vec3 kBoxCentre{0.005, 0.005, -0.155};

// lookAtCamera, then rolled about the line of sight.
RigidTransform camera(const Vec3& eye, const Vec3& target, double rollDeg = 0) {
    RigidTransform t = lookAtCamera(eye, target);
    const double a = rollDeg * kPi / 180;
    const Vec3 x{t.r[0], t.r[3], t.r[6]}, y{t.r[1], t.r[4], t.r[7]};
    const Vec3 xr = x * std::cos(a) + y * std::sin(a), yr = y * std::cos(a) - x * std::sin(a);
    t.r[0] = xr.x, t.r[3] = xr.y, t.r[6] = xr.z;
    t.r[1] = yr.x, t.r[4] = yr.y, t.r[7] = yr.z;
    return t;
}

PhoneMarkersFrame frameFrom(const MarkerLayout& l, const RigidTransform& pose, uint64_t seq, int64_t capturePhoneNs, double noisePx,
                            std::mt19937* rng) {
    PhoneMarkersFrame f;
    f.seq = seq;
    f.capturePhoneNs = capturePhoneNs;
    f.intrinsics = iphoneLikeIntrinsics();
    f.orientationDeg = 90;
    MarkerProjection o;
    o.noisePx = noisePx;
    f.markers = projectMarkers(l, f.intrinsics, pose, o, rng);
    return f;
}

PhoneEvent markersEvent(const PhoneMarkersFrame& f, int64_t arrivalNs, int64_t captureNs) {
    PhoneEvent e;
    e.kind = PhoneEvent::Kind::markers;
    e.ns = arrivalNs;
    e.frame = f;
    e.captureNs = captureNs;
    e.timeSource = "clock";
    return e;
}
PhoneEvent connectEvent(int64_t ns, const std::string& device = "0123456789abcdef") {
    PhoneEvent e;
    e.kind = PhoneEvent::Kind::connected;
    e.ns = ns;
    e.device = device;
    return e;
}

double angleDeg(const RigidTransform& a, const RigidTransform& b) { return rotationDifferenceDeg(a, b); }

// ---- messages ----------------------------------------------------------------------------------
void messages() {
    const std::string token(64, 'a'), code(32, 'b');
    const std::string camera = R"("app_version":"0.1.0","camera":{"width":1920,"height":1440},"dictionary":"aruco_4x4_50")";
    const PhoneMessage h = parsePhoneMessage(R"({"v":1,"type":"hello","device_name":"iPhone","device_token":")" + token + "\"," + camera + "}");
    expect(h.type == PhoneMessage::Type::hello && h.hello.deviceToken == token && h.hello.cameraWidth == 1920, "hello with a token");
    expect(parsePhoneMessage(R"({"v":1,"type":"hello","pairing_code":")" + code + "\"," + camera + "}").hello.pairingCode == code, "hello with a code");
    expect(protocolCode(R"({"v":1,"type":"hello",)" + camera + "}") == "bad_message", "hello needs a token or a code");
    expect(protocolCode(R"({"v":1,"type":"hello","device_token":")" + token + R"(","pairing_code":")" + code + "\"," + camera + "}") == "bad_message",
           "not both");
    expect(protocolCode(R"({"v":1,"type":"hello","device_token":"ABC",)" + camera + "}") == "bad_message", "a token is 64 hex digits");
    expect(protocolCode(R"({"v":1,"type":"hello","device_token":")" + token + "\",\"colour\":1," + camera + "}") == "bad_message", "unknown keys");
    expect(protocolCode(R"({"v":2,"type":"ping","seq":1,"t_phone_ns":5})") == "bad_version", "the version");
    expect(protocolCode(R"({"v":1,"type":"settings","volume":3})") == "unknown_type", "unknown types");
    expect(protocolCode(R"({"v":1,"type":"ping",)") == "bad_json", "malformed JSON");
    expect(protocolCode(R"([1,2])") == "bad_json", "not an object");
    expect(protocolCode(std::string(5000, ' ')) == "too_large", "over 4 KiB");
    expect(protocolCode(R"({"v":1,"type":"ping","seq":-1,"t_phone_ns":5})") == "bad_message", "a negative seq");
    expect(protocolCode(R"({"v":1,"type":"ping","seq":1.5,"t_phone_ns":5})") == "bad_message", "seq is an integer");
    // shoot (the light arrow, 2026-10-26): exactly seq and t_phone_ns; the Window's answer, shot.
    const PhoneMessage sh = parsePhoneMessage(R"({"v":1,"type":"shoot","seq":3,"t_phone_ns":123456789012345678})");
    expect(sh.type == PhoneMessage::Type::shoot && sh.shoot.seq == 3 && sh.shoot.phoneNs == 123456789012345678, "shoot: its number and time");
    expect(parsePhoneMessage(phoneShootJson(sh.shoot)).shoot.phoneNs == sh.shoot.phoneNs, "shoot round trips");
    expect(protocolCode(R"({"v":1,"type":"shoot","seq":3})") == "bad_message", "shoot without its time");
    expect(protocolCode(R"({"v":1,"type":"shoot","seq":3,"t_phone_ns":5,"figure":"drop"})") == "bad_message", "shoot names no figure");
    expect(phoneShotJson(3, "drop") == R"({"v":1,"type":"shot","seq":3,"hit":true,"figure_id":"drop"})" &&
               phoneShotJson(4, "") == R"({"v":1,"type":"shot","seq":4,"hit":false})",
           "shot: hit with the figure, or a miss");
    const PhoneMessage p = parsePhoneMessage(R"({"v":1,"type":"ping","seq":7,"t_phone_ns":123456789012345678,"last_pong":{"seq":6,"t_phone_rx_ns":5}})");
    expect(p.ping.phoneNs == 123456789012345678 && p.ping.haveLast && p.ping.lastSeq == 6, "ping: 64-bit times exactly, last_pong");
    // markers: the iPhone app's form (docs/madoverse/phone-gateway.md).
    const std::string m = R"({"v":1,"type":"markers","seq":1234,"t_capture_ns":123456789012345,"image":{"width":1920,"height":1440,"orientation_deg":90},)"
                          R"("intrinsics":{"fx":1450.12,"fy":1450.12,"cx":959.50,"cy":719.50},"markers":[{"id":3,"corners":[[812.25,402.50],[870.00,401.75],[871.10,460.20],[811.90,459.80]]}]})";
    const PhoneMessage mm = parsePhoneMessage(m);
    expect(mm.markers.seq == 1234 && mm.markers.capturePhoneNs == 123456789012345 && mm.markers.orientationDeg == 90 &&
               mm.markers.intrinsics.fx == 1450.12 && mm.markers.markers.size() == 1 && mm.markers.markers[0].corners[2].y == 460.20,
           "markers as the phone writes them");
    auto replaced = [&](const std::string& from, const std::string& to) {
        std::string t = m;
        t.replace(t.find(from), from.size(), to);
        return protocolCode(t);
    };
    expect(replaced("\"orientation_deg\":90", "\"orientation_deg\":45") == "bad_message", "orientation 0, 90, 180, 270");
    expect(replaced("\"cx\":959.50", "\"cx\":5000") == "bad_message", "cx inside the image");
    expect(replaced(",[811.90,459.80]]", "]") == "bad_message", "four corners");
    expect(replaced("\"id\":3", "\"id\":3,\"area\":1") == "bad_message", "unknown marker keys");
    expect(replaced("\"markers\":[", "\"markers\":[],\"images\":[") == "bad_message", "no images or anything else");
    // At most 24 markers; 24 of them fit into 4 KiB.
    PhoneMarkersFrame f;
    f.seq = 1;
    f.capturePhoneNs = 1;
    f.intrinsics = iphoneLikeIntrinsics();
    for (int i = 0; i < 24; ++i) {
        MarkerDetection d;
        d.id = i;
        for (int c = 0; c < 4; ++c) d.corners[size_t(c)] = {1234.567 + c, 1234.567 - c};
        f.markers.push_back(d);
    }
    const std::string full = phoneMarkersJson(f);
    expect(full.size() < kPhoneMaxMessageBytes && parsePhoneMessage(full).markers.markers.size() == 24, "24 markers in " + std::to_string(full.size()) + " bytes");
    f.markers.push_back(f.markers.back());
    expect(protocolCode(phoneMarkersJson(f)) == "bad_message", "25 markers are refused");
    // The Window's messages carry what the app reads (welcome is checked over the network below).
    PhoneEyeStatus eye;
    eye.state = "outside_eyebox";
    eye.lastOk = true;
    eye.markersUsed = 5;
    const Json ps = Json::parse(phonePoseStatusJson(phonePoseStatus(eye)));
    expect(ps.find("type")->string() == "pose_status" && ps.find("reason")->string() == "out_of_range" && ps.find("state")->string() == "tracking" &&
               !ps.find("ok")->boolean() && ps.find("markers_used")->number() == 5,
           "pose_status: out of the range");
    eye.state = "phone_stale";
    eye.reason = "no_markers";
    eye.lastOk = false;
    eye.lastReason = "no_markers";
    const Json stale = Json::parse(phonePoseStatusJson(phonePoseStatus(eye)));
    expect(stale.find("state")->string() == "phone_stale" && stale.find("reason")->string() == "no_markers" && !stale.find("rms_px"),
           "pose_status: held, no rms without a pose");
}

// ---- the clock ---------------------------------------------------------------------------------
void clockSync() {
    // The phone's clock is 3.7 s behind the Window's; the network takes 4 ms each way, one exchange 30/2 ms.
    const int64_t offset = 3'700 * kMs;
    PhoneClock c;
    expect(!c.synced() && windowCaptureTime(c, 5, 99).source == "arrival" && windowCaptureTime(c, 5, 99).ns == 99, "before the clock: the arrival");
    int64_t t = 10'000 * kMs;
    for (int i = 0; i < 12; ++i) {
        const int64_t up = i == 3 ? 30 * kMs : 4 * kMs, down = i == 3 ? 2 * kMs : 4 * kMs;
        const int64_t t1 = t, t2 = t1 + offset + up, t3 = t2 + kMs, t4 = t3 - offset + down;
        expect(c.add({t1, t2, t3, t4}), "an exchange is taken");
        t += 1000 * kMs;
    }
    expect(c.roundTrip() && c.offsetNs() == offset && c.rttNs() == 8 * kMs, "the shortest round trip gives the offset");
    expect(!c.add({100, 50, 60, 40}), "a negative round trip is ignored");
    const CaptureTime ct = windowCaptureTime(c, 2'000 * kMs, 2'000 * kMs + offset + 30 * kMs);
    expect(ct.source == "clock" && ct.ns == 2'000 * kMs + offset && !ct.clamped, "the capture time in the Window's clock");
    expect(windowCaptureTime(c, 2'000 * kMs, 2'000 * kMs + offset - 5 * kMs).clamped, "never after the arrival");
    PhoneClock oneWay;
    for (int64_t latency : {9, 4, 6, 12}) oneWay.addOneWay(1000 * kMs, 1000 * kMs + offset + latency * kMs);
    expect(oneWay.synced() && !oneWay.roundTrip() && oneWay.offsetNs() == offset + 4 * kMs, "without t4: the fastest one-way delay");
}

// ---- the eye (T61's eye path, T09 with the phone) -------------------------------------------------
PhoneEyeConfig eyeConfig() {
    PhoneEyeConfig c;
    c.displayLatencyNs = 0;
    return c;
}

void eyePath() {
    const Screens screens = box();
    const MarkerLayout l = layout();
    std::mt19937 rng(61);
    const Vec3 start{0.20, 0.25, 0.42};
    // Before a phone: the reference eye, disconnected.
    {
        PhoneEye eye(screens, l, eyeConfig());
        const RenderEye r = eye.frame(1000 * kMs);
        expect(r.source == EyeSource::phone && r.state == "phone_disconnected" && portal::length(r.renderEyeWorldM - screens.layout.referenceEye) == 0,
               "no phone: the reference eye, phone_disconnected");
    }
    // A phone moving at 0.3 m/s along x, frames every 1/60 s delivered 50 ms late, rendered at 120 Hz.
    PhoneEye eye(screens, l, eyeConfig());
    int64_t now = 1000 * kMs;
    eye.apply(connectEvent(now));
    const double speed = 0.3;
    auto truth = [&](int64_t ns) { return start + Vec3{speed * double(ns - 1000 * kMs) * 1e-9, 0, 0}; };
    std::vector<std::pair<int64_t, PhoneEvent>> pending; // arrival, event
    uint64_t seq = 0;
    double worst = 0, worstStill = 0;
    int64_t maxExtrapolation = 0;
    for (int64_t capture = now; capture < now + 1200 * kMs; capture += 16'666'667) {
        const Vec3 at = truth(capture);
        pending.push_back({capture + 50 * kMs, markersEvent(frameFrom(l, camera(at, kBoxCentre), ++seq, capture, 0.3, &rng), capture + 50 * kMs, capture)});
    }
    size_t next = 0;
    for (int64_t t = now; t < now + 1200 * kMs; t += 8'333'333) {
        std::vector<PhoneEvent> batch;
        while (next < pending.size() && pending[next].first <= t) batch.push_back(pending[next++].second);
        orderPhoneEvents(batch);
        for (const auto& e : batch) eye.apply(e);
        const RenderEye r = eye.frame(t);
        maxExtrapolation = std::max(maxExtrapolation, r.extrapolationNs);
        if (t > now + 400 * kMs) {
            expect(r.state == "tracking" && r.source == EyeSource::phone, "moving: tracking");
            worst = std::max(worst, portal::length(r.renderEyeWorldM - truth(t)));
        }
        expect(r.zMode == ZAxisMode::tracked && r.gain == (std::array<double, 3>{1, 1, 1}), "no depth-axis mode and no gain (SPEC 10.7)");
    }
    expect(worst < 0.005, "T61: the eye predicted to the render time is within 5 mm at 0.3 m/s with 50 ms delivery (" + std::to_string(worst * 1e3) + " mm)");
    expect(maxExtrapolation <= 100 * kMs && maxExtrapolation >= 45 * kMs, "T61: the prediction covers the delivery, at most 100 ms");
    std::cout << "  moving 0.3 m/s, 50 ms late: worst " << worst * 1e3 << " mm, prediction up to " << maxExtrapolation / kMs << " ms\n";
    // Delivered 300 ms late: the prediction stops at 100 ms (and the eye is then stale).
    {
        PhoneEye late(screens, l, eyeConfig());
        late.apply(connectEvent(0));
        late.apply(markersEvent(frameFrom(l, camera(start, kBoxCentre), 1, 0, 0, nullptr), 120 * kMs, 0));
        late.apply(markersEvent(frameFrom(l, camera(start + Vec3{0.005, 0, 0}, kBoxCentre), 2, 16 * kMs, 0, nullptr), 130 * kMs, 16 * kMs));
        const RenderEye r = late.frame(140 * kMs);
        expect(r.extrapolationNs == 100 * kMs, "T61: the prediction is capped at 100 ms");
    }
    // Held still: within 1 mm of the truth (noise 0.5 px).
    {
        PhoneEye still(screens, l, eyeConfig());
        still.apply(connectEvent(0));
        for (int i = 0; i < 60; ++i) {
            const int64_t c = i * 16'666'667;
            still.apply(markersEvent(frameFrom(l, camera(start, kBoxCentre), uint64_t(i + 1), c, 0.5, &rng), c + 30 * kMs, c));
            const RenderEye r = still.frame(c + 30 * kMs);
            if (i > 20) worstStill = std::max(worstStill, portal::length(r.renderEyeWorldM - start));
        }
        expect(worstStill < 0.002, "T61: a phone held still is within 2 mm (" + std::to_string(worstStill * 1e3) + " mm)");
        const PhoneView v = still.view();
        expect(v.valid && angleDeg(v.worldFromCamera, camera(start, kBoxCentre)) < 0.3 && v.orientationDeg == 90,
               "the orientation is kept for the game (smoothed)");
    }
    // T09: time order, duplicates and the hold states.
    {
        PhoneEye e(screens, l, eyeConfig());
        e.apply(connectEvent(0));
        std::vector<PhoneEvent> batch;
        for (int i = 4; i >= 1; --i) {
            const int64_t c = i * 16 * kMs;
            batch.push_back(markersEvent(frameFrom(l, camera(start, kBoxCentre), uint64_t(i), c, 0.3, &rng), 100 * kMs, c));
        }
        std::vector<PhoneEvent> unsorted = batch;
        orderPhoneEvents(batch);
        expect(std::is_sorted(batch.begin(), batch.end(), [](const PhoneEvent& a, const PhoneEvent& b) { return a.captureNs < b.captureNs; }),
               "T61: a batch is put in capture order");
        for (const auto& ev : batch) e.apply(ev);
        expect(e.status().poses == 4 && e.status().outOfOrder == 0, "T61: every reordered frame is used");
        e.apply(batch.back()); // the same capture again
        expect(e.status().outOfOrder == 1 && e.status().poses == 4, "T09: the same observation is never used twice");
        PhoneEye u(screens, l, eyeConfig());
        u.apply(connectEvent(0));
        for (const auto& ev : unsorted) u.apply(ev);
        expect(u.status().outOfOrder == 3, "T09: without the reordering, older captures are not used (time going back)");
        // Old at its arrival: not used.
        e.apply(markersEvent(frameFrom(l, camera(start, kBoxCentre), 9, 200 * kMs, 0, nullptr), 1300 * kMs, 200 * kMs));
        expect(e.status().tooOld == 1, "T09: a capture older than 1 s at its arrival is not used");
        // Tracking, then no markers in the frames (still arriving), then nothing at all.
        PhoneEye h(screens, l, eyeConfig());
        h.apply(connectEvent(0));
        int64_t t = 0;
        uint64_t s = 0;
        Vec3 held{};
        for (; t < 600 * kMs; t += 16'666'667) { // longer than the first 0.3 s move from the reference eye
            h.apply(markersEvent(frameFrom(l, camera(start, kBoxCentre), ++s, t, 0.3, &rng), t + 20 * kMs, t));
            held = h.frame(t + 20 * kMs).renderEyeWorldM;
        }
        PhoneMarkersFrame empty = frameFrom(l, camera(start, kBoxCentre), 0, 0, 0, nullptr);
        empty.markers.clear();
        int64_t staleAt = -1, lostAt = -1;
        const int64_t lastPose = t - 16'666'667;
        for (; t < 1800 * kMs; t += 16'666'667) {
            empty.seq = ++s;
            empty.capturePhoneNs = t;
            h.apply(markersEvent(empty, t + 20 * kMs, t));
            const RenderEye r = h.frame(t + 20 * kMs);
            if (r.state == "phone_stale" && staleAt < 0) staleAt = t + 20 * kMs;
            if (r.state != "tracking") expect(portal::length(r.renderEyeWorldM - held) < 0.002 && r.rejectionReason == "no_markers", "T09: held while no markers (" + r.state + " " + r.rejectionReason + " " + std::to_string(portal::length(r.renderEyeWorldM - held) * 1e3) + " mm)");
        }
        expect(staleAt - lastPose > 150 * kMs && staleAt - lastPose <= 170 * kMs, "T61: stale 150 ms after the last pose");
        for (; t < 2900 * kMs; t += 16'666'667) {
            const RenderEye r = h.frame(t);
            if (r.state == "phone_lost" && lostAt < 0) lostAt = t;
            if (t > 2000 * kMs) expect(r.rejectionReason == "no_messages", "T61: no messages is told apart from no markers");
        }
        expect(lostAt - lastPose >= 2000 * kMs && lostAt - lastPose <= 2020 * kMs, "T61: lost 2 s after the last pose");
        // Back: no jump, 0.3 s to the tracked eye.
        const Vec3 moved = start + Vec3{0.03, 0, 0};
        Vec3 previous = h.frame(t).renderEyeWorldM;
        double biggest = 0;
        int64_t joinedAt = -1;
        for (int64_t end = t + 600 * kMs; t < end; t += 8'333'333) {
            h.apply(markersEvent(frameFrom(l, camera(moved, kBoxCentre), ++s, t, 0.3, &rng), t + 5 * kMs, t));
            const RenderEye r = h.frame(t + 5 * kMs);
            biggest = std::max(biggest, portal::length(r.renderEyeWorldM - previous));
            previous = r.renderEyeWorldM;
            if (r.selection.find("returning") == std::string::npos && joinedAt < 0 && r.state == "tracking") joinedAt = t;
        }
        expect(biggest < 0.003 && portal::length(previous - moved) < 0.002, "T09: the return is smooth (" + std::to_string(biggest * 1e3) + " mm per frame)");
        expect(joinedAt > lostAt + 280 * kMs, "T09: the return takes 0.3 s");
        // Disconnected: held.
        PhoneEvent off;
        off.kind = PhoneEvent::Kind::disconnected;
        off.ns = t;
        h.apply(off);
        const RenderEye d = h.frame(t + kMs);
        expect(d.state == "phone_disconnected" && portal::length(d.renderEyeWorldM - previous) < 0.002, "T61: disconnected holds the last eye");
    }
    // Inside the box: out of range, held at the boundary (the stereo rule). Markers on the desk under C
    // (seen through C in this synthetic layout), the phone coming down from above C into the box.
    {
        MarkerLayout desk;
        desk.dictionary = "aruco_4x4_50";
        desk.calibrationStatus = "sample";
        int id = 0;
        const double h = 0.015;
        for (double x : {-0.10, 0.0, 0.10})
            for (double z : {-0.25, -0.15, -0.05}) {
                MarkerPlacement m;
                m.id = id++;
                m.corners = {Vec3{x - h, -0.15, z - h}, Vec3{x + h, -0.15, z - h}, Vec3{x + h, -0.15, z + h}, Vec3{x - h, -0.15, z + h}}; // facing +y
                desk.markers.push_back(m);
            }
        PhoneEyeConfig config = eyeConfig();
        config.pose.rejectAmbiguous = false; // one plane seen straight on; no noise, so the best pose is the true one
        PhoneEye e(screens, desk, config);
        e.apply(connectEvent(0));
        Vec3 last{};
        bool entered = false;
        for (int i = 0; i < 40; ++i) {
            const Vec3 at{0.0, 0.45 - 0.01 * i, -0.15};
            const int64_t c = i * 16'666'667;
            const RigidTransform pose = lookAtCamera(at, {0.001, -0.15, -0.15}, {0, 0, -1});
            e.apply(markersEvent(frameFrom(desk, pose, uint64_t(i + 1), c, 0, nullptr), c + 5 * kMs, c));
            const RenderEye r = e.frame(c + 5 * kMs);
            if (r.state == "outside_eyebox") {
                entered = true;
                last = r.renderEyeWorldM;
                expect(!insideScreensBox(screens, r.renderEyeWorldM, screens.layout.minEyeDistance), "outside_eyebox: the held eye is outside the box");
            }
        }
        expect(entered && e.status().state == "outside_eyebox" && e.status().reason == "inside the box of the screens" && last.y > 0.205 && last.y < 0.25,
               "T61: entering the box holds the eye at its boundary (y " + std::to_string(last.y) + ")");
    }
    // T09 ambiguity: one marker seen straight on has a mirrored pose: not used without a previous pose.
    {
        const MarkerPlacement& m = l.markers.front();
        int ambiguous = 0;
        for (int i = 0; i < 20; ++i) {
            PhoneEye e(screens, l, eyeConfig());
            e.apply(connectEvent(0));
            PhoneMarkersFrame f = frameFrom(l, camera(m.centre() + m.normal() * 0.5, m.centre()), 1, kMs, 0.4, &rng);
            f.markers.erase(std::remove_if(f.markers.begin(), f.markers.end(), [&](const MarkerDetection& d) { return d.id != m.id; }), f.markers.end());
            e.apply(markersEvent(f, 2 * kMs, kMs));
            ambiguous += e.status().lastReason == "ambiguous";
        }
        expect(ambiguous >= 8, "T09: a single frontal marker is ambiguous and not used (" + std::to_string(ambiguous) + "/20)");
    }
    // The gate: one frame 5 cm off (one marker misdetected where it is not) is left out.
    {
        PhoneEye e(screens, l, eyeConfig());
        e.apply(connectEvent(0));
        Vec3 before{};
        for (int i = 0; i < 30; ++i) {
            const int64_t c = i * 16'666'667;
            const Vec3 at = i == 20 ? start + Vec3{0.05, 0, 0} : start;
            e.apply(markersEvent(frameFrom(l, camera(at, kBoxCentre), uint64_t(i + 1), c, 0.3, &rng), c + 5 * kMs, c));
            const RenderEye r = e.frame(c + 5 * kMs);
            if (i == 19) before = r.renderEyeWorldM;
            if (i == 20) expect(portal::length(r.renderEyeWorldM - before) < 0.001 && e.status().lastReason == "gated", "the Kalman gate leaves a jump out");
        }
        expect(e.status().gated == 1, "one frame gated");
    }
}

// ---- T61 accuracy through the messages ----------------------------------------------------------
void accuracy() {
    const Screens screens = box();
    const MarkerLayout l = layout();
    std::mt19937 rng(611);
    std::uniform_real_distribution<double> ux(-0.45, 0.85), uy(-0.10, 0.75), uz(-0.60, 0.85), offset(-0.08, 0.08), roll(-25, 25), unit(0, 1),
        shift(8, 60), angle(0, 2 * kPi);
    std::vector<double> position, rotation;
    double worstGood = 0, worstGoodDeg = 0;
    int poses = 0, good = 0, outliers = 0, outside = 0;
    MarkerPoseOptions options; // phone.pose_inlier_px 4, phone.pose_max_rms_px 2
    while (poses < 300) {
        const Vec3 eye{ux(rng), uy(rng), uz(rng)};
        const double d = portal::length(eye - kBoxCentre);
        if (d < 0.45 || d > 0.55 || insideScreensBox(screens, eye, 0.05)) continue;
        const RigidTransform truth = camera(eye, kBoxCentre + Vec3{offset(rng), offset(rng), offset(rng)}, roll(rng));
        PhoneMarkersFrame f;
        f.seq = uint64_t(poses + 1);
        f.capturePhoneNs = 1;
        f.intrinsics = iphoneLikeIntrinsics();
        MarkerProjection o;
        o.noisePx = 0.5;
        o.keepOutside = poses % 4 == 0; // markers at the image edge sent anyway (dropped by the Window)
        f.markers = projectMarkers(l, f.intrinsics, truth, o, &rng);
        if (f.markers.size() < 3) continue;
        if (poses % 3 == 0 && f.markers.size() >= 6) { // outliers and a swapped id
            const size_t most = f.markers.size() / 3 - 1;
            size_t bad = 0;
            for (size_t i = 0; i + 1 < f.markers.size() && bad < most; ++i)
                if (unit(rng) < 0.2) {
                    const double a = angle(rng), r = shift(rng);
                    for (auto& p : f.markers[i].corners) p += cv::Point2d(r * std::cos(a), r * std::sin(a));
                    ++bad;
                }
            for (const auto& m : l.markers)
                if (std::none_of(f.markers.begin(), f.markers.end(), [&](const MarkerDetection& x) { return x.id == m.id; })) {
                    f.markers.back().id = m.id;
                    break;
                }
            outliers += int(bad) + 1;
        }
        // Through the message: the phone writes, the Window reads (0.001 px).
        const PhoneMessage m = parsePhoneMessage(phoneMarkersJson(f));
        ++poses;
        const MarkerPose p = estimateMarkerPose(l, m.markers.markers, m.markers.intrinsics, options);
        outside += p.ignored.count("outside_image") ? 1 : 0;
        if (!p.ok) {
            position.push_back(1);
            rotation.push_back(180);
            continue;
        }
        const double e = portal::length(p.position() - eye), r = angleDeg(p.worldFromCamera, truth);
        position.push_back(e);
        rotation.push_back(r);
        if (p.positionSigmaM <= 0.0015 && p.rotationSigmaDeg <= 0.2) {
            ++good;
            worstGood = std::max(worstGood, e);
            worstGoodDeg = std::max(worstGoodDeg, r);
        }
    }
    std::sort(position.begin(), position.end());
    std::sort(rotation.begin(), rotation.end());
    const double p95 = position[size_t(0.95 * position.size())], r95 = rotation[size_t(0.95 * rotation.size())];
    std::cout << "  T61 through the messages: 300 views at 0.5 m, noise 0.5 px, " << outliers << " bad markers, " << outside
              << " frames with markers outside the image: position p95 " << p95 * 1e3 << " mm, rotation p95 " << r95 << " deg; well-conditioned "
              << good << "/300 max " << worstGood * 1e3 << " mm " << worstGoodDeg << " deg\n";
    expect(p95 <= 0.005 && r95 <= 0.5, "T61: 95 % within 5 mm and 0.5 degrees");
    expect(good > 200 && worstGood <= 0.005 && worstGoodDeg <= 0.5, "T61: every frame with 1 sigma <= 1.5 mm and 0.2 degrees within the target");
}

// ---- T29 with the phone: the log replays the same eyes ---------------------------------------------
void replay(const fs::path& dir) {
    const Screens screens = box();
    const MarkerLayout l = layout();
    std::mt19937 rng(29);
    std::vector<RenderEye> live;
    {
        PhoneEye eye(screens, l, eyeConfig());
        PhoneLog log((dir / "phone.jsonl").string());
        RenderEyeLog render((dir / "render-eye.csv").string());
        auto apply = [&](const PhoneEvent& e) {
            eye.apply(e);
            log.event(e, eye.status());
        };
        apply(connectEvent(5 * kMs));
        uint64_t s = 0;
        for (int64_t t = 10 * kMs; t < 1500 * kMs; t += 8'333'333) {
            std::vector<PhoneEvent> batch;
            if ((t / 8'333'333) % 2 == 0 && !(t > 600 * kMs && t < 900 * kMs)) { // a gap without markers
                const Vec3 at{0.15 + 0.1 * std::sin(double(t) * 1e-9 * 3), 0.25, 0.42};
                batch.push_back(markersEvent(frameFrom(l, camera(at, kBoxCentre), ++s, t - 30 * kMs, 0.5, &rng), t, t - 30 * kMs));
                batch.push_back(markersEvent(frameFrom(l, camera(at, kBoxCentre), ++s, t - 40 * kMs, 0.5, &rng), t, t - 40 * kMs));
            }
            orderPhoneEvents(batch);
            for (const auto& e : batch) apply(e);
            const RenderEye r = eye.frame(t);
            log.frame(t, r);
            render.write(r);
            live.push_back(r);
        }
    }
    const auto entries = readPhoneLog((dir / "phone.jsonl").string());
    const auto again = replayPhoneLog(screens, l, eyeConfig(), entries);
    expect(again.size() == live.size(), "T29: as many frames replayed");
    for (size_t i = 0; i < live.size(); ++i)
        expect(again[i].renderEyeWorldM.x == live[i].renderEyeWorldM.x && again[i].renderEyeWorldM.y == live[i].renderEyeWorldM.y &&
                   again[i].renderEyeWorldM.z == live[i].renderEyeWorldM.z && again[i].state == live[i].state &&
                   again[i].observationSequence == live[i].observationSequence,
               "T29: the phone's log, solved again, gives the same eye exactly");
    const auto logged = readRenderEyeLog((dir / "render-eye.csv").string());
    expect(logged.size() == live.size() && logged[100].source == EyeSource::phone && logged[100].state == live[100].state,
           "T29: the render-eye log keeps source phone and the state");
    expect(std::any_of(live.begin(), live.end(), [](const RenderEye& r) { return r.state == "phone_stale"; }), "T29: the replay includes a hold");
    std::ifstream in(dir / "phone.jsonl");
    std::string line;
    while (std::getline(in, line) && line.find("\"kind\":\"markers\"") == std::string::npos) {
    }
    expect(line.find("\"corners\"") != std::string::npos && line.find("\"intrinsics\"") != std::string::npos && line.find("\"pose\"") != std::string::npos,
           "the log keeps the markers' corners, the intrinsics and the pose (no images)");
}

// ---- the gateway (T62) and the whole path over TLS ------------------------------------------------
struct Sink {
    std::mutex m;
    std::condition_variable cv;
    std::vector<PhoneEvent> events;
    void operator()(PhoneEvent e) {
        std::lock_guard<std::mutex> lock(m);
        events.push_back(std::move(e));
        cv.notify_all();
    }
    size_t count(PhoneEvent::Kind k) {
        std::lock_guard<std::mutex> lock(m);
        return size_t(std::count_if(events.begin(), events.end(), [&](const PhoneEvent& e) { return e.kind == k; }));
    }
    bool waitFor(PhoneEvent::Kind k, size_t n, int ms) {
        std::unique_lock<std::mutex> lock(m);
        return cv.wait_for(lock, std::chrono::milliseconds(ms), [&] {
            return size_t(std::count_if(events.begin(), events.end(), [&](const PhoneEvent& e) { return e.kind == k; })) >= n;
        });
    }
    std::vector<PhoneEvent> take() {
        std::lock_guard<std::mutex> lock(m);
        std::vector<PhoneEvent> out;
        out.swap(events);
        return out;
    }
};

PhoneHello helloWith(const std::string& token, const std::string& code) {
    PhoneHello h;
    h.deviceToken = token;
    h.pairingCode = code;
    h.deviceName = "mock phone";
    h.appVersion = "test";
    h.cameraWidth = 1920;
    h.cameraHeight = 1440;
    h.dictionary = "aruco_4x4_50";
    return h;
}

std::string loopbackInterface() {
    for (const char* n : {"lo0", "lo"})
        if (interfaceAddress(n) == "127.0.0.1") return n;
    return "";
}

// Waits until the connection closes; the close code.
int closedWith(MockPhone& p, int ms = 3000) {
    const int64_t until = phoneNowNs() + int64_t(ms) * kMs;
    while (!p.closed() && phoneNowNs() < until) p.receive(50);
    return p.closed() ? p.closeCode() : -1;
}

void gateway(const fs::path& dir) {
    const std::string lo = loopbackInterface();
    if (lo.empty()) {
        notRun.push_back("gateway: no loopback interface with 127.0.0.1");
        return;
    }
    // Never on a LAN address with the plain transport: refused before binding.
    for (const char* lan : {"en0", "eth0", "wlan0"}) {
        PhoneGatewayConfig c;
        c.interface = lan;
        c.port = 0;
        c.transport = "plain_loopback";
        c.devicesPath = (dir / "plain-devices.json").string();
        PhoneGateway g(c, [](int fd, std::string&) { return plainStream(fd); }, [](PhoneEvent) {});
        expectThrows([&] { g.start(); }, interfaceAddress(lan).empty() ? "has no IPv4 address" : "loopback interface only",
                     std::string("T62: the plain transport never binds ") + lan);
        expect(!g.status().listening, "T62: not listening");
    }
    if (!phoneTlsAvailable()) {
        notRun.push_back("T62 TLS: " + phoneTlsLibrary());
        return;
    }
    // The identity: made once, 0600, read back the same.
    const PhoneTlsIdentity id = loadOrCreatePhoneIdentity((dir / "phone").string());
    struct stat st{};
    ::stat(id.keyPath.c_str(), &st);
    expect(id.created && (st.st_mode & 0777) == 0600 && id.fingerprint.size() == 64, "the TLS key is made 0600");
    ::stat((dir / "phone").c_str(), &st);
    expect((st.st_mode & 0777) == 0700, "the private directory is 0700");
    const PhoneTlsIdentity again = loadOrCreatePhoneIdentity((dir / "phone").string());
    expect(!again.created && again.fingerprint == id.fingerprint, "the certificate is kept across restarts");
    PhoneTlsServer tls(id);
    Sink sink;
    PhoneGatewayConfig c;
    c.interface = lo;
    c.port = 0;
    c.transport = "tls";
    c.fingerprint = id.fingerprint;
    c.devicesPath = (dir / "phone" / "phone-devices.json").string();
    c.dictionary = "aruco_4x4_50";
    c.markerIds = {0, 1, 2};
    c.pairingTtlNs = 2000 * kMs;
    c.helloTimeoutNs = 400 * kMs;
    c.idleTimeoutNs = 2000 * kMs;
    c.poseStatusIntervalNs = 100 * kMs;
    PhoneGateway g(c, tls.factory(2000), [&](PhoneEvent e) { sink(std::move(e)); });
    g.start();
    const PhoneGatewayStatus s0 = g.status();
    expect(s0.listening && s0.address == "127.0.0.1" && s0.port > 0 && s0.transport == "tls", "T62: bound to the interface's address only");
    const int port = s0.port;
    auto phone = [&](const std::string& fp = "") { return std::make_unique<MockPhone>("127.0.0.1", port, fp.empty() ? id.fingerprint : fp); };
    // The pinned certificate.
    {
        auto p = phone(std::string(64, '0'));
        expect(!p->connect() && p->error() == "fingerprint_mismatch", "T62: a different certificate fingerprint is refused by the phone");
    }
    // HTTP paths other than the phone's, an Origin (a browser): refused before any message.
    {
        auto p = phone();
        expect(!p->connect(2000, "/api/v1/status") && p->error() == "http", "T62: the loopback API is not reachable here (404)");
        auto q = phone();
        expect(!q->connect(2000, kPhonePath, {{"Origin", "https://example.com"}}) && q->error() == "http", "T62: a browser's Origin is refused (403)");
    }
    // No pairing yet, a wrong code, the right code, the code again, an expired code.
    {
        auto p = phone();
        expect(p->connect(), "connect");
        expect(!p->hello(helloWith("", randomHex(16))) && closedWith(*p) == kPhoneClosePairing, "T62: no pairing open: 4001");
    }
    const PhonePairingInfo pairing = g.issuePairing();
    const Json qr = Json::parse(pairing.qrText);
    expect(qr.find("madoverse")->string() == "phone-pairing" && qr.find("cert_sha256")->string() == id.fingerprint &&
               qr.find("code")->string() == pairing.code && qr.find("port")->number() == port && qr.find("host")->string() == "127.0.0.1" &&
               pairing.code.size() == 32,
           "the QR code: host, port, the certificate's SHA-256 and a 128-bit code");
    {
        auto p = phone();
        p->connect();
        expect(!p->hello(helloWith("", randomHex(16))) && closedWith(*p) == kPhoneClosePairing, "T62: a wrong code: 4001");
    }
    auto a = phone();
    a->clockOffsetNs = -5'000 * kMs; // the phone's clock is 5 s behind
    expect(a->connect(), "connect with the code");
    const auto welcome = a->hello(helloWith("", pairing.code));
    expect(bool(welcome), "T62: the code registers the phone");
    const Json w = Json::parse(*welcome);
    const std::string token = w.find("device_token")->string(), deviceId = w.find("device_id")->string();
    expect(token.size() == 64 && w.find("state")->string() == "running" && w.find("mode")->string() == "stereo" &&
               w.find("dictionary")->string() == "aruco_4x4_50" && w.find("marker_ids")->items().size() == 3,
           "welcome: the token once, the dictionary and the markers' ids");
    expect(sink.waitFor(PhoneEvent::Kind::connected, 1, 1000), "connected reaches the eye");
    {
        std::ifstream in(c.devicesPath);
        std::stringstream b;
        b << in.rdbuf();
        ::stat(c.devicesPath.c_str(), &st);
        expect((st.st_mode & 0777) == 0600 && b.str().find(token) == std::string::npos && b.str().find(sha256Hex(token)) != std::string::npos,
               "T62: phone-devices.json is 0600 and keeps only the token's hash");
    }
    {
        auto p = phone();
        p->connect();
        expect(!p->hello(helloWith("", pairing.code)) && closedWith(*p) == kPhoneClosePairing, "T62: the code is used once");
    }
    {
        auto p = phone();
        p->connect();
        expect(!p->hello(helloWith(randomHex(32), "")) && closedWith(*p) == kPhoneCloseDeviceUnknown, "T62: an unregistered token: 4002");
    }
    {
        const PhonePairingInfo second = g.issuePairing();
        auto p = phone();
        p->connect();
        expect(!p->hello(helloWith("", second.code)) && closedWith(*p) == kPhoneCloseBusy, "T62: one phone at a time: 4003");
    }
    // The clock: pings with t4; markers carry the phone's capture time.
    for (int i = 0; i < 4; ++i) expect(a->ping(), "ping and pong");
    const PhoneGatewayStatus s1 = g.status();
    expect(s1.connected && s1.deviceId == deviceId && s1.clockSynced && s1.clockMethod == "round_trip" && std::abs(s1.clockOffsetMs - 5000) < 3 &&
               s1.clockRttMs < 20,
           "T61: the clock offset from the round trips (" + std::to_string(s1.clockOffsetMs) + " ms)");
    const MarkerLayout l = layout();
    sink.take();
    const int64_t captured = phoneNowNs() - 20 * kMs; // the phone took the picture 20 ms ago (its clock: 5 s behind)
    expect(a->send(phoneMarkersJson(frameFrom(l, camera({0.2, 0.25, 0.42}, kBoxCentre), 1, captured + a->clockOffsetNs, 0, nullptr))), "send markers");
    expect(sink.waitFor(PhoneEvent::Kind::markers, 1, 1000), "markers reach the eye");
    const PhoneEvent got = sink.take().front();
    expect(got.timeSource == "clock" && std::abs(got.captureNs - captured) < 3 * kMs && got.frame.markers.size() > 3,
           "T61: the capture time in the Window's clock (" + std::to_string(double(got.captureNs - captured) / kMs) + " ms)");
    // Shots reach the game with when they were shot (the Window's clock); more than 5 in a second are ignored
    // without closing the connection.
    {
        const int64_t shot = phoneNowNs() - 10 * kMs;
        for (uint64_t k = 0; k < 7; ++k) expect(a->send(phoneShootJson({k, shot + a->clockOffsetNs})), "send a shot");
        expect(sink.waitFor(PhoneEvent::Kind::shoot, 5, 1000), "shots reach the game");
        a->receive(100);
        const auto events = sink.take();
        std::vector<uint64_t> seqs;
        for (const auto& e : events)
            if (e.kind == PhoneEvent::Kind::shoot) {
                seqs.push_back(e.seq);
                expect(std::abs(e.captureNs - shot) < 3 * kMs, "a shot's time in the Window's clock");
            }
        const PhoneGatewayStatus s = g.status();
        expect(seqs == std::vector<uint64_t>{0, 1, 2, 3, 4} && s.shots == 5 && s.shotsIgnored == 2 && !a->closed(),
               "at most 5 shots a second, the rest counted and ignored, the phone stays connected");
    }
    // pose_status reaches the phone, at most 10 Hz.
    PhoneEyeStatus es;
    es.state = "tracking";
    es.lastOk = true;
    es.markersUsed = 7;
    es.rmsPx = 0.4;
    for (int i = 0; i < 20; ++i) g.sendPoseStatus(phonePoseStatus(es));
    int statuses = 0;
    for (int i = 0; i < 10; ++i)
        if (const auto m = a->receive(30); m && m->find("pose_status") != std::string::npos) ++statuses;
    expect(statuses == 1, "T61: pose_status at most every 100 ms");
    expect(std::any_of(a->received().begin(), a->received().end(),
                       [](const std::string& m) { return m.find("\"markers_used\":7") != std::string::npos; }),
           "T61: the pose's state reaches the phone");
    // The same phone again replaces the old connection.
    auto b = phone();
    b->connect();
    expect(bool(b->hello(helloWith(token, ""))), "the registered phone again");
    expect(closedWith(*a) == 1000, "the old connection is replaced");
    expect(std::any_of(a->received().begin(), a->received().end(), [](const std::string& m) { return m.find("\"replaced\"") != std::string::npos; }),
           "told why");
    // Wrong messages close the connection.
    auto misuse = [&](const std::function<void(MockPhone&)>& send, int code, const std::string& reason, const std::string& what) {
        auto p = phone();
        expect(p->connect() && p->hello(helloWith(token, "")), what + ": connect");
        send(*p);
        expect(closedWith(*p) == code, "T62: " + what + " closes (" + std::to_string(p->closeCode()) + ")");
        expect(g.status().rejected.count(reason) > 0, "T62: " + what + " is counted as " + reason);
    };
    misuse([](MockPhone& p) { p.send(R"({"v":1,"type":"settings","library":"x"})"); }, kPhoneCloseProtocol, "unknown_type", "an unknown type");
    misuse([](MockPhone& p) { p.send(R"({"v":1,"type":"markers")"); }, kPhoneCloseProtocol, "bad_json", "malformed JSON");
    misuse([](MockPhone& p) { p.send(std::string(5000, 'x')); }, kPhoneCloseProtocol, "too_large", "over 4 KiB");
    misuse([](MockPhone& p) { p.sendFrame(0x2, "binary"); }, kPhoneCloseProtocol, "binary", "a binary frame (an image)");
    misuse([](MockPhone& p) {
        for (int i = 0; i < 130; ++i) p.send(phonePingJson({uint64_t(i), 1, false, 0, 0}));
    }, kPhoneCloseProtocol, "rate_limit", "more than 120 messages a second");
    misuse([&](MockPhone& p) { p.send(phoneHelloJson(helloWith(token, ""))); }, kPhoneCloseProtocol, "bad_message", "hello twice");
    {
        auto p = phone();
        p->connect();
        expect(closedWith(*p, 2000) == kPhoneCloseProtocol && g.status().rejected.count("hello_timeout"), "T62: hello within its time");
    }
    {
        // An expired code (2 s here).
        const PhonePairingInfo old = g.issuePairing();
        b->close();
        std::this_thread::sleep_for(std::chrono::milliseconds(2100));
        auto p = phone();
        p->connect();
        expect(!p->hello(helloWith("", old.code)) && closedWith(*p) == kPhoneClosePairing && g.status().rejected.count("pairing_expired"),
               "T62: an expired code: 4001");
    }
    // Idle: a phone that stops sending is disconnected.
    {
        sink.take();
        auto p = phone();
        p->connect();
        p->hello(helloWith(token, ""));
        expect(closedWith(*p, 4000) == 1001 && sink.waitFor(PhoneEvent::Kind::disconnected, 1, 1000), "T61: a silent phone is disconnected");
    }
    // Revoked: disconnected now, refused afterwards.
    {
        auto p = phone();
        p->connect();
        expect(bool(p->hello(helloWith(token, ""))), "connect before revoking");
        expect(g.revoke(deviceId) && closedWith(*p) == kPhoneCloseDeviceUnknown, "T62: revoking disconnects (4002)");
        auto q = phone();
        q->connect();
        expect(!q->hello(helloWith(token, "")) && closedWith(*q) == kPhoneCloseDeviceUnknown, "T62: a revoked token is refused");
        PhoneDevices read(c.devicesPath);
        expect(read.list().size() == 1 && read.list()[0].revoked && !read.findByToken(token), "the revocation is saved");
    }
    // Nothing in what the phone received carries more than the listener's own messages.
    for (const std::string& m : a->received()) {
        const std::string type = Json::parse(m).find("type")->string();
        expect(type == "welcome" || type == "pong" || type == "pose_status" || type == "notice", "only the phone's message types: " + type);
    }
    // The whole path: a mock phone moving over TLS, the eye from the gateway's events.
    {
        const PhonePairingInfo info = g.issuePairing();
        auto p = phone();
        p->clockOffsetNs = 2'000 * kMs;
        p->connect();
        expect(bool(p->hello(helloWith("", info.code))), "pair again");
        for (int i = 0; i < 3; ++i) p->ping();
        const Screens screens = box();
        PhoneEye eye(screens, l, eyeConfig());
        sink.take();
        eye.apply(connectEvent(phoneNowNs()));
        std::mt19937 rng(62);
        double worst = 0;
        const int64_t t0 = phoneNowNs();
        uint64_t s = 0;
        for (int i = 0; i < 60; ++i) {
            const int64_t capture = phoneNowNs();
            const Vec3 at{0.15 + 0.1 * double(capture - t0) * 1e-9, 0.25, 0.42};
            p->send(phoneMarkersJson(frameFrom(l, camera(at, kBoxCentre), ++s, capture + p->clockOffsetNs, 0.3, &rng)));
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            std::vector<PhoneEvent> batch = sink.take();
            orderPhoneEvents(batch);
            for (const auto& e : batch) eye.apply(e);
            const int64_t now = phoneNowNs();
            const RenderEye r = eye.frame(now);
            if (i > 20) worst = std::max(worst, portal::length(r.renderEyeWorldM - Vec3{0.15 + 0.1 * double(now - t0) * 1e-9, 0.25, 0.42}));
        }
        expect(eye.status().state == "tracking" && eye.status().poses > 50 && worst < 0.004,
               "T61: the mock phone over TLS moves the eye (worst " + std::to_string(worst * 1e3) + " mm)");
        g.stop();
        expect(sink.waitFor(PhoneEvent::Kind::disconnected, 1, 1000) && closedWith(*p) == kPhoneCloseModeClosed, "closing the listener: 4004 and disconnected");
        expect(!g.status().listening, "stopped");
    }
}

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / ("madoverse-phone-test-" + randomHex(4));
    fs::create_directories(dir);
    int code = 0;
    try {
        messages();
        clockSync();
        eyePath();
        accuracy();
        replay(dir);
        gateway(dir);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        code = 1;
    }
    fs::remove_all(dir);
    if (code) return code;
    std::cout << "madoverse phone: " << checks << " checks passed (T61 T62 T09-phone T29-phone; mock phone, loopback; " << phoneTlsLibrary() << ")\n";
    for (const auto& n : notRun) std::cout << "  not_run: " << n << "\n";
    return 0;
}
