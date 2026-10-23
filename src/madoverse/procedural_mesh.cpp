// Procedural low-poly meshes with baked light (include/madoverse/procedural_mesh.hpp), shared by
// madoverse-make-miniature and madoverse-make-island.
#include "madoverse/procedural_mesh.hpp"

#include <array>
#include <cmath>
#include <map>
#include <utility>

namespace madoverse::procedural {

double Rng::next() {
    uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return double((z ^ (z >> 31)) >> 11) * 0x1.0p-53;
}

double hash2(int x, int y, uint32_t seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return double((h ^ (h >> 16)) & 0xFFFFFF) / double(0xFFFFFF);
}

namespace {
double hash3(int x, int y, int z, uint32_t seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + uint32_t(z) * 3266489917u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return double((h ^ (h >> 16)) & 0xFFFFFF) / double(0xFFFFFF);
}
double fade(double t) { return t * t * (3 - 2 * t); }
} // namespace

double noise(double x, double y, uint32_t seed) {
    const int xi = int(std::floor(x)), yi = int(std::floor(y));
    const double u = fade(x - xi), v = fade(y - yi);
    const double a = hash2(xi, yi, seed), b = hash2(xi + 1, yi, seed), c = hash2(xi, yi + 1, seed), d = hash2(xi + 1, yi + 1, seed);
    return (a * (1 - u) + b * u) * (1 - v) + (c * (1 - u) + d * u) * v;
}

double noise3(const Vec3& p, uint32_t seed) {
    const int xi = int(std::floor(p.x)), yi = int(std::floor(p.y)), zi = int(std::floor(p.z));
    const double u = fade(p.x - xi), v = fade(p.y - yi), w = fade(p.z - zi);
    double layer[2];
    for (int k = 0; k < 2; ++k) {
        const double a = hash3(xi, yi, zi + k, seed), b = hash3(xi + 1, yi, zi + k, seed);
        const double c = hash3(xi, yi + 1, zi + k, seed), d = hash3(xi + 1, yi + 1, zi + k, seed);
        layer[k] = (a * (1 - u) + b * u) * (1 - v) + (c * (1 - u) + d * u) * v;
    }
    return layer[0] * (1 - w) + layer[1] * w;
}

double fbm(double x, double y, uint32_t seed, int octaves) {
    double sum = 0, amplitude = 0.5, norm = 0;
    for (int k = 0; k < octaves; ++k) {
        sum += amplitude * noise(x, y, seed + uint32_t(k) * 101u);
        norm += amplitude;
        x = x * 2.03 + 17.1;
        y = y * 2.03 + 5.7;
        amplitude *= 0.5;
    }
    return sum / norm;
}

double smoothstep(double e0, double e1, double x) {
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

Colour mix(const Colour& a, const Colour& b, double t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
Colour scale(const Colour& c, double k) { return {c.r * k, c.g * k, c.b * k}; }
Colour multiply(const Colour& a, const Colour& b) { return {a.r * b.r, a.g * b.g, a.b * b.b}; }
Colour add(const Colour& a, const Colour& b) { return {a.r + b.r, a.g + b.g, a.b + b.b}; }
double srgbToLinear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
double linearToSrgb(double c) { return c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - 0.055; }

void BakedMesh::lit(Vec3 a, Vec3 b, Vec3 c, const Colour& albedo, const Vec3& inside, double contact) {
    Vec3 n = portal::cross(b - a, c - a);
    if (!(portal::length(n) > 1e-10)) return; // degenerate: nothing to see
    // The normal of the vertices as given, turned with them: with fused multiply-add the cross
    // product of the turned vertices can differ in the last bit, and the miniatures were baked so.
    if (portal::dot(n, (a + b + c) / 3.0 - inside) < 0) {
        std::swap(b, c);
        n = -n;
    }
    Triangle t;
    t.a = a, t.b = b, t.c = c;
    t.albedo = albedo;
    t.normal = portal::normalized(n);
    t.contact = contact;
    triangles_.push_back(t);
}

void BakedMesh::litQuad(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, const Colour& albedo, const Vec3& inside, double contact) {
    lit(a, b, c, albedo, inside, contact);
    lit(a, c, d, albedo, inside, contact);
}

void BakedMesh::painted(const Vec3& a, const Vec3& b, const Vec3& c, const Colour& ca, const Colour& cb, const Colour& cc) {
    Triangle t;
    t.a = a, t.b = b, t.c = c;
    t.painted = true;
    t.ca = ca, t.cb = cb, t.cc = cc;
    triangles_.push_back(t);
}

void BakedMesh::append(const BakedMesh& other) { triangles_.insert(triangles_.end(), other.triangles_.begin(), other.triangles_.end()); }

MeshData BakedMesh::bake(const Shader& shade) const {
    MeshData out;
    out.positions.reserve(triangles_.size() * 9);
    out.colours.reserve(triangles_.size() * 12);
    out.indices.reserve(triangles_.size() * 3);
    auto vertex = [&](const Vec3& p, const Colour& c) {
        out.positions.insert(out.positions.end(), {float(p.x), float(p.y), float(p.z)});
        out.colours.insert(out.colours.end(), {float(std::min(1.0, srgbToLinear(std::clamp(c.r, 0.0, 1.0)))), float(std::min(1.0, srgbToLinear(std::clamp(c.g, 0.0, 1.0)))),
                                               float(std::min(1.0, srgbToLinear(std::clamp(c.b, 0.0, 1.0)))), 1.0f});
        out.indices.push_back(uint32_t(out.indices.size()));
    };
    for (const Triangle& t : triangles_) {
        if (t.painted) {
            vertex(t.a, t.ca);
            vertex(t.b, t.cb);
            vertex(t.c, t.cc);
            continue;
        }
        const Colour c = shade ? shade(t) : t.albedo;
        for (const Vec3* p : {&t.a, &t.b, &t.c}) vertex(*p, c);
    }
    return out;
}

MeshData BakedMesh::geometry() const { return bake(nullptr); }

void prism(BakedMesh& m, const std::vector<Vec3>& ring, double y0, double y1, const Colour& side, const Colour& top, double sideContact) {
    Vec3 centre;
    for (const auto& p : ring) centre = centre + p;
    centre = centre / double(ring.size());
    const Vec3 inside{centre.x, (y0 + y1) / 2, centre.z};
    for (size_t i = 0; i < ring.size(); ++i) {
        const Vec3& p = ring[i];
        const Vec3& q = ring[(i + 1) % ring.size()];
        m.litQuad({p.x, y0, p.z}, {q.x, y0, q.z}, {q.x, y1, q.z}, {p.x, y1, p.z}, side, inside, sideContact);
        m.lit({centre.x, y1, centre.z}, {p.x, y1, p.z}, {q.x, y1, q.z}, top, inside);
    }
}

void cone(BakedMesh& m, double cx, double cz, double y0, double y1, double r0, double rTop, int n, const Colour& colour, double phase) {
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

void ball(BakedMesh& m, const Vec3& c, double r, double squash, const Colour& colour, Rng& rng) {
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

void icosphere(BakedMesh& m, const Vec3& c, const Vec3& radii, int levels, const std::function<double(const Vec3&)>& displace,
               const std::function<Colour(const Vec3& direction, const Vec3& point)>& colour) {
    const double t = (1 + std::sqrt(5.0)) / 2;
    std::vector<Vec3> v = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t}, {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    for (auto& p : v) p = portal::normalized(p);
    std::vector<std::array<int, 3>> faces = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                                             {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
    for (int level = 0; level < levels; ++level) {
        std::map<std::pair<int, int>, int> middle;
        auto mid = [&](int a, int b) {
            const auto key = std::make_pair(std::min(a, b), std::max(a, b));
            const auto found = middle.find(key);
            if (found != middle.end()) return found->second;
            v.push_back(portal::normalized(v[size_t(a)] + v[size_t(b)]));
            return middle[key] = int(v.size() - 1);
        };
        std::vector<std::array<int, 3>> next;
        for (const auto& f : faces) {
            const int ab = mid(f[0], f[1]), bc = mid(f[1], f[2]), ca = mid(f[2], f[0]);
            next.push_back({f[0], ab, ca});
            next.push_back({f[1], bc, ab});
            next.push_back({f[2], ca, bc});
            next.push_back({ab, bc, ca});
        }
        faces = std::move(next);
    }
    std::vector<Vec3> p(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        const double k = displace ? displace(v[i]) : 1.0;
        p[i] = c + Vec3{v[i].x * radii.x * k, v[i].y * radii.y * k, v[i].z * radii.z * k};
    }
    for (const auto& f : faces) {
        const Vec3 direction = portal::normalized(v[size_t(f[0])] + v[size_t(f[1])] + v[size_t(f[2])]);
        const Vec3& a = p[size_t(f[0])];
        const Vec3& b = p[size_t(f[1])];
        const Vec3& d = p[size_t(f[2])];
        m.lit(a, b, d, colour(direction, (a + b + d) / 3.0), c);
    }
}

void slab(BakedMesh& m, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, double t, const Colour& colour) {
    const Vec3 n = portal::normalized(portal::cross(b - a, d - a)) * (t / 2), inside = (a + b + c + d) / 4.0;
    const Vec3 A = a + n, B = b + n, C = c + n, D = d + n, a2 = a - n, b2 = b - n, c2 = c - n, d2 = d - n;
    m.litQuad(A, B, C, D, colour, inside);
    m.litQuad(a2, b2, c2, d2, colour, inside);
    m.litQuad(A, B, b2, a2, colour, inside);
    m.litQuad(B, C, c2, b2, colour, inside);
    m.litQuad(C, D, d2, c2, colour, inside);
    m.litQuad(D, A, a2, d2, colour, inside);
}

void box(BakedMesh& m, const Vec3& lo, const Vec3& hi, const Colour& colour) {
    const Vec3 inside = (lo + hi) / 2.0;
    const Vec3 p[8] = {{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, hi.y, lo.z},
                       {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}};
    const int f[6][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 5, 4}, {3, 2, 6, 7}, {0, 3, 7, 4}, {1, 2, 6, 5}};
    for (const auto& q : f) m.litQuad(p[q[0]], p[q[1]], p[q[2]], p[q[3]], colour, inside);
}

} // namespace madoverse::procedural
