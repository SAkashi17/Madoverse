#include "madoverse/runtime.hpp"

#include "madoverse/mode.hpp"
#include "portal/geometry.hpp"

#include <opencv2/core.hpp>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

// The keys of "viewpoint" (and of each viewpoint_profiles entry), in the order they are written.
const std::vector<std::string> kViewpointKeys{"eye_z_mode", "render_time_extrapolation_ms", "prediction", "display_latency_ms", "display_smoothing_ms", "estimator", "kalman_noise_mm", "kalman_accel", "z_smoothed_gain", "z_smoothing_hz", "z_smoothing_beta", "z_smoothing", "z_kalman_noise_mm", "z_kalman_accel", "z_smoothing_max_hz", "z_speed_slow_mps", "z_speed_fast_mps", "kalman_gate_sigma", "z_step_limit_mm", "edge_extrapolation_ms", "prediction_rest_mps", "prediction_full_mps", "imm_still_mps", "imm_switch_s", "gain", "edge_dim"};

double number(const cv::FileNode& n, const std::string& key) {
    require(n.isInt() || n.isReal(), "runtime: expected number " + key);
    const double v = static_cast<double>(n);
    require(std::isfinite(v), "runtime: nonfinite " + key);
    return v;
}

// Reads the keys present in v over c; returns them. Messages name viewpoint.KEY.
std::vector<std::string> readViewpoint(const cv::FileNode& v, ViewpointSettings& c) {
    std::vector<std::string> present;
    for (const auto& n : v) {
        require(std::find(kViewpointKeys.begin(), kViewpointKeys.end(), n.name()) != kViewpointKeys.end(), "unknown runtime key: viewpoint." + n.name());
        present.push_back(n.name());
    }
    if (!v["eye_z_mode"].empty()) {
        require(v["eye_z_mode"].isString(), "runtime: viewpoint.eye_z_mode must be a string");
        c.eyeZMode = static_cast<std::string>(v["eye_z_mode"]);
    }
    if (!v["render_time_extrapolation_ms"].empty())
        c.renderTimeExtrapolationMs = number(v["render_time_extrapolation_ms"], "viewpoint.render_time_extrapolation_ms");
    if (!v["prediction"].empty()) {
        require(v["prediction"].isString(), "runtime: viewpoint.prediction must be a string");
        c.prediction = static_cast<std::string>(v["prediction"]);
    }
    if (!v["display_latency_ms"].empty()) c.displayLatencyMs = number(v["display_latency_ms"], "viewpoint.display_latency_ms");
    if (!v["display_smoothing_ms"].empty()) c.displaySmoothingMs = number(v["display_smoothing_ms"], "viewpoint.display_smoothing_ms");
    if (!v["z_smoothing"].empty()) {
        require(v["z_smoothing"].isString(), "runtime: viewpoint.z_smoothing must be a string");
        c.zSmoothing = static_cast<std::string>(v["z_smoothing"]);
    }
    if (!v["estimator"].empty()) {
        require(v["estimator"].isString(), "runtime: viewpoint.estimator must be a string");
        c.estimator = static_cast<std::string>(v["estimator"]);
    }
    if (!v["kalman_noise_mm"].empty()) {
        const auto n = v["kalman_noise_mm"];
        require(n.isSeq() && n.size() == 3, "runtime: viewpoint.kalman_noise_mm must be three numbers");
        for (int i = 0; i < 3; ++i) c.kalmanNoiseMm[size_t(i)] = number(n[i], "viewpoint.kalman_noise_mm");
    }
    if (!v["kalman_accel"].empty()) c.kalmanAccel = number(v["kalman_accel"], "viewpoint.kalman_accel");
    if (!v["z_smoothed_gain"].empty()) c.zSmoothedGain = number(v["z_smoothed_gain"], "viewpoint.z_smoothed_gain");
    if (!v["z_smoothing_hz"].empty()) c.zSmoothingHz = number(v["z_smoothing_hz"], "viewpoint.z_smoothing_hz");
    if (!v["z_smoothing_beta"].empty()) c.zSmoothingBeta = number(v["z_smoothing_beta"], "viewpoint.z_smoothing_beta");
    if (!v["z_kalman_noise_mm"].empty()) c.zKalmanNoiseMm = number(v["z_kalman_noise_mm"], "viewpoint.z_kalman_noise_mm");
    if (!v["z_kalman_accel"].empty()) c.zKalmanAccel = number(v["z_kalman_accel"], "viewpoint.z_kalman_accel");
    if (!v["z_smoothing_max_hz"].empty()) c.zSmoothingMaxHz = number(v["z_smoothing_max_hz"], "viewpoint.z_smoothing_max_hz");
    if (!v["z_speed_slow_mps"].empty()) c.zSpeedSlowMps = number(v["z_speed_slow_mps"], "viewpoint.z_speed_slow_mps");
    if (!v["z_speed_fast_mps"].empty()) c.zSpeedFastMps = number(v["z_speed_fast_mps"], "viewpoint.z_speed_fast_mps");
    if (!v["kalman_gate_sigma"].empty()) c.kalmanGateSigma = number(v["kalman_gate_sigma"], "viewpoint.kalman_gate_sigma");
    if (!v["z_step_limit_mm"].empty()) c.zStepLimitMm = number(v["z_step_limit_mm"], "viewpoint.z_step_limit_mm");
    if (!v["edge_extrapolation_ms"].empty()) c.edgeExtrapolationMs = number(v["edge_extrapolation_ms"], "viewpoint.edge_extrapolation_ms");
    if (!v["prediction_rest_mps"].empty()) c.predictionRestMps = number(v["prediction_rest_mps"], "viewpoint.prediction_rest_mps");
    if (!v["prediction_full_mps"].empty()) c.predictionFullMps = number(v["prediction_full_mps"], "viewpoint.prediction_full_mps");
    if (!v["imm_still_mps"].empty()) c.immStillMps = number(v["imm_still_mps"], "viewpoint.imm_still_mps");
    if (!v["imm_switch_s"].empty()) c.immSwitchS = number(v["imm_switch_s"], "viewpoint.imm_switch_s");
    if (!v["gain"].empty()) {
        const auto g = v["gain"];
        require(g.isSeq() && g.size() == 3, "runtime: viewpoint.gain must be three numbers");
        for (int i = 0; i < 3; ++i) c.viewpointGain[size_t(i)] = number(g[i], "viewpoint.gain");
    }
    if (!v["edge_dim"].empty()) c.edgeDim = number(v["edge_dim"], "viewpoint.edge_dim");
    return present;
}

// A path as a JSON string (paths may hold quotes or backslashes; other values here never do).
std::string quotedPath(const std::string& s) {
    std::string out = "\"";
    for (const char ch : s) {
        if (ch == '"' || ch == '\\') out += '\\';
        if (static_cast<unsigned char>(ch) < 0x20) continue;
        out += ch;
    }
    return out + '"';
}

// The given keys of v as a JSON object.
std::string viewpointJson(const ViewpointSettings& c, const std::vector<std::string>& keys) {
    std::ostringstream out;
    out << std::setprecision(10);
    auto q = [](const std::string& v) { return '"' + v + '"'; };
    auto triple = [](const std::array<double, 3>& a) {
        std::ostringstream t;
        t << std::setprecision(10) << '[' << a[0] << ", " << a[1] << ", " << a[2] << ']';
        return t.str();
    };
    out << '{';
    for (size_t i = 0; i < keys.size(); ++i) {
        const std::string& k = keys[i];
        out << (i ? ", " : "") << q(k) << ": ";
        if (k == "eye_z_mode") out << q(c.eyeZMode);
        else if (k == "render_time_extrapolation_ms") out << c.renderTimeExtrapolationMs;
        else if (k == "prediction") out << q(c.prediction);
        else if (k == "display_latency_ms") out << c.displayLatencyMs;
        else if (k == "display_smoothing_ms") out << c.displaySmoothingMs;
        else if (k == "estimator") out << q(c.estimator);
        else if (k == "kalman_noise_mm") out << triple(c.kalmanNoiseMm);
        else if (k == "kalman_accel") out << c.kalmanAccel;
        else if (k == "z_smoothed_gain") out << c.zSmoothedGain;
        else if (k == "z_smoothing_hz") out << c.zSmoothingHz;
        else if (k == "z_smoothing_beta") out << c.zSmoothingBeta;
        else if (k == "z_smoothing") out << q(c.zSmoothing);
        else if (k == "z_kalman_noise_mm") out << c.zKalmanNoiseMm;
        else if (k == "z_kalman_accel") out << c.zKalmanAccel;
        else if (k == "z_smoothing_max_hz") out << c.zSmoothingMaxHz;
        else if (k == "z_speed_slow_mps") out << c.zSpeedSlowMps;
        else if (k == "z_speed_fast_mps") out << c.zSpeedFastMps;
        else if (k == "kalman_gate_sigma") out << c.kalmanGateSigma;
        else if (k == "z_step_limit_mm") out << c.zStepLimitMm;
        else if (k == "edge_extrapolation_ms") out << c.edgeExtrapolationMs;
        else if (k == "prediction_rest_mps") out << c.predictionRestMps;
        else if (k == "prediction_full_mps") out << c.predictionFullMps;
        else if (k == "imm_still_mps") out << c.immStillMps;
        else if (k == "imm_switch_s") out << c.immSwitchS;
        else if (k == "gain") out << triple(c.viewpointGain);
        else if (k == "edge_dim") out << c.edgeDim;
        else throw std::logic_error("viewpointJson: " + k);
    }
    out << '}';
    return out.str();
}
} // namespace

int64_t RuntimeConfig::renderPeriodNs() const { return static_cast<int64_t>(std::llround(1e9 / renderTargetHz)); }

int64_t RuntimeConfig::frameSetDeadlineNs() const {
    return static_cast<int64_t>(std::llround(frameSetDeadlineRenderPeriods * 1e9 / renderTargetHz));
}

void validateRuntimeConfig(const RuntimeConfig& c) {
    require(c.listenHost == "127.0.0.1", "listen.host must be 127.0.0.1 (loopback only, SPEC 7.2)");
    require(c.port > 0 && c.port <= 65535, "listen.port must be 1..65535");
    require(std::isfinite(c.renderTargetHz) && c.renderTargetHz >= 1 && c.renderTargetHz <= 240, "render_target_hz must be 1..240");
    require(c.jpegQuality >= 1 && c.jpegQuality <= 100, "jpeg_quality must be 1..100");
    require(c.maxInflightRenderCycles >= 1 && c.maxInflightRenderCycles <= 3, "max_inflight_render_cycles must be 1..3");
    require(c.pboSlotsPerSurface >= c.maxInflightRenderCycles && c.pboSlotsPerSurface <= 8,
            "pbo_slots_per_surface must cover max_inflight_render_cycles (<= 8)");
    require(c.maxBuildingFrameSets >= 1 && c.maxBuildingFrameSets <= 8, "max_building_frame_sets must be 1..8");
    require(std::isfinite(c.frameSetDeadlineRenderPeriods) && c.frameSetDeadlineRenderPeriods >= 1 &&
                c.frameSetDeadlineRenderPeriods <= 30,
            "frame_set_deadline_render_periods must be 1..30");
    require(c.maxRetainedFrameSets >= 1 && c.maxRetainedFrameSets <= 32, "max_retained_frame_sets must be 1..32");
    require(c.encoderWorkers >= 1 && c.encoderWorkers <= 8, "encoder_workers must be 1..8");
    if (c.encoderCpus != "auto" && c.encoderCpus != "all") parseCpuList(c.encoderCpus);
    require(c.maxOwnedGpuBytes >= (1ull << 20), "max_owned_gpu_bytes must be at least 1 MiB");
    require(c.maxRetainedJpegBytes >= (1ull << 20), "max_retained_jpeg_bytes must be at least 1 MiB");
    require(c.maxHttpConnections >= 2 && c.maxHttpConnections <= 128, "max_http_connections must be 2..128");
    require(c.httpSendTimeoutMs >= 10 && c.httpSendTimeoutMs <= 10000, "http_send_timeout_ms must be 10..10000");
    require(c.maxDecodedCandidateFramesPerAsset >= 1 && c.maxDecodedCandidateFramesPerAsset <= 16,
            "max_decoded_candidate_frames_per_asset must be 1..16");
    require(c.maxMediaCpuBytes >= (16ull << 20), "max_media_cpu_bytes must be at least 16 MiB");
    require(c.videoTransferPolicy == "bt1886" || c.videoTransferPolicy == "as_srgb", "video_transfer_policy must be bt1886 or as_srgb");
    require(std::isfinite(c.audioVolumeDb) && c.audioVolumeDb >= -60 && c.audioVolumeDb <= 0, "audio.volume_db must be -60..0");
    require(c.audioBackend == "default" || c.audioBackend == "null", "audio.backend must be default or null");
    require(std::isfinite(c.duckDuringVoiceDb) && c.duckDuringVoiceDb <= 0 && c.duckDuringVoiceDb >= -60, "audio.duck_during_voice_db must be -60..0");
    require(std::isfinite(c.duckAutoReleaseS) && c.duckAutoReleaseS > 0 && c.duckAutoReleaseS <= 600, "audio.duck_auto_release_s must be 0..600");
    require(!c.libraryDir.empty(), "library_dir must not be empty");
    require(c.startupScene == "last_used" || c.startupScene == "none" ||
                (!c.startupScene.empty() && c.startupScene.find('/') == std::string::npos && c.startupScene[0] != '.'),
            "startup_scene must be last_used, none or a pack id");
    require(c.sceneTransition == "fade_black_500ms" || c.sceneTransition == "none", "scene_transition must be fade_black_500ms or none");
    require(c.studioPort >= 0 && c.studioPort <= 65535 && (c.studioPort == 0 || c.studioPort != c.port), "studio_port must be 0..65535 and not the Window's port");
    require(c.eyeZMode == "auto" || c.eyeZMode == "fixed" || c.eyeZMode == "smoothed" || c.eyeZMode == "tracked",
            "viewpoint.eye_z_mode must be auto, fixed, smoothed or tracked");
    require(std::isfinite(c.renderTimeExtrapolationMs) && c.renderTimeExtrapolationMs >= 0 && c.renderTimeExtrapolationMs <= 200,
            "viewpoint.render_time_extrapolation_ms must be 0..200");
    require(c.prediction == "measurement" || c.prediction == "display", "viewpoint.prediction must be measurement or display");
    require(std::isfinite(c.displayLatencyMs) && c.displayLatencyMs >= 0 && c.displayLatencyMs <= 100,
            "viewpoint.display_latency_ms must be 0..100");
    require(std::isfinite(c.displaySmoothingMs) && c.displaySmoothingMs >= 0 && c.displaySmoothingMs <= 200,
            "viewpoint.display_smoothing_ms must be 0..200");
    require(c.estimator == "one_euro" || c.estimator == "kalman" || c.estimator == "imm", "viewpoint.estimator must be one_euro, kalman or imm");
    require(std::isfinite(c.immStillMps) && c.immStillMps > 0 && c.immStillMps <= 1 && std::isfinite(c.immSwitchS) && c.immSwitchS > 0 &&
                c.immSwitchS <= 10,
            "viewpoint.imm_still_mps must be in (0, 1] and imm_switch_s in (0, 10]");
    require(std::isfinite(c.zSmoothedGain) && c.zSmoothedGain >= 0 && c.zSmoothedGain <= 1, "viewpoint.z_smoothed_gain must be 0..1");
    require(std::isfinite(c.zSmoothingHz) && c.zSmoothingHz >= 0.05 && c.zSmoothingHz <= 5, "viewpoint.z_smoothing_hz must be 0.05..5");
    require(std::isfinite(c.zSmoothingBeta) && c.zSmoothingBeta >= 0 && c.zSmoothingBeta <= 200, "viewpoint.z_smoothing_beta must be 0..200");
    require(c.zSmoothing == "one_euro" || c.zSmoothing == "kalman" || c.zSmoothing == "adaptive", "viewpoint.z_smoothing must be one_euro, kalman or adaptive");
    require(std::isfinite(c.zSmoothingMaxHz) && c.zSmoothingMaxHz >= c.zSmoothingHz && c.zSmoothingMaxHz <= 50,
            "viewpoint.z_smoothing_max_hz must be z_smoothing_hz..50");
    require(std::isfinite(c.zSpeedSlowMps) && std::isfinite(c.zSpeedFastMps) && c.zSpeedSlowMps >= 0 && c.zSpeedFastMps > c.zSpeedSlowMps &&
                c.zSpeedFastMps <= 5,
            "viewpoint.z_speed_slow_mps and z_speed_fast_mps must be 0 <= slow < fast <= 5");
    require(std::isfinite(c.zKalmanNoiseMm) && c.zKalmanNoiseMm > 0 && c.zKalmanNoiseMm <= 500, "viewpoint.z_kalman_noise_mm must be in (0, 500]");
    require(std::isfinite(c.zKalmanAccel) && c.zKalmanAccel > 0 && c.zKalmanAccel <= 50, "viewpoint.z_kalman_accel must be in (0, 50]");
    require(std::isfinite(c.kalmanGateSigma) && c.kalmanGateSigma >= 0 && c.kalmanGateSigma <= 100, "viewpoint.kalman_gate_sigma must be 0..100");
    require(std::isfinite(c.zStepLimitMm) && c.zStepLimitMm >= 0 && c.zStepLimitMm <= 1000, "viewpoint.z_step_limit_mm must be 0..1000");
    require(std::isfinite(c.edgeExtrapolationMs) && c.edgeExtrapolationMs >= 0 && c.edgeExtrapolationMs <= 500, "viewpoint.edge_extrapolation_ms must be 0..500");
    require(std::isfinite(c.predictionRestMps) && std::isfinite(c.predictionFullMps) && c.predictionRestMps >= 0 &&
                c.predictionFullMps > c.predictionRestMps && c.predictionFullMps <= 5,
            "viewpoint.prediction_rest_mps must be >= 0 and below prediction_full_mps (at most 5)");
    for (double n : c.kalmanNoiseMm) require(std::isfinite(n) && n > 0 && n <= 100, "viewpoint.kalman_noise_mm must be in (0, 100] per axis");
    require(std::isfinite(c.kalmanAccel) && c.kalmanAccel > 0 && c.kalmanAccel <= 100, "viewpoint.kalman_accel must be in (0, 100]");
    for (double g : c.viewpointGain) require(std::isfinite(g) && g >= 0.5 && g <= 3, "viewpoint.gain must be 0.5..3 per axis");
    require(std::isfinite(c.edgeDim) && c.edgeDim >= 0 && c.edgeDim <= 1, "viewpoint.edge_dim must be 0..1");
    require(std::isfinite(c.motionMaxCostMs) && c.motionMaxCostMs > 0 && c.motionMaxCostMs <= 100, "motion.max_cost_ms must be in (0, 100]");
    require(std::isfinite(c.rainScale) && c.rainScale >= 0 && c.rainScale <= 2, "glass_drops.scale must be 0..2");
    require(isExperienceMode(c.experience), "experience must be window or stereo");
    for (const auto& [mode, path] : c.experienceScreens) {
        require(isExperienceMode(mode), "experience_screens." + mode + ": not a mode (window or stereo)");
        require(!path.empty(), "experience_screens." + mode + " must name a screens file");
    }
    const auto& ph = c.phone;
    require(ph.interface.size() <= 15 && std::all_of(ph.interface.begin(), ph.interface.end(), [](char ch) {
                return std::isalnum(static_cast<unsigned char>(ch)) || ch == '.' || ch == '_' || ch == '-';
            }),
            "phone.interface must be an interface name such as en0");
    require(ph.port > 0 && ph.port <= 65535 && ph.port != c.port && ph.port != c.studioPort, "phone.port must be 1..65535 and not the Window's or the Studio's port");
    require(std::isfinite(ph.pairingCodeTtlS) && ph.pairingCodeTtlS >= 30 && ph.pairingCodeTtlS <= 3600, "phone.pairing_code_ttl_s must be 30..3600");
    require(std::isfinite(ph.staleMs) && ph.staleMs >= 20 && ph.staleMs <= 2000, "phone.stale_ms must be 20..2000");
    require(std::isfinite(ph.lostS) && ph.lostS >= 0.2 && ph.lostS <= 30 && ph.lostS * 1000 > ph.staleMs, "phone.lost_s must be 0.2..30 and longer than stale_ms");
    require(!ph.markers.empty() || ph.screenMarkers.enabled,
            "phone.markers must name the markers' layout (markers-stereo.json), or phone.screen_markers be enabled");
    const auto& sm = ph.screenMarkers;
    require(std::isfinite(sm.sizeM) && sm.sizeM >= 0.01 && sm.sizeM <= 0.1, "phone.screen_markers.size_m must be 0.01..0.1");
    require(std::isfinite(sm.insetM) && sm.insetM >= sm.sizeM / 6 && sm.insetM <= 0.05,
            "phone.screen_markers.inset_m must be size_m / 6 (the white border) .. 0.05");
    require(std::isfinite(sm.seamGapM) && (sm.seamGapM == 0 || (sm.seamGapM >= sm.insetM && sm.seamGapM <= 0.2)),
            "phone.screen_markers.seam_gap_m must be 0 (in the corners) or inset_m .. 0.2");
    require(sm.firstId >= 0 && sm.firstId <= 46, "phone.screen_markers.first_id must be 0..46 (aruco_4x4_50)");
    require(ph.calibration.minSamples >= 30 && ph.calibration.minSamples <= 2000, "phone.calibration.min_samples must be 30..2000");
    require(std::isfinite(ph.calibration.maxS) && ph.calibration.maxS >= 5 && ph.calibration.maxS <= 120, "phone.calibration.max_s must be 5..120");
    const auto& rs = c.remoteSurfaces;
    require(rs.interface.size() <= 15 && std::all_of(rs.interface.begin(), rs.interface.end(), [](char ch) {
                return std::isalnum(static_cast<unsigned char>(ch)) || ch == '.' || ch == '_' || ch == '-';
            }),
            "remote_surfaces.interface must be an interface name such as bridge0");
    require(rs.port > 0 && rs.port <= 65535 && rs.port != c.port && rs.port != c.studioPort && rs.port != ph.port,
            "remote_surfaces.port must be 1..65535 and not the Window's, the Studio's or the phone's port");
    require(std::isfinite(rs.budgetMs) && rs.budgetMs >= 0 && rs.budgetMs <= 100, "remote_surfaces.budget_ms must be 0..100");
    require(std::isfinite(rs.pairingCodeTtlS) && rs.pairingCodeTtlS >= 30 && rs.pairingCodeTtlS <= 3600, "remote_surfaces.pairing_code_ttl_s must be 30..3600");
    require(rs.surfaces.size() <= 8, "remote_surfaces.surfaces: at most 8");
    for (size_t i = 0; i < rs.surfaces.size(); ++i) {
        require(!rs.surfaces[i].empty() && rs.surfaces[i].size() <= 64, "remote_surfaces.surfaces: ids of 1..64 characters");
        require(std::find(rs.surfaces.begin(), rs.surfaces.begin() + long(i), rs.surfaces[i]) == rs.surfaces.begin() + long(i),
                "remote_surfaces.surfaces: " + rs.surfaces[i] + " twice");
    }
    require(std::isfinite(ph.poseInlierPx) && ph.poseInlierPx >= 0.5 && ph.poseInlierPx <= 20, "phone.pose_inlier_px must be 0.5..20");
    require(std::isfinite(ph.poseMaxRmsPx) && ph.poseMaxRmsPx >= 0.2 && ph.poseMaxRmsPx <= ph.poseInlierPx,
            "phone.pose_max_rms_px must be 0.2..pose_inlier_px");
    for (const auto& [name, profile] : c.viewpointProfiles) {
        require(isExperienceMode(name), "viewpoint_profiles." + name + ": not a mode (window or stereo)");
        if (name == "stereo") {
            // SPEC 10.7: the phone's position is used as it is (the Window applies neither in the stereo
            // mode); a profile that sets them otherwise is a mistake worth saying.
            const auto keys = c.viewpointProfileKeys.find(name);
            auto sets = [&](const char* key) {
                return keys != c.viewpointProfileKeys.end() && std::find(keys->second.begin(), keys->second.end(), key) != keys->second.end();
            };
            require(!sets("eye_z_mode") || profile.eyeZMode == "auto", "viewpoint_profiles.stereo: eye_z_mode is not used in the stereo mode (SPEC 10.7)");
            require(!sets("gain") || profile.viewpointGain == std::array<double, 3>{1, 1, 1},
                    "viewpoint_profiles.stereo: gain is [1, 1, 1] in the stereo mode (SPEC 10.7)");
        }
        RuntimeConfig with = c;
        static_cast<ViewpointSettings&>(with) = profile;
        with.viewpointProfiles.clear();
        try {
            validateRuntimeConfig(with);
        } catch (const std::exception& e) {
            throw std::runtime_error("viewpoint_profiles." + name + ": " + e.what());
        }
    }
}

ViewpointSettings RuntimeConfig::viewpointFor(const std::string& profile) const {
    const auto p = viewpointProfiles.find(profile);
    return p == viewpointProfiles.end() ? static_cast<const ViewpointSettings&>(*this) : p->second;
}

RuntimeConfig loadRuntimeConfig(const std::string& path) {
    RuntimeConfig c;
    if (path.empty()) {
        validateRuntimeConfig(c);
        return c;
    }
    try {
        cv::FileStorage fs(path, cv::FileStorage::READ | cv::FileStorage::FORMAT_JSON);
        require(fs.isOpened(), "cannot read runtime settings: " + path);
        const auto root = fs.root();
        const std::set<std::string> known{"schema_version", "app", "listen", "render_target_hz", "jpeg_quality", "encoder_cpus",
                                          "max_inflight_render_cycles", "pbo_slots_per_surface", "max_building_frame_sets",
                                          "frame_set_deadline_render_periods", "max_retained_frame_sets", "encoder_workers",
                                          "max_owned_gpu_bytes", "max_retained_jpeg_bytes", "max_http_connections",
                                          "http_send_timeout_ms", "max_decoded_candidate_frames_per_asset", "max_media_cpu_bytes",
                                          "video_transfer_policy", "audio", "library_dir", "startup_scene", "scene_transition",
                                          "studio_port", "viewpoint", "viewpoint_profiles", "motion", "screen_tilt", "startup_alignment",
                                          "experience", "experience_screens", "phone", "glass_drops", "remote_surfaces"};
        for (const auto& n : root) require(known.count(n.name()) > 0, "unknown runtime key: " + n.name());
        auto number = [&](const cv::FileNode& n, const std::string& key) {
            require(n.isInt() || n.isReal(), "runtime: expected number " + key);
            const double v = static_cast<double>(n);
            require(std::isfinite(v), "runtime: nonfinite " + key);
            return v;
        };
        auto integer = [&](const char* key, int& out) {
            if (root[key].empty()) return;
            const double v = number(root[key], key);
            require(std::floor(v) == v, std::string("runtime: integer required for ") + key);
            out = static_cast<int>(v);
        };
        require(number(root["schema_version"], "schema_version") == 1, "runtime schema_version must be 1");
        if (!root["app"].empty()) require(static_cast<std::string>(root["app"]) == "madoverse_window", "runtime app must be madoverse_window");
        if (!root["listen"].empty()) {
            const auto listen = root["listen"];
            require(listen.isMap(), "runtime listen must be an object");
            if (!listen["host"].empty()) c.listenHost = static_cast<std::string>(listen["host"]);
            if (!listen["port"].empty()) c.port = static_cast<int>(number(listen["port"], "listen.port"));
        }
        if (!root["render_target_hz"].empty()) c.renderTargetHz = number(root["render_target_hz"], "render_target_hz");
        if (!root["frame_set_deadline_render_periods"].empty())
            c.frameSetDeadlineRenderPeriods = number(root["frame_set_deadline_render_periods"], "frame_set_deadline_render_periods");
        integer("jpeg_quality", c.jpegQuality);
        integer("max_inflight_render_cycles", c.maxInflightRenderCycles);
        integer("pbo_slots_per_surface", c.pboSlotsPerSurface);
        integer("max_building_frame_sets", c.maxBuildingFrameSets);
        integer("max_retained_frame_sets", c.maxRetainedFrameSets);
        integer("encoder_workers", c.encoderWorkers);
        if (!root["encoder_cpus"].empty()) {
            require(root["encoder_cpus"].isString(), "runtime: encoder_cpus must be a string");
            c.encoderCpus = static_cast<std::string>(root["encoder_cpus"]);
        }
        integer("max_http_connections", c.maxHttpConnections);
        integer("studio_port", c.studioPort);
        integer("http_send_timeout_ms", c.httpSendTimeoutMs);
        if (!root["max_owned_gpu_bytes"].empty()) c.maxOwnedGpuBytes = static_cast<uint64_t>(number(root["max_owned_gpu_bytes"], "max_owned_gpu_bytes"));
        if (!root["max_retained_jpeg_bytes"].empty())
            c.maxRetainedJpegBytes = static_cast<uint64_t>(number(root["max_retained_jpeg_bytes"], "max_retained_jpeg_bytes"));
        integer("max_decoded_candidate_frames_per_asset", c.maxDecodedCandidateFramesPerAsset);
        if (!root["max_media_cpu_bytes"].empty()) c.maxMediaCpuBytes = static_cast<uint64_t>(number(root["max_media_cpu_bytes"], "max_media_cpu_bytes"));
        if (!root["startup_alignment"].empty()) { // OpenCV reads JSON true/false as integers 1/0
            const auto n = root["startup_alignment"];
            const bool onRequest = n.isString() && static_cast<std::string>(n) == "on_request";
            require(onRequest || (n.isInt() && (int(n) == 0 || int(n) == 1)), "runtime: startup_alignment must be true, false or \"on_request\"");
            c.startupAlignment = onRequest || int(n) == 1;
            c.startupAlignmentOnRequest = onRequest;
        }
        if (!root["screen_tilt"].empty()) { // "pack" | "lid_sensor" | degrees
            const auto t = root["screen_tilt"];
            if (t.isString()) {
                c.screenTilt = static_cast<std::string>(t);
                require(c.screenTilt == "pack" || c.screenTilt == "lid_sensor", "runtime: screen_tilt must be \"pack\", \"lid_sensor\" or degrees");
            } else {
                c.screenTilt = "fixed";
                c.screenTiltFixedDeg = number(t, "screen_tilt");
                require(c.screenTiltFixedDeg >= -30 && c.screenTiltFixedDeg <= 60, "runtime: screen_tilt degrees must be -30..60");
            }
        }
        if (!root["video_transfer_policy"].empty()) {
            require(root["video_transfer_policy"].isString(), "runtime: video_transfer_policy must be a string");
            c.videoTransferPolicy = static_cast<std::string>(root["video_transfer_policy"]);
        }
        auto textKey = [&](const char* key, std::string& out) {
            if (root[key].empty()) return;
            require(root[key].isString(), std::string("runtime: ") + key + " must be a string");
            out = static_cast<std::string>(root[key]);
        };
        textKey("library_dir", c.libraryDir);
        textKey("startup_scene", c.startupScene);
        textKey("scene_transition", c.sceneTransition);
        if (!root["viewpoint"].empty()) {
            require(root["viewpoint"].isMap(), "runtime viewpoint must be an object");
            readViewpoint(root["viewpoint"], c);
        }
        if (!root["viewpoint_profiles"].empty()) {
            const auto profiles = root["viewpoint_profiles"];
            require(profiles.isMap(), "runtime viewpoint_profiles must be an object");
            for (const auto& n : profiles) {
                require(isExperienceMode(n.name()), "unknown runtime key: viewpoint_profiles." + n.name() + " (the modes: window, stereo)");
                require(n.isMap(), "runtime viewpoint_profiles." + n.name() + " must be an object");
                ViewpointSettings profile = c; // over "viewpoint" (read above)
                try {
                    c.viewpointProfileKeys[n.name()] = readViewpoint(n, profile);
                } catch (const std::exception& e) {
                    throw std::runtime_error("viewpoint_profiles." + n.name() + ": " + e.what());
                }
                c.viewpointProfiles[n.name()] = profile;
            }
        }
        textKey("experience", c.experience);
        if (!root["experience_screens"].empty()) {
            const auto es = root["experience_screens"];
            require(es.isMap(), "runtime experience_screens must be an object");
            for (const auto& n : es) {
                require(isExperienceMode(n.name()), "unknown runtime key: experience_screens." + n.name() + " (the modes: window, stereo)");
                require(n.isString(), "runtime: experience_screens." + n.name() + " must be a path");
                c.experienceScreens[n.name()] = static_cast<std::string>(n);
            }
        }
        if (!root["phone"].empty()) {
            const auto ph = root["phone"];
            require(ph.isMap(), "runtime phone must be an object");
            const std::set<std::string> phoneKeys{"enabled", "interface", "port", "pairing_code_ttl_s", "stale_ms", "lost_s", "markers",
                                                  "pose_inlier_px", "pose_max_rms_px", "screen_markers", "calibration"};
            for (const auto& n : ph) require(phoneKeys.count(n.name()) > 0, "unknown runtime key: phone." + n.name());
            if (!ph["enabled"].empty()) { // OpenCV reads JSON true/false as integers 1/0
                require(ph["enabled"].isInt() && (int(ph["enabled"]) == 0 || int(ph["enabled"]) == 1), "runtime: phone.enabled must be true or false");
                c.phone.enabled = int(ph["enabled"]) == 1;
            }
            if (!ph["interface"].empty()) {
                require(ph["interface"].isString(), "runtime: phone.interface must be a string");
                c.phone.interface = static_cast<std::string>(ph["interface"]);
            }
            auto whole = [&](const char* key, int& out) {
                if (ph[key].empty()) return;
                const double v = number(ph[key], std::string("phone.") + key);
                require(std::floor(v) == v, std::string("runtime: integer required for phone.") + key);
                out = static_cast<int>(v);
            };
            whole("port", c.phone.port);
            if (!ph["pairing_code_ttl_s"].empty()) c.phone.pairingCodeTtlS = number(ph["pairing_code_ttl_s"], "phone.pairing_code_ttl_s");
            if (!ph["stale_ms"].empty()) c.phone.staleMs = number(ph["stale_ms"], "phone.stale_ms");
            if (!ph["lost_s"].empty()) c.phone.lostS = number(ph["lost_s"], "phone.lost_s");
            if (!ph["markers"].empty()) {
                require(ph["markers"].isString(), "runtime: phone.markers must be a path");
                c.phone.markers = static_cast<std::string>(ph["markers"]);
            }
            if (!ph["pose_inlier_px"].empty()) c.phone.poseInlierPx = number(ph["pose_inlier_px"], "phone.pose_inlier_px");
            if (!ph["pose_max_rms_px"].empty()) c.phone.poseMaxRmsPx = number(ph["pose_max_rms_px"], "phone.pose_max_rms_px");
            if (!ph["screen_markers"].empty()) {
                const auto sm = ph["screen_markers"];
                require(sm.isMap(), "runtime phone.screen_markers must be an object");
                for (const auto& n : sm)
                    require(n.name() == "enabled" || n.name() == "size_m" || n.name() == "inset_m" || n.name() == "seam_gap_m" || n.name() == "first_id",
                            "unknown runtime key: phone.screen_markers." + n.name());
                if (!sm["enabled"].empty()) { // OpenCV reads JSON true/false as integers 1/0
                    require(sm["enabled"].isInt() && (int(sm["enabled"]) == 0 || int(sm["enabled"]) == 1),
                            "runtime: phone.screen_markers.enabled must be true or false");
                    c.phone.screenMarkers.enabled = int(sm["enabled"]) == 1;
                }
                if (!sm["size_m"].empty()) c.phone.screenMarkers.sizeM = number(sm["size_m"], "phone.screen_markers.size_m");
                if (!sm["inset_m"].empty()) c.phone.screenMarkers.insetM = number(sm["inset_m"], "phone.screen_markers.inset_m");
                if (!sm["seam_gap_m"].empty()) c.phone.screenMarkers.seamGapM = number(sm["seam_gap_m"], "phone.screen_markers.seam_gap_m");
                if (!sm["first_id"].empty()) {
                    const double v = number(sm["first_id"], "phone.screen_markers.first_id");
                    require(std::floor(v) == v, "runtime: integer required for phone.screen_markers.first_id");
                    c.phone.screenMarkers.firstId = static_cast<int>(v);
                }
            }
            if (!ph["calibration"].empty()) {
                const auto cal = ph["calibration"];
                require(cal.isMap(), "runtime phone.calibration must be an object");
                for (const auto& n : cal)
                    require(n.name() == "enabled" || n.name() == "min_samples" || n.name() == "max_s", "unknown runtime key: phone.calibration." + n.name());
                if (!cal["enabled"].empty()) { // OpenCV reads JSON true/false as integers 1/0
                    require(cal["enabled"].isInt() && (int(cal["enabled"]) == 0 || int(cal["enabled"]) == 1),
                            "runtime: phone.calibration.enabled must be true or false");
                    c.phone.calibration.enabled = int(cal["enabled"]) == 1;
                }
                if (!cal["min_samples"].empty()) {
                    const double v = number(cal["min_samples"], "phone.calibration.min_samples");
                    require(std::floor(v) == v, "runtime: integer required for phone.calibration.min_samples");
                    c.phone.calibration.minSamples = static_cast<int>(v);
                }
                if (!cal["max_s"].empty()) c.phone.calibration.maxS = number(cal["max_s"], "phone.calibration.max_s");
            }
        }
        if (!root["remote_surfaces"].empty()) {
            const auto rs = root["remote_surfaces"];
            require(rs.isMap(), "runtime remote_surfaces must be an object");
            const std::set<std::string> keys{"enabled", "interface", "port", "budget_ms", "pairing_code_ttl_s", "surfaces"};
            for (const auto& n : rs) require(keys.count(n.name()) > 0, "unknown runtime key: remote_surfaces." + n.name());
            if (!rs["enabled"].empty()) { // OpenCV reads JSON true/false as integers 1/0
                require(rs["enabled"].isInt() && (int(rs["enabled"]) == 0 || int(rs["enabled"]) == 1), "runtime: remote_surfaces.enabled must be true or false");
                c.remoteSurfaces.enabled = int(rs["enabled"]) == 1;
            }
            if (!rs["interface"].empty()) {
                require(rs["interface"].isString(), "runtime: remote_surfaces.interface must be a string");
                c.remoteSurfaces.interface = static_cast<std::string>(rs["interface"]);
            }
            if (!rs["port"].empty()) {
                const double v = number(rs["port"], "remote_surfaces.port");
                require(std::floor(v) == v, "runtime: integer required for remote_surfaces.port");
                c.remoteSurfaces.port = static_cast<int>(v);
            }
            if (!rs["budget_ms"].empty()) c.remoteSurfaces.budgetMs = number(rs["budget_ms"], "remote_surfaces.budget_ms");
            if (!rs["pairing_code_ttl_s"].empty()) c.remoteSurfaces.pairingCodeTtlS = number(rs["pairing_code_ttl_s"], "remote_surfaces.pairing_code_ttl_s");
            if (!rs["surfaces"].empty()) {
                require(rs["surfaces"].isSeq(), "runtime: remote_surfaces.surfaces must be a list of surface ids");
                for (const auto& n : rs["surfaces"]) {
                    require(n.isString(), "runtime: remote_surfaces.surfaces must be a list of surface ids");
                    c.remoteSurfaces.surfaces.push_back(static_cast<std::string>(n));
                }
            }
        }
        if (!root["glass_drops"].empty()) {
            const auto g = root["glass_drops"];
            require(g.isMap(), "runtime glass_drops must be an object");
            for (const auto& n : g) require(n.name() == "enabled" || n.name() == "scale", "unknown runtime key: glass_drops." + n.name());
            if (!g["enabled"].empty()) { // OpenCV reads JSON true/false as integers 1/0
                require(g["enabled"].isInt() && (int(g["enabled"]) == 0 || int(g["enabled"]) == 1), "runtime: glass_drops.enabled must be true or false");
                c.glassDropsEnabled = int(g["enabled"]) == 1;
            }
            if (!g["scale"].empty()) c.rainScale = number(g["scale"], "glass_drops.scale");
        }
        if (!root["motion"].empty()) {
            const auto mo = root["motion"];
            require(mo.isMap(), "runtime motion must be an object");
            for (const auto& n : mo) require(n.name() == "max_cost_ms", "unknown runtime key: motion." + n.name());
            if (!mo["max_cost_ms"].empty()) c.motionMaxCostMs = number(mo["max_cost_ms"], "motion.max_cost_ms");
        }
        if (!root["audio"].empty()) {
            const auto audio = root["audio"];
            require(audio.isMap(), "runtime audio must be an object");
            const std::set<std::string> audioKeys{"enabled", "volume_db", "muted", "backend", "duck_during_voice_db", "duck_auto_release_s"};
            for (const auto& n : audio) require(audioKeys.count(n.name()) > 0, "unknown runtime key: audio." + n.name());
            auto flag = [&](const char* key, bool& out) {
                if (audio[key].empty()) return;
                // OpenCV reads JSON true/false as integers 1/0.
                require(audio[key].isInt() && (int(audio[key]) == 0 || int(audio[key]) == 1), std::string("runtime: audio.") + key + " must be true or false");
                out = int(audio[key]) == 1;
            };
            flag("enabled", c.audioEnabled);
            flag("muted", c.audioMuted);
            if (!audio["volume_db"].empty()) c.audioVolumeDb = number(audio["volume_db"], "audio.volume_db");
            if (!audio["duck_during_voice_db"].empty()) c.duckDuringVoiceDb = number(audio["duck_during_voice_db"], "audio.duck_during_voice_db");
            if (!audio["duck_auto_release_s"].empty()) c.duckAutoReleaseS = number(audio["duck_auto_release_s"], "audio.duck_auto_release_s");
            if (!audio["backend"].empty()) {
                require(audio["backend"].isString(), "runtime: audio.backend must be a string");
                c.audioBackend = static_cast<std::string>(audio["backend"]);
            }
        }
    } catch (const cv::Exception& e) {
        throw std::runtime_error("invalid runtime settings " + path + ": " + e.what());
    }
    validateRuntimeConfig(c);
    return c;
}

std::string runtimeConfigJson(const RuntimeConfig& c) {
    validateRuntimeConfig(c);
    std::ostringstream out;
    out << std::setprecision(10);
    auto q = [](const std::string& v) { return '"' + v + '"'; }; // values here never need escaping
    out << "{\n  \"schema_version\": 1,\n  \"app\": \"madoverse_window\",\n  \"listen\": {\"host\": " << q(c.listenHost) << ", \"port\": " << c.port
        << "},\n  \"render_target_hz\": " << c.renderTargetHz << ",\n  \"jpeg_quality\": " << c.jpegQuality << ",\n  \"encoder_workers\": "
        << c.encoderWorkers << ",\n  \"encoder_cpus\": " << q(c.encoderCpus) << ",\n  \"max_inflight_render_cycles\": " << c.maxInflightRenderCycles
        << ",\n  \"pbo_slots_per_surface\": " << c.pboSlotsPerSurface << ",\n  \"max_building_frame_sets\": " << c.maxBuildingFrameSets
        << ",\n  \"frame_set_deadline_render_periods\": " << c.frameSetDeadlineRenderPeriods << ",\n  \"max_retained_frame_sets\": "
        << c.maxRetainedFrameSets << ",\n  \"max_decoded_candidate_frames_per_asset\": " << c.maxDecodedCandidateFramesPerAsset
        << ",\n  \"max_owned_gpu_bytes\": " << c.maxOwnedGpuBytes << ",\n  \"max_media_cpu_bytes\": " << c.maxMediaCpuBytes
        << ",\n  \"max_retained_jpeg_bytes\": " << c.maxRetainedJpegBytes << ",\n  \"max_http_connections\": " << c.maxHttpConnections
        << ",\n  \"http_send_timeout_ms\": " << c.httpSendTimeoutMs << ",\n  \"video_transfer_policy\": " << q(c.videoTransferPolicy)
        << ",\n  \"audio\": {\"enabled\": " << (c.audioEnabled ? "true" : "false") << ", \"volume_db\": " << c.audioVolumeDb
        << ", \"muted\": " << (c.audioMuted ? "true" : "false") << ", \"backend\": " << q(c.audioBackend)
        << ", \"duck_during_voice_db\": " << c.duckDuringVoiceDb << ", \"duck_auto_release_s\": " << c.duckAutoReleaseS << "},\n  \"library_dir\": "
        << q(c.libraryDir) << ",\n  \"startup_scene\": " << q(c.startupScene) << ",\n  \"scene_transition\": " << q(c.sceneTransition) << ",\n  \"studio_port\": " << c.studioPort
        << ",\n  \"startup_alignment\": " << (c.startupAlignmentOnRequest ? "\"on_request\"" : c.startupAlignment ? "true" : "false")
        << ",\n  \"screen_tilt\": " << (c.screenTilt == "fixed" ? [&] { std::ostringstream n; n << c.screenTiltFixedDeg; return n.str(); }() : q(c.screenTilt))
        << ",\n  \"viewpoint\": " << viewpointJson(c, kViewpointKeys);
    if (!c.viewpointProfiles.empty()) {
        out << ",\n  \"viewpoint_profiles\": {";
        bool first = true;
        for (const auto& [name, profile] : c.viewpointProfiles) {
            const auto keys = c.viewpointProfileKeys.find(name);
            out << (first ? "" : ", ") << q(name) << ": " << viewpointJson(profile, keys == c.viewpointProfileKeys.end() ? kViewpointKeys : keys->second);
            first = false;
        }
        out << '}';
    }
    out << ",\n  \"experience\": " << q(c.experience);
    if (!c.experienceScreens.empty()) {
        out << ",\n  \"experience_screens\": {";
        bool first = true;
        for (const auto& [mode, path] : c.experienceScreens) {
            out << (first ? "" : ", ") << q(mode) << ": " << quotedPath(path);
            first = false;
        }
        out << '}';
    }
    out << ",\n  \"phone\": {\"enabled\": " << (c.phone.enabled ? "true" : "false") << ", \"interface\": " << q(c.phone.interface)
        << ", \"port\": " << c.phone.port << ", \"pairing_code_ttl_s\": " << c.phone.pairingCodeTtlS << ", \"stale_ms\": " << c.phone.staleMs
        << ", \"lost_s\": " << c.phone.lostS << ", \"markers\": " << quotedPath(c.phone.markers) << ", \"pose_inlier_px\": " << c.phone.poseInlierPx
        << ", \"pose_max_rms_px\": " << c.phone.poseMaxRmsPx << ", \"screen_markers\": {\"enabled\": " << (c.phone.screenMarkers.enabled ? "true" : "false")
        << ", \"size_m\": " << c.phone.screenMarkers.sizeM << ", \"inset_m\": " << c.phone.screenMarkers.insetM
        << ", \"seam_gap_m\": " << c.phone.screenMarkers.seamGapM
        << ", \"first_id\": " << c.phone.screenMarkers.firstId << "}, \"calibration\": {\"enabled\": " << (c.phone.calibration.enabled ? "true" : "false")
        << ", \"min_samples\": " << c.phone.calibration.minSamples << ", \"max_s\": " << c.phone.calibration.maxS << "}}";
    out << ",\n  \"remote_surfaces\": {\"enabled\": " << (c.remoteSurfaces.enabled ? "true" : "false") << ", \"interface\": " << q(c.remoteSurfaces.interface)
        << ", \"port\": " << c.remoteSurfaces.port << ", \"budget_ms\": " << c.remoteSurfaces.budgetMs << ", \"pairing_code_ttl_s\": " << c.remoteSurfaces.pairingCodeTtlS
        << ", \"surfaces\": [";
    for (size_t i = 0; i < c.remoteSurfaces.surfaces.size(); ++i) out << (i ? ", " : "") << q(c.remoteSurfaces.surfaces[i]);
    out << "]}";
    out << ",\n  \"glass_drops\": {\"enabled\": " << (c.glassDropsEnabled ? "true" : "false") << ", \"scale\": " << c.rainScale << '}';
    out << ",\n  \"motion\": {\"max_cost_ms\": " << c.motionMaxCostMs << "}\n}\n";
    return out.str();
}

void saveRuntimeConfig(const RuntimeConfig& c, const std::string& path) { portal::writeFileAtomically(path, runtimeConfigJson(c)); }

std::string expandHome(const std::string& path) {
    if (path.rfind("~/", 0) != 0) return path;
    const char* home = std::getenv("HOME");
    require(home && *home, "HOME is not set; cannot expand " + path);
    return std::string(home) + path.substr(1);
}

std::string runtimeRelativePath(const std::string& runtimePath, const std::string& value) {
    const std::string expanded = expandHome(value);
    const std::filesystem::path p(expanded);
    if (p.is_absolute() || runtimePath.empty()) return expanded;
    return (std::filesystem::path(runtimePath).parent_path() / p).lexically_normal().string();
}

std::vector<int> parseCpuList(const std::string& text) {
    std::vector<int> cpus;
    std::stringstream in(text);
    std::string part;
    while (std::getline(in, part, ',')) {
        const auto dash = part.find('-');
        size_t used = 0;
        const int first = std::stoi(part.substr(0, dash), &used);
        require(used == part.substr(0, dash).size(), "invalid CPU list: " + text);
        const int last = dash == std::string::npos ? first : std::stoi(part.substr(dash + 1));
        require(first >= 0 && last >= first && last < 1024, "invalid CPU list: " + text);
        for (int c = first; c <= last; ++c) cpus.push_back(c);
    }
    require(!cpus.empty(), "empty CPU list");
    return cpus;
}

std::pair<std::vector<int>, std::string> resolveEncoderCpus(const std::string& setting) {
    if (setting == "all") return {{}, "all CPUs (no affinity)"};
    if (setting != "auto") return {parseCpuList(setting), "configured"};
    // Hybrid Intel CPUs list their efficiency cores here; elsewhere no affinity is set.
    std::ifstream atom("/sys/devices/cpu_atom/cpus");
    std::string list;
    if (!atom || !std::getline(atom, list) || list.empty()) return {{}, "auto: not a hybrid CPU, no affinity"};
    std::map<long, std::vector<int>> byFrequency;
    try {
        for (int cpu : parseCpuList(list)) {
            std::ifstream f("/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/cpufreq/cpuinfo_max_freq");
            long khz = 0;
            f >> khz;
            byFrequency[khz].push_back(cpu);
        }
    } catch (const std::exception&) {
        return {{}, "auto: unreadable CPU topology, no affinity"};
    }
    if (byFrequency.empty()) return {{}, "auto: no efficiency cores, no affinity"};
    return {byFrequency.rbegin()->second, "auto: efficiency cores with the highest maximum frequency"};
}

} // namespace madoverse
