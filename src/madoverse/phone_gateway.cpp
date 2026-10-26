// The stereo mode's phone listener (SPEC 13.6; phone_gateway.hpp, docs/madoverse/phone-protocol.md).
#include "madoverse/phone_gateway.hpp"

#include "madoverse/json.hpp"

// MADOVERSE_NO_FFMPEG: the remote renderer for another Mac (remote_surface.hpp) uses the streams and the
// WebSocket without FFmpeg: SHA with CommonCrypto, base64 here.
#if defined(MADOVERSE_NO_FFMPEG)
#include <CommonCrypto/CommonDigest.h>
#else
extern "C" {
#include <libavutil/base64.h>
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}
#endif

#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <stdlib.h> // arc4random_buf
#else
#include <sys/random.h>
#endif

#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0 // macOS: FD_CLOEXEC is set with fcntl after socket()
#endif

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <list>
#include <set>
#include <sstream>
#include <thread>

namespace madoverse {
namespace {

// ---- small helpers ----------------------------------------------------------------------------
std::string hex(const uint8_t* data, size_t size) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < size; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}

void randomBytes(uint8_t* out, size_t size) {
#if defined(__APPLE__)
    arc4random_buf(out, size);
#else
    size_t done = 0;
    while (done < size) {
        const ssize_t got = getrandom(out + done, size - done, 0);
        if (got < 0) {
            if (errno == EINTR) continue;
            throw std::runtime_error("getrandom failed");
        }
        done += size_t(got);
    }
#endif
}

#if defined(MADOVERSE_NO_FFMPEG)
std::string digest(const std::string& data, int bits) {
    uint8_t out[32];
    if (bits == 160) CC_SHA1(data.data(), CC_LONG(data.size()), out);
    else CC_SHA256(data.data(), CC_LONG(data.size()), out);
    return std::string(reinterpret_cast<const char*>(out), size_t(bits / 8));
}

constexpr const char* kBase64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string base64(const std::string& data) {
    std::string out;
    for (size_t i = 0; i < data.size(); i += 3) {
        const uint32_t n = uint32_t(uint8_t(data[i])) << 16 | (i + 1 < data.size() ? uint32_t(uint8_t(data[i + 1])) << 8 : 0) |
                           (i + 2 < data.size() ? uint32_t(uint8_t(data[i + 2])) : 0);
        out += kBase64[n >> 18 & 63];
        out += kBase64[n >> 12 & 63];
        out += i + 1 < data.size() ? kBase64[n >> 6 & 63] : '=';
        out += i + 2 < data.size() ? kBase64[n & 63] : '=';
    }
    return out;
}
// The decoded length, or -1 when text is not base64 (as av_base64_decode answers).
int base64Decode(uint8_t* out, const char* text, int capacity) {
    const std::string s(text);
    if (s.size() % 4) return -1;
    int length = 0;
    for (size_t i = 0; i < s.size(); i += 4) {
        uint32_t n = 0;
        int pad = 0;
        for (size_t k = 0; k < 4; ++k) {
            const char c = s[i + k];
            const char* at = c ? std::strchr(kBase64, c) : nullptr;
            if (c == '=' && i + 4 == s.size() && k >= 2) {
                ++pad;
                n <<= 6;
            } else if (at && !pad) n = n << 6 | uint32_t(at - kBase64);
            else return -1;
        }
        for (int k = 0; k < 3 - pad; ++k) {
            if (length >= capacity) return -1;
            out[length++] = uint8_t(n >> (16 - 8 * k));
        }
    }
    return length;
}
#else
int base64Decode(uint8_t* out, const char* text, int capacity) { return av_base64_decode(out, text, capacity); }

std::string digest(const std::string& data, int bits) {
    struct AVSHA* sha = av_sha_alloc();
    if (!sha) throw std::bad_alloc();
    av_sha_init(sha, bits);
    av_sha_update(sha, reinterpret_cast<const uint8_t*>(data.data()), data.size());
    uint8_t out[32];
    av_sha_final(sha, out);
    av_free(sha);
    return std::string(reinterpret_cast<const char*>(out), size_t(bits / 8));
}

std::string base64(const std::string& data) {
    std::string out(AV_BASE64_SIZE(data.size()), '\0');
    av_base64_encode(out.data(), int(out.size()), reinterpret_cast<const uint8_t*>(data.data()), int(data.size()));
    out.resize(std::strlen(out.c_str()));
    return out;
}
#endif

std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out += '\\', out += char(c);
        else if (c < 0x20) {
            char buffer[8];
            std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
            out += buffer;
        } else out += char(c);
    }
    return out + "\"";
}
std::string num(double v, int precision = 10) {
    if (!std::isfinite(v)) return "null";
    std::ostringstream o;
    o << std::setprecision(precision) << v;
    return o.str();
}
std::string fixed3(double v) {
    if (!std::isfinite(v)) return "null";
    std::ostringstream o;
    o << std::fixed << std::setprecision(3) << v;
    std::string s = o.str();
    while (s.size() > 1 && s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    return s;
}

int64_t unixNowS() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// ---- strict JSON reading ----------------------------------------------------------------------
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
std::string text(const Json& v, const std::string& where, size_t maxLength) {
    if (!v.isString()) bad(where, "must be a string");
    if (v.string().size() > maxLength) bad(where, "too long");
    for (unsigned char c : v.string())
        if (c < 0x20) bad(where, "control characters");
    return v.string();
}
std::string hexText(const Json& v, const std::string& where, size_t length) {
    const std::string s = text(v, where, length);
    if (s.size() != length || s.find_first_not_of("0123456789abcdef") != std::string::npos) bad(where, "must be " + std::to_string(length) + " lower-case hex digits");
    return s;
}
void size2(const Json& v, const std::string& where, int& w, int& h, int* orientation = nullptr) {
    if (orientation) {
        onlyKeys(v, where, {"width", "height", "orientation_deg"});
        *orientation = int(integer(need(v, where, "orientation_deg"), where + ".orientation_deg", 0, 270));
        if (*orientation % 90 != 0) bad(where + ".orientation_deg", "0, 90, 180 or 270");
    } else onlyKeys(v, where, {"width", "height"});
    w = int(integer(need(v, where, "width"), where + ".width", 16, 16384));
    h = int(integer(need(v, where, "height"), where + ".height", 16, 16384));
}

constexpr int64_t kMaxNs = int64_t(1) << 62;

} // namespace

// ---- helpers (public) -------------------------------------------------------------------------
std::string randomHex(size_t bytes) {
    std::vector<uint8_t> b(bytes);
    randomBytes(b.data(), b.size());
    return hex(b.data(), b.size());
}

std::string sha256Hex(const std::string& data) {
    const std::string d = digest(data, 256);
    return hex(reinterpret_cast<const uint8_t*>(d.data()), d.size());
}

std::string websocketAccept(const std::string& key) { return base64(digest(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", 160)); }

bool constantTimeEqual(const std::string& a, const std::string& b) {
    unsigned char diff = a.size() == b.size() ? 0 : 1;
    const size_t n = std::max(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) diff |= (i < a.size() ? a[i] : 0) ^ (i < b.size() ? b[i] : 0);
    return diff == 0;
}

std::string interfaceAddress(const std::string& name) {
    ifaddrs* list = nullptr;
    if (name.empty() || getifaddrs(&list) != 0) return {};
    std::string out;
    for (ifaddrs* i = list; i && out.empty(); i = i->ifa_next)
        if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && name == i->ifa_name) {
            char buffer[INET_ADDRSTRLEN] = {};
            inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr, buffer, sizeof buffer);
            out = buffer;
        }
    freeifaddrs(list);
    return out;
}

bool isLoopbackAddress(const std::string& address) { return address.rfind("127.", 0) == 0; }

int64_t phoneNowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---- messages ---------------------------------------------------------------------------------
PhoneMessage parsePhoneMessage(const std::string& raw) {
    if (raw.size() > kPhoneMaxMessageBytes) throw PhoneProtocolError("too_large", "message over 4 KiB");
    Json j;
    try {
        j = Json::parse(raw, 8);
    } catch (const JsonError& e) {
        throw PhoneProtocolError("bad_json", e.what());
    }
    if (!j.isObject()) throw PhoneProtocolError("bad_json", "a message is a JSON object");
    const Json* v = j.find("v");
    if (!v || !v->isNumber() || v->numberText() != std::to_string(kPhoneProtocolVersion))
        throw PhoneProtocolError("bad_version", "v must be " + std::to_string(kPhoneProtocolVersion));
    const Json* type = j.find("type");
    if (!type || !type->isString()) throw PhoneProtocolError("bad_message", "type missing");
    PhoneMessage m;
    const std::string& t = type->string();
    if (t == "hello") {
        m.type = PhoneMessage::Type::hello;
        onlyKeys(j, "hello", {"v", "type", "device_token", "pairing_code", "device_name", "app_version", "camera", "dictionary"});
        PhoneHello& h = m.hello;
        const Json* token = j.find("device_token");
        const Json* code = j.find("pairing_code");
        if (bool(token) == bool(code)) bad("hello", "exactly one of device_token and pairing_code");
        if (token) h.deviceToken = hexText(*token, "hello.device_token", 64);
        if (code) h.pairingCode = hexText(*code, "hello.pairing_code", 32);
        if (const Json* n = j.find("device_name")) h.deviceName = text(*n, "hello.device_name", 64);
        h.appVersion = text(need(j, "hello", "app_version"), "hello.app_version", 32);
        size2(need(j, "hello", "camera"), "hello.camera", h.cameraWidth, h.cameraHeight);
        h.dictionary = text(need(j, "hello", "dictionary"), "hello.dictionary", 32);
        return m;
    }
    if (t == "markers") {
        m.type = PhoneMessage::Type::markers;
        onlyKeys(j, "markers", {"v", "type", "seq", "t_capture_ns", "image", "intrinsics", "distortion", "markers"});
        PhoneMarkersFrame& f = m.markers;
        f.seq = uint64_t(integer(need(j, "markers", "seq"), "markers.seq", 0, kMaxNs));
        f.capturePhoneNs = integer(need(j, "markers", "t_capture_ns"), "markers.t_capture_ns", 0, kMaxNs);
        CameraIntrinsics& k = f.intrinsics;
        size2(need(j, "markers", "image"), "markers.image", k.width, k.height, &f.orientationDeg);
        const Json& in = need(j, "markers", "intrinsics");
        onlyKeys(in, "markers.intrinsics", {"fx", "fy", "cx", "cy"});
        k.fx = real(need(in, "markers.intrinsics", "fx"), "markers.intrinsics.fx", 1, 1e5);
        k.fy = real(need(in, "markers.intrinsics", "fy"), "markers.intrinsics.fy", 1, 1e5);
        k.cx = real(need(in, "markers.intrinsics", "cx"), "markers.intrinsics.cx", 0, k.width);
        k.cy = real(need(in, "markers.intrinsics", "cy"), "markers.intrinsics.cy", 0, k.height);
        if (const Json* d = j.find("distortion")) {
            if (!d->isArray()) bad("markers.distortion", "must be an array");
            const size_t n = d->items().size();
            if (n != 0 && n != 4 && n != 5 && n != 8) bad("markers.distortion", "0, 4, 5 or 8 coefficients");
            for (size_t i = 0; i < n; ++i) k.distortion.push_back(real(d->items()[i], "markers.distortion", -100, 100));
        }
        try {
            validateIntrinsics(k);
        } catch (const std::exception& e) {
            bad("markers.intrinsics", e.what());
        }
        const Json& list = need(j, "markers", "markers");
        if (!list.isArray()) bad("markers.markers", "must be an array");
        if (list.items().size() > kPhoneMaxMarkers) bad("markers.markers", "at most 24 markers");
        const double limit = 4.0 * std::max(k.width, k.height);
        for (size_t i = 0; i < list.items().size(); ++i) {
            const std::string where = "markers.markers[" + std::to_string(i) + "]";
            const Json& item = list.items()[i];
            onlyKeys(item, where, {"id", "corners"});
            MarkerDetection d;
            d.id = int(integer(need(item, where, "id"), where + ".id", 0, 1023));
            const Json& corners = need(item, where, "corners");
            if (!corners.isArray() || corners.items().size() != 4) bad(where + ".corners", "four corners");
            for (size_t c = 0; c < 4; ++c) {
                const Json& p = corners.items()[c];
                if (!p.isArray() || p.items().size() != 2) bad(where + ".corners", "[x, y] pairs");
                d.corners[c] = {real(p.items()[0], where + ".corners", -limit, limit), real(p.items()[1], where + ".corners", -limit, limit)};
            }
            f.markers.push_back(d);
        }
        return m;
    }
    if (t == "ping") {
        m.type = PhoneMessage::Type::ping;
        onlyKeys(j, "ping", {"v", "type", "seq", "t_phone_ns", "last_pong"});
        m.ping.seq = uint64_t(integer(need(j, "ping", "seq"), "ping.seq", 0, kMaxNs));
        m.ping.phoneNs = integer(need(j, "ping", "t_phone_ns"), "ping.t_phone_ns", 0, kMaxNs);
        if (const Json* last = j.find("last_pong")) {
            onlyKeys(*last, "ping.last_pong", {"seq", "t_phone_rx_ns"});
            m.ping.haveLast = true;
            m.ping.lastSeq = uint64_t(integer(need(*last, "ping.last_pong", "seq"), "ping.last_pong.seq", 0, kMaxNs));
            m.ping.lastPhoneRxNs = integer(need(*last, "ping.last_pong", "t_phone_rx_ns"), "ping.last_pong.t_phone_rx_ns", 0, kMaxNs);
        }
        return m;
    }
    if (t == "shoot") {
        m.type = PhoneMessage::Type::shoot;
        onlyKeys(j, "shoot", {"v", "type", "seq", "t_phone_ns"});
        m.shoot.seq = uint64_t(integer(need(j, "shoot", "seq"), "shoot.seq", 0, kMaxNs));
        m.shoot.phoneNs = integer(need(j, "shoot", "t_phone_ns"), "shoot.t_phone_ns", 0, kMaxNs);
        return m;
    }
    throw PhoneProtocolError("unknown_type", "unknown type " + t.substr(0, 32));
}

std::string phoneShootJson(const PhoneShoot& s) {
    return "{\"v\":1,\"type\":\"shoot\",\"seq\":" + std::to_string(s.seq) + ",\"t_phone_ns\":" + std::to_string(s.phoneNs) + "}";
}

std::string phoneShotJson(uint64_t seq, const std::string& figureId) {
    std::string out = "{\"v\":1,\"type\":\"shot\",\"seq\":" + std::to_string(seq) + ",\"hit\":" + (figureId.empty() ? "false" : "true");
    if (!figureId.empty()) out += ",\"figure_id\":" + quote(figureId);
    return out + "}";
}

std::string phoneHelloJson(const PhoneHello& h) {
    std::ostringstream o;
    o << "{\"v\":1,\"type\":\"hello\",";
    if (!h.deviceToken.empty()) o << "\"device_token\":" << quote(h.deviceToken) << ',';
    if (!h.pairingCode.empty()) o << "\"pairing_code\":" << quote(h.pairingCode) << ',';
    if (!h.deviceName.empty()) o << "\"device_name\":" << quote(h.deviceName) << ',';
    o << "\"app_version\":" << quote(h.appVersion) << ",\"camera\":{\"width\":" << h.cameraWidth << ",\"height\":" << h.cameraHeight
      << "},\"dictionary\":" << quote(h.dictionary) << '}';
    return o.str();
}

std::string phoneMarkersJson(const PhoneMarkersFrame& f) {
    const CameraIntrinsics& k = f.intrinsics;
    std::ostringstream o;
    o << "{\"v\":1,\"type\":\"markers\",\"seq\":" << f.seq << ",\"t_capture_ns\":" << f.capturePhoneNs << ",\"image\":{\"width\":" << k.width
      << ",\"height\":" << k.height << ",\"orientation_deg\":" << f.orientationDeg << "},\"intrinsics\":{\"fx\":" << num(k.fx) << ",\"fy\":" << num(k.fy) << ",\"cx\":" << num(k.cx)
      << ",\"cy\":" << num(k.cy) << '}';
    if (!k.distortion.empty()) {
        o << ",\"distortion\":[";
        for (size_t i = 0; i < k.distortion.size(); ++i) o << (i ? "," : "") << num(k.distortion[i]);
        o << ']';
    }
    o << ",\"markers\":[";
    for (size_t i = 0; i < f.markers.size(); ++i) {
        o << (i ? "," : "") << "{\"id\":" << f.markers[i].id << ",\"corners\":[";
        for (size_t c = 0; c < 4; ++c) o << (c ? "," : "") << '[' << fixed3(f.markers[i].corners[c].x) << ',' << fixed3(f.markers[i].corners[c].y) << ']';
        o << "]}";
    }
    o << "]}";
    return o.str();
}

std::string phonePingJson(const PhonePing& p) {
    std::ostringstream o;
    o << "{\"v\":1,\"type\":\"ping\",\"seq\":" << p.seq << ",\"t_phone_ns\":" << p.phoneNs;
    if (p.haveLast) o << ",\"last_pong\":{\"seq\":" << p.lastSeq << ",\"t_phone_rx_ns\":" << p.lastPhoneRxNs << '}';
    o << '}';
    return o.str();
}

std::string phonePoseStatusJson(const PhonePoseStatus& s) {
    std::ostringstream o;
    o << "{\"v\":1,\"type\":\"pose_status\",\"seq\":" << s.seq << ",\"state\":" << quote(s.state) << ",\"ok\":" << (s.ok ? "true" : "false")
      << ",\"reason\":" << quote(s.reason) << ",\"hold_reason\":" << quote(s.holdReason) << ",\"markers_seen\":" << s.markersSeen
      << ",\"markers_used\":" << s.markersUsed;
    if (s.havePose) o << ",\"rms_px\":" << num(s.rmsPx, 4) << ",\"max_px\":" << num(s.maxPx, 4);
    o << '}';
    return o.str();
}

PhonePoseStatus phonePoseStatus(const PhoneEyeStatus& e) {
    PhonePoseStatus p;
    p.seq = e.lastSeq;
    const bool outside = e.state == "outside_eyebox";
    p.state = outside || e.state == "phone_disconnected" ? "tracking" : e.state;
    if (e.state == "phone_disconnected") p.state = "phone_stale";
    p.ok = e.lastOk && !outside;
    p.reason = outside ? "out_of_range" : e.lastOk ? "" : e.lastReason;
    p.holdReason = outside ? "" : e.reason;
    p.markersSeen = e.markersSeen;
    p.markersUsed = e.markersUsed;
    p.havePose = e.lastOk;
    p.rmsPx = e.rmsPx;
    p.maxPx = e.maxPx;
    return p;
}

std::string phoneCodeText(const std::string& code) {
    static const std::map<std::string, std::string> texts{
        {"phone_lost", "箱のまわりの印をスマートフォンで映してください"},
        {"out_of_range", "箱から少し離して、外から画面を覗いてください"},
        {"calibrating", "画面の置き方を測っています。少し離れて、両方の画面の4つの角の印がすべて写るように、スマートフォンをゆっくり動かしてください"},
        {"calibrated", "画面の置き方を合わせました"},
        {"calibration_failed", "画面の置き方を測れませんでした（両方の画面の印が十分に写りませんでした）。前の置き方のまま続けます"},
        {"unauthorized", "このスマートフォンは登録されていません。画面のQRコードでペアリングしてください"},
        {"pairing_expired", "ペアリングコードの期限が切れました。新しいQRコードを読み取ってください"},
        {"pairing_used", "このペアリングコードは使用済みです。新しいQRコードを読み取ってください"},
        {"pairing_wrong", "ペアリングコードが違います。画面のQRコードを読み取ってください"},
        {"pairing_none", "ペアリングの受付をしていません。Madoverseのメニューでペアリングを始めてください"},
        {"busy", "ほかのスマートフォンが接続しています"},
        {"replaced", "同じスマートフォンの新しい接続に切り替えました"},
        {"revoked", "このスマートフォンの登録は取り消されました"},
        {"idle", "通信が途切れたので切断しました"},
        {"closing", "Madoverseが待受を閉じました"},
        {"rate_limit", "メッセージが多すぎます（1秒に120件まで）"},
        {"too_large", "メッセージが大きすぎます（4 KiBまで）"},
    };
    const auto it = texts.find(code);
    return it != texts.end() ? it->second : "メッセージを受け付けられません（" + code + "）";
}

std::string phoneNoticeJson(const std::string& code, const std::string& textValue) {
    return "{\"v\":1,\"type\":\"notice\",\"code\":" + quote(code) + ",\"text\":" + quote(textValue) + "}";
}

// ---- devices ----------------------------------------------------------------------------------
PhoneDevices::PhoneDevices(std::string path) : path_(std::move(path)) {
    std::ifstream in(path_);
    if (!in) return;
    std::stringstream buffer;
    buffer << in.rdbuf();
    const Json j = Json::parse(buffer.str());
    auto fail = [&](const std::string& what) { throw std::runtime_error("phone devices " + path_ + ": " + what); };
    if (!j.isObject() || !j.find("schema_version") || j.find("schema_version")->numberText() != "1" || !j.find("devices") ||
        !j.find("devices")->isArray())
        fail("schema_version 1 with a devices list expected");
    for (const auto& [key, value] : j.members())
        if (key != "schema_version" && key != "devices") fail("unknown key " + key);
    std::set<std::string> ids;
    for (const Json& d : j.find("devices")->items()) {
        PhoneDevice p;
        try {
            onlyKeys(d, "device", {"id", "name", "token_sha256", "registered_unix_s", "last_connected_unix_s", "revoked"});
            p.id = hexText(need(d, "device", "id"), "device.id", 16);
            p.name = text(need(d, "device", "name"), "device.name", 64);
            p.tokenSha256 = hexText(need(d, "device", "token_sha256"), "device.token_sha256", 64);
            p.registeredUnixS = integer(need(d, "device", "registered_unix_s"), "device.registered_unix_s", 0, kMaxNs);
            p.lastConnectedUnixS = integer(need(d, "device", "last_connected_unix_s"), "device.last_connected_unix_s", 0, kMaxNs);
            const Json& r = need(d, "device", "revoked");
            if (!r.isBool()) bad("device.revoked", "must be true or false");
            p.revoked = r.boolean();
        } catch (const PhoneProtocolError& e) {
            fail(e.what());
        }
        if (!ids.insert(p.id).second) fail("duplicate id " + p.id);
        devices_.push_back(p);
    }
}

const PhoneDevice* PhoneDevices::findByToken(const std::string& token) const {
    const std::string hash = sha256Hex(token);
    const PhoneDevice* found = nullptr;
    for (const PhoneDevice& d : devices_) // every entry is compared: the time does not depend on which matched
        if (constantTimeEqual(d.tokenSha256, hash) && !d.revoked) found = &d;
    return found;
}

std::pair<PhoneDevice, std::string> PhoneDevices::add(const std::string& name, int64_t nowUnixS) {
    PhoneDevice d;
    do d.id = randomHex(8);
    while (std::any_of(devices_.begin(), devices_.end(), [&](const PhoneDevice& e) { return e.id == d.id; }));
    const std::string token = randomHex(32);
    d.name = name.empty() ? "phone" : name;
    d.tokenSha256 = sha256Hex(token);
    d.registeredUnixS = d.lastConnectedUnixS = nowUnixS;
    devices_.push_back(d);
    return {d, token};
}

bool PhoneDevices::revoke(const std::string& id) {
    for (PhoneDevice& d : devices_)
        if (d.id == id && !d.revoked) {
            d.revoked = true;
            return true;
        }
    return false;
}

void PhoneDevices::touch(const std::string& id, int64_t nowUnixS) {
    for (PhoneDevice& d : devices_)
        if (d.id == id) d.lastConnectedUnixS = nowUnixS;
}

void PhoneDevices::save() const {
    namespace fs = std::filesystem;
    const fs::path file(path_), directory = file.parent_path().empty() ? fs::path(".") : file.parent_path();
    fs::create_directories(directory);
    ::chmod(directory.c_str(), 0700);
    std::ostringstream o;
    o << "{\n  \"schema_version\": 1,\n  \"devices\": [";
    for (size_t i = 0; i < devices_.size(); ++i) {
        const PhoneDevice& d = devices_[i];
        o << (i ? "," : "") << "\n    {\"id\": " << quote(d.id) << ", \"name\": " << quote(d.name) << ", \"token_sha256\": " << quote(d.tokenSha256)
          << ", \"registered_unix_s\": " << d.registeredUnixS << ", \"last_connected_unix_s\": " << d.lastConnectedUnixS
          << ", \"revoked\": " << (d.revoked ? "true" : "false") << '}';
    }
    o << "\n  ]\n}\n";
    const std::string data = o.str();
    // Created 0600 (never readable by others, not even for a moment), written, synced, renamed.
    const std::string temporary = path_ + ".tmp-" + randomHex(4);
    const int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) throw std::runtime_error("cannot write " + temporary + ": " + std::strerror(errno));
    size_t done = 0;
    while (done < data.size()) {
        const ssize_t n = ::write(fd, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            ::close(fd);
            ::unlink(temporary.c_str());
            throw std::runtime_error("cannot write " + temporary);
        }
        done += size_t(n);
    }
    ::fsync(fd);
    ::close(fd);
    if (::rename(temporary.c_str(), path_.c_str()) != 0) {
        ::unlink(temporary.c_str());
        throw std::runtime_error("cannot replace " + path_);
    }
    ::chmod(path_.c_str(), 0600);
}

// ---- pairing ----------------------------------------------------------------------------------
std::string PhonePairing::issue(int64_t nowNs, int64_t ttlNs) {
    code_ = randomHex(16); // 128 bits
    expiresNs_ = nowNs + ttlNs;
    used_ = false;
    return code_;
}

PhonePairing::Check PhonePairing::check(const std::string& code, int64_t nowNs) const {
    if (code_.empty()) return Check::none;
    if (!constantTimeEqual(code, code_)) return Check::wrong;
    if (used_) return Check::used;
    if (nowNs >= expiresNs_) return Check::expired;
    return Check::ok;
}

PhonePairing::Check PhonePairing::redeem(const std::string& code, int64_t nowNs) {
    const Check c = check(code, nowNs);
    if (c == Check::ok) used_ = true; // once only
    return c;
}

const char* toString(PhonePairing::Check c) {
    switch (c) {
    case PhonePairing::Check::ok: return "ok";
    case PhonePairing::Check::none: return "pairing_none";
    case PhonePairing::Check::expired: return "pairing_expired";
    case PhonePairing::Check::used: return "pairing_used";
    case PhonePairing::Check::wrong: return "pairing_wrong";
    }
    return "?";
}

// ---- plain streams ----------------------------------------------------------------------------
namespace {
class PlainStream : public PhoneStream {
public:
    explicit PlainStream(int fd) : fd_(fd) {
        int yes = 1;
        ::setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof yes);
#ifdef SO_NOSIGPIPE
        ::setsockopt(fd_, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
    }
    ~PlainStream() override { ::close(fd_); }
    long read(void* data, size_t size, int timeoutMs) override {
        pollfd p{fd_, POLLIN, 0};
        const int ready = ::poll(&p, 1, std::max(0, timeoutMs));
        if (ready == 0 || (ready < 0 && errno == EINTR)) return -2;
        if (ready < 0) return -1;
        const ssize_t got = ::recv(fd_, data, size, 0);
        if (got == 0) return 0;
        if (got < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? -2 : -1;
        return long(got);
    }
    bool write(const void* data, size_t size, int timeoutMs) override {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        const char* p = static_cast<const char*>(data);
        while (size) {
            const ssize_t sent = ::send(fd_, p, size, MSG_NOSIGNAL | MSG_DONTWAIT);
            if (sent > 0) {
                p += sent;
                size -= size_t(sent);
                continue;
            }
            if (sent < 0 && errno == EINTR) continue;
            if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
                pollfd item{fd_, POLLOUT, 0};
                if (left > 0 && ::poll(&item, 1, int(std::min<int64_t>(left, 100))) >= 0 && !(item.revents & (POLLERR | POLLHUP | POLLNVAL))) continue;
            }
            return false;
        }
        return true;
    }
    void shutdown() override { ::shutdown(fd_, SHUT_RDWR); }
private:
    int fd_;
};
} // namespace

std::unique_ptr<PhoneStream> plainStream(int fd) { return std::make_unique<PlainStream>(fd); }

std::unique_ptr<PhoneStream> connectPlainLoopback(const std::string& host, int port, int timeoutMs) {
    if (!isLoopbackAddress(host)) throw std::invalid_argument("the mock phone connects to the loopback interface only");
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(uint16_t(port));
    if (inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1) throw std::invalid_argument("bad address " + host);
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return nullptr;
    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 && errno != EINPROGRESS) {
        ::close(fd);
        return nullptr;
    }
    pollfd p{fd, POLLOUT, 0};
    int error = 0;
    socklen_t length = sizeof error;
    if (::poll(&p, 1, timeoutMs) != 1 || ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0 || error != 0) {
        ::close(fd);
        return nullptr;
    }
    return plainStream(fd);
}

// ---- WebSocket --------------------------------------------------------------------------------
bool WebSocket::fill(int timeoutMs) {
    char chunk[4096];
    const long got = stream_.read(chunk, sizeof chunk, timeoutMs);
    if (got > 0) buffer_.append(chunk, size_t(got));
    return got > 0;
}

WebSocket::Result WebSocket::read(int timeoutMs, size_t maxBytes) {
    const int64_t deadline = phoneNowNs() + int64_t(timeoutMs) * 1'000'000;
    Result out;
    auto error = [&](const char* what) {
        out.kind = Read::error;
        out.error = what;
        return out;
    };
    for (;;) {
        while (buffer_.size() >= 2) {
            const uint8_t b0 = uint8_t(buffer_[0]), b1 = uint8_t(buffer_[1]);
            const bool fin = b0 & 0x80, masked = b1 & 0x80;
            const int op = b0 & 0x0f;
            if (b0 & 0x70) return error("bad_frame");
            if (role_ == Role::server && !masked) return error("unmasked");
            if (role_ == Role::client && masked) return error("masked");
            size_t header = 2;
            uint64_t length = b1 & 0x7f;
            if (length == 126) {
                if (buffer_.size() < 4) break;
                length = (uint64_t(uint8_t(buffer_[2])) << 8) | uint8_t(buffer_[3]);
                header = 4;
            } else if (length == 127) {
                if (buffer_.size() < 10) break;
                length = 0;
                for (int i = 0; i < 8; ++i) length = (length << 8) | uint8_t(buffer_[size_t(2 + i)]);
                header = 10;
            }
            if (op >= 8 && (!fin || length > 125)) return error("bad_frame");
            // The size is known before the payload is read: an oversized message is refused unread.
            if (op < 8 && (length > maxBytes || fragments_.size() + length > maxBytes)) return error("too_large");
            const size_t total = header + (masked ? 4 : 0) + size_t(length);
            if (buffer_.size() < total) break;
            std::string payload = buffer_.substr(header + (masked ? 4 : 0), size_t(length));
            if (masked)
                for (size_t i = 0; i < payload.size(); ++i) payload[i] = char(payload[i] ^ buffer_[header + (i & 3)]);
            buffer_.erase(0, total);
            switch (op) {
            case 0x0:
                if (!fragmented_) return error("bad_frame");
                fragments_ += payload;
                if (fin) {
                    fragmented_ = false;
                    out.kind = Read::message;
                    out.text.swap(fragments_);
                    fragments_.clear();
                    return out;
                }
                continue;
            case 0x1:
                if (fragmented_) return error("bad_frame");
                if (fin) {
                    out.kind = Read::message;
                    out.text = std::move(payload);
                    return out;
                }
                fragmented_ = true;
                fragments_ = std::move(payload);
                continue;
            case 0x2: return error("binary");
            case 0x8:
                out.kind = Read::closed;
                out.closeCode = payload.size() >= 2 ? (uint8_t(payload[0]) << 8 | uint8_t(payload[1])) : 1005;
                if (!closeSent_.exchange(true)) sendFrame(0x8, payload.substr(0, 2)); // the answer to the peer's close
                return out;
            case 0x9: sendFrame(0xA, payload); continue;
            case 0xA: continue;
            default: return error("bad_frame");
            }
        }
        const int64_t left = deadline - phoneNowNs();
        if (left <= 0) {
            out.kind = Read::timeout;
            return out;
        }
        char chunk[4096];
        const long got = stream_.read(chunk, sizeof chunk, int(std::max<int64_t>(1, left / 1'000'000)));
        if (got == -2) continue;
        if (got <= 0) {
            out.kind = got == 0 ? Read::closed : Read::error;
            out.error = got == 0 ? "" : "read";
            out.closeCode = 1006;
            return out;
        }
        buffer_.append(chunk, size_t(got));
    }
}

bool WebSocket::sendFrame(int opcode, const std::string& payload, bool fin, int timeoutMs) {
    std::lock_guard<std::mutex> lock(writeMutex_); // a read answers pings while others send
    std::string frame;
    frame += char((fin ? 0x80 : 0) | (opcode & 0x0f));
    const uint8_t maskBit = role_ == Role::client ? 0x80 : 0;
    if (payload.size() < 126) frame += char(maskBit | payload.size());
    else if (payload.size() < 65536) {
        frame += char(maskBit | 126);
        frame += char(payload.size() >> 8);
        frame += char(payload.size() & 0xff);
    } else {
        frame += char(maskBit | 127);
        for (int i = 7; i >= 0; --i) frame += char((uint64_t(payload.size()) >> (8 * i)) & 0xff);
    }
    if (role_ == Role::client) {
        uint8_t mask[4];
        randomBytes(mask, 4);
        frame.append(reinterpret_cast<const char*>(mask), 4);
        for (size_t i = 0; i < payload.size(); ++i) frame += char(payload[i] ^ mask[i & 3]);
    } else frame += payload;
    return stream_.write(frame.data(), frame.size(), timeoutMs);
}

bool WebSocket::send(const std::string& textValue, int timeoutMs) { return sendFrame(0x1, textValue, true, timeoutMs); }

void WebSocket::close(int code, int timeoutMs) {
    if (closeSent_.exchange(true)) return; // once
    std::string payload;
    payload += char(code >> 8);
    payload += char(code & 0xff);
    sendFrame(0x8, payload, true, timeoutMs);
}

int WebSocket::acceptHandshake(int timeoutMs, const std::string& expectedPath) {
    const int64_t deadline = phoneNowNs() + int64_t(timeoutMs) * 1'000'000;
    size_t end;
    while ((end = buffer_.find("\r\n\r\n")) == std::string::npos) {
        if (buffer_.size() > 4096) return 400;
        const int64_t left = deadline - phoneNowNs();
        if (left <= 0) return 408;
        char chunk[1024];
        const long got = stream_.read(chunk, sizeof chunk, int(std::max<int64_t>(1, left / 1'000'000)));
        if (got == -2) continue;
        if (got <= 0) return 400;
        buffer_.append(chunk, size_t(got));
    }
    if (end > 4096) return 400;
    const std::string head = buffer_.substr(0, end);
    buffer_.erase(0, end + 4);
    std::istringstream lines(head);
    std::string requestLine;
    std::getline(lines, requestLine);
    if (!requestLine.empty() && requestLine.back() == '\r') requestLine.pop_back();
    std::istringstream parts(requestLine);
    std::string method, target, version;
    parts >> method >> target >> version;
    std::map<std::string, std::string> headers;
    for (std::string line; std::getline(lines, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t colon = line.find(':');
        if (colon == std::string::npos) return 400;
        headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    }
    auto answer = [&](int status, const char* reason) {
        const std::string response = "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        stream_.write(response.data(), response.size(), 500);
        return status;
    };
    if (method != "GET" || version != "HTTP/1.1") return answer(400, "Bad Request");
    const std::string path = target.substr(0, target.find('?'));
    // A browser on the LAN sends an Origin: the phone's app never does (and nothing else may connect).
    if (headers.count("origin")) return answer(403, "Forbidden");
    if (path != expectedPath) return answer(404, "Not Found");
    const std::string key = headers.count("sec-websocket-key") ? headers["sec-websocket-key"] : "";
    uint8_t decoded[32];
    if (lower(headers["upgrade"]) != "websocket" || lower(headers["connection"]).find("upgrade") == std::string::npos ||
        headers["sec-websocket-version"] != "13" || key.size() != 24 || base64Decode(decoded, key.c_str(), sizeof decoded) != 16)
        return answer(400, "Bad Request");
    const std::string response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
                                 websocketAccept(key) + "\r\n\r\n";
    return stream_.write(response.data(), response.size(), 500) ? 101 : 400;
}

bool WebSocket::clientHandshake(const std::string& host, const std::string& path, int timeoutMs,
                                const std::vector<std::pair<std::string, std::string>>& extraHeaders) {
    uint8_t nonce[16];
    randomBytes(nonce, sizeof nonce);
    const std::string key = base64(std::string(reinterpret_cast<const char*>(nonce), sizeof nonce));
    std::string request = "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + key +
                          "\r\nSec-WebSocket-Version: 13\r\n";
    for (const auto& [name, value] : extraHeaders) request += name + ": " + value + "\r\n";
    request += "\r\n";
    if (!stream_.write(request.data(), request.size(), timeoutMs)) return false;
    const int64_t deadline = phoneNowNs() + int64_t(timeoutMs) * 1'000'000;
    size_t end;
    while ((end = buffer_.find("\r\n\r\n")) == std::string::npos) {
        const int64_t left = deadline - phoneNowNs();
        if (left <= 0 || buffer_.size() > 4096) return false;
        char chunk[1024];
        const long got = stream_.read(chunk, sizeof chunk, int(std::max<int64_t>(1, left / 1'000'000)));
        if (got == -2) continue;
        if (got <= 0) return false;
        buffer_.append(chunk, size_t(got));
    }
    const std::string head = buffer_.substr(0, end);
    buffer_.erase(0, end + 4);
    return head.rfind("HTTP/1.1 101", 0) == 0 && lower(head).find("sec-websocket-accept: " + lower(websocketAccept(key))) != std::string::npos;
}

// ---- the gateway ------------------------------------------------------------------------------
namespace {
// What the phone does on a refusal (wait and retry, read the QR code again, forget the token).
int closeCodeFor(const std::string& code) {
    if (code.rfind("pairing_", 0) == 0) return kPhoneClosePairing;
    if (code == "unauthorized" || code == "revoked") return kPhoneCloseDeviceUnknown;
    if (code == "busy") return kPhoneCloseBusy;
    return kPhoneCloseProtocol;
}
struct Connection {
    std::unique_ptr<PhoneStream> stream;
    std::unique_ptr<WebSocket> ws;
    std::mutex writeMutex;
    std::atomic<bool> closing{false};
    std::string deviceId, deviceName;
    PhoneClock clock;
    std::map<uint64_t, std::array<int64_t, 3>> pings; // seq -> t1, t2, t3 (the last 16)
    std::deque<int64_t> recent;                       // receipt times of the last second's messages
    std::deque<int64_t> shots;                        // receipt times of the last second's shoot messages
    int64_t lastPoseStatusNs = 0, connectedNs = 0;
    bool send(const std::string& text) {
        std::lock_guard<std::mutex> lock(writeMutex);
        return !closing && ws && ws->send(text);
    }
    bool welcomed = false;                            // the phone has its welcome: notices may follow
    // Sends the close frame (after a notice, once welcomed: before its welcome the phone expects only the
    // welcome or the close code) and marks the connection closing; its thread then waits for the phone's
    // close frame (finish) before the TCP connection ends, so the phone sees the code (4000-4004).
    void end(const std::string& code, int closeCode) {
        std::lock_guard<std::mutex> lock(writeMutex);
        if (ws && !closing) {
            if (!code.empty() && welcomed) ws->send(phoneNoticeJson(code, phoneCodeText(code)), 200);
            ws->close(closeCode);
        }
        closing = true;
    }
    // On the connection's own thread: the phone's close frame and then the phone ending the connection
    // (at most 0.5 s), so the phone has read the close code before the TCP connection ends. Ending it
    // first made Network.framework report the close frame together with "socket is not connected",
    // and the app lost the code (the real PhoneLink, 2026-10-24).
    void finish() {
        if (!ws) return;
        const int64_t until = phoneNowNs() + 500'000'000;
        while (phoneNowNs() < until) {
            const WebSocket::Result r = ws->read(50, 1 << 16);
            if (r.kind == WebSocket::Read::error) break;
            if (r.kind == WebSocket::Read::closed && r.closeCode == 1006) break; // the end of the connection
        }
    }
};
} // namespace

struct PhoneGateway::Impl {
    PhoneGatewayConfig config;
    PhoneStreamFactory factory;
    EventSink sink;
    int listener = -1;
    std::string address;
    int boundPort = 0;
    std::string error;
    std::atomic<bool> stopping{false};
    std::thread acceptThread;
    mutable std::mutex mutex;
    PhoneDevices devices;
    PhonePairing pairing;
    std::shared_ptr<Connection> active;
    std::set<std::shared_ptr<Connection>> open;
    int unauthenticated = 0;
    std::list<std::pair<std::thread, std::shared_ptr<std::atomic<bool>>>> threads;
    PhoneGatewayStatus counters;

    Impl(PhoneGatewayConfig c, PhoneStreamFactory f, EventSink s)
        : config(std::move(c)), factory(std::move(f)), sink(std::move(s)), devices(config.devicesPath) {}

    void reject(const std::string& reason) {
        std::lock_guard<std::mutex> lock(mutex);
        ++counters.rejected[reason];
    }

    void acceptLoop() {
        while (!stopping) {
            pollfd p{listener, POLLIN, 0};
            if (::poll(&p, 1, 200) <= 0) continue;
            const int fd = ::accept(listener, nullptr, nullptr);
            if (fd < 0) continue;
            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
            std::lock_guard<std::mutex> lock(mutex);
            for (auto it = threads.begin(); it != threads.end();) { // reap the finished ones
                if (it->second->load()) {
                    it->first.join();
                    it = threads.erase(it);
                } else ++it;
            }
            // One phone plus a few handshakes at a time: a stranger cannot fill the listener.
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

    // Who the phone is: a registered token, or the one-time code (which registers it).
    bool authenticate(Connection& c, const PhoneHello& h, std::string& code, std::string& newToken) {
        std::lock_guard<std::mutex> lock(mutex);
        if (!h.deviceToken.empty()) {
            const PhoneDevice* d = devices.findByToken(h.deviceToken);
            if (!d) {
                code = "unauthorized";
                return false;
            }
            c.deviceId = d->id;
            c.deviceName = d->name;
        } else {
            const PhonePairing::Check check = pairing.check(h.pairingCode, phoneNowNs());
            if (check != PhonePairing::Check::ok) {
                code = toString(check);
                return false;
            }
            if (active) { // a new phone while one is connected: refused before the code is spent
                code = "busy";
                return false;
            }
            pairing.redeem(h.pairingCode, phoneNowNs());
            auto [device, token] = devices.add(h.deviceName, unixNowS());
            c.deviceId = device.id;
            c.deviceName = device.name;
            newToken = token;
        }
        // One phone at a time; the same phone again (a new connection after a network change) replaces the old one.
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

    void serve(int fd) {
        auto c = std::make_shared<Connection>();
        bool counted = true; // in `unauthenticated`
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
        const int status = c->ws->acceptHandshake(int(config.helloTimeoutNs / 1'000'000));
        if (status != 101) {
            reject("http_" + std::to_string(status));
            leave();
            return;
        }
        // hello first, within the time limit.
        const int64_t helloDeadline = phoneNowNs() + config.helloTimeoutNs;
        PhoneHello hello;
        bool haveHello = false;
        while (!haveHello && !c->closing && !stopping) {
            const int64_t left = helloDeadline - phoneNowNs();
            if (left <= 0) {
                reject("hello_timeout");
                c->end("", kPhoneCloseProtocol);
                c->finish();
                leave();
                return;
            }
            const WebSocket::Result r = c->ws->read(int(std::min<int64_t>(200, left / 1'000'000 + 1)));
            if (r.kind == WebSocket::Read::timeout) continue;
            if (r.kind != WebSocket::Read::message) {
                reject(r.kind == WebSocket::Read::error ? r.error : "closed_before_hello");
                c->end(r.kind == WebSocket::Read::error ? r.error : "", kPhoneCloseProtocol);
                c->finish();
                leave();
                return;
            }
            try {
                const PhoneMessage m = parsePhoneMessage(r.text);
                if (m.type != PhoneMessage::Type::hello) throw PhoneProtocolError("bad_message", "hello expected first");
                hello = m.hello;
                haveHello = true;
            } catch (const PhoneProtocolError& e) {
                reject(e.code);
                c->end(e.code, kPhoneCloseProtocol);
                c->finish();
                leave();
                return;
            }
        }
        if (!haveHello) {
            c->end("closing", kPhoneCloseModeClosed);
            c->finish();
            leave();
            return;
        }
        std::string code, token;
        if (!authenticate(*c, hello, code, token)) {
            reject(code);
            c->end(code, closeCodeFor(code));
            c->finish();
            leave();
            return;
        }
        std::shared_ptr<Connection> replaced;
        {
            std::lock_guard<std::mutex> lock(mutex);
            --unauthenticated;
            counted = false;
            replaced = active;
            active = c;
            c->connectedNs = phoneNowNs();
            counters.connected = true;
        }
        if (replaced) replaced->end("replaced", 1000);
        sink(PhoneEvent{PhoneEvent::Kind::connected, c->connectedNs, c->deviceId, {}, 0, ""});
        {
            std::ostringstream w;
            w << "{\"v\":1,\"type\":\"welcome\",\"device_id\":" << quote(c->deviceId);
            if (!token.empty()) w << ",\"device_token\":" << quote(token); // once, right after pairing
            w << ",\"dictionary\":" << quote(config.dictionary) << ",\"marker_ids\":[";
            for (size_t i = 0; i < config.markerIds.size(); ++i) w << (i ? "," : "") << config.markerIds[i];
            w << "],\"mode\":\"stereo\",\"state\":\"running\",\"limits\":{\"max_message_bytes\":" << kPhoneMaxMessageBytes << ",\"max_messages_per_s\":"
              << kPhoneMaxMessagesPerSecond << ",\"max_markers\":" << kPhoneMaxMarkers << ",\"markers_hz\":60}}";
            c->send(w.str());
            std::lock_guard<std::mutex> lock(c->writeMutex);
            c->welcomed = true;
        }
        int64_t lastMessage = phoneNowNs();
        while (!c->closing && !stopping) {
            const WebSocket::Result r = c->ws->read(200);
            const int64_t now = phoneNowNs();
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
                c->end(r.error == "read" ? "" : r.error, r.error == "read" ? 1001 : kPhoneCloseProtocol);
                break;
            }
            lastMessage = now;
            c->recent.push_back(now);
            while (!c->recent.empty() && now - c->recent.front() >= 1'000'000'000) c->recent.pop_front();
            if (c->recent.size() > size_t(kPhoneMaxMessagesPerSecond)) {
                reject("rate_limit");
                c->end("rate_limit", kPhoneCloseProtocol);
                break;
            }
            PhoneMessage m;
            try {
                m = parsePhoneMessage(r.text);
                if (m.type == PhoneMessage::Type::hello) throw PhoneProtocolError("bad_message", "hello only once");
            } catch (const PhoneProtocolError& e) {
                reject(e.code);
                c->end(e.code, kPhoneCloseProtocol);
                break;
            }
            if (m.type == PhoneMessage::Type::markers) {
                const CaptureTime t = windowCaptureTime(c->clock, m.markers.capturePhoneNs, now);
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    ++counters.messages;
                    ++counters.markers;
                    counters.clamped += t.clamped ? 1 : 0;
                }
                PhoneEvent e;
                e.kind = PhoneEvent::Kind::markers;
                e.ns = now;
                e.frame = std::move(m.markers);
                e.captureNs = t.ns;
                e.timeSource = t.source;
                sink(std::move(e));
            } else if (m.type == PhoneMessage::Type::shoot) {
                // The light arrow: passed on with when it was shot in the Window's clock; more than
                // kPhoneMaxShotsPerSecond in a second are ignored (a stuck button, not a broken phone).
                c->shots.push_back(now);
                while (!c->shots.empty() && now - c->shots.front() >= 1'000'000'000) c->shots.pop_front();
                const bool ignored = c->shots.size() > size_t(kPhoneMaxShotsPerSecond);
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    ++counters.messages;
                    ++(ignored ? counters.shotsIgnored : counters.shots);
                }
                if (ignored) continue;
                PhoneEvent e;
                e.kind = PhoneEvent::Kind::shoot;
                e.ns = now;
                e.captureNs = windowCaptureTime(c->clock, m.shoot.phoneNs, now).ns;
                e.seq = m.shoot.seq;
                sink(std::move(e));
            } else {
                // ping: the previous exchange is complete with its t4; answer this one.
                if (m.ping.haveLast) {
                    const auto it = c->pings.find(m.ping.lastSeq);
                    if (it != c->pings.end()) {
                        c->clock.add({it->second[0], it->second[1], it->second[2], m.ping.lastPhoneRxNs});
                        c->pings.erase(it);
                    }
                } else c->clock.addOneWay(m.ping.phoneNs, now); // until the phone reports t4
                const int64_t t3 = phoneNowNs();
                std::ostringstream p;
                p << "{\"v\":1,\"type\":\"pong\",\"seq\":" << m.ping.seq << ",\"t_phone_ns\":" << m.ping.phoneNs << ",\"t_window_ns\":" << t3
                  << ",\"t_window_rx_ns\":" << now << ",\"t_window_tx_ns\":" << t3 << '}';
                c->send(p.str());
                c->pings[m.ping.seq] = {m.ping.phoneNs, now, t3};
                while (c->pings.size() > 16) c->pings.erase(c->pings.begin());
                std::lock_guard<std::mutex> lock(mutex);
                ++counters.messages;
                ++counters.pings;
                counters.clockSynced = c->clock.synced();
                counters.clockMethod = c->clock.roundTrip() ? "round_trip" : c->clock.synced() ? "one_way" : "";
                counters.clockOffsetMs = double(c->clock.offsetNs()) * 1e-6;
                counters.clockRttMs = double(c->clock.rttNs()) * 1e-6;
                counters.clockExchanges = c->clock.exchanges();
            }
        }
        if (stopping) c->end("closing", kPhoneCloseModeClosed);
        c->finish();
        bool wasActive = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            wasActive = active == c;
            if (wasActive) {
                active.reset();
                counters.connected = false;
                counters.clockSynced = false;
                counters.clockMethod.clear();
            }
        }
        if (wasActive) sink(PhoneEvent{PhoneEvent::Kind::disconnected, phoneNowNs(), c->deviceId, {}, 0, ""});
        leave();
    }
};

PhoneGateway::PhoneGateway(PhoneGatewayConfig config, PhoneStreamFactory factory, EventSink sink)
    : impl_(std::make_unique<Impl>(std::move(config), std::move(factory), std::move(sink))) {
    if (!impl_->factory || !impl_->sink) throw std::invalid_argument("phone gateway needs a stream factory and an event sink");
    if (impl_->config.transport != "tls" && impl_->config.transport != "plain_loopback")
        throw std::invalid_argument("phone transport must be tls or plain_loopback");
    if (impl_->config.port < 0 || impl_->config.port > 65535) throw std::invalid_argument("phone port must be 0..65535");
}

PhoneGateway::~PhoneGateway() { stop(); }

void PhoneGateway::start() {
    Impl& p = *impl_;
    if (p.listener >= 0) return;
    // Only the configured interface's own address: never 0.0.0.0, never another interface.
    const std::string address = interfaceAddress(p.config.interface);
    if (address.empty()) throw std::runtime_error("phone.interface " + p.config.interface + " has no IPv4 address");
    if (p.config.transport == "plain_loopback" && !isLoopbackAddress(address))
        throw std::runtime_error("the plain transport is for tests on the loopback interface only");
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(uint16_t(p.config.port));
    inet_pton(AF_INET, address.c_str(), &sa.sin_addr);
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) throw std::runtime_error("phone listener: socket failed");
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    int yes = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0 || ::listen(fd, 4) != 0) {
        const std::string why = std::strerror(errno);
        ::close(fd);
        throw std::runtime_error("phone listener: cannot bind " + address + ":" + std::to_string(p.config.port) + " (" + why + ")");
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

void PhoneGateway::stop() {
    Impl& p = *impl_;
    if (p.listener < 0) return;
    p.stopping = true;
    if (p.acceptThread.joinable()) p.acceptThread.join();
    ::close(p.listener);
    p.listener = -1;
    std::list<std::pair<std::thread, std::shared_ptr<std::atomic<bool>>>> threads;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        for (const auto& c : p.open) c->end("closing", kPhoneCloseModeClosed);
        threads.swap(p.threads);
    }
    for (auto& t : threads) t.first.join();
}

PhoneGatewayStatus PhoneGateway::status() const {
    const Impl& p = *impl_;
    std::lock_guard<std::mutex> lock(p.mutex);
    PhoneGatewayStatus s = p.counters;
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
        s.connectedSinceNs = p.active->connectedNs;
    }
    const int64_t now = phoneNowNs();
    s.pairingActive = p.pairing.active(now);
    s.pairingExpiresInS = s.pairingActive ? double(p.pairing.expiresNs() - now) * 1e-9 : 0;
    const std::vector<PhoneDevice> list = p.devices.list();
    s.devices = size_t(std::count_if(list.begin(), list.end(), [](const PhoneDevice& d) { return !d.revoked; }));
    return s;
}

PhonePairingInfo PhoneGateway::issuePairing() {
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lock(p.mutex);
    if (p.listener < 0) throw std::runtime_error("the phone listener is not open");
    PhonePairingInfo info;
    info.code = p.pairing.issue(phoneNowNs(), p.config.pairingTtlNs);
    info.expiresNs = p.pairing.expiresNs();
    const int64_t expiresUnix = unixNowS() + (info.expiresNs - phoneNowNs()) / 1'000'000'000;
    info.qrText = "{\"madoverse\":\"phone-pairing\",\"v\":1,\"host\":" + quote(p.address) + ",\"port\":" + std::to_string(p.boundPort) +
                  ",\"cert_sha256\":" + quote(p.config.fingerprint) + ",\"code\":" + quote(info.code) + ",\"expires_unix\":" + std::to_string(expiresUnix) +
                  ",\"name\":" + quote(p.config.name) + "}";
    return info;
}

std::vector<PhoneDevice> PhoneGateway::devices() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->devices.list();
}

bool PhoneGateway::revoke(const std::string& id) {
    Impl& p = *impl_;
    std::shared_ptr<Connection> drop;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        if (!p.devices.revoke(id)) return false;
        p.devices.save();
        if (p.active && p.active->deviceId == id) drop = p.active;
    }
    if (drop) drop->end("revoked", kPhoneCloseDeviceUnknown);
    return true;
}

void PhoneGateway::sendPoseStatus(const PhonePoseStatus& status) {
    std::shared_ptr<Connection> c;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        c = impl_->active;
    }
    const int64_t now = phoneNowNs();
    if (!c || now - c->lastPoseStatusNs < impl_->config.poseStatusIntervalNs) return;
    c->lastPoseStatusNs = now;
    c->send(phonePoseStatusJson(status));
}

void PhoneGateway::sendNotice(const std::string& code, const std::string& textValue) { sendJson(phoneNoticeJson(code, textValue)); }

void PhoneGateway::sendJson(const std::string& json) {
    std::shared_ptr<Connection> c;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        c = impl_->active;
    }
    if (c) c->send(json);
}

} // namespace madoverse
