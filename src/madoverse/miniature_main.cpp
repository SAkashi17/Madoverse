// madoverse-make-miniature: writes a procedurally generated miniature (the peeking-mode prototype,
// SPEC 20.2, 2026-10-22): a small island town in a box behind surface A, 10..30 cm deep, at
// about 1:1000 (a house is 1 cm). The box's walls continue the edges of surface A backwards, so
// the screen is the opening of the box; the walls and the ceiling are a painted sky, the floor is
// the sea. Everything is low-poly GLB with vertex colours: the renderer has no lighting (SPEC
// 12.4), so a sun from the upper left, a sky term and contact shading are baked into the colours.
// Deterministic for a seed. Nothing is downloaded.
//
//   madoverse-make-miniature --screens SCREENS (--output DIR | --library DIR) [--kind island|space|aquarium]
//                            [--tilt-deg T] [--seed N] [--depth-m D] [--island-z Z] [--id ID] [--title TITLE]
//
// --kind (2026-10-22): island (default; --island-z: its centre's depth behind the screen, 0.10 m),
// space (planets, a small moon, an asteroid belt and a satellite floating in a starry box) or
// aquarium (sand, rocks, seaweed, coral, fish and bubbles in water). The id is miniature_KIND.
//
// --output writes the pack into DIR (shown with madoverse-window --pack DIR); --library writes
// DIR/ID/1 (ID miniature_island by default). Surface A (the anchor) must be axis-aligned in the
// plane z = 0 of W.
//
// --tilt-deg: how far surface A leans back from vertical (a laptop lid opened past 90 degrees:
// 90 + T between keyboard and screen when the base lies flat). W is fixed to the screen, so a
// level scene has to be tilted against it: the miniature is built level in a gravity frame G
// (+Y up, the screen's left and right edges vertical, origin at the screen centre) and the
// manifest's T_W_S turns G into W. The sea then lies level with the desk however far the lid
// is open, and the box's floor and ceiling start at the screen's bottom and top edges.
#include "madoverse/geometry.hpp"
#include "madoverse/pack.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using madoverse::MeshData;
using portal::Vec3;

namespace {
constexpr double kPi = 3.14159265358979323846;

struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 1) {}
    double next() { // splitmix64 -> [0, 1)
        uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return double((z ^ (z >> 31)) >> 11) * 0x1.0p-53;
    }
    double range(double a, double b) { return a + (b - a) * next(); }
};

// Smooth value noise in [0, 1].
double hash2(int x, int y, uint32_t seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return double((h ^ (h >> 16)) & 0xFFFFFF) / double(0xFFFFFF);
}
double noise(double x, double y, uint32_t seed) {
    const int xi = int(std::floor(x)), yi = int(std::floor(y));
    const double fx = x - xi, fy = y - yi, u = fx * fx * (3 - 2 * fx), v = fy * fy * (3 - 2 * fy);
    const double a = hash2(xi, yi, seed), b = hash2(xi + 1, yi, seed), c = hash2(xi, yi + 1, seed), d = hash2(xi + 1, yi + 1, seed);
    return (a * (1 - u) + b * u) * (1 - v) + (c * (1 - u) + d * u) * v;
}
double smoothstep(double e0, double e1, double x) {
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

struct Colour {
    double r, g, b; // sRGB 0..1
};
Colour mix(const Colour& a, const Colour& b, double t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
Colour scale(const Colour& c, double k) { return {c.r * k, c.g * k, c.b * k}; }
double linear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }

// Flat-shaded triangles with baked light. Colours go to the GLB as linear RGBA.
struct Mesh {
    MeshData data;
    void vertex(const Vec3& p, const Colour& srgb) {
        data.positions.insert(data.positions.end(), {float(p.x), float(p.y), float(p.z)});
        data.colours.insert(data.colours.end(), {float(std::min(1.0, linear(std::clamp(srgb.r, 0.0, 1.0)))),
                                                 float(std::min(1.0, linear(std::clamp(srgb.g, 0.0, 1.0)))),
                                                 float(std::min(1.0, linear(std::clamp(srgb.b, 0.0, 1.0)))), 1.0f});
        data.indices.push_back(uint32_t(data.indices.size()));
    }
    // Unlit, a colour per vertex (the painted sky). Counter-clockwise seen from the front.
    void painted(const Vec3& a, const Vec3& b, const Vec3& c, const Colour& ca, const Colour& cb, const Colour& cc) {
        vertex(a, ca);
        vertex(b, cb);
        vertex(c, cc);
    }
    // Lit by the baked sun. The triangle is turned to face away from `inside` (a point inside the
    // closed shape it belongs to), so a shape's winding never has to be worked out by hand.
    void lit(Vec3 a, Vec3 b, Vec3 c, const Colour& colour, const Vec3& inside, double contact = 1.0) {
        Vec3 n = portal::cross(b - a, c - a);
        if (portal::dot(n, (a + b + c) / 3.0 - inside) < 0) {
            std::swap(b, c);
            n = -n;
        }
        n = portal::normalized(n);
        static const Vec3 sun = portal::normalized(Vec3{-0.5, 0.85, 0.3});
        const double diffuse = std::max(0.0, portal::dot(n, sun)), sky = 0.5 + 0.5 * n.y;
        const Colour shaded = scale(colour, (0.42 + 0.62 * diffuse) * (0.86 + 0.14 * sky) * contact);
        vertex(a, shaded);
        vertex(b, shaded);
        vertex(c, shaded);
    }
    void litQuad(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, const Colour& colour, const Vec3& inside, double contact = 1.0) {
        lit(a, b, c, colour, inside, contact);
        lit(a, c, d, colour, inside, contact);
    }
    size_t triangles() const { return data.indices.size() / 3; }
};

// A closed prism: polygon `ring` (counter-clockwise from above, around `centre`) from y0 to y1,
// with its own colours for the sides and the top. The bottom is left open (it stands on something).
void prism(Mesh& m, const std::vector<Vec3>& ring, double y0, double y1, const Colour& side, const Colour& top, double contactBottom = 0.8) {
    Vec3 centre;
    for (const auto& p : ring) centre = centre + p;
    centre = centre / double(ring.size());
    const Vec3 inside{centre.x, (y0 + y1) / 2, centre.z};
    for (size_t i = 0; i < ring.size(); ++i) {
        const Vec3& p = ring[i];
        const Vec3& q = ring[(i + 1) % ring.size()];
        m.litQuad({p.x, y0, p.z}, {q.x, y0, q.z}, {q.x, y1, q.z}, {p.x, y1, p.z}, side, inside, contactBottom);
        m.lit({centre.x, y1, centre.z}, {p.x, y1, p.z}, {q.x, y1, q.z}, top, inside);
    }
}
// A closed cone (or frustum with rTop > 0) of n sides.
void cone(Mesh& m, double cx, double cz, double y0, double y1, double r0, double rTop, int n, const Colour& colour, double phase = 0) {
    const Vec3 inside{cx, y0 + 0.3 * (y1 - y0), cz};
    for (int i = 0; i < n; ++i) {
        const double a0 = phase + 2 * kPi * i / n, a1 = phase + 2 * kPi * (i + 1) / n;
        const Vec3 p0{cx + r0 * std::cos(a0), y0, cz + r0 * std::sin(a0)}, p1{cx + r0 * std::cos(a1), y0, cz + r0 * std::sin(a1)};
        m.lit({cx, y0, cz}, p0, p1, colour, inside); // the base: seen from below where a crown overhangs
        if (rTop <= 0) m.lit(p0, p1, {cx, y1, cz}, colour, inside);
        else {
            const Vec3 q0{cx + rTop * std::cos(a0), y1, cz + rTop * std::sin(a0)}, q1{cx + rTop * std::cos(a1), y1, cz + rTop * std::sin(a1)};
            m.litQuad(p0, p1, q1, q0, colour, inside);
            m.lit({cx, y1, cz}, q0, q1, colour, inside);
        }
    }
}
// A low-poly ball: an icosahedron, flattened by `squash` in y.
void ball(Mesh& m, const Vec3& c, double r, double squash, const Colour& colour, Rng& rng) {
    const double t = (1 + std::sqrt(5.0)) / 2;
    std::vector<Vec3> v = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t}, {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    const int f[20][3] = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                          {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
    for (auto& p : v) {
        const double k = r * (0.88 + 0.24 * rng.next()) / std::sqrt(1 + t * t);
        p = {c.x + p.x * k, c.y + p.y * k * squash, c.z + p.z * k};
    }
    for (const auto& tri : f) m.lit(v[size_t(tri[0])], v[size_t(tri[1])], v[size_t(tri[2])], colour, c);
}

// ---- The island ----------------------------------------------------------------------------
struct Island {
    double floorY = 0, cx = 0.0, cz = -0.19, ax = 0.088, bz = 0.07;
    double hillX = 0.035, hillZ = -0.215;
    uint32_t seed = 0;
    // Normalised radius: 1 at the shore, with a wavy coastline.
    double radius(double x, double z) const {
        const double dx = (x - cx) / ax, dz = (z - cz) / bz, a = std::atan2(dz, dx);
        const double wobble = 1 + 0.10 * std::sin(3 * a + 0.7) + 0.06 * std::sin(5 * a + 2.1) + 0.035 * std::sin(9 * a + 0.3) +
                              0.05 * (noise(std::cos(a) * 2 + 7, std::sin(a) * 2 + 3, seed) - 0.5);
        return std::sqrt(dx * dx + dz * dz) * wobble;
    }
    double hill(double x, double z) const {
        const double d2 = (x - hillX) * (x - hillX) + (z - hillZ) * (z - hillZ);
        return 0.024 * std::exp(-d2 / (2 * 0.026 * 0.026));
    }
    // Height above the sea (0 in the sea).
    double height(double x, double z) const {
        const double r = radius(x, z);
        if (r >= 1) return 0;
        const double shore = smoothstep(1.0, 0.8, r);
        const double bumps = 0.0016 * (noise(x * 140, z * 140, seed + 1) - 0.5) + 0.0010 * (noise(x * 420, z * 420, seed + 2) - 0.5);
        return std::max(0.0, 0.0105 * shore + hill(x, z) * shore + bumps * shore);
    }
    Vec3 ground(double x, double z) const { return {x, floorY + height(x, z), z}; }
    double slope(double x, double z) const {
        const double e = 0.002;
        const double gx = (height(x + e, z) - height(x - e, z)) / (2 * e), gz = (height(x, z + e) - height(x, z - e)) / (2 * e);
        return std::sqrt(gx * gx + gz * gz);
    }
};

// Roads as polylines on the island (x, z in metres).
struct Roads {
    std::vector<std::vector<Vec3>> lines;
    double distance(double x, double z, Vec3* tangent = nullptr) const {
        double best = 1e9;
        for (const auto& line : lines)
            for (size_t i = 0; i + 1 < line.size(); ++i) {
                const Vec3 a = line[i], b = line[i + 1], ab = b - a;
                const double len2 = ab.x * ab.x + ab.z * ab.z;
                const double t = std::clamp(((x - a.x) * ab.x + (z - a.z) * ab.z) / len2, 0.0, 1.0);
                const double dx = x - (a.x + t * ab.x), dz = z - (a.z + t * ab.z), d = std::sqrt(dx * dx + dz * dz);
                if (d < best) {
                    best = d;
                    if (tangent) *tangent = portal::normalized(Vec3{ab.x, 0, ab.z});
                }
            }
        return best;
    }
};

struct House {
    double x, z, w, d, yaw;
};

// The box and the floor reach 3 cm in front of the screen (cut there): marked screen_clipped. The
// small planet of the space kind can be taken hold of with a hand (the Window's hand interaction).
bool clipped(const std::string& node) { return node == "box" || node == "terrain" || node == "sand"; }
bool grabbable(const std::string& node) { return node == "moon"; }

std::string manifestJson(const std::string& id, const std::string& title, double tiltDeg, const std::vector<std::string>& nodes,
                         const portal::Vec3& vmin, const portal::Vec3& vmax) {
    // T_W_S: p_W = (x, y cos t - z sin t, y sin t + z cos t) for the level frame G (see the header).
    const double c = std::cos(tiltDeg * kPi / 180), s = std::sin(tiltDeg * kPi / 180);
    std::ostringstream m;
    m << std::setprecision(10) << "{\n\"schema_version\":2,\"id\":\"" << id << "\",\"version\":1,\"title\":\"" << title << "\",\n"
      << "\"representation\":\"world_scene\",\"depth_level\":\"D3\",\"origin\":\"authored\",\"world_units\":\"meters\",\n"
      << "\"eye_z_mode\":\"tracked\",\"screen_tilt_deg\":" << tiltDeg << ",\"T_W_S\":[[1,0,0,0],[0," << c << ',' << -s << ",0],[0," << s << ',' << c
      << ",0],[0,0,0,1]],\n"
      << "\"supported_eye_volume\":{\"min_m\":[" << vmin.x << ',' << vmin.y << ',' << vmin.z << "],\"max_m\":[" << vmax.x << ',' << vmax.y << ','
      << vmax.z << "]},\n\"assets\":[],\n\"nodes\":[\n";
    for (size_t i = 0; i < nodes.size(); ++i)
        m << " {\"id\":\"" << nodes[i] << "\",\"geometry\":\"mesh\",\"mesh\":\"meshes/" << nodes[i] << ".glb\""
          << (clipped(nodes[i]) ? ",\"screen_clipped\":true" : "") << (grabbable(nodes[i]) ? ",\"grabbable\":true" : "") << "}"
          << (i + 1 < nodes.size() ? ",\n" : "\n");
    m << "],\n\"quality\":{\"coverage_ratio\":1.0,\"scale_source\":\"authored\",\"approximations\":[\"baked_lighting\"]},\n"
         "\"provenance_file\":\"provenance.json\"\n}\n";
    return m.str();
}

// Writes the pack: one GLB per part, the manifest and the provenance (staging, then rename).
// Returns the number of triangles.
size_t writePack(const madoverse::Screens& screens, const fs::path& out, const std::string& id, const std::string& title, double tiltDeg, uint64_t seed,
                 const std::string& kind, const std::vector<std::pair<std::string, const Mesh*>>& parts) {
    const fs::path staging = out.parent_path() / (out.filename().string() + ".staging");
    fs::remove_all(staging);
    fs::create_directories(staging / "meshes");
    std::vector<std::string> names;
    size_t total = 0;
    for (const auto& [name, mesh] : parts) {
        madoverse::writeGlb((staging / "meshes" / (name + ".glb")).string(), mesh->data, {0, 0, 0});
        names.push_back(name);
        total += mesh->triangles();
    }
    Vec3 vmin{-0.5, -0.3, 0.2}, vmax{0.5, 0.4, 1.2};
    if (screens.hasObservationVolume) {
        vmin = screens.observationVolume.min;
        vmax = screens.observationVolume.max;
    }
    std::ofstream(staging / "manifest.json") << manifestJson(id, title, tiltDeg, names, vmin, vmax);
    std::ofstream(staging / "provenance.json")
        << "{\"schema_version\":1,\"origin\":\"authored\",\"sources\":[{\"origin\":\"authored\",\"tool\":\"madoverse-make-miniature\",\"kind\":\"" << kind
        << "\",\"seed\":" << seed << ",\"tilt_deg\":" << tiltDeg << ",\"license\":\"same as the repository\"}]}\n";
    madoverse::loadPackManifest(staging.string()); // refuse to publish a manifest this code cannot read
    fs::remove_all(out);
    fs::create_directories(out.parent_path());
    fs::rename(staging, out);
    return total;
}

void build(const madoverse::Screens& screens, const fs::path& out, uint64_t seed, double depth, double tiltDeg, const std::string& id,
           const std::string& title, double islandDepth) {
    const portal::Surface* a = madoverse::findSurface(screens, screens.anchorSurfaceId);
    if (!a) throw std::runtime_error("the screens have no anchor surface");
    const double eps = 1e-6;
    if (std::abs(a->a.z) > eps || std::abs(a->b.z) > eps || std::abs(a->c.z) > eps || std::abs(a->a.y - a->b.y) > eps || std::abs(a->a.x - a->c.x) > eps ||
        a->b.x <= a->a.x || a->c.y <= a->a.y)
        throw std::runtime_error("surface " + a->id + " must be an upright rectangle in the plane z = 0 (the box is built behind it)");
    // The box starts 1 mm in front of the screen: the projection's near plane (the screen) clips it there,
    // so its walls meet the screen's edges from every eye (a gap behind the screen shows as holes).
    // In the level frame G the screen's bottom edge is at y = -h cos t, z = +h sin t and its top edge
    // at y = +h cos t, z = -h sin t (h: half the screen height). The content starts 1 mm in front of the
    // bottom edge; everything in front of the screen is clipped by the near plane.
    const double half = (a->c.y - a->a.y) / 2, tilt = tiltDeg * kPi / 180;
    const double xL = a->a.x, xR = a->b.x, yB = -half * std::cos(tilt), yT = half * std::cos(tilt);
    const double zF = half * std::sin(tilt) + 0.001, zB = -depth;
    // The walls, floor and ceiling reach 3 cm further forward (clipped by the screen plane like the rest):
    // turned by the lid's change since the pack was made (runtime screen_tilt, up to about 17 degrees),
    // their front edges stay in front of the screen and no gap opens at its edges.
    const double zBox = half * std::sin(tilt) + 0.03;
    Rng rng(seed);
    Island island;
    island.floorY = yB;
    island.seed = uint32_t(seed);
    // The island was laid out around 0.19 m behind the screen; --island-z moves it (with its roads,
    // lighthouse hill and clouds): nearer the glass, peeking around it shows more.
    const double shift = 0.19 - islandDepth;
    island.cz += shift;
    island.hillZ += shift;

    // Roads: a ring road, a road down to the harbour (front left) and one up to the lighthouse.
    Roads roads;
    {
        std::vector<Vec3> ring;
        for (int i = 0; i <= 48; ++i) {
            const double t = 2 * kPi * i / 48;
            ring.push_back({island.cx - 0.008 + 0.050 * std::cos(t), 0, island.cz + 0.036 * std::sin(t)});
        }
        roads.lines.push_back(ring);
        roads.lines.push_back({{-0.034, 0, -0.159}, {-0.050, 0, -0.143}, {-0.060, 0, -0.131}});
        roads.lines.push_back({{0.038, 0, -0.182}, {0.040, 0, -0.197}, {0.037, 0, -0.209}});
        for (size_t l = 1; l < roads.lines.size(); ++l) // the ring road already follows the island's centre
            for (auto& p : roads.lines[l]) p.z += shift;
    }
    const Vec3 harbourDir = portal::normalized(Vec3{-0.62, 0, 0.78});

    // ---- Box: a painted sky on the walls and the ceiling (unlit).
    Mesh box;
    const Colour horizon{0.99, 0.90, 0.78}, mid{0.78, 0.87, 0.96}, zenith{0.47, 0.67, 0.91};
    auto skyAt = [&](double y, double shade) {
        const double t = std::clamp((y - yB) / (yT - yB), 0.0, 1.0);
        return scale(t < 0.45 ? mix(horizon, mid, t / 0.45) : mix(mid, zenith, (t - 0.45) / 0.55), shade);
    };
    {
        // The walls reach 2 mm past each other, under the floor and over the ceiling, so the seams
        // have no hairline cracks.
        const double o = 0.002;
        const double xL = a->a.x - o, xR = a->b.x + o, zB = -depth - o, wallBottom = yB - o, wallTop = yT + o;
        const int rows = 24;
        for (int i = 0; i < rows; ++i) {
            const double y0 = wallBottom + (wallTop - wallBottom) * i / rows, y1 = wallBottom + (wallTop - wallBottom) * (i + 1) / rows;
            // Back wall faces +Z (towards the viewer), side walls face inwards.
            box.painted({xL, y0, zB}, {xR, y0, zB}, {xR, y1, zB}, skyAt(y0, 1), skyAt(y0, 1), skyAt(y1, 1));
            box.painted({xL, y0, zB}, {xR, y1, zB}, {xL, y1, zB}, skyAt(y0, 1), skyAt(y1, 1), skyAt(y1, 1));
            box.painted({xL, y0, zBox}, {xL, y0, zB}, {xL, y1, zB}, skyAt(y0, 0.95), skyAt(y0, 0.95), skyAt(y1, 0.95));
            box.painted({xL, y0, zBox}, {xL, y1, zB}, {xL, y1, zBox}, skyAt(y0, 0.95), skyAt(y1, 0.95), skyAt(y1, 0.95));
            box.painted({xR, y0, zB}, {xR, y0, zBox}, {xR, y1, zBox}, skyAt(y0, 0.95), skyAt(y0, 0.95), skyAt(y1, 0.95));
            box.painted({xR, y0, zB}, {xR, y1, zBox}, {xR, y1, zB}, skyAt(y0, 0.95), skyAt(y1, 0.95), skyAt(y1, 0.95));
        }
        const Colour top = scale(zenith, 0.97);
        box.painted({xL, yT, zB}, {xR, yT, zB}, {xR, yT, zBox}, top, top, top);
        box.painted({xL, yT, zB}, {xR, yT, zBox}, {xL, yT, zBox}, top, top, top);
    }

    // ---- Terrain and sea: one heightfield over the floor of the box, 3 mm cells.
    Mesh terrain;
    {
        const double cell = 0.003;
        const double xL = a->a.x - 0.002, xR = a->b.x + 0.002, zB = -depth - 0.002; // under the walls
        const int nx = int(std::ceil((xR - xL) / cell)), nz = int(std::ceil((zBox - zB) / cell));
        const Colour deep{0.13, 0.38, 0.58}, shallow{0.27, 0.63, 0.69}, foam{0.86, 0.93, 0.93}, sand{0.87, 0.80, 0.60}, grass{0.43, 0.67, 0.33},
            forest{0.30, 0.52, 0.26}, rock{0.57, 0.54, 0.50}, road{0.80, 0.74, 0.62};
        for (int j = 0; j < nz; ++j)
            for (int i = 0; i < nx; ++i) {
                const double x0 = xL + (xR - xL) * i / nx, x1 = xL + (xR - xL) * (i + 1) / nx;
                const double z0 = zB + (zBox - zB) * j / nz, z1 = zB + (zBox - zB) * (j + 1) / nz;
                const Vec3 p00 = island.ground(x0, z0), p10 = island.ground(x1, z0), p01 = island.ground(x0, z1), p11 = island.ground(x1, z1);
                for (int k = 0; k < 2; ++k) {
                    const Vec3 a = p00, b = k == 0 ? p01 : p11, c = k == 0 ? p11 : p10;
                    const double cxm = (a.x + b.x + c.x) / 3, czm = (a.z + b.z + c.z) / 3;
                    const double h = island.height(cxm, czm), r = island.radius(cxm, czm), jitter = 0.94 + 0.12 * hash2(i * 2 + k, j, 91);
                    Colour col;
                    if (h <= 0.0002) {
                        const double near = smoothstep(1.6, 1.0, r);
                        col = r < 1.06 ? foam : mix(deep, shallow, near);
                        col = scale(col, 0.97 + 0.06 * hash2(i * 2 + k, j, 92));
                    } else if (island.slope(cxm, czm) > 0.85) col = scale(rock, jitter);
                    else if (h < 0.0028) col = scale(sand, jitter);
                    else if (roads.distance(cxm, czm) < 0.0026) col = scale(road, jitter);
                    else col = scale(mix(grass, forest, smoothstep(0.012, 0.022, h)), jitter);
                    terrain.lit(a, b, c, col, Vec3{cxm, a.y - 1, czm});
                }
            }
    }

    // ---- Houses along the roads, mostly on the harbour side.
    Mesh town;
    std::vector<House> houses;
    {
        const Colour walls[] = {{0.96, 0.93, 0.86}, {0.97, 0.97, 0.95}, {0.97, 0.89, 0.64}, {0.72, 0.84, 0.92}, {0.94, 0.75, 0.72}, {0.88, 0.92, 0.80}};
        const Colour roofs[] = {{0.80, 0.34, 0.22}, {0.70, 0.21, 0.18}, {0.31, 0.42, 0.58}, {0.34, 0.34, 0.37}, {0.36, 0.52, 0.40}, {0.80, 0.34, 0.22}};
        const Colour window{0.24, 0.30, 0.40}, door{0.45, 0.30, 0.20};
        for (int attempt = 0; attempt < 4000 && houses.size() < 48; ++attempt) {
            const double x = rng.range(island.cx - island.ax, island.cx + island.ax), z = rng.range(island.cz - island.bz, island.cz + island.bz);
            Vec3 tangent{1, 0, 0};
            const double toRoad = roads.distance(x, z, &tangent);
            const double h = island.height(x, z), r = island.radius(x, z);
            const bool harbourSide = (x - island.cx) * harbourDir.x + (z - island.cz) * harbourDir.z > -0.01;
            if (r > 0.8 || h < 0.004 || h > 0.019 || island.slope(x, z) > 0.35 || toRoad < 0.0055 || toRoad > 0.016) continue;
            if (!harbourSide && rng.next() < 0.6) continue;
            House house{x, z, rng.range(0.0080, 0.0115), rng.range(0.0068, 0.0090), std::atan2(tangent.z, tangent.x) + rng.range(-0.08, 0.08)};
            bool clear = true;
            for (const auto& o : houses)
                if (std::hypot(o.x - x, o.z - z) < 0.5 * (std::max(o.w, o.d) + std::max(house.w, house.d)) + 0.0025) clear = false;
            if (!clear) continue;
            houses.push_back(house);
            const Vec3 ux{std::cos(house.yaw), 0, std::sin(house.yaw)}, uz{-ux.z, 0, ux.x};
            auto at = [&](double u, double v) { return Vec3{x + ux.x * u + uz.x * v, 0, z + ux.z * u + uz.z * v}; };
            const double hw = house.w / 2, hd = house.d / 2;
            const std::vector<Vec3> foot = {at(-hw, -hd), at(hw, -hd), at(hw, hd), at(-hw, hd)};
            double low = 1, high = -1;
            for (const auto& p : foot) {
                low = std::min(low, island.ground(p.x, p.z).y);
                high = std::max(high, island.ground(p.x, p.z).y);
            }
            const double y0 = low - 0.001, wallTop = high + rng.range(0.0060, 0.0090) * (rng.next() < 0.2 ? 1.35 : 1.0);
            const size_t style = size_t(rng.next() * 6) % 6;
            prism(town, foot, y0, wallTop, walls[style], walls[style], 0.78);
            // Gable roof along the long side (u), eaves 0.8 mm.
            const double e = 0.0008, ridge = wallTop + rng.range(0.0038, 0.0058);
            const Vec3 inside{x, (wallTop + ridge) / 2, z};
            auto lift = [](Vec3 p, double y) { return Vec3{p.x, y, p.z}; };
            const Vec3 r0 = lift(at(-hw - e, 0), ridge), r1 = lift(at(hw + e, 0), ridge);
            const Vec3 e00 = lift(at(-hw - e, -hd - e), wallTop - 0.0004), e10 = lift(at(hw + e, -hd - e), wallTop - 0.0004);
            const Vec3 e01 = lift(at(-hw - e, hd + e), wallTop - 0.0004), e11 = lift(at(hw + e, hd + e), wallTop - 0.0004);
            const Colour roof = roofs[(style + size_t(rng.next() * 3)) % 6];
            town.litQuad(e00, e10, r1, r0, roof, inside);
            town.litQuad(e01, e11, r1, r0, roof, inside);
            town.lit(lift(at(-hw, -hd), wallTop), lift(at(-hw, hd), wallTop), lift(at(-hw, 0), ridge - 0.0004), walls[style], inside);
            town.lit(lift(at(hw, -hd), wallTop), lift(at(hw, hd), wallTop), lift(at(hw, 0), ridge - 0.0004), walls[style], inside);
            town.litQuad(e00, e10, e11, e01, scale(roof, 0.6), inside); // the eaves' underside, seen from low eyes
            town.lit(e00, e01, r0, scale(roof, 0.7), inside); // the roof's underside at the gable ends
            town.lit(e10, e11, r1, scale(roof, 0.7), inside);
            // Windows on both long walls, a door on one: small dark quads 0.15 mm off the wall.
            const double wy0 = (low + wallTop) / 2 - 0.0008, wy1 = wy0 + 0.0019;
            for (int side = -1; side <= 1; side += 2) {
                const double v = side * (hd + 0.00015);
                const Vec3 centre{x, (wy0 + wy1) / 2, z};
                const int count = house.w > 0.0095 ? 3 : 2;
                for (int k = 0; k < count; ++k) {
                    const double u = -hw + house.w * (k + 1) / (count + 1);
                    const bool isDoor = side == 1 && k == count / 2;
                    const double a0 = isDoor ? low : wy0, a1 = isDoor ? low + 0.0032 : wy1, half = isDoor ? 0.0011 : 0.0008;
                    town.litQuad(lift(at(u - half, v), a0), lift(at(u + half, v), a0), lift(at(u + half, v), a1), lift(at(u - half, v), a1),
                                 isDoor ? door : window, centre - uz * (side * 0.01));
                }
            }
        }
    }

    // ---- Lighthouse on the hill, pier and boats at the harbour.
    {
        const double base = island.ground(island.hillX, island.hillZ).y - 0.001;
        const Colour white{0.97, 0.97, 0.95}, red{0.80, 0.20, 0.18}, lamp{1.0, 0.93, 0.62}, cap{0.55, 0.15, 0.13};
        const double h = 0.019;
        for (int k = 0; k < 4; ++k) {
            const double y0 = base + h * k / 4, y1 = base + h * (k + 1) / 4;
            const double r0 = 0.0036 - 0.0010 * k / 4, r1 = 0.0036 - 0.0010 * (k + 1) / 4;
            cone(town, island.hillX, island.hillZ, y0, y1, r0, r1, 10, k % 2 ? red : white);
        }
        cone(town, island.hillX, island.hillZ, base + h, base + h + 0.0010, 0.0034, 0.0034, 10, white);
        cone(town, island.hillX, island.hillZ, base + h + 0.0010, base + h + 0.0036, 0.0021, 0.0021, 8, lamp);
        cone(town, island.hillX, island.hillZ, base + h + 0.0036, base + h + 0.0062, 0.0030, 0.0, 8, cap);
    }
    Vec3 shore{island.cx, 0, island.cz};
    for (double t = 0; t < 0.2; t += 0.0005) {
        const Vec3 p = Vec3{island.cx, 0, island.cz} + harbourDir * t;
        if (island.radius(p.x, p.z) >= 1) {
            shore = p;
            break;
        }
    }
    {
        const Colour wood{0.56, 0.41, 0.27};
        const Vec3 side{-harbourDir.z, 0, harbourDir.x};
        const Vec3 p0 = shore - harbourDir * 0.006, p1 = shore + harbourDir * 0.026;
        const std::vector<Vec3> deck = {p0 - side * 0.0022, p1 - side * 0.0022, p1 + side * 0.0022, p0 + side * 0.0022};
        prism(town, deck, yB - 0.001, yB + 0.0024, scale(wood, 0.85), wood);
    }
    Mesh boats;
    {
        const Colour hulls[] = {{0.95, 0.95, 0.93}, {0.78, 0.22, 0.20}, {0.25, 0.40, 0.65}, {0.95, 0.85, 0.40}};
        const Colour sail{0.98, 0.97, 0.94}, mast{0.45, 0.35, 0.25};
        int placed = 0;
        for (int attempt = 0; attempt < 400 && placed < 5; ++attempt) {
            const double a = rng.range(0, 2 * kPi), d = rng.range(1.15, 1.75);
            const double x = island.cx + std::cos(a) * island.ax * d, z = island.cz + std::sin(a) * island.bz * d;
            if (x < xL + 0.02 || x > xR - 0.02 || z > zF - 0.03 || z < zB + 0.03 || island.radius(x, z) < 1.12) continue;
            if (std::hypot(x - shore.x, z - shore.z) < 0.02 && placed > 1) continue;
            const double yaw = rng.range(0, kPi), len = rng.range(0.010, 0.014), wid = 0.0038;
            const Vec3 ux{std::cos(yaw), 0, std::sin(yaw)}, uz{-ux.z, 0, ux.x};
            auto at = [&](double u, double v) { return Vec3{x + ux.x * u + uz.x * v, 0, z + ux.z * u + uz.z * v}; };
            const std::vector<Vec3> hull = {at(-len / 2, -wid / 2), at(len * 0.25, -wid / 2), at(len / 2, 0), at(len * 0.25, wid / 2), at(-len / 2, wid / 2)};
            prism(boats, hull, yB - 0.0008, yB + 0.0018, hulls[placed % 4], scale(hulls[placed % 4], 0.9));
            const double mx = x + ux.x * (-len * 0.05), mz = z + ux.z * (-len * 0.05);
            cone(boats, mx, mz, yB + 0.0018, yB + 0.0150, 0.00035, 0.00035, 4, mast);
            // The sail: a thin wedge (closed, so it is front-facing from both sides).
            const Vec3 s0{mx + ux.x * 0.0004, yB + 0.0030, mz + ux.z * 0.0004}, s1{mx + ux.x * 0.0004, yB + 0.0140, mz + ux.z * 0.0004},
                s2{mx + ux.x * len * 0.42, yB + 0.0030, mz + ux.z * len * 0.42};
            const Vec3 off = uz * 0.00018, inside = (s0 + s1 + s2) / 3.0;
            boats.lit(s0 + off, s1 + off, s2 + off, sail, inside);
            boats.lit(s0 - off, s1 - off, s2 - off, sail, inside);
            boats.litQuad(s0 + off, s1 + off, s1 - off, s0 - off, sail, inside);
            boats.litQuad(s1 + off, s2 + off, s2 - off, s1 - off, sail, inside);
            boats.litQuad(s2 + off, s0 + off, s0 - off, s2 - off, sail, inside);
            ++placed;
        }
    }

    // ---- Trees: conifers on the hill, round trees in the grass; never on roads, houses or sand.
    Mesh trees;
    {
        const Colour trunk{0.45, 0.33, 0.22};
        int placed = 0;
        for (int attempt = 0; attempt < 6000 && placed < 130; ++attempt) {
            const double x = rng.range(island.cx - island.ax, island.cx + island.ax), z = rng.range(island.cz - island.bz, island.cz + island.bz);
            const double h = island.height(x, z), r = island.radius(x, z);
            if (r > 0.9 || h < 0.0035 || roads.distance(x, z) < 0.0040 || std::hypot(x - island.hillX, z - island.hillZ) < 0.008) continue;
            bool clear = true;
            for (const auto& o : houses)
                if (std::hypot(o.x - x, o.z - z) < 0.5 * std::max(o.w, o.d) + 0.004) clear = false;
            const bool hillside = h > 0.012;
            if (!clear || (!hillside && rng.next() < 0.55)) continue;
            const double y = island.ground(x, z).y - 0.0006;
            const Colour green = hillside ? Colour{0.20 + 0.06 * rng.next(), 0.42 + 0.08 * rng.next(), 0.22} : Colour{0.30 + 0.10 * rng.next(), 0.56 + 0.10 * rng.next(), 0.26};
            if (hillside || rng.next() < 0.3) {
                const double hgt = rng.range(0.010, 0.016), rad = rng.range(0.0030, 0.0042);
                cone(trees, x, z, y, y + 0.0022, 0.0006, 0.0006, 5, trunk);
                cone(trees, x, z, y + 0.0018, y + hgt, rad, 0.0, 7, green, rng.range(0, 1));
            } else {
                const double rad = rng.range(0.0032, 0.0048);
                cone(trees, x, z, y, y + 0.0040, 0.0006, 0.0006, 5, trunk);
                ball(trees, {x, y + 0.0040 + rad * 0.8, z}, rad, 0.85, green, rng);
            }
            ++placed;
        }
    }

    // ---- Clouds drifting between the town and the viewer (static in this prototype).
    Mesh clouds;
    {
        const Colour white{0.98, 0.98, 1.0};
        const Vec3 centres[] = {{-0.075, -0.030, -0.150 + shift}, {0.070, -0.012, -0.265 + shift}, {-0.010, 0.010, -0.315 + shift}};
        for (const auto& c : centres) {
            const int puffs = 4 + int(rng.next() * 3);
            for (int k = 0; k < puffs; ++k) {
                const double r = rng.range(0.0045, 0.0085);
                ball(clouds, {c.x + rng.range(-0.012, 0.012), c.y + rng.range(-0.002, 0.003), c.z + rng.range(-0.005, 0.005)}, r, 0.62, white, rng);
            }
        }
    }

    const size_t total = writePack(screens, out, id, title, tiltDeg, seed, "island",
                                   {{"box", &box}, {"terrain", &terrain}, {"town", &town}, {"trees", &trees}, {"boats", &boats}, {"clouds", &clouds}});
    std::cout << out.string() << ": " << houses.size() << " houses, " << total << " triangles, box " << (xR - xL) << " x " << (yT - yB) << " x "
              << depth << " m, lid tilted back " << tiltDeg << " degrees\n";
}

// ---- Shared by the other kinds (2026-10-22) -------------------------------------------------
// The box behind surface A in the level frame G (see the header): its walls, floor and ceiling, and
// where the screen plane is.
struct Frame {
    double half = 0, tilt = 0, xL = 0, xR = 0, yB = 0, yT = 0, zBox = 0, zB = 0;
    // The screen plane at height y (G): z = -y tan t.
    double screenZ(double y) const { return -y * std::tan(tilt); }
    // The largest z for something of radius r at height y: behind the screen with 12 mm to spare
    // (the scene may be turned a few degrees for the lid, runtime screen_tilt).
    double front(double y, double r) const { return std::min(screenZ(y - r), screenZ(y + r)) - r - 0.012; }
};

Frame frameOf(const madoverse::Screens& screens, double depth, double tiltDeg) {
    const portal::Surface* a = madoverse::findSurface(screens, screens.anchorSurfaceId);
    if (!a) throw std::runtime_error("the screens have no anchor surface");
    const double eps = 1e-6;
    if (std::abs(a->a.z) > eps || std::abs(a->b.z) > eps || std::abs(a->c.z) > eps || std::abs(a->a.y - a->b.y) > eps || std::abs(a->a.x - a->c.x) > eps ||
        a->b.x <= a->a.x || a->c.y <= a->a.y)
        throw std::runtime_error("surface " + a->id + " must be an upright rectangle in the plane z = 0 (the box is built behind it)");
    Frame f;
    f.half = (a->c.y - a->a.y) / 2;
    f.tilt = tiltDeg * kPi / 180;
    f.xL = a->a.x, f.xR = a->b.x;
    f.yB = -f.half * std::cos(f.tilt), f.yT = f.half * std::cos(f.tilt);
    f.zBox = f.half * std::sin(f.tilt) + 0.03;
    f.zB = -depth;
    return f;
}

// The inside of the box painted (unlit) with colour(p) per vertex, in cells of about 1 cm: the back
// wall, the side walls, the ceiling and (floor) the floor; the faces reach 2 mm past each other.
void paintBox(Mesh& box, const Frame& f, bool floor, const std::function<Colour(const Vec3&)>& colour) {
    const double o = 0.002;
    const double xL = f.xL - o, xR = f.xR + o, yB = f.yB - o, yT = f.yT + o, zB = f.zB - o, zF = f.zBox;
    // A face from origin along u (nu cells) and v (nv cells); u x v points into the box.
    auto face = [&](const Vec3& origin, const Vec3& u, const Vec3& v) {
        const int nu = std::max(1, int(std::ceil(portal::length(u) / 0.01))), nv = std::max(1, int(std::ceil(portal::length(v) / 0.01)));
        for (int j = 0; j < nv; ++j)
            for (int i = 0; i < nu; ++i) {
                const Vec3 p00 = origin + u * (double(i) / nu) + v * (double(j) / nv), p10 = origin + u * (double(i + 1) / nu) + v * (double(j) / nv);
                const Vec3 p01 = origin + u * (double(i) / nu) + v * (double(j + 1) / nv), p11 = origin + u * (double(i + 1) / nu) + v * (double(j + 1) / nv);
                box.painted(p00, p10, p11, colour(p00), colour(p10), colour(p11));
                box.painted(p00, p11, p01, colour(p00), colour(p11), colour(p01));
            }
    };
    face({xL, yB, zB}, {xR - xL, 0, 0}, {0, yT - yB, 0});        // back, facing +z
    face({xL, yB, zF}, {0, 0, zB - zF}, {0, yT - yB, 0});        // left, facing +x
    face({xR, yB, zB}, {0, 0, zF - zB}, {0, yT - yB, 0});        // right, facing -x
    face({xL, f.yT, zB}, {xR - xL, 0, 0}, {0, 0, zF - zB});      // ceiling, facing -y
    if (floor) face({xL, f.yB, zF}, {xR - xL, 0, 0}, {0, 0, zB - zF}); // floor, facing +y
}

// An ellipsoid c + u cos(lat) cos(lon) + v sin(lat) + w cos(lat) sin(lon), lit, coloured per facet.
void ellipsoid(Mesh& m, const Vec3& c, const Vec3& u, const Vec3& v, const Vec3& w, int segments, int rings,
               const std::function<Colour(double lat, double lon)>& colour) {
    auto at = [&](double lat, double lon) { return c + u * (std::cos(lat) * std::cos(lon)) + v * std::sin(lat) + w * (std::cos(lat) * std::sin(lon)); };
    for (int j = 0; j < rings; ++j)
        for (int i = 0; i < segments; ++i) {
            const double lat0 = -kPi / 2 + kPi * j / rings, lat1 = -kPi / 2 + kPi * (j + 1) / rings;
            const double lon0 = 2 * kPi * i / segments, lon1 = 2 * kPi * (i + 1) / segments;
            const Colour col = colour((lat0 + lat1) / 2, (lon0 + lon1) / 2);
            const Vec3 a = at(lat0, lon0), b = at(lat0, lon1), cc = at(lat1, lon1), d = at(lat1, lon0);
            if (j > 0) m.lit(a, b, cc, col, c);
            if (j + 1 < rings) m.lit(a, cc, d, col, c);
        }
}
void sphere(Mesh& m, const Vec3& c, double r, int segments, int rings, const std::function<Colour(double lat, double lon)>& colour) {
    ellipsoid(m, c, {r, 0, 0}, {0, r, 0}, {0, 0, r}, segments, rings, colour);
}

// A thin closed slab over the quad a b c d (thickness t along its normal): seen from both sides.
void slab(Mesh& m, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, double t, const Colour& colour) {
    const Vec3 n = portal::normalized(portal::cross(b - a, d - a)) * (t / 2), inside = (a + b + c + d) / 4.0;
    const Vec3 A = a + n, B = b + n, C = c + n, D = d + n, a2 = a - n, b2 = b - n, c2 = c - n, d2 = d - n;
    m.litQuad(A, B, C, D, colour, inside);
    m.litQuad(a2, b2, c2, d2, colour, inside);
    m.litQuad(A, B, b2, a2, colour, inside);
    m.litQuad(B, C, c2, b2, colour, inside);
    m.litQuad(C, D, d2, c2, colour, inside);
    m.litQuad(D, A, a2, d2, colour, inside);
}

// A thin closed triangle (a fin): seen from both sides.
void fin(Mesh& m, const Vec3& a, const Vec3& b, const Vec3& c, double t, const Colour& colour) {
    const Vec3 n = portal::normalized(portal::cross(b - a, c - a)) * (t / 2), inside = (a + b + c) / 3.0;
    m.lit(a + n, b + n, c + n, colour, inside);
    m.lit(a - n, b - n, c - n, colour, inside);
    m.litQuad(a + n, b + n, b - n, a - n, colour, inside);
    m.litQuad(b + n, c + n, c - n, b - n, colour, inside);
    m.litQuad(c + n, a + n, a - n, c - n, colour, inside);
}

// ---- Space: planets, a small moon, an asteroid belt and a satellite in a starry box -----------
void buildSpace(const madoverse::Screens& screens, const fs::path& out, uint64_t seed, double depth, double tiltDeg, const std::string& id,
                const std::string& title) {
    const Frame f = frameOf(screens, depth, tiltDeg);
    Rng rng(seed);
    const uint32_t s32 = uint32_t(seed);
    // No box: the window opens onto space. The sky is a dark dome 1.9 km away and the stars are small
    // squares 1.5 km away, so a head movement of 30 cm shifts them by about a pixel: they keep their
    // direction like stars at infinity (an image background would be too coarse for single-pixel stars).
    Mesh box;
    {
        // Around -z (into the screen), past the hemisphere: with the lid leaning back, a view down through the
        // window reaches up to 90 degrees + the tilt from -z of the level frame.
        const double cone = 115 * kPi / 180;
        auto direction = [&](double polar, double azimuth) {
            return Vec3{std::sin(polar) * std::cos(azimuth), std::sin(polar) * std::sin(azimuth), -std::cos(polar)};
        };
        const double dome = 1900;
        const Colour deep{0.012, 0.015, 0.04}, violet{0.12, 0.05, 0.18}, blue{0.04, 0.09, 0.20};
        auto skyColour = [&](const Vec3& d) {
            const double n = noise(d.x * 3 + 3, d.y * 3 + 5, s32 + 5), m = noise(d.x * 7 + 1, d.y * 7 - d.z * 4, s32 + 6);
            const double band = std::exp(-std::pow(d.y * 0.9 + d.x * 0.45, 2) / 0.05); // a faint milky way
            return mix(deep, mix(blue, violet, m), std::min(1.0, 0.7 * band * (0.5 + n) + 0.3 * smoothstep(0.6, 0.9, n)));
        };
        const int rings = 30, segments = 72;
        for (int j = 0; j < rings; ++j)
            for (int i = 0; i < segments; ++i) {
                const double p0 = cone * j / rings, p1 = cone * (j + 1) / rings, a0 = 2 * kPi * i / segments, a1 = 2 * kPi * (i + 1) / segments;
                const Vec3 d00 = direction(p0, a0), d01 = direction(p0, a1), d11 = direction(p1, a1), d10 = direction(p1, a0);
                // Seen from inside (the origin): counter-clockwise as seen from there.
                if (j > 0) box.painted(d00 * dome, d11 * dome, d01 * dome, skyColour(d00), skyColour(d11), skyColour(d01));
                box.painted(d00 * dome, d10 * dome, d11 * dome, skyColour(d00), skyColour(d10), skyColour(d11));
            }
        const double far = 1500;
        const Colour tints[] = {{1, 1, 1}, {0.80, 0.88, 1.0}, {1.0, 0.92, 0.75}, {1.0, 0.78, 0.70}};
        for (int k = 0; k < 18000; ++k) {
            // Uniform over the cone; a few bright stars, many faint ones.
            const double cosPolar = 1 - rng.next() * (1 - std::cos(cone)), polar = std::acos(cosPolar), azimuth = rng.range(0, 2 * kPi);
            const Vec3 d = direction(polar, azimuth);
            const double bright = std::pow(rng.next(), 3.0);
            const double size = far * (0.013 + 0.026 * bright) * kPi / 180;
            const Colour c = scale(tints[int(rng.next() * 4)], 0.55 + 0.45 * bright);
            const Vec3 u = portal::normalized(portal::cross(d, std::abs(d.y) < 0.9 ? Vec3{0, 1, 0} : Vec3{1, 0, 0})) * (size / 2);
            const Vec3 v = portal::normalized(portal::cross(u, d)) * (size / 2), centre = d * far;
            // Facing the origin (-d): counter-clockwise from there (u x v = -d).
            box.painted(centre - u - v, centre + u + v, centre - u + v, c, c, c);
            box.painted(centre - u - v, centre + u - v, centre + u + v, c, c, c);
        }
    }
    // A banded gas giant at the back right.
    Mesh planets;
    {
        const Vec3 c{0.072, 0.012, -0.255};
        const Colour cream{0.93, 0.86, 0.72}, tan{0.80, 0.62, 0.42}, rust{0.70, 0.40, 0.25};
        sphere(planets, c, 0.052, 48, 28, [&](double lat, double lon) {
            const double band = 0.5 + 0.5 * std::sin(lat * 9 + 1.3 * noise(lon * 3, lat * 4, s32 + 7));
            Colour col = mix(cream, tan, band);
            const double spot = std::exp(-((lat + 0.35) * (lat + 0.35) / 0.01 + (lon - 4.0) * (lon - 4.0) / 0.06));
            return mix(col, rust, std::min(1.0, spot + 0.25 * smoothstep(0.6, 1.0, band)));
        });
    }
    // A ringed planet in the middle on the left; its ring is tilted towards the viewer.
    {
        const Vec3 c{-0.068, 0.030, -0.155};
        const Colour body{0.86, 0.80, 0.62}, shade{0.72, 0.62, 0.45};
        sphere(planets, c, 0.021, 36, 20, [&](double lat, double) { return mix(body, shade, 0.5 + 0.5 * std::sin(lat * 7)); });
        const double tx = 0.45, tz = 0.20; // tilts about x and z
        auto turn = [&](const Vec3& p) {
            const Vec3 q{p.x, p.y * std::cos(tx) - p.z * std::sin(tx), p.y * std::sin(tx) + p.z * std::cos(tx)};
            return Vec3{q.x * std::cos(tz) - q.y * std::sin(tz), q.x * std::sin(tz) + q.y * std::cos(tz), q.z};
        };
        const double radii[] = {0.027, 0.032, 0.0335, 0.040, 0.0415, 0.046};
        const Colour ringCol[] = {{0.85, 0.78, 0.62}, {0.70, 0.62, 0.50}, {0.92, 0.86, 0.72}, {0.78, 0.70, 0.56}, {0.88, 0.82, 0.68}};
        for (int b = 0; b + 1 < 6; ++b) {
            if (b == 2) continue; // the gap
            for (int i = 0; i < 64; ++i) {
                const double a0 = 2 * kPi * i / 64, a1 = 2 * kPi * (i + 1) / 64, r0 = radii[b], r1 = radii[b + 1];
                const Vec3 p0 = c + turn({r0 * std::cos(a0), 0, r0 * std::sin(a0)}), p1 = c + turn({r0 * std::cos(a1), 0, r0 * std::sin(a1)});
                const Vec3 p2 = c + turn({r1 * std::cos(a1), 0, r1 * std::sin(a1)}), p3 = c + turn({r1 * std::cos(a0), 0, r1 * std::sin(a0)});
                slab(planets, p0, p1, p2, p3, 0.0006, ringCol[b]);
            }
        }
    }
    // The small planet near the glass, low on the left: blue sea, green land, white poles.
    Mesh moon;
    {
        const double r = 0.016, y = -0.040;
        const Vec3 c{-0.090, y, f.front(y, r)};
        const Colour sea{0.16, 0.38, 0.72}, land{0.36, 0.62, 0.30}, desert{0.78, 0.68, 0.45}, ice{0.95, 0.97, 1.0};
        sphere(moon, c, r, 40, 24, [&](double lat, double lon) {
            const double n = noise(std::cos(lat) * std::cos(lon) * 2.2 + 5, std::sin(lat) * 2.2 + std::cos(lat) * std::sin(lon) * 2.2, s32 + 9);
            if (std::abs(lat) > 1.2) return ice;
            if (n < 0.52) return sea;
            return n > 0.72 ? desert : land;
        });
    }
    // The asteroid belt: from low at the front right to high at the back left.
    Mesh rocks;
    {
        const Colour greys[] = {{0.55, 0.52, 0.48}, {0.45, 0.42, 0.40}, {0.62, 0.57, 0.50}, {0.50, 0.46, 0.42}};
        const Vec3 from{0.125, -0.062, -0.02}, to{-0.12, 0.055, -0.31};
        int placed = 0;
        for (int attempt = 0; attempt < 2000 && placed < 140; ++attempt) {
            const double t = rng.next(), r = rng.range(0.0018, 0.0055) * (1.2 - 0.5 * t);
            Vec3 p = from + (to - from) * t + Vec3{rng.range(-0.018, 0.018), rng.range(-0.012, 0.012) + 0.02 * std::sin(t * kPi), rng.range(-0.02, 0.02)};
            if (p.x < f.xL + r + 0.004 || p.x > f.xR - r - 0.004 || p.y < f.yB + r + 0.004 || p.y > f.yT - r - 0.004 || p.z < f.zB + r + 0.004 ||
                p.z > f.front(p.y, r))
                continue;
            ball(rocks, p, r, rng.range(0.55, 0.9), greys[placed % 4], rng);
            ++placed;
        }
    }
    // A satellite near the glass, low on the right: a gold body and two blue solar panels.
    Mesh satellite;
    {
        const double y = -0.050, half = 0.006;
        const Vec3 c{0.070, y, f.front(y, 0.012) - 0.004};
        const Colour gold{0.92, 0.72, 0.30}, panel{0.20, 0.32, 0.62}, frame{0.75, 0.75, 0.78};
        const std::vector<Vec3> ring = {{c.x - half, 0, c.z - half}, {c.x + half, 0, c.z - half}, {c.x + half, 0, c.z + half}, {c.x - half, 0, c.z + half}};
        prism(satellite, ring, y - 0.008, y + 0.008, gold, scale(gold, 1.05), 1.0);
        satellite.litQuad({ring[0].x, y - 0.008, ring[0].z}, {ring[1].x, y - 0.008, ring[1].z}, {ring[2].x, y - 0.008, ring[2].z},
                          {ring[3].x, y - 0.008, ring[3].z}, scale(gold, 0.8), c); // the bottom, seen from below
        for (double side : {-1.0, 1.0}) {
            const double x0 = c.x + side * (half + 0.002), x1 = c.x + side * (half + 0.034);
            slab(satellite, {x0, y - 0.0005, c.z - 0.007}, {x1, y - 0.0005, c.z - 0.007}, {x1, y + 0.0005, c.z + 0.007}, {x0, y + 0.0005, c.z + 0.007}, 0.0012,
                 panel);
            cone(satellite, c.x + side * (half + 0.001), c.z, y - 0.0006, y + 0.0006, 0.0008, 0.0008, 6, frame);
        }
        cone(satellite, c.x, c.z, y + 0.008, y + 0.018, 0.0005, 0.0005, 6, frame); // the antenna
        cone(satellite, c.x, c.z, y + 0.018, y + 0.021, 0.0035, 0.0, 10, frame);
    }
    const size_t total = writePack(screens, out, id, title, tiltDeg, seed, "space",
                                   {{"box", &box}, {"planets", &planets}, {"moon", &moon}, {"rocks", &rocks}, {"satellite", &satellite}});
    std::cout << out.string() << ": space, " << total << " triangles, box " << (f.xR - f.xL) << " x " << (f.yT - f.yB) << " x " << depth
              << " m, lid tilted back " << tiltDeg << " degrees\n";
}

// ---- Aquarium: sand, rocks, seaweed, coral, fish and bubbles in water ------------------------
void buildAquarium(const madoverse::Screens& screens, const fs::path& out, uint64_t seed, double depth, double tiltDeg, const std::string& id,
                   const std::string& title) {
    const Frame f = frameOf(screens, depth, tiltDeg);
    Rng rng(seed);
    const uint32_t s32 = uint32_t(seed);
    Mesh box;
    paintBox(box, f, false, [&](const Vec3& p) {
        const double t = std::clamp((p.y - f.yB) / (f.yT - f.yB), 0.0, 1.0);
        const Colour bottom{0.06, 0.28, 0.44}, top{0.48, 0.80, 0.90}, surface{0.80, 0.95, 1.0};
        if (p.y > f.yT - 0.001) return mix(top, surface, 0.5 + 0.5 * noise(p.x * 60, p.z * 60, s32 + 3));
        const double caustic = 0.06 * (noise(p.x * 80 + p.z * 50, p.y * 80, s32 + 4) - 0.5);
        return scale(mix(bottom, top, t), (p.z < f.zB + 0.01 ? 0.92 : 1.0) + caustic);
    });
    // The sand: dunes and ripples over the floor.
    // At the glass the sand goes down to the screen's bottom edge (else the gap under it shows).
    const double glass = f.screenZ(f.yB);
    auto sandHeight = [&](double x, double z) {
        const double h = 0.006 * noise(x * 14 + 2, z * 14, s32 + 11) + 0.0035 * noise(x * 38, z * 38 + 7, s32 + 12) + 0.0006 * std::sin(x * 260 + 30 * z);
        return h * smoothstep(glass, glass - 0.05, z) - 0.001;
    };
    Mesh sand;
    {
        const double cell = 0.004, xL = f.xL - 0.002, xR = f.xR + 0.002, zB = f.zB - 0.002;
        const int nx = int(std::ceil((xR - xL) / cell)), nz = int(std::ceil((f.zBox - zB) / cell));
        const Colour light{0.92, 0.85, 0.66}, dark{0.80, 0.70, 0.50};
        auto at = [&](double x, double z) { return Vec3{x, f.yB + sandHeight(x, z), z}; };
        for (int j = 0; j < nz; ++j)
            for (int i = 0; i < nx; ++i) {
                const double x0 = xL + (xR - xL) * i / nx, x1 = xL + (xR - xL) * (i + 1) / nx, z0 = zB + (f.zBox - zB) * j / nz, z1 = zB + (f.zBox - zB) * (j + 1) / nz;
                const Colour col = scale(mix(dark, light, noise(x0 * 90, z0 * 90, s32 + 13)), 0.95 + 0.08 * hash2(i, j, 14));
                sand.lit(at(x0, z0), at(x0, z1), at(x1, z1), col, Vec3{x0, f.yB - 1, z0});
                sand.lit(at(x0, z0), at(x1, z1), at(x1, z0), col, Vec3{x0, f.yB - 1, z0});
            }
    }
    auto floorAt = [&](double x, double z) { return f.yB + sandHeight(x, z); };
    // Rocks: a few piles, one of them near the glass.
    Mesh rocks;
    {
        const Colour greys[] = {{0.50, 0.48, 0.46}, {0.40, 0.40, 0.42}, {0.58, 0.52, 0.46}};
        const Vec3 piles[] = {{-0.100, 0, -0.265}, {0.105, 0, -0.085}, {0.015, 0, -0.205}, {-0.120, 0, -0.045}};
        const double sizes[] = {0.030, 0.020, 0.022, 0.012};
        for (int k = 0; k < 4; ++k)
            for (int n = 0; n < 7; ++n) {
                const double r = sizes[k] * rng.range(0.4, 0.9);
                const double x = piles[k].x + rng.range(-1, 1) * sizes[k], z = piles[k].z + rng.range(-1, 1) * sizes[k] * 0.8;
                const double y = floorAt(x, z) + r * 0.35 + (n > 3 ? sizes[k] * 0.4 : 0);
                if (z > f.front(y, r)) continue;
                ball(rocks, {x, y, z}, r, rng.range(0.55, 0.8), greys[n % 3], rng);
            }
    }
    // Seaweed: ribbons swaying up from the sand, some right behind the glass.
    Mesh plants;
    {
        const Colour greens[] = {{0.20, 0.55, 0.28}, {0.30, 0.65, 0.30}, {0.16, 0.45, 0.30}, {0.45, 0.65, 0.25}};
        int placed = 0;
        for (int attempt = 0; attempt < 400 && placed < 22; ++attempt) {
            const bool nearGlass = placed < 7;
            const double x = rng.range(f.xL + 0.015, f.xR - 0.015);
            const double z = nearGlass ? rng.range(-0.06, -0.015) : rng.range(f.zB + 0.03, -0.07);
            const double y0 = floorAt(x, z) - 0.002;
            // Tall enough to fill the water, but behind the screen at every height.
            double height = rng.range(0.07, 0.15);
            while (height > 0.03 && z + 0.008 > f.front(y0 + height, 0.003)) height -= 0.005;
            if (height <= 0.03) continue;
            const double phase = rng.range(0, 2 * kPi), width = rng.range(0.004, 0.007), yaw = rng.range(0, kPi);
            const Vec3 across{std::cos(yaw) * width / 2, 0, std::sin(yaw) * width / 2};
            const int segments = 10;
            for (int k = 0; k < segments; ++k) {
                auto centre = [&](int i) {
                    const double t = double(i) / segments;
                    return Vec3{x + 0.008 * t * std::sin(phase + t * 4), y0 + height * t, z + 0.004 * t * std::cos(phase + t * 3)};
                };
                const double taper0 = 1 - 0.7 * double(k) / segments, taper1 = 1 - 0.7 * double(k + 1) / segments;
                const Vec3 a = centre(k), b = centre(k + 1);
                slab(plants, a - across * taper0, a + across * taper0, b + across * taper1, b - across * taper1, 0.0007,
                     scale(greens[placed % 4], 0.9 + 0.2 * double(k) / segments));
            }
            ++placed;
        }
        // Coral: branching pink and orange, and round brain coral.
        const Colour corals[] = {{0.95, 0.45, 0.50}, {0.98, 0.62, 0.30}, {0.70, 0.40, 0.75}, {0.95, 0.80, 0.40}};
        for (int k = 0; k < 9; ++k) {
            const double x = rng.range(f.xL + 0.02, f.xR - 0.02), z = rng.range(f.zB + 0.04, -0.05), y = floorAt(x, z);
            const Colour col = corals[k % 4];
            if (k % 3 == 0) {
                const double r = rng.range(0.008, 0.013);
                if (z + r < f.front(y + r, r)) ball(plants, {x, y + r * 0.4, z}, r, 0.7, col, rng);
                continue;
            }
            for (int b = 0; b < 5; ++b) {
                const double bx = x + rng.range(-0.008, 0.008), bz = z + rng.range(-0.006, 0.006), h = rng.range(0.012, 0.03);
                if (bz + 0.004 > f.front(y + h, 0.003)) continue;
                cone(plants, bx, bz, y - 0.001, y + h, 0.0022, 0.0009, 6, col);
                ball(plants, {bx, y + h, bz}, 0.0018, 1.0, scale(col, 1.08), rng);
            }
        }
    }
    // Fish at every depth, a few right behind the glass.
    Mesh fish;
    {
        struct Kind {
            Colour body, stripe;
            double length;
        };
        const Kind kinds[] = {{{0.98, 0.50, 0.12}, {0.98, 0.98, 0.95}, 0.022}, {{0.25, 0.45, 0.90}, {0.98, 0.85, 0.20}, 0.026},
                              {{0.85, 0.87, 0.90}, {0.55, 0.60, 0.70}, 0.030}, {{0.98, 0.85, 0.25}, {0.20, 0.20, 0.25}, 0.018}};
        int placed = 0;
        for (int attempt = 0; attempt < 600 && placed < 16; ++attempt) {
            const Kind& k = kinds[placed % 4];
            const double len = k.length * rng.range(0.85, 1.2), r = len * 0.6;
            const double x = rng.range(f.xL + r + 0.01, f.xR - r - 0.01), y = rng.range(f.yB + 0.03, f.yT - 0.02);
            const double z = placed < 4 ? f.front(y, r) - rng.range(0.0, 0.02) : rng.range(f.zB + r + 0.02, f.front(y, r));
            if (z > f.front(y, r) || z < f.zB + r) continue;
            const double yaw = rng.range(-0.6, 0.6) + (rng.next() < 0.5 ? 0 : kPi);
            const Vec3 ahead{std::cos(yaw), 0, std::sin(yaw)}, side{-std::sin(yaw), 0, std::cos(yaw)};
            const Vec3 c{x, y, z};
            ellipsoid(fish, c, ahead * (len / 2), {0, len * 0.30, 0}, side * (len * 0.16), 14, 9, [&](double lat, double lon) {
                const double along = std::cos(lon); // +1 at the head
                const bool stripe = std::abs(std::sin(along * 5.5)) < 0.25;
                return stripe ? k.stripe : scale(k.body, lat > 0 ? 1.0 : 0.85);
            });
            // The tail fin and an eye on each side.
            const Vec3 t0 = c - ahead * (len * 0.45), t1 = c - ahead * (len * 0.78) + Vec3{0, len * 0.22, 0}, t2 = c - ahead * (len * 0.78) - Vec3{0, len * 0.22, 0};
            fin(fish, t0, t1, t2, 0.0006, k.body);
            for (double s : {-1.0, 1.0}) ball(fish, c + ahead * (len * 0.3) + side * (s * len * 0.14) + Vec3{0, len * 0.06, 0}, len * 0.045, 1.0, {0.05, 0.05, 0.08}, rng);
            ++placed;
        }
        // Bubbles rising from the pile at the back.
        for (int b = 0; b < 26; ++b) {
            const double t = double(b) / 26, y = f.yB + 0.03 + t * (f.yT - f.yB - 0.04);
            ball(fish, {-0.092 + 0.006 * std::sin(b * 1.7), y, -0.255 + 0.004 * std::cos(b * 2.3)}, 0.0012 + 0.002 * t, 1.0, {0.85, 0.95, 1.0}, rng);
        }
    }
    const size_t total = writePack(screens, out, id, title, tiltDeg, seed, "aquarium",
                                   {{"box", &box}, {"sand", &sand}, {"rocks", &rocks}, {"plants", &plants}, {"fish", &fish}});
    std::cout << out.string() << ": aquarium, " << total << " triangles, box " << (f.xR - f.xL) << " x " << (f.yT - f.yB) << " x " << depth
              << " m, lid tilted back " << tiltDeg << " degrees\n";
}

} // namespace

int main(int argc, char** argv) {
    std::string screensPath, output, library, id, title, kind = "island";
    uint64_t seed = 7;
    double depth = 0.34, tilt = 0, islandDepth = 0.10;
    try {
        for (int i = 1; i < argc; ++i) {
            const std::string key = argv[i];
            if (key == "--help" || key == "-h") {
                std::cout << "usage: madoverse-make-miniature --screens SCREENS (--output DIR | --library DIR) [--kind island|space|aquarium] [--tilt-deg T] [--seed N] [--depth-m D] [--island-z Z] [--id ID] [--title T]\n";
                return 0;
            }
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + key);
            const std::string value = argv[++i];
            if (key == "--screens") screensPath = value;
            else if (key == "--output") output = value;
            else if (key == "--library") library = value;
            else if (key == "--seed") seed = std::stoull(value);
            else if (key == "--depth-m") depth = std::stod(value);
            else if (key == "--tilt-deg") tilt = std::stod(value);
            else if (key == "--kind") kind = value;
            else if (key == "--island-z") islandDepth = std::stod(value);
            else if (key == "--id") id = value;
            else if (key == "--title") title = value;
            else throw std::runtime_error("unknown option " + key);
        }
        if (screensPath.empty() || output.empty() == library.empty())
            throw std::runtime_error("usage: madoverse-make-miniature --screens SCREENS (--output DIR | --library DIR) [--kind island|space|aquarium] [--tilt-deg T] [--seed N] [--depth-m D] [--island-z Z] [--id ID] [--title T]");
        if (!(depth >= 0.15 && depth <= 1.0)) throw std::runtime_error("--depth-m must be 0.15..1.0");
        if (!(tilt >= -10 && tilt <= 45)) throw std::runtime_error("--tilt-deg must be -10..45");
        if (kind != "island" && kind != "space" && kind != "aquarium") throw std::runtime_error("--kind must be island, space or aquarium");
        if (!(islandDepth >= 0.06 && islandDepth <= depth - 0.08)) throw std::runtime_error("--island-z must be 0.06..depth-0.08 m");
        if (id.empty()) id = "miniature_" + kind;
        if (title.empty()) {
            std::ostringstream o;
            o << (kind == "island" ? "ミニチュアの島の町" : kind == "space" ? "ミニチュアの宇宙" : "ミニチュアの水槽") << "（画面の傾き" << tilt << "°）";
            title = o.str();
        }
        const fs::path out = output.empty() ? fs::path(library) / id / "1" : fs::path(output);
        const madoverse::Screens screens = madoverse::loadScreens(screensPath);
        if (kind == "island") build(screens, fs::absolute(out), seed, depth, tilt, id, title, islandDepth);
        else if (kind == "space") buildSpace(screens, fs::absolute(out), seed, depth, tilt, id, title);
        else buildAquarium(screens, fs::absolute(out), seed, depth, tilt, id, title);
    } catch (const std::exception& e) {
        std::cerr << "madoverse-make-miniature: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
