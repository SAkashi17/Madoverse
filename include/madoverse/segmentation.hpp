#pragma once

// Local semantic segmentation for the image import (SPEC 5.6, 5.9 phase 1): the ADE20K 150-class
// model MobileNetV2dilated + C1 (CSAIL, BSD-3-Clause weights; ADE20K training images are for
// non-commercial use: personal use only, see docs/dependencies.md) through OpenCV DNN. The
// classes are grouped into the scene elements procedural motion needs.
#include <opencv2/core.hpp>

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace madoverse {

// The converted model's SHA-256 (scripts/fetch-segmentation-model.sh converts deterministically).
extern const char* const kSegmentationModelSha256;

// The elements of SPEC 5.9's table that ADE20K has classes for (snow has none: phase 2). In a
// given element map (--element-map) the pixel value is the element's index + 1.
enum class SceneElement { sky, sea, lake, river, waterfall, trees, plants, fire, town, mountain, beach, movers };
constexpr int kSceneElements = 12;
const char* toString(SceneElement);
// ADE20K class indices (0-based): sky {sky}; sea {sea}; lake {water, swimming pool, lake};
// river {river}; waterfall {waterfall}; trees {tree, palm}; plants {grass, plant, flower};
// fire {fireplace}; town {building, road, sidewalk, house, skyscraper, path, tower}; mountain
// {mountain, hill}; beach {sand}; movers {person, car, boat, bus, truck, airplane, van, ship,
// minibike, animal, bicycle} (never moved: candidates for a partial video).
const std::vector<int>& elementClasses(SceneElement);
bool isWater(SceneElement);
bool isFoliage(SceneElement);

struct ElementMaps {
    // Per element: the summed class probability (0..1, CV_32F) at the image size.
    std::array<cv::Mat, kSceneElements> probability;
    const cv::Mat& operator[](SceneElement e) const { return probability[size_t(e)]; }
};

class SegmentationModel {
public:
    // Refuses a file whose SHA-256 is not kSegmentationModelSha256.
    explicit SegmentationModel(const std::string& onnxPath);
    ~SegmentationModel();
    SegmentationModel(const SegmentationModel&) = delete;
    SegmentationModel& operator=(const SegmentationModel&) = delete;
    // A perspective (or cylindrical) image, short side resized to 384 px (fully convolutional).
    ElementMaps segment(const cv::Mat& bgr);
    // A 360x180 image: eight 90-degree perspective tiles around the horizon and one each up and
    // down (SPEC 5.9 step 1); every pixel takes the tile whose axis is nearest its direction.
    ElementMaps segmentEquirect(const cv::Mat& bgr, int outWidth, int outHeight);
    // Softmax over the 150 classes at 1/8 of the network input (for tests and reports).
    std::vector<cv::Mat> classProbabilities(const cv::Mat& bgr);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace madoverse
