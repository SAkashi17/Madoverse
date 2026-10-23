#include "madoverse/tracking.hpp"

#include <opencv2/core.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

// ---- Minimal CSV: quoted strings with doubled quotes, plain numbers, empty field = null.
std::string csvQuote(const std::string& value) {
    std::string out = "\"";
    for (char c : value) {
        if (c == '\n' || c == '\r') out += ' ';
        else {
            if (c == '"') out += '"';
            out += c;
        }
    }
    return out + '"';
}

std::vector<std::string> csvSplit(const std::string& line) {
    std::vector<std::string> fields;
    std::string field;
    bool quoted = false, closed = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') field += '"', ++i;
                else quoted = false, closed = true;
            } else field += c;
        } else if (c == ',') {
            fields.push_back(field);
            field.clear();
            closed = false;
        } else if (c == '"' && field.empty() && !closed) quoted = true;
        else {
            require(!closed, "unexpected character after CSV quote");
            field += c;
        }
    }
    require(!quoted, "unterminated CSV quote");
    fields.push_back(field);
    return fields;
}

int64_t csvInteger(const std::string& s) {
    require(!s.empty(), "empty CSV integer");
    size_t used = 0;
    const long long v = std::stoll(s, &used);
    require(used == s.size(), "invalid CSV integer: " + s);
    return v;
}

uint64_t csvCount(const std::string& s) {
    const int64_t v = csvInteger(s);
    require(v >= 0, "negative CSV count: " + s);
    return static_cast<uint64_t>(v);
}

double csvReal(const std::string& s) {
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    double x = 0;
    require(static_cast<bool>(in >> x) && std::isfinite(x), "CSV number must be finite: " + s);
    in >> std::ws;
    require(in.eof(), "invalid trailing CSV text: " + s);
    return x;
}

std::ofstream openLog(const std::string& path, const std::string& header) {
    std::ofstream out(path, std::ios::out | std::ios::trunc);
    require(static_cast<bool>(out), "cannot create log: " + path);
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << header << '\n';
    return out;
}

// headers[i] is the header of schema i + 1; returns the rows and sets *schema.
std::vector<std::vector<std::string>> readCsv(const std::string& path, const std::vector<std::string>& headers,
                                              const std::vector<size_t>& fieldCounts, int* schema = nullptr) {
    std::ifstream in(path);
    require(static_cast<bool>(in), "cannot read log: " + path);
    std::string line;
    require(static_cast<bool>(std::getline(in, line)), "empty log: " + path);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    size_t version = 0;
    while (version < headers.size() && line != headers[version]) ++version;
    require(version < headers.size(), "unsupported log header in " + path);
    const size_t fields = fieldCounts[version];
    const std::string tag = std::to_string(version + 1);
    if (schema) *schema = int(version + 1);
    std::vector<std::vector<std::string>> rows;
    size_t number = 1;
    while (std::getline(in, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        auto f = csvSplit(line);
        require(f.size() == fields && f[0] == tag, path + " line " + std::to_string(number) + ": schema or field count");
        rows.push_back(std::move(f));
    }
    return rows;
}

const std::string kRenderHeaderV1 =
    "schema_version,cycle,render_ns,observation_sequence,observed_ns,completed_ns,source,state,"
    "raw_x_m,raw_y_m,raw_z_m,filtered_x_m,filtered_y_m,filtered_z_m,render_x_m,render_y_m,render_z_m,"
    "selection,accepted,rejection_reason,target_generation,calibration_generation,reset_generation,time_base_generation";
const std::string kRenderHeaderV2 = kRenderHeaderV1 +
    ",z_mode,z_blend,measured_x_m,measured_y_m,measured_z_m,velocity_x_mps,velocity_y_mps,velocity_z_mps,"
    "extrapolation_ns,extrapolation_weight";
const std::string kRenderHeader = kRenderHeaderV2 +
    ",real_x_m,real_y_m,real_z_m,gain_x,gain_y,gain_z,edge_dim_x,edge_dim_y,edge_dim_z,edge_dim_strength";
const std::string kLandmarkHeaderV1 =
    "schema_version,camera_id,camera_epoch,frame_sequence,received_ns,completed_ns,exposure_known,candidate_index,"
    "confidence,rect_x_px,rect_y_px,rect_w_px,rect_h_px,"
    "right_eye_x_px,right_eye_y_px,left_eye_x_px,left_eye_y_px,nose_x_px,nose_y_px,"
    "right_mouth_x_px,right_mouth_y_px,left_mouth_x_px,left_mouth_y_px";
const std::string kLandmarkHeader = kLandmarkHeaderV1 + ",visible_mask,landmark_source";

bool trackedSource(EyeSource s) {
    return s == EyeSource::monoPrimary || s == EyeSource::monoSecondary || s == EyeSource::stereo;
}

bool validIdentifier(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    for (unsigned char c : id)
        if (!std::isalnum(c) && c != '_' && c != '-' && c != '.') return false;
    return true;
}

} // namespace

const char* toString(EyeSource s) {
    switch (s) {
    case EyeSource::none: return "none";
    case EyeSource::monoPrimary: return "mono_primary";
    case EyeSource::monoSecondary: return "mono_secondary";
    case EyeSource::stereo: return "stereo";
    case EyeSource::mouse: return "mouse";
    case EyeSource::trajectory: return "trajectory";
    case EyeSource::replay: return "replay";
    case EyeSource::reference: return "reference"; // tracking off: the common reference eye (SPEC 14.1)
    case EyeSource::phone: return "phone";         // the stereo mode's phone camera (SPEC 10.7)
    }
    throw std::invalid_argument("unknown eye source");
}

EyeSource eyeSourceFromString(const std::string& s) {
    for (EyeSource k : {EyeSource::none, EyeSource::monoPrimary, EyeSource::monoSecondary, EyeSource::stereo,
                        EyeSource::mouse, EyeSource::trajectory, EyeSource::replay, EyeSource::reference, EyeSource::phone})
        if (s == toString(k)) return k;
    throw std::runtime_error("unknown eye source: " + s);
}

const char* toString(ZAxisMode m) {
    switch (m) {
    case ZAxisMode::fixed: return "fixed";
    case ZAxisMode::smoothed: return "smoothed";
    case ZAxisMode::tracked: return "tracked";
    }
    throw std::invalid_argument("unknown z-axis mode");
}

ZAxisMode zAxisModeFromString(const std::string& s) {
    for (ZAxisMode m : {ZAxisMode::fixed, ZAxisMode::smoothed, ZAxisMode::tracked})
        if (s == toString(m)) return m;
    throw std::runtime_error("unknown z-axis mode: " + s + " (fixed, smoothed or tracked)");
}

namespace {
// Where the line from origin through p meets the plane z = planeZ (SPEC 10.6). Without a usable
// origin (none, parallel to the plane, or the plane behind it) the eye keeps x and y.
Vec3 ontoPlane(const Vec3& p, double planeZ, const Vec3* origin) {
    if (planeZ == p.z) return p;
    if (origin) {
        const double dz = p.z - origin->z;
        if (std::abs(dz) > 1e-6) {
            const double t = (planeZ - origin->z) / dz;
            if (t > 0 && t <= 10) return {origin->x + t * (p.x - origin->x), origin->y + t * (p.y - origin->y), planeZ};
        }
    }
    return {p.x, p.y, planeZ};
}
} // namespace

// ---------------------------------------------------------------------------------------------
EyeProvider::EyeProvider(Screens screens, EyeProviderConfig config)
    : screens_(std::move(screens)), config_(std::move(config)),
      engine_(screens_.layout.referenceEye, config_.tracking), gate_(screens_.layout.referenceEye),
      zTracked_(config_.zSmoothing), zManual_(config_.zSmoothing) {
    validateScreens(screens_);
    if (screens_.hasObservationVolume) config_.volumes.push_back(screens_.observationVolume);
    if (config_.presentationSeconds > 0)
        presentation_ = std::make_unique<portal::EyePresentation>(config_.presentationSeconds);
    zRef_ = config_.eyeZRefM ? *config_.eyeZRefM : screens_.layout.referenceEye.z;
    if (!std::isfinite(zRef_)) throw std::invalid_argument("eye_z_ref_m must be finite");
    if (!std::isfinite(config_.zSmoothedGain) || config_.zSmoothedGain < 0 || config_.zSmoothedGain > 1)
        throw std::invalid_argument("smoothed z gain must be 0..1");
    if (!(config_.zKalmanNoiseM > 0 && config_.zKalmanNoiseM <= 0.5) || !(config_.zKalmanAccel > 0 && config_.zKalmanAccel <= 50))
        throw std::invalid_argument("z Kalman noise must be in (0, 0.5] m and acceleration in (0, 50] m/s^2");
    if (!(config_.zAdaptiveMaxHz >= config_.zSmoothing.minCutoffHz && config_.zAdaptiveMaxHz <= 50) ||
        !(config_.zAdaptiveSlowMps >= 0 && config_.zAdaptiveFastMps > config_.zAdaptiveSlowMps && config_.zAdaptiveFastMps <= 5))
        throw std::invalid_argument("adaptive z: max cutoff at least the min (up to 50 Hz), 0 <= slow < fast <= 5 m/s");
    if (config_.zTransitionNs < 0) throw std::invalid_argument("z transition must not be negative");
    if (config_.extrapolationCapNs < 0 || config_.extrapolationCapNs > 500'000'000)
        throw std::invalid_argument("render-time extrapolation must be 0..500 ms");
    if (config_.extrapolationCapNs > 0 && presentation_)
        throw std::invalid_argument("render-time extrapolation and display interpolation are exclusive");
    if (config_.displayLatencyNs < 0 || config_.displayLatencyNs > 100'000'000) throw std::invalid_argument("display latency must be 0..100 ms");
    if (config_.displaySmoothingNs < 0 || config_.displaySmoothingNs > 200'000'000) throw std::invalid_argument("display smoothing must be 0..200 ms");
    for (double n : config_.kalmanNoiseM)
        if (!(n > 0 && n <= 0.1)) throw std::invalid_argument("kalman measurement noise must be in (0, 0.1] m");
    if (!(config_.kalmanAccel > 0 && config_.kalmanAccel <= 100)) throw std::invalid_argument("kalman acceleration noise must be in (0, 100]");
    if (!(config_.kalmanGateSigma >= 0 && config_.kalmanGateSigma <= 100)) throw std::invalid_argument("kalman gate must be 0..100 sigma");
    if (!(config_.immStillMps > 0 && config_.immStillMps <= 1 && config_.immSwitchS > 0 && config_.immSwitchS <= 10))
        throw std::invalid_argument("imm still drift must be in (0, 1] m/sqrt(s) and the switch time in (0, 10] s");
    if (!(config_.zStepLimitM >= 0 && config_.zStepLimitM <= 1)) throw std::invalid_argument("z step limit must be 0..1 m");
    if (!(config_.extrapolationRestMps >= 0) || !(config_.extrapolationFullMps > config_.extrapolationRestMps) ||
        !std::isfinite(config_.extrapolationFullMps) || config_.velocityMaxGapNs <= 0)
        throw std::invalid_argument("invalid extrapolation speed range or velocity gap");
    for (double g : config_.gain)
        if (!std::isfinite(g) || g < 0.5 || g > 3) throw std::invalid_argument("viewpoint gain must be 0.5..3 per axis");
    if (!std::isfinite(config_.edgeDim) || config_.edgeDim < 0 || config_.edgeDim > 1) throw std::invalid_argument("edge dim must be 0..1");
    if (config_.edgeExtrapolationNs < 0 || config_.edgeExtrapolationNs > 500'000'000 || config_.boundaryApproachNs < 0 ||
        config_.edgeDimFadeNs < 0)
        throw std::invalid_argument("invalid loss handling times");
    if (config_.trackingRange && isEmpty(*config_.trackingRange)) throw std::invalid_argument("empty tracking range");
    zMode_ = config_.zMode;
    zFrom_ = {0, 0, 0};
    zFrom_[size_t(zMode_)] = 1;
    last_.renderEyeWorldM = last_.rawWorldM = last_.filteredWorldM = last_.measuredWorldM = last_.realWorldM = screens_.layout.referenceEye;
    lastReal_ = screens_.layout.referenceEye;
    last_.selection = "unacquired_reference";
    last_.zMode = zMode_;
}

double ZKalman::filter(double z, int64_t observedNs, double noiseM, double accel, int64_t maxGapNs) {
    const double r = noiseM * noiseM;
    if (!have || observedNs <= ns || observedNs - ns > maxGapNs) {
        *this = ZKalman{z, 0, r, 0, 0.25, observedNs, true}; // velocity unknown: (0.5 m/s)^2
        return p;
    }
    const double dt = double(observedNs - ns) * 1e-9, q = accel * accel;
    p += v * dt;
    const double a00 = p00 + dt * (2 * p01 + dt * p11) + q * dt * dt * dt / 3;
    const double a01 = p01 + dt * p11 + q * dt * dt / 2;
    const double a11 = p11 + q * dt;
    const double gain0 = a00 / (a00 + r), gain1 = a01 / (a00 + r), innovation = z - p;
    p += gain0 * innovation;
    v += gain1 * innovation;
    p00 = (1 - gain0) * a00;
    p01 = (1 - gain0) * a01;
    p11 = a11 - gain1 * a01;
    ns = observedNs;
    return p;
}

double ZAdaptive::filter(double sample, int64_t observedNs, double noiseM, double accel, int64_t maxGapNs, double minHz, double maxHz,
                         double slowMps, double fastMps) {
    const bool restart = !have || observedNs <= ns || observedNs - ns > maxGapNs;
    const double p = kalman.filter(sample, observedNs, noiseM, accel, maxGapNs);
    const double s = std::clamp((std::abs(kalman.v) - slowMps) / (fastMps - slowMps), 0.0, 1.0);
    cutoffHz = minHz + (maxHz - minHz) * s * s * (3 - 2 * s);
    if (restart) z = p;
    else {
        const double r = 2 * M_PI * cutoffHz * double(observedNs - ns) * 1e-9;
        z += r / (1 + r) * (p - z);
    }
    ns = observedNs;
    have = true;
    return z;
}

EyeProvider::ZWeights EyeProvider::zWeightsAt(int64_t ns) const {
    ZWeights target{0, 0, 0};
    target[size_t(zMode_)] = 1;
    if (!zSwitching_ || ns - zSwitchNs_ >= config_.zTransitionNs) return target;
    const double s = ns <= zSwitchNs_ ? 0.0 : double(ns - zSwitchNs_) / double(config_.zTransitionNs);
    ZWeights w;
    for (size_t i = 0; i < 3; ++i) w[i] = (1 - s) * zFrom_[i] + s * target[i];
    return w;
}

double EyeProvider::planeZ(const ZWeights& w, double measuredZ, double smoothedZ) const {
    const double fixedZ = zRef_, smoothed = zRef_ + config_.zSmoothedGain * (smoothedZ - zRef_);
    if (w[2] == 1) return measuredZ;
    if (w[0] == 1) return fixedZ;
    if (w[1] == 1) return smoothed;
    return w[0] * fixedZ + w[1] * smoothed + w[2] * measuredZ;
}

void EyeProvider::setZMode(ZAxisMode mode, int64_t nowNs, bool immediate) {
    if (immediate || config_.zTransitionNs == 0) {
        zMode_ = mode;
        zSwitching_ = false;
        return;
    }
    if (mode == zMode_) return; // an ongoing switch to this mode continues
    zFrom_ = zWeightsAt(nowNs);
    zMode_ = mode;
    zSwitchNs_ = nowNs;
    zSwitching_ = true;
}

void EyeProvider::forgetMotion() {
    havePrevious_ = haveVelocity_ = false;
    velocity_ = offset_ = Vec3{};
}

void EyeProvider::setGain(const std::array<double, 3>& gain) {
    for (double g : gain)
        if (!std::isfinite(g) || g < 0.5 || g > 3) throw std::invalid_argument("viewpoint gain must be 0.5..3 per axis");
    config_.gain = gain;
}

void EyeProvider::setEdgeDim(double strength) {
    if (!std::isfinite(strength) || strength < 0 || strength > 1) throw std::invalid_argument("edge dim must be 0..1");
    config_.edgeDim = strength;
}

void EyeProvider::observe(const Observation& o) {
    if (!trackedSource(o.source)) throw std::invalid_argument("observe() takes camera observations only");
    // The z mode acts on the estimates before the filter, so depth noise never reaches it.
    const ZWeights w = zWeightsAt(o.observedNs);
    Observation projected = o;
    struct Pending {
        Vec3 measured{};
        portal::OneEuroFilter z;
        ZKalman zk;
        ZAdaptive za;
        double smoothed = 0;
    };
    std::vector<Pending> pending(o.candidates.size(), Pending{Vec3{}, zTracked_, zKalman_, zAdaptive_, 0.0});
    for (size_t i = 0; i < projected.candidates.size(); ++i) {
        portal::EyeCandidate& c = projected.candidates[i];
        if (!c.rejectionReason.empty() || !portal::finite(c.eyeWorldM)) continue;
        pending[i].measured = c.eyeWorldM;
        double zIn = c.eyeWorldM.z;
        if (config_.zStepLimitM > 0 && haveSmoothedZ_) // a one-frame jump of the distance is limited
            zIn = std::clamp(zIn, smoothedZ_ - config_.zStepLimitM, smoothedZ_ + config_.zStepLimitM);
        pending[i].smoothed =
            config_.zSmoothingAdaptive
                ? pending[i].za.filter(zIn, o.observedNs, config_.zKalmanNoiseM, config_.zKalmanAccel, config_.velocityMaxGapNs,
                                       config_.zSmoothing.minCutoffHz, config_.zAdaptiveMaxHz, config_.zAdaptiveSlowMps, config_.zAdaptiveFastMps)
            : config_.zSmoothingKalman
                ? pending[i].zk.filter(zIn, o.observedNs, config_.zKalmanNoiseM, config_.zKalmanAccel, config_.velocityMaxGapNs)
                : pending[i].z.filter({0, 0, zIn}, o.observedNs).z;
        c.eyeWorldM = ontoPlane(c.eyeWorldM, planeZ(w, c.eyeWorldM.z, pending[i].smoothed), c.hasRayOrigin ? &c.rayOriginWorldM : nullptr);
    }
    const portal::EyeSample sample =
        engine_.process(projected.sequence, projected.observedNs, projected.completedNs, projected.candidates, projected.calibrationGeneration);
    lastObservedNs_ = o.observedNs;
    lastCompletedNs_ = o.completedNs;
    if (!sample.accepted || sample.sequence != o.sequence) return;
    trackedSource_ = o.source;
    for (size_t i = 0; i < projected.candidates.size(); ++i) {
        const portal::EyeCandidate& c = projected.candidates[i];
        const Vec3& e = c.eyeWorldM;
        const Vec3& a = sample.eyeRawWorldM;
        if (!c.rejectionReason.empty() || e.x != a.x || e.y != a.y || e.z != a.z) continue; // the candidate the engine took
        zTracked_ = pending[i].z;
        zKalman_ = pending[i].zk;
        zAdaptive_ = pending[i].za;
        smoothedZ_ = pending[i].smoothed;
        haveSmoothedZ_ = true;
        measured_ = pending[i].measured;
        rayOrigin_ = c.rayOriginWorldM;
        haveRayOrigin_ = c.hasRayOrigin;
        lastNearEdge_ = c.nearImageEdge;
        break;
    }
    // Kalman estimator (SPEC 10.4): every accepted observation of the same target updates it; a
    // new target, a reset or a gap starts it again at the observation.
    if (config_.kalman) {
        const int64_t t = o.observedNs;
        const bool restart = !haveKalman_ || sample.resetGeneration != kalmanReset_ || sample.targetGeneration != kalmanTarget_ ||
                             t <= kalmanNs_ || t - kalmanNs_ > config_.velocityMaxGapNs;
        const double z[3] = {sample.eyeRawWorldM.x, sample.eyeRawWorldM.y, sample.eyeRawWorldM.z};
        const double dt = restart ? 0 : double(t - kalmanNs_) * 1e-9, q = config_.kalmanAccel * config_.kalmanAccel;
        bool gated = false;
        if (!restart && config_.kalmanGateSigma > 0) {
            // The innovation of each axis against its predicted spread (prediction + measurement noise).
            for (size_t i = 0; i < 3 && !gated; ++i) {
                const KalmanAxis& k = kalman_[i];
                const double p00 = k.p00 + dt * (2 * k.p01 + dt * k.p11) + q * dt * dt * dt / 3;
                const double s = p00 + config_.kalmanNoiseM[i] * config_.kalmanNoiseM[i];
                const double innovation = z[i] - (k.p + k.v * dt);
                gated = innovation * innovation > config_.kalmanGateSigma * config_.kalmanGateSigma * s;
            }
            if (gated && ++kalmanRejected_ < 3) {
                ++kalmanGated_;
                return finishObservation(sample, o);
            }
        }
        kalmanRejected_ = 0;
        const bool restartNow = restart || gated; // three outliers in a row: the viewer moved, start again
        if (config_.imm) {
            updateImm(z, dt, restartNow);
        } else
        for (size_t i = 0; i < 3; ++i) {
            KalmanAxis& k = kalman_[i];
            const double r = config_.kalmanNoiseM[i] * config_.kalmanNoiseM[i];
            if (restartNow) {
                k = KalmanAxis{z[i], 0, r, 0, 0.25}; // velocity unknown: (0.5 m/s)^2
                continue;
            }
            k.p += k.v * dt;
            const double p00 = k.p00 + dt * (2 * k.p01 + dt * k.p11) + q * dt * dt * dt / 3;
            const double p01 = k.p01 + dt * k.p11 + q * dt * dt / 2;
            const double p11 = k.p11 + q * dt;
            const double gain0 = p00 / (p00 + r), gain1 = p01 / (p00 + r), innovation = z[i] - k.p;
            k.p += gain0 * innovation;
            k.v += gain1 * innovation;
            k.p00 = (1 - gain0) * p00;
            k.p01 = (1 - gain0) * p01;
            k.p11 = p11 - gain1 * p01;
        }
        haveKalman_ = true;
        kalmanNs_ = t;
        kalmanReset_ = sample.resetGeneration;
        kalmanTarget_ = sample.targetGeneration;
    }
    finishObservation(sample, o);
}

// IMM (interacting multiple models, 2026-10-22): the still and constant-velocity models of every
// axis share one pair of mode probabilities (the head rests or moves as a whole). Each observation:
// mix the models' states by the mode transition, predict and update each model, weigh the modes by
// the likelihood of the observation (all axes), and combine into kalman_ for the prediction.
void EyeProvider::updateImm(const double z[3], double dt, bool restart) {
    const double q = config_.kalmanAccel * config_.kalmanAccel, still = config_.immStillMps * config_.immStillMps;
    if (restart) {
        for (size_t i = 0; i < 3; ++i) {
            const double r = config_.kalmanNoiseM[i] * config_.kalmanNoiseM[i];
            immModel_[0][i] = KalmanAxis{z[i], 0, r, 0, 1e-8};
            immModel_[1][i] = KalmanAxis{z[i], 0, r, 0, 0.25};
            kalman_[i] = immModel_[1][i];
            kalman_[i].v = 0;
        }
        immMu_ = {0.5, 0.5};
        return;
    }
    const double sw = 1 - std::exp(-dt / config_.immSwitchS);
    const double pi[2][2] = {{1 - sw, sw}, {sw, 1 - sw}};
    double c[2], mix[2][2];
    for (int j = 0; j < 2; ++j) {
        c[j] = pi[0][j] * immMu_[0] + pi[1][j] * immMu_[1];
        for (int m = 0; m < 2; ++m) mix[m][j] = c[j] > 0 ? pi[m][j] * immMu_[size_t(m)] / c[j] : 0.5;
    }
    std::array<std::array<KalmanAxis, 3>, 2> next{};
    double logL[2] = {0, 0};
    for (int j = 0; j < 2; ++j)
        for (size_t i = 0; i < 3; ++i) {
            const double r = config_.kalmanNoiseM[i] * config_.kalmanNoiseM[i];
            double p = 0, v = 0;
            for (int m = 0; m < 2; ++m) {
                p += mix[m][j] * immModel_[size_t(m)][i].p;
                v += mix[m][j] * immModel_[size_t(m)][i].v;
            }
            double p00 = 0, p01 = 0, p11 = 0;
            for (int m = 0; m < 2; ++m) {
                const KalmanAxis& k = immModel_[size_t(m)][i];
                p00 += mix[m][j] * (k.p00 + (k.p - p) * (k.p - p));
                p01 += mix[m][j] * (k.p01 + (k.p - p) * (k.v - v));
                p11 += mix[m][j] * (k.p11 + (k.v - v) * (k.v - v));
            }
            if (j == 0) { // still: the position drifts a little, no velocity
                p00 += still * dt;
                p01 = 0;
                p11 = 1e-8;
                v = 0;
            } else { // constant velocity
                p += v * dt;
                const double n00 = p00 + dt * (2 * p01 + dt * p11) + q * dt * dt * dt / 3;
                const double n01 = p01 + dt * p11 + q * dt * dt / 2;
                p11 += q * dt;
                p00 = n00;
                p01 = n01;
            }
            const double sInnov = p00 + r, innovation = z[i] - p;
            logL[j] += -0.5 * (innovation * innovation / sInnov + std::log(2 * M_PI * sInnov));
            const double g0 = p00 / sInnov, g1 = p01 / sInnov;
            next[size_t(j)][i] = KalmanAxis{p + g0 * innovation, v + g1 * innovation, (1 - g0) * p00, (1 - g0) * p01, p11 - g1 * p01};
        }
    const double top = std::max(logL[0], logL[1]);
    double w0 = c[0] * std::exp(logL[0] - top), w1 = c[1] * std::exp(logL[1] - top);
    const double sum = w0 + w1;
    immMu_[0] = std::clamp(sum > 0 ? w0 / sum : 0.5, 1e-4, 1 - 1e-4);
    immMu_[1] = 1 - immMu_[0];
    immModel_ = next;
    for (size_t i = 0; i < 3; ++i) {
        KalmanAxis out{};
        for (int j = 0; j < 2; ++j) {
            out.p += immMu_[size_t(j)] * immModel_[size_t(j)][i].p;
            out.v += immMu_[size_t(j)] * immModel_[size_t(j)][i].v;
        }
        for (int j = 0; j < 2; ++j) {
            const KalmanAxis& k = immModel_[size_t(j)][i];
            out.p00 += immMu_[size_t(j)] * (k.p00 + (k.p - out.p) * (k.p - out.p));
            out.p01 += immMu_[size_t(j)] * (k.p01 + (k.p - out.p) * (k.v - out.v));
            out.p11 += immMu_[size_t(j)] * (k.p11 + (k.v - out.v) * (k.v - out.v));
        }
        kalman_[i] = out;
    }
}

void EyeProvider::finishObservation(const portal::EyeSample& sample, const Observation& o) {
    // Velocity of the filtered eye between consecutive accepted tracking observations. A recovery
    // blend or a discontinuity is not a motion of the viewer.
    if (sample.state != portal::TrackingState::tracking) {
        forgetMotion();
        return;
    }
    const int64_t gap = o.observedNs - previousCaptureNs_;
    haveVelocity_ = havePrevious_ && sample.resetGeneration == previousReset_ && sample.targetGeneration == previousTarget_ &&
                    gap > 0 && gap <= config_.velocityMaxGapNs;
    velocity_ = haveVelocity_ ? (sample.eyeFilteredWorldM - previousFiltered_) * (1e9 / double(gap)) : Vec3{};
    previousFiltered_ = sample.eyeFilteredWorldM;
    previousCaptureNs_ = o.observedNs;
    previousReset_ = sample.resetGeneration;
    previousTarget_ = sample.targetGeneration;
    havePrevious_ = true;
    cutoffHz_ = sample.filterCutoffHz;
}

void EyeProvider::setManualEye(const Vec3& eye, EyeSource source, int64_t, bool exact) {
    if (source != EyeSource::mouse && source != EyeSource::trajectory && source != EyeSource::replay && source != EyeSource::reference)
        throw std::invalid_argument("manual eyes come from mouse, trajectory, replay or the reference eye");
    if (!portal::finite(eye)) throw std::invalid_argument("manual eye must be finite");
    manual_ = std::make_pair(eye, source);
    manualExact_ = exact;
}

void EyeProvider::clearManualEye() { manual_.reset(); }

void EyeProvider::setMaterialVolumes(std::vector<EyeBox> volumes) {
    for (const auto& v : volumes)
        if (isEmpty(v)) throw std::invalid_argument("empty eye volume");
    if (screens_.hasObservationVolume) volumes.push_back(screens_.observationVolume);
    config_.volumes = std::move(volumes);
}

void EyeProvider::resetTarget(int64_t notBeforeCaptureNs) {
    engine_.resetTarget(notBeforeCaptureNs);
    trackedSource_ = EyeSource::none;
    zTracked_.reset();
    zKalman_.reset();
    zAdaptive_.reset();
    haveSmoothedZ_ = haveRayOrigin_ = false;
    lost_ = lastNearEdge_ = resuming_ = false;
    forgetMotion();
}

void EyeProvider::changeTimeBase() {
    // A new time base (clock policy change, log seek) invalidates filter state and pending
    // observations: start a new target session and mark the generation.
    ++timeBase_;
    engine_.resetTarget(0);
    trackedSource_ = EyeSource::none;
    if (presentation_) presentation_ = std::make_unique<portal::EyePresentation>(config_.presentationSeconds);
    zTracked_.reset();
    zKalman_.reset();
    zAdaptive_.reset();
    zManual_.reset();
    zManualNs_ = 0;
    haveSmoothedZ_ = haveRayOrigin_ = false;
    zSwitching_ = false;
    forgetMotion();
}

namespace {
double smoothstep(double x) {
    x = std::clamp(x, 0.0, 1.0);
    return x * x * (3 - 2 * x);
}
Vec3 clampTo(const EyeBox& box, const Vec3& p) {
    return {std::clamp(p.x, box.min.x, box.max.x), std::clamp(p.y, box.min.y, box.max.y), std::clamp(p.z, box.min.z, box.max.z)};
}
} // namespace

RenderEye EyeProvider::frame(int64_t nowNs) {
    RenderEye r;
    r.cycle = ++cycle_;
    r.renderNs = nowNs;
    r.timeBaseGeneration = timeBase_;
    const portal::EyeSample sample = engine_.advance(nowNs);
    r.targetGeneration = sample.targetGeneration;
    r.calibrationGeneration = sample.calibrationGeneration;
    r.resetGeneration = sample.resetGeneration;
    const ZWeights w = zWeightsAt(nowNs);
    r.zMode = zMode_;
    r.zBlend = w[size_t(zMode_)];
    const Vec3 reference = screens_.layout.referenceEye;
    Vec3 lostDirection{};

    Vec3 real;
    bool exact = false;
    if (manual_) {
        const Vec3 eye = manual_->first;
        r.source = manual_->second;
        r.state = "tracking";
        r.measuredWorldM = eye;
        r.accepted = true;
        if (manualExact_) {
            real = eye;
            exact = true;
            r.selection = "manual_exact";
        } else {
            // One sample per render time: the filter restarts on a time that does not advance.
            if (zManualNs_ == 0 || nowNs > zManualNs_) {
                zManualSmoothed_ = zManual_.filter({0, 0, eye.z}, nowNs).z;
                zManualNs_ = nowNs;
            }
            real = ontoPlane(eye, planeZ(w, eye.z, zManualSmoothed_), nullptr);
            r.selection = "manual_input";
        }
        r.rawWorldM = r.filteredWorldM = real;
        offset_ = Vec3{};
        lost_ = false;
    } else {
        r.observationSequence = sample.sequence;
        r.observedNs = sample.captureReceivedNs;
        r.completedNs = sample.estimateCompletedNs;
        r.rawWorldM = sample.eyeRawWorldM;
        r.filteredWorldM = sample.eyeFilteredWorldM;
        r.measuredWorldM = sample.state == portal::TrackingState::unacquired ? reference : measured_;
        r.accepted = sample.accepted;
        r.rejectionReason = sample.rejectionReason;
        r.state = portal::toString(sample.state);
        r.source = sample.state == portal::TrackingState::unacquired ? EyeSource::none : trackedSource_;
        const Vec3 shown = presentation_ ? presentation_->update(sample, nowNs) : sample.eyeFilteredWorldM;
        const Vec3* origin = sample.state != portal::TrackingState::unacquired && haveRayOrigin_ ? &rayOrigin_ : nullptr;
        auto zRule = [&](const Vec3& p) { return ontoPlane(p, planeZ(w, p.z, haveSmoothedZ_ ? smoothedZ_ : zRef_), origin); };
        const bool lostState = sample.state == portal::TrackingState::holding || sample.state == portal::TrackingState::waiting;
        if (sample.state == portal::TrackingState::unacquired) {
            real = zRule(reference);
            r.selection = "unacquired_reference";
            offset_ = Vec3{};
            lost_ = false;
        } else if (!lostState) {
            r.selection = sample.state == portal::TrackingState::tracking ? (presentation_ ? "tracking_presented" : "tracking_filtered")
                                                                          : "recovering_blend";
            offset_ = Vec3{};
            // Render-time extrapolation (SPEC 10.4): position + velocity * (t_render - t_observed),
            // at most the cap and at most the filter's time constant (One Euro: alpha/(1-alpha) =
            // dt/tau, so the filtered eye plus velocity * tau is exactly the latest measurement and
            // the eye never passes it); it ends with the next observation.
            const bool useKalman = config_.kalman && haveKalman_ && sample.state == portal::TrackingState::tracking &&
                                   sample.resetGeneration == kalmanReset_ && sample.targetGeneration == kalmanTarget_;
            if (useKalman) {
                // The Kalman eye at its observation, carried with its velocity to the render time (or to
                // the display), at most the cap; the speed weight keeps a resting eye still.
                const Vec3 v{kalman_[0].v, kalman_[1].v, kalman_[2].v};
                const int64_t lead = config_.predictToDisplay ? config_.displayLatencyNs : 0;
                const int64_t dt = std::clamp<int64_t>(nowNs + lead - kalmanNs_, 0, config_.extrapolationCapNs);
                const double speed = portal::length(v);
                const double weight = std::clamp((speed - config_.extrapolationRestMps) /
                                                     (config_.extrapolationFullMps - config_.extrapolationRestMps), 0.0, 1.0);
                const Vec3 base{kalman_[0].p, kalman_[1].p, kalman_[2].p};
                offset_ = Vec3{};
                r.extrapolationNs = dt;
                r.extrapolationWeight = weight;
                r.velocityWorldMps = v;
                r.selection = "tracking_kalman" + std::string(weight > 0 && dt > 0 ? "_extrapolated" : "");
                real = zRule(base + v * (weight * double(dt) * 1e-9));
            } else if (sample.state == portal::TrackingState::tracking && config_.extrapolationCapNs > 0 && haveVelocity_) {
                int64_t limit = config_.extrapolationCapNs;
                const int64_t tauNs = cutoffHz_ > 0 ? int64_t(1e9 / (2 * M_PI * cutoffHz_)) : 0;
                int64_t dt = 0;
                if (config_.predictToDisplay) {
                    // To the time the picture is seen: the filter's lag plus capture -> display.
                    dt = std::clamp<int64_t>(tauNs + (nowNs + config_.displayLatencyNs - previousCaptureNs_), 0, limit);
                } else {
                    if (cutoffHz_ > 0) limit = std::min<int64_t>(limit, tauNs);
                    dt = std::clamp<int64_t>(nowNs - previousCaptureNs_, 0, limit);
                }
                const double speed = portal::length(velocity_);
                const double weight = std::clamp((speed - config_.extrapolationRestMps) /
                                                     (config_.extrapolationFullMps - config_.extrapolationRestMps), 0.0, 1.0);
                offset_ = velocity_ * (weight * double(dt) * 1e-9);
                r.extrapolationNs = dt;
                r.extrapolationWeight = weight;
                r.velocityWorldMps = velocity_;
                if (weight > 0 && dt > 0) r.selection += "_extrapolated";
            }
            if (!useKalman) real = zRule(shown + offset_);
            if (lost_) {
                // Back from a loss: what the loss handling moved (edge extrapolation, boundary)
                // returns over boundaryApproachNs; the filtered eye itself is continuous.
                resumeOffset_ = lastReal_ - lostBase_;
                resumeNs_ = nowNs;
                resuming_ = portal::length(resumeOffset_) > 0 && config_.boundaryApproachNs > 0;
                lost_ = false;
            }
            if (resuming_ && nowNs - resumeNs_ >= config_.boundaryApproachNs) resuming_ = false;
            if (resuming_) {
                real = real + resumeOffset_ * (1 - smoothstep(double(nowNs - resumeNs_) / double(config_.boundaryApproachNs)));
                r.selection += "_returning";
            }
        } else {
            // Lost (SPEC 10.5): a face last seen near the image edge goes on with its velocity for up
            // to edgeExtrapolationNs after its last observation; then the eye moves to the nearest
            // point of the tracking range over boundaryApproachNs and stays there.
            if (!lost_) {
                lost_ = true;
                lostSinceNs_ = nowNs;
                lostFrom_ = lastReal_;
                resuming_ = false; // a loss ends an unfinished return (lastReal_ already contains it)
                const double speed = portal::length(velocity_);
                const double weight = std::clamp((speed - config_.extrapolationRestMps) /
                                                     (config_.extrapolationFullMps - config_.extrapolationRestMps), 0.0, 1.0);
                lostAtEdge_ = lastNearEdge_ && haveVelocity_ && config_.edgeExtrapolationNs > 0 && weight > 0;
                lostVelocity_ = lostAtEdge_ ? velocity_ * weight : Vec3{};
                lostEdgeEndNs_ = lostAtEdge_ ? std::max(lostSinceNs_, previousCaptureNs_ + config_.edgeExtrapolationNs) : lostSinceNs_;
            }
            offset_ = Vec3{};
            lostBase_ = zRule(shown);
            const Vec3 escape = lostFrom_ + lostVelocity_ * (double(lostEdgeEndNs_ - lostSinceNs_) * 1e-9);
            if (nowNs < lostEdgeEndNs_) {
                real = lostFrom_ + lostVelocity_ * (double(nowNs - lostSinceNs_) * 1e-9);
                r.extrapolationNs = nowNs - previousCaptureNs_;
                r.extrapolationWeight = 1;
                r.velocityWorldMps = lostVelocity_;
                r.selection = std::string(portal::toString(sample.state)) + "_edge_extrapolated";
            } else {
                // Non-edge: settle on the filtered eye (the extrapolated part returns).
                Vec3 target = lostAtEdge_ ? escape : zRule(shown);
                if (config_.trackingRange) {
                    const double z = target.z;
                    target = clampTo(*config_.trackingRange, target);
                    if (w[2] != 1) target.z = z; // the z mode decides z
                }
                const double s = config_.boundaryApproachNs > 0
                                     ? smoothstep(double(nowNs - lostEdgeEndNs_) / double(config_.boundaryApproachNs)) : 1.0;
                real = escape + (target - escape) * s;
                const bool moving = s < 1 && portal::length(target - escape) > 0;
                r.selection = std::string(portal::toString(sample.state)) + (moving ? "_approaching_boundary" : "_last_accepted");
                if (portal::length(escape - target) > 1e-3) lostDirection = escape - target; // left the tracking range
            }
            if (lostAtEdge_ && portal::length(lostDirection) == 0) lostDirection = lostVelocity_;
        }
    }
    lastReal_ = real;
    // Display smoothing (SPEC 10.4): a critically damped spring, fed the tracked eye's velocity too,
    // follows the tracked (predicted) eye at the render rate. The correction a new observation
    // brings is spread over about the time constant instead of stepping the picture once per camera
    // frame; a steady movement is followed without lag (the velocity feed-forward).
    if (!manual_ && config_.displaySmoothingNs > 0) {
        const Vec3 targetVelocity = r.extrapolationWeight > 0 ? r.velocityWorldMps * r.extrapolationWeight : Vec3{};
        const bool snap = !haveSmooth_ || sample.state == portal::TrackingState::unacquired || nowNs <= smoothNs_ ||
                          nowNs - smoothNs_ > 250'000'000;
        if (snap) {
            smoothEye_ = real;
            smoothVelocity_ = targetVelocity;
        } else {
            const double omega = 1e9 / double(config_.displaySmoothingNs);
            const double dt = double(nowNs - smoothNs_) * 1e-9;
            const int steps = std::max(1, int(std::ceil(dt * omega / 0.5))); // semi-implicit Euler, stable for omega*h <= 0.5
            const double h = dt / steps;
            for (int i = 0; i < steps; ++i) {
                // The target at the start of this step (it moves with its velocity until now);
                // the end-of-frame target would put the eye one step ahead of a steady movement.
                const Vec3 target = real - targetVelocity * (dt - h * i);
                const Vec3 a = (target - smoothEye_) * (omega * omega) + (targetVelocity - smoothVelocity_) * (2 * omega);
                smoothVelocity_ = smoothVelocity_ + a * h;
                smoothEye_ = smoothEye_ + smoothVelocity_ * h;
            }
        }
        haveSmooth_ = true;
        smoothNs_ = nowNs;
        real = smoothEye_;
        r.selection += "_smoothed";
    } else {
        haveSmooth_ = false;
    }
    r.realWorldM = real;
    // Viewpoint gain (SPEC 10.5): every surface gets the same virtual eye; exact eyes keep theirs.
    r.gain = exact ? std::array<double, 3>{1, 1, 1} : config_.gain;
    const Vec3 candidate = exact ? real
                                 : Vec3{reference.x + r.gain[0] * (real.x - reference.x), reference.y + r.gain[1] * (real.y - reference.y),
                                        reference.z + r.gain[2] * (real.z - reference.z)};
    // One gate for every surface: outside the observation range the last admitted eye is kept.
    const EyeGate::Result gated = gate_.update(candidate, checkObservation(screens_, config_.volumes, candidate, config_.viewRule));
    r.renderEyeWorldM = gated.eye;
    if (gated.outsideEyebox) {
        r.state = "outside_eyebox";
        r.selection = "outside_eyebox_hold: " + gated.reason;
        if (portal::length(candidate - gated.eye) > 1e-3) lostDirection = candidate - gated.eye;
    }
    // Edge darkening towards where the eye left (SPEC 10.5), faded in and out.
    const double elapsed = lastFrameNs_ > 0 && nowNs > lastFrameNs_ ? double(nowNs - lastFrameNs_) : 0.0;
    const double step = config_.edgeDimFadeNs > 0 ? elapsed / double(config_.edgeDimFadeNs) : 1.0;
    const bool dim = config_.edgeDim > 0 && portal::length(lostDirection) > 0;
    if (dim) edgeDimDirection_ = portal::normalized(lostDirection);
    edgeDimLevel_ = std::clamp(edgeDimLevel_ + (dim ? step : -step), 0.0, 1.0);
    r.edgeDimStrength = config_.edgeDim * edgeDimLevel_;
    r.edgeDimDirection = r.edgeDimStrength > 0 ? edgeDimDirection_ : Vec3{};
    lastFrameNs_ = nowNs;
    last_ = r;
    return r;
}

// ---------------------------------------------------------------------------------------------
struct RenderEyeLog::Impl {
    std::ofstream out;
};

RenderEyeLog::RenderEyeLog(const std::string& path) : impl_(std::make_unique<Impl>()) {
    impl_->out = openLog(path, kRenderHeader);
}
RenderEyeLog::~RenderEyeLog() = default;

void RenderEyeLog::write(const RenderEye& r) {
    auto& o = impl_->out;
    o << 3 << ',' << r.cycle << ',' << r.renderNs << ',' << r.observationSequence << ',' << r.observedNs << ','
      << r.completedNs << ',' << toString(r.source) << ',' << csvQuote(r.state);
    for (const Vec3& v : {r.rawWorldM, r.filteredWorldM, r.renderEyeWorldM}) o << ',' << v.x << ',' << v.y << ',' << v.z;
    o << ',' << csvQuote(r.selection) << ',' << (r.accepted ? 1 : 0) << ',' << csvQuote(r.rejectionReason) << ','
      << r.targetGeneration << ',' << r.calibrationGeneration << ',' << r.resetGeneration << ',' << r.timeBaseGeneration
      << ',' << toString(r.zMode) << ',' << r.zBlend;
    for (const Vec3& v : {r.measuredWorldM, r.velocityWorldMps}) o << ',' << v.x << ',' << v.y << ',' << v.z;
    o << ',' << r.extrapolationNs << ',' << r.extrapolationWeight;
    o << ',' << r.realWorldM.x << ',' << r.realWorldM.y << ',' << r.realWorldM.z;
    for (double g : r.gain) o << ',' << g;
    o << ',' << r.edgeDimDirection.x << ',' << r.edgeDimDirection.y << ',' << r.edgeDimDirection.z << ',' << r.edgeDimStrength << '\n';
    o.flush();
    require(static_cast<bool>(o), "cannot write render eye log");
}

std::vector<RenderEye> readRenderEyeLog(const std::string& path) {
    std::vector<RenderEye> out;
    int schema = 0;
    for (const auto& f : readCsv(path, {kRenderHeaderV1, kRenderHeaderV2, kRenderHeader}, {24, 34, 44}, &schema)) {
        RenderEye r;
        r.cycle = csvCount(f[1]);
        r.renderNs = csvInteger(f[2]);
        r.observationSequence = csvCount(f[3]);
        r.observedNs = csvInteger(f[4]);
        r.completedNs = csvInteger(f[5]);
        r.source = eyeSourceFromString(f[6]);
        r.state = f[7];
        r.rawWorldM = {csvReal(f[8]), csvReal(f[9]), csvReal(f[10])};
        r.filteredWorldM = {csvReal(f[11]), csvReal(f[12]), csvReal(f[13])};
        r.renderEyeWorldM = {csvReal(f[14]), csvReal(f[15]), csvReal(f[16])};
        r.selection = f[17];
        require(f[18] == "0" || f[18] == "1", "accepted must be 0 or 1");
        r.accepted = f[18] == "1";
        r.rejectionReason = f[19];
        r.targetGeneration = csvCount(f[20]);
        r.calibrationGeneration = csvCount(f[21]);
        r.resetGeneration = csvCount(f[22]);
        r.timeBaseGeneration = csvCount(f[23]);
        if (schema >= 2) {
            r.zMode = zAxisModeFromString(f[24]);
            r.zBlend = csvReal(f[25]);
            r.measuredWorldM = {csvReal(f[26]), csvReal(f[27]), csvReal(f[28])};
            r.velocityWorldMps = {csvReal(f[29]), csvReal(f[30]), csvReal(f[31])};
            r.extrapolationNs = csvInteger(f[32]);
            r.extrapolationWeight = csvReal(f[33]);
            require(r.zBlend >= 0 && r.zBlend <= 1 && r.extrapolationNs >= 0 && r.extrapolationWeight >= 0 && r.extrapolationWeight <= 1,
                    "render eye log z blend or extrapolation out of range");
        } else {
            r.measuredWorldM = r.rawWorldM; // schema 1 had no z mode: the estimate was used as is
        }
        if (schema >= 3) {
            r.realWorldM = {csvReal(f[34]), csvReal(f[35]), csvReal(f[36])};
            for (int i = 0; i < 3; ++i) r.gain[size_t(i)] = csvReal(f[37 + i]);
            r.edgeDimDirection = {csvReal(f[40]), csvReal(f[41]), csvReal(f[42])};
            r.edgeDimStrength = csvReal(f[43]);
            require(r.edgeDimStrength >= 0 && r.edgeDimStrength <= 1, "render eye log edge_dim_strength out of range");
        } else {
            r.realWorldM = r.renderEyeWorldM; // before schema 3 the render eye was the real eye (gain 1)
        }
        require(out.empty() || r.cycle > out.back().cycle, "render eye log cycles must increase");
        out.push_back(r);
    }
    return out;
}

struct LandmarkLog::Impl {
    std::ofstream out;
};

LandmarkLog::LandmarkLog(const std::string& path) : impl_(std::make_unique<Impl>()) {
    impl_->out = openLog(path, kLandmarkHeader);
}
LandmarkLog::~LandmarkLog() = default;

void LandmarkLog::write(const LandmarkObservation& l) {
    require(validIdentifier(l.cameraId), "landmark log camera id must be a short identifier");
    auto& o = impl_->out;
    require(l.visibleMask <= 0x1f, "landmark visibility mask has five bits");
    o << 2 << ',' << l.cameraId << ',' << l.cameraEpoch << ',' << l.frameSequence << ',' << l.receivedNs << ','
      << l.completedNs << ',' << (l.exposureKnown ? 1 : 0) << ',' << l.candidateIndex << ',' << l.confidence;
    for (double v : l.rectanglePx) o << ',' << v;
    for (const auto& p : l.landmarksPx) o << ',' << p[0] << ',' << p[1];
    o << ',' << int(l.visibleMask) << ',' << (l.fromFlow ? "flow" : "detector") << '\n';
    o.flush();
    require(static_cast<bool>(o), "cannot write landmark log");
}

std::vector<LandmarkObservation> readLandmarkLog(const std::string& path) {
    std::vector<LandmarkObservation> out;
    int schema = 0;
    for (const auto& f : readCsv(path, {kLandmarkHeaderV1, kLandmarkHeader}, {23, 25}, &schema)) {
        LandmarkObservation l;
        l.cameraId = f[1];
        require(validIdentifier(l.cameraId), "invalid camera id in landmark log");
        l.cameraEpoch = csvCount(f[2]);
        l.frameSequence = csvCount(f[3]);
        l.receivedNs = csvInteger(f[4]);
        l.completedNs = csvInteger(f[5]);
        require(f[6] == "0" || f[6] == "1", "exposure_known must be 0 or 1");
        l.exposureKnown = f[6] == "1";
        l.candidateIndex = static_cast<int>(csvInteger(f[7]));
        l.confidence = csvReal(f[8]);
        for (int i = 0; i < 4; ++i) l.rectanglePx[i] = csvReal(f[9 + i]);
        for (int i = 0; i < 5; ++i) l.landmarksPx[i] = {csvReal(f[13 + 2 * i]), csvReal(f[14 + 2 * i])};
        if (schema >= 2) {
            const int64_t mask = csvInteger(f[23]);
            require(mask >= 0 && mask <= 0x1f, "visible_mask must be 0..31");
            l.visibleMask = uint8_t(mask);
            require(f[24] == "detector" || f[24] == "flow", "landmark_source must be detector or flow");
            l.fromFlow = f[24] == "flow";
        }
        require(l.completedNs >= l.receivedNs, "landmark completion precedes receipt");
        out.push_back(l);
    }
    return out;
}

Observation monoObservation(const portal::TrackingCalibration& calibration, uint64_t sequence,
                            const std::vector<LandmarkObservation>& frameFaces, int64_t receivedNs,
                            int64_t completedNs, EyeSource source) {
    Observation o;
    o.sequence = sequence;
    o.observedNs = receivedNs;
    o.completedNs = completedNs;
    o.source = source;
    o.calibrationGeneration = calibration.generation;
    for (const auto& face : frameFaces) {
        if (face.candidateIndex < 0) continue; // a frame without faces
        portal::EyeCandidate c;
        c.confidence = face.confidence;
        c.hasImageGeometry = true;
        c.rectanglePx = face.rectanglePx;
        c.landmarksPx = face.landmarksPx;
        const portal::Mat4& m = calibration.worldFromCamera;
        c.rayOriginWorldM = {m.m[12], m.m[13], m.m[14]};
        c.hasRayOrigin = true;
        for (int i = 0; i < 5; ++i) c.landmarkVisible[size_t(i)] = (face.visibleMask >> i) & 1;
        c.landmarksFromFlow = face.fromFlow;
        c.nearImageEdge = portal::faceNearImageEdge(face.rectanglePx, calibration.imageWidth, calibration.imageHeight) || face.visibleMask != 0x1f;
        const portal::PoseEstimate pose = portal::estimateFacePose(calibration, face.landmarksPx, nullptr, &c.landmarkVisible);
        if (!pose.valid) c.rejectionReason = pose.reason;
        else {
            c.eyeWorldM = pose.eyeWorldM;
            c.reprojectionRmsPx = pose.reprojectionRmsPx;
            c.reprojectionRmsM = pose.reprojectionRmsM;
            c.cameraDepthM = pose.cameraDepthM;
            c.yawDegrees = pose.yawDegrees;
        }
        o.candidates.push_back(c);
    }
    return o;
}

MonoObservationBuilder::MonoObservationBuilder(portal::TrackingCalibration calibration, bool warmStart)
    : solver_(calibration, portal::FacePoseSolverConfig{warmStart}), generation_(calibration.generation) {}

Observation MonoObservationBuilder::build(uint64_t sequence, const std::vector<LandmarkObservation>& frameFaces,
                                          int64_t receivedNs, int64_t completedNs, EyeSource source) {
    Observation o;
    o.sequence = sequence;
    o.observedNs = receivedNs;
    o.completedNs = completedNs;
    o.source = source;
    o.calibrationGeneration = generation_;
    std::vector<std::array<std::array<double, 2>, 5>> points;
    std::vector<portal::LandmarkVisibility> visibility;
    for (const auto& face : frameFaces)
        if (face.candidateIndex >= 0) {
            points.push_back(face.landmarksPx);
            portal::LandmarkVisibility v;
            for (int i = 0; i < 5; ++i) v[size_t(i)] = (face.visibleMask >> i) & 1;
            visibility.push_back(v);
        }
    const auto poses = solver_.solve(points, visibility, receivedNs);
    const portal::TrackingCalibration& calibration = solver_.calibration();
    const portal::Mat4& m = solver_.calibration().worldFromCamera;
    size_t k = 0;
    for (const auto& face : frameFaces) {
        if (face.candidateIndex < 0) continue;
        portal::EyeCandidate c;
        c.confidence = face.confidence;
        c.hasImageGeometry = true;
        c.rectanglePx = face.rectanglePx;
        c.landmarksPx = face.landmarksPx;
        c.rayOriginWorldM = {m.m[12], m.m[13], m.m[14]};
        c.hasRayOrigin = true;
        c.landmarkVisible = visibility[k];
        c.landmarksFromFlow = face.fromFlow;
        c.nearImageEdge = portal::faceNearImageEdge(face.rectanglePx, calibration.imageWidth, calibration.imageHeight) || face.visibleMask != 0x1f;
        const portal::PoseEstimate& pose = poses[k++];
        if (!pose.valid) c.rejectionReason = pose.reason;
        else {
            c.eyeWorldM = pose.eyeWorldM;
            c.reprojectionRmsPx = pose.reprojectionRmsPx;
            c.reprojectionRmsM = pose.reprojectionRmsM;
            c.cameraDepthM = pose.cameraDepthM;
            c.yawDegrees = pose.yawDegrees;
        }
        o.candidates.push_back(c);
    }
    return o;
}

// ---------------------------------------------------------------------------------------------
namespace {

std::string resolve(const std::filesystem::path& base, const std::string& path) {
    if (path.empty()) return path;
    const std::filesystem::path p(path);
    return (p.is_absolute() ? p : base / p).lexically_normal().string();
}

double numberField(const cv::FileNode& n, const std::string& name) {
    require(n.isInt() || n.isReal(), "cameras: expected number " + name);
    const double v = static_cast<double>(n);
    require(std::isfinite(v), "cameras: nonfinite " + name);
    return v;
}

std::string stringField(const cv::FileNode& n, const std::string& name) {
    require(n.isString(), "cameras: expected string " + name);
    return static_cast<std::string>(n);
}

bool boolField(const cv::FileNode& n, const std::string& name) {
    const double v = numberField(n, name);
    require(v == 0 || v == 1, "cameras: expected boolean " + name);
    return v == 1;
}

} // namespace

std::string cameraConfigurationKey(const CamerasConfig& c) {
    return c.mode == "stereo_landmarks" ? c.mode + ":" + c.primaryId + "+" + c.secondaryId : c.mode + ":" + c.primaryId;
}

void validateCamerasConfig(const CamerasConfig& c) {
    require(c.mode == "mono_pnp" || c.mode == "stereo_landmarks", "cameras mode must be mono_pnp or stereo_landmarks");
    std::set<std::string> ids;
    int enabled = 0;
    const CameraEntry* primary = nullptr;
    const CameraEntry* secondary = nullptr;
    for (const auto& cam : c.cameras) {
        require(validIdentifier(cam.id), "camera id must be 1..64 letters, digits, '.', '_' or '-'");
        require(ids.insert(cam.id).second, "duplicate camera id: " + cam.id);
        require(cam.width > 0 && cam.height > 0 && cam.width <= 8192 && cam.height <= 8192, "invalid camera size: " + cam.id);
        require(std::isfinite(cam.fps) && cam.fps > 0 && cam.fps <= 1000, "invalid camera fps: " + cam.id);
        require(cam.pixelFormat == "auto" || cam.pixelFormat == "MJPG" || cam.pixelFormat == "YUYV",
                "pixel_format must be auto, MJPG or YUYV: " + cam.id);
        require(cam.exposure == "unchanged" || cam.exposure == "auto" || cam.exposure == "manual",
                "exposure must be unchanged, auto or manual: " + cam.id);
        require(cam.exposure != "manual" || (cam.exposureAbsolute >= 1 && cam.exposureAbsolute <= 100000),
                "manual exposure needs exposure_absolute 1..100000 (100 us units): " + cam.id);
        require(cam.detectInterval >= 1 && cam.detectInterval <= 30, "detect_interval must be 1..30: " + cam.id);
        require(cam.landmarkFusion >= 0 && cam.landmarkFusion <= 0.9, "landmark_fusion must be 0..0.9: " + cam.id);
        require(cam.decodeScale == 1 || cam.decodeScale == 2 || cam.decodeScale == 4 || cam.decodeScale == 8,
                "decode_scale must be 1, 2, 4 or 8: " + cam.id);
        require(cam.width % cam.decodeScale == 0 && cam.height % cam.decodeScale == 0,
                "width_px and height_px must be divisible by decode_scale: " + cam.id);
        if (cam.enabled) ++enabled;
        if (cam.id == c.primaryId) primary = &cam;
        if (cam.id == c.secondaryId) secondary = &cam;
    }
    require(enabled <= 2, "at most two cameras may be enabled (SPEC 10.2)");
    require(primary && primary->enabled, "primary camera must exist and be enabled: " + c.primaryId);
    require(!primary->trackingCalibration.empty(), "primary camera needs a tracking calibration");
    const auto& p = c.pairing;
    require(p.maxQueue >= 1 && p.maxQueue <= 16, "pairing max_queue must be 1..16");
    require(p.maxAgeNs > 0 && p.maxAgeNs <= 1'000'000'000, "pairing max_age_ms must be in (0, 1000]");
    require(p.maxWaitNs >= 0 && p.maxWaitNs <= p.maxAgeNs, "pairing max_wait_ms must be within max_age_ms");
    require(p.maxTimeDifferenceNs > 0 && p.maxTimeDifferenceNs <= p.maxAgeNs, "pairing max_time_difference_ms must be within max_age_ms");
    if (c.mode == "stereo_landmarks") {
        require(secondary && secondary->enabled, "stereo needs an enabled secondary camera");
        require(c.secondaryId != c.primaryId, "stereo needs two different cameras");
        require(!secondary->trackingCalibration.empty(), "secondary camera needs a tracking calibration");
        require(!c.stereoCalibration.empty(), "stereo needs stereo_calibration");
    }
}

CamerasConfig loadCamerasConfig(const std::string& path) {
    CamerasConfig c;
    const std::filesystem::path base = std::filesystem::absolute(path).parent_path();
    try {
        cv::FileStorage fs(path, cv::FileStorage::READ);
        require(fs.isOpened(), "cannot read cameras configuration: " + path);
        const auto root = fs.root();
        if (root["cameras"].empty()) {
            // Legacy single-camera setup: the combined tracking calibration itself (SPEC 9.1 migration).
            require(!root["camera_matrix"].empty() && !root["T_W_C_column_major"].empty(),
                    "neither cameras.json nor a legacy tracking calibration: " + path);
            portal::loadTrackingCalibration(path); // same validation as the legacy camera mode
            CameraEntry cam;
            cam.id = "cam_primary";
            cam.device = "/dev/video0";
            cam.trackingCalibration = std::filesystem::absolute(path).lexically_normal().string();
            cam.width = static_cast<int>(numberField(root["image_width_px"], "image_width_px"));
            cam.height = static_cast<int>(numberField(root["image_height_px"], "image_height_px"));
            c.cameras.push_back(cam);
            c.migratedFromLegacy = true;
        } else {
            require(numberField(root["schema_version"], "schema_version") == 1, "cameras schema_version must be 1");
            c.mode = stringField(root["mode"], "mode");
            c.primaryId = stringField(root["primary"], "primary");
            if (!root["secondary"].empty()) c.secondaryId = stringField(root["secondary"], "secondary");
            if (!root["stereo_calibration"].empty())
                c.stereoCalibration = resolve(base, stringField(root["stereo_calibration"], "stereo_calibration"));
            if (!root["mono_fallback"].empty()) c.monoFallback = boolField(root["mono_fallback"], "mono_fallback");
            const auto pairing = root["pairing"];
            if (!pairing.empty()) {
                require(pairing.isMap(), "pairing must be an object");
                auto ms = [&](const char* key, int64_t& out) {
                    if (!pairing[key].empty()) out = static_cast<int64_t>(std::llround(numberField(pairing[key], key) * 1e6));
                };
                if (!pairing["max_queue"].empty()) {
                    const double q = numberField(pairing["max_queue"], "max_queue");
                    require(q >= 1 && q <= 16 && std::floor(q) == q, "pairing max_queue must be an integer 1..16");
                    c.pairing.maxQueue = static_cast<size_t>(q);
                }
                ms("max_age_ms", c.pairing.maxAgeNs);
                ms("max_wait_ms", c.pairing.maxWaitNs);
                ms("max_time_difference_ms", c.pairing.maxTimeDifferenceNs);
                if (!pairing["interpolate"].empty()) c.pairing.interpolate = boolField(pairing["interpolate"], "interpolate");
            }
            const auto cameras = root["cameras"];
            require(cameras.isSeq(), "cameras must be an array");
            for (const auto& n : cameras) {
                require(n.isMap(), "camera entry must be an object");
                CameraEntry cam;
                cam.id = stringField(n["id"], "id");
                cam.device = stringField(n["device"], "device");
                cam.trackingCalibration = resolve(base, stringField(n["tracking_calibration"], "tracking_calibration"));
                cam.width = static_cast<int>(numberField(n["width_px"], "width_px"));
                cam.height = static_cast<int>(numberField(n["height_px"], "height_px"));
                cam.fps = numberField(n["fps"], "fps");
                cam.enabled = boolField(n["enabled"], "enabled");
                // Capture conditions (SPEC 10.4), all optional.
                if (!n["pixel_format"].empty()) cam.pixelFormat = stringField(n["pixel_format"], "pixel_format");
                if (!n["exposure"].empty()) cam.exposure = stringField(n["exposure"], "exposure");
                if (!n["exposure_absolute"].empty()) {
                    const double e = numberField(n["exposure_absolute"], "exposure_absolute");
                    require(std::floor(e) == e, "exposure_absolute must be an integer (100 us units)");
                    cam.exposureAbsolute = static_cast<int>(e);
                }
                if (!n["keep_frame_rate"].empty()) cam.keepFrameRate = boolField(n["keep_frame_rate"], "keep_frame_rate");
                if (!n["landmark_fusion"].empty()) cam.landmarkFusion = numberField(n["landmark_fusion"], "landmark_fusion");
                if (!n["detect_interval"].empty()) {
                    const double d = numberField(n["detect_interval"], "detect_interval");
                    require(std::floor(d) == d, "detect_interval must be an integer");
                    cam.detectInterval = static_cast<int>(d);
                }
                if (!n["warm_start_pose"].empty()) cam.warmStartPose = boolField(n["warm_start_pose"], "warm_start_pose");
                if (!n["decode_scale"].empty()) {
                    const double s = numberField(n["decode_scale"], "decode_scale");
                    require(std::floor(s) == s, "decode_scale must be an integer");
                    cam.decodeScale = static_cast<int>(s);
                }
                c.cameras.push_back(cam);
            }
        }
    } catch (const cv::Exception& e) {
        throw std::runtime_error("invalid cameras configuration " + path + ": " + e.what());
    }
    validateCamerasConfig(c);
    return c;
}

ViewerConfig loadViewerConfig(const std::string& path) {
    ViewerConfig v;
    try {
        cv::FileStorage fs(path, cv::FileStorage::READ);
        require(fs.isOpened(), "cannot read viewer configuration: " + path);
        const auto root = fs.root();
        require(numberField(root["schema_version"], "schema_version") == 1, "viewer schema_version must be 1");
        if (!root["eye_z_ref_m"].empty()) v.eyeZRefM = numberField(root["eye_z_ref_m"], "eye_z_ref_m");
        const auto ranges = root["tracking_ranges"];
        if (!ranges.empty()) {
            require(ranges.isSeq(), "tracking_ranges must be an array");
            for (const auto& n : ranges) {
                require(n.isMap(), "tracking range must be an object");
                TrackingRange r;
                r.cameras = stringField(n["cameras"], "cameras");
                auto vec = [&](const char* key) {
                    const auto a = n[key];
                    require(a.isSeq() && a.size() == 3, std::string("tracking range ") + key + " needs three numbers");
                    return Vec3{numberField(a[0], key), numberField(a[1], key), numberField(a[2], key)};
                };
                r.box = {vec("min_m"), vec("max_m")};
                require(!isEmpty(r.box), "tracking range min_m must be below max_m");
                if (!n["observations"].empty()) r.observations = uint64_t(numberField(n["observations"], "observations"));
                if (!n["percentile"].empty()) r.percentile = numberField(n["percentile"], "percentile");
                if (!n["source"].empty()) r.source = stringField(n["source"], "source");
                require(findTrackingRange(v, r.cameras) == nullptr, "two tracking ranges for " + r.cameras);
                v.trackingRanges.push_back(r);
            }
        }
    } catch (const cv::Exception& e) {
        throw std::runtime_error("invalid viewer configuration " + path + ": " + e.what());
    }
    // W z: the viewer is in front of the anchor surface (SPEC 8.1, +Z towards the viewer).
    require(v.eyeZRefM >= 0.2 && v.eyeZRefM <= 5, "eye_z_ref_m must be 0.2..5 m");
    return v;
}

void saveViewerConfig(const ViewerConfig& v, const std::string& path) {
    require(v.eyeZRefM >= 0.2 && v.eyeZRefM <= 5, "eye_z_ref_m must be 0.2..5 m");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(10) << "{\n  \"schema_version\": 1,\n  \"eye_z_ref_m\": " << v.eyeZRefM;
    if (!v.trackingRanges.empty()) {
        out << ",\n  \"tracking_ranges\": [";
        for (size_t i = 0; i < v.trackingRanges.size(); ++i) {
            const auto& r = v.trackingRanges[i];
            require(validIdentifier(r.source) || r.source.empty(), "tracking range source must be a plain file name");
            out << (i ? ",\n" : "\n") << "    {\"cameras\": \"" << r.cameras << "\", \"min_m\": [" << r.box.min.x << ", " << r.box.min.y << ", "
                << r.box.min.z << "], \"max_m\": [" << r.box.max.x << ", " << r.box.max.y << ", " << r.box.max.z
                << "], \"observations\": " << r.observations << ", \"percentile\": " << r.percentile;
            if (!r.source.empty()) out << ", \"source\": \"" << r.source << "\"";
            out << "}";
        }
        out << "\n  ]";
    }
    out << "\n}\n";
    portal::writeFileAtomically(path, out.str());
}

const TrackingRange* findTrackingRange(const ViewerConfig& v, const std::string& cameras) {
    for (const auto& r : v.trackingRanges)
        if (r.cameras == cameras) return &r;
    return nullptr;
}

TrackingRange measureTrackingRange(const std::vector<RenderEye>& log, const std::string& cameras, double percentile) {
    require(percentile >= 0 && percentile < 25, "percentile must be 0..25");
    std::vector<double> xs, ys, zs;
    uint64_t lastSequence = 0;
    for (const auto& r : log) {
        if (!r.accepted || r.observationSequence == 0 || r.observationSequence == lastSequence) continue;
        if (r.source != EyeSource::monoPrimary && r.source != EyeSource::monoSecondary && r.source != EyeSource::stereo) continue;
        if (r.state != "tracking" && r.state != "recovering" && r.state != "outside_eyebox") continue;
        lastSequence = r.observationSequence;
        xs.push_back(r.measuredWorldM.x);
        ys.push_back(r.measuredWorldM.y);
        zs.push_back(r.measuredWorldM.z);
    }
    require(xs.size() >= 300, "the recording has " + std::to_string(xs.size()) +
                                  " accepted camera observations; at least 300 are needed (move through the whole range)");
    auto at = [&](std::vector<double>& v, double p) {
        std::sort(v.begin(), v.end());
        const double position = p / 100 * double(v.size() - 1);
        const size_t i = size_t(std::floor(position));
        const double f = position - double(i);
        return i + 1 < v.size() ? v[i] * (1 - f) + v[i + 1] * f : v[i];
    };
    TrackingRange out;
    out.cameras = cameras;
    out.percentile = percentile;
    out.observations = xs.size();
    out.box.min = {at(xs, percentile), at(ys, percentile), at(zs, percentile)};
    out.box.max = {at(xs, 100 - percentile), at(ys, 100 - percentile), at(zs, 100 - percentile)};
    const Vec3 span = out.box.max - out.box.min;
    require(span.x >= 0.05 && span.y >= 0.05 && span.z >= 0.05,
            "the measured eyes cover less than 5 cm on an axis; move to the left, right, up, down, near and far limits");
    return out;
}

} // namespace madoverse
