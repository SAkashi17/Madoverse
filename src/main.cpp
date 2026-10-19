#include "portal/geometry.hpp"
#include "portal/tracking.hpp"
#include "portal/renderer.hpp"
#include "portal/stream.hpp"
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace fs=std::filesystem;
using namespace portal;
namespace {
volatile std::sig_atomic_t stopping=0,reloading=0;
void signalHandler(int signal) { if(signal==SIGHUP) reloading=1; else stopping=1; }
std::string jsonQuote(const std::string& s) {
    std::ostringstream out; out<<'"';
    for(unsigned char c:s) {
        if(c=='"'||c=='\\') out<<'\\'<<c;
        else if(c=='\n') out<<"\\n";
        else if(c<32) out<<'?';
        else out<<c;
    }
    return out.str()+'"';
}
struct Options {
    std::string config="config/sample/l_two.json",mode="mouse",replay,record,output="artifacts/run";
    std::string scene="portal_showcase",renderMode="pt_realtime",diagnostics="none";
    std::string model,manifest,calibration,device="/dev/video0",saveConfig;
    std::string trackingConfig;
    int frames=120,port=8080,spp=1,outputWidth=0,inflight=2,detectorWidth=640;
    double scale=0,captureFps=30,eyeTransitionMs=50,sceneDepthOffsetM=0;
    uint32_t seed=1;
    bool serve=false,check=false,benchmark=false,temporal=true,spatial=true;
};
void usage() {
    std::cout<<"Portal: C++17 / EGL / OpenGL 3.3 Core / OpenCV 4.6.0\n"
        "--config PATH --mode mouse|demo|replay|camera --replay CSV --record CSV\n"
        "--scene portal_showcase|mirror_test|disocclusion_test|calibration_grid\n"
        "--scene-depth-offset-m M (0..10, positive: entire scene farther along world -Z)\n"
        "--render-mode preview|pt_reference|pt_realtime --seed N --spp N\n"
        "--frames N (0: continuous) --serve --port N --output DIR\n"
        "--internal-scale F --output-width N --max-inflight N --diagnostics NAME\n"
        "--no-temporal --no-spatial --benchmark --check-config --save-config PATH\n"
        "--model PATH --model-manifest PATH --camera-calibration PATH --device PATH\n"
        "--tracking-config PATH --capture-fps HZ --detector-width N (0: full capture, default: 640)\n"
        "--eye-transition-ms MS (camera display only, 0..100, default: 50)\n"
        "SIGHUP: validate/reload configuration at a cycle boundary; SIGINT/TERM: stop.\n";
}
Options arguments(int argc,char** argv) {
    Options o;
    for(int i=1;i<argc;i++) {
        std::string key=argv[i];
        auto value=[&] { if(++i>=argc) throw std::runtime_error("missing value: "+key); return std::string(argv[i]); };
        if(key=="--help") { usage(); std::exit(0); }
        else if(key=="--config") o.config=value();
        else if(key=="--mode") o.mode=value();
        else if(key=="--scene") o.scene=value();
        else if(key=="--scene-depth-offset-m") o.sceneDepthOffsetM=std::stod(value());
        else if(key=="--render-mode") o.renderMode=value();
        else if(key=="--replay") o.replay=value();
        else if(key=="--record") o.record=value();
        else if(key=="--output") o.output=value();
        else if(key=="--diagnostics") o.diagnostics=value();
        else if(key=="--model") o.model=value();
        else if(key=="--model-manifest") o.manifest=value();
        else if(key=="--camera-calibration") o.calibration=value();
        else if(key=="--device") o.device=value();
        else if(key=="--tracking-config") o.trackingConfig=value();
        else if(key=="--save-config") o.saveConfig=value();
        else if(key=="--frames") o.frames=std::stoi(value());
        else if(key=="--port") o.port=std::stoi(value());
        else if(key=="--spp") o.spp=std::stoi(value());
        else if(key=="--seed") o.seed=static_cast<uint32_t>(std::stoul(value()));
        else if(key=="--output-width") o.outputWidth=std::stoi(value());
        else if(key=="--internal-scale") o.scale=std::stod(value());
        else if(key=="--capture-fps") o.captureFps=std::stod(value());
        else if(key=="--detector-width") o.detectorWidth=std::stoi(value());
        else if(key=="--eye-transition-ms") o.eyeTransitionMs=std::stod(value());
        else if(key=="--max-inflight") o.inflight=std::stoi(value());
        else if(key=="--serve") o.serve=true;
        else if(key=="--check-config") o.check=true;
        else if(key=="--benchmark") o.benchmark=true;
        else if(key=="--no-temporal") o.temporal=false;
        else if(key=="--no-spatial") o.spatial=false;
        else throw std::runtime_error("unknown argument: "+key);
    }
    if(o.frames<0||o.port<0||o.port>65535||o.spp<1||o.spp>64||o.outputWidth<0||o.outputWidth>8192||
       !std::isfinite(o.scale)||o.scale<0||o.scale>1||o.inflight<1||o.inflight>2||
       !std::isfinite(o.captureFps)||o.captureFps<=0||o.captureFps>1000||
       o.detectorWidth<0||o.detectorWidth>8192||(o.detectorWidth>0&&o.detectorWidth<64)||
       !std::isfinite(o.eyeTransitionMs)||o.eyeTransitionMs<0||o.eyeTransitionMs>100||
       !std::isfinite(o.sceneDepthOffsetM)||o.sceneDepthOffsetM<0||o.sceneDepthOffsetM>10)
        throw std::runtime_error("invalid frame/port/spp/size/scale/inflight limit");
    if(o.mode!="mouse"&&o.mode!="demo"&&o.mode!="replay"&&o.mode!="camera") throw std::runtime_error("unknown input mode");
    if(o.renderMode=="pt_reference"&&(o.mode=="demo"||o.mode=="replay"||o.mode=="camera"))
        throw std::runtime_error("pt_reference requires --mode mouse with a fixed eye; do not change pointer while accumulating");
    return o;
}
fs::path resource(const fs::path& root,const std::string& path) {
    fs::path p(path); if(p.is_absolute()) return p;
    return root/p;
}
Layout configured(const fs::path& path,const Options& o) {
    auto layout=loadLayout(path.string());
    for(auto& s:layout.surfaces) if(o.outputWidth) {
        double aspect=double(s.outputHeight)/s.outputWidth;
        s.outputWidth=o.outputWidth; s.outputHeight=std::max(8,int(std::lround(o.outputWidth*aspect)));
        s.internalWidth=1; s.internalHeight=1;
    }
    if(o.scale>0) { layout.qualityPolicy="fixed_per_surface"; layout.internalScale=o.scale; }
    resolveQuality(layout); validateLayout(layout); return layout;
}
std::vector<StreamSurface> streamSurfaces(const Layout& l) {
    std::vector<StreamSurface> surfaces;
    for(const auto& s:l.surfaces) {
        std::ostringstream g; g.precision(17);
        g<<"{\"a\":["<<s.a.x<<','<<s.a.y<<','<<s.a.z<<"],\"b\":["<<s.b.x<<','<<s.b.y<<','<<s.b.z
         <<"],\"c\":["<<s.c.x<<','<<s.c.y<<','<<s.c.z<<"],\"revision\":"<<s.revision<<'}';
        surfaces.push_back({s.id,s.outputWidth,s.outputHeight,s.enabled,g.str()});
    }
    return surfaces;
}
std::string trackingJson(const EyeSample& sample) {
    std::ostringstream out;
    out<<"{\"sequence\":\""<<sample.sequence<<"\",\"state\":"<<jsonQuote(toString(sample.state))
       <<",\"accepted\":"<<(sample.accepted?"true":"false")<<",\"rejection_reason\":"<<jsonQuote(sample.rejectionReason)
       <<",\"capture_received_ns\":\""<<sample.captureReceivedNs<<"\",\"estimate_completed_ns\":\""<<sample.estimateCompletedNs<<"\"}";
    return out.str();
}
std::string cameraJson(const TrackingMetrics& m) {
    std::ostringstream out;
    out<<"{\"captured\":"<<m.captured<<",\"inferred\":"<<m.inferred<<",\"accepted\":"<<m.accepted
       <<",\"capture_hz\":"<<m.captureHz<<",\"inference_hz\":"<<m.inferenceHz<<",\"accepted_hz\":"<<m.acceptedHz
       <<",\"capture_overwrites\":"<<m.captureOverwrites<<",\"pixel_format\":"<<jsonQuote(m.pixelFormat)
       <<",\"diagnostic\":"<<jsonQuote(m.diagnostic)<<",\"last_observation\":"<<trackingJson(m.lastObservation)
       <<",\"face_candidates\":"<<m.faceCandidates<<",\"pose_candidates\":"<<m.poseCandidates<<",\"pose_reprojection_rms_px\":";
    if(m.poseCandidates) out<<"{\"min\":"<<m.minPoseReprojectionRmsPx<<",\"max\":"<<m.maxPoseReprojectionRmsPx<<'}';
    else out<<"null";
    out<<",\"detector_width_px\":"<<m.detectorWidth<<",\"detector_height_px\":"<<m.detectorHeight<<'}';return out.str();
}
std::string visibilityJson(const Layout& layout,const Vec3& eye) {
    std::ostringstream out; out<<'['; bool comma=false;
    for(const auto& s:layout.surfaces) {
        if(comma) out<<',';
        comma=true;
        auto projection=makeProjection(s,eye,layout.minEyeDistance);
        out<<"{\"id\":"<<jsonQuote(s.id)<<",\"renderable\":"<<(s.enabled&&projection.valid?"true":"false")
           <<",\"reason\":"<<jsonQuote(!s.enabled?"disabled":projection.reason)<<'}';
    }
    out<<']'; return out.str();
}
}

int main(int argc,char** argv) try {
    const Options o=arguments(argc,argv);
    const fs::path root=PORTAL_RESOURCE_ROOT;
    const fs::path configPath=resource(root,o.config);
    SurfaceRegistry registry(configured(configPath,o));
    auto estimate=estimateResources(registry.current());
    std::cout<<"calibration="<<registry.current().calibrationStatus<<" surfaces="<<registry.current().surfaces.size()
             <<" internal_pixels="<<estimate.internalPixels<<" estimated_gpu_bytes="<<estimate.gpuBytes<<'\n';
    if(!o.saveConfig.empty()) saveLayout(registry.current(),o.saveConfig);
    if(o.check) return 0;
    if(std::string(CV_VERSION)!="4.6.0"||cv::getVersionString()!="4.6.0")
        throw std::runtime_error("OpenCV 4.6.0 is required for both headers and runtime");
    fs::create_directories(o.output);
    std::unique_ptr<EyeReplay> replay;
    if(o.mode=="replay") {
        if(o.replay.empty()) throw std::runtime_error("--mode replay requires --replay CSV");
        replay=std::make_unique<EyeReplay>(resource(root,o.replay).string());
    }
    std::unique_ptr<CameraTracker> camera;
    bool trackingCalibrationApproximate=false;
    if(o.mode=="camera") {
        CameraTrackerOptions c; c.referenceEye=registry.current().referenceEye; c.device=o.device;
        c.detectorWidth=o.detectorWidth;
        c.modelPath=o.model.empty()?"":resource(root,o.model).string();
        c.modelManifestPath=o.manifest.empty()?"":resource(root,o.manifest).string();
        c.calibrationPath=o.calibration.empty()?"":resource(root,o.calibration).string();
        if(!c.calibrationPath.empty()) {
            const auto measured=loadTrackingCalibration(c.calibrationPath);
            c.width=measured.imageWidth; c.height=measured.imageHeight;
            trackingCalibrationApproximate=measured.approximate;
        }
        if(!o.trackingConfig.empty()) c.tracking=loadTrackingConfig(resource(root,o.trackingConfig).string());
        c.requestedFps=o.captureFps; c.observationLogPath=o.record;
        camera=std::make_unique<CameraTracker>(c); camera->start();
    }
    RendererOptions ro; ro.resourceRoot=root.string(); ro.scene=o.scene; ro.mode=o.renderMode;
    ro.sceneDepthOffsetM=o.sceneDepthOffsetM;
    ro.seed=o.seed; ro.samplesPerFrame=o.spp; ro.maxInflightCycles=o.inflight;
    ro.temporal=o.temporal; ro.spatial=o.spatial; ro.diagnostics=o.diagnostics;
    ro.minEyeDistance=registry.current().minEyeDistance;
    Renderer renderer(ro); renderer.configure(registry.current().surfaces);
    const size_t streamSurfaceLimit=registry.current().maxSurfaceCount;
    FramePublisher publisher(streamSurfaces(registry.current()),80,64*1024*1024,16*1024*1024,streamSurfaceLimit);
    std::mutex mouseMutex;
    Vec3 mouseEye=registry.current().referenceEye;
    Vec3 mouseBase=mouseEye;
    std::set<std::string> pendingViewport,needsCalibration;
    std::atomic<bool> pendingTargetReset{false};
    uint64_t mouseSequence=1,mouseReset=0;
    // The server is destroyed first on every exception path, before its callback state.
    HttpServer server(publisher,(root/"web").string());
    server.setEyeHandler([&](double x,double y) {
        if(o.mode!="mouse"||o.renderMode=="pt_reference") return;
        std::lock_guard<std::mutex> lock(mouseMutex);
        Vec3 next=mouseBase+Vec3{x*.12,y*.08,0};
        if(length(next-mouseEye)>.25) ++mouseReset;
        mouseEye=next; ++mouseSequence;
    });
    server.setViewportHandler([&](const std::string& id,double,double,double) {
        std::lock_guard<std::mutex> lock(mouseMutex); pendingViewport.insert(id);
    });
    if(camera) server.setTrackingResetHandler([&] { pendingTargetReset=true; });
    if(o.serve) { server.start(static_cast<uint16_t>(o.port)); std::cout<<"http://127.0.0.1:"<<server.port()<<"/view/"<<registry.current().surfaces.front().id<<'\n'; }
    std::unique_ptr<EyeLog> eyeLog;
    if(!o.record.empty()&&!camera) eyeLog=std::make_unique<EyeLog>(o.record);
    std::ofstream cycles(fs::path(o.output)/"cycles.jsonl");
    std::ofstream environment(fs::path(o.output)/"environment.json");
    environment<<"{\"schema_version\":1,\"scope\":\"software_run\",\"opencv_headers\":"<<jsonQuote(CV_VERSION)
               <<",\"opencv_runtime\":"<<jsonQuote(cv::getVersionString())<<",\"input_mode\":"<<jsonQuote(o.mode)
               <<",\"config\":"<<jsonQuote(configPath.string())<<",\"calibration_status\":"<<jsonQuote(registry.current().calibrationStatus)
               <<",\"seed\":"<<o.seed<<",\"eye_transition_ms\":"<<(camera?o.eyeTransitionMs:0)<<",\"renderer\":"<<renderer.metrics();
    if(camera) environment<<",\"camera\":"<<cameraJson(camera->metrics());
    environment<<"}\n";
    std::signal(SIGINT,signalHandler); std::signal(SIGTERM,signalHandler); std::signal(SIGHUP,signalHandler);
    std::map<std::string,CpuFrame> lastFrames;
    auto publish=[&] {
        for(auto& image:renderer.poll()) {
            publisher.submit(image.surfaceId,image.frameId,image.renderStartedNs,image.eyeSequence,
                             image.width,image.height,image.rgba,false);
            auto previous=lastFrames.find(image.surfaceId);
            if(previous==lastFrames.end()||previous->second.frameId<image.frameId)
                lastFrames[image.surfaceId]=std::move(image);
        }
    };
    const int64_t started=monotonicNowNs();
    uint64_t frame=0,lastReset=0,lastRecorded=~uint64_t(0),reloads=0,reloadFailures=0;
    EyeSample eye; eye.eyeRawWorldM=eye.eyeFilteredWorldM=registry.current().referenceEye;
    EyePresentation presentation(o.eyeTransitionMs*.001);
    while(!stopping&&(o.frames==0||frame<static_cast<uint64_t>(o.frames))) {
        publish();
        if(reloading) {
            reloading=0;
            try {
                auto candidate=configured(configPath,o);
                if(candidate.surfaces.size()>streamSurfaceLimit)
                    throw std::runtime_error("increasing max_surface_count beyond the startup limit requires restart");
                registry.replace(candidate,[&](const Layout& prepared) { renderer.configure(prepared.surfaces); });
                renderer.setMinEyeDistance(registry.current().minEyeDistance);
                publisher.configure(streamSurfaces(registry.current())); ++reloads;
                { std::lock_guard<std::mutex> lock(mouseMutex); mouseBase=registry.current().referenceEye; }
                std::cout<<"reloaded layout revision="<<registry.current().revision<<'\n';
            } catch(const std::exception& e) { ++reloadFailures; std::cerr<<"reload rejected; previous configuration retained: "<<e.what()<<'\n'; }
        }
        {
            std::set<std::string> resized;
            { std::lock_guard<std::mutex> lock(mouseMutex); resized.swap(pendingViewport); }
            for(const auto& id:resized) if(registry.find(id)) {
                renderer.invalidateSurface(id); publisher.invalidateSurface(id); needsCalibration.insert(id);
            }
        }
        const int64_t now=monotonicNowNs();
        const double sceneTime=double(frame)/30.0;
        if(camera) {
            if(pendingTargetReset.exchange(false)) camera->resetTarget();
            eye=camera->latest(now);
        }
        else if(replay) eye=replay->at(static_cast<int64_t>(sceneTime*1e9));
        else {
            eye.sequence=frame+1; eye.state=TrackingState::tracking; eye.accepted=true; eye.rejectionReason.clear();
            eye.captureReceivedNs=now; eye.estimateCompletedNs=now; eye.detectionConfidence=1;
            eye.eyeRawWorldM=registry.current().referenceEye;
            if(o.mode=="demo") eye.eyeRawWorldM=eye.eyeRawWorldM+Vec3{.04*std::sin(sceneTime),.015*std::sin(.7*sceneTime),.02*std::sin(.4*sceneTime)};
            else { std::lock_guard<std::mutex> lock(mouseMutex); eye.eyeRawWorldM=mouseEye; eye.sequence=mouseSequence; eye.resetGeneration=mouseReset; }
            eye.eyeFilteredWorldM=eye.eyeRawWorldM;
        }
        RenderSnapshot snapshot; snapshot.eye=camera?presentation.update(eye,now):eye.eyeFilteredWorldM; snapshot.frameId=frame;
        snapshot.sceneTime=sceneTime; snapshot.renderStartedNs=now; snapshot.eyeSequence=eye.sequence;
        snapshot.resetHistory=eye.resetGeneration!=lastReset;
        if(!renderer.render(snapshot)) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
        lastReset=eye.resetGeneration;
        if(eyeLog&&eye.sequence!=lastRecorded) { eyeLog->write(eye); lastRecorded=eye.sequence; }
        for(const auto& s:registry.current().surfaces) {
            auto projection=makeProjection(s,snapshot.eye,registry.current().minEyeDistance);
            cycles<<"{\"schema_version\":1,\"frame_id\":\""<<frame<<"\",\"surface_id\":"<<jsonQuote(s.id)
                  <<",\"eye_sequence\":\""<<eye.sequence<<"\",\"eye_world_m\":["<<snapshot.eye.x<<','<<snapshot.eye.y<<','<<snapshot.eye.z
                  <<"],\"scene_time_s\":"<<sceneTime<<",\"render_started_ns\":\""<<now<<"\",\"tracking_state\":"<<jsonQuote(toString(eye.state))
                  <<",\"renderable\":"<<(s.enabled&&projection.valid?"true":"false")<<",\"layout_revision\":"<<registry.current().revision
                  <<",\"surface_revision\":"<<s.revision<<",\"internal_size\":["<<s.internalWidth<<','<<s.internalHeight<<"]"
                  <<",\"eye_transition_ms\":"<<(camera?o.eyeTransitionMs:0)<<",\"scene_depth_offset_m\":"<<o.sceneDepthOffsetM<<"}\n";
        }
        ++frame;
        auto displayCalibration=registry.current().calibrationStatus;
        if(camera&&trackingCalibrationApproximate&&displayCalibration=="calibrated") displayCalibration="approximate";
        std::string status="{\"calibration_status\":"+jsonQuote(displayCalibration)+",\"screens_calibration_status\":"+jsonQuote(registry.current().calibrationStatus)+",\"tracking_calibration_approximate\":"+(trackingCalibrationApproximate?"true":"false")+",\"viewport_requires_calibration\":"+(needsCalibration.empty()?"false":"true")+",\"mode\":"+jsonQuote(o.mode)+",\"render_mode\":"+jsonQuote(o.renderMode)+",\"tracking_state\":"+jsonQuote(toString(eye.state))+",\"frame_id\":\""+std::to_string(frame-1)+"\",\"surface_visibility\":"+visibilityJson(registry.current(),snapshot.eye)+",\"renderer\":"+renderer.metrics();
        if(camera) status+=",\"camera\":"+cameraJson(camera->metrics())+",\"input_age_ns\":"+(eye.captureReceivedNs>0?jsonQuote(std::to_string(std::max<int64_t>(0,now-eye.captureReceivedNs))):"null");
        status+=",\"status_updated_ns\":"+jsonQuote(std::to_string(monotonicNowNs()))+",\"tracking\":"+trackingJson(eye)+",\"eye_transition_ms\":"+std::to_string(camera?o.eyeTransitionMs:0);
        server.setStatusJson(status+"}");
        if(!o.benchmark&&o.renderMode!="pt_reference") {
            const int64_t due=started+static_cast<int64_t>(double(frame)/30*1e9);
            if(due>monotonicNowNs()) std::this_thread::sleep_for(std::chrono::nanoseconds(due-monotonicNowNs()));
        }
    }
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(renderer.pending()&&std::chrono::steady_clock::now()<deadline) { publish(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    publish();
    server.stop(); if(camera) camera->stop();
    for(const auto& s:registry.current().surfaces) if(s.enabled) {
        auto it=lastFrames.find(s.id);
        if(it!=lastFrames.end()) {
            renderer.saveHdr(s.id,(fs::path(o.output)/(s.id+".pfm")).string());
            const auto& image=it->second; cv::Mat rgba(image.height,image.width,CV_8UC4,const_cast<uint8_t*>(image.rgba.data()));
            cv::Mat bgr; cv::cvtColor(rgba,bgr,cv::COLOR_RGBA2BGR); cv::imwrite((fs::path(o.output)/(s.id+".png")).string(),bgr);
        }
    }
    std::ofstream metrics(fs::path(o.output)/"metrics.json");
    metrics<<"{\"schema_version\":1,\"scope\":\"cloud_or_local_software_only\",\"cycles\":"<<frame
           <<",\"elapsed_s\":"<<double(monotonicNowNs()-started)/1e9<<",\"reloads\":"<<reloads<<",\"reload_failures\":"<<reloadFailures
           <<",\"eye_transition_ms\":"<<(camera?o.eyeTransitionMs:0)<<",\"renderer\":"<<renderer.metrics()<<",\"stream\":"<<publisher.metricsJson();
    if(camera) metrics<<",\"camera\":"<<cameraJson(camera->metrics());
    metrics<<"}\n";
    std::cout<<"completed cycles="<<frame<<" results="<<fs::absolute(o.output)<<'\n';
    return renderer.pending()?2:0;
} catch(const std::exception& e) { std::cerr<<"portal: "<<e.what()<<'\n'; return 1; }
