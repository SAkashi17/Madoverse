// madoverse-eye-tune: compares eye settings on one recording (SPEC 10.4). Replays a landmark log
// (written by the Window with --record in camera mode) through warm-started PnP and the eye
// provider once per setting, rendering at a fixed rate, and reports static jitter, lag, overshoot
// after stops and the staircase ratio side by side. Jitter and lag are always reported together.
// It reads files only; it never opens a camera and writes nothing but the report.
#include "madoverse/tracking.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/core.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace madoverse;

namespace {

constexpr int64_t kMs = 1'000'000;

void usage(std::ostream& out) {
    out << "madoverse-eye-tune (--landmarks LANDMARKS_CSV --calibration TRACKING_CALIBRATION | --synthetic)\n"
           "    --screens SCREENS_JSON [--viewer VIEWER_JSON] [--camera-id ID] [--variants VARIANTS_JSON]\n"
           "    [--render-hz 60] [--output REPORT_JSON] [--eyes-dir DIR (each variant's render eyes: DIR/NAME.csv, render-eye log)]\n"
           "  Replays the landmarks once per setting and prints a JSON report (stdout and --output).\n"
           "  VARIANTS_JSON: {\"variants\": [{\"name\": \"a\", \"min_cutoff_hz\": 1, \"beta\": 0, \"d_cutoff_hz\": 1,\n"
           "    \"z_mode\": \"fixed\", \"extrapolation_ms\": 100, \"warm_start\": true, \"prediction\": \"measurement\"|\"display\",\n"
           "    \"display_latency_ms\": 0}, ...]} (omitted keys: defaults).\n"
           "  Without --variants: the One Euro tuning steps of SPEC 10.4 (beta 0 at 1 Hz, lower min_cutoff,\n"
           "  then beta x10 steps), each with fixed z and 100 ms extrapolation, plus the current defaults.\n"
           "  Jitter counts still periods only after 10 time constants of the slowest filter (settling is lag, not\n"
           "  jitter): hold still for at least 10 s when recording.\n"
           "  --synthetic: a generated recording (8 s still, 0.3 m/s, 8 s still, 0.15 m/s back, 8 s still; 0.3 px\n"
           "  noise, 30 Hz) for checking the tool itself. It is not a hardware measurement.\n"
           "Exit codes: 0 ok, 1 usage or input error.\n";
}

struct Variant {
    std::string name;
    portal::OneEuroConfig filter;
    ZAxisMode zMode = ZAxisMode::fixed;
    double extrapolationMs = 100;
    bool warmStart = true;
    bool predictToDisplay = false; // SPEC 10.4: "display" carries the eye to render time + displayLatencyMs
    double displayLatencyMs = 0;
    double displaySmoothingMs = 0; // SPEC 10.4: the shown eye's spring (0: off)
    bool kalman = false;           // SPEC 10.4: estimator "kalman" (or "imm") instead of the One Euro output
    bool imm = false;
    double immStillMps = 0.01, immSwitchS = 0.3;
    double kalmanNoiseMm = 3, kalmanNoiseZMm = 10, kalmanAccel = 2;
    double zSmoothedGain = 0.5, zSmoothingHz = 0.3, zSmoothingBeta = 0, zSmoothingDHz = 1; // eye_z_mode smoothed (SPEC 10.6)
    bool zSmoothingKalman = false, zSmoothingAdaptive = false;
    double zKalmanNoiseMm = 60, zKalmanAccel = 1, zAdaptiveMaxHz = 4, zAdaptiveSlowMps = 0.05, zAdaptiveFastMps = 0.2;
    double kalmanGateSigma = 0, zStepLimitMm = 0, edgeExtrapolationMs = 100;
    double predictionRestMps = 0.04, predictionFullMps = 0.12; // the speed weight of the prediction
};

std::vector<Variant> defaultVariants() {
    std::vector<Variant> out;
    Variant current;
    current.name = "current_defaults";
    current.zMode = ZAxisMode::tracked;
    current.extrapolationMs = 0;
    current.warmStart = false;
    out.push_back(current); // the M6 behaviour: One Euro 1 Hz / beta 4, tracked z, no extrapolation
    for (double cutoff : {1.0, 0.5, 0.25})
        for (double beta : {0.0, 0.04, 0.4, 4.0}) {
            Variant v;
            std::ostringstream name;
            name << "cutoff_" << cutoff << "_beta_" << beta;
            v.name = name.str();
            v.filter = {cutoff, beta, 1.0};
            out.push_back(v);
        }
    return out;
}

std::vector<Variant> readVariants(const std::string& path) {
    cv::FileStorage fs(path, cv::FileStorage::READ | cv::FileStorage::FORMAT_JSON);
    if (!fs.isOpened()) throw std::runtime_error("cannot read variants: " + path);
    const auto list = fs["variants"];
    if (!list.isSeq() || list.size() == 0) throw std::runtime_error("variants must be a non-empty array");
    std::vector<Variant> out;
    for (const auto& n : list) {
        Variant v;
        if (!n["name"].isString()) throw std::runtime_error("every variant needs a name");
        v.name = std::string(n["name"]);
        auto number = [&](const char* key, double& value) {
            if (n[key].empty()) return;
            if (!n[key].isReal() && !n[key].isInt()) throw std::runtime_error(v.name + ": " + key + " must be a number");
            value = double(n[key]);
        };
        number("min_cutoff_hz", v.filter.minCutoffHz);
        number("beta", v.filter.beta);
        number("d_cutoff_hz", v.filter.derivativeCutoffHz);
        number("extrapolation_ms", v.extrapolationMs);
        if (!n["z_mode"].empty()) v.zMode = zAxisModeFromString(std::string(n["z_mode"]));
        if (!n["warm_start"].empty()) v.warmStart = int(n["warm_start"]) != 0;
        if (!n["prediction"].empty()) {
            const std::string p = std::string(n["prediction"]);
            if (p != "measurement" && p != "display") throw std::runtime_error(v.name + ": prediction must be measurement or display");
            v.predictToDisplay = p == "display";
        }
        number("display_latency_ms", v.displayLatencyMs);
        number("display_smoothing_ms", v.displaySmoothingMs);
        if (!n["estimator"].empty()) {
            const std::string e = std::string(n["estimator"]);
            if (e != "one_euro" && e != "kalman" && e != "imm") throw std::runtime_error(v.name + ": estimator must be one_euro, kalman or imm");
            v.kalman = e != "one_euro";
            v.imm = e == "imm";
        }
        number("kalman_noise_mm", v.kalmanNoiseMm);
        number("kalman_noise_z_mm", v.kalmanNoiseZMm);
        number("kalman_accel", v.kalmanAccel);
        number("imm_still_mps", v.immStillMps);
        number("imm_switch_s", v.immSwitchS);
        number("z_smoothed_gain", v.zSmoothedGain);
        number("z_smoothing_hz", v.zSmoothingHz);
        number("z_smoothing_beta", v.zSmoothingBeta);
        number("z_smoothing_d_hz", v.zSmoothingDHz);
        number("z_kalman_noise_mm", v.zKalmanNoiseMm);
        number("z_kalman_accel", v.zKalmanAccel);
        number("z_smoothing_max_hz", v.zAdaptiveMaxHz);
        number("z_speed_slow_mps", v.zAdaptiveSlowMps);
        number("z_speed_fast_mps", v.zAdaptiveFastMps);
        if (!n["z_smoothing"].empty()) {
            const std::string z = std::string(n["z_smoothing"]);
            if (z != "one_euro" && z != "kalman" && z != "adaptive")
                throw std::runtime_error(v.name + ": z_smoothing must be one_euro, kalman or adaptive");
            v.zSmoothingKalman = z == "kalman";
            v.zSmoothingAdaptive = z == "adaptive";
        }
        number("kalman_gate_sigma", v.kalmanGateSigma);
        number("z_step_limit_mm", v.zStepLimitMm);
        number("edge_extrapolation_ms", v.edgeExtrapolationMs);
        number("prediction_rest_mps", v.predictionRestMps);
        number("prediction_full_mps", v.predictionFullMps);
        out.push_back(v);
    }
    return out;
}

// A generated recording seen by a camera above the anchor surface: still, 0.3 m/s to the right,
// still, 0.15 m/s back, still. Noise is Gaussian on every landmark coordinate.
std::pair<portal::TrackingCalibration, std::vector<LandmarkObservation>> synthetic(double noisePx) {
    portal::TrackingCalibration c;
    c.imageWidth = 640;
    c.imageHeight = 480;
    c.cameraMatrix = {600, 0, 320, 0, 600, 240, 0, 0, 1};
    c.distortion = {0, 0, 0, 0, 0};
    c.worldFromCamera = portal::Mat4::identity();
    c.worldFromCamera.m[0] = -1;  // camera x = -W x (the camera faces the viewer)
    c.worldFromCamera.m[5] = -1;  // camera y = -W y
    c.worldFromCamera.m[13] = 0.22;
    c.approximate = true;
    portal::validateTrackingCalibration(c);
    auto x = [](double s) {
        if (s < 8) return -0.15;
        if (s < 9) return -0.15 + 0.3 * (s - 8);
        if (s < 17) return 0.15;
        if (s < 19) return 0.15 - 0.15 * (s - 17);
        return -0.15;
    };
    std::mt19937 rng(17);
    std::normal_distribution<double> noise(0, noisePx);
    const cv::Matx33d K(c.cameraMatrix.data());
    std::vector<LandmarkObservation> out;
    const int64_t start = 1'000'000'000, period = 33'333'333;
    for (int i = 0; i < 810; ++i) {
        const int64_t t = start + i * period;
        const Vec3 eye{x(double(i) * period * 1e-9), 0.02, 0.85};
        // Head at neutral pose facing the camera: head axes = camera axes.
        const Vec3 eyeCamera{-eye.x, -(eye.y - 0.22), eye.z};
        std::vector<cv::Point3d> points;
        for (const auto& p : c.facePointsHeadM) {
            const Vec3 q = eyeCamera + (p - c.eyeHeadM) * c.faceScale;
            points.emplace_back(q.x, q.y, q.z);
        }
        std::vector<cv::Point2d> pixels;
        cv::projectPoints(points, cv::Vec3d(0, 0, 0), cv::Vec3d(0, 0, 0), K, cv::Mat(c.distortion), pixels);
        LandmarkObservation l;
        l.cameraId = "cam_primary";
        l.frameSequence = uint64_t(i + 1);
        l.receivedNs = t;
        l.completedNs = t + 15 * kMs;
        l.confidence = 0.95;
        for (int k = 0; k < 5; ++k) l.landmarksPx[size_t(k)] = {pixels[size_t(k)].x + noise(rng), pixels[size_t(k)].y + noise(rng)};
        l.rectanglePx = {l.landmarksPx[0][0] - 30, l.landmarksPx[0][1] - 40, 120, 160};
        out.push_back(l);
    }
    return {c, out};
}

struct Frame {
    uint64_t sequence = 0;
    int64_t receivedNs = 0, completedNs = 0;
    std::vector<LandmarkObservation> faces;
};

std::vector<Frame> frames(const std::vector<LandmarkObservation>& all, const std::string& cameraId) {
    std::vector<Frame> out;
    for (const auto& l : all) {
        if (l.cameraId != cameraId) continue;
        if (out.empty() || out.back().sequence != l.frameSequence) {
            Frame f;
            f.sequence = l.frameSequence;
            f.receivedNs = l.receivedNs;
            f.completedNs = l.completedNs;
            out.push_back(f);
        }
        out.back().faces.push_back(l);
    }
    for (size_t i = 1; i < out.size(); ++i)
        if (out[i].receivedNs < out[i - 1].receivedNs) throw std::runtime_error("landmark log frames are not in time order");
    if (out.empty()) throw std::runtime_error("no frames of camera " + cameraId + " in the landmark log");
    return out;
}

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, size_t(std::ceil(q * double(v.size()))) - (q > 0 ? 1 : 0))];
}

struct Measured {
    int64_t ns;
    double x, y;
    double z = 0;
};

// Lateral (x, y) position of the measured eye at time t, linearly interpolated.
bool measuredAt(const std::vector<Measured>& m, int64_t t, double& x, double& y) {
    if (m.empty() || t < m.front().ns || t > m.back().ns) return false;
    const auto it = std::lower_bound(m.begin(), m.end(), t, [](const Measured& a, int64_t b) { return a.ns < b; });
    if (it == m.begin()) {
        x = it->x;
        y = it->y;
        return true;
    }
    const Measured& b = *it;
    const Measured& a = *(it - 1);
    if (b.ns - a.ns > 200 * kMs) return false; // a gap is not interpolated
    const double s = double(t - a.ns) / double(b.ns - a.ns);
    x = a.x + s * (b.x - a.x);
    y = a.y + s * (b.y - a.y);
    return true;
}

std::string number(double v) {
    if (!std::isfinite(v)) return "null";
    std::ostringstream out;
    out << std::setprecision(6) << v;
    return out.str();
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

struct Result {
    double settleS = 0;
    double jitterX = NAN, jitterY = NAN, jitterZ = NAN, jitterLateral = NAN;
    size_t staticSamples = 0, movingSamples = 0;
    double lagMs = NAN, overshootMm = 0, stairRatio = 0, extrapolatedRatio = 0;
    double jerkMm = 0; // RMS second difference of the render eye (lateral) per render cycle while moving: judder
    double wobbleMm = 0; // RMS lateral distance, while moving, from the smoothed measured path shifted by the lag: swaying around it
    double depthErrorMm = 0, depthJerkMm = 0; // render eye z against the smoothed measured z (no shift); RMS second difference of z
    double depthLagMs = NAN; // while the distance changes (over 8 cm/s): the shift of the measured z that best matches the render z
};

Result evaluate(const Variant& v, const Screens& screens, std::optional<double> zRef, const portal::TrackingCalibration& calibration,
                const std::vector<Frame>& input, double renderHz, const portal::TrackingConfig& base, const std::string& eyesPath = "") {
    EyeProviderConfig config;
    config.tracking = base;
    config.tracking.filter = v.filter;
    config.zMode = v.zMode;
    config.eyeZRefM = zRef;
    config.extrapolationCapNs = int64_t(std::llround(v.extrapolationMs * 1e6));
    config.predictToDisplay = v.predictToDisplay;
    config.displayLatencyNs = int64_t(std::llround(v.displayLatencyMs * 1e6));
    config.displaySmoothingNs = int64_t(std::llround(v.displaySmoothingMs * 1e6));
    config.kalman = v.kalman;
    config.kalmanNoiseM = {v.kalmanNoiseMm * 1e-3, v.kalmanNoiseMm * 1e-3, v.kalmanNoiseZMm * 1e-3};
    config.kalmanAccel = v.kalmanAccel;
    config.imm = v.imm;
    config.immStillMps = v.immStillMps;
    config.immSwitchS = v.immSwitchS;
    config.zSmoothedGain = v.zSmoothedGain;
    config.zSmoothing.minCutoffHz = v.zSmoothingHz;
    config.zSmoothing.beta = v.zSmoothingBeta;
    config.zSmoothing.derivativeCutoffHz = v.zSmoothingDHz;
    config.zSmoothingKalman = v.zSmoothingKalman;
    config.zSmoothingAdaptive = v.zSmoothingAdaptive;
    config.zAdaptiveMaxHz = v.zAdaptiveMaxHz;
    config.zAdaptiveSlowMps = v.zAdaptiveSlowMps;
    config.zAdaptiveFastMps = v.zAdaptiveFastMps;
    config.zKalmanNoiseM = v.zKalmanNoiseMm * 1e-3;
    config.zKalmanAccel = v.zKalmanAccel;
    config.kalmanGateSigma = v.kalmanGateSigma;
    config.zStepLimitM = v.zStepLimitMm * 1e-3;
    config.edgeExtrapolationNs = int64_t(std::llround(v.edgeExtrapolationMs * 1e6));
    config.extrapolationRestMps = v.predictionRestMps;
    config.extrapolationFullMps = v.predictionFullMps;
    EyeProvider provider(screens, config);
    MonoObservationBuilder builder(calibration, v.warmStart);
    std::vector<Observation> observations;
    for (const auto& f : input) observations.push_back(builder.build(f.sequence, f.faces, f.receivedNs, f.completedNs));
    // The measured eye of each accepted observation (before the z mode) is the reference path.
    std::vector<Measured> measured;
    std::vector<RenderEye> eyes;
    const int64_t period = int64_t(1e9 / renderHz);
    size_t next = 0;
    uint64_t lastSequence = 0;
    for (int64_t t = input.front().receivedNs; t <= input.back().completedNs + 300 * kMs; t += period) {
        while (next < observations.size() && observations[next].completedNs <= t) provider.observe(observations[next++]);
        const RenderEye r = provider.frame(t);
        if (r.accepted && r.observationSequence != lastSequence && r.source != EyeSource::none) {
            lastSequence = r.observationSequence;
            if (measured.empty() || r.observedNs > measured.back().ns)
                measured.push_back({r.observedNs, r.measuredWorldM.x, r.measuredWorldM.y, r.measuredWorldM.z});
        }
        eyes.push_back(r);
    }
    if (!eyesPath.empty()) { // every render cycle, as the Window's render-eye log
        RenderEyeLog log(eyesPath);
        for (const auto& r : eyes) log.write(r);
    }
    Result out;
    // Still periods count only after the slowest filter has settled (10 time constants: e^-10 of a step remains).
    const double tau = 1 / (2 * M_PI * std::min(v.filter.minCutoffHz, v.zMode == ZAxisMode::smoothed ? config.zSmoothing.minCutoffHz : 1e9));
    out.settleS = std::max(0.5, 10 * tau);
    const int64_t settleNs = int64_t(out.settleS * 1e9);
    if (measured.size() < 10) return out;
    // Static and moving parts from a 9-observation running median of the measured path.
    std::vector<double> smoothX(measured.size()), smoothY(measured.size());
    for (size_t i = 0; i < measured.size(); ++i) {
        std::vector<double> wx, wy;
        for (size_t j = (i >= 4 ? i - 4 : 0); j <= std::min(measured.size() - 1, i + 4); ++j) {
            wx.push_back(measured[j].x);
            wy.push_back(measured[j].y);
        }
        std::nth_element(wx.begin(), wx.begin() + long(wx.size() / 2), wx.end());
        std::nth_element(wy.begin(), wy.begin() + long(wy.size() / 2), wy.end());
        smoothX[i] = wx[wx.size() / 2];
        smoothY[i] = wy[wy.size() / 2];
    }
    // Speed over +-0.15 s of the smoothed path; still below 2 cm/s, moving above 10 cm/s.
    std::vector<int> motion(measured.size(), 0); // 0 unknown, 1 still, 2 moving
    for (size_t i = 0; i < measured.size(); ++i) {
        size_t a = i, b = i;
        while (a > 0 && measured[i].ns - measured[a - 1].ns <= 150 * kMs) --a;
        while (b + 1 < measured.size() && measured[b + 1].ns - measured[i].ns <= 150 * kMs) ++b;
        if (b == a) continue;
        const double speed = std::hypot(smoothX[b] - smoothX[a], smoothY[b] - smoothY[a]) / (double(measured[b].ns - measured[a].ns) * 1e-9);
        motion[i] = speed < 0.02 ? 1 : speed > 0.10 ? 2 : 0;
    }
    std::vector<int64_t> stillSince(measured.size(), 0);
    for (size_t i = 0; i < measured.size(); ++i)
        if (motion[i] == 1) stillSince[i] = i && motion[i - 1] == 1 ? stillSince[i - 1] : measured[i].ns;
    auto settled = [&](int64_t t) {
        const auto it = std::lower_bound(measured.begin(), measured.end(), t, [](const Measured& m, int64_t b) { return m.ns < b; });
        if (it == measured.end() || it == measured.begin()) return false;
        const size_t i = size_t(it - measured.begin());
        return motion[i] == 1 && t - stillSince[i] >= settleNs;
    };
    auto motionAt = [&](int64_t t) {
        const auto it = std::lower_bound(measured.begin(), measured.end(), t, [](const Measured& m, int64_t b) { return m.ns < b; });
        if (it == measured.end() || it == measured.begin()) return 0;
        return motion[size_t(it - measured.begin())];
    };
    // Jitter: standard deviation of the render eye inside each still run (at least 0.5 s), pooled.
    double sx = 0, sy = 0, sz = 0;
    size_t count = 0, stairs = 0, extrapolated = 0, jerkCount = 0;
    double jerkSum = 0;
    std::vector<const RenderEye*> run;
    auto closeRun = [&] {
        if (run.size() >= size_t(renderHz / 2)) {
            double mx = 0, my = 0, mz = 0;
            for (const auto* r : run) {
                mx += r->renderEyeWorldM.x;
                my += r->renderEyeWorldM.y;
                mz += r->renderEyeWorldM.z;
            }
            mx /= double(run.size());
            my /= double(run.size());
            mz /= double(run.size());
            for (const auto* r : run) {
                sx += (r->renderEyeWorldM.x - mx) * (r->renderEyeWorldM.x - mx);
                sy += (r->renderEyeWorldM.y - my) * (r->renderEyeWorldM.y - my);
                sz += (r->renderEyeWorldM.z - mz) * (r->renderEyeWorldM.z - mz);
            }
            count += run.size();
        }
        run.clear();
    };
    for (size_t i = 0; i < eyes.size(); ++i) {
        const RenderEye& r = eyes[i];
        const int m = r.state == "tracking" ? motionAt(r.renderNs) : 0;
        if (m == 1 && settled(r.renderNs)) run.push_back(&r);
        else closeRun();
        if (m == 2) {
            ++out.movingSamples;
            if (i >= 2 && eyes[i - 1].state == "tracking" && eyes[i - 2].state == "tracking") {
                const Vec3 d2 = r.renderEyeWorldM - eyes[i - 1].renderEyeWorldM * 2.0 + eyes[i - 2].renderEyeWorldM;
                jerkSum += d2.x * d2.x + d2.y * d2.y;
                ++jerkCount;
            }
            if (i && portal::length(r.renderEyeWorldM - eyes[i - 1].renderEyeWorldM) == 0) ++stairs;
            if (r.extrapolationNs > 0 && r.extrapolationWeight > 0) ++extrapolated;
        }
    }
    closeRun();
    if (count) {
        out.jitterX = std::sqrt(sx / double(count)) * 1e3;
        out.jitterY = std::sqrt(sy / double(count)) * 1e3;
        out.jitterZ = std::sqrt(sz / double(count)) * 1e3;
        out.jitterLateral = std::hypot(out.jitterX, out.jitterY);
    }
    out.staticSamples = count;
    if (out.movingSamples) {
        out.stairRatio = double(stairs) / double(out.movingSamples);
        if (jerkCount) out.jerkMm = std::sqrt(jerkSum / double(jerkCount)) * 1e3;
        out.extrapolatedRatio = double(extrapolated) / double(out.movingSamples);
    }
    // Lag: the shift of the measured path (receipt time) that best matches the render eye while moving.
    double best = INFINITY;
    for (int ms = -250; ms <= 1000; ++ms) { // negative: the render eye leads (prediction to the display)
        double sum = 0;
        size_t n = 0;
        for (const auto& r : eyes) {
            if (r.state != "tracking" || motionAt(r.renderNs) != 2) continue;
            double x, y;
            if (!measuredAt(measured, r.renderNs - int64_t(ms) * kMs, x, y)) continue;
            sum += (r.renderEyeWorldM.x - x) * (r.renderEyeWorldM.x - x) + (r.renderEyeWorldM.y - y) * (r.renderEyeWorldM.y - y);
            ++n;
        }
        if (n >= 10 && sum / double(n) < best) {
            best = sum / double(n);
            out.lagMs = ms;
        }
    }
    // Wobble: with the lag removed, how far the render eye sways around the smoothed measured path
    // (the 9-observation running median), while moving.
    if (std::isfinite(out.lagMs)) {
        std::vector<Measured> smooth(measured.size());
        for (size_t i = 0; i < measured.size(); ++i) smooth[i] = {measured[i].ns, smoothX[i], smoothY[i]};
        double sum = 0;
        size_t n = 0;
        for (const auto& r : eyes) {
            if (r.state != "tracking" || motionAt(r.renderNs) != 2) continue;
            double x, y;
            if (!measuredAt(smooth, r.renderNs - int64_t(out.lagMs) * kMs, x, y)) continue;
            sum += (r.renderEyeWorldM.x - x) * (r.renderEyeWorldM.x - x) + (r.renderEyeWorldM.y - y) * (r.renderEyeWorldM.y - y);
            ++n;
        }
        if (n) out.wobbleMm = std::sqrt(sum / double(n)) * 1e3;
    }
    // Depth: the render eye's z against the measured z smoothed (9-observation running median), and its steps.
    {
        std::vector<Measured> smoothZ(measured.size());
        for (size_t i = 0; i < measured.size(); ++i) {
            std::vector<double> w;
            for (size_t j = (i >= 4 ? i - 4 : 0); j <= std::min(measured.size() - 1, i + 4); ++j) w.push_back(measured[j].z);
            std::nth_element(w.begin(), w.begin() + long(w.size() / 2), w.end());
            smoothZ[i] = {measured[i].ns, w[w.size() / 2], 0};
        }
        double sum = 0, jerk = 0;
        size_t n = 0, nj = 0;
        for (size_t i = 0; i < eyes.size(); ++i) {
            const RenderEye& r = eyes[i];
            if (r.state != "tracking") continue;
            double z, unused;
            if (measuredAt(smoothZ, r.renderNs, z, unused)) {
                sum += (r.renderEyeWorldM.z - z) * (r.renderEyeWorldM.z - z);
                ++n;
            }
            if (i >= 2 && eyes[i - 1].state == "tracking" && eyes[i - 2].state == "tracking") {
                const double d2 = r.renderEyeWorldM.z - 2 * eyes[i - 1].renderEyeWorldM.z + eyes[i - 2].renderEyeWorldM.z;
                jerk += d2 * d2;
                ++nj;
            }
        }
        if (n) out.depthErrorMm = std::sqrt(sum / double(n)) * 1e3;
        if (nj) out.depthJerkMm = std::sqrt(jerk / double(nj)) * 1e3;
        // Depth lag: where the smoothed measured z changes by more than 8 cm/s (over +-0.15 s).
        std::vector<char> zMoving(smoothZ.size(), 0);
        for (size_t i = 0; i < smoothZ.size(); ++i) {
            size_t a = i, b = i;
            while (a > 0 && smoothZ[i].ns - smoothZ[a - 1].ns <= 150 * kMs) --a;
            while (b + 1 < smoothZ.size() && smoothZ[b + 1].ns - smoothZ[i].ns <= 150 * kMs) ++b;
            if (b > a) zMoving[i] = std::abs(smoothZ[b].x - smoothZ[a].x) / (double(smoothZ[b].ns - smoothZ[a].ns) * 1e-9) > 0.08;
        }
        auto movingZAt = [&](int64_t t) {
            const auto it = std::lower_bound(smoothZ.begin(), smoothZ.end(), t, [](const Measured& m, int64_t b) { return m.ns < b; });
            return it != smoothZ.end() && it != smoothZ.begin() && zMoving[size_t(it - smoothZ.begin())];
        };
        double best = INFINITY;
        for (int ms = -250; ms <= 1000; ms += 2) {
            double sumLag = 0;
            size_t count = 0;
            for (const auto& r : eyes) {
                if (r.state != "tracking" || !movingZAt(r.renderNs)) continue;
                double z, unused;
                if (!measuredAt(smoothZ, r.renderNs - int64_t(ms) * kMs, z, unused)) continue;
                sumLag += (r.renderEyeWorldM.z - z) * (r.renderEyeWorldM.z - z);
                ++count;
            }
            if (count >= 20 && sumLag / double(count) < best) {
                best = sumLag / double(count);
                out.depthLagMs = ms;
            }
        }
    }
    // Overshoot: after each move -> still change, how far the render eye passes the resting place
    // along the direction of the move (within 1 s).
    for (size_t i = 1; i < measured.size(); ++i) {
        if (!(motion[i] == 1 && motion[i - 1] != 1)) continue;
        size_t a = i, e = i;
        while (a > 0 && motion[a - 1] != 1 && measured[i].ns - measured[a - 1].ns <= 1000 * kMs) --a;
        while (e + 1 < measured.size() && motion[e + 1] == 1) ++e;
        if (a == i || e - i < 10) continue;
        double rx = 0, ry = 0;
        for (size_t j = i; j <= e; ++j) {
            rx += measured[j].x;
            ry += measured[j].y;
        }
        rx /= double(e - i + 1);
        ry /= double(e - i + 1);
        const double dx = rx - smoothX[a], dy = ry - smoothY[a], len = std::hypot(dx, dy);
        if (len < 0.03) continue;
        for (const auto& r : eyes) {
            if (r.renderNs < measured[i].ns || r.renderNs > measured[i].ns + 1000 * kMs) continue;
            const double along = ((r.renderEyeWorldM.x - rx) * dx + (r.renderEyeWorldM.y - ry) * dy) / len;
            out.overshootMm = std::max(out.overshootMm, along * 1e3);
        }
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    std::map<std::string, std::string> o;
    bool syntheticInput = false;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--help" || key == "-h") {
            usage(std::cout);
            return 0;
        }
        if (key == "--synthetic") {
            syntheticInput = true;
            continue;
        }
        static const std::set<std::string> known{"--landmarks", "--calibration", "--screens", "--viewer", "--camera-id",
                                                 "--variants",  "--render-hz",   "--output",  "--tracking-config", "--eyes-dir"};
        if (!known.count(key) || i + 1 >= argc) {
            usage(std::cerr);
            return 1;
        }
        o[key] = argv[++i];
    }
    try {
        if (!o.count("--screens") || (syntheticInput == (o.count("--landmarks") > 0)) || (!syntheticInput && !o.count("--calibration"))) {
            usage(std::cerr);
            return 1;
        }
        const Screens screens = loadScreens(o["--screens"]);
        std::optional<double> zRef;
        if (o.count("--viewer")) zRef = loadViewerConfig(o["--viewer"]).eyeZRefM;
        const double renderHz = o.count("--render-hz") ? std::stod(o["--render-hz"]) : 60.0;
        if (!(renderHz >= 10 && renderHz <= 240)) throw std::runtime_error("render rate must be 10..240 Hz");
        portal::TrackingConfig base;
        if (o.count("--tracking-config")) base = portal::loadTrackingConfig(o["--tracking-config"]);
        portal::TrackingCalibration calibration;
        std::vector<LandmarkObservation> landmarks;
        if (syntheticInput) std::tie(calibration, landmarks) = synthetic(0.3);
        else {
            calibration = portal::loadTrackingCalibration(o["--calibration"]);
            landmarks = readLandmarkLog(o["--landmarks"]);
        }
        const std::vector<Frame> input = frames(landmarks, o.count("--camera-id") ? o["--camera-id"] : "cam_primary");
        const std::vector<Variant> variants = o.count("--variants") ? readVariants(o["--variants"]) : defaultVariants();
        std::vector<double> gaps;
        size_t withFace = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            if (i) gaps.push_back(double(input[i].receivedNs - input[i - 1].receivedNs) / 1e6);
            for (const auto& f : input[i].faces)
                if (f.candidateIndex >= 0) {
                    ++withFace;
                    break;
                }
        }
        const double seconds = double(input.back().receivedNs - input.front().receivedNs) * 1e-9;
        std::ostringstream out;
        out << "{\"tool\":\"madoverse-eye-tune\",\"schema_version\":1,\"input\":{\"source\":"
            << quote(syntheticInput ? "synthetic (not a hardware measurement)" : o["--landmarks"]) << ",\"frames\":" << input.size()
            << ",\"frames_with_face\":" << withFace << ",\"seconds\":" << number(seconds)
            << ",\"frame_hz\":" << number(seconds > 0 ? double(input.size() - 1) / seconds : 0) << ",\"frame_gap_ms\":{\"p50\":"
            << number(percentile(gaps, 0.5)) << ",\"p95\":" << number(percentile(gaps, 0.95)) << ",\"max\":" << number(percentile(gaps, 1.0))
            << "}},\"render_hz\":" << number(renderHz)
            << ",\"note\":\"jitter: standard deviation of the render eye while still; lag: shift of the measured path (the observation "
               "time: capture time stamp where known, else receipt) that best matches the render eye while moving; overshoot: largest pass beyond a resting place "
               "along the preceding move; stair_ratio: moving render cycles whose eye did not change\",\"variants\":[";
        for (size_t i = 0; i < variants.size(); ++i) {
            const Variant& v = variants[i];
            const Result r = evaluate(v, screens, zRef, calibration, input, renderHz, base,
                                      o.count("--eyes-dir") ? (std::filesystem::path(o["--eyes-dir"]) / (v.name + ".csv")).string() : "");
            out << (i ? "," : "") << "{\"name\":" << quote(v.name) << ",\"settings\":{\"min_cutoff_hz\":" << number(v.filter.minCutoffHz)
                << ",\"beta\":" << number(v.filter.beta) << ",\"d_cutoff_hz\":" << number(v.filter.derivativeCutoffHz)
                << ",\"z_mode\":" << quote(toString(v.zMode)) << ",\"extrapolation_ms\":" << number(v.extrapolationMs)
                << ",\"warm_start\":" << (v.warmStart ? "true" : "false") << ",\"prediction\":" << quote(v.predictToDisplay ? "display" : "measurement")
                << ",\"display_latency_ms\":" << number(v.displayLatencyMs) << ",\"display_smoothing_ms\":" << number(v.displaySmoothingMs)
                << ",\"estimator\":" << quote(v.imm ? "imm" : v.kalman ? "kalman" : "one_euro") << ",\"kalman_noise_mm\":" << number(v.kalmanNoiseMm)
                << ",\"kalman_accel\":" << number(v.kalmanAccel) << ",\"z_smoothed_gain\":" << number(v.zSmoothedGain)
                << ",\"z_smoothing_hz\":" << number(v.zSmoothingHz) << ",\"z_smoothing_beta\":" << number(v.zSmoothingBeta)
                << ",\"z_smoothing\":" << quote(v.zSmoothingAdaptive ? "adaptive" : v.zSmoothingKalman ? "kalman" : "one_euro") << ",\"z_kalman_noise_mm\":" << number(v.zKalmanNoiseMm) << ",\"kalman_gate_sigma\":" << number(v.kalmanGateSigma)
                << ",\"z_step_limit_mm\":" << number(v.zStepLimitMm) << ",\"edge_extrapolation_ms\":" << number(v.edgeExtrapolationMs)
                << ",\"prediction_rest_mps\":" << number(v.predictionRestMps) << ",\"prediction_full_mps\":" << number(v.predictionFullMps)
                << "},\"static_jitter_mm\":{\"x\":" << number(r.jitterX)
                << ",\"y\":" << number(r.jitterY) << ",\"z\":" << number(r.jitterZ) << ",\"lateral\":" << number(r.jitterLateral)
                << "},\"static_render_cycles\":" << r.staticSamples << ",\"settle_s\":" << number(r.settleS) << ",\"lag_ms\":" << number(r.lagMs)
                << ",\"moving_render_cycles\":" << r.movingSamples << ",\"overshoot_mm\":" << number(r.overshootMm)
                << ",\"stair_ratio\":" << number(r.stairRatio) << ",\"jerk_mm\":" << number(r.jerkMm) << ",\"wobble_mm\":" << number(r.wobbleMm) << ",\"depth_error_mm\":" << number(r.depthErrorMm)
                << ",\"depth_jerk_mm\":" << number(r.depthJerkMm) << ",\"depth_lag_ms\":" << number(r.depthLagMs) << ",\"extrapolated_ratio\":" << number(r.extrapolatedRatio) << '}';
        }
        out << "]}\n";
        std::cout << out.str();
        if (o.count("--output")) {
            std::ofstream file(o["--output"]);
            file << out.str();
            if (!file) throw std::runtime_error("cannot write " + o["--output"]);
        }
    } catch (const std::exception& e) {
        std::cerr << "madoverse-eye-tune: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
