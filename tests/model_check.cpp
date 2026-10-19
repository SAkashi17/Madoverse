#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>
#include <opencv2/objdetect.hpp>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include "../src/tracking/detector_input.hpp"

// Optional compatibility probe only. It never opens a camera or display.
// The explicit fetch script must verify the model hash before this probe is run.
int main(int argc, char** argv) try {
    if (argc != 2) throw std::runtime_error("usage: model-check PATH/face_detection_yunet_2022mar.onnx");
    const std::filesystem::path path(argv[1]);
    if (!std::filesystem::is_regular_file(path))
        throw std::runtime_error("actual YuNet model is absent; prepare it with scripts/fetch-yunet.sh on a permitted network");
    if (path.filename() != "face_detection_yunet_2022mar.onnx" || std::filesystem::file_size(path) != 345478)
        throw std::runtime_error("expected the pinned 345478-byte YuNet ONNX model, not a Git LFS pointer or another model");
    if (std::string(CV_VERSION) != "4.6.0" || cv::getVersionString() != "4.6.0")
        throw std::runtime_error("model compatibility probe requires OpenCV 4.6.0 headers and runtime");
    for(const auto size:{cv::Size(320,320),cv::Size(1280,720)}) for(int width:{0,640}) {
        portal::tracking_detail::DetectorInput input(size.width,size.height,width);
        auto detector = cv::FaceDetectorYN::create(path.string(), "", input.size,
            .9f, .3f, 5000, cv::dnn::DNN_BACKEND_OPENCV, cv::dnn::DNN_TARGET_CPU);
        if (detector.empty()) throw std::runtime_error("YuNet detector creation failed");
        cv::Mat blank(size,CV_8UC3,cv::Scalar(0,0,0)),faces;
        detector->detect(input.prepare(blank),faces);
        if (faces.rows != 0) throw std::runtime_error("YuNet reported a face in the blank synthetic image");
        std::cout<<"PASS pinned YuNet blank input "<<input.size.width<<'x'<<input.size.height<<'\n';
    }
    std::cout << "OpenCV headers=" << CV_VERSION << " runtime=" << cv::getVersionString()
              << "; pinned YuNet loaded; full/resized blank synthetic detection passed"
              << "; scope=CPU model compatibility only; actual face/camera accuracy unmeasured\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "model-check: " << error.what() << '\n';
    return 1;
}
