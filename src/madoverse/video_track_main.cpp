// madoverse-video-track: the camera tracker's landmark step (YuNet + optical flow, FaceLandmarker)
// on a recorded video (portal-capture --record-video: video.mkv + frames.csv), written as the
// Window's landmark log. madoverse-eye-tune then replays the eye from it, so detection settings and
// the eye's filters can be compared on the same recorded movement (docs/madoverse/tracking-research.md).
// Opens no camera or window. The video shows a face: keep it in local/ and delete it after use.
#include "madoverse/tracking.hpp"
#include "portal/capture.hpp"
#include "portal/face_landmarker.hpp"
#include "portal/face_mesh.hpp"
#include "portal/tracking.hpp"
#include "../tracking/detector_input.hpp"

#include <opencv2/objdetect.hpp>
#include <opencv2/videoio.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

void usage(std::ostream& out) {
    out << "madoverse-video-track --video DIR --model YUNET.onnx --model-manifest MANIFEST --output LANDMARKS.csv\n"
           "    [--detect-interval N (1)] [--detector-width PX (640)] [--min-confidence C (0.6)] [--camera-id ID (cam_primary)]\n"
           "    [--delivery-ms MS (0)]: the camera's capture-to-delivery lag to add before the landmark time (live: about 56-74 ms)\n"
           "    [--fusion W (0)]: on detector frames, the weight of the previous points carried by optical flow (FaceLandmarker)\n"
           "    [--mesh FACE_LANDMARKS.tflite]: refine each face with the dense mesh (portal::FaceMesh, OpenCV 4.8+)\n"
           "    [--mesh-points CSV]: also write the mesh's 478 points per frame (frame, x0, y0, ...; first face)\n"
           "  DIR holds video.mkv and frames.csv from portal-capture --record-video. Writes the landmark log\n"
           "  (schema 2) with each frame's recorded capture time; completion = capture + delivery + the measured landmark time.\n";
}

} // namespace

int main(int argc, char** argv) {
    std::map<std::string, std::string> o{{"--detect-interval", "1"}, {"--detector-width", "640"}, {"--min-confidence", "0.6"},
                                         {"--camera-id", "cam_primary"}, {"--delivery-ms", "0"}, {"--fusion", "0"}};
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--help") {
            usage(std::cout);
            return 0;
        }
        if (i + 1 >= argc) {
            usage(std::cerr);
            return 1;
        }
        o[key] = argv[++i];
    }
    for (const char* required : {"--video", "--model", "--model-manifest", "--output"})
        if (!o.count(required)) {
            usage(std::cerr);
            return 1;
        }
    try {
        portal::verifyYunetModel(o["--model"], o["--model-manifest"]);
        const std::filesystem::path dir = o["--video"];
        std::vector<int64_t> times;
        {
            std::ifstream csv(dir / "frames.csv");
            if (!csv) throw std::runtime_error("cannot read " + (dir / "frames.csv").string());
            std::string line;
            std::getline(csv, line);
            while (std::getline(csv, line)) {
                const auto comma = line.find(',');
                if (comma != std::string::npos) times.push_back(std::stoll(line.substr(comma + 1)));
            }
        }
        cv::VideoCapture video((dir / "video.mkv").string(), cv::CAP_FFMPEG);
        if (!video.isOpened()) throw std::runtime_error("cannot open " + (dir / "video.mkv").string());
        const int width = int(video.get(cv::CAP_PROP_FRAME_WIDTH)), height = int(video.get(cv::CAP_PROP_FRAME_HEIGHT));
        const portal::tracking_detail::DetectorInput input(width, height, std::stoi(o["--detector-width"]));
        auto detector = cv::FaceDetectorYN::create(o["--model"], "", input.size, std::stof(o["--min-confidence"]));
        portal::FaceLandmarker landmarker(detector, width, height, std::stoi(o["--detector-width"]), std::stoi(o["--detect-interval"]),
                                          std::stod(o["--fusion"]));
        std::unique_ptr<portal::FaceMesh> mesh;
        if (o.count("--mesh")) mesh = std::make_unique<portal::FaceMesh>(o["--mesh"]);
        std::ofstream meshPoints;
        if (o.count("--mesh-points")) {
            if (!mesh) throw std::runtime_error("--mesh-points needs --mesh");
            meshPoints.open(o["--mesh-points"]);
            meshPoints << "frame";
            for (int i = 0; i < portal::FaceMesh::kPoints; ++i) meshPoints << ",x" << i << ",y" << i;
            meshPoints << "\n";
        }
        double meshMs = 0;
        uint64_t meshFaces = 0, meshMissed = 0;
        madoverse::LandmarkLog log(o["--output"]);
        cv::Mat frame;
        uint64_t index = 0, detected = 0, flowed = 0, faces = 0, partial = 0;
        double spentMs = 0;
        while (video.read(frame)) {
            if (index >= times.size()) break;
            const auto started = std::chrono::steady_clock::now();
            bool fromDetector = true;
            auto found = landmarker.process(frame, fromDetector);
            for (size_t i = 0; mesh && i < found.size(); ++i) {
                const bool refined = mesh->refine(frame, found[i]);
                meshMs += mesh->lastMs();
                (refined ? meshFaces : meshMissed) += 1;
                if (refined && i == 0 && meshPoints.is_open()) {
                    meshPoints << index + 1;
                    for (const auto& p : mesh->points()) meshPoints << ',' << p.x << ',' << p.y;
                    meshPoints << '\n';
                }
            }
            if (mesh && found.empty()) mesh->reset();
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            spentMs += ms;
            (fromDetector ? detected : flowed) += 1;
            madoverse::LandmarkObservation base;
            base.cameraId = o["--camera-id"];
            base.frameSequence = index + 1;
            base.receivedNs = times[index];
            base.completedNs = times[index] + int64_t((std::stod(o["--delivery-ms"]) + ms) * 1e6);
            base.exposureKnown = true; // portal-capture records the capture time stamp on macOS
            if (found.empty()) {
                base.candidateIndex = -1;
                log.write(base);
            }
            for (size_t i = 0; i < found.size(); ++i) {
                madoverse::LandmarkObservation l = base;
                l.candidateIndex = int(i);
                l.confidence = found[i].confidence;
                l.rectanglePx = found[i].rectanglePx;
                l.landmarksPx = found[i].landmarksPx;
                l.visibleMask = 0;
                for (int k = 0; k < 5; ++k) l.visibleMask |= uint8_t(found[i].visible[size_t(k)] ? 1 << k : 0);
                l.fromFlow = found[i].tracked;
                log.write(l);
                ++faces;
                if (found[i].visibleCount() < 5) ++partial;
            }
            ++index;
        }
        std::cout << "{\"frames\":" << index << ",\"size\":[" << width << ',' << height << "],\"detector_frames\":" << detected
                  << ",\"flow_frames\":" << flowed << ",\"faces\":" << faces << ",\"partial_faces\":" << partial
                  << ",\"landmark_ms_mean\":" << (index ? spentMs / double(index) : 0) << ",\"mesh_faces\":" << meshFaces
                  << ",\"mesh_missed\":" << meshMissed << ",\"mesh_ms_mean\":" << (meshFaces + meshMissed ? meshMs / double(meshFaces + meshMissed) : 0) << "}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "madoverse-video-track: " << e.what() << "\n";
        return 1;
    }
}
