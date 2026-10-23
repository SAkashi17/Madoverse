#pragma once

// The mock phone for the stereo mode's tests (SPEC 18.2 T61, T62; never a real-phone result,
// SPEC 0.5). A synthetic camera (known pose and intrinsics) projects the printed markers of
// markers-stereo.json to image corners, with noise, wrong markers and markers out of view, and a
// WebSocket client sends them the way the iPhone app does, on the loopback interface only: over
// TLS pinned to the listener's certificate, or plain for the gateway's plain_loopback tests.
#include "madoverse/phone_gateway.hpp"

#include <optional>
#include <random>
#include <string>
#include <vector>

namespace madoverse {

// An iPhone-like wide camera: 1920 x 1440, fx = fy = 1450 px (67 degrees across), centre in the middle.
CameraIntrinsics iphoneLikeIntrinsics();
// A camera at eye looking at target, image up towards up (OpenCV axes: x right, y down, z forward).
RigidTransform lookAtCamera(const Vec3& eye, const Vec3& target, const Vec3& up = {0, 1, 0});

struct MarkerProjection {
    double noisePx = 0;          // Gaussian noise of every corner (sigma)
    double minSidePx = 12;       // smaller markers are not "seen"
    double maxAngleDeg = 75;     // nor markers seen more obliquely than this
    bool keepOutside = false;    // keep markers with corners outside the image (the Window must drop them)
};
// The markers the camera sees, in layout order (corners in the printed order, image pixels).
std::vector<MarkerDetection> projectMarkers(const MarkerLayout& layout, const CameraIntrinsics& k, const RigidTransform& worldFromCamera,
                                            const MarkerProjection& options, std::mt19937* noise);

class MockPhone {
public:
    // fingerprint: the listener's certificate SHA-256 (TLS); empty: plain (plain_loopback only).
    MockPhone(std::string host, int port, std::string fingerprint);
    ~MockPhone();
    MockPhone(const MockPhone&) = delete;
    MockPhone& operator=(const MockPhone&) = delete;
    bool connect(int timeoutMs = 3000, const std::string& path = kPhonePath,
                 const std::vector<std::pair<std::string, std::string>>& extraHeaders = {});
    const std::string& error() const { return error_; } // tls_handshake | fingerprint_mismatch | connect | http
    bool send(const std::string& json);
    bool sendFrame(int opcode, const std::string& payload, bool fin = true);
    // The next message from the Window within timeoutMs; nullopt on a timeout or when closed.
    std::optional<std::string> receive(int timeoutMs);
    // Messages until a pong or the timeout; every message seen is kept in received().
    bool closed() const { return closed_; }
    int closeCode() const { return closeCode_; }
    const std::vector<std::string>& received() const { return received_; }
    void close();
    // The phone's own clock: the Window's steady clock plus clockOffsetNs (a known offset in tests).
    int64_t clockOffsetNs = 0;
    int64_t phoneNs() const { return phoneNowNs() + clockOffsetNs; }
    // hello, then the welcome (its text), or nullopt (closed: closeCode()).
    std::optional<std::string> hello(const PhoneHello& hello, int timeoutMs = 3000);
    // A ping with the previous pong's receipt (t4), then waits for its pong (other messages are kept).
    bool ping(int timeoutMs = 1000);
private:
    std::string host_, fingerprint_, error_;
    int port_;
    std::unique_ptr<PhoneStream> stream_;
    std::unique_ptr<WebSocket> ws_;
    bool closed_ = false;
    int closeCode_ = 0;
    std::vector<std::string> received_;
    uint64_t pingSeq_ = 0;
    bool havePong_ = false;
    uint64_t lastPongSeq_ = 0;
    int64_t lastPongRxNs_ = 0;
};

} // namespace madoverse
