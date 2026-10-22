#pragma once

// Procedural low-poly meshes with baked light, for the generators of authored packs. The renderer
// has no lighting (SPEC 12.4), so sun, sky and contact shade are baked into vertex colours.
//
// Copied from the private helpers of src/madoverse/miniature_main.cpp (Rng, value noise, Colour,
// the lit triangle oriented away from an inside point, prism, cone, ball) for the stereo-mode island
// (madoverse-make-island, M15) while M13 rewrites that file in parallel (2026-10-23). The copy bakes
// the light after the geometry is complete (so shadows can see every occluder) instead of per
// triangle. After M13 is merged, madoverse-make-miniature should use this file instead of its own
// copies (docs/madoverse/stereo-island.md, "after M13").
#include "madoverse/pack.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <vector>

namespace madoverse::procedural {

constexpr double kPi = 3.14159265358979323846;

struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 1) {}
    double next(); // splitmix64 -> [0, 1)
    double range(double a, double b) { return a + (b - a) * next(); }
    int index(int n) { return std::min(n - 1, int(next() * n)); }
};

// Value noise in [0, 1]: hashed lattice, smooth interpolation. 2D, 3D and fractal sums.
double hash2(int x, int y, uint32_t seed);
double noise(double x, double y, uint32_t seed);
double noise3(const Vec3& p, uint32_t seed);
double fbm(double x, double y, uint32_t seed, int octaves);
double smoothstep(double e0, double e1, double x);

struct Colour {
    double r = 0, g = 0, b = 0; // sRGB 0..1 (or a multiplier of one)
};
Colour mix(const Colour& a, const Colour& b, double t);
Colour scale(const Colour& c, double k);
Colour multiply(const Colour& a, const Colour& b);
Colour add(const Colour& a, const Colour& b);
double srgbToLinear(double c);
double linearToSrgb(double c);

// A flat-shaded triangle: counter-clockwise seen from outside, with its own albedo.
struct Triangle {
    Vec3 a, b, c;
    Colour albedo;
    Vec3 normal() const; // outward unit normal
    Vec3 centre() const { return (a + b + c) / 3.0; }
};

// The light baked into a triangle: shade(centre, outward unit normal, albedo) -> sRGB colour.
using Shader = std::function<Colour(const Vec3& centre, const Vec3& normal, const Colour& albedo)>;

class BakedMesh {
public:
    // The triangle is turned to face away from `inside` (a point inside the closed shape it belongs
    // to), so a shape's winding never has to be worked out by hand.
    void lit(Vec3 a, Vec3 b, Vec3 c, const Colour& albedo, const Vec3& inside);
    void litQuad(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, const Colour& albedo, const Vec3& inside);
    void append(const BakedMesh& other);
    const std::vector<Triangle>& triangles() const { return triangles_; }
    bool empty() const { return triangles_.empty(); }
    // Flat colours, linear RGBA, three vertices per triangle (MeshData for writeGlb).
    MeshData bake(const Shader& shade) const;
    // Geometry only (colours of the albedo), for the checks of the generator.
    MeshData geometry() const;

private:
    std::vector<Triangle> triangles_;
};

// A prism: polygon `ring` (around its centroid) from y0 to y1, the sides and the top; the bottom
// is closed only when asked (it usually stands in something).
void prism(BakedMesh& m, const std::vector<Vec3>& ring, double y0, double y1, const Colour& side, const Colour& top, bool bottom = false);
// A closed cone (or frustum with rTop > 0) of n sides around a vertical axis.
void cone(BakedMesh& m, double cx, double cz, double y0, double y1, double r0, double rTop, int n, const Colour& colour, double phase = 0);
// An icosphere (subdivided `levels` times) with radii (rx, ry, rz) around c; displace(unit direction)
// scales the radius, colour(unit direction, point) gives each facet's albedo.
void icosphere(BakedMesh& m, const Vec3& c, const Vec3& radii, int levels, const std::function<double(const Vec3&)>& displace,
               const std::function<Colour(const Vec3& direction, const Vec3& point)>& colour);
// A closed slab over the quad a b c d (thickness t along its normal): seen from both sides.
void slab(BakedMesh& m, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, double t, const Colour& colour);
// A closed box between two corners (axis-aligned).
void box(BakedMesh& m, const Vec3& lo, const Vec3& hi, const Colour& colour);

} // namespace madoverse::procedural
