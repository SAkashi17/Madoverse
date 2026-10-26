// The stereo mode's placement calibration (placement_calibration.hpp, SPEC 10.7).
#include "madoverse/placement_calibration.hpp"

#include "madoverse/json.hpp"

#include <opencv2/calib3d.hpp>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

Vec3 rotationVector(const RigidTransform& t) {
    const cv::Matx33d r(t.r[0], t.r[1], t.r[2], t.r[3], t.r[4], t.r[5], t.r[6], t.r[7], t.r[8]);
    cv::Vec3d v;
    cv::Rodrigues(r, v);
    return {v[0], v[1], v[2]};
}

RigidTransform fromRotationVector(const Vec3& v, const Vec3& t) {
    cv::Matx33d r;
    cv::Rodrigues(cv::Vec3d(v.x, v.y, v.z), r);
    RigidTransform out;
    for (int i = 0; i < 9; ++i) out.r[size_t(i)] = r.val[i];
    out.t = t;
    return out;
}

// The samples' robust mean: per-component medians, then the mean of the samples within 3 MAD of them (small
// rotations: rotation vectors average well).
SurfaceCorrection average(const std::string& id, const std::vector<RigidTransform>& samples) {
    std::vector<Vec3> rv, tv;
    for (const auto& s : samples) {
        rv.push_back(rotationVector(s));
        tv.push_back(s.t);
    }
    auto medianOf = [](const std::vector<Vec3>& v) {
        std::vector<double> x, y, z;
        for (const auto& p : v) {
            x.push_back(p.x);
            y.push_back(p.y);
            z.push_back(p.z);
        }
        return Vec3{median(x), median(y), median(z)};
    };
    const Vec3 mr = medianOf(rv), mt = medianOf(tv);
    std::vector<double> dr, dt;
    for (size_t i = 0; i < samples.size(); ++i) {
        dr.push_back(portal::length(rv[i] - mr));
        dt.push_back(portal::length(tv[i] - mt));
    }
    const double limitR = 3 * std::max(median(dr), 1e-4), limitT = 3 * std::max(median(dt), 1e-4);
    Vec3 sr{}, st{};
    int kept = 0;
    for (size_t i = 0; i < samples.size(); ++i)
        if (dr[i] <= limitR && dt[i] <= limitT) {
            sr = sr + rv[i];
            st = st + tv[i];
            ++kept;
        }
    SurfaceCorrection c;
    c.surfaceId = id;
    c.samples = kept;
    const Vec3 r = kept ? sr / kept : mr, t = kept ? st / kept : mt;
    c.correction = fromRotationVector(r, t);
    c.rotationDeg = portal::length(r) * 180 / M_PI;
    c.translationMm = portal::length(t) * 1000;
    double er = 0, et = 0;
    for (size_t i = 0; i < samples.size(); ++i)
        if (dr[i] <= limitR && dt[i] <= limitT) {
            er += std::pow(portal::length(rv[i] - r), 2);
            et += std::pow(portal::length(tv[i] - t), 2);
        }
    c.spreadDeg = kept ? std::sqrt(er / kept) * 180 / M_PI : 0;
    c.spreadMm = kept ? std::sqrt(et / kept) * 1000 : 0;
    return c;
}

// The joint robust solve: every frame's camera and every corrected surface's correction together (bundle
// adjustment with the frames eliminated: a 6 x 6 block per frame and the corrections' system after the Schur
// complement; Levenberg-Marquardt), each marker weighted by Geman-McClure on its corners' RMS error at scalePx.
// Steps are small rotations and translations applied in front (numeric derivatives).
struct JointMarker {
    int surface = -1;                     // index of its correction; -1: the anchor's (no correction)
    const std::array<Vec3, 4>* corners = nullptr; // in the screens file's W
    const MarkerDetection* seen = nullptr;
    bool used = true;
};
struct JointFrame {
    const CameraIntrinsics* intrinsics = nullptr;
    std::vector<JointMarker> markers;
    RigidTransform cameraFromWorld;
};

RigidTransform small(const double* d) { return fromRotationVector({d[0], d[1], d[2]}, {d[3], d[4], d[5]}); }

void project(const JointFrame& f, const JointMarker& m, const RigidTransform& cameraFromWorld, const std::vector<RigidTransform>& c, double* out) {
    const RigidTransform t = m.surface < 0 ? cameraFromWorld : cameraFromWorld * c[size_t(m.surface)];
    const CameraIntrinsics& k = *f.intrinsics;
    for (int j = 0; j < 4; ++j) {
        const Vec3 p = t.apply((*m.corners)[size_t(j)]);
        const double z = std::max(p.z, 1e-3);
        out[j * 2] = k.fx * p.x / z + k.cx - m.seen->corners[size_t(j)].x;
        out[j * 2 + 1] = k.fy * p.y / z + k.cy - m.seen->corners[size_t(j)].y;
    }
}

double jointCost(const std::vector<JointFrame>& frames, const std::vector<RigidTransform>& c, double scalePx) {
    const double s2 = scalePx * scalePx;
    double cost = 0, r[8];
    for (const auto& f : frames)
        for (const auto& m : f.markers) {
            if (!m.used) continue;
            project(f, m, f.cameraFromWorld, c, r);
            double e2 = 0;
            for (double x : r) e2 += x * x;
            e2 /= 4;
            cost += s2 * e2 / (s2 + e2);
        }
    return cost;
}

void jointSolve(std::vector<JointFrame>& frames, std::vector<RigidTransform>& c, double scalePx, int iterations) {
    const int n = int(c.size()) * 6;
    const double s2 = scalePx * scalePx, h = 1e-6;
    double lambda = 1e-4, cost = jointCost(frames, c, scalePx);
    for (int iteration = 0; iteration < iterations; ++iteration) {
        cv::Mat schur = cv::Mat::zeros(n, n, CV_64F), g = cv::Mat::zeros(n, 1, CV_64F);
        std::vector<cv::Mat> uInv(frames.size()), w(frames.size()), bp(frames.size());
        for (size_t i = 0; i < frames.size(); ++i) {
            const JointFrame& f = frames[i];
            std::vector<const JointMarker*> used;
            for (const auto& m : f.markers)
                if (m.used) used.push_back(&m);
            const int rows = int(used.size()) * 8;
            cv::Mat r(rows, 1, CV_64F), jp(rows, 6, CV_64F), jc = cv::Mat::zeros(rows, std::max(n, 1), CV_64F), weight(rows, 1, CV_64F);
            for (size_t k = 0; k < used.size(); ++k) {
                double* rk = r.ptr<double>(int(k) * 8);
                project(f, *used[k], f.cameraFromWorld, c, rk);
                double e2 = 0;
                for (int j = 0; j < 8; ++j) e2 += rk[j] * rk[j];
                e2 /= 4;
                for (int j = 0; j < 8; ++j) weight.at<double>(int(k) * 8 + j) = std::pow(s2 / (s2 + e2), 2);
            }
            double d[6], out[8];
            for (int a = 0; a < 6; ++a) {
                std::fill(d, d + 6, 0.0);
                d[a] = h;
                const RigidTransform moved = small(d) * f.cameraFromWorld;
                for (size_t k = 0; k < used.size(); ++k) {
                    project(f, *used[k], moved, c, out);
                    for (int j = 0; j < 8; ++j) jp.at<double>(int(k) * 8 + j, a) = (out[j] - r.at<double>(int(k) * 8 + j)) / h;
                }
            }
            for (size_t k = 0; k < used.size(); ++k) {
                const int s = used[k]->surface;
                if (s < 0) continue;
                for (int a = 0; a < 6; ++a) {
                    std::fill(d, d + 6, 0.0);
                    d[a] = h;
                    std::vector<RigidTransform> moved = c;
                    moved[size_t(s)] = small(d) * c[size_t(s)];
                    project(f, *used[k], f.cameraFromWorld, moved, out);
                    for (int j = 0; j < 8; ++j) jc.at<double>(int(k) * 8 + j, s * 6 + a) = (out[j] - r.at<double>(int(k) * 8 + j)) / h;
                }
            }
            if (n == 0) jc = cv::Mat::zeros(rows, 0, CV_64F);
            const cv::Mat wjp = jp.mul(cv::repeat(weight, 1, 6)), wr = r.mul(weight);
            cv::Mat u = jp.t() * wjp;
            for (int a = 0; a < 6; ++a) u.at<double>(a, a) += lambda * u.at<double>(a, a) + 1e-12;
            uInv[i] = u.inv(cv::DECOMP_CHOLESKY);
            bp[i] = jp.t() * wr;
            if (n == 0) continue;
            w[i] = wjp.t() * jc;              // 6 x n
            const cv::Mat wjc = jc.mul(cv::repeat(weight, 1, n));
            schur += jc.t() * wjc - w[i].t() * uInv[i] * w[i];
            g += jc.t() * wr - w[i].t() * uInv[i] * bp[i];
        }
        cv::Mat dc = cv::Mat::zeros(n, 1, CV_64F);
        if (n > 0) {
            for (int a = 0; a < n; ++a) schur.at<double>(a, a) += lambda * schur.at<double>(a, a) + 1e-12;
            if (!cv::solve(schur, -g, dc, cv::DECOMP_CHOLESKY)) break;
        }
        std::vector<JointFrame> tryFrames = frames;
        std::vector<RigidTransform> tryC = c;
        for (int s = 0; s < int(c.size()); ++s) tryC[size_t(s)] = small(dc.ptr<double>(s * 6)) * c[size_t(s)];
        for (size_t i = 0; i < frames.size(); ++i) {
            cv::Mat rhs = -bp[i];
            if (n > 0) rhs -= w[i] * dc;
            const cv::Mat dp = uInv[i] * rhs;
            tryFrames[i].cameraFromWorld = small(dp.ptr<double>(0)) * frames[i].cameraFromWorld;
        }
        const double next = jointCost(tryFrames, tryC, scalePx);
        if (next < cost) {
            const bool done = cost - next < 1e-9 * cost;
            frames = std::move(tryFrames);
            c = std::move(tryC);
            cost = next;
            lambda = std::max(lambda / 10, 1e-9);
            if (done) break;
        } else {
            lambda *= 10;
            if (lambda > 1e6) break;
        }
    }
}

// One frame's camera with the corrections fixed, without marker `skip` (Gauss-Newton, the same weights).
RigidTransform framePose(const JointFrame& f, const std::vector<RigidTransform>& c, size_t skip, double scalePx, int iterations) {
    const double s2 = scalePx * scalePx, h = 1e-6;
    RigidTransform pose = f.cameraFromWorld;
    double r[8], out[8];
    for (int iteration = 0; iteration < iterations; ++iteration) {
        cv::Matx66d jtj = cv::Matx66d::zeros();
        cv::Vec6d jtr = cv::Vec6d::all(0);
        for (size_t k = 0; k < f.markers.size(); ++k) {
            if (k == skip || !f.markers[k].used) continue;
            project(f, f.markers[k], pose, c, r);
            double e2 = 0;
            for (double x : r) e2 += x * x;
            const double w = std::pow(s2 / (s2 + e2 / 4), 2);
            double j[6][8];
            for (int a = 0; a < 6; ++a) {
                double d[6] = {0, 0, 0, 0, 0, 0};
                d[a] = h;
                project(f, f.markers[k], small(d) * pose, c, out);
                for (int i = 0; i < 8; ++i) j[a][i] = (out[i] - r[i]) / h;
            }
            for (int i = 0; i < 8; ++i)
                for (int a = 0; a < 6; ++a) {
                    jtr[a] += w * j[a][i] * r[i];
                    for (int b = 0; b < 6; ++b) jtj(a, b) += w * j[a][i] * j[b][i];
                }
        }
        for (int a = 0; a < 6; ++a) jtj(a, a) = jtj(a, a) * (1 + 1e-6) + 1e-12;
        cv::Vec6d step;
        if (!cv::solve(jtj, -jtr, step, cv::DECOMP_CHOLESKY)) break;
        pose = small(step.val) * pose;
        if (cv::norm(step) < 1e-10) break;
    }
    return pose;
}

double worstCornerPx(const double* r) {
    double worst = 0;
    for (int j = 0; j < 4; ++j) worst = std::max(worst, std::hypot(r[j * 2], r[j * 2 + 1]));
    return worst;
}

std::string num(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}

} // namespace

PlacementCalibrator::PlacementCalibrator(const Screens& screens, const MarkerLayout& screenMarkers, const ScreenMarkerSettings& settings,
                                         PlacementCalibrationConfig config)
    : screens_(screens), layout_(screenMarkers), surfaceOf_(screenMarkerSurfaces(screens, settings)), config_(config) {
    anchor_ = screens.anchorSurfaceId;
    const Surface* a = findSurface(screens, anchor_);
    if (!a || !a->enabled)
        for (const auto& s : screens.layout.surfaces)
            if (s.enabled) {
                anchor_ = s.id;
                break;
            }
    for (const auto& s : screens.layout.surfaces)
        if (s.enabled && s.id != anchor_) counts_[s.id] = 0;
    for (const auto& m : layout_.markers)
        if (const auto it = surfaceOf_.find(m.id); it != surfaceOf_.end()) {
            surfaceLayouts_[it->second].dictionary = layout_.dictionary;
            surfaceLayouts_[it->second].markers.push_back(m);
            // Which side of its surface the marker is on: left or right, bottom or top of the surface's centre.
            const Surface* s = findSurface(screens, it->second);
            const Vec3 right = s->b - s->a, up = s->c - s->a, centre = s->a + (right + up) * 0.5, d = m.centre() - centre;
            sidesOf_[m.id] = (portal::dot(d, right) < 0 ? 1 : 2) | (portal::dot(d, up) < 0 ? 4 : 8);
        }
}

std::optional<RigidTransform> PlacementCalibrator::surfacePose(const std::vector<MarkerDetection>& d, const CameraIntrinsics& k,
                                                               const std::string& surface) const {
    std::vector<MarkerDetection> own;
    int sides = 0;
    for (const auto& x : d)
        if (const auto it = surfaceOf_.find(x.id); it != surfaceOf_.end() && it->second == surface) {
            own.push_back(x);
            sides |= sidesOf_.at(x.id);
        }
    // Markers on its left and right and on its bottom and top: markers along one edge alone (the seam's, which
    // a phone near the seam sees most) leave the turn about that edge open (2026-10-26: the real calibration
    // turned B about the seam and dropped A's far markers instead).
    if (own.size() < 2 || sides != 15) return std::nullopt;
    const MarkerPose p = estimateMarkerPose(surfaceLayouts_.at(surface), own, k);
    if (!p.ok || p.ambiguous || p.rmsPx > config_.anchorMaxRmsPx || p.usedIds.size() < 2) return std::nullopt;
    return p.worldFromCamera;
}

void PlacementCalibrator::add(const std::vector<MarkerDetection>& detections, const CameraIntrinsics& intrinsics) {
    if (detections.size() < 2 || frames_.size() >= config_.maxFrames) return;
    Frame f{detections, intrinsics, std::nullopt, {}};
    if (!counts_.empty() && (f.anchor = surfacePose(detections, intrinsics, anchor_)))
        for (auto& [id, n] : counts_)
            if (const auto s = surfacePose(detections, intrinsics, id)) {
                f.samples[id] = *f.anchor * s->inverse(); // C = T_anchor T_s^-1
                ++n;
            }
    frames_.push_back(std::move(f));
}

double PlacementCalibrator::progress() const {
    if (counts_.empty()) return frames_.size() >= size_t(config_.minSamples) ? 1.0 : double(frames_.size()) / config_.minSamples;
    double p = 1;
    for (const auto& [id, n] : counts_) p = std::min(p, double(n) / config_.minSamples);
    return std::min(1.0, p);
}

std::map<std::string, int> PlacementCalibrator::samples() const { return counts_; }

PlacementResult PlacementCalibrator::solve() const {
    PlacementResult r;
    r.frames = int(frames_.size());
    // The start: each surface's samples averaged robustly.
    std::map<std::string, SurfaceCorrection> corrections;
    for (const auto& [id, n] : counts_) {
        std::vector<RigidTransform> samples;
        for (const auto& f : frames_)
            if (const auto it = f.samples.find(id); it != f.samples.end()) samples.push_back(it->second);
        if (int(samples.size()) < config_.minSamples) {
            r.reason = "too_few_samples";
            return r;
        }
        corrections[id] = average(id, samples);
    }
    auto placed = [&](int id) {
        auto corners = layout_.find(id)->corners;
        if (const auto c = corrections.find(surfaceOf_.at(id)); c != corrections.end())
            for (auto& p : corners) p = c->second.correction.apply(p);
        return corners;
    };
    // The frames with three markers or more (at most 600, evenly), each with the camera from all its markers on
    // the start's placement.
    std::vector<std::string> ids; // the corrected surfaces, in the corrections' order
    std::vector<RigidTransform> c;
    for (const auto& [id, correction] : corrections) {
        ids.push_back(id);
        c.push_back(correction.correction);
    }
    std::vector<JointFrame> joint;
    {
        MarkerLayout start = layout_;
        for (auto& m : start.markers)
            if (surfaceOf_.count(m.id)) m.corners = placed(m.id);
        MarkerPoseOptions o;
        o.maxRmsPx = 1e9;
        o.rejectAmbiguous = false;
        const size_t step = std::max<size_t>(1, frames_.size() / 600);
        for (size_t i = 0; i < frames_.size(); i += step) {
            JointFrame f;
            f.intrinsics = &frames_[i].intrinsics;
            for (const auto& d : frames_[i].detections) {
                const auto it = surfaceOf_.find(d.id);
                const MarkerPlacement* m = layout_.find(d.id);
                if (it == surfaceOf_.end() || !m) continue;
                const auto k = std::find(ids.begin(), ids.end(), it->second);
                f.markers.push_back({k == ids.end() ? -1 : int(k - ids.begin()), &m->corners, &d, true});
            }
            if (f.markers.size() < 3) continue;
            const MarkerPose p = estimateMarkerPose(start, frames_[i].detections, frames_[i].intrinsics, o);
            if (!p.ok) continue;
            f.cameraFromWorld = p.worldFromCamera.inverse();
            joint.push_back(std::move(f));
        }
    }
    // All together, robustly, at a scale that narrows from 16 to 2 px: a marker that disagrees (hidden at a
    // seam, on either surface) stops pulling while the start's error is taken out.
    for (const double scale : {16.0, 8.0, 4.0, 2.0}) jointSolve(joint, c, scale, 8);
    // Each marker as the others of its frame put it (the camera solved again without it, the corrections
    // fixed): one whose worst corner is beyond markerResidualPx in more than markerOutlierShare of its frames
    // disagrees. The worst is left out (every surface keeps two markers for its own pose), everything solved
    // again without it, and the rest checked again.
    std::vector<int> excluded;
    for (;;) {
        std::map<int, std::vector<double>> residuals;
        for (const auto& f : joint) {
            int used = 0;
            for (const auto& m : f.markers) used += m.used;
            if (used < 3) continue;
            for (size_t k = 0; k < f.markers.size(); ++k) {
                if (!f.markers[k].used) continue;
                double r8[8];
                project(f, f.markers[k], framePose(f, c, k, 2.0, 6), c, r8);
                residuals[f.markers[k].seen->id].push_back(worstCornerPx(r8));
            }
        }
        // The share must also be three times the markers' typical share (noisier corners make every marker
        // disagree more often; then it takes a clearer outlier).
        std::vector<double> shares;
        for (const auto& [id, v] : residuals) {
            MarkerCheck& m = r.markers[id];
            m.seen = int(v.size());
            m.disagreed = int(std::count_if(v.begin(), v.end(), [&](double x) { return x > config_.markerResidualPx; }));
            m.medianResidualPx = median(v);
            shares.push_back(double(m.disagreed) / m.seen);
        }
        int worst = -1;
        double worstShare = std::max(config_.markerOutlierShare, 3 * median(shares));
        for (const auto& [id, v] : residuals) {
            const MarkerCheck& m = r.markers[id];
            int left = 0;
            for (const auto& [other, surface] : surfaceOf_) left += surface == surfaceOf_.at(id) && !isExcluded(excluded, other);
            const double share = double(m.disagreed) / m.seen;
            if (m.seen >= config_.markerMinFrames && share > worstShare && left > 2) {
                worst = id;
                worstShare = share;
            }
        }
        if (worst < 0) break;
        r.markers[worst].excluded = true;
        excluded.push_back(worst);
        for (auto& f : joint)
            for (auto& m : f.markers) m.used = !isExcluded(excluded, m.seen->id);
        for (const double scale : {4.0, 2.0}) jointSolve(joint, c, scale, 8);
    }
    std::sort(excluded.begin(), excluded.end());
    for (auto& t : c) t = fromRotationVector(rotationVector(t), t.t); // exactly a rotation
    for (size_t i = 0; i < ids.size(); ++i) {
        SurfaceCorrection& s = corrections[ids[i]];
        s.correction = c[i];
        s.rotationDeg = portal::length(rotationVector(c[i])) * 180 / M_PI;
        s.translationMm = portal::length(c[i].t) * 1000;
        r.surfaces.push_back(s);
    }
    r.ok = true;
    r.excludedMarkers = excluded;
    return r;
}

Screens applyPlacement(const Screens& screens, const std::vector<SurfaceCorrection>& corrections) {
    Screens out = screens;
    for (const auto& c : corrections)
        for (auto& s : out.layout.surfaces)
            if (s.id == c.surfaceId) {
                s.a = c.correction.apply(s.a);
                s.b = c.correction.apply(s.b);
                s.c = c.correction.apply(s.c);
                ++s.revision;
            }
    // The seams beside a corrected surface: their gaps as the true placement has them.
    for (auto& a : out.layout.adjacency)
        for (const auto& c : corrections)
            if (a.surfaceA == c.surfaceId || a.surfaceB == c.surfaceId) a.gapM = measuredGapM(out, a);
    ++out.layout.revision;
    return out;
}

std::string placementJson(const SavedPlacement& p) {
    std::ostringstream o;
    o << "{\n  \"schema_version\": 1,\n  \"screens_sha256\": \"" << p.screensSha256 << "\",\n  \"calibrated_unix_s\": " << p.calibratedUnixS
      << ",\n  \"surfaces\": [";
    for (size_t i = 0; i < p.surfaces.size(); ++i) {
        const auto& s = p.surfaces[i];
        o << (i ? "," : "") << "\n    {\"id\": \"" << s.surfaceId << "\", \"r\": [";
        for (size_t k = 0; k < 9; ++k) o << (k ? ", " : "") << num(s.correction.r[k]);
        o << "], \"t\": [" << num(s.correction.t.x) << ", " << num(s.correction.t.y) << ", " << num(s.correction.t.z) << "], \"samples\": " << s.samples << "}";
    }
    o << "\n  ],\n  \"excluded_markers\": [";
    for (size_t i = 0; i < p.excludedMarkers.size(); ++i) o << (i ? ", " : "") << p.excludedMarkers[i];
    o << "]\n}\n";
    return o.str();
}

SavedPlacement parsePlacement(const std::string& text) {
    const Json j = Json::parse(text, 8);
    auto fail = [](const std::string& what) { throw std::runtime_error("placement: " + what); };
    if (!j.isObject()) fail("must be an object");
    const std::set<std::string> keys{"schema_version", "screens_sha256", "calibrated_unix_s", "surfaces", "excluded_markers"};
    for (const auto& [k, v] : j.members()) {
        (void)v;
        if (!keys.count(k)) fail("unknown key " + k);
    }
    const Json* version = j.find("schema_version");
    if (!version || !version->isNumber() || version->numberText() != "1") fail("schema_version must be 1");
    SavedPlacement p;
    const Json* sha = j.find("screens_sha256");
    if (!sha || !sha->isString() || sha->string().size() != 64) fail("screens_sha256 must be 64 hex digits");
    p.screensSha256 = sha->string();
    if (const Json* t = j.find("calibrated_unix_s"); t && t->isNumber()) p.calibratedUnixS = int64_t(t->number());
    const Json* surfaces = j.find("surfaces");
    if (!surfaces || !surfaces->isArray()) fail("surfaces must be an array");
    if (surfaces->items().size() > 16) fail("at most 16 surfaces");
    for (const auto& s : surfaces->items()) {
        if (!s.isObject()) fail("a surface must be an object");
        for (const auto& [k, v] : s.members()) {
            (void)v;
            if (k != "id" && k != "r" && k != "t" && k != "samples") fail("unknown key surfaces[]." + k);
        }
        const Json* id = s.find("id");
        const Json* r = s.find("r");
        const Json* t = s.find("t");
        if (!id || !id->isString() || id->string().empty() || id->string().size() > 64 || !r || !r->isArray() || r->items().size() != 9 || !t ||
            !t->isArray() || t->items().size() != 3)
            fail("a surface needs id, r (9) and t (3)");
        for (const auto& x : r->items())
            if (!x.isNumber()) fail("r holds numbers");
        for (const auto& x : t->items())
            if (!x.isNumber() || std::abs(x.number()) > 1) fail("t holds numbers within 1 m (a correction, not a placement)");
        for (const auto& done : p.surfaces)
            if (done.surfaceId == id->string()) fail("surface " + done.surfaceId + " twice");
        std::array<double, 16> m = portal::Mat4::identity().m;
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col) m[size_t(col * 4 + row)] = r->items()[size_t(row * 3 + col)].number();
        for (int k = 0; k < 3; ++k) m[size_t(12 + k)] = t->items()[size_t(k)].number();
        SurfaceCorrection c;
        c.surfaceId = id->string();
        portal::Mat4 mat;
        mat.m = m;
        c.correction = RigidTransform::fromMatrix(mat); // a proper rotation, or it throws
        if (const Json* n = s.find("samples"); n && n->isNumber()) c.samples = int(n->number());
        c.rotationDeg = portal::length(rotationVector(c.correction)) * 180 / M_PI;
        c.translationMm = portal::length(c.correction.t) * 1000;
        p.surfaces.push_back(c);
    }
    if (const Json* e = j.find("excluded_markers")) {
        if (!e->isArray()) fail("excluded_markers must be an array");
        for (const auto& x : e->items()) {
            if (!x.isNumber()) fail("excluded_markers are ids");
            p.excludedMarkers.push_back(int(x.number()));
        }
    }
    return p;
}

std::optional<SavedPlacement> loadPlacement(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream text;
    text << in.rdbuf();
    return parsePlacement(text.str());
}

void savePlacement(const std::string& path, const SavedPlacement& placement) {
    namespace fs = std::filesystem;
    const fs::path file(path), directory = file.parent_path().empty() ? fs::path(".") : file.parent_path();
    fs::create_directories(directory);
    ::chmod(directory.c_str(), 0700);
    const std::string data = placementJson(placement);
    // Created 0600 (personal calibration data), written, synced, renamed.
    const std::string temporary = path + ".tmp-" + std::to_string(::getpid());
    ::unlink(temporary.c_str());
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
    if (::rename(temporary.c_str(), path.c_str()) != 0) {
        ::unlink(temporary.c_str());
        throw std::runtime_error("cannot replace " + path);
    }
}

} // namespace madoverse
