#include "madoverse/diagnostics.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

constexpr double kTickM = 0.05;
constexpr double kRoomStepM = 0.25;
constexpr int kShift = 4; // cv::line sub-pixel bits

void addRuler(std::vector<Segment>& out, const Surface& s) {
    const SurfaceFrame f = surfaceFrame(s);
    auto add = [&](const Vec3& p0, const Vec3& p1) { out.push_back({p0, p1, SegmentKind::ruler, s.id}); };
    const Vec3 d = s.b + s.c - s.a;
    add(s.a, s.b);
    add(s.b, d);
    add(d, s.c);
    add(s.c, s.a);
    for (int i = 1; i * kTickM < f.widthM; ++i) {
        const Vec3 base = s.a + f.axisR * (i * kTickM);
        add(base, base + f.axisU * (i % 2 == 0 ? 0.02 : 0.01));
    }
    for (int i = 1; i * kTickM < f.heightM; ++i) {
        const Vec3 base = s.a + f.axisU * (i * kTickM);
        add(base, base + f.axisR * (i % 2 == 0 ? 0.02 : 0.01));
    }
    const Vec3 c = surfaceCorner(s, 0.5, 0.5);
    add(c - f.axisR * 0.02, c + f.axisR * 0.02);
    add(c - f.axisU * 0.02, c + f.axisU * 0.02);
}

void addRoom(std::vector<Segment>& out) {
    const double x0 = -1.5, x1 = 1.5, y0 = -1.0, y1 = 1.0, z0 = -2.0, z1 = 2.0;
    auto add = [&](const Vec3& p0, const Vec3& p1) { out.push_back({p0, p1, SegmentKind::room, ""}); };
    auto steps = [](double a, double b) {
        std::vector<double> v;
        for (int i = 0; a + i * kRoomStepM <= b + 1e-9; ++i) v.push_back(a + i * kRoomStepM);
        return v;
    };
    // Back wall (z0), floor (y0), ceiling (y1) and side walls (x0, x1); the wall behind the viewer is omitted.
    for (double x : steps(x0, x1)) {
        add({x, y0, z0}, {x, y1, z0});
        add({x, y0, z0}, {x, y0, z1});
        add({x, y1, z0}, {x, y1, z1});
    }
    for (double y : steps(y0, y1)) {
        add({x0, y, z0}, {x1, y, z0});
        add({x0, y, z0}, {x0, y, z1});
        add({x1, y, z0}, {x1, y, z1});
    }
    for (double z : steps(z0, z1)) {
        add({x0, y0, z}, {x1, y0, z});
        add({x0, y1, z}, {x1, y1, z});
        add({x0, y0, z}, {x0, y1, z});
        add({x1, y0, z}, {x1, y1, z});
    }
}

std::pair<Vec3, Vec3> edgeOf(const Surface& s, const std::string& edge) {
    const Vec3 d = s.b + s.c - s.a;
    if (edge == "left") return {s.a, s.c};
    if (edge == "right") return {s.b, d};
    if (edge == "bottom") return {s.a, s.b};
    return {s.c, d};
}

void addSeamBars(std::vector<Segment>& out, const Screens& screens) {
    // Each bar sits 0.35 m behind the seam midpoint along the reference eye's line of sight, so from
    // the reference eye it crosses exactly at the seam; the cross bar is perpendicular to the seam.
    const Vec3 eye = screens.layout.referenceEye;
    for (const auto& a : screens.layout.adjacency) {
        const Surface* sa = findSurface(screens, a.surfaceA);
        const Surface* sb = findSurface(screens, a.surfaceB);
        if (!sa || !sb) continue;
        const auto ea = edgeOf(*sa, a.edgeA), eb = edgeOf(*sb, a.edgeB);
        const Vec3 mid = (ea.first + ea.second + eb.first + eb.second) * 0.25;
        const Vec3 along = portal::normalized(ea.second - ea.first);
        if (portal::length(mid - eye) < 1e-6) continue;
        const Vec3 view = portal::normalized(mid - eye);
        const Vec3 across = portal::cross(along, view);
        if (portal::length(across) < 1e-6) continue; // looking along the seam
        const Vec3 base = mid + view * 0.35;
        out.push_back({base - along * 0.25, base + along * 0.25, SegmentKind::seamBar, ""});
        const Vec3 unit = portal::normalized(across);
        out.push_back({base - unit * 0.35, base + unit * 0.35, SegmentKind::seamBar, ""});
    }
}

cv::Scalar colour(SegmentKind kind) {
    switch (kind) {
    case SegmentKind::ruler: return {255, 255, 255};
    case SegmentKind::room: return {110, 110, 110};
    case SegmentKind::seamBar: return {0, 215, 255};
    case SegmentKind::nearPost: return {60, 60, 255};
    case SegmentKind::farPost: return {255, 200, 0};
    }
    return {255, 0, 255};
}

int thickness(SegmentKind kind) {
    switch (kind) {
    case SegmentKind::room: return 1;
    case SegmentKind::ruler: return 1;
    case SegmentKind::seamBar: return 2;
    default: return 3;
    }
}

cv::Point toImage(const PixelPoint& p, int height) {
    // Continuous bottom-origin coordinates to top-origin image coordinates, fixed point.
    const double x = std::clamp(p.x, -1e5, 1e5), row = std::clamp(height - p.y, -1e5, 1e5);
    return {static_cast<int>(std::lround(x * (1 << kShift))), static_cast<int>(std::lround(row * (1 << kShift)))};
}

} // namespace

std::vector<Segment> diagnosticScene(const Screens& screens) {
    std::vector<Segment> scene;
    addRoom(scene);
    addSeamBars(scene, screens);
    const Surface* anchor = findSurface(screens, screens.anchorSurfaceId);
    if (anchor) {
        const SurfaceFrame f = surfaceFrame(*anchor);
        const Vec3 c = surfaceCorner(*anchor, 0.5, 0.5) - f.axisR * 0.1;
        scene.push_back({c - f.normal * 0.05 - f.axisU * 0.1, c - f.normal * 0.05 + f.axisU * 0.1, SegmentKind::nearPost, ""});
        scene.push_back({c - f.normal * 1.9 - f.axisU * 0.3, c - f.normal * 1.9 + f.axisU * 0.3, SegmentKind::farPost, ""});
    }
    for (const auto& s : screens.layout.surfaces) addRuler(scene, s);
    return scene;
}

cv::Mat drawDiagnostics(const Screens& screens, const Surface& surface, const Vec3& eye,
                        const std::vector<Segment>& scene) {
    const Projection projection = makeWindowProjection(surface, eye, screens.layout.minEyeDistance);
    if (!projection.valid) throw std::runtime_error("Surface " + surface.id + " is not renderable: " + projection.reason);
    const SurfaceFrame f = surfaceFrame(surface);
    cv::Mat image(surface.outputHeight, surface.outputWidth, CV_8UC3, cv::Scalar(20, 20, 20));
    // Draw far to near in importance: room, posts, bars, ruler on top.
    for (SegmentKind pass : {SegmentKind::room, SegmentKind::farPost, SegmentKind::nearPost, SegmentKind::seamBar,
                             SegmentKind::ruler}) {
        for (const auto& seg : scene) {
            if (seg.kind != pass || (!seg.surfaceId.empty() && seg.surfaceId != surface.id)) continue;
            // Keep the part behind (or on) the screen plane: signed distance <= 0.
            const double d0 = portal::dot(seg.p0 - f.origin, f.normal), d1 = portal::dot(seg.p1 - f.origin, f.normal);
            const double tolerance = 1e-9;
            if (d0 > tolerance && d1 > tolerance) continue;
            Vec3 p0 = seg.p0, p1 = seg.p1;
            if (d0 > tolerance) p0 = seg.p0 + (seg.p1 - seg.p0) * (d0 / (d0 - d1));
            if (d1 > tolerance) p1 = seg.p0 + (seg.p1 - seg.p0) * (d0 / (d0 - d1));
            const PixelPoint q0 = projectToPixel(projection, surface, p0), q1 = projectToPixel(projection, surface, p1);
            if (!q0.inFront || !q1.inFront) continue;
            cv::line(image, toImage(q0, surface.outputHeight), toImage(q1, surface.outputHeight), colour(seg.kind),
                     thickness(seg.kind), cv::LINE_AA, kShift);
        }
    }
    std::ostringstream label;
    label << std::fixed << std::setprecision(3) << surface.id << "  eye [" << eye.x << ", " << eye.y << ", " << eye.z
          << "] m  " << screens.layout.calibrationStatus << "  ruler tick 5 cm";
    const double scale = std::max(0.4, surface.outputHeight / 1200.0);
    const int left = static_cast<int>(0.03 / f.widthM * surface.outputWidth) + 8; // clear of the ruler ticks
    cv::putText(image, label.str(), {left, static_cast<int>(28 * scale) + 6}, cv::FONT_HERSHEY_SIMPLEX, 0.6 * scale,
                {255, 255, 255}, 1, cv::LINE_AA);
    return image;
}

} // namespace madoverse
