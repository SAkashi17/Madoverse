#include "madoverse/tracking.hpp"

#include <opencv2/core.hpp>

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
const std::string kRenderHeader = kRenderHeaderV1 +
    ",z_mode,z_blend,measured_x_m,measured_y_m,measured_z_m,velocity_x_mps,velocity_y_mps,velocity_z_mps,"
    "extrapolation_ns,extrapolation_weight";
const std::string kLandmarkHeader =
    "schema_version,camera_id,camera_epoch,frame_sequence,received_ns,completed_ns,exposure_known,candidate_index,"
    "confidence,rect_x_px,rect_y_px,rect_w_px,rect_h_px,"
    "right_eye_x_px,right_eye_y_px,left_eye_x_px,left_eye_y_px,nose_x_px,nose_y_px,"
    "right_mouth_x_px,right_mouth_y_px,left_mouth_x_px,left_mouth_y_px";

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
    }
    throw std::invalid_argument("unknown eye source");
}

EyeSource eyeSourceFromString(const std::string& s) {
    for (EyeSource k : {EyeSource::none, EyeSource::monoPrimary, EyeSource::monoSecondary, EyeSource::stereo,
                        EyeSource::mouse, EyeSource::trajectory, EyeSource::replay, EyeSource::reference})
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
    if (config_.zTransitionNs < 0) throw std::invalid_argument("z transition must not be negative");
    if (config_.extrapolationCapNs < 0 || config_.extrapolationCapNs > 500'000'000)
        throw std::invalid_argument("render-time extrapolation must be 0..500 ms");
    if (config_.extrapolationCapNs > 0 && presentation_)
        throw std::invalid_argument("render-time extrapolation and display interpolation are exclusive");
    if (!(config_.extrapolationRestMps >= 0) || !(config_.extrapolationFullMps > config_.extrapolationRestMps) ||
        !std::isfinite(config_.extrapolationFullMps) || config_.velocityMaxGapNs <= 0)
        throw std::invalid_argument("invalid extrapolation speed range or velocity gap");
    zMode_ = config_.zMode;
    zFrom_ = {0, 0, 0};
    zFrom_[size_t(zMode_)] = 1;
    last_.renderEyeWorldM = last_.rawWorldM = last_.filteredWorldM = last_.measuredWorldM = screens_.layout.referenceEye;
    last_.selection = "unacquired_reference";
    last_.zMode = zMode_;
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

void EyeProvider::observe(const Observation& o) {
    if (!trackedSource(o.source)) throw std::invalid_argument("observe() takes camera observations only");
    // The z mode acts on the estimates before the filter, so depth noise never reaches it.
    const ZWeights w = zWeightsAt(o.observedNs);
    Observation projected = o;
    struct Pending {
        Vec3 measured{};
        portal::OneEuroFilter z;
        double smoothed = 0;
    };
    std::vector<Pending> pending(o.candidates.size(), Pending{Vec3{}, zTracked_, 0.0});
    for (size_t i = 0; i < projected.candidates.size(); ++i) {
        portal::EyeCandidate& c = projected.candidates[i];
        if (!c.rejectionReason.empty() || !portal::finite(c.eyeWorldM)) continue;
        pending[i].measured = c.eyeWorldM;
        pending[i].smoothed = pending[i].z.filter({0, 0, c.eyeWorldM.z}, o.observedNs).z;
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
        smoothedZ_ = pending[i].smoothed;
        haveSmoothedZ_ = true;
        measured_ = pending[i].measured;
        rayOrigin_ = c.rayOriginWorldM;
        haveRayOrigin_ = c.hasRayOrigin;
        break;
    }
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
    haveSmoothedZ_ = haveRayOrigin_ = false;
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
    zManual_.reset();
    zManualNs_ = 0;
    haveSmoothedZ_ = haveRayOrigin_ = false;
    zSwitching_ = false;
    forgetMotion();
}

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

    Vec3 candidate;
    if (manual_) {
        const Vec3 eye = manual_->first;
        r.source = manual_->second;
        r.state = "tracking";
        r.measuredWorldM = eye;
        r.accepted = true;
        if (manualExact_) {
            candidate = eye;
            r.selection = "manual_exact";
        } else {
            // One sample per render time: the filter restarts on a time that does not advance.
            if (zManualNs_ == 0 || nowNs > zManualNs_) {
                zManualSmoothed_ = zManual_.filter({0, 0, eye.z}, nowNs).z;
                zManualNs_ = nowNs;
            }
            candidate = ontoPlane(eye, planeZ(w, eye.z, zManualSmoothed_), nullptr);
            r.selection = "manual_input";
        }
        r.rawWorldM = r.filteredWorldM = candidate;
        offset_ = Vec3{};
    } else {
        r.observationSequence = sample.sequence;
        r.observedNs = sample.captureReceivedNs;
        r.completedNs = sample.estimateCompletedNs;
        r.rawWorldM = sample.eyeRawWorldM;
        r.filteredWorldM = sample.eyeFilteredWorldM;
        r.measuredWorldM = sample.state == portal::TrackingState::unacquired ? screens_.layout.referenceEye : measured_;
        r.accepted = sample.accepted;
        r.rejectionReason = sample.rejectionReason;
        r.state = portal::toString(sample.state);
        r.source = sample.state == portal::TrackingState::unacquired ? EyeSource::none : trackedSource_;
        const Vec3 shown = presentation_ ? presentation_->update(sample, nowNs) : sample.eyeFilteredWorldM;
        switch (sample.state) {
        case portal::TrackingState::unacquired:
            candidate = screens_.layout.referenceEye;
            r.selection = "unacquired_reference";
            break;
        case portal::TrackingState::tracking:
            candidate = shown;
            r.selection = presentation_ ? "tracking_presented" : "tracking_filtered";
            break;
        case portal::TrackingState::recovering:
            candidate = shown;
            r.selection = "recovering_blend";
            break;
        case portal::TrackingState::holding:
            candidate = shown;
            r.selection = "holding_last_accepted";
            break;
        case portal::TrackingState::waiting:
            candidate = shown;
            r.selection = "waiting_last_accepted";
            break;
        }
        // Render-time extrapolation (SPEC 10.4): position + velocity * (t_render - t_observed), at
        // most the cap and at most the filter's time constant; it ends with the next observation.
        if (sample.state == portal::TrackingState::tracking && config_.extrapolationCapNs > 0 && haveVelocity_) {
            int64_t limit = config_.extrapolationCapNs;
            if (cutoffHz_ > 0) limit = std::min<int64_t>(limit, int64_t(1e9 / (2 * M_PI * cutoffHz_)));
            const int64_t dt = std::clamp<int64_t>(nowNs - previousCaptureNs_, 0, limit);
            const double speed = portal::length(velocity_);
            const double weight = std::clamp((speed - config_.extrapolationRestMps) /
                                                 (config_.extrapolationFullMps - config_.extrapolationRestMps), 0.0, 1.0);
            offset_ = velocity_ * (weight * double(dt) * 1e-9);
            r.extrapolationNs = dt;
            r.extrapolationWeight = weight;
            r.velocityWorldMps = velocity_;
            if (weight > 0 && dt > 0) r.selection += "_extrapolated";
        } else if (sample.state == portal::TrackingState::unacquired) {
            offset_ = Vec3{};
        } else if (offsetNs_ < nowNs) {
            // Lost or recovering: an extrapolated eye returns to the filtered one (0.1 s constant).
            offset_ = offset_ * std::exp(-double(nowNs - offsetNs_) * 1e-8);
        }
        candidate = candidate + offset_;
        candidate = ontoPlane(candidate, planeZ(w, candidate.z, haveSmoothedZ_ ? smoothedZ_ : zRef_),
                              sample.state != portal::TrackingState::unacquired && haveRayOrigin_ ? &rayOrigin_ : nullptr);
    }
    offsetNs_ = nowNs;
    // One gate for every surface: outside the observation range the last admitted eye is kept.
    const EyeGate::Result gated = gate_.update(candidate, checkObservation(screens_, config_.volumes, candidate));
    r.renderEyeWorldM = gated.eye;
    if (gated.outsideEyebox) {
        r.state = "outside_eyebox";
        r.selection = "outside_eyebox_hold: " + gated.reason;
    }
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
    o << 2 << ',' << r.cycle << ',' << r.renderNs << ',' << r.observationSequence << ',' << r.observedNs << ','
      << r.completedNs << ',' << toString(r.source) << ',' << csvQuote(r.state);
    for (const Vec3& v : {r.rawWorldM, r.filteredWorldM, r.renderEyeWorldM}) o << ',' << v.x << ',' << v.y << ',' << v.z;
    o << ',' << csvQuote(r.selection) << ',' << (r.accepted ? 1 : 0) << ',' << csvQuote(r.rejectionReason) << ','
      << r.targetGeneration << ',' << r.calibrationGeneration << ',' << r.resetGeneration << ',' << r.timeBaseGeneration
      << ',' << toString(r.zMode) << ',' << r.zBlend;
    for (const Vec3& v : {r.measuredWorldM, r.velocityWorldMps}) o << ',' << v.x << ',' << v.y << ',' << v.z;
    o << ',' << r.extrapolationNs << ',' << r.extrapolationWeight << '\n';
    o.flush();
    require(static_cast<bool>(o), "cannot write render eye log");
}

std::vector<RenderEye> readRenderEyeLog(const std::string& path) {
    std::vector<RenderEye> out;
    int schema = 0;
    for (const auto& f : readCsv(path, {kRenderHeaderV1, kRenderHeader}, {24, 34}, &schema)) {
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
    o << 1 << ',' << l.cameraId << ',' << l.cameraEpoch << ',' << l.frameSequence << ',' << l.receivedNs << ','
      << l.completedNs << ',' << (l.exposureKnown ? 1 : 0) << ',' << l.candidateIndex << ',' << l.confidence;
    for (double v : l.rectanglePx) o << ',' << v;
    for (const auto& p : l.landmarksPx) o << ',' << p[0] << ',' << p[1];
    o << '\n';
    o.flush();
    require(static_cast<bool>(o), "cannot write landmark log");
}

std::vector<LandmarkObservation> readLandmarkLog(const std::string& path) {
    std::vector<LandmarkObservation> out;
    for (const auto& f : readCsv(path, {kLandmarkHeader}, {23})) {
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
        const portal::PoseEstimate pose = portal::estimateFacePose(calibration, face.landmarksPx);
        if (!pose.valid) c.rejectionReason = pose.reason;
        else {
            c.eyeWorldM = pose.eyeWorldM;
            c.reprojectionRmsPx = pose.reprojectionRmsPx;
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
    for (const auto& face : frameFaces)
        if (face.candidateIndex >= 0) points.push_back(face.landmarksPx);
    const auto poses = solver_.solve(points, receivedNs);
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
        const portal::PoseEstimate& pose = poses[k++];
        if (!pose.valid) c.rejectionReason = pose.reason;
        else {
            c.eyeWorldM = pose.eyeWorldM;
            c.reprojectionRmsPx = pose.reprojectionRmsPx;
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
                if (!n["detect_interval"].empty()) {
                    const double d = numberField(n["detect_interval"], "detect_interval");
                    require(std::floor(d) == d, "detect_interval must be an integer");
                    cam.detectInterval = static_cast<int>(d);
                }
                if (!n["warm_start_pose"].empty()) cam.warmStartPose = boolField(n["warm_start_pose"], "warm_start_pose");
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
    } catch (const cv::Exception& e) {
        throw std::runtime_error("invalid viewer configuration " + path + ": " + e.what());
    }
    // W z: the viewer is in front of the anchor surface (SPEC 8.1, +Z towards the viewer).
    require(v.eyeZRefM >= 0.2 && v.eyeZRefM <= 5, "eye_z_ref_m must be 0.2..5 m");
    return v;
}

} // namespace madoverse
