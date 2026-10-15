#include "portal/tracking.hpp"
#include <opencv2/calib3d.hpp>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <unistd.h>

using namespace portal;
namespace {
void require(bool okay,const char* message) {if(!okay)throw std::runtime_error(message);}
bool near(Vec3 a,Vec3 b,double tolerance=1e-9) {return length(a-b)<tolerance;}
EyeCandidate candidate(Vec3 p={0,0,0.8}) {EyeCandidate c;c.eyeWorldM=p;return c;}
int64_t ns(double s) {return int64_t(std::llround(s*1e9));}
void filtering() {
    OneEuroFilter filter({1,0,1});require(near(filter.filter({0,0,0},0),{}),"first filter sample");
    // Analytic RC response with measured 100 ms interval, independent of a nominal render rate.
    const double expected=(2*CV_PI*.1)/(1+2*CV_PI*.1);
    require(std::abs(filter.filter({1,0,0},ns(.1)).x-expected)<1e-12,"One Euro actual timestamp RC response");
    require(near(filter.filter({3,2,1},ns(.05)),{3,2,1}),"time reversal resets filter");
    filter.reset();require(near(filter.filter({7,8,9},ns(2)),{7,8,9}),"explicit filter reset");
}
void states() {
    TrackingEngine t({0,0,.8});require(t.latest().state==TrackingState::unacquired,"unacquired state");
    auto s=t.process(1,ns(1),ns(1.005),{candidate()});
    require(s.state==TrackingState::tracking&&s.accepted&&s.targetGeneration==1,"initial single target acquisition");
    auto duplicate=t.process(1,ns(1),ns(1.01),{candidate({.2,0,.8})});
    require(near(duplicate.eyeFilteredWorldM,s.eyeFilteredWorldM),"duplicate input is never filtered");
    s=t.process(2,ns(1.1),ns(1.105),{});
    require(s.state==TrackingState::holding&&near(s.eyeFilteredWorldM,{0,0,.8}),"short loss holds exact last eye");
    s=t.advance(ns(1.21));require(s.state==TrackingState::waiting,"hold expires after 0.20 seconds");
    const auto generation=s.resetGeneration;
    s=t.advance(ns(1.8));require(s.resetGeneration==generation+1,"long loss invalidates temporal history");
    require(t.advance(ns(2)).resetGeneration==s.resetGeneration,"long loss invalidation happens once");
    for(int i=0;i<3;i++) {s=t.process(3+i,ns(2.1+i*.05),ns(2.105+i*.05),{candidate({.04,0,.8})});require(s.state==TrackingState::recovering,"three coherent recovery observations");}
    require(near(s.eyeFilteredWorldM,{0,0,.8}),"recovery waits for three observations before blending");
    s=t.process(6,ns(2.35),ns(2.355),{candidate({.04,0,.8})});
    require(s.eyeFilteredWorldM.x>0&&s.eyeFilteredWorldM.x<.04,"bounded recovery blend");
    s=t.process(7,ns(2.5),ns(2.505),{candidate({.04,0,.8})});
    require(s.state==TrackingState::tracking&&std::abs(s.eyeFilteredWorldM.x-.04)<1e-7,"recovery reaches tracking");
    auto bad=candidate();bad.eyeWorldM.x=std::numeric_limits<double>::quiet_NaN();
    s=t.process(8,ns(2.55),ns(2.555),{bad});require(!s.accepted&&s.rejectionReason=="nonfinite_observation","NaN rejected without contaminating eye");
    require(finite(s.eyeFilteredWorldM),"finite held eye after invalid input");
    auto a=candidate({.03,0,.8}),b=candidate({.05,0,.8});
    s=t.process(9,ns(2.6),ns(2.605),{a,b});require(s.state==TrackingState::waiting&&s.rejectionReason=="ambiguous_candidates","ambiguous candidates enter waiting");
    s=t.process(10,ns(2.65),ns(2.655),{candidate({1,0,.8})});
    require(!s.accepted&&s.rejectionReason=="target_mismatch"&&s.targetGeneration==1,"distant new target is never selected by size");
    const auto before=s.resetGeneration;
    s=t.process(11,ns(2.64),ns(2.67),{candidate()});
    require(!s.accepted&&s.rejectionReason=="timestamp_regression"&&s.resetGeneration>before,"reverse input timestamp resets filter and rejects");
    s=t.process(12,ns(2.7),ns(2.705),{candidate()},2);
    require(s.calibrationGeneration==2&&s.resetGeneration>before,"calibration generation invalidates history");
    const auto targets=s.targetGeneration;
    t.resetTarget();s=t.process(13,ns(3),ns(3.005),{candidate({1,0,.8})},2);
    require(s.accepted&&s.targetGeneration==targets+1,"explicit target reset permits a new session");
    s=t.process(14,ns(3.1),ns(3.105),{candidate({-1,0,.8})},3);
    require(s.accepted&&s.targetGeneration==targets+2,"new calibration restarts association in the new coordinate frame");
    TrackingEngine initial({0,0,.8});s=initial.process(1,ns(1),ns(1.005),{a,b});
    require(s.state==TrackingState::waiting&&s.targetGeneration==0,"initial multiple faces remain ambiguous");
    TrackingEngine gated({0,0,.8});gated.process(1,ns(1),ns(1.001),{candidate()});
    auto low=candidate();low.confidence=.1;s=gated.process(2,ns(1.05),ns(1.055),{low});require(s.rejectionReason=="low_confidence","confidence gate");
    auto depth=candidate();depth.cameraDepthM=-1;s=gated.process(3,ns(1.1),ns(1.105),{depth});require(s.rejectionReason=="behind_camera","positive camera depth gate");
    auto yaw=candidate();yaw.yawDegrees=90;s=gated.process(4,ns(1.15),ns(1.155),{yaw});require(s.rejectionReason=="head_orientation","orientation gate");
    auto reproj=candidate();reproj.reprojectionRmsPx=7;s=gated.process(5,ns(1.2),ns(1.205),{reproj});require(s.rejectionReason=="reprojection_error","reprojection gate");
    TrackingEngine speed({0,0,.8});speed.process(1,ns(1),ns(1.001),{candidate()});
    s=speed.process(2,ns(1.01),ns(1.015),{candidate({.1,0,.8})});require(s.rejectionReason=="implausible_speed","actual elapsed time speed gate");
    TrackingEngine gap({0,0,.8});const auto first=gap.process(1,ns(1),ns(1.001),{candidate()});
    s=gap.process(2,ns(2),ns(2.001),{candidate()});
    require(s.state==TrackingState::recovering&&s.resetGeneration==first.resetGeneration+1,"long input gap triggers recovery without render tick callbacks");
}
void pose() {
    TrackingCalibration c;c.imageWidth=1280;c.imageHeight=720;c.cameraMatrix={900,0,640,0,900,360,0,0,1};c.distortion={-.05,.01,0,0,0};
    // A proper camera-to-world rotation swaps camera-down to world-up, forward to world-back.
    c.worldFromCamera=Mat4::identity();c.worldFromCamera.m[5]=-1;c.worldFromCamera.m[10]=-1;c.worldFromCamera.m[12]=.1;c.worldFromCamera.m[13]=.2;c.worldFromCamera.m[14]=1.5;
    c.eyeHeadM={.002,-.03,-.02};c.faceScale=1.07;
    const cv::Matx33d K(c.cameraMatrix.data());
    for(double yaw:{-.7,0.,.7}) for(double z:{.5,1.1}) {
        const cv::Vec3d r(.07,yaw,-.03),t(.06,-.04,z);cv::Matx33d R;cv::Rodrigues(r,R);
        std::vector<cv::Point3d> object;for(auto p:c.facePointsHeadM) {p=p*c.faceScale;object.emplace_back(p.x,p.y,p.z);}
        std::vector<cv::Point2d> projected;cv::projectPoints(object,r,t,K,c.distortion,projected);
        std::array<std::array<double,2>,5> pixels;
        for(size_t i=0;i<5;i++)pixels[i]={projected[i].x,projected[i].y};
        const auto estimated=estimateFacePose(c,pixels);require(estimated.valid,"synthetic PnP succeeds");
        auto eh=c.eyeHeadM*c.faceScale;const auto ec=R*cv::Vec3d(eh.x,eh.y,eh.z)+t;
        const Vec3 expected{ec[0]+.1,-ec[1]+.2,-ec[2]+1.5};
        require(near(estimated.eyeWorldM,expected,1e-5),"EPNP -> ITERATIVE -> T_W_C T_C_H eye_H matches known pose");
        require(estimated.reprojectionRmsPx<1e-5,"synthetic PnP subpixel reprojection");
        require(length(estimated.eyeWorldM-Vec3{t[0],t[1],t[2]})>.05,"eye position does not equal tvec");
    }
    auto invalid=c;for(auto& p:invalid.facePointsHeadM)p.z=0;
    bool rejected=false;try {validateTrackingCalibration(invalid);}catch(...) {rejected=true;}require(rejected,"coplanar five-point model rejected");
    invalid=c;invalid.imageWidth=8192;invalid.imageHeight=8192;rejected=false;
    try {validateTrackingCalibration(invalid);}catch(...) {rejected=true;}require(rejected,"excessive camera pixel count rejected before device access");
    std::array<std::array<double,2>,5> bad{};bad[0][0]=std::numeric_limits<double>::infinity();require(!estimateFacePose(c,bad).valid,"nonfinite landmark rejected");
    const auto fixture=loadTrackingCalibration("config/sample/tracking-calibration.sample.json");require(fixture.approximate,"sample calibration remains approximate");
}
void replay() {
    const std::string path="/tmp/portal-tracking-test-"+std::to_string(getpid())+".csv";
    {
        EyeLog log(path);TrackingEngine t({0,0,.8});
        for(int i=0;i<5;i++) {auto s=t.process(i+1,ns(1+i*.1),ns(1.005+i*.1),{candidate({i*.01,0,.8})});if(i==2)s.rejectionReason="test, quoted \"reason\"";log.write(s);}
    }
    EyeReplay r(path);require(r.samples().size()==5&&r.durationNs()==ns(.4),"CSV roundtrip count and exact nanoseconds");
    require(r.at(0).sequence==1&&r.at(ns(.099)).sequence==1&&r.at(ns(.1)).sequence==2&&r.at(ns(100)).sequence==5,"replay uses most recent event without interpolation");
    require(r.at(ns(.2)).rejectionReason=="test, quoted \"reason\"","CSV quoted reasons roundtrip");
    std::remove(path.c_str());
    const auto sample=EyeReplay("config/sample/eye-trajectory.csv");require(sample.samples().size()>20,"synthetic multi-motion replay fixture");
}
void modelGate() {
    // Every case ends before camera access. FIPS SHA-256 vectors verify short and multiblock hashing.
    CameraTrackerOptions missing;
    bool absent=false;try {CameraTracker tracker(missing);tracker.start();}catch(const std::exception& e) {absent=std::string(e.what()).find("local YuNet model")!=std::string::npos;}
    require(absent,"missing model fails explicitly without startup download or camera open");
    CameraTrackerOptions huge;huge.width=8192;huge.height=8192;
    bool bounded=false;try {CameraTracker tracker(huge);tracker.start();}catch(const std::exception& e) {bounded=std::string(e.what()).find("at most 16777216 pixels")!=std::string::npos;}
    require(bounded,"oversized camera options rejected before model or camera access");
    const auto directory=std::filesystem::path("/tmp")/("portal-model-gate-"+std::to_string(getpid()));
    std::filesystem::create_directories(directory);
    CameraTrackerOptions options;options.modelPath=(directory/"face_detection_yunet_2022mar.onnx").string();options.modelManifestPath=(directory/"manifest.txt").string();
    const auto attempt=[&](const std::string& data,const std::string& digest) {
        {std::ofstream file(options.modelPath,std::ios::binary);file<<data;}
        {std::ofstream file(options.modelManifestPath);file<<"model_filename=face_detection_yunet_2022mar.onnx\nsource_commit=7e062e54cf5410c09b795ff71b4a255e58498c79\nsha256="<<digest<<'\n';}
        try {CameraTracker tracker(options);tracker.start();}catch(const std::exception& e) {return std::string(e.what());}
        return std::string("unexpected start");
    };
    const auto abc=std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    require(attempt("abc",abc).find("requires measured or explicitly approximate tracking calibration")!=std::string::npos,"SHA-256 abc vector verified before calibration gate");
    require(attempt(std::string(1000000,'a'),"cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0").find("requires measured or explicitly approximate tracking calibration")!=std::string::npos,"SHA-256 million-a multiblock vector");
    require(attempt("abc",std::string(64,'1')).find("SHA-256 mismatch")!=std::string::npos,"modified model digest rejected");
    std::filesystem::remove_all(directory);
}
void runtimeConfig() {
    const auto config=loadTrackingConfig("config/sample/tracking-runtime.json");
    require(config.recoveryObservations==3&&config.filter.beta==4&&std::abs(config.holdSeconds-.2)<1e-9,"runtime settings load exact values");
    std::ifstream source("config/sample/tracking-runtime.json");const std::string baseline((std::istreambuf_iterator<char>(source)),{});
    const auto path="/tmp/portal-runtime-test-"+std::to_string(getpid())+".json";
    for(const std::string replacement:{"-1.0","1e999","\"fast\""}) {
        auto malformed=baseline;const auto offset=malformed.find("\"max_speed_mps\": 3.0");require(offset!=std::string::npos,"runtime fixture mutation target exists");
        malformed.replace(offset,std::string("\"max_speed_mps\": 3.0").size(),"\"max_speed_mps\": "+replacement);
        {std::ofstream out(path);out<<malformed;}
        bool rejected=false;try {loadTrackingConfig(path);}catch(...) {rejected=true;}require(rejected,"negative, nonfinite, and mistyped runtime limits rejected");
    }
    std::remove(path.c_str());
}
}
int main() {
    try {filtering();states();pose();replay();modelGate();runtimeConfig();std::cout<<"T11 PASS: timestamps, loss/recovery, association, gates, One Euro, synthetic PnP, CSV replay, model SHA-256, runtime configuration (no camera opened)\n";return 0;}
    catch(const std::exception& e) {std::cerr<<"tracking test failed: "<<e.what()<<'\n';return 1;}
}
