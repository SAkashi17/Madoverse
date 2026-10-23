// The mock phone (phone_mock.hpp): synthetic marker corners and a loopback WebSocket client.
#include "madoverse/phone_mock.hpp"

#include "madoverse/json.hpp"
#include "madoverse/phone_tls.hpp"

#include <opencv2/calib3d.hpp>

#include <cmath>

namespace madoverse {

CameraIntrinsics iphoneLikeIntrinsics() {
    CameraIntrinsics k;
    k.width = 1920;
    k.height = 1440;
    k.fx = k.fy = 1450;
    k.cx = 960;
    k.cy = 720;
    return k;
}

RigidTransform lookAtCamera(const Vec3& eye, const Vec3& target, const Vec3& up) {
    const Vec3 z = portal::normalized(target - eye);
    const Vec3 x = portal::normalized(portal::cross(z, up));
    const Vec3 y = portal::cross(z, x); // image down
    RigidTransform t;
    t.r = {x.x, y.x, z.x, x.y, y.y, z.y, x.z, y.z, z.z};
    t.t = eye;
    return t;
}

std::vector<MarkerDetection> projectMarkers(const MarkerLayout& layout, const CameraIntrinsics& k, const RigidTransform& worldFromCamera,
                                            const MarkerProjection& o, std::mt19937* noise) {
    const RigidTransform cameraFromWorld = worldFromCamera.inverse();
    const Vec3 camera = worldFromCamera.t;
    std::normal_distribution<double> gauss(0, 1);
    std::vector<MarkerDetection> out;
    const double cosMax = std::cos(o.maxAngleDeg * 3.14159265358979323846 / 180);
    for (const MarkerPlacement& m : layout.markers) {
        if (portal::dot(m.normal(), portal::normalized(camera - m.centre())) < cosMax) continue; // seen from the side or behind
        std::vector<cv::Point3d> points;
        bool front = true;
        for (const Vec3& c : m.corners) {
            const Vec3 p = cameraFromWorld.apply(c);
            front = front && p.z > 0.01;
            points.emplace_back(p.x, p.y, p.z);
        }
        if (!front) continue;
        std::vector<cv::Point2d> image;
        cv::projectPoints(points, cv::Vec3d(0, 0, 0), cv::Vec3d(0, 0, 0), cv::Mat(k.matrix()),
                          k.distortion.empty() ? cv::Mat() : cv::Mat(k.distortion, true), image);
        MarkerDetection d;
        d.id = m.id;
        bool inside = true;
        double side = 1e9;
        for (size_t i = 0; i < 4; ++i) {
            d.corners[i] = image[i];
            if (noise && o.noisePx > 0) d.corners[i] += cv::Point2d(o.noisePx * gauss(*noise), o.noisePx * gauss(*noise));
            inside = inside && d.corners[i].x >= 0 && d.corners[i].y >= 0 && d.corners[i].x <= k.width && d.corners[i].y <= k.height;
        }
        for (size_t i = 0; i < 4; ++i) side = std::min(side, cv::norm(image[i] - image[(i + 1) % 4]));
        if (side < o.minSidePx || (!inside && !o.keepOutside)) continue;
        out.push_back(d);
    }
    return out;
}

MockPhone::MockPhone(std::string host, int port, std::string fingerprint)
    : host_(std::move(host)), fingerprint_(std::move(fingerprint)), port_(port) {
    if (!isLoopbackAddress(host_)) throw std::invalid_argument("the mock phone connects to the loopback interface only");
}

MockPhone::~MockPhone() { close(); }

bool MockPhone::connect(int timeoutMs, const std::string& path, const std::vector<std::pair<std::string, std::string>>& extraHeaders) {
    close();
    closed_ = false;
    closeCode_ = 0;
    error_.clear();
    if (fingerprint_.empty()) {
        stream_ = connectPlainLoopback(host_, port_, timeoutMs);
        if (!stream_) error_ = "connect";
    } else stream_ = connectPhoneTls(host_, port_, fingerprint_, timeoutMs, error_);
    if (!stream_) return false;
    ws_ = std::make_unique<WebSocket>(*stream_, WebSocket::Role::client);
    if (!ws_->clientHandshake(host_ + ":" + std::to_string(port_), path, timeoutMs, extraHeaders)) {
        error_ = "http";
        return false;
    }
    return true;
}

bool MockPhone::send(const std::string& json) { return ws_ && !closed_ && ws_->send(json); }
bool MockPhone::sendFrame(int opcode, const std::string& payload, bool fin) { return ws_ && ws_->sendFrame(opcode, payload, fin); }

std::optional<std::string> MockPhone::receive(int timeoutMs) {
    if (!ws_ || closed_) return std::nullopt;
    const WebSocket::Result r = ws_->read(timeoutMs, 1 << 16);
    if (r.kind == WebSocket::Read::message) {
        received_.push_back(r.text);
        return r.text;
    }
    if (r.kind == WebSocket::Read::closed || r.kind == WebSocket::Read::error) {
        closed_ = true;
        closeCode_ = r.closeCode;
        ws_.reset(); // a phone ends the connection once closed (the Window waits for that)
        stream_.reset();
    }
    return std::nullopt;
}

void MockPhone::close() {
    if (ws_ && !closed_) ws_->close(1000);
    ws_.reset();
    stream_.reset();
    closed_ = true;
}

std::optional<std::string> MockPhone::hello(const PhoneHello& h, int timeoutMs) {
    if (!send(phoneHelloJson(h))) return std::nullopt;
    const int64_t deadline = phoneNowNs() + int64_t(timeoutMs) * 1'000'000;
    while (phoneNowNs() < deadline) {
        const auto m = receive(100);
        if (closed_) return std::nullopt;
        if (m && m->find("\"type\":\"welcome\"") != std::string::npos) return m;
    }
    return std::nullopt;
}

bool MockPhone::ping(int timeoutMs) {
    PhonePing p;
    p.seq = ++pingSeq_;
    p.phoneNs = phoneNs();
    p.haveLast = havePong_;
    p.lastSeq = lastPongSeq_;
    p.lastPhoneRxNs = lastPongRxNs_;
    if (!send(phonePingJson(p))) return false;
    const int64_t deadline = phoneNowNs() + int64_t(timeoutMs) * 1'000'000;
    while (phoneNowNs() < deadline) {
        const auto m = receive(50);
        if (closed_) return false;
        if (m && m->find("\"type\":\"pong\"") != std::string::npos) {
            const Json j = Json::parse(*m);
            if (const Json* s = j.find("seq"); s && s->numberText() == std::to_string(p.seq)) {
                havePong_ = true;
                lastPongSeq_ = p.seq;
                lastPongRxNs_ = phoneNs();
                return true;
            }
        }
    }
    return false;
}

} // namespace madoverse
