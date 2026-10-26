// A stereo-mode surface drawn by another Mac (remote_surface.hpp, docs/madoverse/remote-surface.md).
#include "madoverse/remote_surface.hpp"

#include "madoverse/json.hpp"
#include "madoverse/pack.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <list>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace madoverse {
namespace {

namespace fs = std::filesystem;

constexpr int64_t kMaxNs = int64_t(1) << 62;

[[noreturn]] void bad(const std::string& where, const std::string& problem) { throw PhoneProtocolError("bad_message", where + ": " + problem); }

void onlyKeys(const Json& o, const std::string& where, const std::set<std::string>& allowed) {
    if (!o.isObject()) bad(where, "must be an object");
    for (const auto& [key, value] : o.members())
        if (!allowed.count(key)) bad(where + "." + key, "unknown key");
}
const Json& need(const Json& o, const std::string& where, const std::string& key) {
    const Json* v = o.find(key);
    if (!v) bad(where + "." + key, "missing");
    return *v;
}
// A JSON integer exactly (64-bit, from the literal).
int64_t integer(const Json& v, const std::string& where, int64_t lo, int64_t hi) {
    if (!v.isNumber()) bad(where, "must be an integer");
    const std::string& t = v.numberText();
    if (t.empty() || t.size() > 20 || t.find_first_not_of("-0123456789") != std::string::npos) bad(where, "must be an integer");
    errno = 0;
    char* end = nullptr;
    const long long x = std::strtoll(t.c_str(), &end, 10);
    if (errno || *end || x < lo || x > hi) bad(where, "out of range");
    return x;
}
double real(const Json& v, const std::string& where, double lo, double hi) {
    if (!v.isNumber()) bad(where, "must be a number");
    const double x = v.number();
    if (!(x >= lo && x <= hi)) bad(where, "out of range");
    return x;
}
bool flag(const Json& v, const std::string& where) {
    if (!v.isBool()) bad(where, "must be true or false");
    return v.boolean();
}
std::string text(const Json& v, const std::string& where, size_t maxLength) {
    if (!v.isString()) bad(where, "must be a string");
    if (v.string().size() > maxLength) bad(where, "too long");
    for (unsigned char c : v.string())
        if (c < 0x20) bad(where, "control characters");
    return v.string();
}
std::string hexText(const Json& v, const std::string& where, size_t length) {
    const std::string s = text(v, where, length);
    if (s.size() != length || s.find_first_not_of("0123456789abcdef") != std::string::npos)
        bad(where, "must be " + std::to_string(length) + " lower-case hex digits");
    return s;
}
std::vector<double> numbers(const Json& v, const std::string& where, size_t count, double lo, double hi) {
    if (!v.isArray() || v.items().size() != count) bad(where, "must be " + std::to_string(count) + " numbers");
    std::vector<double> out;
    for (size_t i = 0; i < count; ++i) out.push_back(real(v.items()[i], where + "[" + std::to_string(i) + "]", lo, hi));
    return out;
}
Vec3 vec3(const Json& v, const std::string& where, double limit) {
    const auto n = numbers(v, where, 3, -limit, limit);
    return {n[0], n[1], n[2]};
}
const Json& list(const Json& v, const std::string& where, size_t maxItems) {
    if (!v.isArray()) bad(where, "must be an array");
    if (v.items().size() > maxItems) bad(where, "more than " + std::to_string(maxItems) + " items");
    return v;
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += char(c);
        } else if (c < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", c);
            out += b;
        } else out += char(c);
    }
    return out + "\"";
}
// Doubles that read back to the same bits.
std::string num(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}
std::string vec(const Vec3& v) { return "[" + num(v.x) + "," + num(v.y) + "," + num(v.z) + "]"; }

Json parseMessage(const std::string& raw, std::string& type) {
    if (raw.size() > kRemoteMaxMessageBytes) throw PhoneProtocolError("bad_message", "message over 16 KiB");
    Json m;
    try {
        m = Json::parse(raw, 16);
    } catch (const std::exception& e) {
        throw PhoneProtocolError("bad_json", e.what());
    }
    if (!m.isObject()) throw PhoneProtocolError("bad_json", "a message is a JSON object");
    const Json* v = m.find("v");
    if (!v || !v->isNumber() || v->numberText() != std::to_string(kRemoteProtocolVersion)) throw PhoneProtocolError("bad_version", "v must be 1");
    const Json* t = m.find("type");
    if (!t || !t->isString()) throw PhoneProtocolError("bad_message", "type is missing");
    type = t->string();
    return m;
}

RemoteViewSample parseView(const Json& m) {
    const std::string w = "view";
    onlyKeys(m, w, {"v", "type", "seq", "present_ns", "surface", "eye", "edge_dim", "pack", "motion_time_ns", "fade", "scene_turn", "nodes", "cues",
                    "glows", "glass_drops", "rain_scale", "timecode", "screen_markers"});
    RemoteViewSample s;
    s.seq = uint64_t(integer(need(m, w, "seq"), w + ".seq", 0, kMaxNs));
    s.presentNs = integer(need(m, w, "present_ns"), w + ".present_ns", -kMaxNs, kMaxNs);
    s.surface = text(need(m, w, "surface"), w + ".surface", 64);
    s.eye = vec3(need(m, w, "eye"), w + ".eye", 100);
    const Json& dim = need(m, w, "edge_dim");
    onlyKeys(dim, w + ".edge_dim", {"direction", "strength"});
    s.edgeDimDirection = vec3(need(dim, w + ".edge_dim", "direction"), w + ".edge_dim.direction", 2);
    s.edgeDimStrength = real(need(dim, w + ".edge_dim", "strength"), w + ".edge_dim.strength", 0, 1);
    const Json& pack = need(m, w, "pack");
    onlyKeys(pack, w + ".pack", {"id", "version"});
    s.packId = text(need(pack, w + ".pack", "id"), w + ".pack.id", 128);
    s.packVersion = uint64_t(integer(need(pack, w + ".pack", "version"), w + ".pack.version", 0, kMaxNs));
    s.motionTimeNs = integer(need(m, w, "motion_time_ns"), w + ".motion_time_ns", -kMaxNs, kMaxNs);
    s.fade = real(need(m, w, "fade"), w + ".fade", 0, 1);
    const Json& turn = need(m, w, "scene_turn");
    onlyKeys(turn, w + ".scene_turn", {"rad", "pivot"});
    s.sceneTurnRad = real(need(turn, w + ".scene_turn", "rad"), w + ".scene_turn.rad", -3.2, 3.2);
    s.sceneTurnPivot = vec3(need(turn, w + ".scene_turn", "pivot"), w + ".scene_turn.pivot", 100);
    for (const auto& n : list(need(m, w, "nodes"), w + ".nodes", kRemoteMaxNodes).items()) {
        onlyKeys(n, w + ".nodes[]", {"node", "m"});
        portal::Mat4 t;
        const auto values = numbers(need(n, w + ".nodes[]", "m"), w + ".nodes[].m", 16, -1e6, 1e6);
        std::copy(values.begin(), values.end(), t.m.begin());
        s.nodeTransforms.push_back({text(need(n, w + ".nodes[]", "node"), w + ".nodes[].node", 128), t});
    }
    for (const auto& c : list(need(m, w, "cues"), w + ".cues", kRemoteMaxNodes).items()) {
        onlyKeys(c, w + ".cues[]", {"id", "start_ns"});
        s.cues.push_back({text(need(c, w + ".cues[]", "id"), w + ".cues[].id", 128), integer(need(c, w + ".cues[]", "start_ns"), w + ".cues[].start_ns", -kMaxNs, kMaxNs)});
    }
    for (const auto& g : list(need(m, w, "glows"), w + ".glows", kRemoteMaxNodes).items()) {
        onlyKeys(g, w + ".glows[]", {"source", "node", "add"});
        NodeGlow glow;
        glow.source = text(need(g, w + ".glows[]", "source"), w + ".glows[].source", 128);
        glow.node = text(need(g, w + ".glows[]", "node"), w + ".glows[].node", 128);
        const auto add = numbers(need(g, w + ".glows[]", "add"), w + ".glows[].add", 3, -100, 100);
        glow.add = {float(add[0]), float(add[1]), float(add[2])};
        s.glows.push_back(glow);
    }
    s.glassDropsOn = flag(need(m, w, "glass_drops"), w + ".glass_drops");
    s.rainScale = real(need(m, w, "rain_scale"), w + ".rain_scale", 0, 2);
    s.timecode = integer(need(m, w, "timecode"), w + ".timecode", -1, 65535);
    const Json& sm = need(m, w, "screen_markers");
    onlyKeys(sm, w + ".screen_markers", {"enabled", "size_m", "inset_m", "seam_gap_m", "first_id"});
    s.screenMarkers.enabled = flag(need(sm, w + ".screen_markers", "enabled"), w + ".screen_markers.enabled");
    s.screenMarkers.sizeM = real(need(sm, w + ".screen_markers", "size_m"), w + ".screen_markers.size_m", 0.01, 0.1);
    s.screenMarkers.insetM = real(need(sm, w + ".screen_markers", "inset_m"), w + ".screen_markers.inset_m", 0, 0.05);
    s.screenMarkers.seamGapM = real(need(sm, w + ".screen_markers", "seam_gap_m"), w + ".screen_markers.seam_gap_m", 0, 0.2);
    s.screenMarkers.firstId = int(integer(need(sm, w + ".screen_markers", "first_id"), w + ".screen_markers.first_id", 0, 46));
    return s;
}

int64_t steadyNs() { return phoneNowNs(); }

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[size_t(std::lround(q * double(v.size() - 1)))];
}

int64_t unixNowS() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

} // namespace

// ---- the view -----------------------------------------------------------------------------------

RemoteViewSample remoteViewSample(const ViewFamily& f, const std::string& surfaceId, int64_t presentNs) {
    RemoteViewSample s;
    s.seq = f.frameSetNumber;
    s.presentNs = presentNs;
    s.surface = surfaceId;
    s.eye = f.eye.renderEyeWorldM;
    s.edgeDimDirection = f.eye.edgeDimDirection;
    s.edgeDimStrength = f.eye.edgeDimStrength;
    s.packId = f.packId;
    s.packVersion = f.packVersion;
    s.motionTimeNs = f.motionTimeNs;
    s.fade = f.fade;
    s.sceneTurnRad = f.sceneTurnRad;
    s.sceneTurnPivot = f.sceneTurnPivot;
    s.nodeTransforms = f.nodeTransforms;
    s.cues = f.cues;
    s.glows = f.glows;
    s.glassDropsOn = f.glassDropsOn;
    s.rainScale = f.rainScale;
    s.timecode = f.timecode;
    s.screenMarkers = f.screenMarkers;
    return s;
}

ViewFamily remoteViewFamily(const RemoteViewSample& s, const Screens& screens, uint64_t surfaceSetGeneration) {
    ViewFamily f;
    f.frameSetNumber = s.seq;
    f.eye.renderEyeWorldM = s.eye;
    f.eye.edgeDimDirection = s.edgeDimDirection;
    f.eye.edgeDimStrength = s.edgeDimStrength;
    f.packId = s.packId;
    f.packVersion = s.packVersion;
    f.motionTimeNs = s.motionTimeNs;
    f.fade = s.fade;
    f.sceneTurnRad = s.sceneTurnRad;
    f.sceneTurnPivot = s.sceneTurnPivot;
    f.nodeTransforms = s.nodeTransforms;
    f.cues = s.cues;
    f.glows = s.glows;
    f.glassDropsOn = s.glassDropsOn;
    f.rainScale = s.rainScale;
    f.timecode = s.timecode;
    f.screenMarkers = s.screenMarkers;
    f.drawSetCode = false;
    f.readback = false;
    f.surfaceSetGeneration = surfaceSetGeneration;
    const ViewPlan plan = planViews(screens, s.eye, ViewRule::stereo);
    for (const auto& t : plan.targets)
        if (t.id == s.surface) f.targets.push_back(t);
    for (const auto& e : plan.excluded)
        if (e.first == s.surface) f.excluded.push_back(e);
    return f;
}

std::string remoteViewJson(const RemoteViewSample& s) {
    std::ostringstream o;
    o << "{\"v\":1,\"type\":\"view\",\"seq\":" << s.seq << ",\"present_ns\":" << s.presentNs << ",\"surface\":" << quote(s.surface)
      << ",\"eye\":" << vec(s.eye) << ",\"edge_dim\":{\"direction\":" << vec(s.edgeDimDirection) << ",\"strength\":" << num(s.edgeDimStrength)
      << "},\"pack\":{\"id\":" << quote(s.packId) << ",\"version\":" << s.packVersion << "},\"motion_time_ns\":" << s.motionTimeNs
      << ",\"fade\":" << num(s.fade) << ",\"scene_turn\":{\"rad\":" << num(s.sceneTurnRad) << ",\"pivot\":" << vec(s.sceneTurnPivot) << "},\"nodes\":[";
    for (size_t i = 0; i < s.nodeTransforms.size(); ++i) {
        o << (i ? "," : "") << "{\"node\":" << quote(s.nodeTransforms[i].first) << ",\"m\":[";
        for (size_t k = 0; k < 16; ++k) o << (k ? "," : "") << num(s.nodeTransforms[i].second.m[k]);
        o << "]}";
    }
    o << "],\"cues\":[";
    for (size_t i = 0; i < s.cues.size(); ++i) o << (i ? "," : "") << "{\"id\":" << quote(s.cues[i].id) << ",\"start_ns\":" << s.cues[i].startNs << "}";
    o << "],\"glows\":[";
    for (size_t i = 0; i < s.glows.size(); ++i)
        o << (i ? "," : "") << "{\"source\":" << quote(s.glows[i].source) << ",\"node\":" << quote(s.glows[i].node) << ",\"add\":[" << num(s.glows[i].add[0]) << ","
          << num(s.glows[i].add[1]) << "," << num(s.glows[i].add[2]) << "]}";
    o << "],\"glass_drops\":" << (s.glassDropsOn ? "true" : "false") << ",\"rain_scale\":" << num(s.rainScale) << ",\"timecode\":" << s.timecode
      << ",\"screen_markers\":{\"enabled\":" << (s.screenMarkers.enabled ? "true" : "false") << ",\"size_m\":" << num(s.screenMarkers.sizeM)
      << ",\"inset_m\":" << num(s.screenMarkers.insetM) << ",\"seam_gap_m\":" << num(s.screenMarkers.seamGapM) << ",\"first_id\":" << s.screenMarkers.firstId
      << "}}";
    return o.str();
}

// ---- the other messages -----------------------------------------------------------------------------

RemoteMessage parseRemoteMessage(const std::string& raw) {
    std::string type;
    const Json m = parseMessage(raw, type);
    RemoteMessage out;
    if (type == "hello") {
        const std::string w = "hello";
        onlyKeys(m, w, {"v", "type", "surface", "device_token", "pairing_code", "device_name", "app_version", "pack", "screens_sha256", "output"});
        out.type = RemoteMessage::Type::hello;
        RemoteHello& h = out.hello;
        h.surface = text(need(m, w, "surface"), w + ".surface", 64);
        const Json* token = m.find("device_token");
        const Json* code = m.find("pairing_code");
        if (bool(token) == bool(code)) bad(w, "exactly one of device_token and pairing_code");
        if (token) h.deviceToken = hexText(*token, w + ".device_token", 64);
        if (code) h.pairingCode = hexText(*code, w + ".pairing_code", 32);
        h.deviceName = text(need(m, w, "device_name"), w + ".device_name", 64);
        h.appVersion = text(need(m, w, "app_version"), w + ".app_version", 32);
        const Json& pack = need(m, w, "pack");
        onlyKeys(pack, w + ".pack", {"id", "version", "sha256"});
        h.packId = text(need(pack, w + ".pack", "id"), w + ".pack.id", 128);
        h.packVersion = uint64_t(integer(need(pack, w + ".pack", "version"), w + ".pack.version", 0, kMaxNs));
        h.packSha256 = hexText(need(pack, w + ".pack", "sha256"), w + ".pack.sha256", 64);
        h.screensSha256 = hexText(need(m, w, "screens_sha256"), w + ".screens_sha256", 64);
        const Json& size = need(m, w, "output");
        if (!size.isArray() || size.items().size() != 2) bad(w + ".output", "must be [width, height]");
        h.width = int(integer(size.items()[0], w + ".output[0]", 1, 16384));
        h.height = int(integer(size.items()[1], w + ".output[1]", 1, 16384));
    } else if (type == "ping") {
        onlyKeys(m, "ping", {"v", "type", "seq", "t1"});
        out.type = RemoteMessage::Type::ping;
        out.ping.seq = uint64_t(integer(need(m, "ping", "seq"), "ping.seq", 0, kMaxNs));
        out.ping.t1 = integer(need(m, "ping", "t1"), "ping.t1", -kMaxNs, kMaxNs);
    } else if (type == "presented") {
        onlyKeys(m, "presented", {"v", "type", "seq", "missed", "late_ms", "render_ms"});
        out.type = RemoteMessage::Type::presented;
        out.presented.seq = uint64_t(integer(need(m, "presented", "seq"), "presented.seq", 0, kMaxNs));
        out.presented.missed = flag(need(m, "presented", "missed"), "presented.missed");
        out.presented.lateMs = real(need(m, "presented", "late_ms"), "presented.late_ms", -1e6, 1e6);
        out.presented.renderMs = real(need(m, "presented", "render_ms"), "presented.render_ms", 0, 1e6);
    } else throw PhoneProtocolError("unknown_type", "unknown message type " + type);
    return out;
}

std::string remoteHelloJson(const RemoteHello& h) {
    std::ostringstream o;
    o << "{\"v\":1,\"type\":\"hello\",\"surface\":" << quote(h.surface);
    if (!h.deviceToken.empty()) o << ",\"device_token\":" << quote(h.deviceToken);
    else o << ",\"pairing_code\":" << quote(h.pairingCode);
    o << ",\"device_name\":" << quote(h.deviceName) << ",\"app_version\":" << quote(h.appVersion) << ",\"pack\":{\"id\":" << quote(h.packId)
      << ",\"version\":" << h.packVersion << ",\"sha256\":" << quote(h.packSha256) << "},\"screens_sha256\":" << quote(h.screensSha256) << ",\"output\":["
      << h.width << "," << h.height << "]}";
    return o.str();
}

std::string remotePingJson(const RemotePing& p) {
    return "{\"v\":1,\"type\":\"ping\",\"seq\":" + std::to_string(p.seq) + ",\"t1\":" + std::to_string(p.t1) + "}";
}

std::string remotePresentedJson(const RemotePresented& p) {
    return "{\"v\":1,\"type\":\"presented\",\"seq\":" + std::to_string(p.seq) + ",\"missed\":" + (p.missed ? "true" : "false") + ",\"late_ms\":" +
           num(p.lateMs) + ",\"render_ms\":" + num(p.renderMs) + "}";
}

RemoteHostMessage parseRemoteHostMessage(const std::string& raw) {
    std::string type;
    const Json m = parseMessage(raw, type);
    RemoteHostMessage out;
    if (type == "welcome") {
        onlyKeys(m, "welcome", {"v", "type", "device_id", "device_token", "surface", "budget_ms"});
        out.type = RemoteHostMessage::Type::welcome;
        out.welcome.deviceId = text(need(m, "welcome", "device_id"), "welcome.device_id", 64);
        if (const Json* t = m.find("device_token")) out.welcome.deviceToken = hexText(*t, "welcome.device_token", 64);
        out.welcome.surface = text(need(m, "welcome", "surface"), "welcome.surface", 64);
        out.welcome.budgetMs = real(need(m, "welcome", "budget_ms"), "welcome.budget_ms", 0, 1000);
    } else if (type == "pong") {
        onlyKeys(m, "pong", {"v", "type", "seq", "t1", "t2", "t3"});
        out.type = RemoteHostMessage::Type::pong;
        out.pong.seq = uint64_t(integer(need(m, "pong", "seq"), "pong.seq", 0, kMaxNs));
        out.pong.t1 = integer(need(m, "pong", "t1"), "pong.t1", -kMaxNs, kMaxNs);
        out.pong.t2 = integer(need(m, "pong", "t2"), "pong.t2", -kMaxNs, kMaxNs);
        out.pong.t3 = integer(need(m, "pong", "t3"), "pong.t3", -kMaxNs, kMaxNs);
    } else if (type == "view") {
        out.type = RemoteHostMessage::Type::view;
        out.view = parseView(m);
    } else if (type == "notice") {
        onlyKeys(m, "notice", {"v", "type", "code", "text", "pack"});
        out.type = RemoteHostMessage::Type::notice;
        out.noticeCode = text(need(m, "notice", "code"), "notice.code", 64);
        out.noticeText = text(need(m, "notice", "text"), "notice.text", 512);
        if (const Json* p = m.find("pack")) {
            onlyKeys(*p, "notice.pack", {"id", "version", "sha256"});
            RemoteExpected e;
            e.packId = text(need(*p, "notice.pack", "id"), "notice.pack.id", 64);
            e.packVersion = uint64_t(integer(need(*p, "notice.pack", "version"), "notice.pack.version", 1, kMaxNs));
            e.packSha256 = hexText(need(*p, "notice.pack", "sha256"), "notice.pack.sha256", 64);
            out.noticePack = e;
        }
    } else if (type == "placement") {
        onlyKeys(m, "placement", {"v", "type", "revision", "surfaces"});
        out.type = RemoteHostMessage::Type::placement;
        out.placement.revision = uint64_t(integer(need(m, "placement", "revision"), "placement.revision", 0, kMaxNs));
        for (const auto& s : list(need(m, "placement", "surfaces"), "placement.surfaces", 16).items()) {
            onlyKeys(s, "placement.surfaces[]", {"id", "r", "t"});
            const auto r = numbers(need(s, "placement.surfaces[]", "r"), "placement.surfaces[].r", 9, -1.0000001, 1.0000001);
            const auto t = numbers(need(s, "placement.surfaces[]", "t"), "placement.surfaces[].t", 3, -1, 1); // a correction, not a placement
            portal::Mat4 matrix = portal::Mat4::identity();
            for (int row = 0; row < 3; ++row) {
                for (int col = 0; col < 3; ++col) matrix.m[size_t(col * 4 + row)] = r[size_t(row * 3 + col)];
                matrix.m[size_t(12 + row)] = t[size_t(row)];
            }
            SurfaceCorrection correction;
            correction.surfaceId = text(need(s, "placement.surfaces[]", "id"), "placement.surfaces[].id", 64);
            try {
                correction.correction = RigidTransform::fromMatrix(matrix);
            } catch (const std::exception& e) {
                bad("placement.surfaces[]", e.what());
            }
            out.placement.surfaces.push_back(correction);
        }
    } else throw PhoneProtocolError("unknown_type", "unknown message type " + type);
    return out;
}

std::string remoteWelcomeJson(const RemoteWelcome& w) {
    std::ostringstream o;
    o << "{\"v\":1,\"type\":\"welcome\",\"device_id\":" << quote(w.deviceId);
    if (!w.deviceToken.empty()) o << ",\"device_token\":" << quote(w.deviceToken); // once, right after pairing
    o << ",\"surface\":" << quote(w.surface) << ",\"budget_ms\":" << num(w.budgetMs) << "}";
    return o.str();
}

std::string remotePongJson(const RemotePong& p) {
    return "{\"v\":1,\"type\":\"pong\",\"seq\":" + std::to_string(p.seq) + ",\"t1\":" + std::to_string(p.t1) + ",\"t2\":" + std::to_string(p.t2) +
           ",\"t3\":" + std::to_string(p.t3) + "}";
}

std::string remotePlacementJson(const RemotePlacement& p) {
    std::ostringstream o;
    o << "{\"v\":1,\"type\":\"placement\",\"revision\":" << p.revision << ",\"surfaces\":[";
    for (size_t i = 0; i < p.surfaces.size(); ++i) {
        const RigidTransform& c = p.surfaces[i].correction;
        o << (i ? "," : "") << "{\"id\":" << quote(p.surfaces[i].surfaceId) << ",\"r\":[";
        for (size_t k = 0; k < 9; ++k) o << (k ? "," : "") << num(c.r[k]);
        o << "],\"t\":[" << num(c.t.x) << "," << num(c.t.y) << "," << num(c.t.z) << "]}";
    }
    o << "]}";
    return o.str();
}

std::string remoteCodeText(const std::string& code) {
    if (code == "pack_mismatch") return "このMacのパックがホストと違います。同じパックを写してください";
    if (code == "screens_mismatch") return "このMacの面の設定がホストと違います。同じファイルを写してください";
    if (code == "unknown_surface") return "その面は別のMacで描く面に入っていません（remote_surfaces.surfaces）";
    if (code == "unauthorized" || code == "revoked") return "このMacは登録されていません。ペアリングし直してください";
    if (code.rfind("pairing_", 0) == 0) return "ペアリングのコードが使えません。ホストで新しいコードを出してください";
    if (code == "busy") return "ほかのMacがつながっています";
    if (code == "closing") return "ホストが立体視モードを閉じました";
    if (code == "replaced") return "同じMacの新しい接続に替わりました";
    if (code == "idle") return "しばらく何も届かなかったので切りました";
    return "接続を閉じました（" + code + "）";
}

std::string remoteNoticeJson(const std::string& code, const RemoteExpected* pack) {
    std::string out = "{\"v\":1,\"type\":\"notice\",\"code\":" + quote(code) + ",\"text\":" + quote(remoteCodeText(code));
    if (pack && !pack->packId.empty())
        out += ",\"pack\":{\"id\":" + quote(pack->packId) + ",\"version\":" + std::to_string(pack->packVersion) + ",\"sha256\":" + quote(pack->packSha256) + "}";
    return out + "}";
}

// ---- the clock ----------------------------------------------------------------------------------------

void RemoteClock::add(int64_t t1, int64_t t2, int64_t t3, int64_t t4) {
    const int64_t rtt = (t4 - t1) - (t3 - t2);
    if (rtt < 0) return;
    samples_.push_back({((t2 - t1) + (t3 - t4)) / 2, rtt});
    while (samples_.size() > 16) samples_.pop_front();
    ++count_;
}

int64_t RemoteClock::offsetNs() const {
    if (samples_.empty()) return 0;
    return std::min_element(samples_.begin(), samples_.end(), [](const Sample& a, const Sample& b) { return a.rtt < b.rtt; })->offset;
}

int64_t RemoteClock::rttNs() const {
    if (samples_.empty()) return 0;
    return std::min_element(samples_.begin(), samples_.end(), [](const Sample& a, const Sample& b) { return a.rtt < b.rtt; })->rtt;
}

std::string remotePackSha256(const std::string& packDirectory) {
    std::vector<std::string> lines;
    for (const auto& e : fs::recursive_directory_iterator(packDirectory)) {
        if (!e.is_regular_file()) continue;
        const std::string relative = fs::relative(e.path(), packDirectory).generic_string();
        if (fs::path(relative).filename().string().rfind('.', 0) == 0) continue; // .DS_Store and the like
        lines.push_back(relative + "\t" + sha256File(e.path().string()) + "\n");
    }
    std::sort(lines.begin(), lines.end());
    std::string all;
    for (const auto& l : lines) all += l;
    return sha256Hex(all);
}

// ---- the host's listener ----------------------------------------------------------------------------

namespace {
int closeCodeFor(const std::string& code) {
    if (code.rfind("pairing_", 0) == 0) return kRemoteClosePairing;
    if (code == "unauthorized" || code == "revoked") return kRemoteCloseDeviceUnknown;
    if (code == "busy") return kRemoteCloseBusy;
    if (code == "pack_mismatch" || code == "screens_mismatch") return kRemoteCloseMismatch;
    return kRemoteCloseProtocol;
}

struct Connection {
    std::unique_ptr<PhoneStream> stream;
    std::unique_ptr<WebSocket> ws;
    std::mutex writeMutex;
    std::atomic<bool> closing{false};
    bool welcomed = false;
    std::string deviceId, deviceName, appVersion, surface;
    RemoteHello hello;
    std::deque<int64_t> recent;
    // The sender: the newest view not yet written, and the newest placement (before any view).
    std::mutex viewMutex;
    std::condition_variable viewReady;
    std::optional<std::string> pendingView, pendingPlacement;
    bool send(const std::string& text) {
        std::lock_guard<std::mutex> lock(writeMutex);
        return !closing && ws && ws->send(text, 500);
    }
    // Wakes the sender (under its mutex, so the wake-up cannot fall between its check and its wait).
    void wake() {
        { std::lock_guard<std::mutex> lock(viewMutex); }
        viewReady.notify_all();
    }
    // A notice (the remote reads it before the close frame, welcomed or not) and the close frame.
    void end(const std::string& code, int closeCode, const RemoteExpected* pack = nullptr) {
        {
            std::lock_guard<std::mutex> lock(writeMutex);
            if (ws && !closing) {
                if (!code.empty()) ws->send(remoteNoticeJson(code, pack), 200);
                ws->close(closeCode);
            }
            closing = true;
        }
        wake();
    }
    void finish() {
        if (!ws) return;
        const int64_t until = steadyNs() + 500'000'000;
        while (steadyNs() < until) {
            const WebSocket::Result r = ws->read(50, kRemoteMaxMessageBytes);
            if (r.kind == WebSocket::Read::error) break;
            if (r.kind == WebSocket::Read::closed && r.closeCode == 1006) break;
        }
    }
};
} // namespace

struct RemoteSurfaceGateway::Impl {
    RemoteSurfaceConfig config;
    PhoneStreamFactory factory;
    int listener = -1;
    std::string address;
    int boundPort = 0;
    std::string error;
    std::atomic<bool> stopping{false};
    std::thread acceptThread;
    mutable std::mutex mutex;
    PhoneDevices devices;
    PhonePairing pairing;
    RemoteExpected expected;
    std::optional<RemotePlacement> placement;
    std::shared_ptr<Connection> active;
    std::set<std::shared_ptr<Connection>> open;
    int unauthenticated = 0;
    std::list<std::pair<std::thread, std::shared_ptr<std::atomic<bool>>>> threads;
    RemoteSurfaceStatus counters;
    std::deque<double> lateMs, renderMs; // the last 600 reports

    Impl(RemoteSurfaceConfig c, PhoneStreamFactory f) : config(std::move(c)), factory(std::move(f)), devices(config.devicesPath) {}

    void reject(const std::string& reason) {
        std::lock_guard<std::mutex> lock(mutex);
        ++counters.rejected[reason];
        counters.lastClose = reason;
    }

    void acceptLoop() {
        while (!stopping) {
            pollfd p{listener, POLLIN, 0};
            if (::poll(&p, 1, 200) <= 0) continue;
            const int fd = ::accept(listener, nullptr, nullptr);
            if (fd < 0) continue;
            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
            std::lock_guard<std::mutex> lock(mutex);
            for (auto it = threads.begin(); it != threads.end();) {
                if (it->second->load()) {
                    it->first.join();
                    it = threads.erase(it);
                } else ++it;
            }
            if (unauthenticated >= 3 || stopping) {
                ::close(fd);
                ++counters.rejected["over_limit"];
                continue;
            }
            ++unauthenticated;
            ++counters.connections;
            auto done = std::make_shared<std::atomic<bool>>(false);
            threads.emplace_back(std::thread([this, fd, done] {
                serve(fd);
                done->store(true);
            }),
                                 done);
        }
    }

    // The surface, the pack and the screens (before anything is spent), then who the remote is.
    bool admit(Connection& c, const RemoteHello& h, std::string& code, std::string& newToken, std::optional<RemoteExpected>* tell = nullptr) {
        std::lock_guard<std::mutex> lock(mutex);
        if (std::find(config.surfaces.begin(), config.surfaces.end(), h.surface) == config.surfaces.end()) {
            code = "unknown_surface";
            return false;
        }
        if (!expected.packSha256.empty() && (h.packId != expected.packId || h.packVersion != expected.packVersion || h.packSha256 != expected.packSha256)) {
            code = "pack_mismatch";
            // A registered remote hears which pack to load (the stages change it); anyone else only the code.
            if (tell && !h.deviceToken.empty() && devices.findByToken(h.deviceToken)) *tell = expected;
            return false;
        }
        if (!expected.screensSha256.empty() && h.screensSha256 != expected.screensSha256) {
            code = "screens_mismatch";
            return false;
        }
        if (!h.deviceToken.empty()) {
            const PhoneDevice* d = devices.findByToken(h.deviceToken);
            if (!d) {
                code = "unauthorized";
                return false;
            }
            c.deviceId = d->id;
            c.deviceName = d->name;
        } else {
            const PhonePairing::Check check = pairing.check(h.pairingCode, steadyNs());
            if (check != PhonePairing::Check::ok) {
                code = toString(check);
                return false;
            }
            if (active) {
                code = "busy";
                return false;
            }
            pairing.redeem(h.pairingCode, steadyNs());
            auto [device, token] = devices.add(h.deviceName, unixNowS());
            c.deviceId = device.id;
            c.deviceName = device.name;
            newToken = token;
        }
        if (active && active->deviceId != c.deviceId) {
            code = "busy";
            return false;
        }
        devices.touch(c.deviceId, unixNowS());
        try {
            devices.save();
        } catch (const std::exception& e) {
            error = e.what();
        }
        return true;
    }

    void sender(std::shared_ptr<Connection> c) {
        while (true) {
            std::string text;
            bool isView = false;
            {
                std::unique_lock<std::mutex> lock(c->viewMutex);
                c->viewReady.wait(lock, [&] { return c->closing || c->pendingView || c->pendingPlacement; });
                if (c->closing) return;
                auto& next = c->pendingPlacement ? c->pendingPlacement : c->pendingView;
                isView = !c->pendingPlacement;
                text = std::move(*next);
                next.reset();
            }
            if (!c->send(text)) {
                c->end("", 1001);
                return;
            }
            if (!isView) continue;
            std::lock_guard<std::mutex> lock(mutex);
            ++counters.sent;
        }
    }

    void serve(int fd) {
        auto c = std::make_shared<Connection>();
        bool counted = true;
        auto leave = [&] {
            std::lock_guard<std::mutex> lock(mutex);
            if (counted) --unauthenticated;
            counted = false;
            open.erase(c);
        };
        std::string why;
        c->stream = factory(fd, why);
        if (!c->stream) {
            reject(why.empty() ? "tls_handshake" : why);
            leave();
            return;
        }
        c->ws = std::make_unique<WebSocket>(*c->stream, WebSocket::Role::server);
        {
            std::lock_guard<std::mutex> lock(mutex);
            open.insert(c);
            if (stopping) c->closing = true;
        }
        const int status = c->ws->acceptHandshake(int(config.helloTimeoutNs / 1'000'000), kRemotePath);
        if (status != 101) {
            reject("http_" + std::to_string(status));
            leave();
            return;
        }
        const int64_t helloDeadline = steadyNs() + config.helloTimeoutNs;
        bool haveHello = false;
        while (!haveHello && !c->closing && !stopping) {
            const int64_t left = helloDeadline - steadyNs();
            if (left <= 0) {
                reject("hello_timeout");
                c->end("", kRemoteCloseProtocol);
                c->finish();
                leave();
                return;
            }
            const WebSocket::Result r = c->ws->read(int(std::min<int64_t>(200, left / 1'000'000 + 1)), kRemoteMaxMessageBytes);
            if (r.kind == WebSocket::Read::timeout) continue;
            if (r.kind != WebSocket::Read::message) {
                reject(r.kind == WebSocket::Read::error ? r.error : "closed_before_hello");
                c->end("", kRemoteCloseProtocol);
                c->finish();
                leave();
                return;
            }
            try {
                const RemoteMessage m = parseRemoteMessage(r.text);
                if (m.type != RemoteMessage::Type::hello) throw PhoneProtocolError("bad_message", "hello expected first");
                c->hello = m.hello;
                haveHello = true;
            } catch (const PhoneProtocolError& e) {
                reject(e.code);
                c->end(e.code, kRemoteCloseProtocol);
                c->finish();
                leave();
                return;
            }
        }
        if (!haveHello) {
            c->end("closing", kRemoteCloseModeClosed);
            c->finish();
            leave();
            return;
        }
        std::string code, token;
        std::optional<RemoteExpected> tell;
        if (!admit(*c, c->hello, code, token, &tell)) {
            reject(code);
            c->end(code, closeCodeFor(code), tell ? &*tell : nullptr);
            c->finish();
            leave();
            return;
        }
        c->surface = c->hello.surface;
        c->appVersion = c->hello.appVersion;
        std::shared_ptr<Connection> replaced;
        {
            std::lock_guard<std::mutex> lock(mutex);
            --unauthenticated;
            counted = false;
            replaced = active;
            active = c;
            lateMs.clear();
            renderMs.clear();
        }
        if (replaced) replaced->end("replaced", 1000);
        RemoteWelcome w;
        w.deviceId = c->deviceId;
        w.deviceToken = token;
        w.surface = c->surface;
        w.budgetMs = config.budgetMs;
        c->send(remoteWelcomeJson(w));
        {
            std::lock_guard<std::mutex> lock(c->writeMutex);
            c->welcomed = true;
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (placement) {
                std::lock_guard<std::mutex> view(c->viewMutex);
                c->pendingPlacement = remotePlacementJson(*placement);
            }
        }
        std::thread send([this, c] { sender(c); });
        int64_t lastMessage = steadyNs();
        while (!c->closing && !stopping) {
            const WebSocket::Result r = c->ws->read(200, kRemoteMaxMessageBytes);
            const int64_t now = steadyNs();
            if (r.kind == WebSocket::Read::timeout) {
                if (now - lastMessage > config.idleTimeoutNs) {
                    reject("idle");
                    c->end("idle", 1001);
                }
                continue;
            }
            if (r.kind == WebSocket::Read::closed) break;
            if (r.kind == WebSocket::Read::error) {
                reject(r.error);
                c->end("", r.error == "read" ? 1001 : kRemoteCloseProtocol);
                break;
            }
            lastMessage = now;
            c->recent.push_back(now);
            while (!c->recent.empty() && now - c->recent.front() >= 1'000'000'000) c->recent.pop_front();
            if (c->recent.size() > size_t(kRemoteMaxMessagesPerSecond)) {
                reject("rate_limit");
                c->end("rate_limit", kRemoteCloseProtocol);
                break;
            }
            RemoteMessage m;
            try {
                m = parseRemoteMessage(r.text);
                if (m.type == RemoteMessage::Type::hello) throw PhoneProtocolError("bad_message", "hello only once");
            } catch (const PhoneProtocolError& e) {
                reject(e.code);
                c->end(e.code, kRemoteCloseProtocol);
                break;
            }
            if (m.type == RemoteMessage::Type::ping) {
                RemotePong p;
                p.seq = m.ping.seq;
                p.t1 = m.ping.t1;
                p.t2 = now;
                p.t3 = steadyNs();
                c->send(remotePongJson(p));
                std::lock_guard<std::mutex> lock(mutex);
                ++counters.pings;
            } else {
                std::lock_guard<std::mutex> lock(mutex);
                if (m.presented.missed) ++counters.missed;
                else {
                    ++counters.presented;
                    if (m.presented.lateMs > 1000.0 / 120) ++counters.late; // more than half a 60 Hz frame after T_N
                    lateMs.push_back(m.presented.lateMs);
                    renderMs.push_back(m.presented.renderMs);
                    while (lateMs.size() > 600) lateMs.pop_front();
                    while (renderMs.size() > 600) renderMs.pop_front();
                }
            }
        }
        if (stopping) c->end("closing", kRemoteCloseModeClosed);
        c->closing = true;
        c->wake();
        send.join();
        c->finish();
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (active == c) active.reset();
        }
        leave();
    }
};

RemoteSurfaceGateway::RemoteSurfaceGateway(RemoteSurfaceConfig config, PhoneStreamFactory factory)
    : impl_(std::make_unique<Impl>(std::move(config), std::move(factory))) {
    if (!impl_->factory) throw std::invalid_argument("remote surfaces need a stream factory");
    if (impl_->config.transport != "tls" && impl_->config.transport != "plain_loopback")
        throw std::invalid_argument("remote surface transport must be tls or plain_loopback");
    if (impl_->config.port < 0 || impl_->config.port > 65535) throw std::invalid_argument("remote surface port must be 0..65535");
}

RemoteSurfaceGateway::~RemoteSurfaceGateway() { stop(); }

void RemoteSurfaceGateway::start() {
    Impl& p = *impl_;
    if (p.listener >= 0) return;
    // Only the configured interface's own address: never 0.0.0.0, never another interface.
    const std::string address = interfaceAddress(p.config.interface);
    if (address.empty()) throw std::runtime_error("remote_surfaces.interface " + p.config.interface + " has no IPv4 address");
    if (p.config.transport == "plain_loopback" && !isLoopbackAddress(address))
        throw std::runtime_error("the plain transport is for tests on the loopback interface only");
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(uint16_t(p.config.port));
    inet_pton(AF_INET, address.c_str(), &sa.sin_addr);
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) throw std::runtime_error("remote surface listener: socket failed");
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    int yes = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0 || ::listen(fd, 4) != 0) {
        const std::string why = std::strerror(errno);
        ::close(fd);
        throw std::runtime_error("remote surface listener: cannot bind " + address + ":" + std::to_string(p.config.port) + " (" + why + ")");
    }
    socklen_t length = sizeof sa;
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&sa), &length);
    char bound[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &sa.sin_addr, bound, sizeof bound);
    p.listener = fd;
    p.address = bound;
    p.boundPort = ntohs(sa.sin_port);
    p.stopping = false;
    p.acceptThread = std::thread([&p] { p.acceptLoop(); });
}

void RemoteSurfaceGateway::stop() {
    Impl& p = *impl_;
    if (p.listener < 0) return;
    p.stopping = true;
    if (p.acceptThread.joinable()) p.acceptThread.join();
    ::close(p.listener);
    p.listener = -1;
    std::list<std::pair<std::thread, std::shared_ptr<std::atomic<bool>>>> threads;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        for (const auto& c : p.open) c->end("closing", kRemoteCloseModeClosed);
        threads.swap(p.threads);
    }
    for (auto& t : threads) t.first.join();
}

RemoteSurfaceStatus RemoteSurfaceGateway::status() const {
    const Impl& p = *impl_;
    std::lock_guard<std::mutex> lock(p.mutex);
    RemoteSurfaceStatus s = p.counters;
    s.listening = p.listener >= 0;
    s.address = p.address;
    s.port = p.boundPort ? p.boundPort : p.config.port;
    s.transport = p.config.transport;
    s.fingerprint = p.config.fingerprint;
    s.error = p.error;
    if (p.active) {
        s.connected = true;
        s.deviceId = p.active->deviceId;
        s.deviceName = p.active->deviceName;
        s.appVersion = p.active->appVersion;
        s.surface = p.active->surface;
    }
    s.lateP50Ms = percentile({p.lateMs.begin(), p.lateMs.end()}, 0.5);
    s.lateP95Ms = percentile({p.lateMs.begin(), p.lateMs.end()}, 0.95);
    s.renderP95Ms = percentile({p.renderMs.begin(), p.renderMs.end()}, 0.95);
    const int64_t now = steadyNs();
    s.pairingActive = p.pairing.active(now);
    s.pairingExpiresInS = s.pairingActive ? double(p.pairing.expiresNs() - now) * 1e-9 : 0;
    const std::vector<PhoneDevice> list = p.devices.list();
    s.devices = size_t(std::count_if(list.begin(), list.end(), [](const PhoneDevice& d) { return !d.revoked; }));
    return s;
}

RemotePairingInfo RemoteSurfaceGateway::issuePairing() {
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lock(p.mutex);
    if (p.listener < 0) throw std::runtime_error("the remote surface listener is not open");
    RemotePairingInfo info;
    info.code = p.pairing.issue(steadyNs(), p.config.pairingTtlNs);
    info.expiresNs = p.pairing.expiresNs();
    const int64_t expiresUnix = unixNowS() + (info.expiresNs - steadyNs()) / 1'000'000'000;
    info.text = "{\"madoverse\":\"remote-pairing\",\"v\":1,\"host\":" + quote(p.address) + ",\"port\":" + std::to_string(p.boundPort) +
                ",\"cert_sha256\":" + quote(p.config.fingerprint) + ",\"code\":" + quote(info.code) + ",\"expires_unix\":" + std::to_string(expiresUnix) +
                ",\"name\":" + quote(p.config.name) + "}";
    return info;
}

std::vector<PhoneDevice> RemoteSurfaceGateway::devices() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->devices.list();
}

bool RemoteSurfaceGateway::revoke(const std::string& id) {
    Impl& p = *impl_;
    std::shared_ptr<Connection> drop;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        if (!p.devices.revoke(id)) return false;
        p.devices.save();
        if (p.active && p.active->deviceId == id) drop = p.active;
    }
    if (drop) drop->end("revoked", kRemoteCloseDeviceUnknown);
    return true;
}

void RemoteSurfaceGateway::setExpected(const RemoteExpected& e) {
    Impl& p = *impl_;
    std::shared_ptr<Connection> drop;
    std::string code;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        p.expected = e;
        if (p.active) {
            const RemoteHello& h = p.active->hello;
            if (!e.packSha256.empty() && (h.packId != e.packId || h.packVersion != e.packVersion || h.packSha256 != e.packSha256)) code = "pack_mismatch";
            else if (!e.screensSha256.empty() && h.screensSha256 != e.screensSha256) code = "screens_mismatch";
            if (!code.empty()) {
                drop = p.active;
                ++p.counters.rejected[code];
                p.counters.lastClose = code;
            }
        }
    }
    if (drop) drop->end(code, kRemoteCloseMismatch, code == "pack_mismatch" ? &e : nullptr); // a welcomed remote is registered
}

bool RemoteSurfaceGateway::ready(const std::string& surfaceId) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->active && !impl_->active->closing && impl_->active->surface == surfaceId;
}

void RemoteSurfaceGateway::setPlacement(const RemotePlacement& placement) {
    std::shared_ptr<Connection> c;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->placement = placement;
        c = impl_->active;
    }
    if (!c || c->closing) return;
    {
        std::lock_guard<std::mutex> lock(c->viewMutex);
        c->pendingPlacement = remotePlacementJson(placement);
    }
    c->viewReady.notify_one();
}

void RemoteSurfaceGateway::sendView(const RemoteViewSample& view) {
    std::shared_ptr<Connection> c;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        c = impl_->active;
    }
    if (!c || c->closing || c->surface != view.surface) return;
    bool superseded = false;
    {
        std::lock_guard<std::mutex> lock(c->viewMutex);
        superseded = c->pendingView.has_value();
        c->pendingView = remoteViewJson(view);
    }
    c->viewReady.notify_one();
    if (superseded) {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        ++impl_->counters.superseded;
    }
}

// ---- the remote's side -------------------------------------------------------------------------------

RemotePairingText parseRemotePairingText(const std::string& raw) {
    Json m;
    try {
        m = Json::parse(raw, 8);
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("the pairing text is not JSON: ") + e.what());
    }
    try {
        onlyKeys(m, "pairing", {"madoverse", "v", "host", "port", "cert_sha256", "code", "expires_unix", "name"});
        if (text(need(m, "pairing", "madoverse"), "pairing.madoverse", 32) != "remote-pairing") bad("pairing.madoverse", "must be remote-pairing");
        integer(need(m, "pairing", "v"), "pairing.v", 1, 1);
        RemotePairingText p;
        p.host = text(need(m, "pairing", "host"), "pairing.host", 64);
        p.port = int(integer(need(m, "pairing", "port"), "pairing.port", 1, 65535));
        p.fingerprint = hexText(need(m, "pairing", "cert_sha256"), "pairing.cert_sha256", 64);
        p.code = hexText(need(m, "pairing", "code"), "pairing.code", 32);
        p.name = text(need(m, "pairing", "name"), "pairing.name", 64);
        integer(need(m, "pairing", "expires_unix"), "pairing.expires_unix", 0, kMaxNs);
        return p;
    } catch (const PhoneProtocolError& e) {
        throw std::runtime_error(std::string("the pairing text: ") + e.what());
    }
}

struct RemoteClient::Impl {
    std::unique_ptr<PhoneStream> stream;
    std::unique_ptr<WebSocket> ws;
    std::string host;
    std::thread reader;
    std::atomic<bool> stopping{false};
    mutable std::mutex mutex;
    std::condition_variable viewReady;
    std::optional<RemoteViewSample> view;
    std::optional<RemotePlacement> placement;
    std::optional<RemoteExpected> noticePack;
    uint64_t superseded = 0, pingSeq = 0;
    std::map<uint64_t, int64_t> pings; // seq -> t1
    RemoteClock clock;
    bool closed = false;
    int closeCode = 0;
    std::string notice;

    void sendPing() {
        RemotePing p;
        {
            std::lock_guard<std::mutex> lock(mutex);
            p.seq = ++pingSeq;
            p.t1 = steadyNs();
            pings[p.seq] = p.t1;
            while (pings.size() > 16) pings.erase(pings.begin());
        }
        ws->send(remotePingJson(p), 200);
    }

    void handle(const RemoteHostMessage& m, int64_t now) {
        std::lock_guard<std::mutex> lock(mutex);
        if (m.type == RemoteHostMessage::Type::view) {
            if (view) ++superseded;
            view = m.view;
            viewReady.notify_one();
        } else if (m.type == RemoteHostMessage::Type::pong) {
            const auto it = pings.find(m.pong.seq);
            if (it != pings.end() && it->second == m.pong.t1) {
                clock.add(m.pong.t1, m.pong.t2, m.pong.t3, now);
                pings.erase(it);
            }
        } else if (m.type == RemoteHostMessage::Type::notice) {
            notice = m.noticeCode;
            if (m.noticePack) noticePack = m.noticePack;
        }
        else if (m.type == RemoteHostMessage::Type::placement) placement = m.placement;
    }

    // The host closed (or the connection ended): answer the close frame and end the connection, so the
    // host's side finishes at once.
    void markClosed(int code) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            closed = true;
            if (!closeCode) closeCode = code;
            viewReady.notify_all();
        }
        ws->close(1000);
        stream->shutdown();
    }

    void readLoop() {
        int64_t nextPing = steadyNs() + 1'000'000'000;
        while (!stopping) {
            const WebSocket::Result r = ws->read(20, kRemoteMaxMessageBytes);
            const int64_t now = steadyNs();
            if (r.kind == WebSocket::Read::closed) {
                markClosed(r.closeCode);
                return;
            }
            if (r.kind == WebSocket::Read::error) {
                markClosed(1006);
                return;
            }
            if (r.kind == WebSocket::Read::message) {
                try {
                    handle(parseRemoteHostMessage(r.text), now);
                } catch (const PhoneProtocolError&) {
                    ws->close(kRemoteCloseProtocol);
                    markClosed(kRemoteCloseProtocol);
                    return;
                }
            }
            if (now >= nextPing) {
                sendPing();
                nextPing = now + 1'000'000'000;
            }
        }
    }
};

RemoteClient::RemoteClient(std::unique_ptr<PhoneStream> stream, std::string host) : impl_(std::make_unique<Impl>()) {
    if (!stream) throw std::invalid_argument("remote client needs a stream");
    impl_->stream = std::move(stream);
    impl_->ws = std::make_unique<WebSocket>(*impl_->stream, WebSocket::Role::client);
    impl_->host = std::move(host);
}

RemoteClient::~RemoteClient() { close(); }

std::optional<RemoteWelcome> RemoteClient::hello(const RemoteHello& hello, int timeoutMs) {
    Impl& p = *impl_;
    if (!p.ws->clientHandshake(p.host, kRemotePath, timeoutMs)) {
        p.markClosed(1006);
        return std::nullopt;
    }
    if (!p.ws->send(remoteHelloJson(hello), timeoutMs)) {
        p.markClosed(1006);
        return std::nullopt;
    }
    const int64_t deadline = steadyNs() + int64_t(timeoutMs) * 1'000'000;
    while (steadyNs() < deadline) {
        const WebSocket::Result r = p.ws->read(int(std::max<int64_t>(1, (deadline - steadyNs()) / 1'000'000)), kRemoteMaxMessageBytes);
        if (r.kind == WebSocket::Read::timeout) continue;
        if (r.kind != WebSocket::Read::message) {
            p.markClosed(r.kind == WebSocket::Read::closed ? r.closeCode : 1006);
            return std::nullopt;
        }
        try {
            const RemoteHostMessage m = parseRemoteHostMessage(r.text);
            if (m.type == RemoteHostMessage::Type::welcome) return m.welcome;
            p.handle(m, steadyNs());
        } catch (const PhoneProtocolError&) {
            p.ws->close(kRemoteCloseProtocol);
            p.markClosed(kRemoteCloseProtocol);
            return std::nullopt;
        }
    }
    return std::nullopt;
}

void RemoteClient::start() {
    Impl& p = *impl_;
    if (p.reader.joinable()) return;
    for (int i = 0; i < 3; ++i) p.sendPing();
    p.reader = std::thread([&p] { p.readLoop(); });
}

std::optional<RemoteViewSample> RemoteClient::takeView(int timeoutMs) {
    Impl& p = *impl_;
    std::unique_lock<std::mutex> lock(p.mutex);
    p.viewReady.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return p.view.has_value() || p.closed; });
    if (!p.view) return std::nullopt;
    std::optional<RemoteViewSample> out = std::move(p.view);
    p.view.reset();
    return out;
}

std::optional<RemoteExpected> RemoteClient::noticePack() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->noticePack;
}

std::optional<RemotePlacement> RemoteClient::takePlacement() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::optional<RemotePlacement> out = std::move(impl_->placement);
    impl_->placement.reset();
    return out;
}

bool RemoteClient::sendPresented(const RemotePresented& presented) { return !closed() && impl_->ws->send(remotePresentedJson(presented), 200); }

bool RemoteClient::closed() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->closed;
}

int RemoteClient::closeCode() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->closeCode;
}

std::string RemoteClient::notice() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->notice;
}

RemoteClock RemoteClient::clock() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->clock;
}

int64_t RemoteClient::localNs(int64_t hostNs) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return hostNs - impl_->clock.offsetNs();
}

uint64_t RemoteClient::superseded() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->superseded;
}

void RemoteClient::close() {
    Impl& p = *impl_;
    if (p.stopping.exchange(true)) return;
    if (p.reader.joinable()) {
        if (!closed()) p.ws->close(1000);
        p.reader.join();
    } else if (!closed()) p.ws->close(1000);
    p.stream->shutdown();
}

} // namespace madoverse
