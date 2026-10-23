// madoverse-phone-mock: a mock phone for the stereo mode's tests (M14; phone_mock.hpp). It connects to the
// Window's phone listener on the loopback interface only, over TLS pinned to the QR code's cert_sha256,
// pairs with a one-time code (or uses a device token), and sends the marker corners a synthetic camera
// sees from a known pose, with pings, a known clock offset, delivery latency and noise; it can stop
// seeing the markers and then stop sending. One JSON line summarises what the Window answered (never
// the device token: --token-out writes it to a 0600 file). Never a real phone's result (SPEC 0.5).
#include "madoverse/http.hpp"
#include "madoverse/json.hpp"
#include "madoverse/phone_mock.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <thread>

using namespace madoverse;

namespace {

int usage() {
    std::cerr << "usage: madoverse-phone-mock --port N --cert-sha256 HEX (--pair CODE | --token-file FILE) [--host 127.0.0.1]\n"
                 "         [--markers markers-stereo.json] [--seconds 3] [--hz 60] [--eye X,Y,Z] [--target X,Y,Z] [--speed X,Y,Z]\n"
                 "         [--clock-offset-ms MS] [--latency-ms MS] [--noise-px PX] [--no-markers-after S] [--silent-after S]\n"
                 "         [--token-out FILE] [--seed N]\n";
    return 2;
}

Vec3 vec(const std::string& t) {
    Vec3 v;
    char a, b;
    std::istringstream in(t);
    if (!(in >> v.x >> a >> v.y >> b >> v.z) || a != ',' || b != ',') throw std::runtime_error("expected X,Y,Z: " + t);
    return v;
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
                                         {"--no-markers-after", "1e9"},
                                         {"--silent-after", "1e9"},
                                         {"--seed", "1"}};
    for (int i = 1; i + 1 < argc; i += 2) o[argv[i]] = argv[i + 1];
    if (argc % 2 == 0 || !o.count("--port") || !o.count("--cert-sha256") || (!o.count("--pair") && !o.count("--token-file"))) return usage();
    try {
        const MarkerLayout layout = loadMarkerLayout(o["--markers"]);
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
        const double seconds = std::stod(o["--seconds"]), hz = std::stod(o["--hz"]), noBefore = std::stod(o["--no-markers-after"]),
                     silentAfter = std::stod(o["--silent-after"]);
        const int64_t latency = int64_t(std::stod(o["--latency-ms"]) * 1e6);
        MarkerProjection projection;
        projection.noisePx = std::stod(o["--noise-px"]);
        std::mt19937 rng(unsigned(std::stoul(o["--seed"])));
        const int64_t start = phoneNowNs(), period = int64_t(1e9 / hz);
        int64_t nextPing = start;
        uint64_t seq = 0, sent = 0;
        phone.ping();
        for (int64_t next = start; phoneNowNs() - start < int64_t(seconds * 1e9) && !phone.closed(); next += period) {
            std::this_thread::sleep_until(std::chrono::steady_clock::time_point(std::chrono::nanoseconds(next)));
            const double t = double(phoneNowNs() - start) * 1e-9;
            if (t >= silentAfter) {
                phone.receive(5);
                continue;
            }
            const int64_t capture = phoneNowNs() - latency; // the frame was taken latency ago
            const Vec3 at = eye + speed * (double(capture - start) * 1e-9);
            PhoneMarkersFrame f;
            f.seq = ++seq;
            f.capturePhoneNs = capture + phone.clockOffsetNs;
            f.intrinsics = iphoneLikeIntrinsics();
            f.orientationDeg = 90;
            if (t < noBefore) f.markers = projectMarkers(layout, f.intrinsics, lookAtCamera(at, target), projection, &rng);
            if (phone.send(phoneMarkersJson(f))) ++sent;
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
            << (w.find("device_token") ? "true" : "false") << ",\"sent\":" << sent << ",\"types\":{";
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
