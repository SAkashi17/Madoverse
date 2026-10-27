#include "madoverse/image_file.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#endif

namespace fs = std::filesystem;

namespace madoverse {
namespace {

std::string extensionOf(const std::string& path) {
    std::string ext = fs::path(path).extension().string();
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

// EXIF FocalLengthIn35mmFilm (0xA405) from a JPEG's APP1 segment; nullopt when absent.
std::optional<double> jpegFocal35(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<unsigned char> d((std::istreambuf_iterator<char>(in)), {});
    if (d.size() < 4 || d[0] != 0xFF || d[1] != 0xD8) return std::nullopt;
    size_t p = 2;
    while (p + 4 <= d.size() && d[p] == 0xFF) {
        const int marker = d[p + 1];
        const size_t len = size_t(d[p + 2]) << 8 | d[p + 3];
        if (marker == 0xE1 && p + 4 + len <= d.size() + 2 && std::memcmp(&d[p + 4], "Exif\0\0", 6) == 0) {
            const size_t tiff = p + 10;
            if (tiff + 8 > d.size()) return std::nullopt;
            const bool le = d[tiff] == 'I';
            auto u16 = [&](size_t at) -> unsigned {
                if (at + 2 > d.size()) return 0;
                return le ? d[at] | d[at + 1] << 8 : d[at] << 8 | d[at + 1];
            };
            auto u32 = [&](size_t at) -> uint32_t {
                if (at + 4 > d.size()) return 0;
                return le ? uint32_t(d[at]) | uint32_t(d[at + 1]) << 8 | uint32_t(d[at + 2]) << 16 | uint32_t(d[at + 3]) << 24
                          : uint32_t(d[at]) << 24 | uint32_t(d[at + 1]) << 16 | uint32_t(d[at + 2]) << 8 | uint32_t(d[at + 3]);
            };
            auto findTag = [&](size_t ifd, unsigned tag) -> std::optional<size_t> {
                const unsigned n = u16(tiff + ifd);
                for (unsigned i = 0; i < n; ++i) {
                    const size_t e = tiff + ifd + 2 + i * 12;
                    if (e + 12 > d.size()) break;
                    if (u16(e) == tag) return e;
                }
                return std::nullopt;
            };
            const auto exifPointer = findTag(u32(tiff + 4), 0x8769);
            if (!exifPointer) return std::nullopt;
            const auto focal = findTag(u32(*exifPointer + 8), 0xA405);
            if (!focal) return std::nullopt;
            const unsigned v = u16(*focal + 8);
            return v > 0 ? std::optional<double>(v) : std::nullopt;
        }
        p += 2 + len;
    }
    return std::nullopt;
}

#ifdef __APPLE__
// Releases a Core Foundation object at the end of the scope.
template <typename T>
struct Owned {
    T ref = nullptr;
    explicit Owned(T r) : ref(r) {}
    ~Owned() {
        if (ref) CFRelease(ref);
    }
    Owned(const Owned&) = delete;
    Owned& operator=(const Owned&) = delete;
    explicit operator bool() const { return ref != nullptr; }
};

Owned<CGImageSourceRef> openSource(const std::string& path) {
    Owned<CFURLRef> url(CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(path.c_str()), CFIndex(path.size()), false));
    if (!url) return Owned<CGImageSourceRef>(nullptr);
    return Owned<CGImageSourceRef>(CGImageSourceCreateWithURL(url.ref, nullptr));
}

long numberIn(CFDictionaryRef dict, CFStringRef key) {
    if (!dict) return 0;
    const auto n = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, key));
    long v = 0;
    if (n && CFGetTypeID(n) == CFNumberGetTypeID()) CFNumberGetValue(n, kCFNumberLongType, &v);
    return v;
}

// The whole picture, upright (its orientation applied), drawn into sRGB.
cv::Mat imageIoDecode(const std::string& path, int flags, std::string* reason) {
    const Owned<CGImageSourceRef> source = openSource(path);
    if (!source || CGImageSourceGetCount(source.ref) < 1) {
        if (reason) *reason = "the system cannot read the picture";
        return {};
    }
    const Owned<CFDictionaryRef> props(CGImageSourceCopyPropertiesAtIndex(source.ref, 0, nullptr));
    const long w = numberIn(props.ref, kCGImagePropertyPixelWidth), h = numberIn(props.ref, kCGImagePropertyPixelHeight);
    if (w <= 0 || h <= 0 || w > 30000 || h > 30000) {
        if (reason) *reason = "the picture's size is not readable or too large";
        return {};
    }
    const long longest = std::max(w, h);
    const Owned<CFNumberRef> size(CFNumberCreate(nullptr, kCFNumberLongType, &longest));
    const void* keys[] = {kCGImageSourceCreateThumbnailFromImageAlways, kCGImageSourceCreateThumbnailWithTransform, kCGImageSourceShouldCacheImmediately,
                          kCGImageSourceThumbnailMaxPixelSize};
    const void* values[] = {kCFBooleanTrue, kCFBooleanTrue, kCFBooleanTrue, size.ref};
    const Owned<CFDictionaryRef> options(CFDictionaryCreate(nullptr, keys, values, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
    const Owned<CGImageRef> image(CGImageSourceCreateThumbnailAtIndex(source.ref, 0, options.ref));
    if (!image) {
        if (reason) *reason = "the system cannot decode the picture";
        return {};
    }
    const int iw = int(CGImageGetWidth(image.ref)), ih = int(CGImageGetHeight(image.ref));
    cv::Mat rgba(ih, iw, CV_8UC4);
    const Owned<CGColorSpaceRef> srgb(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    const Owned<CGContextRef> ctx(CGBitmapContextCreate(rgba.data, size_t(iw), size_t(ih), 8, rgba.step[0], srgb.ref, kCGImageAlphaNoneSkipLast));
    if (!ctx) {
        if (reason) *reason = "cannot draw the picture";
        return {};
    }
    CGContextDrawImage(ctx.ref, CGRectMake(0, 0, iw, ih), image.ref);
    cv::Mat out;
    cv::cvtColor(rgba, out, flags == cv::IMREAD_GRAYSCALE ? cv::COLOR_RGBA2GRAY : cv::COLOR_RGBA2BGR);
    return out;
}

std::optional<double> imageIoFocal35(const std::string& path) {
    const Owned<CGImageSourceRef> source = openSource(path);
    if (!source || CGImageSourceGetCount(source.ref) < 1) return std::nullopt;
    const Owned<CFDictionaryRef> props(CGImageSourceCopyPropertiesAtIndex(source.ref, 0, nullptr));
    if (!props) return std::nullopt;
    const auto exif = static_cast<CFDictionaryRef>(CFDictionaryGetValue(props.ref, kCGImagePropertyExifDictionary));
    if (!exif || CFGetTypeID(exif) != CFDictionaryGetTypeID()) return std::nullopt;
    const long f = numberIn(exif, kCGImagePropertyExifFocalLenIn35mmFilm);
    return f > 0 ? std::optional<double>(double(f)) : std::nullopt;
}
#endif

} // namespace

bool isHeifPath(const std::string& path) {
    const std::string ext = extensionOf(path);
    return ext == ".heic" || ext == ".heif";
}

bool isImagePath(const std::string& path) {
    const std::string ext = extensionOf(path);
    return ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".tif" || ext == ".tiff" || ext == ".webp" || ext == ".bmp" || isHeifPath(path);
}

bool heifReadable() {
#ifdef __APPLE__
    return true;
#else
    return false;
#endif
}

cv::Mat readImageFile(const std::string& path, int flags, std::string* reason) {
    if (isHeifPath(path)) {
#ifdef __APPLE__
        return imageIoDecode(path, flags, reason);
#else
        if (reason) *reason = "HEIC and HEIF photos are read on macOS only (save the photo as JPEG)";
        return {};
#endif
    }
    cv::Mat m = cv::imread(path, flags);
#ifdef __APPLE__
    if (m.empty()) return imageIoDecode(path, flags, reason); // a format OpenCV was built without (WebP, ...)
#endif
    if (m.empty() && reason) *reason = "the image cannot be decoded";
    return m;
}

std::optional<double> photoFocal35(const std::string& path) {
    if (auto f = jpegFocal35(path)) return f;
#ifdef __APPLE__
    return imageIoFocal35(path);
#else
    return std::nullopt;
#endif
}

} // namespace madoverse
