// The stereo mode's eye from the phone's marker corners (SPEC 10.7, M14; phone_eye.hpp).
#include "madoverse/phone_eye.hpp"

#include "madoverse/json.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

double smoothstep(double x) {
    x = std::clamp(x, 0.0, 1.0);
    return x * x * (3 - 2 * x);
}

// Rotation matrix (row-major) <-> unit quaternion (w, x, y, z).
std::array<double, 4> quaternion(const std::array<double, 9>& r) {
    std::array<double, 4> q{};
    const double trace = r[0] + r[4] + r[8];
    if (trace > 0) {
        const double s = std::sqrt(trace + 1) * 2;
        q = {s / 4, (r[7] - r[5]) / s, (r[2] - r[6]) / s, (r[3] - r[1]) / s};
    } else if (r[0] > r[4] && r[0] > r[8]) {
        const double s = std::sqrt(1 + r[0] - r[4] - r[8]) * 2;
        q = {(r[7] - r[5]) / s, s / 4, (r[1] + r[3]) / s, (r[2] + r[6]) / s};
    } else if (r[4] > r[8]) {
        const double s = std::sqrt(1 + r[4] - r[0] - r[8]) * 2;
        q = {(r[2] - r[6]) / s, (r[1] + r[3]) / s, s / 4, (r[5] + r[7]) / s};
    } else {
        const double s = std::sqrt(1 + r[8] - r[0] - r[4]) * 2;
        q = {(r[3] - r[1]) / s, (r[2] + r[6]) / s, (r[5] + r[7]) / s, s / 4};
    }
    const double n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (double& v : q) v /= n;
    return q;
}
std::array<double, 9> rotation(const std::array<double, 4>& q) {
    const double w = q[0], x = q[1], y = q[2], z = q[3];
    return {1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w),
            2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
            2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y)};
}

std::string num(double v) {
    if (!std::isfinite(v)) return "null"; // SPEC 17.3: no NaN or Inf in JSON
    std::ostringstream o;
    o << std::setprecision(17) << v;
    return o.str();
}
std::string vec(const Vec3& v) { return "[" + num(v.x) + "," + num(v.y) + "," + num(v.z) + "]"; }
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

} // namespace

// ---- clock ------------------------------------------------------------------------------------
bool PhoneClock::add(const ClockExchange& e) {
    if (e.t3 < e.t2 || e.t4 < e.t1) return false;
    const int64_t rtt = e.rttNs();
    if (rtt < 0 || rtt > 2'000'000'000) return false;
    recent_.push_back(e);
    while (recent_.size() > kWindow) recent_.pop_front();
    ++accepted_;
    return true;
}

void PhoneClock::addOneWay(int64_t t1, int64_t t2) {
    oneWay_.push_back(t2 - t1);
    while (oneWay_.size() > kWindow) oneWay_.pop_front();
}

int64_t PhoneClock::offsetNs() const {
    if (recent_.empty()) return oneWay_.empty() ? 0 : *std::min_element(oneWay_.begin(), oneWay_.end());
    return std::min_element(recent_.begin(), recent_.end(), [](const auto& a, const auto& b) { return a.rttNs() < b.rttNs(); })->offsetNs();
}

int64_t PhoneClock::rttNs() const {
    if (recent_.empty()) return 0;
    return std::min_element(recent_.begin(), recent_.end(), [](const auto& a, const auto& b) { return a.rttNs() < b.rttNs(); })->rttNs();
}

void PhoneClock::reset() {
    recent_.clear();
    oneWay_.clear();
    accepted_ = 0;
}

CaptureTime windowCaptureTime(const PhoneClock& clock, int64_t capturePhoneNs, int64_t receivedNs) {
    CaptureTime t;
    if (!clock.synced()) {
        t.ns = receivedNs;
        t.source = "arrival";
        return t;
    }
    t.source = "clock";
    t.ns = capturePhoneNs + clock.offsetNs();
    if (t.ns > receivedNs) {
        t.ns = receivedNs;
        t.clamped = true;
    }
    return t;
}

// ---- events -----------------------------------------------------------------------------------
const char* toString(PhoneEvent::Kind k) {
    switch (k) {
    case PhoneEvent::Kind::connected: return "connected";
    case PhoneEvent::Kind::disconnected: return "disconnected";
    case PhoneEvent::Kind::markers: return "markers";
    case PhoneEvent::Kind::shoot: return "shoot";
    }
    return "?";
}

void orderPhoneEvents(std::vector<PhoneEvent>& events) {
    auto begin = events.begin();
    while (begin != events.end()) {
        if (begin->kind != PhoneEvent::Kind::markers) {
            ++begin;
            continue;
        }
        auto end = begin;
        while (end != events.end() && end->kind == PhoneEvent::Kind::markers) ++end;
        std::stable_sort(begin, end, [](const PhoneEvent& a, const PhoneEvent& b) { return a.captureNs < b.captureNs; });
        begin = end;
    }
}

// ---- the eye ----------------------------------------------------------------------------------
PhoneEye::PhoneEye(Screens screens, MarkerLayout layout, PhoneEyeConfig config)
    : screens_(std::move(screens)), layout_(std::move(layout)), config_(std::move(config)), gate_(screens_.layout.referenceEye) {
    validateScreens(screens_);
    if (layout_.markers.empty()) throw std::invalid_argument("the phone's eye needs a layout of markers");
    if (!(config_.staleNs > 0 && config_.lostNs > config_.staleNs)) throw std::invalid_argument("phone: lost must follow stale");
    if (config_.predictionCapNs < 0 || config_.predictionCapNs > 100'000'000)
        throw std::invalid_argument("phone: the prediction is at most 100 ms (SPEC 10.7)");
    if (config_.displayLatencyNs < 0 || config_.displayLatencyNs > 100'000'000) throw std::invalid_argument("phone: display latency 0..100 ms");
    if (!(config_.noiseFloorM > 0 && config_.noiseFloorM < 0.05) || !(config_.accel > 0 && config_.accel <= 100) ||
        !(config_.gateSigma >= 0 && config_.gateSigma <= 100))
        throw std::invalid_argument("phone: invalid Kalman settings");
    if (!(config_.restMps >= 0 && config_.fullMps > config_.restMps)) throw std::invalid_argument("phone: invalid prediction speeds");
    if (config_.resumeNs < 0 || config_.maxGapNs <= 0 || config_.maxMessageAgeNs <= 0 || !(config_.orientationTimeConstantS >= 0))
        throw std::invalid_argument("phone: invalid times");
    for (const auto& v : config_.volumes)
        if (isEmpty(v)) throw std::invalid_argument("phone: empty eye volume");
    if (screens_.hasObservationVolume) config_.volumes.push_back(screens_.observationVolume);
    shown_ = rawEye_ = screens_.layout.referenceEye;
}

void PhoneEye::setMaterialVolumes(std::vector<EyeBox> volumes) {
    for (const auto& v : volumes)
        if (isEmpty(v)) throw std::invalid_argument("phone: empty eye volume");
    if (screens_.hasObservationVolume) volumes.push_back(screens_.observationVolume);
    config_.volumes = std::move(volumes);
}

void PhoneEye::apply(const PhoneEvent& e) {
    switch (e.kind) {
    case PhoneEvent::Kind::connected:
        // A new connection (or the same phone again): the filter and the solver's memory start over;
        // the eye stays where it was held until the first usable pose, then joins over resumeNs.
        status_.connected = true;
        status_.device = e.device;
        ++connection_;
        connectedNs_ = e.ns;
        havePose_ = haveKalman_ = havePrevious_ = false;
        gatedRun_ = 0;
        lastFedNs_ = 0;
        return;
    case PhoneEvent::Kind::disconnected:
        status_.connected = false;
        havePose_ = haveKalman_ = havePrevious_ = false;
        return;
    case PhoneEvent::Kind::markers: markers(e); return;
    case PhoneEvent::Kind::shoot: return; // the game's (window_app.cpp)
    }
}

void PhoneEye::markers(const PhoneEvent& e) {
    if (!status_.connected) return; // after a disconnection nothing of that connection counts
    PhoneEyeStatus& s = status_;
    ++s.messages;
    s.lastMessageNs = e.ns;
    s.lastSeq = e.frame.seq;
    s.timeSource = e.timeSource;
    s.markersSeen = int(e.frame.markers.size());
    s.lastOk = false;
    s.markersUsed = 0;
    // Time order (SPEC 10.7, T09): a capture that is not newer than the last one used is never used
    // again (a repeated or reordered message), and one already too old at its arrival is not used.
    if (e.captureNs <= lastFedNs_) {
        ++s.outOfOrder;
        s.lastReason = "out_of_order";
        return;
    }
    if (e.ns - e.captureNs > config_.maxMessageAgeNs) {
        ++s.tooOld;
        s.lastReason = "too_old";
        return;
    }
    lastFedNs_ = e.captureNs;
    const MarkerPose* previous = havePrevious_ && e.captureNs - previousNs_ <= config_.previousPoseMaxAgeNs ? &previous_ : nullptr;
    MarkerPose pose;
    try {
        pose = estimateMarkerPose(layout_, e.frame.markers, e.frame.intrinsics, config_.pose, previous);
    } catch (const std::exception&) {
        pose.ok = false;
        pose.reason = "bad_intrinsics";
    }
    s.markersUsed = int(pose.usedIds.size());
    s.rmsPx = pose.rmsPx;
    s.maxPx = pose.maxPx;
    s.planar = pose.planar;
    s.positionSigmaMm = pose.positionSigmaM * 1e3;
    s.rotationSigmaDeg = pose.rotationSigmaDeg;
    if (!pose.ok) {
        ++s.failures;
        ++s.failureReasons[pose.reason];
        s.lastReason = pose.reason;
        return;
    }
    previous_ = pose;
    previousNs_ = e.captureNs;
    havePrevious_ = true;
    // Kalman per axis at the capture time, the pose's own uncertainty as the measurement noise.
    const double z[3] = {pose.position().x, pose.position().y, pose.position().z};
    const double sigma = std::max(pose.positionSigmaM * config_.noiseScale, config_.noiseFloorM), r = sigma * sigma;
    const double q = config_.accel * config_.accel;
    const bool restart = !haveKalman_ || e.captureNs - kalmanNs_ > config_.maxGapNs;
    const double dt = restart ? 0 : double(e.captureNs - kalmanNs_) * 1e-9;
    bool gated = false;
    if (!restart && config_.gateSigma > 0) {
        for (size_t i = 0; i < 3 && !gated; ++i) {
            const Axis& k = kalman_[i];
            const double p00 = k.p00 + dt * (2 * k.p01 + dt * k.p11) + q * dt * dt * dt / 3;
            const double innovation = z[i] - (k.p + k.v * dt);
            gated = innovation * innovation > config_.gateSigma * config_.gateSigma * (p00 + r);
        }
        // A jump (one marker detected where it is not: any square fits some pose) is left out; three
        // in a row are the phone really moving: start again there.
        if (gated && ++gatedRun_ < 3) {
            ++s.gated;
            s.lastReason = "gated";
            return;
        }
    }
    gatedRun_ = 0;
    for (size_t i = 0; i < 3; ++i) {
        Axis& k = kalman_[i];
        if (restart || gated) {
            k = Axis{z[i], 0, r, 0, 0.25}; // velocity unknown: (0.5 m/s)^2
            continue;
        }
        k.p += k.v * dt;
        const double p00 = k.p00 + dt * (2 * k.p01 + dt * k.p11) + q * dt * dt * dt / 3;
        const double p01 = k.p01 + dt * k.p11 + q * dt * dt / 2;
        const double p11 = k.p11 + q * dt;
        const double g0 = p00 / (p00 + r), g1 = p01 / (p00 + r), innovation = z[i] - k.p;
        k.p += g0 * innovation;
        k.v += g1 * innovation;
        k.p00 = (1 - g0) * p00;
        k.p01 = (1 - g0) * p01;
        k.p11 = p11 - g1 * p01;
    }
    haveKalman_ = true;
    kalmanNs_ = e.captureNs;
    // The orientation, smoothed on its own (the game and the framing only, SPEC 10.7).
    std::array<double, 4> nq = quaternion(pose.worldFromCamera.r);
    if (!haveOrientation_ || config_.orientationTimeConstantS == 0 || e.captureNs <= orientationNs_) {
        orientation_ = nq;
    } else {
        double d = 0;
        for (size_t i = 0; i < 4; ++i) d += orientation_[i] * nq[i];
        if (d < 0)
            for (double& v : nq) v = -v;
        const double a = 1 - std::exp(-double(e.captureNs - orientationNs_) * 1e-9 / config_.orientationTimeConstantS);
        double n = 0;
        for (size_t i = 0; i < 4; ++i) {
            orientation_[i] += a * (nq[i] - orientation_[i]);
            n += orientation_[i] * orientation_[i];
        }
        for (double& v : orientation_) v /= std::sqrt(n);
    }
    haveOrientation_ = true;
    orientationNs_ = e.captureNs;
    intrinsics_ = e.frame.intrinsics;
    orientationDeg_ = e.frame.orientationDeg;
    rawEye_ = pose.position();
    poseSeq_ = e.frame.seq;
    poseArrivalNs_ = e.ns;
    havePose_ = true;
    ++s.poses;
    s.lastOk = true;
    s.lastReason.clear();
    s.lastPoseCaptureNs = e.captureNs;
}

RenderEye PhoneEye::frame(int64_t nowNs) {
    RenderEye r;
    r.cycle = ++cycle_;
    r.renderNs = nowNs;
    r.source = EyeSource::phone;
    r.zMode = ZAxisMode::tracked; // SPEC 10.7: no depth-axis mode, no gain
    r.zBlend = 1;
    r.targetGeneration = connection_;
    r.observationSequence = havePose_ ? poseSeq_ : 0;
    r.observedNs = havePose_ ? status_.lastPoseCaptureNs : 0;
    r.completedNs = havePose_ ? poseArrivalNs_ : 0;
    r.rawWorldM = r.measuredWorldM = rawEye_;
    r.filteredWorldM = haveKalman_ ? Vec3{kalman_[0].p, kalman_[1].p, kalman_[2].p} : rawEye_;
    r.accepted = status_.lastOk;
    PhoneEyeStatus& s = status_;
    s.poseAgeMs = havePose_ ? double(nowNs - s.lastPoseCaptureNs) * 1e-6 : -1;
    Vec3 real = shown_;
    if (!s.connected) {
        s.state = "phone_disconnected";
        s.reason.clear();
        r.selection = "phone_disconnected_hold";
        holding_ = true;
        resuming_ = false;
    } else if (havePose_ && haveKalman_ && nowNs - s.lastPoseCaptureNs <= config_.staleNs) {
        const Vec3 v{kalman_[0].v, kalman_[1].v, kalman_[2].v};
        const int64_t dt = std::clamp<int64_t>(nowNs + config_.displayLatencyNs - kalmanNs_, 0, config_.predictionCapNs);
        const double weight = std::clamp((portal::length(v) - config_.restMps) / (config_.fullMps - config_.restMps), 0.0, 1.0);
        const Vec3 tracked = r.filteredWorldM + v * (weight * double(dt) * 1e-9);
        r.velocityWorldMps = v;
        r.extrapolationNs = dt;
        r.extrapolationWeight = weight;
        r.selection = weight > 0 && dt > 0 ? "phone_tracking_predicted" : "phone_tracking";
        if (holding_) {
            // Back after a hold (SPEC 10.7: no jump, 0.3 s like 10.3's recovery).
            holding_ = false;
            resuming_ = config_.resumeNs > 0 && portal::length(tracked - shown_) > 0;
            resumeFrom_ = shown_;
            resumeStartNs_ = nowNs;
        }
        real = tracked;
        if (resuming_) {
            const double t = double(nowNs - resumeStartNs_) / double(config_.resumeNs);
            if (t >= 1) resuming_ = false;
            else {
                real = resumeFrom_ + (tracked - resumeFrom_) * smoothstep(t);
                r.selection += "_returning";
            }
        }
        s.state = "tracking";
        s.reason.clear();
    } else {
        // No fresh usable pose: hold the last eye. The reason says whether messages still arrive.
        const int64_t since = havePose_ ? s.lastPoseCaptureNs : connectedNs_;
        const bool lost = nowNs - since >= config_.lostNs;
        const bool messages = s.lastMessageNs >= connectedNs_ && s.messages > 0 && nowNs - s.lastMessageNs <= config_.staleNs;
        s.state = lost ? "phone_lost" : "phone_stale";
        s.reason = messages ? "no_markers" : "no_messages";
        r.selection = s.state + "_hold";
        holding_ = true;
        resuming_ = false;
    }
    r.state = s.state;
    r.rejectionReason = s.reason.empty() ? (s.lastOk ? "" : s.lastReason) : s.reason;
    shown_ = real;
    r.realWorldM = real;
    // One gate for every surface with the stereo mode's rule: inside the box is out of range.
    const EyeGate::Result gated = gate_.update(real, checkObservation(screens_, config_.volumes, real, ViewRule::stereo));
    r.renderEyeWorldM = gated.eye;
    if (gated.outsideEyebox && s.state == "tracking") {
        r.state = s.state = "outside_eyebox";
        s.reason = gated.reason;
        r.selection = "outside_eyebox_hold: " + gated.reason;
    }
    view_.valid = haveOrientation_ && s.connected;
    view_.worldFromCamera.r = rotation(orientation_);
    view_.worldFromCamera.t = r.renderEyeWorldM;
    view_.intrinsics = intrinsics_;
    view_.orientationDeg = orientationDeg_;
    view_.captureNs = s.lastPoseCaptureNs;
    return r;
}

// ---- log --------------------------------------------------------------------------------------
struct PhoneLog::Impl {
    std::ofstream out;
};

PhoneLog::PhoneLog(const std::string& path) : impl_(std::make_unique<Impl>()) {
    impl_->out.open(path, std::ios::trunc);
    if (!impl_->out) throw std::runtime_error("cannot write the phone log " + path);
}
PhoneLog::~PhoneLog() = default;

void PhoneLog::event(const PhoneEvent& e, const PhoneEyeStatus& after) {
    std::ostringstream o;
    o << "{\"v\":1,\"kind\":\"" << toString(e.kind) << "\",\"ns\":" << e.ns;
    if (e.kind == PhoneEvent::Kind::connected) o << ",\"device\":" << quote(e.device);
    if (e.kind == PhoneEvent::Kind::markers) {
        const PhoneMarkersFrame& f = e.frame;
        const CameraIntrinsics& k = f.intrinsics;
        o << ",\"capture_ns\":" << e.captureNs << ",\"time_source\":" << quote(e.timeSource) << ",\"seq\":" << f.seq
          << ",\"t_capture_ns\":" << f.capturePhoneNs << ",\"image\":[" << k.width << ',' << k.height << "],\"intrinsics\":[" << num(k.fx) << ','
          << num(k.fy) << ',' << num(k.cx) << ',' << num(k.cy) << "],\"distortion\":[";
        for (size_t i = 0; i < k.distortion.size(); ++i) o << (i ? "," : "") << num(k.distortion[i]);
        o << "],\"orientation\":" << f.orientationDeg << ",\"markers\":[";
        for (size_t i = 0; i < f.markers.size(); ++i) {
            o << (i ? "," : "") << "{\"id\":" << f.markers[i].id << ",\"corners\":[";
            for (size_t c = 0; c < 4; ++c) o << (c ? "," : "") << '[' << num(f.markers[i].corners[c].x) << ',' << num(f.markers[i].corners[c].y) << ']';
            o << "]}";
        }
        o << "],\"pose\":{\"ok\":" << (after.lastOk ? "true" : "false") << ",\"reason\":" << quote(after.lastReason) << ",\"used\":" << after.markersUsed
          << ",\"rms_px\":" << num(after.rmsPx) << ",\"max_px\":" << num(after.maxPx) << ",\"sigma_mm\":" << num(after.positionSigmaMm)
          << ",\"sigma_deg\":" << num(after.rotationSigmaDeg) << "}";
    }
    o << "}\n";
    impl_->out << o.str();
    impl_->out.flush();
}

void PhoneLog::frame(int64_t nowNs, const RenderEye& eye) {
    impl_->out << "{\"v\":1,\"kind\":\"frame\",\"ns\":" << nowNs << ",\"state\":" << quote(eye.state) << ",\"eye_m\":" << vec(eye.renderEyeWorldM) << "}\n";
}

namespace {
int64_t whole(const Json* v, const std::string& what) {
    if (!v || !v->isNumber()) throw std::runtime_error("phone log: " + what + " must be an integer");
    const std::string& t = v->numberText();
    size_t used = 0;
    const long long x = std::stoll(t, &used);
    if (used != t.size()) throw std::runtime_error("phone log: " + what + " must be an integer");
    return x;
}
double real(const Json& v) {
    if (v.isNull()) return std::numeric_limits<double>::quiet_NaN();
    if (!v.isNumber()) throw std::runtime_error("phone log: a number is expected");
    return v.number();
}
} // namespace

std::vector<PhoneLogEntry> readPhoneLog(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read the phone log " + path);
    std::vector<PhoneLogEntry> out;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        const Json j = Json::parse(line);
        const Json* kind = j.find("kind");
        if (!kind || !kind->isString() || whole(j.find("v"), "v") != 1) throw std::runtime_error("phone log: not a version 1 line");
        PhoneLogEntry e;
        const std::string& k = kind->string();
        if (k == "frame") {
            e.frame = true;
            e.frameNs = whole(j.find("ns"), "ns");
        } else if (k == "connected" || k == "disconnected") {
            e.event.kind = k == "connected" ? PhoneEvent::Kind::connected : PhoneEvent::Kind::disconnected;
            e.event.ns = whole(j.find("ns"), "ns");
            if (const Json* d = j.find("device"); d && d->isString()) e.event.device = d->string();
        } else if (k == "markers") {
            PhoneEvent& ev = e.event;
            ev.kind = PhoneEvent::Kind::markers;
            ev.ns = whole(j.find("ns"), "ns");
            ev.captureNs = whole(j.find("capture_ns"), "capture_ns");
            ev.timeSource = j.find("time_source")->string();
            ev.frame.seq = uint64_t(whole(j.find("seq"), "seq"));
            ev.frame.capturePhoneNs = whole(j.find("t_capture_ns"), "t_capture_ns");
            const auto& image = j.find("image")->items();
            const auto& k4 = j.find("intrinsics")->items();
            CameraIntrinsics& in4 = ev.frame.intrinsics;
            in4.width = int(whole(&image.at(0), "image"));
            in4.height = int(whole(&image.at(1), "image"));
            in4.fx = real(k4.at(0));
            in4.fy = real(k4.at(1));
            in4.cx = real(k4.at(2));
            in4.cy = real(k4.at(3));
            for (const Json& d : j.find("distortion")->items()) in4.distortion.push_back(real(d));
            ev.frame.orientationDeg = int(whole(j.find("orientation"), "orientation"));
            for (const Json& m : j.find("markers")->items()) {
                MarkerDetection d;
                d.id = int(whole(m.find("id"), "id"));
                const auto& corners = m.find("corners")->items();
                for (size_t c = 0; c < 4; ++c) d.corners[c] = {real(corners.at(c).items().at(0)), real(corners.at(c).items().at(1))};
                ev.frame.markers.push_back(d);
            }
        } else throw std::runtime_error("phone log: unknown kind " + k);
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<RenderEye> replayPhoneLog(const Screens& screens, const MarkerLayout& layout, const PhoneEyeConfig& config,
                                      const std::vector<PhoneLogEntry>& entries) {
    PhoneEye eye(screens, layout, config);
    std::vector<RenderEye> out;
    for (const PhoneLogEntry& e : entries) {
        if (e.frame) out.push_back(eye.frame(e.frameNs));
        else eye.apply(e.event);
    }
    return out;
}

} // namespace madoverse
