#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace portal {

struct Vec3 {
    double x=0, y=0, z=0;
    Vec3 operator+(const Vec3& p) const { return {x+p.x,y+p.y,z+p.z}; }
    Vec3 operator-(const Vec3& p) const { return {x-p.x,y-p.y,z-p.z}; }
    Vec3 operator-() const { return {-x,-y,-z}; }
    Vec3 operator*(double s) const { return {x*s,y*s,z*s}; }
    Vec3 operator/(double s) const { return {x/s,y/s,z/s}; }
};
inline Vec3 operator*(double s,const Vec3& v) { return v*s; }
double dot(const Vec3&,const Vec3&);
Vec3 cross(const Vec3&,const Vec3&);
double length(const Vec3&);
Vec3 normalized(const Vec3&);
bool finite(const Vec3&);

// Column-major, column vectors, directly compatible with glUniformMatrix4fv(..., GL_FALSE, ...).
struct Mat4 {
    std::array<double,16> m{};
    static Mat4 identity();
    std::array<double,4> apply(const std::array<double,4>& p) const;
    Mat4 operator*(const Mat4& other) const;
};

struct Surface {
    std::string id;
    Vec3 a,b,c; // Active image bottom-left, bottom-right, top-left, in world metres.
    int outputWidth=960, outputHeight=640, internalWidth=480, internalHeight=320;
    bool enabled=true;
    uint64_t revision=1;
};
struct Adjacency {
    std::string surfaceA,edgeA,surfaceB,edgeB;
    bool reverse=false;
    double gapM=0;
};
struct Layout {
    std::vector<Surface> surfaces;
    Vec3 referenceEye{0,0,0.8};
    double minEyeDistance=0.05;
    std::string calibrationStatus="sample",worldAnchor="initial_A_center_fixed";
    uint64_t revision=1;
    std::vector<Adjacency> adjacency;
    int schemaVersion=1;
    size_t maxSurfaceCount=8;
    std::string qualityPolicy="fixed_per_surface";
    double internalScale=0.5,minInternalScale=0.05;
    int minInternalDimension=8;
    uint64_t totalInternalPixelBudget=307200,maxGpuBytes=512ull*1024*1024;
};
struct ResourceEstimate {
    uint64_t outputPixels=0,internalPixels=0,gpuBytes=0;
    double scale=0;
};
// Throws std::runtime_error with a diagnostic. Validation does not mutate geometry.
void validateSurface(const Surface&);
void validateLayout(const Layout&);
ResourceEstimate resolveQuality(Layout&);
ResourceEstimate estimateResources(const Layout&);
Layout loadLayout(const std::string& path); // config.cpp; OpenCV JSON parser only.
void saveLayout(const Layout&,const std::string& path); // atomic same-directory rename.
void writeFileAtomically(const std::string& path,const std::string& data); // fsync + same-directory rename.

struct Projection {
    Mat4 view,projection,vp;
    bool valid=false;
    double distance=0;
    std::string reason;
};
Projection makeProjection(const Surface&,const Vec3& eye,double minDistance=0.05,
                          double nearPlane=0.01,double farPlane=100.0);
Vec3 primaryDirection(const Surface&,const Vec3& eye,double u,double v);

// Apply only at a render-cycle boundary. Resource preparation may reject without replacing current().
class SurfaceRegistry {
public:
    explicit SurfaceRegistry(Layout initial);
    const Layout& current() const { return layout_; }
    const Surface* find(const std::string& id) const;
    void replace(Layout candidate,const std::function<void(const Layout&)>& prepareResources={});
private:
    Layout layout_;
};

} // namespace portal
