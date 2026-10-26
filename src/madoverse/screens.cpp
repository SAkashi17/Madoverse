// screens configuration (SPEC 9.1, 16.1): load, validate, save.
#include "madoverse/geometry.hpp"

#include <opencv2/core.hpp>

#include <cctype>
#include <cmath>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

cv::FileNode field(const cv::FileNode& parent, const char* name) {
    auto n = parent[name];
    check(!n.empty(), std::string("Missing screens field: ") + name);
    return n;
}

double number(const cv::FileNode& n, const std::string& name) {
    check(n.isReal() || n.isInt(), "Expected number: " + name);
    const double d = static_cast<double>(n);
    check(std::isfinite(d), "Nonfinite number: " + name);
    return d;
}

int integer(const cv::FileNode& n, const std::string& name) {
    const double d = number(n, name);
    check(d >= std::numeric_limits<int>::min() && d <= std::numeric_limits<int>::max() && std::floor(d) == d,
          "Expected bounded integer: " + name);
    return static_cast<int>(d);
}

std::string string(const cv::FileNode& n, const std::string& name) {
    check(n.isString(), "Expected string: " + name);
    return static_cast<std::string>(n);
}

bool boolean(const cv::FileNode& n, const std::string& name) {
    const int i = integer(n, name);
    check(i == 0 || i == 1, "Expected boolean: " + name);
    return i != 0;
}

Vec3 vector(const cv::FileNode& n, const std::string& name) {
    check(n.isSeq() && n.size() == 3, "Expected a three-number vector: " + name);
    return {number(n[0], name), number(n[1], name), number(n[2], name)};
}

std::string quoted(const std::string& input) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : input) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c < 0x20) out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
        else out << c;
    }
    out << '"';
    return out.str();
}

void vec(std::ostream& out, const Vec3& p) { out << '[' << p.x << ", " << p.y << ", " << p.z << ']'; }

bool close(const Vec3& a, const Vec3& b, double tolerance) { return portal::length(a - b) <= tolerance; }

// Physical edge of the active image area, as a segment in W.
std::pair<Vec3, Vec3> edgeSegment(const Surface& s, const std::string& edge) {
    const Vec3 d = s.b + s.c - s.a;
    if (edge == "left") return {s.a, s.c};
    if (edge == "right") return {s.b, d};
    if (edge == "bottom") return {s.a, s.b};
    return {s.c, d}; // top; edge names are validated by portal::validateLayout
}

// A surface's "display": exactly one of builtin (true), uuid, name.
DisplaySelector displaySelector(const cv::FileNode& n, const std::string& surfaceId) {
    const std::string where = "surface " + surfaceId + " display";
    check(n.isMap(), where + " must be an object: {\"builtin\": true}, {\"uuid\": \"...\"} or {\"name\": \"...\"}");
    DisplaySelector d;
    d.surfaceId = surfaceId;
    for (const auto& k : n) {
        const std::string key = k.name();
        check(key == "builtin" || key == "uuid" || key == "name", where + ": unknown key \"" + key + "\" (builtin, uuid or name)");
        check(d.kind.empty(), where + ": give one of builtin, uuid and name");
        d.kind = key;
        if (key == "builtin") check(boolean(k, where + ".builtin"), where + ".builtin must be true");
        else d.value = string(k, where + "." + key);
    }
    check(!d.kind.empty(), where + " is empty: give builtin, uuid or name");
    return d;
}

Screens loadModern(const cv::FileNode& root) {
    Screens screens;
    portal::Layout& l = screens.layout;
    l.schemaVersion = integer(field(root, "schema_version"), "schema_version");
    if (!root["world_units"].empty())
        check(string(root["world_units"], "world_units") == "meters", "world_units must be meters");
    l.calibrationStatus = string(field(root, "calibration_status"), "calibration_status");
    screens.anchorSurfaceId = string(field(root, "world_anchor_surface_id"), "world_anchor_surface_id");
    l.worldAnchor = "surface:" + screens.anchorSurfaceId;
    l.referenceEye = vector(field(root, "reference_eye_world_m"), "reference_eye_world_m");
    l.minEyeDistance = number(field(root, "min_eye_distance_m"), "min_eye_distance_m");
    l.qualityPolicy = "fixed_per_surface";
    l.internalScale = 1.0; // no reduced internal resolution: the raster renderer draws at output size
    // resolveQuality's GPU estimate models the frozen path tracer's G-buffers and does not apply to
    // the raster renderer; its resource budgets come with the runtime settings (SPEC 16.2, M3).
    l.maxGpuBytes = 1ull << 40;
    const auto required = field(root, "required_surface_ids");
    check(required.isSeq(), "required_surface_ids must be an array");
    for (const auto& n : required) screens.requiredSurfaceIds.push_back(string(n, "required_surface_ids[]"));
    if (!root["observation_volume_m"].empty()) {
        const auto v = root["observation_volume_m"];
        check(v.isMap(), "observation_volume_m must be an object");
        screens.observationVolume = {vector(field(v, "min_m"), "observation_volume_m.min_m"),
                                     vector(field(v, "max_m"), "observation_volume_m.max_m")};
        screens.hasObservationVolume = true;
    }
    if (!root["adjacency_tolerance_m"].empty())
        screens.adjacencyToleranceM = number(root["adjacency_tolerance_m"], "adjacency_tolerance_m");
    if (!root["physical_frame"].empty())
        check(!root["physical_frame"].isMap(), "physical_frame (F48) is not supported yet; remove it");
    const auto surfaces = field(root, "surfaces");
    check(surfaces.isSeq(), "surfaces must be an array");
    for (const auto& n : surfaces) {
        check(n.isMap(), "surface must be an object");
        Surface s;
        s.id = string(field(n, "id"), "id");
        s.a = vector(field(n, "bottom_left_m"), "bottom_left_m");
        s.b = vector(field(n, "bottom_right_m"), "bottom_right_m");
        s.c = vector(field(n, "top_left_m"), "top_left_m");
        const auto size = field(n, "output_size_px");
        check(size.isSeq() && size.size() == 2, "output_size_px must be [width, height]");
        s.outputWidth = integer(size[0], "output_size_px[0]");
        s.outputHeight = integer(size[1], "output_size_px[1]");
        s.enabled = boolean(field(n, "enabled"), "enabled");
        s.internalWidth = 1;
        s.internalHeight = 1;
        l.surfaces.push_back(s);
        if (!n["display"].empty()) screens.displays.push_back(displaySelector(n["display"], s.id));
    }
    const auto adjacency = field(root, "adjacency");
    check(adjacency.isSeq(), "adjacency must be an array");
    for (const auto& n : adjacency) {
        check(n.isMap(), "adjacency entry must be an object");
        portal::Adjacency a;
        a.surfaceA = string(field(n, "surface_a"), "surface_a");
        a.edgeA = string(field(n, "edge_a"), "edge_a");
        a.surfaceB = string(field(n, "surface_b"), "surface_b");
        a.edgeB = string(field(n, "edge_b"), "edge_b");
        a.gapM = number(field(n, "gap_m"), "gap_m");
        if (!n["reverse"].empty()) a.reverse = boolean(n["reverse"], "reverse");
        l.adjacency.push_back(a);
    }
    portal::resolveQuality(l);
    return screens;
}

Screens migrateLegacy(const std::string& path) {
    Screens screens;
    screens.layout = portal::loadLayout(path);
    screens.migratedFromLegacy = true;
    // The legacy anchor "initial_A_center_fixed" names surface A; otherwise the first surface.
    screens.anchorSurfaceId = findSurface(screens, "A") ? "A" : screens.layout.surfaces.front().id;
    for (const auto& s : screens.layout.surfaces)
        if (s.enabled) screens.requiredSurfaceIds.push_back(s.id);
    return screens;
}

} // namespace

void validateScreens(const Screens& screens) {
    const portal::Layout& l = screens.layout;
    portal::validateLayout(l);
    const Surface* anchor = findSurface(screens, screens.anchorSurfaceId);
    check(anchor != nullptr, "world_anchor_surface_id refers to a missing surface: " + screens.anchorSurfaceId);
    const SurfaceFrame f = surfaceFrame(*anchor);
    // SPEC 8.1: W is the anchor's active-area centre, +X right, +Y up, +Z towards the viewer.
    check(close(surfaceCorner(*anchor, 0.5, 0.5), {0, 0, 0}, 1e-6) && close(f.axisR, {1, 0, 0}, 1e-6) &&
              close(f.axisU, {0, 1, 0}, 1e-6),
          "Anchor surface " + anchor->id + " must be centred at the W origin with +X right and +Y up (SPEC 8.1)");
    check(!screens.requiredSurfaceIds.empty(), "required_surface_ids must not be empty");
    std::set<std::string> seen;
    for (const auto& id : screens.requiredSurfaceIds) {
        check(seen.insert(id).second, "Duplicate required surface: " + id);
        const Surface* s = findSurface(screens, id);
        check(s != nullptr, "Required surface is not configured: " + id);
        check(s->enabled, "Required surface is disabled: " + id);
        const Projection p = makeWindowProjection(*s, l.referenceEye, l.minEyeDistance);
        check(p.valid, "Reference eye cannot see required surface " + id + ": " + p.reason);
    }
    if (screens.hasObservationVolume)
        check(!isEmpty(screens.observationVolume), "observation_volume_m must be finite with min <= max");
    check(std::isfinite(screens.adjacencyToleranceM) && screens.adjacencyToleranceM > 0 &&
              screens.adjacencyToleranceM <= 0.1,
          "adjacency_tolerance_m must be in (0, 0.1]");
    // Displays (--present): a known, enabled surface each, and no display named twice.
    std::set<std::string> shownSurfaces, shownDisplays;
    for (const auto& d : screens.displays) {
        const Surface* s = findSurface(screens, d.surfaceId);
        check(s != nullptr, "display of a missing surface: " + d.surfaceId);
        check(s->enabled, "surface " + d.surfaceId + " has a display but is disabled");
        check(shownSurfaces.insert(d.surfaceId).second, "surface " + d.surfaceId + " has two displays");
        if (d.kind == "builtin") check(d.value.empty(), "surface " + d.surfaceId + " display: builtin takes no value");
        else if (d.kind == "name") check(!d.value.empty() && d.value.size() <= 200, "surface " + d.surfaceId + " display: name must be 1..200 characters");
        else if (d.kind == "uuid") {
            bool ok = d.value.size() == 36;
            for (size_t i = 0; ok && i < d.value.size(); ++i)
                ok = (i == 8 || i == 13 || i == 18 || i == 23) ? d.value[i] == '-' : std::isxdigit(static_cast<unsigned char>(d.value[i])) != 0;
            check(ok, "surface " + d.surfaceId + " display: uuid must look like 1E6A6C2E-1111-4A4A-8B8B-0123456789AB");
        } else
            check(false, "surface " + d.surfaceId + " display: kind must be builtin, uuid or name");
        std::string key = d.kind + ':' + d.value;
        if (d.kind == "uuid")
            for (char& c : key) c = char(std::toupper(static_cast<unsigned char>(c)));
        check(shownDisplays.insert(key).second, "surfaces share one display (" + d.kind + (d.value.empty() ? "" : " " + d.value) + ")");
    }
    for (const auto& a : l.adjacency) {
        const double distance = measuredGapM(screens, a);
        std::ostringstream message;
        message << "Adjacency " << a.surfaceA << '.' << a.edgeA << " - " << a.surfaceB << '.' << a.edgeB
                << ": measured edge distance " << distance << " m does not match gap " << a.gapM << " m";
        check(std::abs(distance - a.gapM) <= screens.adjacencyToleranceM, message.str());
    }
}

double measuredGapM(const Screens& screens, const portal::Adjacency& a) {
    const auto e1 = edgeSegment(*findSurface(screens, a.surfaceA), a.edgeA);
    const auto e2 = edgeSegment(*findSurface(screens, a.surfaceB), a.edgeB);
    const double same = std::max(portal::length(e1.first - e2.first), portal::length(e1.second - e2.second));
    const double reversed = std::max(portal::length(e1.first - e2.second), portal::length(e1.second - e2.first));
    return std::min(same, reversed);
}

Screens loadScreens(const std::string& path) {
    Screens screens;
    try {
        cv::FileStorage fs(path, cv::FileStorage::READ | cv::FileStorage::FORMAT_JSON);
        check(fs.isOpened(), "Cannot read screens: " + path);
        const auto root = fs.root();
        if (!root["world_anchor_surface_id"].empty()) screens = loadModern(root);
        else if (!root["world_anchor"].empty()) screens = migrateLegacy(path);
        else throw std::runtime_error("Neither a screens file nor a legacy layout: " + path);
    } catch (const cv::Exception& e) {
        throw std::runtime_error("Invalid JSON screens " + path + ": " + e.what());
    }
    validateScreens(screens);
    return screens;
}

void saveScreens(const Screens& screens, const std::string& path) {
    validateScreens(screens);
    const portal::Layout& l = screens.layout;
    std::ostringstream out;
    out << std::setprecision(17);
    out << "{\n  \"schema_version\": 1,\n  \"world_units\": \"meters\",\n  \"calibration_status\": "
        << quoted(l.calibrationStatus) << ",\n  \"world_anchor_surface_id\": " << quoted(screens.anchorSurfaceId)
        << ",\n  \"reference_eye_world_m\": ";
    vec(out, l.referenceEye);
    out << ",\n  \"min_eye_distance_m\": " << l.minEyeDistance << ",\n  \"required_surface_ids\": [";
    for (size_t i = 0; i < screens.requiredSurfaceIds.size(); ++i)
        out << (i ? ", " : "") << quoted(screens.requiredSurfaceIds[i]);
    out << "],\n";
    if (screens.hasObservationVolume) {
        out << "  \"observation_volume_m\": {\"min_m\": ";
        vec(out, screens.observationVolume.min);
        out << ", \"max_m\": ";
        vec(out, screens.observationVolume.max);
        out << "},\n";
    }
    out << "  \"adjacency_tolerance_m\": " << screens.adjacencyToleranceM << ",\n  \"surfaces\": [\n";
    for (size_t i = 0; i < l.surfaces.size(); ++i) {
        const Surface& s = l.surfaces[i];
        out << (i ? ",\n" : "") << "    {\"id\": " << quoted(s.id) << ", \"bottom_left_m\": ";
        vec(out, s.a);
        out << ", \"bottom_right_m\": ";
        vec(out, s.b);
        out << ", \"top_left_m\": ";
        vec(out, s.c);
        out << ", \"output_size_px\": [" << s.outputWidth << ", " << s.outputHeight << "], \"enabled\": "
            << (s.enabled ? "true" : "false");
        for (const auto& d : screens.displays)
            if (d.surfaceId == s.id)
                out << ", \"display\": {" << quoted(d.kind) << ": " << (d.kind == "builtin" ? std::string("true") : quoted(d.value)) << '}';
        out << '}';
    }
    out << "\n  ],\n  \"adjacency\": [\n";
    for (size_t i = 0; i < l.adjacency.size(); ++i) {
        const auto& a = l.adjacency[i];
        out << (i ? ",\n" : "") << "    {\"surface_a\": " << quoted(a.surfaceA) << ", \"edge_a\": " << quoted(a.edgeA)
            << ", \"surface_b\": " << quoted(a.surfaceB) << ", \"edge_b\": " << quoted(a.edgeB)
            << ", \"gap_m\": " << a.gapM << '}';
    }
    out << "\n  ]\n}\n";
    portal::writeFileAtomically(path, out.str());
}

} // namespace madoverse
