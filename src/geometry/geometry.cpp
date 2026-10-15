#include "portal/geometry.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace portal {
namespace {
constexpr double epsilon=1e-10;
void require(bool condition,const std::string& reason) { if(!condition) throw std::runtime_error(reason); }
bool equal(const Vec3& a,const Vec3& b) { return a.x==b.x&&a.y==b.y&&a.z==b.z; }
bool equalSurface(const Surface& a,const Surface& b) {
    return a.id==b.id&&equal(a.a,b.a)&&equal(a.b,b.b)&&equal(a.c,b.c)&&
           a.outputWidth==b.outputWidth&&a.outputHeight==b.outputHeight&&
           a.internalWidth==b.internalWidth&&a.internalHeight==b.internalHeight&&a.enabled==b.enabled;
}
bool validId(const std::string& id) {
    return !id.empty()&&id.size()<=64&&std::all_of(id.begin(),id.end(),[](unsigned char c) {
        return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.';
    })&&id!="."&&id!="..";
}
bool validEdge(const std::string& s) { return s=="left"||s=="right"||s=="top"||s=="bottom"; }
uint64_t pixelCount(const Layout& layout,double scale) {
    uint64_t result=0;
    for(const auto& s:layout.surfaces) if(s.enabled)
        result+=static_cast<uint64_t>(std::max(1,static_cast<int>(std::lround(s.outputWidth*scale))))*
                std::max(1,static_cast<int>(std::lround(s.outputHeight*scale)));
    return result;
}
}

double dot(const Vec3& a,const Vec3& b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Vec3 cross(const Vec3& a,const Vec3& b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
double length(const Vec3& p) { return std::sqrt(dot(p,p)); }
bool finite(const Vec3& p) { return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z); }
Vec3 normalized(const Vec3& p) {
    const double n=length(p);
    require(finite(p)&&std::isfinite(n)&&n>epsilon,"Cannot normalize a nonfinite or zero vector");
    return p/n;
}
Mat4 Mat4::identity() { Mat4 r; r.m[0]=r.m[5]=r.m[10]=r.m[15]=1; return r; }
std::array<double,4> Mat4::apply(const std::array<double,4>& p) const {
    std::array<double,4> r{};
    for(int row=0;row<4;++row) for(int col=0;col<4;++col) r[row]+=m[col*4+row]*p[col];
    return r;
}
Mat4 Mat4::operator*(const Mat4& b) const {
    Mat4 r;
    for(int row=0;row<4;++row) for(int col=0;col<4;++col) for(int k=0;k<4;++k)
        r.m[col*4+row]+=m[k*4+row]*b.m[col*4+k];
    return r;
}

void validateSurface(const Surface& s) {
    require(validId(s.id),"Surface ID must be 1..64 URL-safe letters, digits, '.', '_' or '-'");
    require(finite(s.a)&&finite(s.b)&&finite(s.c),"Surface "+s.id+": nonfinite corner");
    const Vec3 r=s.b-s.a,u=s.c-s.a;
    const double width=length(r),height=length(u);
    require(std::isfinite(width)&&std::isfinite(height)&&width>1e-6&&height>1e-6,
            "Surface "+s.id+": zero or invalid physical edge");
    require(std::abs(dot(r/width,u/height))<=1e-5,"Surface "+s.id+": edges must be perpendicular");
    require(s.outputWidth>0&&s.outputHeight>0&&s.outputWidth<=16384&&s.outputHeight<=16384,
            "Surface "+s.id+": output dimensions must be 1..16384");
    require(s.internalWidth>0&&s.internalHeight>0&&s.internalWidth<=s.outputWidth&&s.internalHeight<=s.outputHeight,
            "Surface "+s.id+": invalid internal dimensions");
}
void validateLayout(const Layout& l) {
    require(l.schemaVersion==1,"Unsupported layout schema_version");
    require(l.maxSurfaceCount>0&&l.maxSurfaceCount<=64,"max_surface_count must be 1..64");
    require(!l.surfaces.empty()&&l.surfaces.size()<=l.maxSurfaceCount,"Surface count exceeds max_surface_count or is empty");
    require(finite(l.referenceEye),"reference_eye_world_m must be finite");
    require(std::isfinite(l.minEyeDistance)&&l.minEyeDistance>0,"min_eye_distance_m must be positive");
    require(l.calibrationStatus=="sample"||l.calibrationStatus=="approximate"||l.calibrationStatus=="calibrated",
            "calibration_status must be sample, approximate or calibrated");
    require(!l.worldAnchor.empty(),"world_anchor must remain explicitly defined");
    require(l.qualityPolicy=="fixed_per_surface"||l.qualityPolicy=="fixed_total_pixels","Unsupported quality policy");
    require(std::isfinite(l.internalScale)&&l.internalScale>0&&l.internalScale<=1,"internal_scale must be in (0,1]");
    require(std::isfinite(l.minInternalScale)&&l.minInternalScale>0&&l.minInternalScale<=1,"min_internal_scale must be in (0,1]");
    require(l.minInternalDimension>0&&l.totalInternalPixelBudget>0&&l.maxGpuBytes>0,"Quality and GPU budgets must be positive");
    std::set<std::string> ids;
    for(const auto& s:l.surfaces) {
        validateSurface(s);
        require(ids.insert(s.id).second,"Duplicate surface ID: "+s.id);
        // Corner order defines the physical normal. Keep it unchanged: the common eye can
        // legitimately be behind one face while other faces remain renderable (SPEC 5.2).
        // The signed eye distance belongs to makeProjection's per-face runtime decision.
    }
    std::set<std::array<std::string,4>> seams;
    for(const auto& a:l.adjacency) {
        require(ids.count(a.surfaceA)&&ids.count(a.surfaceB),"Adjacency refers to a missing surface ID");
        require(a.surfaceA!=a.surfaceB,"Adjacency cannot join a surface to itself");
        require(validEdge(a.edgeA)&&validEdge(a.edgeB),"Adjacency edge must be left/right/top/bottom");
        require(std::isfinite(a.gapM)&&a.gapM>=0,"Adjacency gap must be finite and nonnegative");
        std::array<std::string,4> key{a.surfaceA,a.edgeA,a.surfaceB,a.edgeB};
        std::array<std::string,4> inverse{a.surfaceB,a.edgeB,a.surfaceA,a.edgeA};
        require(!seams.count(key)&&!seams.count(inverse),"Duplicate adjacency");
        seams.insert(key);
    }
}
ResourceEstimate estimateResources(const Layout& l) {
    ResourceEstimate e;
    for(const auto& s:l.surfaces) if(s.enabled) {
        e.outputPixels+=static_cast<uint64_t>(s.outputWidth)*s.outputHeight;
        e.internalPixels+=static_cast<uint64_t>(s.internalWidth)*s.internalHeight;
    }
    // Conservative application allocation allowance: float histories/G-buffers plus three PBOs and output.
    // Driver-private memory and shared-GPU total usage are not included.
    e.gpuBytes=e.internalPixels*320+e.outputPixels*16;
    return e;
}
ResourceEstimate resolveQuality(Layout& l) {
    // Validate before lround or integer conversion so malformed values cannot overflow.
    validateLayout(l);
    uint64_t output=0;
    for(const auto& s:l.surfaces) if(s.enabled) output+=static_cast<uint64_t>(s.outputWidth)*s.outputHeight;
    double scale=l.internalScale;
    if(l.qualityPolicy=="fixed_total_pixels"&&output>0) {
        scale=std::min(1.0,std::sqrt(static_cast<double>(l.totalInternalPixelBudget)/output));
        if(pixelCount(l,scale)>l.totalInternalPixelBudget) {
            // Rounding can exceed the nominal square-root budget. Find the largest safe common scale.
            double lo=0,hi=scale;
            for(int i=0;i<64;++i) {
                const double mid=(lo+hi)/2;
                if(pixelCount(l,mid)<=l.totalInternalPixelBudget) lo=mid; else hi=mid;
            }
            scale=lo;
        }
    }
    require(scale>=l.minInternalScale,"Pixel budget requires a scale below min_internal_scale");
    for(auto& s:l.surfaces) {
        s.internalWidth=std::max(1,static_cast<int>(std::lround(s.outputWidth*scale)));
        s.internalHeight=std::max(1,static_cast<int>(std::lround(s.outputHeight*scale)));
        require(!s.enabled||(s.internalWidth>=l.minInternalDimension&&s.internalHeight>=l.minInternalDimension),
                "Surface "+s.id+": pixel budget violates min_internal_dimension");
    }
    auto e=estimateResources(l);
    e.scale=scale;
    require(l.qualityPolicy!="fixed_total_pixels"||e.internalPixels<=l.totalInternalPixelBudget,
            "Rounded internal resolution exceeds pixel budget");
    require(e.gpuBytes<=l.maxGpuBytes,"Estimated application GPU allocation exceeds max_gpu_bytes");
    return e;
}

Projection makeProjection(const Surface& s,const Vec3& eye,double minDistance,double nearPlane,double farPlane) {
    Projection out;
    try {
        validateSurface(s);
        require(finite(eye),"Eye must be finite");
        require(std::isfinite(minDistance)&&minDistance>0,"Minimum eye distance must be positive");
        require(std::isfinite(nearPlane)&&std::isfinite(farPlane)&&nearPlane>0&&farPlane>nearPlane,"Invalid clip planes");
        require(s.enabled,"Surface disabled");
        const Vec3 r=normalized(s.b-s.a),u=normalized(s.c-s.a),n=normalized(cross(r,u));
        out.distance=dot(eye-s.a,n);
        require(out.distance>minDistance,"Eye is behind or too close to this surface");
        const double left=nearPlane*dot(r,s.a-eye)/out.distance;
        const double right=nearPlane*dot(r,s.b-eye)/out.distance;
        const double bottom=nearPlane*dot(u,s.a-eye)/out.distance;
        const double top=nearPlane*dot(u,s.c-eye)/out.distance;
        out.view=Mat4::identity();
        out.view.m[0]=r.x; out.view.m[4]=r.y; out.view.m[8]=r.z; out.view.m[12]=-dot(r,eye);
        out.view.m[1]=u.x; out.view.m[5]=u.y; out.view.m[9]=u.z; out.view.m[13]=-dot(u,eye);
        out.view.m[2]=n.x; out.view.m[6]=n.y; out.view.m[10]=n.z; out.view.m[14]=-dot(n,eye);
        auto& p=out.projection.m;
        p[0]=2*nearPlane/(right-left); p[5]=2*nearPlane/(top-bottom);
        p[8]=(right+left)/(right-left); p[9]=(top+bottom)/(top-bottom);
        p[10]=-(farPlane+nearPlane)/(farPlane-nearPlane); p[11]=-1;
        p[14]=-2*farPlane*nearPlane/(farPlane-nearPlane);
        out.vp=out.projection*out.view;
        out.valid=true;
    } catch(const std::runtime_error& e) { out.reason=e.what(); }
    return out;
}
Vec3 primaryDirection(const Surface& s,const Vec3& eye,double u,double v) {
    if(!finite(eye)||!std::isfinite(u)||!std::isfinite(v)) throw std::runtime_error("Nonfinite primary ray input");
    return normalized(s.a+(s.b-s.a)*u+(s.c-s.a)*v-eye);
}
SurfaceRegistry::SurfaceRegistry(Layout initial):layout_(std::move(initial)) { resolveQuality(layout_); }
const Surface* SurfaceRegistry::find(const std::string& id) const {
    for(const auto& s:layout_.surfaces) if(s.id==id) return &s;
    return nullptr;
}
void SurfaceRegistry::replace(Layout candidate,const std::function<void(const Layout&)>& prepareResources) {
    resolveQuality(candidate);
    require(candidate.worldAnchor==layout_.worldAnchor,"World anchor changes require explicit recalibration/restart");
    candidate.revision=layout_.revision+1;
    for(auto& s:candidate.surfaces) {
        const Surface* old=find(s.id);
        s.revision=old?(equalSurface(s,*old)?old->revision:old->revision+1):candidate.revision;
    }
    if(prepareResources) prepareResources(candidate);
    layout_=std::move(candidate);
}
} // namespace portal
