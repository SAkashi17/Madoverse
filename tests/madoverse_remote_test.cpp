// A stereo-mode surface drawn by another Mac (remote_surface.hpp, docs/madoverse/remote-surface.md):
// the view's JSON (exact round trip, strict parsing, limits), the other messages, the clock exchange, the
// pack's SHA-256, the same picture from the same view on a second renderer that has only that surface
// (T65, with the stereo island from build/madoverse-make-island), and the listener with a remote on the
// loopback interface over the plain test transport (T66, T67: pairing, tokens, the pack and screens check,
// one remote at a time, revocation, malformed messages, views and presented reports, the clock). No
// window, camera or LAN listener. Software results, never a hardware pass of the remote surface (SPEC 0.5).
#include "madoverse/pack.hpp"
#include "madoverse/raster.hpp"
#include "madoverse/remote_surface.hpp"
#include "madoverse/scene.hpp"

#include <unistd.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

using namespace madoverse;
namespace fs = std::filesystem;

namespace {

int checks = 0;
const std::string root = PORTAL_RESOURCE_ROOT;
#if defined(__APPLE__)
const std::string kLoopback = "lo0";
#else
const std::string kLoopback = "lo";
#endif

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

template <class F>
void expectProtocol(F f, const std::string& code, const std::string& message) {
    ++checks;
    try {
        f();
    } catch (const PhoneProtocolError& e) {
        if (e.code != code) throw std::runtime_error(message + ": code " + e.code + " (" + e.what() + "), expected " + code);
        return;
    }
    throw std::runtime_error(message + ": no error");
}

std::string replace(std::string s, const std::string& from, const std::string& to) {
    const size_t at = s.find(from);
    if (at == std::string::npos) throw std::runtime_error("test: " + from + " not in the message");
    return s.replace(at, from.size(), to);
}

// Every field set, with doubles that need all 17 digits.
ViewFamily richFamily(const std::string& nodeId) {
    ViewFamily f;
    f.frameSetNumber = 1234567;
    f.eye.renderEyeWorldM = {0.4123456789012345, 0.3333333333333333, 0.47};
    f.eye.edgeDimDirection = {0.6, 0.0, 0.8};
    f.eye.edgeDimStrength = 0.25;
    f.packId = "stereo_island";
    f.packVersion = 1;
    f.motionTimeNs = 9'007'199'254'740'993; // above 2^53: kept as an integer
    f.fade = 0.8;
    f.sceneTurnRad = 0.0123;
    f.sceneTurnPivot = {0, -0.1, 0.05};
    portal::Mat4 m = portal::Mat4::identity();
    m.m[12] = 0.01;
    m.m[13] = 1.0 / 3.0;
    f.nodeTransforms.push_back({nodeId, m});
    f.cues.push_back({"cleared_drop", 1'500'000'000});
    f.glows.push_back({"hint", nodeId, {0.1f, 0.2f, 0.3f}});
    f.glassDropsOn = false;
    f.rainScale = 1.5;
    f.timecode = 4321;
    f.screenMarkers.enabled = true;
    f.screenMarkers.sizeM = 0.02;
    return f;
}

void viewMessages() {
    const ViewFamily f = richFamily("rock_1");
    const RemoteViewSample s = remoteViewSample(f, "B", 777'000'000'123);
    const std::string text = remoteViewJson(s);
    expect(text.size() < 2000, "a view is a few hundred bytes (" + std::to_string(text.size()) + ")");
    const RemoteHostMessage m = parseRemoteHostMessage(text);
    expect(m.type == RemoteHostMessage::Type::view, "a view reads back as a view");
    const RemoteViewSample& r = m.view;
    expect(r.seq == s.seq && r.presentNs == s.presentNs && r.surface == "B" && r.motionTimeNs == f.motionTimeNs, "integers exactly (above 2^53 too)");
    expect(r.eye.x == s.eye.x && r.eye.y == s.eye.y && r.eye.z == s.eye.z && r.edgeDimDirection.z == 0.8 && r.edgeDimStrength == 0.25, "the eye's doubles bit for bit");
    expect(r.fade == 0.8 && r.sceneTurnRad == 0.0123 && r.sceneTurnPivot.y == -0.1 && r.rainScale == 1.5 && !r.glassDropsOn && r.timecode == 4321,
           "the cycle's values");
    expect(r.nodeTransforms.size() == 1 && r.nodeTransforms[0].first == "rock_1" && r.nodeTransforms[0].second.m == s.nodeTransforms[0].second.m,
           "node transforms bit for bit");
    expect(r.cues.size() == 1 && r.cues[0] == s.cues[0] && r.glows.size() == 1 && r.glows[0].add == s.glows[0].add, "cues and glows");
    expect(r.screenMarkers.enabled && r.screenMarkers.sizeM == 0.02 && r.screenMarkers.firstId == 30, "the screen markers' settings");
    expect(remoteViewJson(r) == text, "written again: the same text");

    expectProtocol([&] { parseRemoteHostMessage(replace(text, "\"fade\":", "\"colour\":1,\"fade\":")); }, "bad_message", "unknown keys");
    expectProtocol([&] { parseRemoteHostMessage(replace(text, "\"v\":1", "\"v\":2")); }, "bad_version", "another protocol version");
    expectProtocol([&] { parseRemoteHostMessage(replace(text, "\"fade\":0.80000000000000004", "\"fade\":2")); }, "bad_message", "fade outside 0..1");
    expectProtocol([&] { parseRemoteHostMessage(replace(text, "\"type\":\"view\"", "\"type\":\"picture\"")); }, "unknown_type", "unknown types");
    expectProtocol([&] { parseRemoteHostMessage("[1,2"); }, "bad_json", "not JSON");
    expectProtocol([&] { parseRemoteHostMessage(text.substr(0, text.size() - 1) + ",\"pad\":\"" + std::string(17000, 'x') + "\"}"); }, "bad_message",
                   "over 16 KiB");
    ViewFamily many = f;
    many.nodeTransforms.assign(kRemoteMaxNodes + 1, f.nodeTransforms[0]);
    expectProtocol([&] { parseRemoteHostMessage(remoteViewJson(remoteViewSample(many, "B", 0))); }, "bad_message", "at most 64 node transforms");

    RemoteHello h;
    h.surface = "B";
    h.pairingCode = std::string(32, 'a');
    h.deviceName = "MacBook Air";
    h.appVersion = "1";
    h.packId = "stereo_island";
    h.packVersion = 1;
    h.packSha256 = std::string(64, 'b');
    h.screensSha256 = std::string(64, 'c');
    h.width = 1440;
    h.height = 900;
    const RemoteMessage hm = parseRemoteMessage(remoteHelloJson(h));
    expect(hm.type == RemoteMessage::Type::hello && hm.hello.pairingCode == h.pairingCode && hm.hello.width == 1440 && hm.hello.packSha256 == h.packSha256,
           "hello reads back");
    expectProtocol([&] { parseRemoteMessage(replace(remoteHelloJson(h), "\"pairing_code\"", "\"device_token\":\"" + std::string(64, 'd') + "\",\"pairing_code\"")); },
                   "bad_message", "a token and a code together");
    expectProtocol([&] { parseRemoteMessage(replace(remoteHelloJson(h), std::string(32, 'a'), "AAAA")); }, "bad_message", "a code is 32 lower-case hex digits");
    const RemoteMessage pm = parseRemoteMessage(remotePresentedJson({9, false, 1.25, 3.5}));
    expect(pm.type == RemoteMessage::Type::presented && pm.presented.seq == 9 && pm.presented.lateMs == 1.25 && pm.presented.renderMs == 3.5, "presented");
    expect(parseRemoteMessage(remotePingJson({5, -42})).ping.t1 == -42, "ping");
    const RemoteHostMessage pong = parseRemoteHostMessage(remotePongJson({5, 1, 2, 3}));
    expect(pong.type == RemoteHostMessage::Type::pong && pong.pong.t3 == 3, "pong");
    const RemoteHostMessage notice = parseRemoteHostMessage(remoteNoticeJson("pack_mismatch"));
    expect(notice.noticeCode == "pack_mismatch" && notice.noticeText.find("パック") != std::string::npos && !notice.noticePack, "notices carry Japanese text");
    // pack_mismatch naming the host's pack (the stages, 2026-10-26): exactly; a bad SHA-256 is refused.
    const RemoteExpected hostPack{"stereo_island_snow", 3, std::string(64, 'a'), ""};
    const RemoteHostMessage named = parseRemoteHostMessage(remoteNoticeJson("pack_mismatch", &hostPack));
    expect(named.noticePack && named.noticePack->packId == "stereo_island_snow" && named.noticePack->packVersion == 3 &&
               named.noticePack->packSha256 == hostPack.packSha256,
           "pack_mismatch can name the host's pack");
    expectProtocol([&] { parseRemoteHostMessage(replace(remoteNoticeJson("pack_mismatch", &hostPack), std::string(64, 'a'), "zz")); }, "bad_message",
                   "the named pack's SHA-256 is 64 hex digits");
    // The placement calibration's corrections (SPEC 10.7): exactly, and only rotations.
    RemotePlacement placement;
    placement.revision = 3;
    SurfaceCorrection b;
    b.surfaceId = "B";
    {
        const double a = 2.0 * M_PI / 180;
        b.correction.r = {std::cos(a), 0, std::sin(a), 0, 1, 0, -std::sin(a), 0, std::cos(a)};
        b.correction.t = {0.004, -0.001, 0.0025};
    }
    placement.surfaces = {b};
    const RemoteHostMessage pl = parseRemoteHostMessage(remotePlacementJson(placement));
    expect(pl.type == RemoteHostMessage::Type::placement && pl.placement.revision == 3 && pl.placement.surfaces.size() == 1 &&
               pl.placement.surfaces[0].surfaceId == "B" && pl.placement.surfaces[0].correction.r == b.correction.r &&
               pl.placement.surfaces[0].correction.t.z == 0.0025,
           "placement reads back exactly");
    expect(parseRemoteHostMessage(remotePlacementJson({7, {}})).placement.surfaces.empty(), "no corrections: the screens file as it is");
    expectProtocol([&] { parseRemoteHostMessage(replace(remotePlacementJson(placement), "\"r\":[", "\"r\":[2,0,0,0,1,0,0,0,1],\"q\":[")); }, "bad_message",
                   "unknown keys in a placement");
    SurfaceCorrection scaled = b;
    scaled.correction.r[0] *= 1.01;
    expectProtocol([&] { parseRemoteHostMessage(remotePlacementJson({4, {scaled}})); }, "bad_message", "a correction that is not a rotation");
    SurfaceCorrection far = b;
    far.correction.t.x = 1.5;
    expectProtocol([&] { parseRemoteHostMessage(remotePlacementJson({4, {far}})); }, "bad_message", "a correction of more than 1 m");
    std::cout << "  messages: the view exactly (" << text.size() << " bytes), strict parsing, hello, ping, pong, presented, notice, placement\n";
}

void clockExchange() {
    RemoteClock c;
    expect(!c.synced(), "no exchange: not synced");
    // The host is 5 ms ahead; one way 1 ms, the host replies 0.1 ms later.
    c.add(0, 6'000'000, 6'100'000, 2'100'000);
    expect(c.synced() && c.offsetNs() == 5'000'000 && c.rttNs() == 2'000'000, "NTP's offset and round trip");
    c.add(10'000'000, 25'000'000, 25'000'000, 30'000'000); // slow and asymmetric: offset 10 ms, rtt 20 ms
    expect(c.offsetNs() == 5'000'000, "the exchange with the smallest round trip decides");
    c.add(40'000'000, 40'000'000, 40'000'000, 30'000'000); // negative round trip: ignored
    expect(c.exchanges() == 2, "an impossible exchange is ignored");
    std::cout << "  clock: offset from the fastest of the last 16 exchanges\n";
}

void packHash(const fs::path& pack) {
    const fs::path copy = pack.parent_path() / "copy";
    fs::copy(pack, copy, fs::copy_options::recursive);
    const std::string a = remotePackSha256(pack.string());
    expect(a.size() == 64 && remotePackSha256(copy.string()) == a, "a copy has the same SHA-256");
    std::ofstream(copy / ".DS_Store") << "finder";
    expect(remotePackSha256(copy.string()) == a, "hidden files (.DS_Store) do not count");
    std::ofstream(copy / "manifest.json", std::ios::app) << " ";
    expect(remotePackSha256(copy.string()) != a, "any changed file does");
    fs::remove_all(copy);
    std::cout << "  pack SHA-256: copies match, changes do not\n";
}

// T65: the remote's family (from the JSON) on its own renderer draws what the host draws on B. The remote
// keeps every surface of the screens (the markers' ids and the seams follow the enabled surfaces) and draws
// only B; with B alone enabled its markers would take the first ids (30..33) instead of B's (34..37).
void samePicture(const fs::path& packDir) {
    const Screens screens = loadScreens(root + "/config/sample/madoverse/screens-stereo.json");
    const PackManifest pack = loadPackManifest(packDir.string());
    RuntimeConfig runtime;
    RasterSceneRenderer host(runtime), remote(runtime);
    host.configure(screens, 3);
    remote.configure(screens, 1);
    for (RasterSceneRenderer* r : {&host, &remote}) {
        r->beginScene(std::make_shared<PreparedScene>(prepareScene(pack, {})));
        while (!r->buildScene(1'000'000'000)) {
        }
        r->commitScene();
    }
    expect(!pack.nodes.empty(), "the island has nodes");
    int compared = 0;
    for (const Vec3& eye : {Vec3{0.45, 0.42, 0.45}, Vec3{0.30, 0.20, 0.55}, Vec3{0.55, 0.30, 0.25}}) {
        ViewFamily f = richFamily(pack.nodes.back().id);
        f.packId = pack.id;
        f.packVersion = pack.version;
        f.eye.renderEyeWorldM = eye;
        f.eye.edgeDimStrength = 0;
        f.drawSetCode = false;
        f.surfaceSetGeneration = 3;
        const ViewPlan plan = planViews(screens, eye, ViewRule::stereo);
        f.targets = plan.targets;
        f.excluded = plan.excluded;
        host.submit(f);
        const auto hostSets = host.poll(true);
        const RemoteHostMessage m = parseRemoteHostMessage(remoteViewJson(remoteViewSample(f, "B", 0)));
        ViewFamily rf = remoteViewFamily(m.view, screens, 1);
        expect(rf.targets.size() == 1 && rf.targets[0].id == "B", "the remote draws only B");
        rf.readback = true;
        remote.submit(rf);
        const auto remoteSets = remote.poll(true);
        expect(hostSets.size() == 1 && remoteSets.size() == 1, "both cycles complete");
        const RenderedSurface* hb = nullptr;
        for (const auto& s : hostSets[0].surfaces)
            if (s.id == "B") hb = &s;
        expect(hb && remoteSets[0].surfaces.size() == 1, "B on both");
        const RenderedSurface& rb = remoteSets[0].surfaces[0];
        size_t differ = 0, lit = 0;
        for (size_t i = 0; i < hb->rgba.size(); ++i) {
            differ += hb->rgba[i] != rb.rgba[i];
            lit += hb->rgba[i] > 16;
        }
        expect(hb->width == rb.width && hb->height == rb.height && lit > hb->rgba.size() / 10, "a real picture of the same size");
        expect(differ == 0, "T65: the same picture from the same view (" + std::to_string(differ) + " bytes differ)");
        ++compared;
    }
    std::cout << "  T65: " << compared << " views of the island (motion, cues, glows, a moved node, rain, markers, timecode) give the same B, byte for byte\n";
}

// ---- the listener with a remote on the loopback interface -------------------------------------------

struct Remote {
    std::unique_ptr<RemoteClient> client;
    std::optional<RemoteWelcome> welcome;
};

Remote connect(const RemoteSurfaceStatus& st, const RemoteHello& h) {
    Remote r;
    r.client = std::make_unique<RemoteClient>(connectPlainLoopback(st.address, st.port, 2000), st.address);
    r.welcome = r.client->hello(h, 3000);
    return r;
}

template <class F>
bool waitFor(F f, int ms = 3000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (f()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return f();
}

void listener(const fs::path& dir) {
    RemoteSurfaceConfig c;
    c.interface = kLoopback;
    c.port = 0;
    c.devicesPath = (dir / "private" / "remote-devices.json").string();
    c.transport = "plain_loopback";
    c.fingerprint = std::string(64, 'a'); // the pairing text names one (unused by the plain test transport)
    c.surfaces = {"B"};
    c.budgetMs = 10;
    RemoteSurfaceGateway g(c, [](int fd, std::string&) { return plainStream(fd); });
    RemoteExpected e{"stereo_island", 1, std::string(64, 'b'), std::string(64, 'c')};
    g.setExpected(e);
    g.start();
    RemoteSurfaceStatus st = g.status();
    expect(st.listening && st.address == "127.0.0.1" && st.port > 0, "bound to the interface's own address only");

    RemoteHello h;
    h.surface = "B";
    h.deviceName = "MacBook Air";
    h.appVersion = "1";
    h.packId = "stereo_island";
    h.packVersion = 1;
    h.packSha256 = e.packSha256;
    h.screensSha256 = e.screensSha256;
    h.width = 480;
    h.height = 480;

    // Without a valid code or token: refused, with the reason.
    h.pairingCode = std::string(32, '0');
    Remote wrong = connect(st, h);
    expect(!wrong.welcome && wrong.client->closeCode() == kRemoteClosePairing, "no pairing issued: refused (4001)");
    const RemotePairingInfo pairing = g.issuePairing();
    const RemotePairingText text = parseRemotePairingText(pairing.text);
    expect(text.port == st.port && text.code == pairing.code && text.host == "127.0.0.1", "the pairing text names where and the code");
    // The pack and the screens are checked before the code is spent.
    h.pairingCode = pairing.code;
    h.packSha256 = std::string(64, 'e');
    Remote mismatch = connect(st, h);
    expect(!mismatch.welcome && mismatch.client->closeCode() == kRemoteCloseMismatch && mismatch.client->notice() == "pack_mismatch",
           "another pack: refused (4005, pack_mismatch)");
    expect(!mismatch.client->noticePack(), "a remote not yet registered is not told which pack");
    h.packSha256 = e.packSha256;
    h.surface = "C";
    Remote unknown = connect(st, h);
    expect(!unknown.welcome && unknown.client->notice() == "unknown_surface", "a surface the host keeps: refused");
    h.surface = "B";
    Remote first = connect(st, h);
    expect(first.welcome && first.welcome->deviceToken.size() == 64 && first.welcome->surface == "B" && first.welcome->budgetMs == 10,
           "paired: the token once, the surface and the budget (close " + std::to_string(first.client->closeCode()) + ", notice " + first.client->notice() +
               ", token " + std::to_string(first.welcome ? first.welcome->deviceToken.size() : 0) + ")");
    const std::string token = first.welcome->deviceToken;
    first.client->start();
    expect(waitFor([&] { return g.ready("B"); }), "ready for B");
    // The placement: the one set before the remote came arrives after its welcome; a new one at once.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    expect(!first.client->takePlacement(), "no placement set yet: none sent");
    SurfaceCorrection moved;
    moved.surfaceId = "B";
    moved.correction.t = {0.003, 0, 0};
    g.setPlacement({1, {moved}});
    std::optional<RemotePlacement> got1;
    expect(waitFor([&] { return bool(got1 = first.client->takePlacement()); }) && got1->revision == 1 && got1->surfaces.size() == 1 &&
               got1->surfaces[0].correction.t.x == 0.003,
           "a new placement reaches the connected remote");
    expect(waitFor([&] { return first.client->clock().exchanges() >= 3; }), "the clock exchange (three pings at once)");
    const RemoteClock rc = first.client->clock();
    expect(std::abs(rc.offsetNs()) < 2'000'000 && rc.rttNs() < 20'000'000, "the same machine's clock: offset near 0");
    // A second Mac while one is connected.
    const RemotePairingInfo second = g.issuePairing();
    h.pairingCode = second.code;
    Remote busy = connect(st, h);
    expect(!busy.welcome && busy.client->closeCode() == kRemoteCloseBusy, "one remote at a time (4003)");

    // Views reach it; the newest replaces one not yet taken.
    ViewFamily f = richFamily("rock_1");
    int got = 0;
    for (uint64_t i = 1; i <= 20; ++i) {
        f.frameSetNumber = i;
        g.sendView(remoteViewSample(f, "B", phoneNowNs() + 10'000'000));
        const auto v = first.client->takeView(500);
        if (v && v->seq == i) ++got;
        if (v) first.client->sendPresented({v->seq, false, 0.5, 2.0});
    }
    expect(got == 20, "every view arrives when taken in time (" + std::to_string(got) + ")");
    for (uint64_t i = 21; i <= 25; ++i) {
        f.frameSetNumber = i;
        g.sendView(remoteViewSample(f, "B", 0));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto newest = first.client->takeView(500);
    expect(newest && newest->seq == 25, "the newest view wins");
    first.client->sendPresented({25, true, 0, 0});
    expect(waitFor([&] { return g.status().presented >= 20 && g.status().missed >= 1; }), "presented and missed reports are counted");
    st = g.status();
    expect(st.connected && st.deviceName == "MacBook Air" && st.surface == "B" && st.lateP95Ms == 0.5 && st.renderP95Ms == 2.0, "the status shows the remote");
    g.sendView(remoteViewSample(f, "C", 0)); // another surface: not this remote's
    expect(!first.client->takeView(100), "views go only to their surface's remote");

    // The host's pack changes: the remote no longer matches and is closed.
    g.setExpected({"stereo_island", 2, std::string(64, 'f'), e.screensSha256});
    expect(waitFor([&] { return first.client->closed(); }) && first.client->closeCode() == kRemoteCloseMismatch && first.client->notice() == "pack_mismatch",
           "a new pack on the host closes the remote (4005)");
    expect(first.client->noticePack() && first.client->noticePack()->packVersion == 2 && first.client->noticePack()->packSha256 == std::string(64, 'f'),
           "the registered remote hears the host's new pack (to load it and come again)");
    first.client->close();
    expect(waitFor([&] { return !g.ready("B"); }), "not ready once closed");
    g.setExpected(e);
    // Again with the token: no new token.
    h.pairingCode.clear();
    h.deviceToken = token;
    Remote again = connect(st, h);
    expect(again.welcome && again.welcome->deviceToken.empty(), "a registered Mac gets no new token");
    again.client->start();
    expect(waitFor([&] { return g.ready("B"); }), "ready again");
    std::optional<RemotePlacement> got2;
    expect(waitFor([&] { return bool(got2 = again.client->takePlacement()); }) && got2->revision == 1, "the placement again after the next welcome");
    const auto devices = g.devices();
    expect(devices.size() == 1 && devices[0].name == "MacBook Air" && devices[0].tokenSha256 != token, "one device, its token kept only as a hash");
    expect(g.revoke(devices[0].id), "revoked");
    expect(waitFor([&] { return again.client->closed(); }) && again.client->closeCode() == kRemoteCloseDeviceUnknown, "a revoked Mac is closed (4002)");
    again.client->close();
    Remote revoked = connect(st, h);
    expect(!revoked.welcome && revoked.client->closeCode() == kRemoteCloseDeviceUnknown, "and refused");

    // A raw client: a wrong path; a message of an unknown type instead of hello.
    {
        auto stream = connectPlainLoopback(st.address, st.port, 2000);
        WebSocket ws(*stream, WebSocket::Role::client);
        expect(!ws.clientHandshake(st.address, kPhonePath, 2000), "another path: no WebSocket (404)");
    }
    {
        const RemotePairingInfo p = g.issuePairing();
        h.deviceToken.clear();
        h.pairingCode = p.code;
        Remote raw = connect(st, h);
        expect(bool(raw.welcome), "paired again");
        raw.client->start();
        expect(waitFor([&] { return g.ready("B"); }), "ready");
        // An unknown type instead of hello closes that connection; the paired remote stays.
        auto stream = connectPlainLoopback(st.address, st.port, 2000);
        WebSocket ws(*stream, WebSocket::Role::client);
        expect(ws.clientHandshake(st.address, kRemotePath, 2000), "handshake");
        ws.send("{\"v\":1,\"type\":\"frame\",\"jpeg\":\"...\"}");
        const WebSocket::Result r = ws.read(2000, kRemoteMaxMessageBytes);
        expect(r.kind == WebSocket::Read::closed || (r.kind == WebSocket::Read::message && r.text.find("notice") != std::string::npos),
               "an unknown message closes the connection");
        raw.client->close();
    }
    g.stop();
    expect(!g.status().listening, "stopped");
    // The plain transport is for the loopback interface only; bad settings are refused.
    RemoteSurfaceConfig lan = c;
    lan.interface = "en0";
    RemoteSurfaceGateway off(lan, [](int fd, std::string&) { return plainStream(fd); });
    bool refused = false;
    try {
        off.start(); // no address on en0, or a LAN address: refused either way
    } catch (const std::exception&) {
        refused = true;
    }
    off.stop();
    expect(refused, "the plain transport is refused off the loopback interface");
    std::cout << "  listener (loopback, plain test transport): pairing, the pack and screens check, one remote, views, reports, clock, revocation, "
                 "malformed messages\n";
}

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / ("madoverse-remote-test-" + std::to_string(::getpid()));
    try {
        std::cout << "madoverse remote surface (software; not a hardware pass, SPEC 0.5)\n";
        fs::create_directories(dir);
        viewMessages();
        clockExchange();
        const fs::path island = dir / "island";
        const std::string make = "'" + root + "/build/madoverse-make-island' --screens '" + root + "/config/sample/madoverse/screens-stereo.json' --output '" +
                                 island.string() + "' > /dev/null";
        expect(std::system(make.c_str()) == 0, "the stereo island is made (build/madoverse-make-island)");
        packHash(island);
        samePicture(island);
        listener(dir);
        fs::remove_all(dir);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        fs::remove_all(dir);
        return 1;
    }
    std::cout << "madoverse remote surface: " << checks << " checks passed (T65 same picture, T66/T67 listener, mock remote on the loopback interface)\n";
    return 0;
}
