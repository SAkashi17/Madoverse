#pragma once

// The pinned YuNet face detector that this build's OpenCV can read (docs/model-manifest.md).
// FaceDetectorYN reads the 2022mar release up to OpenCV 4.7 (the Ubuntu Window, 4.6.0) and only
// the 2023mar release from 4.8 on (macOS, Homebrew's OpenCV 5; the user's decision of 2026-10-22,
// docs/madoverse/macos-port.md). scripts/fetch-yunet.sh fetches either and writes its manifest.
#include <opencv2/core/version.hpp>

#include <cstdint>

namespace portal {

struct YunetModel {
    const char* release;      // "2022mar" | "2023mar"
    const char* filename;     // in local/models/
    const char* sourceCommit; // OpenCV Zoo commit of the Git LFS pointer
    const char* sha256;       // from that pointer
    std::uint64_t sizeBytes;
    const char* manifestName; // written by scripts/fetch-yunet.sh next to the model
};

inline constexpr YunetModel kYunet2022mar{"2022mar", "face_detection_yunet_2022mar.onnx", "7e062e54cf5410c09b795ff71b4a255e58498c79",
                                          "50ef07f702a31741ca46a4c0d947773b64143b9362780237bf0d427d6c79bab7", 345478, "yunet.manifest"};
inline constexpr YunetModel kYunet2023mar{"2023mar", "face_detection_yunet_2023mar.onnx", "f12e12798e8314f7c074a6656816c048dcc95b7a",
                                          "8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4", 232589, "yunet-2023mar.manifest"};

inline constexpr YunetModel requiredYunetModel() {
#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && CV_VERSION_MINOR >= 8)
    return kYunet2023mar;
#else
    return kYunet2022mar;
#endif
}

} // namespace portal
