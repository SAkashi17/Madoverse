#import "MDVArucoDetector.h"

#include <exception>
#include <memory>

#include "ArucoCore.hpp"

@implementation MDVArucoDetector {
    std::unique_ptr<mdvphone::ArucoCore> _core;
}

+ (BOOL)isAvailable {
    return mdvphone::ArucoCore::available();
}

+ (NSString *)openCVVersion {
    return [NSString stringWithUTF8String:mdvphone::ArucoCore::openCVVersion().c_str()];
}

+ (BOOL)isKnownDictionary:(NSString *)dictionary {
    return mdvphone::ArucoCore::knownDictionary(dictionary.UTF8String);
}

- (nullable instancetype)initWithDictionary:(NSString *)dictionary fast:(BOOL)fast {
    self = [super init];
    if (!self) return nil;
    try {
        mdvphone::ArucoOptions options;
        options.fast = fast;
        _core = std::make_unique<mdvphone::ArucoCore>(dictionary.UTF8String, options);
    } catch (const std::exception&) {
        return nil;
    }
    return self;
}

- (NSInteger)detectInPixelBuffer:(CVPixelBufferRef)pixelBuffer
                             ids:(int32_t *)ids
                         corners:(float *)corners
                        capacity:(NSInteger)capacity {
    if (!_core || capacity <= 0) return 0;
    const OSType format = CVPixelBufferGetPixelFormatType(pixelBuffer);
    const bool biPlanar = format == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange ||
                          format == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    if (!biPlanar && format != kCVPixelFormatType_OneComponent8) return 0;
    if (CVPixelBufferLockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return 0;
    const uint8_t* grey = static_cast<const uint8_t*>(biPlanar ? CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 0)
                                                               : CVPixelBufferGetBaseAddress(pixelBuffer));
    const int width = static_cast<int>(biPlanar ? CVPixelBufferGetWidthOfPlane(pixelBuffer, 0) : CVPixelBufferGetWidth(pixelBuffer));
    const int height = static_cast<int>(biPlanar ? CVPixelBufferGetHeightOfPlane(pixelBuffer, 0) : CVPixelBufferGetHeight(pixelBuffer));
    const size_t stride = biPlanar ? CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 0) : CVPixelBufferGetBytesPerRow(pixelBuffer);
    NSInteger count = 0;
    try {
        const std::vector<mdvphone::FoundMarker> found = _core->detect(grey, width, height, stride);
        for (const mdvphone::FoundMarker& m : found) {
            if (count >= capacity) break;
            ids[count] = m.id;
            for (int k = 0; k < 4; ++k) {
                corners[count * 8 + k * 2] = m.x[k];
                corners[count * 8 + k * 2 + 1] = m.y[k];
            }
            ++count;
        }
    } catch (const std::exception&) {
        count = 0;
    }
    CVPixelBufferUnlockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly);
    return count;
}

@end
