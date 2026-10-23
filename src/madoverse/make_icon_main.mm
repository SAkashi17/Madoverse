// madoverse-make-icon: Madoverse.app's icon (docs/madoverse/ui-design-brief.md 7.5, the design
// docs/madoverse/design/AppIcon.dc.html), drawn with Core Graphics and Core Text without a window and
// the same every time. It writes the ten PNGs of an .iconset (icon_16x16.png .. icon_512x512@2x.png);
// `iconutil -c icns` makes AppIcon.icns of them (make app).
//
// The face sits on macOS's grid: an 824 x 824 square with continuous corners (radius about 185) in
// the middle of 1024, clear outside, with a faint blue shadow. A pale blue-grey ground, an
// ultramarine light from the lower right, and the logo in heavy black with red and blue fringes:
// "Madoverse" on one line from 64 px up (about 18 % of the face, tracking -0.06 em), "M" alone at 16
// and 32 px (about 69 %, -0.04 em). The type is the system's SF Pro Heavy (D1). Nothing is downloaded.
#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>
#import <ImageIO/ImageIO.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace {

struct Rgba {
    double r, g, b, a;
};
constexpr Rgba kGround{0xEC / 255.0, 0xEE / 255.0, 0xF5 / 255.0, 1};
constexpr Rgba kGlow{0x7F / 255.0, 0x86 / 255.0, 0xEC / 255.0, 0.85};
constexpr Rgba kGlowDeep{0x3B / 255.0, 0x46 / 255.0, 0xE6 / 255.0, 0.55};
constexpr Rgba kInk{0x14 / 255.0, 0x14 / 255.0, 0x14 / 255.0, 1};
constexpr Rgba kRed{255 / 255.0, 45 / 255.0, 111 / 255.0, 0.8};
constexpr Rgba kBlue{0 / 255.0, 170 / 255.0, 255 / 255.0, 0.8};
constexpr Rgba kShadow{16 / 255.0, 24 / 255.0, 110 / 255.0, 0.16};
constexpr Rgba kRim{0x14 / 255.0, 0x14 / 255.0, 0x14 / 255.0, 0.05};

CGColorRef colour(CGColorSpaceRef space, const Rgba& c, double alphaScale = 1) {
    const CGFloat v[] = {CGFloat(c.r), CGFloat(c.g), CGFloat(c.b), CGFloat(c.a * alphaScale)};
    return CGColorCreate(space, v);
}

// A square with continuous corners (the curvature does not jump where the side meets the corner):
// the known cubic approximation of the system's rounded shapes. y grows downwards.
CGPathRef continuousSquare(CGRect r, CGFloat radius) {
    const CGFloat x = r.origin.x, y = r.origin.y, w = r.size.width, h = r.size.height, k = radius;
    CGMutablePathRef p = CGPathCreateMutable();
    CGPathMoveToPoint(p, nullptr, x + 1.52866483 * k, y);
    CGPathAddLineToPoint(p, nullptr, x + w - 1.52866483 * k, y);
    CGPathAddCurveToPoint(p, nullptr, x + w - 1.08849323 * k, y, x + w - 0.86840689 * k, y, x + w - 0.66993427 * k, y + 0.06549600 * k);
    CGPathAddCurveToPoint(p, nullptr, x + w - 0.37282392 * k, y + 0.16890959 * k, x + w - 0.16890959 * k, y + 0.37282392 * k, x + w - 0.06549600 * k,
                          y + 0.66993427 * k);
    CGPathAddCurveToPoint(p, nullptr, x + w, y + 0.86840689 * k, x + w, y + 1.08849323 * k, x + w, y + 1.52866483 * k);
    CGPathAddLineToPoint(p, nullptr, x + w, y + h - 1.52866483 * k);
    CGPathAddCurveToPoint(p, nullptr, x + w, y + h - 1.08849323 * k, x + w, y + h - 0.86840689 * k, x + w - 0.06549600 * k, y + h - 0.66993427 * k);
    CGPathAddCurveToPoint(p, nullptr, x + w - 0.16890959 * k, y + h - 0.37282392 * k, x + w - 0.37282392 * k, y + h - 0.16890959 * k,
                          x + w - 0.66993427 * k, y + h - 0.06549600 * k);
    CGPathAddCurveToPoint(p, nullptr, x + w - 0.86840689 * k, y + h, x + w - 1.08849323 * k, y + h, x + w - 1.52866483 * k, y + h);
    CGPathAddLineToPoint(p, nullptr, x + 1.52866483 * k, y + h);
    CGPathAddCurveToPoint(p, nullptr, x + 1.08849323 * k, y + h, x + 0.86840689 * k, y + h, x + 0.66993427 * k, y + h - 0.06549600 * k);
    CGPathAddCurveToPoint(p, nullptr, x + 0.37282392 * k, y + h - 0.16890959 * k, x + 0.16890959 * k, y + h - 0.37282392 * k, x + 0.06549600 * k,
                          y + h - 0.66993427 * k);
    CGPathAddCurveToPoint(p, nullptr, x, y + h - 0.86840689 * k, x, y + h - 1.08849323 * k, x, y + h - 1.52866483 * k);
    CGPathAddLineToPoint(p, nullptr, x, y + 1.52866483 * k);
    CGPathAddCurveToPoint(p, nullptr, x, y + 1.08849323 * k, x, y + 0.86840689 * k, x + 0.06549600 * k, y + 0.66993427 * k);
    CGPathAddCurveToPoint(p, nullptr, x + 0.16890959 * k, y + 0.37282392 * k, x + 0.37282392 * k, y + 0.16890959 * k, x + 0.66993427 * k,
                          y + 0.06549600 * k);
    CGPathAddCurveToPoint(p, nullptr, x + 0.86840689 * k, y, x + 1.08849323 * k, y, x + 1.52866483 * k, y);
    CGPathCloseSubpath(p);
    return p;
}

// A blurred ellipse (the design's filter: blur(σ)) as an elliptic radial gradient: full inside,
// falling smoothly over ±2σ around the edge, about as a Gaussian blur of the edge does.
void glow(CGContextRef g, CGColorSpaceRef space, CGPoint centre, CGFloat rx, CGFloat ry, CGFloat sigma, const Rgba& c) {
    const CGFloat blur = 2 * sigma, outer = rx + blur;
    const int n = 9;
    CGFloat locations[n];
    CGFloat comps[n * 4];
    for (int i = 0; i < n; ++i) {
        const double t = double(i) / (n - 1); // 0 .. 1 over [rx - blur, rx + blur]
        const double s = t * t * (3 - 2 * t); // smoothstep
        locations[i] = CGFloat(std::max(0.0, (rx - blur + 2 * blur * t) / outer));
        comps[i * 4 + 0] = CGFloat(c.r);
        comps[i * 4 + 1] = CGFloat(c.g);
        comps[i * 4 + 2] = CGFloat(c.b);
        comps[i * 4 + 3] = CGFloat(c.a * (1 - s));
    }
    CGGradientRef gradient = CGGradientCreateWithColorComponents(space, comps, locations, n);
    CGContextSaveGState(g);
    CGContextTranslateCTM(g, centre.x, centre.y);
    CGContextScaleCTM(g, 1, ry / rx);
    CGContextDrawRadialGradient(g, gradient, CGPointZero, 0, CGPointZero, outer, kCGGradientDrawsBeforeStartLocation);
    CGContextRestoreGState(g);
    CGGradientRelease(gradient);
}

CTLineRef line(NSString* text, CGFloat size, CGFloat trackingEm, CGColorRef c) {
    NSFont* font = [NSFont systemFontOfSize:size weight:NSFontWeightHeavy];
    NSDictionary* attrs = @{
        (__bridge NSString*)kCTFontAttributeName : font,
        (__bridge NSString*)kCTKernAttributeName : @(trackingEm * size),
        (__bridge NSString*)kCTForegroundColorAttributeName : (__bridge id)c
    };
    return CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)[[NSAttributedString alloc] initWithString:text attributes:attrs]);
}

// One icon of side px.
CGImageRef draw(int px) {
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef g = CGBitmapContextCreate(nullptr, size_t(px), size_t(px), 8, 0, space, kCGImageAlphaPremultipliedLast);
    // y downwards, as in the design.
    CGContextTranslateCTM(g, 0, px);
    CGContextScaleCTM(g, 1, -1);
    const CGFloat unit = CGFloat(px) / 1024;
    const CGRect face = CGRectMake(100 * unit, 100 * unit, 824 * unit, 824 * unit);
    const CGFloat side = face.size.width;
    CGPathRef shape = continuousSquare(face, 185 * unit);
    // The face with a faint shadow.
    CGColorRef ground = colour(space, kGround), shadow = colour(space, kShadow);
    CGContextSaveGState(g);
    CGContextSetShadowWithColor(g, CGSizeMake(0, -side * 0.024), side * 0.067, shadow); // CG's shadow y is up
    CGContextAddPath(g, shape);
    CGContextSetFillColorWithColor(g, ground);
    CGContextFillPath(g);
    CGContextRestoreGState(g);
    // Inside the face: the two lights, the rim and the logo.
    CGContextSaveGState(g);
    CGContextAddPath(g, shape);
    CGContextClip(g);
    auto at = [&](double fx, double fy) { return CGPointMake(face.origin.x + side * fx, face.origin.y + side * fy); };
    glow(g, space, at(0.89, 0.80), side * 0.55, side * 0.50, side * 0.143, kGlow);
    glow(g, space, at(0.97, 0.87), side * 0.35, side * 0.35, side * 0.119, kGlowDeep);
    CGColorRef rim = colour(space, kRim);
    CGContextAddPath(g, shape);
    CGContextSetStrokeColorWithColor(g, rim);
    CGContextSetLineWidth(g, std::max<CGFloat>(side * 2 / 420 * 2, 1)); // half of it is clipped: 2/420 inside
    CGContextStrokePath(g);
    const bool small = px <= 32;
    NSString* text = small ? @"M" : @"Madoverse";
    const CGFloat size = side * (small ? 0.69 : 0.181), tracking = small ? -0.04 : -0.06;
    const CGFloat fringe = std::max<CGFloat>(size, 10); // the design's fringes never shrink below a 10 px letter's
    CGColorRef ink = colour(space, kInk), red = colour(space, kRed), blue = colour(space, kBlue);
    CTLineRef inkLine = line(text, size, tracking, ink), redLine = line(text, size, tracking, red), blueLine = line(text, size, tracking, blue);
    const CGRect bounds = CTLineGetImageBounds(inkLine, g);
    // Centre the ink; Core Text draws upwards, so flip around the baseline.
    const CGFloat baseX = face.origin.x + (side - bounds.size.width) / 2 - bounds.origin.x;
    const CGFloat baseY = face.origin.y + (side + bounds.size.height) / 2 + bounds.origin.y;
    auto put = [&](CTLineRef l, CGFloat dx, CGFloat dy) {
        CGContextSaveGState(g);
        CGContextTranslateCTM(g, baseX + dx, baseY + dy);
        CGContextScaleCTM(g, 1, -1);
        CGContextSetTextPosition(g, 0, 0);
        CTLineDraw(l, g);
        CGContextRestoreGState(g);
    };
    put(blueLine, -fringe * 0.022, -fringe * 0.006); // up and left
    put(redLine, fringe * 0.022, fringe * 0.010);    // down and right
    put(inkLine, 0, 0);
    CGContextRestoreGState(g);
    CGImageRef image = CGBitmapContextCreateImage(g);
    for (CTLineRef l : {inkLine, redLine, blueLine}) CFRelease(l);
    for (CGColorRef c : {ground, shadow, rim, ink, red, blue}) CGColorRelease(c);
    CGPathRelease(shape);
    CGContextRelease(g);
    CGColorSpaceRelease(space);
    return image;
}

bool writePng(CGImageRef image, const std::string& path) {
    NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
    CGImageDestinationRef out = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, CFSTR("public.png"), 1, nullptr);
    if (!out) return false;
    CGImageDestinationAddImage(out, image, nullptr);
    const bool ok = CGImageDestinationFinalize(out);
    CFRelease(out);
    return ok;
}

} // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc != 2) {
            std::fprintf(stderr, "usage: madoverse-make-icon OUT.iconset\n");
            return 2;
        }
        NSString* dir = [NSString stringWithUTF8String:argv[1]];
        NSError* error = nil;
        if (![NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:&error]) {
            std::fprintf(stderr, "madoverse-make-icon: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        // The iconset's names and their sides in pixels.
        const struct {
            const char* name;
            int px;
        } icons[] = {{"icon_16x16.png", 16},      {"icon_16x16@2x.png", 32},   {"icon_32x32.png", 32},   {"icon_32x32@2x.png", 64},
                     {"icon_128x128.png", 128},   {"icon_128x128@2x.png", 256}, {"icon_256x256.png", 256}, {"icon_256x256@2x.png", 512},
                     {"icon_512x512.png", 512},   {"icon_512x512@2x.png", 1024}};
        for (const auto& icon : icons) {
            CGImageRef image = draw(icon.px);
            const std::string path = std::string(argv[1]) + "/" + icon.name;
            const bool ok = image && writePng(image, path);
            if (image) CGImageRelease(image);
            if (!ok) {
                std::fprintf(stderr, "madoverse-make-icon: cannot write %s\n", path.c_str());
                return 1;
            }
        }
        std::printf("madoverse-make-icon: 10 icons in %s\n", argv[1]);
    }
    return 0;
}
