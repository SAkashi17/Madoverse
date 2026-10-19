#include "portal/geometry.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <unistd.h>

using namespace portal;
namespace {
int checks=0;
void expect(bool condition,const std::string& message) { ++checks; if(!condition) throw std::runtime_error(message); }
void near(double actual,double expected,const std::string& message,double tolerance=1e-10) {
    expect(std::isfinite(actual)&&std::abs(actual-expected)<=tolerance,message+": "+std::to_string(actual)+" != "+std::to_string(expected));
}
template<class F> void rejects(F fn,const std::string& message) {
    bool rejected=false;
    try { fn(); } catch(const std::runtime_error&) { rejected=true; }
    expect(rejected,message);
}
Surface front(std::string id="A") { return {id,{-0.15,-0.1,0},{0.15,-0.1,0},{-0.15,0.1,0},960,640,480,320,true,1}; }
Layout one() { Layout l; l.surfaces={front()}; return l; }
std::array<double,2> pixel(const Projection& p,const Vec3& point,int w,int h) {
    const auto c=p.vp.apply({point.x,point.y,point.z,1});
    return {(c[0]/c[3]+1)*w/2,(c[1]/c[3]+1)*h/2};
}
void corners(const Surface& s,const Vec3& eye,const std::string& label) {
    const auto p=makeProjection(s,eye);
    expect(p.valid,label+" valid");
    const Vec3 points[]={s.a,s.b,s.c,s.b+s.c-s.a};
    const double expected[][2]={{0,0},{960,0},{0,640},{960,640}};
    for(int i=0;i<4;++i) {
        const auto q=pixel(p,points[i],960,640);
        near(q[0],expected[i][0],label+" corner X",1e-7);
        near(q[1],expected[i][1],label+" corner Y",1e-7);
    }
    // Expected pixel positions are independent inputs, rather than another frustum calculation.
    for(const auto& xy: {std::array<int,2>{0,0},{157,89},{479,319}}) {
        const double u=(xy[0]+0.5)/480.0,v=(xy[1]+0.5)/320.0;
        const auto direction=primaryDirection(s,eye,u,v);
        const auto q=pixel(p,eye+direction*2.7,480,320);
        near(q[0],xy[0]+0.5,label+" primary ray X",1e-8);
        near(q[1],xy[1]+0.5,label+" primary ray Y",1e-8);
    }
}
void projectionTests() {
    const auto s=front();
    for(const Vec3 eye: {Vec3{0,0,0.8},{0.1,-0.08,0.45},{-0.12,0.16,1.1}}) corners(s,eye,"T01/T02 front");
    const auto center=primaryDirection(s,{0,0,0.8},0.5,0.5);
    near(center.x,0,"Known optical center x"); near(center.y,0,"Known optical center y"); near(center.z,-1,"Known optical center z");
    const auto p=makeProjection(s,{0,0,0.8});
    near(p.projection.m[0],16.0/3.0,"Independent frustum horizontal scale");
    near(p.projection.m[5],8,"Independent frustum vertical scale");
    near(p.view.m[14],-0.8,"View eye translation");
    // Similar triangles at a fixed physical screen: a point behind it shrinks
    // in screen millimetres when the eye approaches, while its angular size grows.
    double previousScreenX=0,previousAngle=1;
    for(double z:{.4,.8,1.2}) {
        const auto projected=pixel(makeProjection(s,{0,0,z}),{.1,0,-.8},960,640);
        const double screenX=(projected[0]/960-.5)*.3;
        near(screenX,.1*z/(z+.8),"Fixed-window depth follows independent similar triangles");
        const double angle=std::atan2(screenX,z);
        expect(screenX>previousScreenX&&angle<previousAngle,"Screen footprint and retinal angle have distinct near/far trends");
        previousScreenX=screenX;previousAngle=angle;
        const auto anchored=pixel(makeProjection(s,{0,0,z}),{.1,0,0},960,640);
        near(anchored[0],800,"Point on physical screen stays anchored at all eye depths");
    }
    const auto clipNear=p.projection.apply({0,0,-0.01,1});
    near(clipNear[2]/clipNear[3],-1,"OpenGL near depth");
    const auto clipFar=p.projection.apply({0,0,-100,1});
    near(clipFar[2]/clipFar[3],1,"OpenGL far depth");
    for(double degrees: {70.,90.,110.}) {
        const double angle=degrees*std::acos(-1.)/180;
        Surface side=front("B"); side.a={0.16,-0.1,0};
        side.b=side.a+Vec3{std::cos(angle),0,std::sin(angle)}*0.3;
        side.c=side.a+Vec3{0,0.2,0};
        corners(side,{-0.3,0,0.4},"T03 angle "+std::to_string(degrees));
    }
    Surface floor=front("floor"); floor.a={-0.15,-0.11,0.3}; floor.b={0.15,-0.11,0.3}; floor.c={-0.15,-0.11,0};
    corners(floor,{0,0,0.8},"T18 floor");
    const double h=std::sqrt(0.5);
    Surface tilt=front("tilt"); tilt.a={-0.15,-0.1*h,0.1*h}; tilt.b={0.15,-0.1*h,0.1*h}; tilt.c={-0.15,0.1*h,-0.1*h};
    corners(tilt,{0,0.8*h,0.8*h},"T18 tilt 45deg");
    expect(!makeProjection(s,{0,0,0}).valid,"Eye on plane excluded");
    expect(!makeProjection(s,{0,0,0.05}).valid,"Eye at minimum distance excluded");
    expect(!makeProjection(s,{0,0,-0.8}).valid,"Eye behind excluded");
    expect(makeProjection(floor,{0,0,0}).valid,"Other surface remains valid");
    expect(!makeProjection(s,{std::numeric_limits<double>::quiet_NaN(),0,1}).valid,"Nonfinite eye rejected");
    expect(!makeProjection(s,{0,0,1},0.05,1,0.1).valid,"Clip range rejected");
    auto disabled=s; disabled.enabled=false;
    expect(!makeProjection(disabled,{0,0,0.8}).valid,"Disabled surface excluded");
}
void validationTests() {
    Layout l=one(); validateLayout(l);
    auto bad=l; bad.surfaces[0].b=bad.surfaces[0].a;
    rejects([&]{validateLayout(bad);},"Zero edge rejected");
    bad=l; bad.surfaces[0].c.x+=0.01;
    rejects([&]{validateLayout(bad);},"Skew rectangle rejected without normalization");
    auto backFacing=l; std::swap(backFacing.surfaces[0].b,backFacing.surfaces[0].c);
    validateLayout(backFacing);
    expect(!makeProjection(backFacing.surfaces[0],backFacing.referenceEye).valid,
           "Reversed valid corner order retains its normal and skips only that face");
    backFacing.surfaces.push_back(front("visible"));validateLayout(backFacing);
    expect(makeProjection(backFacing.surfaces[1],backFacing.referenceEye).valid,
           "Back-facing reference face does not stop another valid face");
    backFacing.surfaces[0].enabled=false;validateLayout(backFacing);
    expect(!makeProjection(backFacing.surfaces[0],backFacing.referenceEye).valid,
           "Disabled back-facing face is valid configuration but excluded from render");
    bad=l; bad.surfaces[0].a.x=std::numeric_limits<double>::infinity();
    rejects([&]{validateLayout(bad);},"Nonfinite input rejected");
    bad=l; bad.surfaces.push_back(front());
    rejects([&]{validateLayout(bad);},"T20 duplicate ID rejected");
    bad=l; bad.adjacency.push_back({"A","right","missing","left",false,0});
    rejects([&]{validateLayout(bad);},"T20 unknown adjacency rejected");
    bad=l; bad.surfaces[0].id="../unsafe";
    rejects([&]{validateLayout(bad);},"Unsafe ID rejected");
    bad=l; bad.maxSurfaceCount=0;
    rejects([&]{validateLayout(bad);},"Surface limit rejected");
    bad=l; bad.maxSurfaceCount=1; bad.surfaces.push_back(front("B"));
    rejects([&]{validateLayout(bad);},"Too many surfaces rejected");
    for(int count=1;count<=4;++count) {
        auto n=l; n.surfaces.clear(); n.qualityPolicy="fixed_total_pixels";
        for(int i=0;i<count;++i) n.surfaces.push_back(front(std::string(1,static_cast<char>('A'+i))));
        const auto resource=resolveQuality(n);
        expect(resource.internalPixels<=307200,"Rounded total stays inside pixel budget for N="+std::to_string(count));
        expect(resource.gpuBytes<=512ull*1024*1024,"GPU estimate under bound");
        if(count==2) { near(resource.scale,0.5,"Two surfaces known scale"); expect(resource.internalPixels==307200,"Two surfaces known pixels"); }
    }
    bad=l; bad.qualityPolicy="fixed_total_pixels"; bad.totalInternalPixelBudget=1;
    rejects([&]{resolveQuality(bad);},"Unusable pixel budget rejected");
    auto inactive=l; inactive.surfaces[0].enabled=false;
    const auto inactiveEstimate=resolveQuality(inactive);
    expect(inactiveEstimate.internalPixels==0&&inactiveEstimate.outputPixels==0&&inactiveEstimate.gpuBytes==0,
           "All surfaces disabled is allowed for hold-last/wait state");
    SurfaceRegistry inactiveRegistry(inactive);
    expect(!makeProjection(*inactiveRegistry.find("A"),inactive.referenceEye).valid,
           "Disabled registered surface is excluded from rendering");
    bad=l; bad.maxGpuBytes=1024;
    rejects([&]{resolveQuality(bad);},"GPU budget rejected");
    bad=l; bad.internalScale=std::numeric_limits<double>::quiet_NaN();
    rejects([&]{resolveQuality(bad);},"NaN quality rejected before rounding");
}
void registryTests() {
    auto l=one(); l.surfaces.push_back(front("B"));
    SurfaceRegistry registry(l);
    const auto originalA=registry.find("A")->revision,originalB=registry.find("B")->revision;
    auto candidate=registry.current(); std::reverse(candidate.surfaces.begin(),candidate.surfaces.end());
    registry.replace(candidate);
    expect(registry.find("A")->revision==originalA&&registry.find("B")->revision==originalB,"T20 reorder preserves ID revisions");
    candidate=registry.current(); candidate.surfaces[0].a.x-=0.01; candidate.surfaces[0].b.x-=0.01; candidate.surfaces[0].c.x-=0.01;
    registry.replace(candidate);
    expect(registry.find("A")->revision==originalA&&registry.find("B")->revision==originalB+1,"Only changed ID revises");
    const auto previousRevision=registry.current().revision;
    candidate=registry.current(); candidate.surfaces.push_back(front("C"));
    rejects([&]{registry.replace(candidate,[](const Layout&){throw std::runtime_error("Allocation failed");});},"Failed allocation rejects transaction");
    expect(registry.current().revision==previousRevision&&!registry.find("C"),"Failed preparation preserves registry");
    registry.replace(candidate);
    expect(registry.find("C")&&registry.find("A")->revision==originalA,"Add preserves unmodified surface");
    candidate=registry.current(); candidate.surfaces.erase(candidate.surfaces.begin());
    registry.replace(candidate);
    expect(!registry.find("B")&&registry.find("A"),"Delete preserves stable IDs");
    candidate=registry.current(); candidate.worldAnchor="implicit_new_origin";
    rejects([&]{registry.replace(candidate);},"Reorder/delete cannot silently move world anchor");
    candidate=registry.current(); candidate.surfaces.push_back(candidate.surfaces[0]);
    rejects([&]{registry.replace(candidate);},"Invalid replacement rejected transactionally");
    expect(registry.current().surfaces.size()==2,"Invalid replacement keeps old config");
}
#ifdef PORTAL_TEST_CONFIG
void configTests() {
    const char* paths[]={"config/sample/one_screen.json","config/sample/l_two.json","config/sample/front_left_right.json","config/sample/front_left_right_floor.json"};
    for(size_t i=0;i<4;++i) {
        auto l=loadLayout(paths[i]);
        expect(l.surfaces.size()==i+1,"C++ parser N surface sample");
        expect(l.calibrationStatus=="sample","Sample is never marked measured");
        for(const auto& s:l.surfaces) corners(s,l.referenceEye,"JSON "+s.id);
    }
    const std::string path="/tmp/portal-geometry-test-"+std::to_string(getpid())+".json";
    auto mixed=one();auto behind=front("back");std::swap(behind.b,behind.c);mixed.surfaces.push_back(behind);
    saveLayout(mixed,path);auto parsedMixed=loadLayout(path);
    expect(parsedMixed.surfaces.size()==2,"Parser accepts mixed front/back reference-eye configuration");
    expect(makeProjection(parsedMixed.surfaces[0],parsedMixed.referenceEye).valid&&
           !makeProjection(parsedMixed.surfaces[1],parsedMixed.referenceEye).valid,
           "Only the back-facing parsed face is excluded");
    near(parsedMixed.surfaces[1].b.y,behind.b.y,"Parser never silently flips back-face corners");
    mixed.surfaces[1].enabled=false;saveLayout(mixed,path);parsedMixed=loadLayout(path);
    expect(!parsedMixed.surfaces[1].enabled&&makeProjection(parsedMixed.surfaces[0],parsedMixed.referenceEye).valid,
           "Parser accepts disabled back-face while another face continues");
    auto l=loadLayout(paths[3]); l.calibrationStatus="approximate"; l.surfaces[2].enabled=false;
    saveLayout(l,path); auto roundtrip=loadLayout(path);
    expect(roundtrip.surfaces.size()==4&&!roundtrip.surfaces[2].enabled,"Atomic save/load preserves enabled state");
    expect(roundtrip.calibrationStatus=="approximate"&&roundtrip.adjacency.size()==5,"Calibration/adjacency round trip");
    near(roundtrip.surfaces[3].c.z,l.surfaces[3].c.z,"Corner round trip");
    { std::ofstream f(path); f<<"{broken}"; }
    rejects([&]{loadLayout(path);},"Malformed JSON rejected");
    { std::ofstream f(path); f<<"{\"schema_version\": 1}"; }
    rejects([&]{loadLayout(path);},"Missing fields rejected");
    saveLayout(l,path);
    auto invalidSave=l; invalidSave.surfaces.push_back(invalidSave.surfaces[0]);
    rejects([&]{saveLayout(invalidSave,path);},"Invalid save rejected before replacing current file");
    expect(loadLayout(path).surfaces.size()==4,"Rejected save preserves existing file");
    std::ifstream in(path); std::string data((std::istreambuf_iterator<char>(in)),{}); in.close();
    const auto offset=data.find("\"output_width_px\": 960");
    expect(offset!=std::string::npos,"Saved known width");
    data.replace(offset,22,"\"output_width_px\": 1.5");
    { std::ofstream f(path); f<<data; }
    rejects([&]{loadLayout(path);},"Fractional pixel dimensions rejected");
    unlink(path.c_str());
}
#endif
}
int main() {
    try {
        projectionTests(); validationTests(); registryTests();
#ifdef PORTAL_TEST_CONFIG
        configTests();
#endif
        std::cout<<"geometry: "<<checks<<" checks passed (T01/T02/T03/T18/T20, budgets, registry";
#ifdef PORTAL_TEST_CONFIG
        std::cout<<", JSON save/load";
#endif
        std::cout<<")\n"; return 0;
    } catch(const std::exception& e) { std::cerr<<"geometry FAILED: "<<e.what()<<'\n'; return 1; }
}
