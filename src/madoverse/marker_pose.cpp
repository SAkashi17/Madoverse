// The phone's camera pose from printed markers (stereo mode, M14): markers-stereo.json and the
// robust solvePnP over the corners the phone sends (docs/madoverse/phone-markers.md).
#include "madoverse/marker_pose.hpp"

#include "madoverse/json.hpp"

#include <opencv2/calib3d.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

constexpr double kPi = 3.14159265358979323846;

struct DictionaryInfo {
    const char* name;
    int size;
};
// The dictionaries of OpenCV's ArUco module (objdetect in 4.7+, contrib in 4.6) that suit printed
// markers around a box: few bits for small prints, more ids for many markers.
constexpr DictionaryInfo kDictionaries[] = {
    {"aruco_4x4_50", 50}, {"aruco_4x4_100", 100}, {"aruco_5x5_100", 100}, {"aruco_6x6_250", 250}, {"apriltag_36h11", 587},
};

[[noreturn]] void fail(const std::string& where, const std::string& message) {
    throw std::runtime_error("markers " + where + ": " + message);
}

void onlyKeys(const Json& object, const std::string& where, const std::set<std::string>& allowed) {
    if (!object.isObject()) fail(where, "must be an object");
    for (const auto& [key, value] : object.members())
        if (!allowed.count(key)) fail(where + "." + key, "unknown key");
}
const Json& need(const Json& object, const std::string& where, const std::string& key) {
    const Json* v = object.find(key);
    if (!v) fail(where + "." + key, "missing");
    return *v;
}
double number(const Json& v, const std::string& where, double lo, double hi) {
    if (!v.isNumber()) fail(where, "must be a number");
    const double x = v.number();
    if (x < lo || x > hi) {
        std::ostringstream o;
        o << "must be in [" << lo << ", " << hi << "]";
        fail(where, o.str());
    }
    return x;
}
int integer(const Json& v, const std::string& where, int lo, int hi) {
    const double x = number(v, where, lo, hi);
    if (std::floor(x) != x) fail(where, "must be an integer");
    return static_cast<int>(x);
}
std::string text(const Json& v, const std::string& where, size_t maxLength) {
    if (!v.isString()) fail(where, "must be a string");
    if (v.string().size() > maxLength) fail(where, "longer than " + std::to_string(maxLength));
    return v.string();
}
Vec3 vector3(const Json& v, const std::string& where) {
    if (!v.isArray() || v.items().size() != 3) fail(where, "must be three numbers");
    return {number(v.items()[0], where + "[0]", -100, 100), number(v.items()[1], where + "[1]", -100, 100),
            number(v.items()[2], where + "[2]", -100, 100)};
}
Vec3 unit(const Json& v, const std::string& where) {
    const Vec3 u = vector3(v, where);
    if (std::abs(portal::length(u) - 1) > 1e-3) fail(where, "must be a unit vector");
    return portal::normalized(u);
}

// A printed marker is a flat square: 2 % on the edges, 1 degree on the corners, 1 mm off the plane.
void checkSquare(const std::array<Vec3, 4>& c, const std::string& where) {
    double mean = 0;
    std::array<double, 4> edge{};
    for (int i = 0; i < 4; ++i) mean += edge[i] = portal::length(c[(i + 1) % 4] - c[i]);
    mean /= 4;
    if (mean < 0.005 || mean > 2.0) fail(where, "the side must be 5 mm to 2 m");
    for (int i = 0; i < 4; ++i) {
        if (std::abs(edge[i] - mean) > 0.02 * mean) fail(where, "is not a square (edges differ by more than 2 %)");
        const Vec3 a = portal::normalized(c[(i + 1) % 4] - c[i]), b = portal::normalized(c[(i + 3) % 4] - c[i]);
        if (std::abs(portal::dot(a, b)) > std::sin(kPi / 180)) fail(where, "is not a square (a corner is not 90 degrees)");
    }
    // The fourth corner's distance from the plane of the other three (the twist of the quad).
    const Vec3 n = portal::normalized(portal::cross(c[1] - c[0], c[2] - c[0]));
    if (std::abs(portal::dot(c[3] - c[0], n)) > 0.001) fail(where, "is not flat (a corner is more than 1 mm off the plane of the others)");
}

MarkerPlacement parseMarker(const Json& m, const std::string& where) {
    onlyKeys(m, where, {"id", "label", "corners_m", "center_m", "right", "up", "size_m"});
    MarkerPlacement out;
    out.id = integer(need(m, where, "id"), where + ".id", 0, 100000);
    if (const Json* label = m.find("label")) out.label = text(*label, where + ".label", 64);
    const bool corners = m.find("corners_m") != nullptr;
    const bool centred = m.find("center_m") || m.find("right") || m.find("up") || m.find("size_m");
    if (corners == centred) fail(where, "needs either corners_m or center_m, right, up and size_m");
    if (corners) {
        const Json& list = *m.find("corners_m");
        if (!list.isArray() || list.items().size() != 4) fail(where + ".corners_m", "must be four points");
        for (int i = 0; i < 4; ++i) out.corners[i] = vector3(list.items()[i], where + ".corners_m[" + std::to_string(i) + "]");
    } else {
        const Vec3 centre = vector3(need(m, where, "center_m"), where + ".center_m");
        const Vec3 right = unit(need(m, where, "right"), where + ".right");
        const Vec3 up = unit(need(m, where, "up"), where + ".up");
        if (std::abs(portal::dot(right, up)) > 1e-3) fail(where, "right and up must be orthogonal");
        const double half = number(need(m, where, "size_m"), where + ".size_m", 0.005, 2.0) / 2;
        out.corners = {centre - right * half + up * half, centre + right * half + up * half, centre + right * half - up * half,
                       centre - right * half - up * half};
    }
    checkSquare(out.corners, where);
    return out;
}

std::string quoted(const std::string& input) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : input) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c < 0x20) out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
        else out << c;
    }
    out << '"';
    return out.str();
}

// ---- Pose ----------------------------------------------------------------------------------------

struct Candidate {
    const MarkerPlacement* marker = nullptr;
    std::array<cv::Point2d, 4> pixels{};
};

struct Pose {
    cv::Vec3d rvec, tvec; // OpenCV: camera = R world + t
};

cv::Matx33d rotation(const cv::Vec3d& rvec) {
    cv::Matx33d r;
    cv::Rodrigues(rvec, r);
    return r;
}
cv::Point3d point(const Vec3& p) { return {p.x, p.y, p.z}; }
Vec3 vec(const cv::Vec3d& v) { return {v[0], v[1], v[2]}; }

Vec3 cameraCentre(const Pose& p) {
    const cv::Matx33d r = rotation(p.rvec);
    return vec(-(r.t() * p.tvec));
}

struct Fit {
    std::vector<int> inliers; // indices into the candidates
    double sse = 0;           // over the inliers' corners
};

struct MarkerError {
    double worst = std::numeric_limits<double>::infinity(); // largest corner error; infinite when unusable
    double sse = 0;
};

// Per candidate: the largest corner error, infinite unless the marker faces the camera and all its
// corners are in front.
std::vector<MarkerError> markerErrors(const Pose& pose, const std::vector<Candidate>& candidates, const cv::Matx33d& k,
                                      const cv::Mat& dist) {
    std::vector<MarkerError> out(candidates.size());
    if (!cv::checkRange(cv::Mat(pose.rvec)) || !cv::checkRange(cv::Mat(pose.tvec))) return out;
    const cv::Matx33d r = rotation(pose.rvec);
    const Vec3 eye = cameraCentre(pose);
    std::vector<cv::Point3d> object;
    for (const auto& c : candidates)
        for (const Vec3& p : c.marker->corners) object.push_back(point(p));
    std::vector<cv::Point2d> projected;
    cv::projectPoints(object, pose.rvec, pose.tvec, k, dist, projected);
    for (size_t i = 0; i < candidates.size(); ++i) {
        const MarkerPlacement& m = *candidates[i].marker;
        if (portal::dot(m.normal(), eye - m.centre()) <= 0) continue;
        bool front = true;
        MarkerError e{0, 0};
        for (int j = 0; j < 4; ++j) {
            const cv::Vec3d camera = r * cv::Vec3d(object[i * 4 + j]) + pose.tvec;
            front = front && camera[2] > 1e-6;
            const cv::Point2d d = projected[i * 4 + j] - candidates[i].pixels[j];
            e.worst = std::max(e.worst, std::sqrt(d.dot(d)));
            e.sse += d.dot(d);
        }
        if (front) out[i] = e;
    }
    return out;
}

// How well a pose explains every candidate: the markers within thresholdPx are inliers.
Fit evaluate(const Pose& pose, const std::vector<Candidate>& candidates, const cv::Matx33d& k, const cv::Mat& dist,
             double thresholdPx) {
    Fit fit;
    const std::vector<MarkerError> errors = markerErrors(pose, candidates, k, dist);
    for (size_t i = 0; i < errors.size(); ++i)
        if (errors[i].worst <= thresholdPx) {
            fit.inliers.push_back(static_cast<int>(i));
            fit.sse += errors[i].sse;
        }
    return fit;
}

bool better(const Fit& a, const Fit& b) {
    return a.inliers.size() != b.inliers.size() ? a.inliers.size() > b.inliers.size() : a.sse < b.sse;
}

void gather(const std::vector<Candidate>& candidates, const std::vector<int>& which, std::vector<cv::Point3d>& object,
            std::vector<cv::Point2d>& image) {
    object.clear();
    image.clear();
    for (int i : which)
        for (int j = 0; j < 4; ++j) {
            object.push_back(point(candidates[i].marker->corners[j]));
            image.push_back(candidates[i].pixels[j]);
        }
}

// Levenberg-Marquardt from the given pose on the chosen markers' corners.
Pose refine(Pose pose, const std::vector<Candidate>& candidates, const std::vector<int>& which, const cv::Matx33d& k,
            const cv::Mat& dist) {
    std::vector<cv::Point3d> object;
    std::vector<cv::Point2d> image;
    gather(candidates, which, object, image);
    Pose out = pose;
    try {
        if (!cv::solvePnP(object, image, k, dist, out.rvec, out.tvec, true, cv::SOLVEPNP_ITERATIVE) ||
            !cv::checkRange(cv::Mat(out.rvec)) || !cv::checkRange(cv::Mat(out.tvec)))
            return pose;
    } catch (const cv::Exception&) {
        return pose; // a degenerate frame from the phone must not stop the Window
    }
    return out;
}

// The two IPPE poses of a set of coplanar corners.
std::vector<Pose> ippe(const std::vector<cv::Point3d>& object, const std::vector<cv::Point2d>& image, const cv::Matx33d& k,
                       const cv::Mat& dist) {
    std::vector<Pose> out;
    std::vector<cv::Mat> rvecs, tvecs;
    try {
        cv::solvePnPGeneric(object, image, k, dist, rvecs, tvecs, false, cv::SOLVEPNP_IPPE);
    } catch (const cv::Exception&) {
        return out;
    }
    for (size_t i = 0; i < rvecs.size() && i < tvecs.size(); ++i) {
        cv::Mat r, t;
        rvecs[i].convertTo(r, CV_64F);
        tvecs[i].convertTo(t, CV_64F);
        if (r.total() != 3 || t.total() != 3) continue;
        Pose p;
        p.rvec = {r.at<double>(0), r.at<double>(1), r.at<double>(2)};
        p.tvec = {t.at<double>(0), t.at<double>(1), t.at<double>(2)};
        if (cv::checkRange(cv::Mat(p.rvec)) && cv::checkRange(cv::Mat(p.tvec))) out.push_back(p);
    }
    return out;
}

RigidTransform worldFromCamera(const Pose& p) {
    const cv::Matx33d r = rotation(p.rvec).t();
    RigidTransform out;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) out.r[row * 3 + col] = r(row, col);
    out.t = vec(-(r * p.tvec));
    return out;
}

Pose fromWorldFromCamera(const RigidTransform& t) {
    cv::Matx33d r; // camera from world = transpose
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) r(row, col) = t.r[col * 3 + row];
    Pose p;
    cv::Rodrigues(r, p.rvec);
    p.tvec = -(r * cv::Vec3d(t.t.x, t.t.y, t.t.z));
    return p;
}

double angleDeg(const Pose& a, const Pose& b) {
    return rotationDifferenceDeg(worldFromCamera(a), worldFromCamera(b));
}

struct Residual {
    double rms = 0, max = 0;
};
Residual residual(const Pose& pose, const std::vector<cv::Point3d>& object, const std::vector<cv::Point2d>& image,
                  const cv::Matx33d& k, const cv::Mat& dist) {
    std::vector<cv::Point2d> projected;
    cv::projectPoints(object, pose.rvec, pose.tvec, k, dist, projected);
    Residual r;
    for (size_t i = 0; i < image.size(); ++i) {
        const cv::Point2d d = projected[i] - image[i];
        r.rms += d.dot(d);
        r.max = std::max(r.max, std::sqrt(d.dot(d)));
    }
    r.rms = std::sqrt(r.rms / std::max<size_t>(1, image.size()));
    return r;
}

bool coplanar(const std::vector<cv::Point3d>& object) {
    cv::Mat points(static_cast<int>(object.size()), 3, CV_64F);
    for (size_t i = 0; i < object.size(); ++i) {
        points.at<double>(static_cast<int>(i), 0) = object[i].x;
        points.at<double>(static_cast<int>(i), 1) = object[i].y;
        points.at<double>(static_cast<int>(i), 2) = object[i].z;
    }
    cv::Mat mean;
    cv::reduce(points, mean, 0, cv::REDUCE_AVG);
    const cv::Mat centred = points - cv::repeat(mean, points.rows, 1);
    cv::Mat w, u, vt;
    cv::SVD::compute(centred, w, u, vt);
    const cv::Mat normal = vt.row(2);
    double worst = 0;
    for (int i = 0; i < centred.rows; ++i) worst = std::max(worst, std::abs(centred.row(i).dot(normal)));
    return worst <= 0.001;
}

double largestEigenSqrt(const cv::Mat& covariance) {
    cv::Mat values;
    cv::eigen(covariance, values);
    return std::sqrt(std::max(0.0, values.at<double>(0)));
}

// 1-sigma uncertainty of the optical centre and of the rotation, from the Jacobian of the corners.
void uncertainty(const Pose& pose, const std::vector<cv::Point3d>& object, const cv::Matx33d& k, const cv::Mat& dist,
                 double sigmaPx, MarkerPose& out) {
    std::vector<cv::Point2d> projected;
    cv::Mat jacobian;
    cv::projectPoints(object, pose.rvec, pose.tvec, k, dist, projected, jacobian);
    const cv::Mat j6 = jacobian.colRange(0, 6);
    cv::Mat covariance = (j6.t() * j6).inv(cv::DECOMP_SVD) * (sigmaPx * sigmaPx);
    // d centre / d (rvec, tvec), numerically.
    cv::Mat jc(3, 6, CV_64F);
    for (int i = 0; i < 6; ++i) {
        const double h = 1e-6;
        Pose plus = pose, minus = pose;
        (i < 3 ? plus.rvec[i] : plus.tvec[i - 3]) += h;
        (i < 3 ? minus.rvec[i] : minus.tvec[i - 3]) -= h;
        const Vec3 d = (cameraCentre(plus) - cameraCentre(minus)) / (2 * h);
        jc.at<double>(0, i) = d.x;
        jc.at<double>(1, i) = d.y;
        jc.at<double>(2, i) = d.z;
    }
    out.positionSigmaM = largestEigenSqrt(jc * covariance * jc.t());
    out.rotationSigmaDeg = largestEigenSqrt(covariance(cv::Rect(0, 0, 3, 3)).clone()) * 180 / kPi;
}

} // namespace

// ---- Layout ----------------------------------------------------------------------------------------

Vec3 MarkerPlacement::centre() const { return (corners[0] + corners[1] + corners[2] + corners[3]) / 4.0; }
Vec3 MarkerPlacement::normal() const {
    return portal::normalized(portal::cross(corners[1] - corners[0], corners[0] - corners[3]) +
                              portal::cross(corners[2] - corners[3], corners[1] - corners[2]));
}
double MarkerPlacement::side() const {
    double sum = 0;
    for (int i = 0; i < 4; ++i) sum += portal::length(corners[(i + 1) % 4] - corners[i]);
    return sum / 4;
}

const MarkerPlacement* MarkerLayout::find(int id) const {
    for (const auto& m : markers)
        if (m.id == id) return &m;
    return nullptr;
}

int markerDictionarySize(const std::string& dictionary) {
    for (const auto& d : kDictionaries)
        if (dictionary == d.name) return d.size;
    return 0;
}

MarkerLayout parseMarkerLayout(const std::string& source) {
    const Json root = Json::parse(source);
    onlyKeys(root, "file", {"schema_version", "world_units", "dictionary", "calibration_status", "note", "markers"});
    MarkerLayout layout;
    layout.schemaVersion = integer(need(root, "file", "schema_version"), "schema_version", 1, 1);
    if (text(need(root, "file", "world_units"), "world_units", 16) != "meters") fail("world_units", "must be \"meters\"");
    layout.dictionary = text(need(root, "file", "dictionary"), "dictionary", 32);
    const int size = markerDictionarySize(layout.dictionary);
    if (size == 0) fail("dictionary", "unknown dictionary " + layout.dictionary);
    layout.calibrationStatus = text(need(root, "file", "calibration_status"), "calibration_status", 16);
    if (layout.calibrationStatus != "sample" && layout.calibrationStatus != "measured")
        fail("calibration_status", "must be \"sample\" or \"measured\"");
    if (const Json* note = root.find("note")) text(*note, "note", 2000);
    const Json& list = need(root, "file", "markers");
    if (!list.isArray() || list.items().empty() || list.items().size() > 256) fail("markers", "must be an array of 1 to 256 markers");
    std::set<int> seen;
    for (size_t i = 0; i < list.items().size(); ++i) {
        const std::string where = "markers[" + std::to_string(i) + "]";
        MarkerPlacement m = parseMarker(list.items()[i], where);
        if (m.id >= size) fail(where + ".id", "outside " + layout.dictionary + " (0.." + std::to_string(size - 1) + ")");
        if (!seen.insert(m.id).second) fail(where + ".id", "id " + std::to_string(m.id) + " twice");
        layout.markers.push_back(std::move(m));
    }
    return layout;
}

MarkerLayout loadMarkerLayout(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read marker layout: " + path);
    std::ostringstream text;
    text << in.rdbuf();
    try {
        return parseMarkerLayout(text.str());
    } catch (const std::exception& e) {
        throw std::runtime_error(path + ": " + e.what());
    }
}

std::string markerLayoutJson(const MarkerLayout& layout) {
    std::ostringstream o;
    o << std::setprecision(10);
    o << "{\n  \"schema_version\": " << layout.schemaVersion << ",\n  \"world_units\": \"meters\",\n  \"dictionary\": "
      << quoted(layout.dictionary) << ",\n  \"calibration_status\": " << quoted(layout.calibrationStatus) << ",\n  \"markers\": [";
    for (size_t i = 0; i < layout.markers.size(); ++i) {
        const auto& m = layout.markers[i];
        o << (i ? ",\n" : "\n") << "    {\"id\": " << m.id;
        if (!m.label.empty()) o << ", \"label\": " << quoted(m.label);
        o << ", \"corners_m\": [";
        for (int j = 0; j < 4; ++j)
            o << (j ? ", " : "") << '[' << m.corners[j].x << ", " << m.corners[j].y << ", " << m.corners[j].z << ']';
        o << "]}";
    }
    o << "\n  ]\n}\n";
    return o.str();
}

// ---- Intrinsics --------------------------------------------------------------------------------------

cv::Matx33d CameraIntrinsics::matrix() const { return {fx, 0, cx, 0, fy, cy, 0, 0, 1}; }

void validateIntrinsics(const CameraIntrinsics& k) {
    if (k.width < 16 || k.height < 16 || k.width > 8192 || k.height > 8192)
        throw std::runtime_error("camera intrinsics: the image must be 16..8192 pixels each way");
    for (double v : {k.fx, k.fy, k.cx, k.cy})
        if (!std::isfinite(v)) throw std::runtime_error("camera intrinsics: nonfinite value");
    if (k.fx <= 0 || k.fy <= 0 || k.fx > 1e5 || k.fy > 1e5) throw std::runtime_error("camera intrinsics: focal length out of range");
    if (k.cx < 0 || k.cx > k.width || k.cy < 0 || k.cy > k.height)
        throw std::runtime_error("camera intrinsics: principal point outside the image");
    const size_t n = k.distortion.size();
    if (n != 0 && n != 4 && n != 5 && n != 8 && n != 12 && n != 14)
        throw std::runtime_error("camera intrinsics: distortion must have 0/4/5/8/12/14 coefficients");
    for (double v : k.distortion)
        if (!std::isfinite(v)) throw std::runtime_error("camera intrinsics: nonfinite distortion");
}

double rotationDifferenceDeg(const RigidTransform& a, const RigidTransform& b) {
    double trace = 0; // trace(Ra Rb^T)
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) trace += a.r[i * 3 + k] * b.r[i * 3 + k];
    return std::acos(std::clamp((trace - 1) / 2, -1.0, 1.0)) * 180 / kPi;
}

Vec3 MarkerPose::forward() const { return {worldFromCamera.r[2], worldFromCamera.r[5], worldFromCamera.r[8]}; }
Vec3 MarkerPose::imageUp() const { return {-worldFromCamera.r[1], -worldFromCamera.r[4], -worldFromCamera.r[7]}; }

// ---- Pose ----------------------------------------------------------------------------------------

MarkerPose estimateMarkerPose(const MarkerLayout& layout, const std::vector<MarkerDetection>& detections,
                              const CameraIntrinsics& intrinsics, const MarkerPoseOptions& options, const MarkerPose* previous) {
    validateIntrinsics(intrinsics);
    MarkerPose out;
    const cv::Matx33d k = intrinsics.matrix();
    const cv::Mat dist = intrinsics.distortion.empty() ? cv::Mat() : cv::Mat(intrinsics.distortion, true);

    // 1. The detections that can be used: known, single, finite, inside the image, a convex quad in
    //    the printed order (clockwise in the image, y down) and large enough.
    std::map<int, int> count;
    for (const auto& d : detections) ++count[d.id];
    std::vector<Candidate> candidates;
    for (const auto& d : detections) {
        auto ignore = [&](const char* why) { ++out.ignored[why]; };
        bool finite = true;
        for (const auto& p : d.corners) finite = finite && std::isfinite(p.x) && std::isfinite(p.y);
        if (!finite) { ignore("nonfinite"); continue; }
        const MarkerPlacement* marker = layout.find(d.id);
        if (!marker) { ignore("unknown_id"); continue; }
        if (count[d.id] > 1) { ignore("duplicate_id"); continue; }
        bool inside = true;
        for (const auto& p : d.corners) inside = inside && p.x >= 0 && p.y >= 0 && p.x <= intrinsics.width && p.y <= intrinsics.height;
        if (!inside) { ignore("outside_image"); continue; }
        int positive = 0, negative = 0;
        double shortest = std::numeric_limits<double>::infinity();
        for (int i = 0; i < 4; ++i) {
            const cv::Point2d a = d.corners[(i + 1) % 4] - d.corners[i], b = d.corners[(i + 2) % 4] - d.corners[(i + 1) % 4];
            const double z = a.x * b.y - a.y * b.x;
            (z > 0 ? positive : negative) += 1;
            shortest = std::min(shortest, std::sqrt(a.dot(a)));
        }
        if (negative == 4) { ignore("mirrored"); continue; }
        if (positive != 4) { ignore("not_convex"); continue; }
        if (shortest < options.minSidePx) { ignore("too_small"); continue; }
        candidates.push_back({marker, d.corners});
    }
    if (candidates.empty()) {
        out.reason = "no_markers";
        return out;
    }

    // 2. Hypotheses: the two IPPE poses of every marker's own square, and the previous pose.
    std::vector<Pose> hypotheses;
    std::vector<bool> fromPrevious;
    for (size_t i = 0; i < candidates.size(); ++i) {
        std::vector<cv::Point3d> object;
        std::vector<cv::Point2d> image;
        gather(candidates, {static_cast<int>(i)}, object, image);
        for (const Pose& p : ippe(object, image, k, dist)) {
            hypotheses.push_back(p);
            fromPrevious.push_back(false);
        }
    }
    if (previous && previous->ok) {
        hypotheses.push_back(fromWorldFromCamera(previous->worldFromCamera));
        fromPrevious.push_back(true);
    }
    const double coarse = options.inlierThresholdPx * options.coarseFactor;
    int bestIndex = -1;
    Fit bestFit;
    for (size_t i = 0; i < hypotheses.size(); ++i) {
        Fit f = evaluate(hypotheses[i], candidates, k, dist, coarse);
        if (!f.inliers.empty() && (bestIndex < 0 || better(f, bestFit))) {
            bestIndex = static_cast<int>(i);
            bestFit = std::move(f);
        }
    }
    if (bestIndex < 0) {
        out.reason = "too_few_inliers";
        return out;
    }
    out.method = fromPrevious[bestIndex] ? "previous" : "marker_hypothesis";

    // 3. Grow the inliers with the coarse threshold, then keep the markers within the strict one.
    Pose pose = hypotheses[bestIndex];
    std::vector<int> inliers = bestFit.inliers;
    for (int round = 0; round < 4; ++round) {
        pose = refine(pose, candidates, inliers, k, dist);
        const Fit f = evaluate(pose, candidates, k, dist, coarse);
        if (f.inliers == inliers || f.inliers.empty()) break;
        inliers = f.inliers;
    }
    Fit strict;
    for (int round = 0; round < 4; ++round) {
        strict = evaluate(pose, candidates, k, dist, options.inlierThresholdPx);
        if (strict.inliers.empty()) break;
        const bool same = strict.inliers == inliers;
        inliers = strict.inliers;
        pose = refine(pose, candidates, inliers, k, dist);
        if (same) break;
    }
    strict = evaluate(pose, candidates, k, dist, options.inlierThresholdPx);
    if (strict.inliers.empty()) {
        out.reason = "too_few_inliers";
        out.worldFromCamera = worldFromCamera(pose);
        return out;
    }
    inliers = strict.inliers;

    // A wrong marker can pull the pose until its own residual is small. Take out the marker that fits
    // worst, solve without it, and drop it when the others do not predict it (leave one out).
    std::vector<int> removed;
    for (int round = 0; round < 8 && static_cast<int>(inliers.size()) >= options.leaveOneOutMinMarkers; ++round) {
        const std::vector<MarkerError> errors = markerErrors(pose, candidates, k, dist);
        size_t worst = 0;
        for (size_t i = 1; i < inliers.size(); ++i)
            if (errors[inliers[i]].worst > errors[inliers[worst]].worst) worst = i;
        std::vector<int> others = inliers;
        others.erase(others.begin() + static_cast<long>(worst));
        const Pose without = refine(pose, candidates, others, k, dist);
        if (markerErrors(without, candidates, k, dist)[inliers[worst]].worst <= options.inlierThresholdPx) break;
        removed.push_back(inliers[worst]);
        inliers = std::move(others);
        pose = without;
    }
    if (!removed.empty()) {
        // Markers the wrong one had pushed out may fit again.
        std::vector<int> again;
        for (int i : evaluate(pose, candidates, k, dist, options.inlierThresholdPx).inliers)
            if (std::find(removed.begin(), removed.end(), i) == removed.end()) again.push_back(i);
        if (again != inliers && !again.empty()) {
            inliers = again;
            pose = refine(pose, candidates, inliers, k, dist);
        }
    }

    std::vector<cv::Point3d> object;
    std::vector<cv::Point2d> image;
    gather(candidates, inliers, object, image);

    // 4. Planar geometry: the mirrored pose, and whether the previous pose tells them apart.
    out.planar = coplanar(object);
    Residual fit = residual(pose, object, image, k, dist);
    if (out.planar) {
        double alternativeRms = std::numeric_limits<double>::infinity();
        Pose alternative;
        for (const Pose& p : ippe(object, image, k, dist)) {
            const Pose q = refine(p, candidates, inliers, k, dist);
            if (angleDeg(q, pose) < 1.0) continue; // the same minimum
            const Residual r = residual(q, object, image, k, dist);
            if (r.rms < alternativeRms) {
                alternativeRms = r.rms;
                alternative = q;
            }
        }
        if (std::isfinite(alternativeRms)) {
            out.alternativeRmsPx = alternativeRms;
            // The alternative may fit better than the hypothesis chosen first.
            if (alternativeRms < fit.rms) {
                std::swap(pose, alternative);
                out.alternativeRmsPx = fit.rms;
                fit = residual(pose, object, image, k, dist);
            }
            out.ambiguous = out.alternativeRmsPx < options.ambiguityRatio * fit.rms + options.ambiguityMarginPx;
            if (out.ambiguous && previous && previous->ok) {
                const double toBest = rotationDifferenceDeg(worldFromCamera(pose), previous->worldFromCamera);
                const double toOther = rotationDifferenceDeg(worldFromCamera(alternative), previous->worldFromCamera);
                const double nearer = std::min(toBest, toOther), farther = std::max(toBest, toOther);
                if (nearer <= options.previousAgreementDeg && farther >= 2 * nearer) {
                    if (toOther < toBest) {
                        std::swap(pose, alternative);
                        fit = residual(pose, object, image, k, dist);
                    }
                    out.method = "previous";
                    out.ambiguous = false; // decided
                }
            }
        }
    }

    out.worldFromCamera = worldFromCamera(pose);
    for (int i : inliers) out.usedIds.push_back(candidates[i].marker->id);
    for (size_t i = 0; i < candidates.size(); ++i)
        if (std::find(inliers.begin(), inliers.end(), static_cast<int>(i)) == inliers.end())
            out.outlierIds.push_back(candidates[i].marker->id);
    std::sort(out.usedIds.begin(), out.usedIds.end());
    std::sort(out.outlierIds.begin(), out.outlierIds.end());
    out.cornersUsed = static_cast<int>(object.size());
    out.rmsPx = fit.rms;
    out.maxPx = fit.max;
    uncertainty(pose, object, k, dist, std::max(fit.rms, options.sigmaFloorPx), out);

    double nearest = std::numeric_limits<double>::infinity();
    for (int i : inliers) nearest = std::min(nearest, portal::length(out.position() - candidates[i].marker->centre()));
    if (out.rmsPx > options.maxRmsPx) out.reason = "residual";
    else if (nearest < options.minDistanceM || nearest > options.maxDistanceM) out.reason = "distance";
    else if (out.ambiguous && options.rejectAmbiguous) out.reason = "ambiguous";
    out.ok = out.reason.empty();
    return out;
}

} // namespace madoverse
