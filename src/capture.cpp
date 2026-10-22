#include "portal/capture.hpp"
#include "portal/tracking.hpp"
#include "tracking/latest_slot.hpp"
#include "tracking/detector_input.hpp"
#include "portal/yunet_model.hpp"
#include <opencv2/objdetect.hpp>
#include <memory>

#include <opencv2/calib3d.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/highgui.hpp>
#include <opencv2/videoio.hpp>
#include "portal/opencv_compat.hpp"
#if CV_VERSION_MAJOR < 5
#include <opencv2/features2d.hpp>
#endif
#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <utility>

namespace fs=std::filesystem;
namespace {
volatile std::sig_atomic_t stopping=0;
void stop(int) {stopping=1;}
struct Options {
    portal::CameraCaptureSettings camera;
    int cols=9,rows=6,count=12;
    double interval=2;
    std::string output,checkImage;
    bool probe=false,snapshot=false,preview=false;
    int compareWidth=0,compareHeight=0; // --compare-mode WxH
    std::string facesModel,facesManifest; // --probe --faces: YuNet on every 3rd frame, counts only
    bool recordVideo=false; // --record-video: OUTPUT/video.mkv (FFV1, lossless) + OUTPUT/frames.csv (capture times)
};
void usage() {
    std::cout<<"portal-capture: explicit uncalibrated camera acquisition\n"
      "--device PATH --width N --height N --fps HZ --timeout-s S (<=600)\n"
      "--decode-scale 1|2|4|8: save frames at width/scale x height/scale (calibrate the size the tracker decodes)\n"
      "--cols N --rows N (inner corners) --count N (6..100) --interval-s S\n"
      "--output NEW_DIRECTORY\n"
      "--probe: measure acquisition until timeout; no board, detection, or image files\n"
      "--snapshot: save frame.png after 1s of decoded frames; no board detection\n"
      "--preview: show live board capture and last detection status (Ubuntu desktop)\n"
      "--check-image PATH: offline board detection only; never opens a camera\n"
      "--list: the cameras and their capture modes (macOS: AVFoundation); never opens a camera\n"
      "--faces MODEL --model-manifest MANIFEST: with --probe, run the verified YuNet on every 3rd frame and report\n"
      "    frames with a face, the score and the detection time (no images, landmarks or positions are kept)\n"
      "--record-video: save the decoded frames losslessly (OUTPUT/video.mkv, FFV1) with each frame's capture time\n"
      "    (OUTPUT/frames.csv) until the timeout, for replaying the tracking offline (madoverse-video-track).\n"
      "    The video shows the face: keep it in local/ and delete it after use.\n"
      "--keep-frame-rate: the frame rate may not drop for exposure (V4L2 exposure_auto_priority 0; macOS fixed frame duration)\n"
      "--compare-mode WxH: one frame of --width x --height and one of WxH (after 1 s each, in memory only, no\n"
      "    --output), matched with ORB: the second mode's pixels as scale x first + offset, and the field of view\n"
      "    each covers (a mode that crops the sensor shows up as a smaller field)\n";
}
Options arguments(int argc,char** argv) {
    Options o;
    for(int i=1;i<argc;++i) {
        const std::string key=argv[i];
        if(key=="--help") {usage();std::exit(0);}
        if(key=="--list") {
            for(const auto& camera:portal::listCameraDevices()) {
                std::cout<<camera.device<<"  "<<camera.name<<'\n';
                for(const auto& mode:camera.modes)std::cout<<"    "<<mode<<'\n';
            }
            std::exit(0);
        }
        if(key=="--probe") {o.probe=true;continue;}
        if(key=="--snapshot") {o.snapshot=true;continue;}
        if(key=="--preview") {o.preview=true;continue;}
        if(key=="--keep-frame-rate") {o.camera.keepFrameRate=true;continue;}
        if(key=="--record-video") {o.recordVideo=true;continue;}
        if(i+1>=argc)throw std::runtime_error("missing argument: "+key);
        const std::string value=argv[++i];
        auto integer=[&] {size_t used=0;const int n=std::stoi(value,&used);if(used!=value.size())throw std::runtime_error("invalid integer: "+key);return n;};
        auto number=[&] {size_t used=0;const double n=std::stod(value,&used);if(used!=value.size())throw std::runtime_error("invalid number: "+key);return n;};
        if(key=="--device")o.camera.device=value;
        else if(key=="--width")o.camera.width=integer();
        else if(key=="--height")o.camera.height=integer();
        else if(key=="--decode-scale")o.camera.decodeScale=integer();
        else if(key=="--fps")o.camera.requestedFps=number();
        else if(key=="--timeout-s")o.camera.timeoutSeconds=number();
        else if(key=="--cols")o.cols=integer();
        else if(key=="--rows")o.rows=integer();
        else if(key=="--count")o.count=integer();
        else if(key=="--interval-s")o.interval=number();
        else if(key=="--output")o.output=value;
        else if(key=="--check-image")o.checkImage=value;
        else if(key=="--faces")o.facesModel=value;
        else if(key=="--model-manifest")o.facesManifest=value;
        else if(key=="--compare-mode") {
            const auto x=value.find('x');
            if(x==std::string::npos)throw std::runtime_error("--compare-mode needs WxH");
            o.compareWidth=std::stoi(value.substr(0,x));o.compareHeight=std::stoi(value.substr(x+1));
            if(!portal::tracking_detail::validCaptureDimensions(o.compareWidth,o.compareHeight))throw std::runtime_error("invalid --compare-mode");
        }
        else throw std::runtime_error("unknown argument: "+key);
    }
    if(!portal::tracking_detail::validCaptureDimensions(o.camera.width,o.camera.height)||
       o.cols<3||o.cols>100||o.rows<3||o.rows>100||o.count<6||o.count>100||
       !std::isfinite(o.interval)||o.interval<=0||o.interval>600||
       !std::isfinite(o.camera.requestedFps)||o.camera.requestedFps<=0||o.camera.requestedFps>1000||
       !std::isfinite(o.camera.timeoutSeconds)||o.camera.timeoutSeconds<=0||o.camera.timeoutSeconds>600)
        throw std::runtime_error("invalid dimensions, inner corners, count, rate, interval, or timeout");
    if(o.compareWidth) {
        if(!o.output.empty()||!o.checkImage.empty()||o.probe||o.snapshot||o.preview)
            throw std::runtime_error("--compare-mode keeps frames in memory only: no --output, --check-image, --probe, --snapshot or --preview");
        return o;
    }
    if(!o.facesModel.empty()&&(!o.probe||o.facesManifest.empty()))throw std::runtime_error("--faces needs --probe and --model-manifest");
    if(o.checkImage.empty()&&o.output.empty())throw std::runtime_error("capture requires --output NEW_DIRECTORY");
    if(!o.checkImage.empty()&&!o.output.empty())throw std::runtime_error("--check-image cannot be combined with --output");
    if(o.probe&&!o.checkImage.empty())throw std::runtime_error("--probe cannot be combined with --check-image");
    if(o.recordVideo&&(o.probe||o.snapshot||o.preview||!o.checkImage.empty()))
        throw std::runtime_error("--record-video cannot be combined with --probe, --snapshot, --preview or --check-image");
    if(o.snapshot&&(o.probe||o.preview||!o.checkImage.empty()))
        throw std::runtime_error("--snapshot cannot be combined with --probe, --preview, or --check-image");
    if(o.preview&&(o.probe||!o.checkImage.empty()))
        throw std::runtime_error("--preview requires board capture, not --probe or --check-image");
#if !defined(__APPLE__) // macOS: the preview is a Cocoa window of the logged-in desktop
    if(o.preview) {
        const auto display=[](const char* name) {const char* value=std::getenv(name);return value&&*value;};
        if(!display("DISPLAY")&&!display("WAYLAND_DISPLAY"))
            throw std::runtime_error("--preview requires an Ubuntu desktop display; use --snapshot for a local image without a window");
    }
#endif
    return o;
}
bool board(const cv::Mat& image,const Options& o,std::vector<cv::Point2f>* detected=nullptr) {
    std::vector<cv::Point2f> corners;
    const bool found=cv::findChessboardCornersSB(image,{o.cols,o.rows},corners,cv::CALIB_CB_NORMALIZE_IMAGE)&&
                     corners.size()==size_t(o.cols*o.rows);
    if(detected) {*detected=found?std::move(corners):std::vector<cv::Point2f>{};}
    return found;
}
class CameraPreview {
    bool opened_=false;
    const std::string title_="Portal calibration camera";
public:
    ~CameraPreview() {if(opened_)try {cv::destroyWindow(title_);}catch(const cv::Exception&) {}}
    bool show(const cv::Mat& image,const Options& o,int saved,const std::string& status,
              const std::vector<cv::Point2f>& currentCorners) {
        if(!opened_) {cv::namedWindow(title_,cv::WINDOW_NORMAL);opened_=true;}
        // Only this copy is annotated. Saved calibration PNGs remain raw.
        cv::Mat view=image.clone();
        if(!currentCorners.empty())cv::drawChessboardCorners(view,{o.cols,o.rows},currentCorners,true);
        if(view.cols>960)cv::resize(view,view,{960,std::max(1,int(std::lround(view.rows*960.0/view.cols)))});
        cv::rectangle(view,{0,0},{view.cols-1,std::min(56,view.rows-1)},{0,0,0},cv::FILLED);
        cv::putText(view,"Last check: "+status,{8,21},cv::FONT_HERSHEY_SIMPLEX,.55,{255,255,255},1,cv::LINE_AA);
        cv::putText(view,"Saved "+std::to_string(saved)+"/"+std::to_string(o.count)+" | ESC/Q: stop",
                    {8,44},cv::FONT_HERSHEY_SIMPLEX,.55,{255,255,255},1,cv::LINE_AA);
        cv::imshow(title_,view);
        const int key=cv::waitKey(1)&255;
        return key!=27&&key!='q'&&key!='Q'&&cv::getWindowProperty(title_,cv::WND_PROP_VISIBLE)>=1;
    }
};
void report(const Options& o,int saved,const std::string& result,const std::string& diagnostic,
            const portal::CameraCaptureSummary& summary) {
    cv::FileStorage file((fs::path(o.output)/"session.json").string(),cv::FileStorage::WRITE|cv::FileStorage::FORMAT_JSON);
    if(!file.isOpened())throw std::runtime_error("cannot write capture session metadata");
    file<<"schema_version"<<1<<"scope"<<(o.probe?"uncalibrated_camera_probe":
          (o.snapshot?"uncalibrated_camera_snapshot":"uncalibrated_checkerboard_acquisition"))
        <<"calibrated"<<0<<"probe_only"<<int(o.probe)<<"snapshot_only"<<int(o.snapshot)
        <<"preview_enabled"<<int(o.preview)<<"result"<<result<<"diagnostic"<<diagnostic<<"device"<<o.camera.device
        <<"requested_width_px"<<o.camera.width<<"requested_height_px"<<o.camera.height<<"decode_scale"<<o.camera.decodeScale
        <<"requested_fps"<<o.camera.requestedFps<<"pixel_format"<<summary.pixelFormat
        <<"inner_cols"<<o.cols<<"inner_rows"<<o.rows<<"requested_images"<<(o.probe?0:(o.snapshot?1:o.count))
        <<"snapshot_warmup_s"<<(o.snapshot?1:0)
        <<"saved_images"<<saved<<"decoded_frames"<<double(summary.decoded)
        <<"dequeued_frames"<<double(summary.dequeued)<<"elapsed_s"<<summary.elapsedSeconds
        <<"observed_decoded_hz"<<(summary.elapsedSeconds>0?double(summary.decoded)/summary.elapsedSeconds:0)
        <<"observed_dequeued_hz"<<(summary.elapsedSeconds>0?double(summary.dequeued)/summary.elapsedSeconds:0);
}
// One frame of each mode (after 1 s, so exposure settles), kept in memory only.
cv::Mat grab(const Options& o,int width,int height) {
    portal::CameraCaptureSettings settings=o.camera;
    settings.width=width;settings.height=height;settings.decodeScale=1;settings.timeoutSeconds=15;
    cv::Mat kept;int64_t first=0;
    portal::captureCameraFrames(settings,[&](const cv::Mat& image,int64_t received) {
        if(!first)first=received;
        if(double(received-first)*1e-9<1)return true;
        kept=image.clone();return false;
    },[] {return stopping!=0;});
    if(kept.empty())throw std::runtime_error("no frame of "+std::to_string(width)+"x"+std::to_string(height)+" before the timeout");
    return kept;
}
int compareModes(const Options& o) {
    std::cout<<"Comparing "<<o.camera.width<<'x'<<o.camera.height<<" with "<<o.compareWidth<<'x'<<o.compareHeight
             <<" on "<<o.camera.device<<"; frames stay in memory, nothing is saved. Keep the camera still.\n"<<std::flush;
    const cv::Mat a=grab(o,o.camera.width,o.camera.height),b=grab(o,o.compareWidth,o.compareHeight);
    cv::Mat ga,gb;cv::cvtColor(a,ga,cv::COLOR_BGR2GRAY);cv::cvtColor(b,gb,cv::COLOR_BGR2GRAY);
    auto orb=cv::ORB::create(5000);
    std::vector<cv::KeyPoint> ka,kb;cv::Mat da,db;
    orb->detectAndCompute(ga,cv::noArray(),ka,da);orb->detectAndCompute(gb,cv::noArray(),kb,db);
    if(da.empty()||db.empty())throw std::runtime_error("no ORB features (a dark or blank view?)");
    std::vector<cv::DMatch> matches;cv::BFMatcher(cv::NORM_HAMMING,true).match(da,db,matches);
    std::vector<cv::Point2f> pa,pb;
    for(const auto& m:matches) {pa.push_back(ka[m.queryIdx].pt);pb.push_back(kb[m.trainIdx].pt);}
    if(pa.size()<20)throw std::runtime_error("too few matches ("+std::to_string(pa.size())+"); point the camera at a textured, still view");
    std::vector<uchar> inliers;
    const cv::Mat m=cv::estimateAffinePartial2D(pa,pb,inliers,cv::RANSAC,2.0);
    if(m.empty())throw std::runtime_error("no consistent relation between the two modes");
    const double scale=std::hypot(m.at<double>(0,0),m.at<double>(1,0)),angle=std::atan2(m.at<double>(1,0),m.at<double>(0,0))*180/CV_PI;
    const double tx=m.at<double>(0,2),ty=m.at<double>(1,2);
    const int used=int(std::count(inliers.begin(),inliers.end(),1));
    // The second mode's frame in the first mode's pixels: what it shows beyond (or inside) the first.
    const double x0=(0-tx)/scale,x1=(o.compareWidth-tx)/scale,y0=(0-ty)/scale,y1=(o.compareHeight-ty)/scale;
    std::cout<<std::fixed<<std::setprecision(4)
             <<o.compareWidth<<'x'<<o.compareHeight<<" = "<<scale<<" x "<<o.camera.width<<'x'<<o.camera.height
             <<" + ("<<std::setprecision(1)<<tx<<", "<<ty<<"), rotation "<<std::setprecision(3)<<angle<<" deg; "
             <<used<<" of "<<pa.size()<<" matches agree\n"<<std::setprecision(1)
             <<"In "<<o.camera.width<<'x'<<o.camera.height<<" pixels the second mode spans x "<<x0<<".."<<x1<<", y "<<y0<<".."<<y1
             <<std::setprecision(3)<<" (width x"<<(x1-x0)/o.camera.width<<", height x"<<(y1-y0)/o.camera.height<<" of the first)\n";
    return 0;
}
}
int main(int argc,char** argv) try {
    const auto o=arguments(argc,argv);
#if defined(__APPLE__) // Homebrew's OpenCV (docs/madoverse/macos-port.md)
    if(std::string(CV_VERSION)!=cv::getVersionString())
        throw std::runtime_error("capture utility requires matching OpenCV headers and runtime");
#else
    if(std::string(CV_VERSION)!="4.6.0"||cv::getVersionString()!="4.6.0")
        throw std::runtime_error("capture utility requires OpenCV 4.6.0 headers and runtime");
#endif
    if(o.compareWidth) {std::signal(SIGINT,stop);std::signal(SIGTERM,stop);return compareModes(o);}
    if(!o.checkImage.empty()) {
        const auto image=cv::imread(o.checkImage,cv::IMREAD_COLOR);
        if(image.empty())throw std::runtime_error("cannot read check image");
        if(!board(image,o))throw std::runtime_error("complete checkerboard not detected");
        std::cout<<"PASS offline checkerboard "<<o.cols<<'x'<<o.rows<<"; no camera opened\n";
        return 0;
    }
    // A private, new directory prevents overwrites and keeps local photos private.
    umask(0077);
    const fs::path directory=o.output;
    if(fs::exists(directory))throw std::runtime_error("output directory already exists; choose a new path");
    if(!directory.parent_path().empty())fs::create_directories(directory.parent_path());
    if(!fs::create_directory(directory))throw std::runtime_error("cannot create new private output directory");
    std::signal(SIGINT,stop);std::signal(SIGTERM,stop);
    int saved=0;int64_t lastAttempt=0,snapshotFirstNs=0;
    CameraPreview preview;
    std::string lastCheck="not checked yet";
    portal::CameraCaptureSummary summary;
    // --faces: the tracker's detector input (640 px wide) and the verified model.
    cv::Ptr<cv::FaceDetectorYN> detector;
    std::unique_ptr<portal::tracking_detail::DetectorInput> detectorInput;
    uint64_t probeFrames=0,faceChecks=0,faceFrames=0;double scoreSum=0,detectMsSum=0,detectMsMax=0;
    cv::VideoWriter videoWriter;std::ofstream frameTimes;uint64_t recorded=0; // --record-video
    if(!o.facesModel.empty()) {
        portal::verifyYunetModel(o.facesModel,o.facesManifest);
        detectorInput=std::make_unique<portal::tracking_detail::DetectorInput>(o.camera.width/o.camera.decodeScale,o.camera.height/o.camera.decodeScale,640);
        detector=cv::FaceDetectorYN::create(o.facesModel,"",detectorInput->size,0.6f);
    }
    std::cout<<"Opening "<<o.camera.device<<" at requested "<<o.camera.width<<'x'<<o.camera.height
             <<(o.probe?"; acquisition probe only, no images will be saved.\n":
                o.recordVideo?"; recording the frames losslessly until the timeout (Ctrl-C stops).\n":
                (o.snapshot?"; save one raw frame after 1s; no board detection.\n":
                            "; hold the complete board in view and change its pose between saves.\n"))<<std::flush;
    try {
        summary=portal::captureCameraFrames(o.camera,[&](const cv::Mat& image,int64_t received) {
            if(stopping)return false;
            if(o.recordVideo) {
                if(!videoWriter.isOpened()) {
                    videoWriter.open((directory/"video.mkv").string(),cv::CAP_FFMPEG,cv::VideoWriter::fourcc('F','F','V','1'),
                                     o.camera.requestedFps,image.size(),true);
                    if(!videoWriter.isOpened())throw std::runtime_error("cannot open the lossless video writer (OpenCV FFmpeg, FFV1)");
                    frameTimes.open(directory/"frames.csv");
                    frameTimes<<"frame,capture_ns\n";
                }
                videoWriter.write(image);
                frameTimes<<recorded++<<','<<received<<'\n';
                return true;
            }
            if(o.probe&&detector&&probeFrames++%3==0) {
                const int64_t started=portal::monotonicNowNs();
                cv::Mat faces;detector->detect(detectorInput->prepare(image),faces);
                const double ms=double(portal::monotonicNowNs()-started)*1e-6;
                ++faceChecks;detectMsSum+=ms;detectMsMax=std::max(detectMsMax,ms);
                if(faces.rows>0) {++faceFrames;scoreSum+=faces.at<float>(0,14);}
            }
            if(o.probe)return true;
            if(o.snapshot) {
                if(!snapshotFirstNs)snapshotFirstNs=received;
                if(double(received-snapshotFirstNs)*1e-9<1)return true;
                if(!cv::imwrite((directory/"frame.png").string(),image))throw std::runtime_error("cannot save camera snapshot");
                saved=1;return false;
            }
            std::vector<cv::Point2f> corners;
            if(o.preview&&!lastAttempt&&!preview.show(image,o,saved,"checking board...",corners)) {
                stopping=1;return false;
            }
            if(!lastAttempt||double(received-lastAttempt)*1e-9>=o.interval) {
                const bool detected=board(image,o,&corners);
                lastAttempt=portal::monotonicNowNs();
                lastCheck=detected?"BOARD FOUND":"NOT DETECTED - full board + white margin needed";
                if(!detected)std::cout<<"Complete board not detected; saved="<<saved<<'/'<<o.count<<'\n'<<std::flush;
                else {
                    std::ostringstream name;name<<"board-"<<std::setw(3)<<std::setfill('0')<<(saved+1)<<".png";
                    if(!cv::imwrite((directory/name.str()).string(),image))throw std::runtime_error("cannot save calibration image");
                    lastAttempt=portal::monotonicNowNs();++saved;
                    std::cout<<"Saved "<<name.str()<<" ("<<saved<<'/'<<o.count<<"); change angle/distance/position\n"<<std::flush;
                }
            }
            if(o.preview&&!preview.show(image,o,saved,lastCheck,corners))stopping=1;
            return !stopping&&saved<o.count;
        },[] {return stopping!=0;});
    } catch(const std::exception& error) {report(o,saved,"fail",error.what(),summary);throw;}
    if(o.recordVideo) {
        videoWriter.release();frameTimes.close();
        report(o,0,recorded?"video_saved":"incomplete",stopping?"interrupted":(recorded?"":"no frames before timeout"),summary);
        std::cout<<"Saved "<<recorded<<" frames losslessly to "<<fs::absolute(directory/"video.mkv")<<" with capture times in frames.csv; "
                 <<"it shows the face: delete it after use\n";
        return recorded?0:2;
    }
    if(o.snapshot) {
        const bool complete=saved==1;
        report(o,saved,complete?"snapshot_saved":"incomplete",stopping?"interrupted":
               (complete?"":"no snapshot after 1s warmup before timeout"),summary);
        std::cout<<"Saved "<<saved<<" diagnostic image; directory="<<fs::absolute(directory)
                 <<"; no board detection or calibration performed\n";
        return complete?0:2;
    }
    if(o.probe) {
        const bool complete=!stopping&&summary.decoded>0;
        report(o,0,complete?"acquisition_ok":"incomplete",stopping?"interrupted":
               (summary.decoded?"":"no decoded frames before timeout"),summary);
        if(detector)
            std::cout<<"YuNet "<<portal::requiredYunetModel().release<<" on "<<faceChecks<<" frames ("<<detectorInput->size.width<<'x'
                     <<detectorInput->size.height<<"): a face in "<<faceFrames<<", mean score "<<(faceFrames?scoreSum/faceFrames:0)
                     <<", detection "<<(faceChecks?detectMsSum/faceChecks:0)<<" ms mean, "<<detectMsMax<<" ms max\n";
        std::cout<<"Decoded "<<summary.decoded<<" frames in "<<summary.elapsedSeconds<<"s; format="<<summary.pixelFormat
                 <<"; observed decoded Hz="<<(summary.elapsedSeconds>0?double(summary.decoded)/summary.elapsedSeconds:0)
                 <<"; metadata="<<fs::absolute(directory/"session.json")
                 <<(summary.timing.empty()?"":"; "+summary.timing)
                 <<"; no images saved; calibration and face tracking have not been performed\n";
        return complete?0:2;
    }
    const bool complete=saved==o.count;
    report(o,saved,complete?"images_saved":"incomplete",stopping?"interrupted":"",summary);
    std::cout<<"Saved "<<saved<<'/'<<o.count<<" images; result="<<fs::absolute(directory)
             <<"; calibration has not been performed\n";
    return complete?0:2;
} catch(const std::exception& error) {std::cerr<<"portal-capture: "<<error.what()<<'\n';return 1;}
