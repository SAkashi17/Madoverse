// Objective-C face of ArucoCore for Swift: reads the Y plane of a camera buffer in place, returns ids and corners.
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface MDVArucoDetector : NSObject

/// True when the app was built with OpenCV's objdetect.
+ (BOOL)isAvailable;
/// The linked OpenCV's version, or an empty string.
+ (NSString *)openCVVersion;
+ (BOOL)isKnownDictionary:(NSString *)dictionary;

/// Nil for a dictionary outside the protocol's list.
- (nullable instancetype)initWithDictionary:(NSString *)dictionary fast:(BOOL)fast NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;

/// Finds markers in a bi-planar YUV (420f/420v) or 8-bit grey buffer. Writes up to `capacity` ids and 8 floats per
/// marker (x0, y0, ... x3, y3: top-left, top-right, bottom-right, bottom-left of the printed marker) and returns how
/// many it wrote.
- (NSInteger)detectInPixelBuffer:(CVPixelBufferRef)pixelBuffer
                             ids:(int32_t *)ids
                         corners:(float *)corners
                        capacity:(NSInteger)capacity;

@end

NS_ASSUME_NONNULL_END
