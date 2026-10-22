#include "madoverse/stereo.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/core.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr size_t kRememberedFrames = 4096;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

cv::Vec3d cvVec(const Vec3& v) { return {v.x, v.y, v.z}; }
Vec3 vec(const cv::Vec3d& v) { return {v[0], v[1], v[2]}; }

cv::Matx33d rotation(const RigidTransform& t) { return cv::Matx33d(t.r.data()); }

std::string jsonNumbers(const double* values, size_t n) {
    std::ostringstream out;
    out << std::setprecision(17) << '[';
    for (size_t i = 0; i < n; ++i) out << (i ? ", " : "") << values[i];
    out << ']';
    return out.str();
}

std::vector<double> numbers(const cv::FileNode& n, size_t count, const std::string& name) {
    require(n.isSeq() && n.size() == count, "stereo calibration: " + name + " needs " + std::to_string(count) + " numbers");
    std::vector<double> out;
    for (const auto& v : n) {
        require(v.isInt() || v.isReal(), "stereo calibration: nonnumeric " + name);
        out.push_back(static_cast<double>(v));
        require(std::isfinite(out.back()), "stereo calibration: nonfinite " + name);
    }
    return out;
}

Landmarks interpolate(const Landmarks& a, const Landmarks& b, double t) {
    Landmarks out{};
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 2; ++j) out[i][j] = a[i][j] * (1 - t) + b[i][j] * t;
    return out;
}

} // namespace

std::string intrinsicsHash(const portal::TrackingCalibration& c) {
    std::ostringstream text;
    text << std::setprecision(17) << c.imageWidth << 'x' << c.imageHeight;
    for (double v : c.cameraMatrix) text << ',' << v;
    text << '|';
    for (double v : c.distortion) text << ',' << v;
    uint64_t hash = 1469598103934665603ull;
    for (unsigned char ch : text.str()) {
        hash ^= ch;
        hash *= 1099511628211ull;
    }
    std::ostringstream hex;
    hex << std::hex << std::setw(16) << std::setfill('0') << hash;
    return hex.str();
}

void validateStereoCalibration(const StereoCalibration& s, const portal::TrackingCalibration& left,
                               const portal::TrackingCalibration& right) {
    require(!s.leftId.empty() && !s.rightId.empty() && s.leftId != s.rightId, "stereo calibration needs two different camera IDs");
    RigidTransform::fromMatrix(s.rightFromLeft.matrix()); // proper rotation, finite
    require(s.baselineM() >= 0.01, "stereo baseline must be at least 1 cm (zero or swapped calibration?)");
    require(s.generation >= 1, "stereo generation must be positive");
    require(s.leftIntrinsicsHash == intrinsicsHash(left), "left intrinsics changed since the stereo calibration: recalibrate");
    require(s.rightIntrinsicsHash == intrinsicsHash(right), "right intrinsics changed since the stereo calibration: recalibrate");
}

Mat4 worldFromRightCamera(const StereoCalibration& s, const portal::TrackingCalibration& left) {
    return left.worldFromCamera * s.rightFromLeft.inverse().matrix();
}

void saveStereoCalibration(const StereoCalibration& s, const std::string& path) {
    std::ostringstream out;
    out << std::setprecision(17) << "{\n  \"schema_version\": 1,\n"
        << "  \"left_camera_id\": \"" << s.leftId << "\",\n  \"right_camera_id\": \"" << s.rightId << "\",\n"
        << "  \"left_intrinsics_hash\": \"" << s.leftIntrinsicsHash << "\",\n"
        << "  \"right_intrinsics_hash\": \"" << s.rightIntrinsicsHash << "\",\n"
        << "  \"convention\": \"p_Cright = R * p_Cleft + t\",\n"
        << "  \"R_right_from_left_row_major\": " << jsonNumbers(s.rightFromLeft.r.data(), 9) << ",\n";
    const double t[3] = {s.rightFromLeft.t.x, s.rightFromLeft.t.y, s.rightFromLeft.t.z};
    out << "  \"t_right_from_left_m\": " << jsonNumbers(t, 3) << ",\n"
        << "  \"baseline_m\": " << s.baselineM() << ",\n"
        << "  \"board\": {\"cols\": " << s.board.cols << ", \"rows\": " << s.board.rows << ", \"square_m\": " << s.board.squareM << "},\n"
        << "  \"rms_px\": " << s.rmsPx << ",\n  \"approximate\": " << (s.approximate ? "true" : "false") << ",\n"
        << "  \"generation\": " << s.generation << "\n}\n";
    portal::writeFileAtomically(path, out.str());
}

StereoCalibration loadStereoCalibration(const std::string& path) {
    StereoCalibration s;
    try {
        cv::FileStorage fs(path, cv::FileStorage::READ | cv::FileStorage::FORMAT_JSON);
        require(fs.isOpened(), "cannot read stereo calibration: " + path);
        const auto root = fs.root();
        require(static_cast<int>(root["schema_version"]) == 1, "stereo calibration schema_version must be 1");
        auto text = [&](const char* key) {
            require(root[key].isString(), std::string("stereo calibration: missing ") + key);
            return static_cast<std::string>(root[key]);
        };
        s.leftId = text("left_camera_id");
        s.rightId = text("right_camera_id");
        s.leftIntrinsicsHash = text("left_intrinsics_hash");
        s.rightIntrinsicsHash = text("right_intrinsics_hash");
        const auto r = numbers(root["R_right_from_left_row_major"], 9, "R_right_from_left_row_major");
        const auto t = numbers(root["t_right_from_left_m"], 3, "t_right_from_left_m");
        RigidTransform rt;
        std::copy(r.begin(), r.end(), rt.r.begin());
        rt.t = {t[0], t[1], t[2]};
        s.rightFromLeft = RigidTransform::fromMatrix(rt.matrix());
        const auto board = root["board"];
        require(board.isMap(), "stereo calibration: missing board");
        s.board = {static_cast<int>(board["cols"]), static_cast<int>(board["rows"]), static_cast<double>(board["square_m"])};
        s.rmsPx = static_cast<double>(root["rms_px"]);
        s.approximate = static_cast<int>(root["approximate"]) != 0;
        const double generation = static_cast<double>(root["generation"]);
        require(generation >= 1 && std::floor(generation) == generation, "stereo generation must be a positive integer");
        s.generation = static_cast<uint64_t>(generation);
    } catch (const cv::Exception& e) {
        throw std::runtime_error("invalid stereo calibration " + path + ": " + e.what());
    }
    return s;
}

StereoCalibration calibrateStereo(const portal::ChessboardSpec& board, const portal::TrackingCalibration& left,
                                  const portal::TrackingCalibration& right, const std::string& leftId,
                                  const std::string& rightId,
                                  const std::vector<std::vector<cv::Point2f>>& leftCorners,
                                  const std::vector<std::vector<cv::Point2f>>& rightCorners) {
    require(leftCorners.size() == rightCorners.size() && leftCorners.size() >= 3,
            "stereo calibration needs at least three board views seen by both cameras");
    const auto object = portal::chessboardPoints(board);
    for (size_t i = 0; i < leftCorners.size(); ++i)
        require(leftCorners[i].size() == object.size() && rightCorners[i].size() == object.size(),
                "every stereo view needs all board corners in both cameras");
    const std::vector<std::vector<cv::Point3f>> objects(leftCorners.size(), object);
    cv::Mat k1(cv::Matx33d(left.cameraMatrix.data())), k2(cv::Matx33d(right.cameraMatrix.data()));
    cv::Mat d1(left.distortion, true), d2(right.distortion, true);
    cv::Mat r, t, e, f;
    const double rms = cv::stereoCalibrate(objects, leftCorners, rightCorners, k1, d1, k2, d2,
                                           cv::Size(left.imageWidth, left.imageHeight), r, t, e, f,
                                           cv::CALIB_FIX_INTRINSIC,
                                           cv::TermCriteria(cv::TermCriteria::COUNT + cv::TermCriteria::EPS, 200, 1e-12));
    require(std::isfinite(rms), "stereo calibration did not converge");
    StereoCalibration s;
    s.leftId = leftId;
    s.rightId = rightId;
    s.leftIntrinsicsHash = intrinsicsHash(left);
    s.rightIntrinsicsHash = intrinsicsHash(right);
    RigidTransform rt;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) rt.r[row * 3 + col] = r.at<double>(row, col);
    rt.t = {t.at<double>(0), t.at<double>(1), t.at<double>(2)};
    s.rightFromLeft = RigidTransform::fromMatrix(rt.matrix());
    s.board = board;
    s.rmsPx = rms;
    s.approximate = left.approximate || right.approximate;
    validateStereoCalibration(s, left, right);
    return s;
}

StereoEye triangulateFace(const StereoCalibration& stereo, const portal::TrackingCalibration& left,
                          const portal::TrackingCalibration& right, const Landmarks& leftPx, const Landmarks& rightPx,
                          const StereoLimits& limits) {
    StereoEye out;
    try {
        std::vector<cv::Point2d> pl, pr;
        for (int i = 0; i < 5; ++i) {
            if (!std::isfinite(leftPx[i][0]) || !std::isfinite(leftPx[i][1]) || !std::isfinite(rightPx[i][0]) ||
                !std::isfinite(rightPx[i][1])) {
                out.reason = "nonfinite_landmarks";
                return out;
            }
            pl.emplace_back(leftPx[i][0], leftPx[i][1]);
            pr.emplace_back(rightPx[i][0], rightPx[i][1]);
        }
        const cv::Matx33d kl(left.cameraMatrix.data()), kr(right.cameraMatrix.data());
        const cv::Mat dl(left.distortion, true), dr(right.distortion, true);
        // Normalized coordinates (K and distortion removed once); projection matrices without K.
        std::vector<cv::Point2d> nl, nr;
        cv::undistortPoints(pl, nl, kl, dl);
        cv::undistortPoints(pr, nr, kr, dr);
        const cv::Matx33d R = rotation(stereo.rightFromLeft);
        const cv::Vec3d t = cvVec(stereo.rightFromLeft.t);
        const cv::Matx34d projectionLeft(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0);
        const cv::Matx34d projectionRight(R(0, 0), R(0, 1), R(0, 2), t[0], R(1, 0), R(1, 1), R(1, 2), t[1], R(2, 0),
                                          R(2, 1), R(2, 2), t[2]);
        cv::Mat homogeneous;
        cv::triangulatePoints(projectionLeft, projectionRight, nl, nr, homogeneous);
        homogeneous.convertTo(homogeneous, CV_64F);
        const cv::Vec3d rightCentre = -(R.t() * t);
        std::vector<cv::Point3d> points;
        double minAngle = 180;
        for (int i = 0; i < 5; ++i) {
            const double w = homogeneous.at<double>(3, i);
            if (!std::isfinite(w) || std::abs(w) < 1e-12) {
                out.reason = "degenerate_triangulation";
                return out;
            }
            const cv::Vec3d x(homogeneous.at<double>(0, i) / w, homogeneous.at<double>(1, i) / w, homogeneous.at<double>(2, i) / w);
            const cv::Vec3d inRight = R * x + t;
            if (!(x[2] > 0) || !(inRight[2] > 0)) {
                out.reason = "negative_depth";
                return out;
            }
            const cv::Vec3d a = x, b = x - rightCentre;
            const double angle = std::acos(std::clamp(a.dot(b) / (cv::norm(a) * cv::norm(b)), -1.0, 1.0)) * 180 / kPi;
            minAngle = std::min(minAngle, angle);
            points.emplace_back(x[0], x[1], x[2]);
            out.pointsLeftM[i] = vec(x);
        }
        out.minIntersectionDegrees = minAngle;
        if (minAngle < limits.minIntersectionDegrees) {
            out.reason = "small_intersection_angle";
            return out;
        }
        std::vector<cv::Point2d> reprojectedLeft, reprojectedRight;
        cv::Vec3d rvec;
        cv::Rodrigues(R, rvec);
        cv::projectPoints(points, cv::Vec3d(0, 0, 0), cv::Vec3d(0, 0, 0), kl, dl, reprojectedLeft);
        cv::projectPoints(points, rvec, t, kr, dr, reprojectedRight);
        double squared = 0;
        for (int i = 0; i < 5; ++i) {
            const auto a = reprojectedLeft[i] - pl[i], b = reprojectedRight[i] - pr[i];
            squared += a.dot(a) + b.dot(b);
        }
        out.reprojectionRmsPx = std::sqrt(squared / 10.0);
        if (!(out.reprojectionRmsPx <= limits.maxReprojectionRmsPx)) {
            out.reason = "reprojection_error";
            return out;
        }
        // Landmark distances against the personal-scale face model (fixed scale).
        std::array<cv::Vec3d, 5> model;
        for (int i = 0; i < 5; ++i) model[i] = cvVec(left.facePointsHeadM[i] * left.faceScale);
        double shape = 0;
        for (int i = 0; i < 5; ++i)
            for (int j = i + 1; j < 5; ++j) {
                const double expected = cv::norm(model[i] - model[j]);
                const double observed = cv::norm(cv::Vec3d(points[i].x - points[j].x, points[i].y - points[j].y, points[i].z - points[j].z));
                shape = std::max(shape, std::abs(observed - expected) / expected);
            }
        out.maxShapeError = shape;
        if (shape > limits.maxShapeError) {
            out.reason = "face_shape";
            return out;
        }
        // Rigid fit (Kabsch, no scale) of the model onto the triangulated points.
        cv::Vec3d cm(0, 0, 0), cx(0, 0, 0);
        for (int i = 0; i < 5; ++i) {
            cm += model[i];
            cx += cv::Vec3d(points[i].x, points[i].y, points[i].z);
        }
        cm *= 0.2;
        cx *= 0.2;
        cv::Matx33d h = cv::Matx33d::zeros();
        for (int i = 0; i < 5; ++i) {
            const cv::Vec3d m = model[i] - cm, x = cv::Vec3d(points[i].x, points[i].y, points[i].z) - cx;
            h += m * x.t();
        }
        cv::Matx31d w;
        cv::Matx33d U, Vt;
        cv::SVD::compute(h, w, U, Vt);
        cv::Matx33d head = Vt.t() * U.t();
        if (cv::determinant(head) < 0) {
            cv::Matx33d flip = cv::Matx33d::eye();
            flip(2, 2) = -1;
            head = Vt.t() * flip * U.t();
        }
        const cv::Vec3d translation = cx - head * cm;
        double residual = 0;
        for (int i = 0; i < 5; ++i) {
            const cv::Vec3d d = head * model[i] + translation - cv::Vec3d(points[i].x, points[i].y, points[i].z);
            residual += d.dot(d);
        }
        out.fitRmsM = std::sqrt(residual / 5.0);
        if (!(out.fitRmsM <= limits.maxFitRmsM)) {
            out.reason = "rigid_fit_residual";
            return out;
        }
        const cv::Vec3d eyeCamera = head * cvVec(left.eyeHeadM * left.faceScale) + translation;
        const auto world = left.worldFromCamera.apply({eyeCamera[0], eyeCamera[1], eyeCamera[2], 1});
        out.eyeWorldM = {world[0], world[1], world[2]};
        out.cameraDepthM = eyeCamera[2];
        out.yawDegrees = std::atan2(head(0, 2), head(2, 2)) * 180 / kPi;
        out.valid = portal::finite(out.eyeWorldM) && out.cameraDepthM > 0;
        if (!out.valid) out.reason = "nonfinite_eye";
    } catch (const cv::Exception& e) {
        out.valid = false;
        out.reason = std::string("triangulation_error: ") + e.what();
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
StereoPairer::StereoPairer(PairingConfig config, std::string leftId, std::string rightId)
    : config_(config), leftId_(std::move(leftId)), rightId_(std::move(rightId)) {
    require(leftId_ != rightId_ && !leftId_.empty() && !rightId_.empty(), "pairing needs two camera IDs");
    require(config_.maxQueue >= 1 && config_.maxAgeNs > 0 && config_.maxWaitNs >= 0 && config_.maxTimeDifferenceNs > 0,
            "invalid pairing limits");
}

bool StereoPairer::remember(const CameraFrame& f) {
    const auto key = std::make_tuple(f.cameraId, f.epoch, f.sequence);
    if (!seen_.insert(key).second) return false;
    seenOrder_.push_back(key);
    if (seenOrder_.size() > kRememberedFrames) {
        seen_.erase(seenOrder_.front());
        seenOrder_.pop_front();
    }
    return true;
}

void StereoPairer::announce(const std::string& cameraId, uint64_t epoch, uint64_t sequence, int64_t receivedNs) {
    const bool isLeft = cameraId == leftId_;
    require(isLeft || cameraId == rightId_, "announcement from an unpaired camera: " + cameraId);
    if (epoch < (isLeft ? leftEpoch_ : rightEpoch_)) return;
    auto& flight = isLeft ? leftInFlight_ : rightInFlight_;
    flight.emplace_back(sequence, receivedNs);
    while (flight.size() > 4 * config_.maxQueue) flight.pop_front();
    auto& seen = isLeft ? leftLastSeenNs_ : rightLastSeenNs_;
    seen = std::max(seen, receivedNs);
}

void StereoPairer::push(const CameraFrame& f) {
    const bool isLeft = f.cameraId == leftId_;
    {
        auto& flight = isLeft ? leftInFlight_ : rightInFlight_;
        flight.erase(std::remove_if(flight.begin(), flight.end(),
                                    [&](const auto& x) { return x.first == f.sequence || x.second <= f.receivedNs; }),
                     flight.end());
        auto& seen = isLeft ? leftLastSeenNs_ : rightLastSeenNs_;
        seen = std::max(seen, f.receivedNs);
    }
    require(isLeft || f.cameraId == rightId_, "frame from an unpaired camera: " + f.cameraId);
    require(f.completedNs >= f.receivedNs, "frame completion precedes receipt");
    auto& queue = isLeft ? left_ : right_;
    auto& epoch = isLeft ? leftEpoch_ : rightEpoch_;
    if (f.epoch < epoch) {
        ++stats_.staleEpoch;
        return;
    }
    if (f.epoch > epoch) { // reconnect: frames of the old connection are no longer valid
        stats_.staleEpoch += queue.size();
        queue.clear();
        epoch = f.epoch;
    }
    if (!queue.empty() && f.receivedNs <= queue.back().frame.receivedNs) {
        ++stats_.duplicates;
        return;
    }
    if (!remember(f)) {
        ++stats_.duplicates;
        return;
    }
    queue.push_back({f, false});
    while (queue.size() > config_.maxQueue) {
        queue.pop_front();
        ++stats_.droppedCapacity;
    }
}

std::vector<PairEvent> StereoPairer::poll(int64_t nowNs) {
    std::vector<PairEvent> events;
    for (auto* queue : {&left_, &right_})
        while (!queue->empty() && nowNs - queue->front().frame.receivedNs > config_.maxAgeNs) {
            if (!queue->front().usedAsPartner) ++stats_.droppedAge;
            queue->pop_front();
        }
    for (auto* flight : {&leftInFlight_, &rightInFlight_})
        while (!flight->empty() && nowNs - flight->front().second > config_.maxAgeNs) flight->pop_front();
    auto emit = [&](PairEvent e) {
        if (e.representativeNs <= lastEmittedNs_) { // never hand the engine a time that does not advance
            ++stats_.duplicates;
            return;
        }
        lastEmittedNs_ = e.representativeNs;
        events.push_back(std::move(e));
    };
    while (true) {
        // Key = the frame an output is built for. Without interpolation, the oldest frame of either
        // camera. With interpolation the left (primary) frames are the keys and right frames are
        // partners; a right frame becomes a single only when no left frame can claim it any more.
        auto l = left_.begin();
        auto r = right_.begin();
        while (r != right_.end() && r->usedAsPartner) ++r;
        if (l == left_.end() && r == right_.end()) break;
        if (config_.interpolate && l == left_.end()) {
            if (nowNs < r->frame.completedNs + config_.maxWaitNs + config_.maxTimeDifferenceNs) break;
            PairEvent e;
            e.kind = PairEvent::Kind::rightOnly;
            e.right = r->frame;
            e.representativeNs = r->frame.receivedNs;
            right_.erase(r);
            ++stats_.rightOnly;
            emit(std::move(e));
            continue;
        }
        const bool keyLeft = config_.interpolate || r == right_.end() ||
                             (l != left_.end() && l->frame.receivedNs <= r->frame.receivedNs);
        auto& own = keyLeft ? left_ : right_;
        auto& other = keyLeft ? right_ : left_;
        const auto key = keyLeft ? l : r;
        const CameraFrame frame = key->frame;
        const int64_t t = frame.receivedNs;
        // A partner already captured and still in inference is worth waiting for (within max_age).
        const auto& otherFlight = keyLeft ? rightInFlight_ : leftInFlight_;
        const bool partnerInFlight = std::any_of(otherFlight.begin(), otherFlight.end(), [&](const auto& x) {
            return std::llabs(x.second - t) <= config_.maxTimeDifferenceNs;
        });
        const int64_t otherSeen = keyLeft ? rightLastSeenNs_ : leftLastSeenNs_;
        const bool otherAlive = otherSeen != INT64_MIN && nowNs - otherSeen <= config_.maxAgeNs;
        const bool windowClosed = nowNs >= t + config_.maxTimeDifferenceNs + config_.maxWaitNs;
        const bool expired = !otherAlive || (!partnerInFlight && windowClosed) ||
                             (!other.empty() && other.back().frame.receivedNs > t + config_.maxTimeDifferenceNs);

        if (config_.interpolate && keyLeft) {
            // Partner landmarks interpolated to the left receipt time from right frames on both sides.
            auto before = right_.end(), after = right_.end();
            for (auto it = right_.begin(); it != right_.end(); ++it) {
                if (it->frame.receivedNs <= t && t - it->frame.receivedNs <= config_.maxTimeDifferenceNs) before = it;
                if (it->frame.receivedNs >= t && it->frame.receivedNs - t <= config_.maxTimeDifferenceNs && after == right_.end()) after = it;
            }
            if (before != right_.end() && after != right_.end() && before->frame.landmarks && after->frame.landmarks &&
                frame.landmarks) {
                PairEvent e;
                e.kind = PairEvent::Kind::pair;
                e.left = frame;
                e.right = after->frame;
                const int64_t span = after->frame.receivedNs - before->frame.receivedNs;
                const double s = span > 0 ? double(t - before->frame.receivedNs) / double(span) : 0.0;
                e.right.landmarks = interpolate(*before->frame.landmarks, *after->frame.landmarks, s);
                e.right.receivedNs = t;
                e.right.completedNs = std::max(before->frame.completedNs, after->frame.completedNs);
                e.interpolated = true;
                e.representativeNs = t;
                before->usedAsPartner = after->usedAsPartner = true;
                own.erase(key);
                ++stats_.pairs;
                ++stats_.interpolatedPairs;
                emit(std::move(e));
                continue;
            }
            if (!expired && before != right_.end() && after == right_.end()) break; // wait for the later frame
        }

        // Nearest partner within the time limit.
        auto best = other.end();
        int64_t bestDifference = INT64_MAX;
        for (auto it = other.begin(); it != other.end(); ++it) {
            if (it->usedAsPartner && !config_.interpolate) continue;
            const int64_t d = std::llabs(it->frame.receivedNs - t);
            if (d <= config_.maxTimeDifferenceNs && d < bestDifference) best = it, bestDifference = d;
        }
        if (best != other.end()) {
            // A later frame of the other camera could still be closer; wait unless one already exists.
            const bool laterExists = other.back().frame.receivedNs >= t;
            if (best->frame.receivedNs < t && !laterExists && !expired) break;
            PairEvent e;
            e.kind = PairEvent::Kind::pair;
            e.left = keyLeft ? frame : best->frame;
            e.right = keyLeft ? best->frame : frame;
            e.timeDifferenceNs = bestDifference;
            e.representativeNs = std::min(t, best->frame.receivedNs);
            own.erase(key);
            if (config_.interpolate) best->usedAsPartner = true;
            else other.erase(best);
            ++stats_.pairs;
            emit(std::move(e));
            continue;
        }
        if (!expired) break; // keep the time order: later frames wait behind this one
        PairEvent e;
        e.kind = keyLeft ? PairEvent::Kind::leftOnly : PairEvent::Kind::rightOnly;
        (keyLeft ? e.left : e.right) = frame;
        e.representativeNs = t;
        own.erase(key);
        ++(keyLeft ? stats_.leftOnly : stats_.rightOnly);
        emit(std::move(e));
    }
    // Interpolation partners older than every remaining key are no longer needed.
    if (config_.interpolate) {
        const int64_t horizon = left_.empty() ? nowNs : left_.front().frame.receivedNs;
        while (!right_.empty() && right_.front().usedAsPartner &&
               right_.front().frame.receivedNs < horizon - config_.maxTimeDifferenceNs)
            right_.pop_front();
    }
    return events;
}

// ---------------------------------------------------------------------------------------------
StereoTracker::StereoTracker(StereoCalibration stereo, portal::TrackingCalibration left, portal::TrackingCalibration right,
                             PairingConfig pairing, bool monoFallback, StereoLimits limits)
    : stereo_(std::move(stereo)), left_(std::move(left)), right_(std::move(right)),
      pairer_(pairing, stereo_.leftId, stereo_.rightId), monoFallback_(monoFallback), limits_(limits) {
    portal::validateTrackingCalibration(left_);
    portal::validateTrackingCalibration(right_);
    validateStereoCalibration(stereo_, left_, right_);
    // One world calibration: the right camera's pose follows from the left pose and the stereo pair.
    right_.worldFromCamera = worldFromRightCamera(stereo_, left_);
    right_.generation = left_.generation;
    portal::validateTrackingCalibration(right_);
}

void StereoTracker::announce(const std::string& cameraId, uint64_t epoch, uint64_t sequence, int64_t receivedNs) {
    pairer_.announce(cameraId, epoch, sequence, receivedNs);
}

void StereoTracker::push(const CameraFrame& frame) { pairer_.push(frame); }

std::optional<portal::EyeCandidate> StereoTracker::mono(const CameraFrame& frame, bool leftCamera) const {
    if (!frame.landmarks) return std::nullopt;
    const portal::PoseEstimate pose = portal::estimateFacePose(leftCamera ? left_ : right_, *frame.landmarks);
    portal::EyeCandidate c;
    c.confidence = frame.confidence;
    const portal::Mat4& m = (leftCamera ? left_ : right_).worldFromCamera;
    c.rayOriginWorldM = {m.m[12], m.m[13], m.m[14]}; // SPEC 10.6: z modes move along this camera's ray
    c.hasRayOrigin = true;
    if (!pose.valid) {
        c.rejectionReason = pose.reason;
        return c;
    }
    c.eyeWorldM = pose.eyeWorldM;
    c.reprojectionRmsPx = pose.reprojectionRmsPx;
    c.reprojectionRmsM = pose.reprojectionRmsM;
    c.cameraDepthM = pose.cameraDepthM;
    c.yawDegrees = pose.yawDegrees;
    return c;
}

std::vector<Observation> StereoTracker::poll(int64_t nowNs) {
    std::vector<Observation> out;
    for (const PairEvent& e : pairer_.poll(nowNs)) {
        Observation o;
        o.sequence = ++sequence_;
        o.observedNs = e.representativeNs;
        o.completedNs = std::max(e.left.completedNs, e.right.completedNs);
        o.calibrationGeneration = (left_.generation << 20) ^ stereo_.generation;
        const bool haveLeft = e.kind != PairEvent::Kind::rightOnly, haveRight = e.kind != PairEvent::Kind::leftOnly;
        std::optional<portal::EyeCandidate> stereoCandidate;
        if (e.kind == PairEvent::Kind::pair && e.left.landmarks && e.right.landmarks) {
            const StereoEye s = triangulateFace(stereo_, left_, right_, *e.left.landmarks, *e.right.landmarks, limits_);
            if (s.valid) {
                portal::EyeCandidate c;
                c.eyeWorldM = s.eyeWorldM;
                c.confidence = std::min(e.left.confidence, e.right.confidence);
                c.reprojectionRmsPx = s.reprojectionRmsPx;
                c.cameraDepthM = s.cameraDepthM;
                c.yawDegrees = s.yawDegrees;
                // SPEC 10.6: the ray from the reference (left) camera to the triangulated point.
                const portal::Mat4& m = left_.worldFromCamera;
                c.rayOriginWorldM = {m.m[12], m.m[13], m.m[14]};
                c.hasRayOrigin = true;
                stereoCandidate = c;
            } else status_.lastStereoReason = s.reason;
        } else {
            status_.lastStereoReason = e.kind == PairEvent::Kind::pair ? "face_missing_in_one_camera" : "unpaired_frame";
        }
        const auto monoLeft = haveLeft ? mono(e.left, true) : std::nullopt;
        const auto monoRight = haveRight ? mono(e.right, false) : std::nullopt;
        const bool leftValid = monoLeft && monoLeft->rejectionReason.empty();
        const bool rightValid = monoRight && monoRight->rejectionReason.empty();

        if (stereoCandidate) {
            if (status_.mode == EyeSource::stereo || status_.mode == EyeSource::none) {
                status_.mode = EyeSource::stereo;
                status_.recoveryCount = 0;
            } else {
                // Returning from mono needs consecutive stereo results that agree with the mono eye.
                const auto& reference = leftValid ? monoLeft : monoRight;
                const bool agrees = reference && reference->rejectionReason.empty() &&
                                    portal::length(stereoCandidate->eyeWorldM - reference->eyeWorldM) <= kStereoContinuityM;
                status_.recoveryCount = agrees ? status_.recoveryCount + 1 : 0;
                if (status_.recoveryCount >= kStereoRecoveryPairs) {
                    status_.mode = EyeSource::stereo;
                    status_.recoveryCount = 0;
                }
            }
        } else status_.recoveryCount = 0;

        if (stereoCandidate && status_.mode == EyeSource::stereo) {
            o.source = EyeSource::stereo;
            o.candidates.push_back(*stereoCandidate);
        } else if (monoFallback_ && leftValid) {
            status_.mode = EyeSource::monoPrimary;
            o.source = EyeSource::monoPrimary;
            o.candidates.push_back(*monoLeft);
        } else if (monoFallback_ && rightValid) {
            status_.mode = EyeSource::monoSecondary;
            o.source = EyeSource::monoSecondary;
            o.candidates.push_back(*monoRight);
        } else {
            // No usable source: the engine holds, then waits (SPEC 10.2).
            if (!monoFallback_ && !stereoCandidate) status_.mode = EyeSource::none;
            o.source = status_.mode == EyeSource::none ? EyeSource::stereo : status_.mode;
            portal::EyeCandidate rejected;
            rejected.rejectionReason = "no_source: " + (status_.lastStereoReason.empty() ? std::string("no_face") : status_.lastStereoReason);
            o.candidates.push_back(rejected);
        }
        out.push_back(std::move(o));
    }
    return out;
}

} // namespace madoverse
