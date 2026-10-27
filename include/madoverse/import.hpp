#pragma once

// The import path's media steps (SPEC 5.0, 5.4-5.6, F37-F39, F41), used by Studio through the
// madoverse-import command: survey a source (I1), find camera motion, scene cuts, static
// segments and loop seams (I2), and turn a normalised clip or a photo into a D2 pack (I4-I7:
// depth with MiDaS small through OpenCV DNN, layers, disocclusion fill, extrapolation, meshes,
// coverage, manifest). Video conversion itself (I3) is the ffmpeg command, run by Studio.
#include "madoverse/coverage.hpp"
#include "madoverse/geometry.hpp"
#include "madoverse/scene_elements.hpp"
#include "madoverse/sound_library.hpp"

#include <opencv2/core.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

// Sequential decoding to BGR (full range, the stream's matrix and range honoured) at a chosen
// width (0: native) and height (0: from the displayed aspect, even), display rotation applied.
class FrameReader {
public:
    explicit FrameReader(const std::string& path, int width = 0, int height = 0);
    ~FrameReader();
    FrameReader(const FrameReader&) = delete;
    FrameReader& operator=(const FrameReader&) = delete;
    bool next(cv::Mat& bgr, int64_t& timeNs); // presentation order; time from the first frame
    double nominalFps() const;
    std::array<int, 2> nominalRate() const;  // num, den (common rates exact); 0/1 when unknown
    int width() const;
    int height() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct SourceSurvey {
    std::string path, kind;                  // video | image
    std::string container, sha256;
    uint64_t sizeBytes = 0;
    int64_t durationNs = 0;
    int width = 0, height = 0;               // displayed (rotation applied)
    double fps = 0;
    bool variableFrameRate = false;
    int rotationDegrees = 0;
    std::string videoCodec, matrix, range, primaries, transfer, timestampRule;
    bool hasAudio = false;
    std::string audioCodec;
    int audioRate = 0, audioChannels = 0;
    bool equirectangular = false;            // 2:1 and (if present) spherical metadata says equirectangular
    std::string sphericalMetadata;           // none | equirectangular | other:<name>
    std::optional<double> focal35mm;         // from container or EXIF metadata
    std::optional<double> hfovFromMetadata;  // horizontal field of view from focal35mm (36 mm long side; a portrait picture across its short side)
    std::vector<std::string> warnings, problems; // problems: the source cannot be imported
};
SourceSurvey surveySource(const std::string& path);

// Image checks (SPEC 5.4, phase 1 for imported photos and panoramas; T40 image part). A failed
// check is reported with its measurement: the user's own material cannot be made again, so
// Studio asks whether to go on (needs_decision) and the quality keeps the result.
struct ImageCheck {
    std::string name, state;         // state: pass | fail | not_run
    double value = 0, threshold = 0;
    std::string detail;
};
struct ImageInspection {
    std::vector<ImageCheck> checks;
    bool pass() const;               // no check failed
};
class SegmentationModel;
// projection: perspective | cylindrical | equirectangular; hfovDeg: the image's horizontal field
// of view (360 for equirectangular). segmentation: for people near the camera (optional).
ImageInspection inspectImage(const cv::Mat& bgr, const std::string& projection, double hfovDeg, SegmentationModel* segmentation = nullptr);
std::string inspectionJson(const ImageInspection&);

// Image-based depth for a wide view (SPEC 5.5 step 1): overlapping square tiles, each estimated on
// its own by `estimate` (relative inverse depth; the model sees an undistorted aspect), brought to
// one scale and shift by least squares over each overlap and blended across it. disagreement: the
// largest, over the overlaps, of the median |difference| relative to the median inverse depth
// there, after the fit (T41, image-based). Views up to 1.4:1 are one tile.
// A perspective photo whose horizon rises rollDeg to the right, turned level about its optical
// axis and enlarged by 1/k so no corner is empty (k returned: the field of view narrows to
// 2 atan(k tan(hfov/2))). interpolation: cv::INTER_LINEAR for pictures, INTER_NEAREST for labels.
cv::Mat levelPhoto(const cv::Mat& src, double rollDeg, int interpolation, double& k);
cv::Mat tiledInverseDepth(const std::function<cv::Mat(const cv::Mat&)>& estimate, const cv::Mat& bgr, double& disagreement, int& tiles);
std::string surveyJson(const SourceSurvey&);

struct MotionOptions {
    int analysisWidth = 480;
    double rmsLimit1080 = 0.3;               // px per frame, 1080p equivalent (SPEC 5.4)
    double driftLimit1080 = 2.0;             // px accumulated from the segment start
    double cutCorrelation = 0.6;             // HSV histogram correlation below this is a scene cut
    int64_t minSegmentNs = 10'000'000'000;   // shortest usable static segment (SPEC 5.0)
    int64_t loopMinNs = 10'000'000'000, loopMaxNs = 30'000'000'000;
    int64_t startNs = 0, endNs = 0;          // 0, 0: the whole source
};

struct MotionSample {
    int64_t timeNs = 0;
    double rmsPx = 0;                        // global motion to the previous frame, 1080p equivalent
    bool cut = false;
    double sharpness = 0;
};

struct StaticSegment {
    int64_t startNs = 0, endNs = 0;
    double maxRmsPx = 0, driftPx = 0;
};

struct LoopCandidate {
    int64_t startNs = 0, lengthNs = 0;
    double similarity = 0;                   // SSIM of the first and the would-be next frame (grey, analysis size)
};

struct MotionReport {
    double fps = 0;
    std::vector<MotionSample> samples;
    std::vector<StaticSegment> segments;     // longest first
    std::vector<LoopCandidate> loops;        // best first, inside the longest segment
    int cuts = 0;
    bool lastFrameRepeatsFirst = false;      // the tail frame equals the head (loop_trim_last_frame)
};
MotionReport analyzeMotion(const std::string& path, const MotionOptions& options = {});
std::string motionJson(const MotionReport&);
double frameSsim(const cv::Mat& greyA, const cv::Mat& greyB); // mean SSIM (11x11 Gaussian windows)

// I3: the selected segment as the Window's clip (SPEC 5.0): H.264 High yuv420p BT.709 limited,
// constant frame rate at the source's nominal rate, a key frame every second, the long edge at
// most longEdge (360x180: exactly 2:1), and the loop seam made by a crossfade of the segment's
// tail into its head (the clip is then crossfadeNs shorter). The audio becomes a 48 kHz stereo
// WAV of exactly the clip's length with an equal-power crossfade at the seam (10 ms without a
// video crossfade). The source is never changed.
struct NormalizeOptions {
    std::string inputPath, outputPath;       // output: .mp4
    std::string audioOutputPath;             // .wav; empty or a source without audio: none
    int64_t startNs = 0, endNs = 0;          // segment on the source timeline (endNs 0: the end)
    int64_t crossfadeNs = 0;                 // 0 or 0.5..2 s
    int longEdge = 1920;                     // 3840 for 360x180
    bool equirectangular = false;
    bool stabilize = false;                  // small shake: each frame warped onto the first, 2 % cropped
    int crf = 18;
    std::string preset = "medium";
};

struct NormalizeReport {
    int width = 0, height = 0, fpsNum = 0, fpsDen = 1;
    int64_t frames = 0, durationNs = 0, audioSamples = 0; // audio: 48 kHz frames (0: none)
    int crossfadeFrames = 0;
    double seamSsim = 0;                     // last frame against the first (what the loop shows)
    double stabilizeMaxShiftPx = 0;          // largest correction, output pixels
    double fovScale = 1;                     // tan(hfov/2) of the output over the source's (stabilising crop)
    std::map<std::string, double> timingsMs;
    std::vector<std::string> warnings;
};
NormalizeReport normalizeClip(const NormalizeOptions& options);
std::string normalizeJson(const NormalizeReport&);

struct ReconstructOptions {
    std::string clipPath;                    // normalised video (H.264, BT.709, CFR); or
    std::string imagePath;                   // a photo (static D2)
    std::string audioPath;                   // optional 48 kHz WAV
    std::string outputDir;                   // pack version directory to write (must not exist)
    std::string packId, title;
    uint64_t version = 1;
    std::string screensPath;
    std::optional<EyeBox> eyeVolume;         // W; none: the screens' observation range
    double hfovDeg = 65;
    std::string hfovSource = "user";         // metadata | user | estimated
    double yawDeg = 0;                       // facing: turned right of the anchor normal
    double nearM = 3, farM = 60;             // assumed depth range of the content (scale_source estimated)
    int layers = 3;                          // 2..5 depth layers besides the sky
    double sampleFps = 2;                    // frames for the static depth and plate
    int workWidth = 960;                     // processing width (plates are written at this width)
    std::string modelPath;                   // MiDaS small ONNX
    std::string depthInputPath;              // known depth (32F TIFF, metres along the axis): skips the model (tests, RGB-D)
    std::string classMapPath;                // corrected layers (8-bit PNG: 0..layers-1, 255 sky) instead of the automatic ones
    std::string debugDir;                    // where to write the intermediate maps (classes.png can be edited and given back)
    bool equirectangular = false;            // 360x180 clip: the clip is the direction background (D1) and
                                             // the D2 layers come from a perspective view of it at frontAzimuthDeg
    double frontAzimuthDeg = 0;              // 360x180: azimuth of the front in the clip (0 = centre column, + right)
    std::string provenanceJson;              // provenance.json content from Studio
    int64_t durationNs = 0;                  // timeline length (the clip's loop length when 0)
    // Photos (SPEC 5.5, 5.6, M9): image-based D2 (manifest v3, GLB layers) with procedural motion
    // from the scene elements: the ADE20K segmentation model, or a given element map (tests and
    // manual correction: 8-bit, source image size, 0 none, 1 sky, 2 water, 3 foliage, 4 waterfall).
    std::string segmentationModelPath, elementMapPath;
    // With --element-map: a grey image (0..255) of how sure each labelled pixel is (tests, tools).
    std::string elementConfidencePath;
    // The ambient sound library (DIR with library.json, SPEC 5.9): photos get sound.json from it.
    std::string soundLibraryPath;
    bool motion = true;
    // A cylindrical panorama photo (SPEC 5.0 I4, 5.7): hfovDeg x vfovDeg around the horizon. It is
    // turned into a 360x180 panorama (the rest continued from its edges) and imported like one:
    // the direction background, with D2 layers from a perspective view of viewHfovDeg in front.
    bool cylindrical = false;
    double vfovDeg = 0, viewHfovDeg = 100;
    // A perspective photo whose horizon rises rollDeg to the right is levelled first (SPEC 5.4:
    // inspectImage's horizon_tilt), losing the corners: the field of view narrows accordingly.
    double rollDeg = 0;
};

struct ReconstructReport {
    std::map<std::string, double> quality;   // coverage_ratio, inpainted_ratio, outpainted_ratio
    std::vector<double> layerDepthsM;
    CoveragePlan coverage;
    std::map<std::string, double> timingsMs;
    int discontinuityTrianglesDropped = 0;   // triangles not built across depth steps (SPEC 5.5)
    std::string discontinuityRule;           // what counted as a step
    std::vector<std::string> approximations;
    std::map<std::string, double> elements;  // per element: area_ratio (probability > 0.5) and confidence (mean probability there)
    std::vector<std::string> motionEffects;  // ids written to motion.json
    std::vector<ListedItem> sceneItems;      // the confirmation list (SPEC 5.9 step 6)
    std::vector<std::string> soundSources;   // ids written to sound.json
    std::vector<SoundLibraryEntry> sounds;   // library sounds copied into the pack (licences for the provenance)
};
ReconstructReport reconstructPack(const ReconstructOptions& options);

// A flat video pack (D0, manifest v2 planar_video, SPEC 14.5): what an import can still keep when
// the clip has no still segment for depth. The plane stands distanceM behind the anchor surface
// and covers the camera's field of view as seen from the reference eye. Not a depth window (F14).
struct PlanarOptions {
    std::string clipPath, audioPath, outputDir, packId, title, screensPath, provenanceJson;
    uint64_t version = 1;
    double hfovDeg = 65, distanceM = 30;
};
std::string writePlanarPack(const PlanarOptions& options); // returns the report JSON
// A photo as it is (the user, 2026-10-26: "画像を入れた時に推定を挟まずにそのまま表示"): no depth, the
// window mode's far plate (manifest v4 planar_image, D0). The photo, levelled by rollDeg (as the image
// checks found it), on one plane distanceM behind the anchor surface covering its field of view from
// the reference eye, and around it a direction background carried out from its edges.
struct FlatPhotoOptions {
    std::string imagePath, outputDir, packId, title, screensPath, provenanceJson, hfovSource = "estimated";
    uint64_t version = 1;
    double hfovDeg = 65, distanceM = 1500, rollDeg = 0;
    int maxLongEdge = 8192; // larger photos are scaled down (texture limits)
};
std::string writeFlatPhotoPack(const FlatPhotoOptions& options); // returns the report JSON
std::string reconstructJson(const ReconstructReport&);

// MiDaS small through OpenCV DNN: relative inverse depth (larger is nearer) at the image size.
class DepthModel {
public:
    explicit DepthModel(const std::string& onnxPath);
    ~DepthModel();
    cv::Mat inverseDepth(const cv::Mat& bgr);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace madoverse
