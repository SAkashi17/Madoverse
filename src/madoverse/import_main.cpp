// madoverse-import: the import path's media steps for Studio (SPEC 5.0). Every command prints one
// JSON object on stdout; failures print {"error": ...} and exit 1 (usage errors exit 2).
//   probe PATH                                   I1 survey
//   motion PATH [--start-ns N] [--end-ns N] [--rms-limit PX] [--drift-limit PX]
//               [--min-segment-ns N] [--loop-min-ns N] [--loop-max-ns N]      I2
//   normalize --input P --output O.mp4 [--audio-output O.wav] [--start-ns N] [--end-ns N]
//             [--crossfade-ns N] [--long-edge PX] [--equirect] [--stabilize] [--crf N] [--preset P]  I3
//   coverage --screens P --hfov DEG [--width PX --height PX] [--yaw DEG]
//            [--eye-volume x0,y0,z0,x1,y1,z1] [--depths a,b,...]                 F39
//   reconstruct (--clip P | --image P) --output DIR --id ID --screens P --hfov DEG
//               [--hfov-source S] [--title T] [--version N] [--yaw DEG] [--eye-volume ...]
//               [--near M] [--far M] [--layers N] [--sample-fps F] [--work-width PX]
//               [--model P] [--depth-input P] [--audio P] [--equirect] [--front-azimuth DEG]
//               [--provenance FILE] [--duration-ns N] [--class-map PNG] [--debug-dir DIR]  I4-I7
//               photos: [--segmentation-model P | --element-map PNG [--element-confidence PNG]] [--no-motion]
//                       [--sound-library DIR]   procedural motion (M9), scene elements and sound (M10)
//               [--cylindrical --vfov DEG [--view-hfov DEG]]  a cylindrical panorama (hfov x vfov)
//               [--roll-deg D]  level a photo whose horizon rises D degrees to the right
//   planar --clip P [--audio A] --output DIR --id ID --screens S --hfov DEG [--title T] [--version N]
//   flat-photo --image P --output DIR --id ID --screens S --hfov DEG [--hfov-source metadata|user|estimated]
//              [--roll-deg D] [--distance M (1500)] [--title T] [--version N] [--provenance FILE]
//                                       a photo as it is, no depth: the window mode's far plate (planar_image, D0)
//          [--distance M] [--provenance FILE]                           a flat video pack (D0, SPEC 14.5)
//   inspect PATH --projection perspective|cylindrical|equirectangular --hfov DEG
//           [--segmentation-model P] [--roll-deg D]                      SPEC 5.4 image checks (after levelling by D)
// The depth model is local/models/midas_v21_small.onnx (scripts/fetch-depth-model.sh), checked
// against its pinned SHA-256 before use; nothing is downloaded here.
#include "madoverse/import.hpp"
#include "madoverse/image_file.hpp"

#include "madoverse/http.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/segmentation.hpp"

extern "C" {
#include <libavutil/log.h>
}

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef PORTAL_RESOURCE_ROOT
#define PORTAL_RESOURCE_ROOT "."
#endif

namespace fs = std::filesystem;
using namespace madoverse;

namespace {

constexpr const char* kModelSha256 = "2d8c6cb8f415229daf1eb041024208e2608c9f98e17c81cc7c6ecb449c56fd58";

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Args {
    std::map<std::string, std::string> values;
    std::vector<std::string> positional;
    Args(int argc, char** argv, int from, const std::vector<std::string>& flags) {
        for (int i = from; i < argc; ++i) {
            const std::string a = argv[i];
            if (a.rfind("--", 0) == 0) {
                if (std::find(flags.begin(), flags.end(), a) != flags.end()) values[a] = "1";
                else if (i + 1 < argc) values[a] = argv[++i];
                else throw UsageError("missing value for " + a);
            } else positional.push_back(a);
        }
    }
    bool has(const std::string& k) const { return values.count(k) > 0; }
    std::string text(const std::string& k, const std::string& fallback = "") const { return has(k) ? values.at(k) : fallback; }
    std::string required(const std::string& k) const {
        if (!has(k)) throw UsageError("missing " + k);
        return values.at(k);
    }
    double number(const std::string& k, double fallback) const { return has(k) ? std::stod(values.at(k)) : fallback; }
    int64_t integer(const std::string& k, int64_t fallback) const { return has(k) ? std::stoll(values.at(k)) : fallback; }
    void only(const std::vector<std::string>& allowed) const {
        for (const auto& [k, v] : values)
            if (std::find(allowed.begin(), allowed.end(), k) == allowed.end()) throw UsageError("unknown option " + k);
    }
};

std::vector<double> numbers(const std::string& text) {
    std::vector<double> out;
    std::stringstream s(text);
    std::string item;
    while (std::getline(s, item, ',')) out.push_back(std::stod(item));
    return out;
}

std::optional<EyeBox> eyeVolume(const Args& a) {
    if (!a.has("--eye-volume")) return std::nullopt; // the screens' observation range
    const auto v = numbers(a.values.at("--eye-volume"));
    if (v.size() != 6) throw UsageError("--eye-volume needs x0,y0,z0,x1,y1,z1");
    return EyeBox{{v[0], v[1], v[2]}, {v[3], v[4], v[5]}};
}

std::string modelPath(const Args& a) {
    const std::string path = a.text("--model", std::string(PORTAL_RESOURCE_ROOT) + "/local/models/midas_v21_small.onnx");
    if (!fs::is_regular_file(path)) throw std::runtime_error("depth model missing: " + path + " (run scripts/fetch-depth-model.sh)");
    if (sha256File(path) != kModelSha256) throw std::runtime_error("depth model hash mismatch: " + path);
    return path;
}

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

int run(int argc, char** argv) {
    if (argc < 2) throw UsageError("command missing");
    const std::string command = argv[1];
    if (command == "probe") {
        const Args a(argc, argv, 2, {});
        a.only({});
        if (a.positional.size() != 1) throw UsageError("probe PATH");
        std::cout << surveyJson(surveySource(a.positional[0])) << '\n';
    } else if (command == "motion") {
        const Args a(argc, argv, 2, {});
        a.only({"--start-ns", "--end-ns", "--rms-limit", "--drift-limit", "--min-segment-ns", "--loop-min-ns", "--loop-max-ns", "--analysis-width"});
        if (a.positional.size() != 1) throw UsageError("motion PATH");
        MotionOptions o;
        o.startNs = a.integer("--start-ns", 0);
        o.endNs = a.integer("--end-ns", 0);
        o.rmsLimit1080 = a.number("--rms-limit", o.rmsLimit1080);
        o.driftLimit1080 = a.number("--drift-limit", o.driftLimit1080);
        o.minSegmentNs = a.integer("--min-segment-ns", o.minSegmentNs);
        o.loopMinNs = a.integer("--loop-min-ns", o.loopMinNs);
        o.loopMaxNs = a.integer("--loop-max-ns", o.loopMaxNs);
        o.analysisWidth = int(a.integer("--analysis-width", o.analysisWidth));
        std::cout << motionJson(analyzeMotion(a.positional[0], o)) << '\n';
    } else if (command == "normalize") {
        const Args a(argc, argv, 2, {"--equirect", "--stabilize"});
        a.only({"--input", "--output", "--audio-output", "--start-ns", "--end-ns", "--crossfade-ns", "--long-edge", "--equirect", "--stabilize", "--crf", "--preset"});
        NormalizeOptions o;
        o.inputPath = a.required("--input");
        o.outputPath = a.required("--output");
        o.audioOutputPath = a.text("--audio-output");
        o.startNs = a.integer("--start-ns", 0);
        o.endNs = a.integer("--end-ns", 0);
        o.crossfadeNs = a.integer("--crossfade-ns", 0);
        o.equirectangular = a.has("--equirect");
        o.longEdge = int(a.integer("--long-edge", o.equirectangular ? 3840 : 1920));
        o.stabilize = a.has("--stabilize");
        o.crf = int(a.integer("--crf", o.crf));
        o.preset = a.text("--preset", o.preset);
        std::cout << normalizeJson(normalizeClip(o)) << '\n';
    } else if (command == "coverage") {
        const Args a(argc, argv, 2, {});
        a.only({"--screens", "--hfov", "--width", "--height", "--yaw", "--eye-volume", "--depths"});
        const Screens screens = loadScreens(a.required("--screens"));
        const std::optional<EyeBox> given = eyeVolume(a);
        if (!given && !screens.hasObservationVolume) throw UsageError("the screens have no observation volume: give --eye-volume");
        const EyeBox volume = given ? *given : screens.observationVolume;
        const SourceCamera camera{int(a.integer("--width", 1920)), int(a.integer("--height", 1080)), a.number("--hfov", 65)};
        const auto plan = planCoverage(screens, volume, cameraAtReferenceEye(screens, a.number("--yaw", 0)), camera,
                                       a.has("--depths") ? numbers(a.values.at("--depths")) : std::vector<double>{});
        ReconstructReport r;
        r.coverage = plan;
        std::cout << reconstructJson(r) << '\n';
    } else if (command == "reconstruct") {
        const Args a(argc, argv, 2, {"--equirect", "--no-motion", "--cylindrical"});
        a.only({"--clip", "--image", "--output", "--id", "--title", "--version", "--screens", "--eye-volume", "--hfov", "--hfov-source", "--yaw", "--near", "--far",
                "--layers", "--sample-fps", "--work-width", "--model", "--depth-input", "--audio", "--equirect", "--front-azimuth", "--provenance", "--duration-ns",
                "--class-map", "--debug-dir", "--segmentation-model", "--element-map", "--no-motion", "--cylindrical", "--vfov", "--view-hfov", "--roll-deg",
                "--element-confidence", "--sound-library"});
        ReconstructOptions o;
        o.clipPath = a.text("--clip");
        o.imagePath = a.text("--image");
        o.outputDir = a.required("--output");
        o.packId = a.required("--id");
        o.title = a.text("--title");
        o.version = uint64_t(a.integer("--version", 1));
        o.screensPath = a.required("--screens");
        o.eyeVolume = eyeVolume(a);
        o.hfovDeg = std::stod(a.required("--hfov"));
        o.hfovSource = a.text("--hfov-source", "user");
        o.yawDeg = a.number("--yaw", 0);
        o.nearM = a.number("--near", o.nearM);
        o.farM = a.number("--far", o.farM);
        o.layers = int(a.integer("--layers", o.layers));
        o.sampleFps = a.number("--sample-fps", o.sampleFps);
        o.workWidth = int(a.integer("--work-width", o.workWidth));
        o.depthInputPath = a.text("--depth-input");
        if (o.depthInputPath.empty()) o.modelPath = modelPath(a);
        o.audioPath = a.text("--audio");
        o.equirectangular = a.has("--equirect");
        o.frontAzimuthDeg = a.number("--front-azimuth", 0);
        if (a.has("--provenance")) o.provenanceJson = readFile(a.values.at("--provenance"));
        o.durationNs = a.integer("--duration-ns", 0);
        o.classMapPath = a.text("--class-map");
        o.debugDir = a.text("--debug-dir");
        o.segmentationModelPath = a.text("--segmentation-model");
        o.elementMapPath = a.text("--element-map");
        o.motion = !a.has("--no-motion");
        o.cylindrical = a.has("--cylindrical");
        o.vfovDeg = a.number("--vfov", 0);
        o.viewHfovDeg = a.number("--view-hfov", o.viewHfovDeg);
        o.rollDeg = a.number("--roll-deg", 0);
        o.elementConfidencePath = a.text("--element-confidence");
        o.soundLibraryPath = a.text("--sound-library");
        if (!o.elementConfidencePath.empty() && o.elementMapPath.empty()) throw UsageError("--element-confidence goes with --element-map");
        if (!o.segmentationModelPath.empty() && !o.elementMapPath.empty()) throw UsageError("give --segmentation-model or --element-map, not both");
        std::cout << reconstructJson(reconstructPack(o)) << '\n';
    } else if (command == "planar") {
        const Args a(argc, argv, 2, {});
        a.only({"--clip", "--audio", "--output", "--id", "--screens", "--hfov", "--title", "--version", "--distance", "--provenance"});
        PlanarOptions o;
        o.clipPath = a.required("--clip");
        o.audioPath = a.text("--audio");
        o.outputDir = a.required("--output");
        o.packId = a.required("--id");
        o.screensPath = a.required("--screens");
        o.hfovDeg = std::stod(a.required("--hfov"));
        o.title = a.text("--title");
        o.version = uint64_t(a.integer("--version", 1));
        o.distanceM = a.number("--distance", o.distanceM);
        if (a.has("--provenance")) o.provenanceJson = readFile(a.values.at("--provenance"));
        std::cout << writePlanarPack(o) << '\n';
    } else if (command == "flat-photo") {
        const Args a(argc, argv, 2, {});
        a.only({"--image", "--output", "--id", "--screens", "--hfov", "--hfov-source", "--title", "--version", "--distance", "--roll-deg", "--provenance"});
        FlatPhotoOptions o;
        o.imagePath = a.required("--image");
        o.outputDir = a.required("--output");
        o.packId = a.required("--id");
        o.screensPath = a.required("--screens");
        o.hfovDeg = std::stod(a.required("--hfov"));
        o.hfovSource = a.text("--hfov-source").empty() ? o.hfovSource : a.text("--hfov-source");
        o.title = a.text("--title");
        o.version = uint64_t(a.integer("--version", 1));
        o.distanceM = a.number("--distance", o.distanceM);
        o.rollDeg = a.number("--roll-deg", 0);
        if (a.has("--provenance")) o.provenanceJson = readFile(a.values.at("--provenance"));
        std::cout << writeFlatPhotoPack(o) << '\n';
    } else if (command == "inspect") {
        const Args a(argc, argv, 2, {});
        a.only({"--projection", "--hfov", "--segmentation-model", "--roll-deg"});
        if (a.positional.size() != 1) throw UsageError("inspect PATH");
        cv::Mat image = readImageFile(a.positional[0], cv::IMREAD_COLOR);
        if (image.empty()) throw std::runtime_error("cannot read " + a.positional[0]);
        const std::string projection = a.required("--projection");
        double hfov = projection == "equirectangular" ? 360 : std::stod(a.required("--hfov"));
        if (a.has("--roll-deg")) { // the check again after levelling (SPEC 5.4), at the narrower view
            if (projection != "perspective") throw UsageError("--roll-deg is for perspective photos");
            double k = 1;
            image = levelPhoto(image, a.number("--roll-deg", 0), cv::INTER_LINEAR, k);
            hfov = 2 * std::atan(k * std::tan(hfov * 3.14159265358979323846 / 360)) * 180 / 3.14159265358979323846;
        }
        std::optional<SegmentationModel> model;
        if (a.has("--segmentation-model")) model.emplace(a.values.at("--segmentation-model"));
        std::cout << inspectionJson(inspectImage(image, projection, hfov, model ? &*model : nullptr)) << '\n';
    } else throw UsageError("unknown command " + command);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    av_log_set_level(AV_LOG_ERROR); // encoder chatter would mix with the JSON consumers read
    try {
        return run(argc, argv);
    } catch (const UsageError& e) {
        std::cerr << "madoverse-import: " << e.what() << "\nusage: madoverse-import probe|motion|normalize|coverage|reconstruct|planar|flat-photo|inspect ... (see the source header)\n";
        return 2;
    } catch (const std::exception& e) {
        std::cout << "{\"error\":" << jsonQuote(e.what()) << "}\n";
        return 1;
    }
}
