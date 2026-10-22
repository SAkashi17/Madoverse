// madoverse-calibrate: offline calibration steps for Madoverse (SPEC 9.2). Reads image files only;
// it never opens a camera. Single-camera intrinsics/extrinsics stay in portal-calibrate.
#include "madoverse/stereo.hpp"
#include "madoverse/tracking.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include "portal/opencv_compat.hpp"

#include <cmath>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

void usage(std::ostream& out) {
    out << "madoverse-calibrate stereo --left TRACKING_CALIBRATION --right TRACKING_CALIBRATION\n"
           "    --left-id ID --right-id ID --pairs LEFT.png RIGHT.png [LEFT.png RIGHT.png ...]\n"
           "    --cols N --rows N --square-m S --output stereo.json [--max-rms-px 1.0] [--generation N]\n"
           "  Fixed intrinsics (from each camera's tracking calibration) and at least 6 pairs in which both\n"
           "  cameras see the whole static board. Writes p_Cright = R p_Cleft + t atomically.\n"
           "madoverse-calibrate viewer --output viewer.json [--eye-z-ref-m 0.8]\n"
           "  The viewer's usual viewing distance (W z of the eyes, SPEC 10.6): the depth the fixed and smoothed\n"
           "  eye modes hold. Measure it from the anchor surface to the eyes in the usual seat (default 0.8 m).\n"
           "  Tracking ranges already in the file are kept.\n"
           "madoverse-calibrate tracking-range --render-eye RENDER_EYE_CSV --cameras cameras.json --viewer viewer.json\n"
           "    [--percentile 1]\n"
           "  The tracking range of this camera configuration (SPEC 10.5) from a camera-mode recording in which\n"
           "  the viewer moved to the left, right, up, down, near and far limits: per axis the [p, 100-p] percent\n"
           "  of the measured eyes. Written into viewer.json (created with eye_z_ref_m 0.8 when absent).\n"
           "Exit codes: 0 ok, 1 usage, 2 calibration failed (previous output preserved).\n";
}

int viewer(const std::vector<std::string>& args) {
    std::string output;
    double eyeZ = 0.8;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i + 1 >= args.size()) {
            usage(std::cerr);
            return 1;
        }
        if (args[i] == "--output") output = args[++i];
        else if (args[i] == "--eye-z-ref-m") eyeZ = std::stod(args[++i]);
        else {
            usage(std::cerr);
            return 1;
        }
    }
    if (output.empty()) {
        usage(std::cerr);
        return 1;
    }
    if (!(eyeZ >= 0.2 && eyeZ <= 5)) {
        std::cerr << "eye_z_ref_m must be 0.2..5 m\n";
        return 1;
    }
    madoverse::ViewerConfig config;
    if (std::filesystem::exists(output)) config = madoverse::loadViewerConfig(output);
    config.eyeZRefM = eyeZ;
    madoverse::saveViewerConfig(config, output);
    madoverse::loadViewerConfig(output); // read back with the Window's reader
    std::cout << "wrote " << output << " (eye_z_ref_m " << eyeZ << ")\n";
    return 0;
}

int trackingRange(const std::vector<std::string>& args) {
    std::map<std::string, std::string> o;
    for (size_t i = 0; i + 1 < args.size(); i += 2) o[args[i]] = args[i + 1];
    if (args.size() % 2 || !o.count("--render-eye") || !o.count("--cameras") || !o.count("--viewer") || o.size() > 4 ||
        (o.size() == 4 && !o.count("--percentile"))) {
        usage(std::cerr);
        return 1;
    }
    const double percentile = o.count("--percentile") ? std::stod(o["--percentile"]) : 1.0;
    const auto cameras = madoverse::loadCamerasConfig(o["--cameras"]);
    const std::string key = madoverse::cameraConfigurationKey(cameras);
    madoverse::TrackingRange range =
        madoverse::measureTrackingRange(madoverse::readRenderEyeLog(o["--render-eye"]), key, percentile);
    range.source = std::filesystem::path(o["--render-eye"]).filename().string();
    madoverse::ViewerConfig config;
    if (std::filesystem::exists(o["--viewer"])) config = madoverse::loadViewerConfig(o["--viewer"]);
    bool replaced = false;
    for (auto& r : config.trackingRanges)
        if (r.cameras == key) {
            r = range;
            replaced = true;
        }
    if (!replaced) config.trackingRanges.push_back(range);
    madoverse::saveViewerConfig(config, o["--viewer"]);
    madoverse::loadViewerConfig(o["--viewer"]);
    const auto& b = range.box;
    std::cout << std::setprecision(4) << "tracking range of " << key << " from " << range.observations << " observations: x " << b.min.x << ".."
              << b.max.x << ", y " << b.min.y << ".." << b.max.y << ", z " << b.min.z << ".." << b.max.z << " m; wrote " << o["--viewer"] << "\n";
    return 0;
}

std::vector<cv::Point2f> corners(const std::string& path, const portal::ChessboardSpec& board) {
    const cv::Mat gray = cv::imread(path, cv::IMREAD_GRAYSCALE);
    if (gray.empty()) throw std::runtime_error("cannot read image " + path);
    std::vector<cv::Point2f> found;
    if (!cv::findChessboardCorners(gray, {board.cols, board.rows}, found,
                                   cv::CALIB_CB_ADAPTIVE_THRESH | cv::CALIB_CB_NORMALIZE_IMAGE))
        return {};
    cv::cornerSubPix(gray, found, {11, 11}, {-1, -1}, {cv::TermCriteria::EPS | cv::TermCriteria::MAX_ITER, 40, 0.001});
    return found;
}

int stereo(const std::vector<std::string>& args) {
    std::map<std::string, std::string> options;
    std::vector<std::string> pairs;
    const std::set<std::string> known{"--left", "--right", "--left-id", "--right-id", "--cols", "--rows", "--square-m",
                                      "--output", "--max-rms-px", "--generation"};
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--pairs") {
            while (i + 1 < args.size() && args[i + 1].rfind("--", 0) != 0) pairs.push_back(args[++i]);
            continue;
        }
        if (!known.count(args[i]) || i + 1 >= args.size() || options.count(args[i])) {
            usage(std::cerr);
            return 1;
        }
        options[args[i]] = args[i + 1];
        ++i;
    }
    for (const char* required : {"--left", "--right", "--left-id", "--right-id", "--cols", "--rows", "--square-m", "--output"})
        if (!options.count(required)) {
            usage(std::cerr);
            return 1;
        }
    if (pairs.empty() || pairs.size() % 2 != 0) {
        std::cerr << "--pairs needs LEFT RIGHT image paths in pairs\n";
        return 1;
    }
    try {
        const portal::ChessboardSpec board{std::stoi(options["--cols"]), std::stoi(options["--rows"]),
                                           std::stod(options["--square-m"])};
        const double maxRms = options.count("--max-rms-px") ? std::stod(options["--max-rms-px"]) : 1.0;
        const auto left = portal::loadTrackingCalibration(options["--left"]);
        const auto right = portal::loadTrackingCalibration(options["--right"]);
        std::vector<std::vector<cv::Point2f>> leftCorners, rightCorners;
        for (size_t i = 0; i < pairs.size(); i += 2) {
            auto l = corners(pairs[i], board), r = corners(pairs[i + 1], board);
            if (l.empty() || r.empty()) {
                std::cerr << "skipped pair " << pairs[i] << " " << pairs[i + 1] << ": board not found in "
                          << (l.empty() ? (r.empty() ? "both" : "left") : "right") << "\n";
                continue;
            }
            leftCorners.push_back(std::move(l));
            rightCorners.push_back(std::move(r));
        }
        if (leftCorners.size() < 6) throw std::runtime_error("need at least 6 usable pairs, found " + std::to_string(leftCorners.size()));
        auto result = madoverse::calibrateStereo(board, left, right, options["--left-id"], options["--right-id"], leftCorners, rightCorners);
        if (options.count("--generation")) result.generation = std::stoull(options["--generation"]);
        if (!(result.rmsPx <= maxRms))
            throw std::runtime_error("stereo RMS " + std::to_string(result.rmsPx) + " px exceeds --max-rms-px " +
                                     std::to_string(maxRms) + " (corner order flipped between cameras, or moving board?)");
        madoverse::saveStereoCalibration(result, options["--output"]);
        std::cout << "Stereo: " << leftCorners.size() << " pairs, RMS " << result.rmsPx << " px, baseline "
                  << result.baselineM() << " m" << (result.approximate ? " (approximate intrinsics)" : "") << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Stereo calibration failed: " << e.what() << "\n";
        return 2;
    }
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() == 1 && (args[0] == "--help" || args[0] == "help")) {
        usage(std::cout);
        return 0;
    }
    if (!args.empty() && args[0] == "stereo") return stereo({args.begin() + 1, args.end()});
    try {
        if (!args.empty() && args[0] == "viewer") return viewer({args.begin() + 1, args.end()});
        if (!args.empty() && args[0] == "tracking-range") return trackingRange({args.begin() + 1, args.end()});
    } catch (const std::exception& e) {
        std::cerr << "madoverse-calibrate " << args[0] << ": " << e.what() << "\n";
        return 2;
    }
    usage(std::cerr);
    return 1;
}
