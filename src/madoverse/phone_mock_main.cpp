// madoverse-phone-mock: a mock phone for the stereo mode's tests (M14; phone_mock.hpp). It connects to the
// Window's phone listener on the loopback interface only, over TLS pinned to the QR code's cert_sha256,
// pairs with a one-time code (or uses a device token), and sends the marker corners a synthetic camera
// sees from a known pose, with pings, a known clock offset, delivery latency and noise; it can stop
// seeing the markers and then stop sending. One JSON line summarises what the Window answered (never
// the device token: --token-out writes it to a 0600 file). Never a real phone's result (SPEC 0.5).
#include "madoverse/http.hpp"
#include "madoverse/json.hpp"
#include "madoverse/phone_mock.hpp"
#include "madoverse/screen_markers.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <thread>

using namespace madoverse;

namespace {

int usage() {
    std::cerr << "usage: madoverse-phone-mock --port N --cert-sha256 HEX (--pair CODE | --token-file FILE) [--host 127.0.0.1]\n"
                 "         [--markers markers-stereo.json | --screen-markers SCREENS_JSON] [--seconds 3] [--hz 60] [--eye X,Y,Z] [--target X,Y,Z] [--speed X,Y,Z]\n"
                 "         [--clock-offset-ms MS] [--latency-ms MS] [--noise-px PX] [--markers-from S] [--no-markers-after S] [--silent-after S]\n"
                 "         [--up X,Y,Z] [--orientation-deg 0|90|180|270] [--path FILE] [--token-out FILE] [--received-out FILE] [--seed N]\n"
                 "         [--bad-markers ID,ID...] [--shoot-at S,S,...]\n"
                 "  --screen-markers: the markers the Window draws on these screens (screen_markers.hpp, the default settings)\n"
                 "  --path: lines \"t,ex,ey,ez,tx,ty,tz\" (seconds, eye, target in W), followed piecewise linearly (the game's tests, M15);\n"
                 "  --up: the top of the phone's screen in W; --orientation-deg: how the phone turns the sensor image on its screen;\n"
                 "  --bad-markers: these markers' corners 7 px off in 70% of their frames (as if half hidden behind the other lid);\n"
                 "  --markers-from: empty frames before this (the phone pointed elsewhere);\n"
                 "  --shoot-at: shoot the light arrow at these seconds after the start (the game's clear: shoot)\n";
    return 2;
}

Vec3 vec(const std::string& t) {
    Vec3 v;
    char a, b;
    std::istringstream in(t);
    if (!(in >> v.x >> a >> v.y >> b >> v.z) || a != ',' || b != ',') throw std::runtime_error("expected X,Y,Z: " + t);
    return v;
}

// A trajectory: eye and target at times, followed piecewise linearly (held before the first and after the last).
struct PathPoint {
    double t = 0;
    Vec3 eye, target;
};
std::vector<PathPoint> readPath(const std::string& file) {
    std::ifstream in(file);
    if (!in) throw std::runtime_error("cannot read " + file);
    std::vector<PathPoint> out;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream l(line);
        PathPoint p;
        char c[6];
        if (!(l >> p.t >> c[0] >> p.eye.x >> c[1] >> p.eye.y >> c[2] >> p.eye.z >> c[3] >> p.target.x >> c[4] >> p.target.y >> c[5] >> p.target.z))
            throw std::runtime_error("expected t,ex,ey,ez,tx,ty,tz: " + line);
        if (!out.empty() && p.t <= out.back().t) throw std::runtime_error("path times must increase: " + line);
        out.push_back(p);
    }
    if (out.empty()) throw std::runtime_error("empty path " + file);
    return out;
}
PathPoint pathAt(const std::vector<PathPoint>& path, double t) {
    if (t <= path.front().t) return path.front();
    for (size_t i = 1; i < path.size(); ++i)
        if (t <= path[i].t) {
            const double a = (t - path[i - 1].t) / (path[i].t - path[i - 1].t);
            return {t, path[i - 1].eye + (path[i].eye - path[i - 1].eye) * a, path[i - 1].target + (path[i].target - path[i - 1].target) * a};
        }
    return path.back();
}

// The camera at eye looking at target whose image, turned clockwise by rotationDeg on the phone's screen,
// has its top towards up: the look-at camera turned about its line of sight.
RigidTransform phoneCamera(const Vec3& eye, const Vec3& target, const Vec3& up, int rotationDeg) {
    RigidTransform c = lookAtCamera(eye, target, up);
    const double a = rotationDeg * 3.14159265358979323846 / 180, ca = std::cos(a), sa = std::sin(a);
    for (int row = 0; row < 3; ++row) {
        const double x = c.r[size_t(row * 3)], y = c.r[size_t(row * 3 + 1)];
        c.r[size_t(row * 3)] = x * ca + y * sa;
        c.r[size_t(row * 3 + 1)] = -x * sa + y * ca;
    }
    return c;
}

void writePrivate(const std::string& path, const std::string& text) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0 || ::write(fd, text.data(), text.size()) != ssize_t(text.size())) throw std::runtime_error("cannot write " + path);
    ::close(fd);
}

} // namespace

int main(int argc, char** argv) {
    std::map<std::string, std::string> o{{"--host", "127.0.0.1"},
                                         {"--markers", std::string(PORTAL_RESOURCE_ROOT) + "/config/sample/madoverse/markers-stereo.json"},
                                         {"--seconds", "3"},
                                         {"--hz", "60"},
                                         {"--eye", "0.20,0.25,0.42"},
                                         {"--target", "0.005,0.005,-0.155"},
                                         {"--speed", "0,0,0"},
                                         {"--clock-offset-ms", "0"},
                                         {"--latency-ms", "0"},
                                         {"--noise-px", "0.3"},
                                         {"--markers-from", "0"},
                                         {"--no-markers-after", "1e9"},
                                         {"--silent-after", "1e9"},
                                         {"--seed", "1"}};
    for (int i = 1; i + 1 < argc; i += 2) o[argv[i]] = argv[i + 1];
    if (argc % 2 == 0 || !o.count("--port") || !o.count("--cert-sha256") || (!o.count("--pair") && !o.count("--token-file"))) return usage();
    try {
        ScreenMarkerSettings onScreens;
        onScreens.enabled = true;
        const MarkerLayout layout = o.count("--screen-markers") ? markerLayoutWithScreens(loadScreens(o["--screen-markers"]), "", onScreens)
                                                                : loadMarkerLayout(o["--markers"]);
        MockPhone phone(o["--host"], std::stoi(o["--port"]), o["--cert-sha256"]);
        phone.clockOffsetNs = int64_t(std::stod(o["--clock-offset-ms"]) * 1e6);
        std::ostringstream out;
        if (!phone.connect()) {
            std::cout << "{\"connected\":false,\"error\":" << jsonQuote(phone.error()) << "}" << std::endl;
            return 1;
        }
        PhoneHello h;
        if (o.count("--pair")) h.pairingCode = o["--pair"];
        else {
            std::ifstream in(o["--token-file"]);
            std::getline(in, h.deviceToken);
        }
        h.deviceName = "madoverse-phone-mock";
        h.appVersion = "mock";
        h.cameraWidth = 1920;
        h.cameraHeight = 1440;
        h.dictionary = layout.dictionary;
        const auto welcome = phone.hello(h);
        if (!welcome) {
            std::cout << "{\"connected\":true,\"welcome\":false,\"close_code\":" << phone.closeCode() << "}" << std::endl;
            return 1;
        }
        const Json w = Json::parse(*welcome);
        if (const Json* token = w.find("device_token"); token && o.count("--token-out")) writePrivate(o["--token-out"], token->string() + "\n");
        const Vec3 eye = vec(o["--eye"]), target = vec(o["--target"]), speed = vec(o["--speed"]);
        // Without --up and --orientation-deg: the sensor's top towards +Y and 90 reported (the M14 tests' camera).
        const bool turned = o.count("--up") || o.count("--orientation-deg");
        const Vec3 up = o.count("--up") ? vec(o["--up"]) : Vec3{0, 1, 0};
        const int orientation = o.count("--orientation-deg") ? std::stoi(o["--orientation-deg"]) : 90;
        if (orientation % 90 != 0 || orientation < 0 || orientation >= 360) throw std::runtime_error("--orientation-deg is 0, 90, 180 or 270");
        const std::vector<PathPoint> path = o.count("--path") ? readPath(o["--path"]) : std::vector<PathPoint>{};
        const double seconds = std::stod(o["--seconds"]), hz = std::stod(o["--hz"]), noBefore = std::stod(o["--no-markers-after"]), from = std::stod(o["--markers-from"]),
                     silentAfter = std::stod(o["--silent-after"]);
        const int64_t latency = int64_t(std::stod(o["--latency-ms"]) * 1e6);
        MarkerProjection projection;
        projection.noisePx = std::stod(o["--noise-px"]);
        std::set<int> bad;
        if (o.count("--bad-markers")) {
            std::istringstream ids(o["--bad-markers"]);
            for (std::string id; std::getline(ids, id, ',');) bad.insert(std::stoi(id));
        }
        std::uniform_real_distribution<double> unit(0, 1);
        std::mt19937 rng(unsigned(std::stoul(o["--seed"])));
        std::vector<double> shootAt;
        if (o.count("--shoot-at")) {
            std::stringstream list(o["--shoot-at"]);
            for (std::string t; std::getline(list, t, ',');)
                if (!t.empty()) shootAt.push_back(std::stod(t));
            std::sort(shootAt.begin(), shootAt.end());
        }
        const int64_t start = phoneNowNs(), period = int64_t(1e9 / hz);
        int64_t nextPing = start;
        uint64_t seq = 0, sent = 0, shots = 0;
        phone.ping();
        for (int64_t next = start; phoneNowNs() - start < int64_t(seconds * 1e9) && !phone.closed(); next += period) {
            std::this_thread::sleep_until(std::chrono::steady_clock::time_point(std::chrono::nanoseconds(next)));
            const double t = double(phoneNowNs() - start) * 1e-9;
            if (t >= silentAfter) {
                phone.receive(5);
                continue;
            }
            const int64_t capture = phoneNowNs() - latency; // the frame was taken latency ago
            const double since = double(capture - start) * 1e-9;
            const PathPoint here = path.empty() ? PathPoint{since, eye + speed * since, target} : pathAt(path, since);
            PhoneMarkersFrame f;
            f.seq = ++seq;
            f.capturePhoneNs = capture + phone.clockOffsetNs;
            f.intrinsics = iphoneLikeIntrinsics();
            f.orientationDeg = orientation;
            const RigidTransform camera = turned ? phoneCamera(here.eye, here.target, up, orientation) : lookAtCamera(here.eye, here.target);
            if (t >= from && t < noBefore) f.markers = projectMarkers(layout, f.intrinsics, camera, projection, &rng);
            for (auto& m : f.markers)
                if (bad.count(m.id) && unit(rng) < 0.7)
                    for (auto& c : m.corners) c.x += 7;
            if (phone.send(phoneMarkersJson(f))) ++sent;
            while (shots < shootAt.size() && t >= shootAt[shots]) {
                PhoneShoot shot;
                shot.seq = shots++;
                shot.phoneNs = phoneNowNs() + phone.clockOffsetNs;
                phone.send(phoneShootJson(shot));
            }
            if (phoneNowNs() >= nextPing) {
                phone.ping();
                nextPing += 1'000'000'000;
            }
            while (phone.receive(1)) {
            }
        }
        while (phone.receive(20)) {
        }
        // The summary: what the Window sent (types, the last pose_status, the notices' codes).
        std::map<std::string, int> types;
        std::string lastPose = "null", notices;
        for (const std::string& m : phone.received()) {
            const Json j = Json::parse(m);
            const std::string type = j.find("type")->string();
            ++types[type];
            if (type == "pose_status") lastPose = m;
            if (type == "notice") notices += (notices.empty() ? "" : ",") + jsonQuote(j.find("code")->string());
        }
        out << "{\"connected\":true,\"welcome\":true,\"device_id\":" << jsonQuote(w.find("device_id")->string()) << ",\"paired\":"
            << (w.find("device_token") ? "true" : "false") << ",\"sent\":" << sent << ",\"shots\":" << shots << ",\"types\":{";
        bool first = true;
        for (const auto& [k, v] : types) {
            out << (first ? "" : ",") << jsonQuote(k) << ':' << v;
            first = false;
        }
        out << "},\"last_pose_status\":" << lastPose << ",\"notices\":[" << notices << "],\"closed\":" << (phone.closed() ? "true" : "false")
            << ",\"close_code\":" << phone.closeCode() << "}";
        std::cout << out.str() << std::endl;
        // Everything the Window sent, for the caller's own checks (no token: it came only in welcome).
        if (o.count("--received-out")) {
            std::ofstream r(o["--received-out"]);
            for (const std::string& m : phone.received())
                if (m.find("device_token") == std::string::npos) r << m << "\n";
        }
        phone.close();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "madoverse-phone-mock: " << e.what() << "\n";
        return 1;
    }
}
