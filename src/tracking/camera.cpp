#include "portal/tracking.hpp"
#include "portal/capture.hpp"
#include "latest_slot.hpp"
#include "detector_input.hpp"
#include "portal/landmark_flow.hpp"
#include "portal/face_landmarker.hpp"
#include "portal/face_mesh.hpp"
#include "portal/hand_tracker.hpp"
#include "portal/yunet_model.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#ifdef __linux__
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include "camera_avfoundation.hpp"
#endif

namespace portal {
namespace {
// SHA-256 (FIPS 180-4); local streaming verification, no shell or model download.
class Sha256 {
    uint32_t h_[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    std::array<unsigned char,64> block_{};size_t used_=0;uint64_t bytes_=0;
    static uint32_t rotate(uint32_t x,int n) {return (x>>n)|(x<<(32-n));}
    void transform() {
        static constexpr uint32_t k[64]={
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];for(int i=0;i<16;i++)w[i]=(uint32_t(block_[i*4])<<24)|(uint32_t(block_[i*4+1])<<16)|(uint32_t(block_[i*4+2])<<8)|block_[i*4+3];
        for(int i=16;i<64;i++) {auto a=w[i-15],b=w[i-2];w[i]=w[i-16]+(rotate(a,7)^rotate(a,18)^(a>>3))+w[i-7]+(rotate(b,17)^rotate(b,19)^(b>>10));}
        uint32_t a=h_[0],b=h_[1],c=h_[2],d=h_[3],e=h_[4],f=h_[5],g=h_[6],h=h_[7];
        for(int i=0;i<64;i++) {
            auto t1=h+(rotate(e,6)^rotate(e,11)^rotate(e,25))+((e&f)^(~e&g))+k[i]+w[i];
            auto t2=(rotate(a,2)^rotate(a,13)^rotate(a,22))+((a&b)^(a&c)^(b&c));
            h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
        }
        h_[0]+=a;h_[1]+=b;h_[2]+=c;h_[3]+=d;h_[4]+=e;h_[5]+=f;h_[6]+=g;h_[7]+=h;
    }
public:
    void update(const unsigned char* data,size_t count) {
        bytes_+=count;while(count) {const size_t n=std::min(count,64-used_);std::memcpy(block_.data()+used_,data,n);used_+=n;data+=n;count-=n;if(used_==64) {transform();used_=0;}}
    }
    std::string finish() {
        const uint64_t bits=bytes_*8;block_[used_++]=0x80;
        if(used_>56) {std::fill(block_.begin()+used_,block_.end(),0);transform();used_=0;}
        std::fill(block_.begin()+used_,block_.begin()+56,0);
        for(int i=0;i<8;i++)block_[63-i]=static_cast<unsigned char>(bits>>(8*i));
        transform();
        std::ostringstream out;out<<std::hex<<std::setfill('0');for(auto v:h_)out<<std::setw(8)<<v;return out.str();
    }
};
std::map<std::string,std::string> readManifest(const std::string& path,const std::string& what) {
    std::ifstream manifest(path);
    if(!manifest)throw std::runtime_error("cannot read "+what+" manifest: "+path);
    std::map<std::string,std::string> fields;std::string line;
    while(std::getline(manifest,line)) {
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(line.empty()||line[0]=='#')continue;
        const auto pos=line.find('=');if(pos==std::string::npos||pos==0||pos+1==line.size())throw std::runtime_error(what+" manifest requires key=value lines");
        if(!fields.emplace(line.substr(0,pos),line.substr(pos+1)).second)throw std::runtime_error("duplicate "+what+" manifest key");
    }
    return fields;
}
std::string fileSha256(const std::string& path,const std::string& what) {
    std::ifstream model(path,std::ios::binary);if(!model)throw std::runtime_error("local "+what+" model is absent: "+path);
    Sha256 sha;std::array<unsigned char,65536> bytes;
    while(model) {model.read(reinterpret_cast<char*>(bytes.data()),bytes.size());sha.update(bytes.data(),size_t(model.gcount()));}
    if(!model.eof())throw std::runtime_error("failed reading local "+what+" model");
    return sha.finish();
}
std::string verifyModel(const CameraTrackerOptions& options) {
    if(options.modelPath.empty()||options.modelManifestPath.empty())
        throw std::runtime_error("camera mode requires a local YuNet model and verified model manifest; no startup download is performed");
    std::ifstream manifest(options.modelManifestPath);
    if(!manifest)throw std::runtime_error("cannot read YuNet manifest: "+options.modelManifestPath);
    std::map<std::string,std::string> fields;std::string line;
    while(std::getline(manifest,line)) {
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(line.empty()||line[0]=='#')continue;
        const auto pos=line.find('=');if(pos==std::string::npos||pos==0||pos+1==line.size())throw std::runtime_error("YuNet manifest requires key=value lines");
        if(!fields.emplace(line.substr(0,pos),line.substr(pos+1)).second)throw std::runtime_error("duplicate YuNet manifest key");
    }
    // The release this OpenCV reads (yunet_model.hpp): 2022mar with 4.6, 2023mar from 4.8 (macOS).
    const YunetModel required=requiredYunetModel();
    const std::string modelName=required.filename,commit=required.sourceCommit;
    if(fields["model_filename"]!=modelName||std::filesystem::path(options.modelPath).filename()!=modelName||fields["source_commit"]!=commit)
        throw std::runtime_error("YuNet manifest must pin "+modelName+" from OpenCV Zoo commit "+commit+" (the release OpenCV "+CV_VERSION+" reads)");
    auto expected=fields["sha256"];
    if(expected.size()!=64||!std::all_of(expected.begin(),expected.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');})||expected==std::string(64,'0'))
        throw std::runtime_error("YuNet manifest requires the actual lowercase SHA-256 of the verified local model (no placeholder)");
    std::ifstream model(options.modelPath,std::ios::binary);if(!model)throw std::runtime_error("local YuNet model is absent: "+options.modelPath);
    Sha256 sha;std::array<unsigned char,65536> bytes;
    while(model) {model.read(reinterpret_cast<char*>(bytes.data()),bytes.size());sha.update(bytes.data(),size_t(model.gcount()));}
    if(!model.eof())throw std::runtime_error("failed reading local YuNet model");
    const auto actual=sha.finish();if(actual!=expected)throw std::runtime_error("YuNet model SHA-256 mismatch; expected "+expected+", actual "+actual);
    return actual;
}

void validateCaptureConditions(const CameraTrackerOptions& o) {
    if(o.pixelFormat!="auto"&&o.pixelFormat!="MJPG"&&o.pixelFormat!="YUYV")throw std::runtime_error("pixel format must be auto, MJPG or YUYV");
    if(o.exposureMode!="unchanged"&&o.exposureMode!="auto"&&o.exposureMode!="manual")throw std::runtime_error("exposure must be unchanged, auto or manual");
    if(o.exposureMode=="manual"&&(o.exposureAbsolute<1||o.exposureAbsolute>100000))throw std::runtime_error("manual exposure requires exposure_absolute 1..100000 (100 us units)");
    if(o.detectInterval<1||o.detectInterval>30)throw std::runtime_error("detect interval must be 1..30");
    if(o.decodeScale!=1&&o.decodeScale!=2&&o.decodeScale!=4&&o.decodeScale!=8)throw std::runtime_error("decode scale must be 1, 2, 4 or 8");
    if(o.width%o.decodeScale!=0||o.height%o.decodeScale!=0)throw std::runtime_error("capture width and height must be divisible by the decode scale");
}

#ifdef __linux__
int v4l2Ioctl(int fd,unsigned long request,void* data) {int result;do {result=ioctl(fd,request,data);}while(result<0&&errno==EINTR);return result;}
class CameraCapture {
    struct Buffer {void* data=MAP_FAILED;size_t length=0;};
    int fd_=-1;bool streaming_=false;std::vector<Buffer> buffers_;
    uint32_t format_=0,bytesPerLine_=0;int width_=0,height_=0,scale_=1;
    std::string controls_;
    void check(int result,const char* operation) {if(result<0)throw std::runtime_error(std::string("V4L2 ")+operation+": "+std::strerror(errno));}
    // Sets a control and reads it back. A camera without the control is reported, not an error:
    // the measured capture rate and the jitter tell whether the conditions were met.
    bool setControl(uint32_t id,int32_t value,int32_t& actual) {
        v4l2_control control{};control.id=id;control.value=value;
        if(v4l2Ioctl(fd_,VIDIOC_S_CTRL,&control)<0)return false;
        control=v4l2_control{};control.id=id;
        if(v4l2Ioctl(fd_,VIDIOC_G_CTRL,&control)<0)return false;
        actual=control.value;return true;
    }
    void applyExposure(const CameraTrackerOptions& options) {
        std::ostringstream out;int32_t actual=0;
        if(options.exposureMode=="manual") {
            const bool mode=setControl(V4L2_CID_EXPOSURE_AUTO,V4L2_EXPOSURE_MANUAL,actual)&&actual==V4L2_EXPOSURE_MANUAL;
            out<<"exposure=manual:"<<(mode?"accepted":"rejected");
            if(mode) {
                if(setControl(V4L2_CID_EXPOSURE_ABSOLUTE,options.exposureAbsolute,actual))out<<",absolute="<<actual;
                else out<<",absolute=rejected";
            }
        } else if(options.exposureMode=="auto") {
            // UVC cameras offer aperture priority as their automatic mode; others offer AUTO.
            const bool mode=(setControl(V4L2_CID_EXPOSURE_AUTO,V4L2_EXPOSURE_APERTURE_PRIORITY,actual)&&actual==V4L2_EXPOSURE_APERTURE_PRIORITY)||
                            (setControl(V4L2_CID_EXPOSURE_AUTO,V4L2_EXPOSURE_AUTO,actual)&&actual==V4L2_EXPOSURE_AUTO);
            out<<"exposure=auto:"<<(mode?"accepted":"rejected");
        } else out<<"exposure=unchanged";
        if(options.keepFrameRate) {
            const bool kept=setControl(V4L2_CID_EXPOSURE_AUTO_PRIORITY,0,actual)&&actual==0;
            out<<"; exposure_auto_priority=0:"<<(kept?"accepted":"rejected");
        }
        controls_=out.str();
    }
public:
    ~CameraCapture() {close();}
    void close() {
        if(fd_>=0&&streaming_) {v4l2_buf_type type=V4L2_BUF_TYPE_VIDEO_CAPTURE;v4l2Ioctl(fd_,VIDIOC_STREAMOFF,&type);}
        streaming_=false;for(auto b:buffers_)if(b.data!=MAP_FAILED)munmap(b.data,b.length);buffers_.clear();
        if(fd_>=0)::close(fd_);
        fd_=-1;
    }
    void open(const CameraTrackerOptions& options) {
        close();fd_=::open(options.device.c_str(),O_RDWR|O_NONBLOCK|O_CLOEXEC);
        if(fd_<0)throw std::runtime_error("cannot open camera "+options.device+": "+std::strerror(errno));
        v4l2_capability cap{};check(v4l2Ioctl(fd_,VIDIOC_QUERYCAP,&cap),"QUERYCAP");
        const uint32_t flags=(cap.capabilities&V4L2_CAP_DEVICE_CAPS)?cap.device_caps:cap.capabilities;
        if(!(flags&V4L2_CAP_VIDEO_CAPTURE)||!(flags&V4L2_CAP_STREAMING))throw std::runtime_error("camera requires V4L2 streaming video-capture support");
        v4l2_format fmt{};fmt.type=V4L2_BUF_TYPE_VIDEO_CAPTURE;
        bool supported=false;
        std::vector<uint32_t> formats{V4L2_PIX_FMT_MJPEG,V4L2_PIX_FMT_YUYV};
        if(options.pixelFormat=="MJPG")formats={V4L2_PIX_FMT_MJPEG};
        else if(options.pixelFormat=="YUYV")formats={V4L2_PIX_FMT_YUYV};
        for(uint32_t pixel:formats) {
            fmt.fmt.pix.width=uint32_t(options.width);fmt.fmt.pix.height=uint32_t(options.height);fmt.fmt.pix.pixelformat=pixel;fmt.fmt.pix.field=V4L2_FIELD_ANY;
            if(v4l2Ioctl(fd_,VIDIOC_S_FMT,&fmt)>=0&&fmt.fmt.pix.pixelformat==pixel) {supported=true;break;}
        }
        if(!supported)throw std::runtime_error(options.pixelFormat=="auto"?"camera supports neither requested MJPEG nor YUYV capture":
                                               "camera does not offer the requested pixel format "+options.pixelFormat);
        width_=int(fmt.fmt.pix.width);height_=int(fmt.fmt.pix.height);format_=fmt.fmt.pix.pixelformat;bytesPerLine_=fmt.fmt.pix.bytesperline;
        scale_=options.decodeScale;
        if(width_!=options.width||height_!=options.height)throw std::runtime_error("camera negotiated a different resolution; recalibrate that exact capture mode");
        if(format_==V4L2_PIX_FMT_YUYV&&(width_%2!=0||bytesPerLine_<uint32_t(width_*2)))throw std::runtime_error("invalid YUYV stride or width");
        v4l2_streamparm parm{};parm.type=V4L2_BUF_TYPE_VIDEO_CAPTURE;parm.parm.capture.timeperframe.numerator=1000;
        parm.parm.capture.timeperframe.denominator=uint32_t(std::llround(options.requestedFps*1000));
        // A rejected request is permitted: measured captureHz reports actual delivery, never this request.
        v4l2Ioctl(fd_,VIDIOC_S_PARM,&parm);
        applyExposure(options);
        v4l2_requestbuffers request{};request.count=4;request.type=V4L2_BUF_TYPE_VIDEO_CAPTURE;request.memory=V4L2_MEMORY_MMAP;
        check(v4l2Ioctl(fd_,VIDIOC_REQBUFS,&request),"REQBUFS");
        if(request.count<2||request.count>16)throw std::runtime_error("camera returned unsupported V4L2 buffer count");
        for(uint32_t i=0;i<request.count;i++) {
            v4l2_buffer b{};b.type=request.type;b.memory=request.memory;b.index=i;
            check(v4l2Ioctl(fd_,VIDIOC_QUERYBUF,&b),"QUERYBUF");
            void* ptr=mmap(nullptr,b.length,PROT_READ|PROT_WRITE,MAP_SHARED,fd_,b.m.offset);
            if(ptr==MAP_FAILED)throw std::runtime_error("camera mmap failed");
            buffers_.push_back({ptr,b.length});
            check(v4l2Ioctl(fd_,VIDIOC_QBUF,&b),"QBUF");
        }
        v4l2_buf_type type=V4L2_BUF_TYPE_VIDEO_CAPTURE;check(v4l2Ioctl(fd_,VIDIOC_STREAMON,&type),"STREAMON");streaming_=true;
    }
    std::string pixelFormat() const {return format_==V4L2_PIX_FMT_MJPEG?"MJPEG":"YUYV";}
    std::string timing() const {return "";}
    bool captureTimeKnown() const {return false;} // receipt time (SPEC 10.3)
    std::string controls() const {return controls_;}
    bool next(cv::Mat& frame,int64_t& received,uint64_t& drained) {
        pollfd p{fd_,POLLIN,0};const int polled=poll(&p,1,100);
        if(polled==0||(polled<0&&errno==EINTR))return false;
        check(polled,"poll");if(p.revents&(POLLERR|POLLHUP|POLLNVAL))throw std::runtime_error("camera disconnected or poll failed");
        v4l2_buffer newest{};bool have=false;drained=0;
        // Drain queued camera frames, keep only the most recently received buffer for decode.
        for(size_t i=0;i<buffers_.size();i++) {
            v4l2_buffer b{};b.type=V4L2_BUF_TYPE_VIDEO_CAPTURE;b.memory=V4L2_MEMORY_MMAP;
            if(v4l2Ioctl(fd_,VIDIOC_DQBUF,&b)<0) {if(errno==EAGAIN)break;check(-1,"DQBUF");}
            if(b.index>=buffers_.size()||b.bytesused>buffers_[b.index].length)throw std::runtime_error("invalid camera buffer");
            if(have)check(v4l2Ioctl(fd_,VIDIOC_QBUF,&newest),"QBUF discarded");
            newest=b;have=true;drained++;received=monotonicNowNs();
        }
        if(!have)return false;
        try {
            const auto buffer=buffers_[newest.index];
            if(format_==V4L2_PIX_FMT_MJPEG) {
                // A reduced decode scales in the DCT domain: a 2592x1944 frame decodes at half size in
                // about half the time of a full decode (SPEC 10.4, M12).
                const int flag=scale_==2?cv::IMREAD_REDUCED_COLOR_2:scale_==4?cv::IMREAD_REDUCED_COLOR_4:scale_==8?cv::IMREAD_REDUCED_COLOR_8:cv::IMREAD_COLOR;
                cv::Mat compressed(1,int(newest.bytesused),CV_8UC1,buffer.data);frame=cv::imdecode(compressed,flag);
            } else {
                if(newest.bytesused<uint64_t(bytesPerLine_)*height_)throw std::runtime_error("short YUYV camera frame");
                cv::Mat yuyv(height_,width_,CV_8UC2,buffer.data,bytesPerLine_);cv::cvtColor(yuyv,frame,cv::COLOR_YUV2BGR_YUY2);
                if(scale_>1) {cv::Mat full=frame;cv::resize(full,frame,cv::Size(width_/scale_,height_/scale_),0,0,cv::INTER_AREA);}
            }
        } catch(...) {v4l2Ioctl(fd_,VIDIOC_QBUF,&newest);throw;}
        check(v4l2Ioctl(fd_,VIDIOC_QBUF,&newest),"QBUF consumed");
        if(!frame.empty()&&(frame.cols!=width_/scale_||frame.rows!=height_/scale_))throw std::runtime_error("decoded camera dimensions differ from calibration");
        return !frame.empty();
    }
};
#elif defined(__APPLE__)
// AVFoundation (camera_avfoundation.mm): the camera delivers BGRA, so pixel_format is not a choice
// there; auto is accepted and MJPG/YUYV are refused. Exposure: unchanged or auto.
class CameraCapture {
    avfoundation::Capture capture_;
public:
    void open(const CameraTrackerOptions& options) {
        if(options.pixelFormat!="auto")throw std::runtime_error("pixel format "+options.pixelFormat+" is a V4L2 setting; use auto on macOS");
        avfoundation::CaptureRequest request;
        request.device=options.device;request.width=options.width;request.height=options.height;
        request.decodeScale=options.decodeScale;request.fps=options.requestedFps;
        request.exposureMode=options.exposureMode;request.keepFrameRate=options.keepFrameRate;
        capture_.open(request);
    }
    void close() {capture_.close();}
    std::string pixelFormat()const{return capture_.pixelFormat();}
    std::string controls()const{return capture_.controls();}
    std::string timing()const{return capture_.timing();}
    bool captureTimeKnown()const{return capture_.captureTimeKnown();}
    bool next(cv::Mat& frame,int64_t& received,uint64_t& drained){return capture_.next(frame,received,drained);}
};
#else
class CameraCapture {
public:
    void open(const CameraTrackerOptions&) {throw std::runtime_error("camera capture requires Linux V4L2 or macOS AVFoundation; replay is portable");}
    void close() {}
    std::string pixelFormat()const{return "unsupported";}
    std::string timing()const{return "";}
    bool captureTimeKnown()const{return false;}
    std::string controls()const{return "";}
    bool next(cv::Mat&,int64_t&,uint64_t&){return false;}
};
#endif
}

struct CameraTracker::Impl {
    CameraTrackerOptions options;TrackingCalibration calibration;TrackingEngine engine;
    // The decoded frame: the capture mode divided by the decode scale; the calibration is of this size.
    int frameWidth() const {return options.width/options.decodeScale;}
    int frameHeight() const {return options.height/options.decodeScale;}
    cv::Ptr<cv::FaceDetectorYN> detector;CameraCapture capture;
    std::unique_ptr<FaceLandmarker> landmarker;std::unique_ptr<FacePoseSolver> solver;
    std::unique_ptr<FaceMesh> mesh; // optional dense landmarks after the detector
    std::unique_ptr<HandTracker> hands; // optional hands after the face
    std::unique_ptr<EyeLog> observationLog;
    std::atomic<bool> stopping{true};std::thread captureThread,inferenceThread;
    mutable std::mutex resultMutex;
    struct Frame {cv::Mat pixels;uint64_t sequence=0;int64_t receivedNs=0;bool captureTimeKnown=false;};
    tracking_detail::LatestSlot<Frame> pending{tracking_detail::maxCapturePixels*3};
    TrackingMetrics counters;int64_t startedNs=0;
    explicit Impl(CameraTrackerOptions config):options(std::move(config)),engine(options.referenceEye,options.tracking) {}
    void failure(const std::string& message) {
        {std::lock_guard<std::mutex> lock(resultMutex);counters.diagnostic=message;}
        stopping=true;pending.close();
    }
    void captureLoop() {
        try {
            uint64_t sequence=0;
            while(!stopping) {
                Frame frame;uint64_t drained=0;
                if(!capture.next(frame.pixels,frame.receivedNs,drained))continue;
                frame.captureTimeKnown=capture.captureTimeKnown();
                sequence+=drained;frame.sequence=sequence;
                const int64_t receivedNs=frame.receivedNs;
                const size_t bytes=frame.pixels.total()*frame.pixels.elemSize();
                const auto result=pending.put(std::move(frame),bytes);
                using PutResult=tracking_detail::LatestSlot<Frame>::PutResult;
                if(result==PutResult::oversize)throw std::runtime_error("decoded camera frame exceeds pending byte limit");
                {std::lock_guard<std::mutex> lock(resultMutex);counters.captured+=drained;counters.captureOverwrites+=(drained?drained-1:0)+(result==PutResult::replaced?1:0);counters.newestCaptureNs=receivedNs;}
            }
        } catch(const std::exception& e) {failure(e.what());}
    }
    // Candidates for one frame (FaceLandmarker: detector frames, optical flow in between).
    // The hands in W: the model's metric points posed against the image points (SQPnP), the pinch
    // between the thumb and index tips and the palm between the wrist and the middle finger base.
    std::vector<HandPose> poseHands(const std::vector<TrackedHand>& found) {
        std::vector<HandPose> out;
        const cv::Matx33d K(calibration.cameraMatrix.data());
        const cv::Mat dist(calibration.distortion,true);
        for(const auto& h:found) {
            HandPose p;
            for(size_t i=0;i<21;i++)p.imagePx[i]={h.imagePx[i].x,h.imagePx[i].y};
            p.presence=h.presence;p.rightHanded=h.rightHanded;p.tracked=h.tracked;
            const cv::Point3f& thumb=h.metres[4];const cv::Point3f& index=h.metres[8];
            p.pinchM=cv::norm(thumb-index);
            std::vector<cv::Point3d> object;std::vector<cv::Point2d> image;
            for(size_t i=0;i<21;i++) {object.emplace_back(h.metres[i]);image.emplace_back(h.imagePx[i]);}
            cv::Vec3d rvec,tvec;
            try {p.posed=cv::solvePnP(object,image,K,dist,rvec,tvec,false,cv::SOLVEPNP_SQPNP)&&tvec[2]>0.05&&tvec[2]<3;}
            catch(const cv::Exception&) {p.posed=false;}
            if(p.posed) {
                cv::Matx33d R;cv::Rodrigues(rvec,R);
                auto toWorld=[&](const cv::Point3f& m) {
                    const cv::Vec3d c=R*cv::Vec3d(m.x,m.y,m.z)+tvec;
                    const auto w=calibration.worldFromCamera.apply({c[0],c[1],c[2],1});
                    return Vec3{w[0],w[1],w[2]};
                };
                p.pinchWorldM=toWorld((thumb+index)*0.5f);
                p.palmWorldM=toWorld((h.metres[0]+h.metres[9])*0.5f);
            }
            out.push_back(p);
        }
        return out;
    }
    std::vector<FlowFace> landmarks(const Frame& frame,bool& detected) {
        auto faces=landmarker->process(frame.pixels,detected);
        if(mesh) {
            for(auto& f:faces) mesh->refine(frame.pixels,f); // a face the mesh does not confirm keeps the detector's points
            if(faces.empty()) mesh->reset();
        }
        return faces;
    }
    void inferenceLoop() {
        try {
            const Vec3 rayOrigin{calibration.worldFromCamera.m[12],calibration.worldFromCamera.m[13],calibration.worldFromCamera.m[14]};
            while(!stopping) {
                auto taken=pending.waitTake();if(!taken||stopping)break;Frame frame=std::move(*taken);
                bool detected=true;
                const auto faces=landmarks(frame,detected);
                std::vector<std::array<std::array<double,2>,5>> points;
                std::vector<LandmarkVisibility> visibility;
                for(const auto& f:faces) {points.push_back(f.landmarksPx);visibility.push_back(f.visible);}
                const auto poses=solver->solve(points,visibility,frame.receivedNs);
                uint64_t partial=0;
                std::vector<EyeCandidate> candidates;
                uint64_t poseCandidates=0;double minRms=0,maxRms=0;
                for(size_t i=0;i<faces.size();i++) {
                    EyeCandidate candidate;
                    candidate.confidence=faces[i].confidence;candidate.hasImageGeometry=true;
                    candidate.rectanglePx=faces[i].rectanglePx;candidate.landmarksPx=faces[i].landmarksPx;
                    candidate.rayOriginWorldM=rayOrigin;candidate.hasRayOrigin=true;
                    candidate.landmarkVisible=faces[i].visible;candidate.landmarksFromFlow=faces[i].tracked;
                    candidate.nearImageEdge=faceNearImageEdge(faces[i].rectanglePx,frameWidth(),frameHeight())||faces[i].visibleCount()<5;
                    if(faces[i].visibleCount()<5)++partial;
                    const auto& pose=poses[i];
                    if(!pose.valid) {candidate.rejectionReason=pose.reason;candidates.push_back(candidate);continue;}
                    if(!poseCandidates++) minRms=maxRms=pose.reprojectionRmsPx;
                    else {minRms=std::min(minRms,pose.reprojectionRmsPx);maxRms=std::max(maxRms,pose.reprojectionRmsPx);}
                    candidate.eyeWorldM=pose.eyeWorldM;candidate.reprojectionRmsPx=pose.reprojectionRmsPx;candidate.reprojectionRmsM=pose.reprojectionRmsM;candidate.cameraDepthM=pose.cameraDepthM;candidate.yawDegrees=pose.yawDegrees;
                    candidates.push_back(candidate);
                }
                const int64_t completed=monotonicNowNs();
                if(options.onObservation)options.onObservation(frame.sequence,frame.receivedNs,completed,candidates,frame.captureTimeKnown);
                if(options.onPreview)options.onPreview(frame.pixels);
                if(hands&&options.onHands)options.onHands(frame.sequence,frame.receivedNs,monotonicNowNs(),poseHands(hands->process(frame.pixels)));
                EyeSample sample;
                {
                    std::lock_guard<std::mutex> lock(resultMutex);
                    sample=engine.process(frame.sequence,frame.receivedNs,completed,candidates,calibration.generation);
                    counters.lastObservation=sample;counters.faceCandidates=candidates.size();counters.poseCandidates=poseCandidates;
                    counters.minPoseReprojectionRmsPx=minRms;counters.maxPoseReprojectionRmsPx=maxRms;
                    counters.inferred++;if(sample.accepted)counters.accepted++;
                    if(detected)counters.detectedFrames++;else counters.flowFrames++;
                    counters.flowLost=landmarker->flow().lostFaces();counters.warmStarts=solver->warmStarts();
                    counters.detectionMisses=landmarker->flow().detectionMisses();counters.partialFaces+=partial;
                }
                if(observationLog)observationLog->write(sample);
            }
        } catch(const std::exception& e) {failure(e.what());}
    }
};
CameraTracker::CameraTracker(CameraTrackerOptions options):impl_(std::make_unique<Impl>(std::move(options))) {}
CameraTracker::~CameraTracker() {stop();}
void CameraTracker::start() {
    auto& p=*impl_;if(p.captureThread.joinable()||p.inferenceThread.joinable())throw std::runtime_error("camera tracker already started; stop before restart");
    if(!tracking_detail::validCaptureDimensions(p.options.width,p.options.height))
        throw std::runtime_error("camera dimensions require 1..8192 per side and at most 16777216 pixels");
    if(!std::isfinite(p.options.requestedFps)||p.options.requestedFps<=0||p.options.requestedFps>1000)
        throw std::runtime_error("invalid requested camera frame rate");
    validateCaptureConditions(p.options);
    const tracking_detail::DetectorInput input(p.frameWidth(),p.frameHeight(),p.options.detectorWidth);
    const std::string actualHash=verifyModel(p.options);
    if(p.options.calibrationPath.empty())throw std::runtime_error("camera mode requires measured or explicitly approximate tracking calibration");
    p.calibration=loadTrackingCalibration(p.options.calibrationPath);
    if(p.calibration.imageWidth!=p.frameWidth()||p.calibration.imageHeight!=p.frameHeight())
        throw std::runtime_error("camera mode/calibration resolution mismatch; no automatic K rescale is assumed");
    std::string handHash;
    if(!p.options.handDetectorPath.empty()) {
        handHash=verifyHandModels(p.options.handDetectorPath,p.options.handLandmarksPath,p.options.handManifestPath);
        p.hands=std::make_unique<HandTracker>(p.options.handDetectorPath,p.options.handLandmarksPath,1);
    }
    std::string meshHash;
    if(!p.options.faceMeshPath.empty()) {
        meshHash=verifyFaceMeshModel(p.options.faceMeshPath,p.options.faceMeshManifestPath);
        p.mesh=std::make_unique<FaceMesh>(p.options.faceMeshPath);
    }
    // Validate model loading before touching the physical camera.
    try {p.detector=cv::FaceDetectorYN::create(p.options.modelPath,"",input.size,float(p.options.tracking.minConfidence));}
    catch(const cv::Exception& e) {throw std::runtime_error(std::string("verified local YuNet model cannot be loaded with OpenCV "+std::string(CV_VERSION)+": ")+e.what());}
    if(!p.options.observationLogPath.empty())p.observationLog=std::make_unique<EyeLog>(p.options.observationLogPath);
    try {p.capture.open(p.options);}catch(...) {p.capture.close();throw;}
    p.landmarker=std::make_unique<FaceLandmarker>(p.detector,p.frameWidth(),p.frameHeight(),p.options.detectorWidth,p.options.detectInterval,
                                                 p.options.landmarkFusion);
    FacePoseSolverConfig solverConfig;solverConfig.warmStart=p.options.warmStartPose;
    p.solver=std::make_unique<FacePoseSolver>(p.calibration,solverConfig);
    p.startedNs=monotonicNowNs();p.counters={};p.counters.pixelFormat=p.capture.pixelFormat();p.counters.captureControls=p.capture.controls();
    p.counters.detectorWidth=input.size.width;p.counters.detectorHeight=input.size.height;
    p.counters.diagnostic="model_sha256="+actualHash+"; model="+requiredYunetModel().filename+"; source_commit="+requiredYunetModel().sourceCommit+"; calibration="+(p.calibration.approximate?std::string("approximate"):std::string("measured"))
        +(meshHash.empty()?std::string():"; face_mesh_sha256="+meshHash)+(handHash.empty()?std::string():"; hand_models="+handHash);
    p.engine=TrackingEngine(p.options.referenceEye,p.options.tracking);p.pending.reset(size_t(p.frameWidth())*p.frameHeight()*3);p.stopping=false;
    try {p.captureThread=std::thread([&p]{p.captureLoop();});p.inferenceThread=std::thread([&p]{p.inferenceLoop();});}
    catch(...) {stop();throw;}
}
void CameraTracker::stop() {
    auto& p=*impl_;p.stopping=true;p.pending.close();
    if(p.captureThread.joinable())p.captureThread.join();
    if(p.inferenceThread.joinable())p.inferenceThread.join();
    p.observationLog.reset();
    p.capture.close();
}
bool CameraTracker::failed() const {
    auto& p=*impl_;std::lock_guard<std::mutex> lock(p.resultMutex);
    return p.stopping&&!p.counters.diagnostic.empty()&&p.startedNs!=0;
}
EyeSample CameraTracker::latest(int64_t nowNs) {std::lock_guard<std::mutex> lock(impl_->resultMutex);return impl_->engine.advance(nowNs);}
TrackingMetrics CameraTracker::metrics() const {
    auto& p=*impl_;std::lock_guard<std::mutex> lock(p.resultMutex);auto result=p.counters;
    result.captureTiming=p.capture.timing();
    result.elapsedSeconds=p.startedNs?double(monotonicNowNs()-p.startedNs)*1e-9:0;
    if(result.elapsedSeconds>0) {result.captureHz=result.captured/result.elapsedSeconds;result.inferenceHz=result.inferred/result.elapsedSeconds;result.acceptedHz=result.accepted/result.elapsedSeconds;}
    return result;
}
void CameraTracker::resetTarget() {
    auto& p=*impl_;std::lock_guard<std::mutex> lock(p.resultMutex);
    p.engine.resetTarget(monotonicNowNs());p.counters.lastObservation=p.engine.latest();
    p.counters.faceCandidates=p.counters.poseCandidates=0;
    p.counters.minPoseReprojectionRmsPx=p.counters.maxPoseReprojectionRmsPx=0;
}
std::string verifyYunetModel(const std::string& modelPath,const std::string& manifestPath) {
    CameraTrackerOptions options;options.modelPath=modelPath;options.modelManifestPath=manifestPath;
    return verifyModel(options);
}
std::string verifyHandModels(const std::string& detectorPath,const std::string& landmarksPath,const std::string& manifestPath) {
    auto fields=readManifest(manifestPath,"hand");
    if(fields["detector_filename"]!=kHandDetectorFilename||fields["detector_sha256"]!=kHandDetectorSha256||fields["landmarks_filename"]!=kHandLandmarksFilename||
       fields["landmarks_sha256"]!=kHandLandmarksSha256||fields["bundle_sha256"]!=kHandBundleSha256||
       std::filesystem::path(detectorPath).filename()!=kHandDetectorFilename||std::filesystem::path(landmarksPath).filename()!=kHandLandmarksFilename)
        throw std::runtime_error(std::string("hand manifest must pin ")+kHandDetectorFilename+" and "+kHandLandmarksFilename+" from hand_landmarker.task (SHA-256 "+
                                 kHandBundleSha256+"); scripts/fetch-hand-models.sh");
    const auto detector=fileSha256(detectorPath,"hand detector"),landmarks=fileSha256(landmarksPath,"hand landmark");
    if(detector!=kHandDetectorSha256||landmarks!=kHandLandmarksSha256)throw std::runtime_error("hand model SHA-256 mismatch");
    return kHandBundleSha256;
}
std::string verifyFaceMeshModel(const std::string& modelPath,const std::string& manifestPath) {
    auto fields=readManifest(manifestPath,"face mesh");
    if(fields["model_filename"]!=kFaceMeshFilename||std::filesystem::path(modelPath).filename()!=kFaceMeshFilename||fields["sha256"]!=kFaceMeshSha256||
       fields["bundle_sha256"]!=kFaceMeshBundleSha256)
        throw std::runtime_error(std::string("face mesh manifest must pin ")+kFaceMeshFilename+" (SHA-256 "+kFaceMeshSha256+") from face_landmarker.task (SHA-256 "+
                                 kFaceMeshBundleSha256+"); scripts/fetch-face-mesh.sh");
    const auto actual=fileSha256(modelPath,"face mesh");
    if(actual!=kFaceMeshSha256)throw std::runtime_error(std::string("face mesh model SHA-256 mismatch; expected ")+kFaceMeshSha256+", actual "+actual);
    return actual;
}
bool cameraDevicePresent(const std::string& device) {
#if defined(__APPLE__)
    return avfoundation::devicePresent(device);
#else
    return std::filesystem::exists(device);
#endif
}
std::vector<CameraDeviceDescription> listCameraDevices() {
    std::vector<CameraDeviceDescription> out;
#if defined(__APPLE__)
    int index=0;
    for(const auto& d:avfoundation::devices())out.push_back({std::to_string(index++),d.name+" ["+d.uniqueId+"]",d.modes});
#else
    std::error_code error;
    for(const auto& entry:std::filesystem::directory_iterator("/dev",error))
        if(entry.path().filename().string().rfind("video",0)==0)out.push_back({entry.path().string(),"",{}});
    std::sort(out.begin(),out.end(),[](const auto& a,const auto& b){return a.device<b.device;});
#endif
    return out;
}
CameraCaptureSummary captureCameraFrames(const CameraCaptureSettings& settings,
    const std::function<bool(const cv::Mat&,int64_t)>& consumer,const std::function<bool()>& cancelled) {
    if(!tracking_detail::validCaptureDimensions(settings.width,settings.height)||
       !std::isfinite(settings.requestedFps)||settings.requestedFps<=0||settings.requestedFps>1000||
       !std::isfinite(settings.timeoutSeconds)||settings.timeoutSeconds<=0||settings.timeoutSeconds>600||!consumer)
        throw std::runtime_error("invalid explicit camera capture dimensions, rate, timeout, or consumer");
    CameraTrackerOptions options;options.device=settings.device;options.width=settings.width;
    options.height=settings.height;options.decodeScale=settings.decodeScale;options.requestedFps=settings.requestedFps;
    options.pixelFormat=settings.pixelFormat;options.exposureMode=settings.exposureMode;
    options.exposureAbsolute=settings.exposureAbsolute;options.keepFrameRate=settings.keepFrameRate;
    validateCaptureConditions(options);
    CameraCapture capture;capture.open(options);
    CameraCaptureSummary summary;summary.pixelFormat=capture.pixelFormat();summary.controls=capture.controls();
    const int64_t started=monotonicNowNs();
    while(double(monotonicNowNs()-started)*1e-9<settings.timeoutSeconds) {
        if(cancelled&&cancelled())break;
        cv::Mat frame;int64_t received=0;uint64_t drained=0;
        const bool decoded=capture.next(frame,received,drained);
        summary.dequeued+=drained;
        if(!decoded)continue;
        ++summary.decoded;
        if(!consumer(frame,received))break;
    }
    summary.elapsedSeconds=double(monotonicNowNs()-started)*1e-9;
    summary.timing=capture.timing();
    return summary;
}
} // namespace portal
