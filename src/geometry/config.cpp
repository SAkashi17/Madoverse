#include "portal/geometry.hpp"

#include <opencv2/core.hpp>

#include <cerrno>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <unistd.h>

namespace portal {
namespace {
void check(bool ok,const std::string& message) { if(!ok) throw std::runtime_error(message); }
cv::FileNode field(const cv::FileNode& parent,const char* name) {
    auto n=parent[name];
    check(!n.empty(),std::string("Missing layout field: ")+name);
    return n;
}
double number(const cv::FileNode& n,const std::string& name) {
    check(n.isReal()||n.isInt(),"Expected number: "+name);
    const double d=static_cast<double>(n);
    check(std::isfinite(d),"Nonfinite number: "+name);
    return d;
}
int integer(const cv::FileNode& n,const std::string& name) {
    const double d=number(n,name);
    check(d>=std::numeric_limits<int>::min()&&d<=std::numeric_limits<int>::max()&&std::floor(d)==d,"Expected bounded integer: "+name);
    return static_cast<int>(d);
}
uint64_t positiveCount(const cv::FileNode& n,const std::string& name) {
    const double d=number(n,name);
    check(d>0&&d<=9007199254740991.0&&std::floor(d)==d,"Expected positive exact integer: "+name);
    return static_cast<uint64_t>(d);
}
std::string string(const cv::FileNode& n,const std::string& name) {
    check(n.isString(),"Expected string: "+name);
    return static_cast<std::string>(n);
}
bool boolean(const cv::FileNode& n,const std::string& name) {
    const int i=integer(n,name);
    check(i==0||i==1,"Expected boolean: "+name);
    return i!=0;
}
Vec3 vector(const cv::FileNode& n,const std::string& name) {
    check(n.isSeq()&&n.size()==3,"Expected a three-number vector: "+name);
    return {number(n[0],name),number(n[1],name),number(n[2],name)};
}
std::string quoted(const std::string& input) {
    std::ostringstream out; out<<'"';
    for(unsigned char c:input) {
        if(c=='"'||c=='\\') out<<'\\'<<c;
        else if(c<0x20) out<<"\\u"<<std::hex<<std::setw(4)<<std::setfill('0')<<static_cast<int>(c)<<std::dec;
        else out<<c;
    }
    out<<'"'; return out.str();
}
void vec(std::ostream& out,const Vec3& p) { out<<'['<<p.x<<", "<<p.y<<", "<<p.z<<']'; }
}
Layout loadLayout(const std::string& path) {
    try {
        cv::FileStorage fs(path,cv::FileStorage::READ|cv::FileStorage::FORMAT_JSON);
        check(fs.isOpened(),"Cannot read layout: "+path);
        const auto root=fs.root();
        Layout l;
        l.schemaVersion=integer(field(root,"schema_version"),"schema_version");
        l.calibrationStatus=string(field(root,"calibration_status"),"calibration_status");
        l.worldAnchor=string(field(root,"world_anchor"),"world_anchor");
        l.referenceEye=vector(field(root,"reference_eye_world_m"),"reference_eye_world_m");
        l.minEyeDistance=number(field(root,"min_eye_distance_m"),"min_eye_distance_m");
        if(!root["max_surface_count"].empty()) l.maxSurfaceCount=positiveCount(root["max_surface_count"],"max_surface_count");
        const auto quality=field(root,"quality");
        check(quality.isMap(),"quality must be an object");
        l.qualityPolicy=string(field(quality,"policy"),"quality.policy");
        l.internalScale=number(field(quality,"internal_scale"),"quality.internal_scale");
        l.totalInternalPixelBudget=positiveCount(field(quality,"total_internal_pixel_budget"),"quality.total_internal_pixel_budget");
        if(!quality["min_internal_scale"].empty()) l.minInternalScale=number(quality["min_internal_scale"],"quality.min_internal_scale");
        if(!quality["min_internal_dimension"].empty()) l.minInternalDimension=integer(quality["min_internal_dimension"],"quality.min_internal_dimension");
        if(!quality["max_gpu_bytes"].empty()) l.maxGpuBytes=positiveCount(quality["max_gpu_bytes"],"quality.max_gpu_bytes");
        const auto surfaces=field(root,"surfaces");
        check(surfaces.isSeq(),"surfaces must be an array");
        for(const auto& n:surfaces) {
            check(n.isMap(),"surface must be an object");
            Surface s;
            s.id=string(field(n,"id"),"id");
            s.a=vector(field(n,"bottom_left_m"),"bottom_left_m");
            s.b=vector(field(n,"bottom_right_m"),"bottom_right_m");
            s.c=vector(field(n,"top_left_m"),"top_left_m");
            s.outputWidth=integer(field(n,"output_width_px"),"output_width_px");
            s.outputHeight=integer(field(n,"output_height_px"),"output_height_px");
            s.enabled=boolean(field(n,"enabled"),"enabled");
            // Quality resolution is calculated only after validating dimensions and the scale.
            s.internalWidth=1; s.internalHeight=1;
            l.surfaces.push_back(s);
        }
        const auto adjacency=field(root,"adjacency");
        check(adjacency.isSeq(),"adjacency must be an array");
        for(const auto& n:adjacency) {
            check(n.isMap(),"adjacency entry must be an object");
            Adjacency a;
            a.surfaceA=string(field(n,"surface_a"),"surface_a");
            a.edgeA=string(field(n,"edge_a"),"edge_a");
            a.surfaceB=string(field(n,"surface_b"),"surface_b");
            a.edgeB=string(field(n,"edge_b"),"edge_b");
            a.reverse=boolean(field(n,"reverse"),"reverse");
            a.gapM=number(field(n,"sample_gap_m"),"sample_gap_m");
            l.adjacency.push_back(a);
        }
        resolveQuality(l);
        return l;
    } catch(const cv::Exception& e) { throw std::runtime_error("Invalid JSON layout "+path+": "+e.what()); }
}
void saveLayout(const Layout& input,const std::string& path) {
    Layout l=input;
    resolveQuality(l);
    std::ostringstream out;
    out<<std::setprecision(17);
    out<<"{\n  \"schema_version\": 1,\n  \"calibration_status\": "<<quoted(l.calibrationStatus)
       <<",\n  \"world_anchor\": "<<quoted(l.worldAnchor)<<",\n  \"reference_eye_world_m\": ";
    vec(out,l.referenceEye);
    out<<",\n  \"min_eye_distance_m\": "<<l.minEyeDistance<<",\n  \"max_surface_count\": "<<l.maxSurfaceCount
       <<",\n  \"quality\": {\"policy\": "<<quoted(l.qualityPolicy)<<", \"internal_scale\": "<<l.internalScale
       <<", \"total_internal_pixel_budget\": "<<l.totalInternalPixelBudget
       <<", \"min_internal_scale\": "<<l.minInternalScale<<", \"min_internal_dimension\": "<<l.minInternalDimension
       <<", \"max_gpu_bytes\": "<<l.maxGpuBytes<<"},\n  \"surfaces\": [\n";
    bool first=true;
    for(const auto& s:l.surfaces) {
        if(!first) out<<",\n";
        first=false;
        out<<"    {\"id\": "<<quoted(s.id)<<", \"bottom_left_m\": "; vec(out,s.a);
        out<<", \"bottom_right_m\": "; vec(out,s.b);
        out<<", \"top_left_m\": "; vec(out,s.c);
        out<<", \"output_width_px\": "<<s.outputWidth<<", \"output_height_px\": "<<s.outputHeight
           <<", \"enabled\": "<<(s.enabled?"true":"false")<<'}';
    }
    out<<"\n  ],\n  \"adjacency\": [\n";
    first=true;
    for(const auto& a:l.adjacency) {
        if(!first) out<<",\n";
        first=false;
        out<<"    {\"surface_a\": "<<quoted(a.surfaceA)<<", \"edge_a\": "<<quoted(a.edgeA)
           <<", \"surface_b\": "<<quoted(a.surfaceB)<<", \"edge_b\": "<<quoted(a.edgeB)
           <<", \"reverse\": "<<(a.reverse?"true":"false")<<", \"sample_gap_m\": "<<a.gapM<<'}';
    }
    out<<"\n  ]\n}\n";
    writeFileAtomically(path,out.str());
}
void writeFileAtomically(const std::string& path,const std::string& data) {
    std::string temp=path+".tmp.XXXXXX";
    std::vector<char> name(temp.begin(),temp.end()); name.push_back('\0');
    int fd=mkstemp(name.data());
    check(fd>=0,"Cannot create temporary file for "+path+": "+std::string(std::strerror(errno)));
    try {
        size_t offset=0;
        while(offset<data.size()) {
            const ssize_t count=write(fd,data.data()+offset,data.size()-offset);
            if(count<0&&errno==EINTR) continue;
            check(count>0,"Cannot write temporary file for "+path);
            offset+=static_cast<size_t>(count);
        }
        check(fsync(fd)==0,"Cannot fsync temporary file for "+path);
        const int closeResult=close(fd); fd=-1;
        check(closeResult==0,"Cannot close temporary file for "+path);
        check(rename(name.data(),path.c_str())==0,"Cannot atomically replace "+path+": "+std::string(std::strerror(errno)));
    } catch(...) {
        if(fd>=0) close(fd);
        unlink(name.data());
        throw;
    }
}
} // namespace portal
