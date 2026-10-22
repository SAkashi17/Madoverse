// The face mesh model (portal::FaceMesh, OpenCV 4.8+) with the pinned file: the manifest and SHA-256
// check, loading, the output shapes, and no face in a blank image. Opens no camera or display.
#include "portal/capture.hpp"
#include "portal/face_mesh.hpp"

#include <opencv2/core.hpp>

#include <iostream>
#include <stdexcept>
#include <string>

int main(int argc, char** argv) try {
    if (argc != 3) throw std::runtime_error("usage: face-mesh-check face_landmarks_detector.tflite face-mesh.manifest");
    const std::string hash = portal::verifyFaceMeshModel(argv[1], argv[2]);
    std::cout << "PASS pinned face mesh model " << hash << '\n';
    portal::FaceMesh mesh(argv[1]);
    for (const cv::Size size : {cv::Size(880, 664), cv::Size(1280, 720)}) {
        cv::Mat blank(size, CV_8UC3, cv::Scalar(40, 40, 40));
        portal::FlowFace face;
        face.rectanglePx = {size.width / 2.0 - 80, size.height / 2.0 - 100, 160, 200};
        face.landmarksPx = {{{size.width / 2.0 - 32, size.height / 2.0 - 30}, {size.width / 2.0 + 32, size.height / 2.0 - 30},
                             {size.width / 2.0, size.height / 2.0}, {size.width / 2.0 - 25, size.height / 2.0 + 35},
                             {size.width / 2.0 + 25, size.height / 2.0 + 35}}};
        const auto before = face.landmarksPx;
        if (mesh.refine(blank, face)) throw std::runtime_error("the face mesh found a face in a blank image");
        if (face.landmarksPx != before) throw std::runtime_error("a face the mesh does not confirm must keep its points");
        if (!(mesh.presence() < 0.5)) throw std::runtime_error("face probability of a blank image is not low");
        std::cout << "PASS blank " << size.width << 'x' << size.height << ": face probability " << mesh.presence() << ", " << mesh.lastMs()
                  << " ms\n";
    }
    std::cout << "face mesh check: PASS (no camera opened)\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "face mesh check failed: " << e.what() << '\n';
    return 1;
}
