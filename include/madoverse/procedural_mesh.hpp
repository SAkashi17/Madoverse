#pragma once

// Procedural low-poly meshes with baked light, shared by the generators of authored packs
// (madoverse-make-miniature, madoverse-make-island). The renderer has no lighting (SPEC 12.4), so sun,
// sky and contact shade are baked into vertex colours: a BakedMesh keeps its triangles (each turned to
// face away from a point inside its shape, with its albedo) and is baked once the geometry is complete,
// with the generator's own light (so shadows can see every occluder).
#include "madoverse/colour.hpp"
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
using madoverse::linearToSrgb; // colour.hpp
using madoverse::srgbToLinear;

// A flat-shaded triangle, counter-clockwise seen from outside, with its own albedo; or a painted one
// (unlit, a colour per vertex, counter-clockwise seen from the front).
struct Triangle {
    Vec3 a, b, c;
    Colour albedo;
    Vec3 normal;         // outward unit normal (lit triangles)
    double contact = 1;  // the contact shade given with it (1: none), for a light that uses it
    bool painted = false;
    Colour ca, cb, cc;   // painted: the colours of a, b and c
    Vec3 centre() const { return (a + b + c) / 3.0; }
};

// The light baked into a lit triangle -> sRGB colour.
using Shader = std::function<Colour(const Triangle&)>;

class BakedMesh {
public:
    // The triangle is turned to face away from `inside` (a point inside the closed shape it belongs
    // to), so a shape's winding never has to be worked out by hand. Degenerate ones are left out.
    void lit(Vec3 a, Vec3 b, Vec3 c, const Colour& albedo, const Vec3& inside, double contact = 1.0);
    void litQuad(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, const Colour& albedo, const Vec3& inside, double contact = 1.0);
    // Unlit, a colour per vertex (a painted sky), counter-clockwise seen from the front.
    void painted(const Vec3& a, const Vec3& b, const Vec3& c, const Colour& ca, const Colour& cb, const Colour& cc);
    void append(const BakedMesh& other);
    const std::vector<Triangle>& triangles() const { return triangles_; }
    bool empty() const { return triangles_.empty(); }
    // Linear RGBA, three vertices per triangle (MeshData for writeGlb): the lit triangles flat in the
    // colour of shade, the painted ones in their own colours.
    MeshData bake(const Shader& shade) const;
    // Geometry only (lit triangles in their albedo), for the checks of the generator.
    MeshData geometry() const;

private:
    std::vector<Triangle> triangles_;
};

// A prism: polygon `ring` (around its centroid) from y0 to y1, the sides (with the contact shade
// sideContact) and the top. The bottom is left open (it stands on or in something).
void prism(BakedMesh& m, const std::vector<Vec3>& ring, double y0, double y1, const Colour& side, const Colour& top, double sideContact = 1.0);
// A closed cone (or frustum with rTop > 0) of n sides around a vertical axis.
void cone(BakedMesh& m, double cx, double cz, double y0, double y1, double r0, double rTop, int n, const Colour& colour, double phase = 0);
// A low-poly ball around c: an icosahedron of radius r, each vertex 0.88..1.12 of it (rng), flattened
// by `squash` in y.
void ball(BakedMesh& m, const Vec3& c, double r, double squash, const Colour& colour, Rng& rng);
// An icosphere (subdivided `levels` times) with radii (rx, ry, rz) around c; displace(unit direction)
// scales the radius, colour(unit direction, point) gives each facet's albedo.
void icosphere(BakedMesh& m, const Vec3& c, const Vec3& radii, int levels, const std::function<double(const Vec3&)>& displace,
               const std::function<Colour(const Vec3& direction, const Vec3& point)>& colour);
// A closed slab over the quad a b c d (thickness t along its normal): seen from both sides.
void slab(BakedMesh& m, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, double t, const Colour& colour);
// A closed box between two corners (axis-aligned).
void box(BakedMesh& m, const Vec3& lo, const Vec3& hi, const Colour& colour);

} // namespace madoverse::procedural
