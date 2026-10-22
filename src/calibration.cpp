#include "portal/calibration.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include "portal/opencv_compat.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <unistd.h>

namespace portal {
namespace {
void require(bool ok,const std::string& reason) { if(!ok) throw std::runtime_error(reason); }
void validateBoard(const ChessboardSpec& b) {
    require(b.cols>=3&&b.cols<=100&&b.rows>=3&&b.rows<=100,"Board inner-corner cols/rows must be 3..100");
    require(std::isfinite(b.squareM)&&b.squareM>0&&b.squareM<=10,"square-m must be in (0,10] metres");
}
void validateCamera(const CameraCalibrationResult& c) {
    require(c.width>0&&c.height>0&&c.width<=32768&&c.height<=32768,"Invalid calibration image dimensions");
    for(double v:c.cameraMatrix.val) require(std::isfinite(v),"Nonfinite camera matrix");
    const auto& k=c.cameraMatrix;
    require(k(0,0)>0&&k(1,1)>0&&std::abs(k(0,1))+std::abs(k(1,0))+std::abs(k(2,0))+std::abs(k(2,1))+std::abs(k(2,2)-1)<1e-9,"Invalid pinhole camera matrix");
    require(c.distortion.empty()||c.distortion.size()==4||c.distortion.size()==5||c.distortion.size()==8||c.distortion.size()==12||c.distortion.size()==14,"Invalid distortion coefficient count");
    for(double v:c.distortion) require(std::isfinite(v),"Nonfinite distortion");
    require(std::isfinite(c.rmsPx)&&c.rmsPx>=0,"Invalid calibration residual");
}
void validateRigid(const Mat4& transform) {
    TrackingCalibration c; c.imageWidth=640;c.imageHeight=480;
    c.cameraMatrix={500,0,320,0,500,240,0,0,1}; c.worldFromCamera=transform;
    validateTrackingCalibration(c);
}
void validateObservation(const std::vector<cv::Point2f>& image,size_t count,cv::Size size) {
    require(image.size()==count,"Chessboard observation has the wrong corner count");
    for(const auto& p:image) require(std::isfinite(p.x)&&std::isfinite(p.y)&&p.x>=0&&p.x<size.width&&p.y>=0&&p.y<size.height,"Chessboard corner is nonfinite or outside the image");
    const auto bounds=cv::boundingRect(image);
    require(bounds.width>=20&&bounds.height>=20,"Chessboard occupies too few image pixels");
}
double reprojectionRms(const std::vector<cv::Point3f>& object,const std::vector<cv::Point2f>& pixels,
                       const cv::Vec3d& r,const cv::Vec3d& t,const cv::Matx33d& k,const std::vector<double>& distortion) {
    std::vector<cv::Point2f> projected;
    cv::projectPoints(object,r,t,k,cv::Mat(distortion,true),projected);
    double squared=0;
    for(size_t i=0;i<pixels.size();++i) { const auto d=projected[i]-pixels[i]; squared+=d.dot(d); }
    return std::sqrt(squared/pixels.size());
}
void writeAtomic(const std::string& path,const std::function<void(cv::FileStorage&)>& writer) {
    cv::FileStorage storage("calibration.yml",cv::FileStorage::WRITE|cv::FileStorage::MEMORY|cv::FileStorage::FORMAT_YAML);
    const auto now=std::time(nullptr);std::tm utc{};gmtime_r(&now,&utc);
    char timestamp[32];std::strftime(timestamp,sizeof(timestamp),"%Y-%m-%dT%H:%M:%SZ",&utc);
    storage<<"created_utc"<<timestamp;
    writer(storage);
    const auto data=storage.releaseAndGetString();
    const auto parent=std::filesystem::path(path).parent_path();
    if(!parent.empty()) std::filesystem::create_directories(parent);
    std::string pattern=path+".tmp.XXXXXX";
    std::vector<char> temp(pattern.begin(),pattern.end());temp.push_back('\0');
    int fd=mkstemp(temp.data());
    require(fd>=0,"Cannot create private temporary calibration: "+std::string(std::strerror(errno)));
    try {
        size_t offset=0;
        while(offset<data.size()) {
            const ssize_t n=write(fd,data.data()+offset,data.size()-offset);
            if(n<0&&errno==EINTR) continue;
            require(n>0,"Cannot write calibration file"); offset+=static_cast<size_t>(n);
        }
        require(fsync(fd)==0,"Cannot fsync calibration file");
        const int result=close(fd);fd=-1;require(result==0,"Cannot close calibration file");
        require(rename(temp.data(),path.c_str())==0,"Cannot atomically replace calibration file");
    } catch(...) { if(fd>=0)close(fd);unlink(temp.data());throw; }
}
void writeNumbers(cv::FileStorage& fs,const char* name,const double* values,size_t count) {
    fs<<name<<"[";for(size_t i=0;i<count;++i)fs<<values[i];fs<<"]";
}
std::vector<double> readNumbers(const cv::FileNode& n,size_t count,const std::string& name) {
    require(n.isSeq()&&(count==0||n.size()==count),name+" must be a numeric array" );
    std::vector<double> result;
    for(const auto& value:n) {
        require(value.isInt()||value.isReal(),name+" contains a nonnumeric value");
        const double v=static_cast<double>(value);require(std::isfinite(v),name+" contains a nonfinite value");result.push_back(v);
    }
    return result;
}
double readNumber(const cv::FileNode& n,const std::string& name) {
    require(n.isInt()||n.isReal(),"Missing numeric field "+name);
    const double v=static_cast<double>(n);require(std::isfinite(v),"Nonfinite "+name);return v;
}
int readInteger(const cv::FileNode& n,const std::string& name) {
    const double v=readNumber(n,name);
    require(v>=0&&v<=2147483647&&std::floor(v)==v,"Invalid integer "+name);return static_cast<int>(v);
}
cv::FileStorage readFile(const std::string& path) {
    cv::FileStorage f(path,cv::FileStorage::READ);
    require(f.isOpened(),"Cannot read calibration file "+path);
    require(readInteger(f["schema_version"],"schema_version")==1,"Unsupported calibration schema");
    return f;
}
CameraCalibrationResult readCamera(const std::string& path) {
    auto f=readFile(path);
    require(readInteger(f["calibrated"],"calibrated")==1,"Camera file is uncalibrated");
    CameraCalibrationResult c;
    c.width=readInteger(f["image_width_px"],"image_width_px");c.height=readInteger(f["image_height_px"],"image_height_px");
    const auto k=readNumbers(f["camera_matrix"],9,"camera_matrix");std::copy(k.begin(),k.end(),c.cameraMatrix.val);
    c.distortion=readNumbers(f["distortion"],0,"distortion");c.rmsPx=readNumber(f["rms_px"],"rms_px");
    validateCamera(c);return c;
}
struct Arguments {
    std::string command;
    std::map<std::string,std::vector<std::string>> values;
    bool help=false,reverse=false,assumeScreenNormal=false;
    std::string get(const std::string& key,const std::string& fallback="")const {
        const auto it=values.find(key);return it==values.end()?fallback:it->second.at(0);
    }
    std::string required(const std::string& key) const { const auto value=get(key);require(!value.empty(),"Missing "+key);return value; }
    double number(const std::string& key,const std::string& fallback="") const {
        const auto value=get(key,fallback);require(!value.empty(),"Missing "+key);
        size_t used=0;const double result=std::stod(value,&used);
        require(used==value.size()&&std::isfinite(result),"Invalid number "+key);return result;
    }
    int integer(const std::string& key) const {
        const double value=number(key);require(value>=1&&value<=2147483647&&std::floor(value)==value,"Invalid integer "+key);return static_cast<int>(value);
    }
};
Arguments parse(int argc,char** argv) {
    Arguments a;if(argc<2){a.help=true;return a;}a.command=argv[1];
    if(a.command=="--help"||a.command=="help"){a.help=true;return a;}
    const std::set<std::string> flags{"--cols","--rows","--square-m","--output","--camera","--image","--board-world","--viewer","--extrinsics","--kind","--max-rms-px","--generation","--camera-id","--corners-output","--position-x-m","--position-y-m","--position-z-m"};
    for(int i=2;i<argc;++i) {
        const std::string key=argv[i];
        if(key=="--help"){a.help=true;continue;}
        if(key=="--reverse-corners"){a.reverse=true;continue;}
        if(key=="--assume-screen-normal") {require(!a.assumeScreenNormal,"Repeated --assume-screen-normal");a.assumeScreenNormal=true;continue;}
        require(!a.values.count(key),"Repeated argument "+key);
        if(key=="--images") {
            auto& values=a.values[key];
            while(i+1<argc&&std::string(argv[i+1]).rfind("--",0)!=0)values.emplace_back(argv[++i]);
            require(!values.empty(),"--images requires paths or quoted glob patterns");continue;
        }
        require(flags.count(key)&&i+1<argc,"Unknown or missing-value argument "+key);
        a.values[key]={argv[++i]};
    }
    const std::map<std::string,std::set<std::string>> allowed{
        {"intrinsics",{"--images","--cols","--rows","--square-m","--output","--max-rms-px","--camera-id"}},
        {"extrinsics",{"--camera","--image","--board-world","--cols","--rows","--square-m","--output","--max-rms-px","--corners-output"}},
        {"manual-extrinsics",{"--camera","--position-x-m","--position-y-m","--position-z-m","--output"}},
        {"template",{"--kind","--output"}},
        {"combine",{"--camera","--extrinsics","--viewer","--output","--generation"}}};
    require(allowed.count(a.command),"Unknown calibration command "+a.command);
    for(const auto& kv:a.values)require(allowed.at(a.command).count(kv.first),"Argument "+kv.first+" is not valid for "+a.command);
    require(!a.reverse||a.command=="extrinsics","--reverse-corners is only valid for extrinsics");
    require(!a.assumeScreenNormal||a.command=="manual-extrinsics","--assume-screen-normal is only valid for manual-extrinsics");return a;
}
ChessboardSpec board(const Arguments& a) { ChessboardSpec b{a.integer("--cols"),a.integer("--rows"),a.number("--square-m")};validateBoard(b);return b; }
std::vector<cv::Point2f> findCorners(const cv::Mat& gray,const ChessboardSpec& b) {
    std::vector<cv::Point2f> corners;
    if(!cv::findChessboardCorners(gray,{b.cols,b.rows},corners,cv::CALIB_CB_ADAPTIVE_THRESH|cv::CALIB_CB_NORMALIZE_IMAGE))return {};
    cv::cornerSubPix(gray,corners,{11,11},{-1,-1},{cv::TermCriteria::EPS|cv::TermCriteria::MAX_ITER,40,0.001});
    return corners;
}
void writeBoardMetadata(cv::FileStorage& f,const ChessboardSpec& b) {
    f<<"inner_cols"<<b.cols<<"inner_rows"<<b.rows<<"square_m"<<b.squareM;
}
void printHelp() {
    std::cout<<"Offline calibration; never opens a camera or window. Units: metres, pixels.\n"
             <<"portal-calibrate intrinsics --images paths... --cols N --rows N --square-m F --output local/camera.yml [--max-rms-px 1.5] [--camera-id identifier]\n"
             <<"portal-calibrate extrinsics --camera local/camera.yml --image image.png --board-world local/board-world.yml --cols N --rows N --square-m F --output local/extrinsics.yml [--reverse-corners] [--max-rms-px 1.5] [--corners-output local/corners.png]\n"
             <<"portal-calibrate manual-extrinsics --camera local/camera.yml --position-x-m X --position-y-m Y --position-z-m Z --assume-screen-normal --output local/extrinsics.yml (always approximate; no image residual)\n"
             <<"portal-calibrate template --kind board-world|viewer --output local/file.yml\n"
             <<"portal-calibrate combine --camera local/camera.yml --extrinsics local/extrinsics.yml --viewer local/viewer.yml --output local/tracking.yml [--generation N]\n";
}
}

std::vector<cv::Point3f> chessboardPoints(const ChessboardSpec& b) {
    validateBoard(b);std::vector<cv::Point3f> points;
    for(int row=0;row<b.rows;++row)for(int col=0;col<b.cols;++col)
        points.emplace_back(static_cast<float>(col*b.squareM),static_cast<float>(row*b.squareM),0);
    return points;
}
CameraCalibrationResult calibrateCameraObservations(const ChessboardSpec& b,cv::Size size,const std::vector<std::vector<cv::Point2f>>& images) {
    const auto points=chessboardPoints(b);
    require(size.width>0&&size.height>0&&size.width<=32768&&size.height<=32768,"Invalid calibration image size");
    require(images.size()>=6,"Intrinsics require at least six accepted views at varied positions and tilts");
    for(const auto& image:images)validateObservation(image,points.size(),size);
    // Identical repeated images cannot determine reliable intrinsics even when a low residual can be fitted.
    double diversity=0;
    for(size_t i=1;i<images.size();++i)for(size_t j=0;j<points.size();++j)diversity=std::max(diversity,static_cast<double>(cv::norm(images[i][j]-images[0][j])));
    require(diversity>=5,"Calibration views are effectively identical; vary board location and tilt");
    CameraCalibrationResult result;result.width=size.width;result.height=size.height;
    cv::Mat camera,distortion;std::vector<cv::Mat> rotations,translations;
    const std::vector<std::vector<cv::Point3f>> objects(images.size(),points);
    result.rmsPx=cv::calibrateCamera(objects,images,size,camera,distortion,rotations,translations,0,
                                     {cv::TermCriteria::EPS|cv::TermCriteria::MAX_ITER,100,1e-10});
    std::copy(camera.ptr<double>(),camera.ptr<double>()+9,result.cameraMatrix.val);
    result.distortion.assign(distortion.ptr<double>(),distortion.ptr<double>()+distortion.total());
    validateCamera(result);
    for(size_t i=0;i<images.size();++i) {
        cv::Vec3d r,t;for(int k=0;k<3;++k){r[k]=rotations[i].at<double>(k);t[k]=translations[i].at<double>(k);}
        const double residual=reprojectionRms(points,images[i],r,t,result.cameraMatrix,result.distortion);
        require(std::isfinite(residual),"Nonfinite per-view calibration residual");result.perViewRmsPx.push_back(residual);
    }
    return result;
}
ExtrinsicCalibrationResult calibrateCameraExtrinsic(const ChessboardSpec& b,const std::vector<cv::Point2f>& image,
                                                    const CameraCalibrationResult& c,const Mat4& worldFromBoard) {
    const auto points=chessboardPoints(b);validateCamera(c);validateRigid(worldFromBoard);
    validateObservation(image,points.size(),{c.width,c.height});
    ExtrinsicCalibrationResult result;
    auto& r=result.rotationCameraFromBoard;auto& t=result.translationCameraFromBoard;
    require(cv::solvePnP(points,image,c.cameraMatrix,cv::Mat(c.distortion,true),r,t,false,cv::SOLVEPNP_ITERATIVE),"Chessboard solvePnP failed");
    require(cv::checkRange(cv::Mat(r))&&cv::checkRange(cv::Mat(t)),"Nonfinite solvePnP pose");
    cv::Matx33d rotation;cv::Rodrigues(r,rotation);
    for(const auto& p:points)require((rotation*cv::Vec3d(p.x,p.y,p.z)+t)[2]>0,"Chessboard point is behind camera");
    Mat4 boardFromCamera=Mat4::identity();
    const auto inverseRotation=rotation.t();const cv::Vec3d inverseTranslation=-(inverseRotation*t);
    for(int row=0;row<3;++row){for(int col=0;col<3;++col)boardFromCamera.m[col*4+row]=inverseRotation(row,col);boardFromCamera.m[12+row]=inverseTranslation[row];}
    result.worldFromCamera=worldFromBoard*boardFromCamera;validateRigid(result.worldFromCamera);
    result.rmsPx=reprojectionRms(points,image,r,t,c.cameraMatrix,c.distortion);
    require(std::isfinite(result.rmsPx),"Nonfinite extrinsic residual");return result;
}
int calibrationMain(int argc,char** argv) {
    try {
        const auto a=parse(argc,argv);if(a.help){printHelp();return 0;}
        const auto output=a.required("--output");
        if(a.command=="template") {
            const auto kind=a.required("--kind");require(kind=="board-world"||kind=="viewer","Template kind must be board-world or viewer");
            writeAtomic(output,[&](cv::FileStorage& f){
                f<<"schema_version"<<1<<"calibration_status"<<"unmeasured"<<"approximate"<<1;
                if(kind=="board-world") {
                    f<<"world_pose_measured"<<0<<"origin_description"<<"UNMEASURED: first inner corner; X next column; Y next row; right-handed Z";
                    const auto identity=Mat4::identity();writeNumbers(f,"T_W_B_column_major",identity.m.data(),16);
                } else {
                    const TrackingCalibration c;
                    f<<"personal_scale_measured"<<0<<"known_distance_m"<<0.0<<"face_scale"<<c.faceScale;
                    f<<"face_points_head_m"<<"[";for(const auto& p:c.facePointsHeadM){const double v[]={p.x,p.y,p.z};f<<"[";for(double x:v)f<<x;f<<"]";}f<<"]";
                    const double eye[]={c.eyeHeadM.x,c.eyeHeadM.y,c.eyeHeadM.z};writeNumbers(f,"eye_head_m",eye,3);
                }
            });
            std::cout<<"Wrote UNMEASURED template "<<output<<"; replace template values with measurements.\n";return 0;
        }
        if(a.command=="intrinsics") {
            const auto b=board(a);const double maxRms=a.number("--max-rms-px","1.5");require(maxRms>0,"max-rms-px must be positive");
            const auto list=a.values.find("--images");require(list!=a.values.end(),"Missing --images");
            std::set<std::string> paths;
            for(const auto& pattern:list->second) {
                std::vector<cv::String> found;cv::glob(pattern,found,false);
                require(!found.empty(),"No images match "+pattern);for(const auto& p:found)paths.insert(p);
            }
            std::vector<std::vector<cv::Point2f>> observations;std::vector<std::string> accepted;cv::Size size;
            for(const auto& path:paths) {
                const auto gray=cv::imread(path,cv::IMREAD_GRAYSCALE);require(!gray.empty(),"Cannot decode image "+path);
                if(size.empty()) size=gray.size();
                require(gray.size()==size,"Mixed image sizes are not allowed");
                auto corners=findCorners(gray,b);
                if(corners.empty()){std::cerr<<"Skipped no chessboard: "<<path<<'\n';continue;}
                observations.push_back(std::move(corners));accepted.push_back(path);
            }
            const auto c=calibrateCameraObservations(b,size,observations);
            require(c.rmsPx<=maxRms,"Intrinsics RMS exceeds --max-rms-px; previous output preserved");
            writeAtomic(output,[&](cv::FileStorage& f){
                f<<"schema_version"<<1<<"calibrated"<<1<<"calibration_status"<<"board_images"<<"image_width_px"<<c.width<<"image_height_px"<<c.height;
                writeNumbers(f,"camera_matrix",c.cameraMatrix.val,9);writeNumbers(f,"distortion",c.distortion.data(),c.distortion.size());
                f<<"rms_px"<<c.rmsPx<<"max_rms_px"<<maxRms<<"view_count"<<static_cast<int>(observations.size());writeBoardMetadata(f,b);
                f<<"views"<<"[";for(size_t i=0;i<accepted.size();++i)f<<"{"<<"source_image"<<accepted[i]<<"rms_px"<<c.perViewRmsPx[i]<<"}";f<<"]";
                f<<"opencv_version"<<CV_VERSION<<"camera_identifier"<<a.get("--camera-id","unspecified");
            });
            std::cout<<"Intrinsics: "<<observations.size()<<" views, "<<size.width<<'x'<<size.height<<", reprojection RMS="<<c.rmsPx<<" px; "<<output<<'\n';return 0;
        }
        if(a.command=="extrinsics") {
            const auto b=board(a);const auto c=readCamera(a.required("--camera"));const auto boardPath=a.required("--board-world");auto f=readFile(boardPath);
            require(readInteger(f["world_pose_measured"],"world_pose_measured")==1,"T_W_B is UNMEASURED: measure a fixed board pose before extrinsics");
            const auto values=readNumbers(f["T_W_B_column_major"],16,"T_W_B_column_major");Mat4 worldFromBoard;std::copy(values.begin(),values.end(),worldFromBoard.m.begin());
            const auto gray=cv::imread(a.required("--image"),cv::IMREAD_GRAYSCALE);require(!gray.empty(),"Cannot decode extrinsics image");
            require(gray.cols==c.width&&gray.rows==c.height,"Extrinsics image dimensions differ from intrinsics");
            auto corners=findCorners(gray,b);require(!corners.empty(),"Chessboard not found in extrinsics image");if(a.reverse)std::reverse(corners.begin(),corners.end());
            const auto result=calibrateCameraExtrinsic(b,corners,c,worldFromBoard);
            if(!a.get("--corners-output").empty()) {
                cv::Mat annotated;cv::cvtColor(gray,annotated,cv::COLOR_GRAY2BGR);
                cv::drawChessboardCorners(annotated,{b.cols,b.rows},corners,true);
                for(int i: {0,b.cols-1,b.cols*(b.rows-1),b.cols*b.rows-1})
                    cv::putText(annotated,std::to_string(i),corners[static_cast<size_t>(i)]+cv::Point2f(6,-6),cv::FONT_HERSHEY_SIMPLEX,.65,cv::Scalar(0,0,255),2);
                const auto path=a.get("--corners-output");const auto parent=std::filesystem::path(path).parent_path();
                if(!parent.empty())std::filesystem::create_directories(parent);
                require(cv::imwrite(path,annotated),"Cannot write corner diagnostic image");
            }
            const double maxRms=a.number("--max-rms-px","1.5");require(maxRms>0&&result.rmsPx<=maxRms,"Extrinsics RMS exceeds positive --max-rms-px; previous output preserved");
            const int approximate=f["approximate"].empty()?0:readInteger(f["approximate"],"approximate");require(approximate==0||approximate==1,"approximate must be 0 or 1");
            writeAtomic(output,[&](cv::FileStorage& out){
                out<<"schema_version"<<1<<"calibrated"<<1<<"approximate"<<approximate<<"method"<<"known_board_pose_solvePnP"<<"rms_px"<<result.rmsPx;
                out<<"source_image"<<a.required("--image")<<"source_camera"<<a.required("--camera")<<"source_board_world"<<boardPath<<"reverse_corners"<<static_cast<int>(a.reverse);writeBoardMetadata(out,b);
                writeNumbers(out,"T_W_C_column_major",result.worldFromCamera.m.data(),16);writeNumbers(out,"T_W_B_column_major",worldFromBoard.m.data(),16);
                writeNumbers(out,"rvec_C_B",result.rotationCameraFromBoard.val,3);writeNumbers(out,"tvec_C_B_m",result.translationCameraFromBoard.val,3);
            });
            std::cout<<"Extrinsics: T_W_C=T_W_B*inverse(T_C_B), RMS="<<result.rmsPx<<" px, approximate="<<approximate<<"; "<<output<<'\n';return 0;
        }
        if(a.command=="manual-extrinsics") {
            require(a.assumeScreenNormal,"manual-extrinsics requires explicit --assume-screen-normal; no orientation is inferred");
            const auto camera=readCamera(a.required("--camera"));
            Mat4 transform=Mat4::identity();
            // W: screen-right, screen-up, toward viewer. An outward-looking,
            // unmirrored camera has image-right=-W.X, image-down=-W.Y, forward=+W.Z.
            transform.m[0]=-1;transform.m[5]=-1;
            transform.m[12]=a.number("--position-x-m");
            transform.m[13]=a.number("--position-y-m");
            transform.m[14]=a.number("--position-z-m");
            validateRigid(transform);
            writeAtomic(output,[&](cv::FileStorage& out){
                out<<"schema_version"<<1<<"calibrated"<<1<<"calibration_status"<<"approximate"<<"approximate"<<1
                   <<"method"<<"manual_position_assumed_screen_normal"<<"orientation_assumed"<<1
                   <<"reprojection_rms_available"<<0<<"source_camera"<<a.required("--camera")
                   <<"image_width_px"<<camera.width<<"image_height_px"<<camera.height;
                writeNumbers(out,"T_W_C_column_major",transform.m.data(),16);
            });
            std::cout<<"Manual extrinsics: approximate=1, assumed screen-normal orientation; no image residual; "<<output<<'\n';return 0;
        }
        if(a.command=="combine") {
            const auto camera=readCamera(a.required("--camera"));auto extrinsic=readFile(a.required("--extrinsics"));auto viewer=readFile(a.required("--viewer"));
            require(readInteger(extrinsic["calibrated"],"calibrated")==1,"Extrinsics file is uncalibrated");
            TrackingCalibration c;c.imageWidth=camera.width;c.imageHeight=camera.height;
            std::copy(std::begin(camera.cameraMatrix.val),std::end(camera.cameraMatrix.val),c.cameraMatrix.begin());c.distortion=camera.distortion;
            const auto transform=readNumbers(extrinsic["T_W_C_column_major"],16,"T_W_C_column_major");std::copy(transform.begin(),transform.end(),c.worldFromCamera.m.begin());
            c.faceScale=readNumber(viewer["face_scale"],"face_scale");const auto eye=readNumbers(viewer["eye_head_m"],3,"eye_head_m");c.eyeHeadM={eye[0],eye[1],eye[2]};
            const auto points=viewer["face_points_head_m"];require(points.isSeq()&&points.size()==5,"viewer requires five face_points_head_m");
            for(int i=0;i<5;++i){const auto p=readNumbers(points[i],3,"face point");c.facePointsHeadM[i]={p[0],p[1],p[2]};}
            const int measured=readInteger(viewer["personal_scale_measured"],"personal_scale_measured");require(measured==0||measured==1,"personal_scale_measured must be 0 or 1");
            if(measured)require(readNumber(viewer["known_distance_m"],"known_distance_m")>0,"Measured personal scale requires known_distance_m > 0");
            const int extrinsicApproximate=readInteger(extrinsic["approximate"],"approximate"),viewerApproximate=readInteger(viewer["approximate"],"approximate");
            require((extrinsicApproximate==0||extrinsicApproximate==1)&&(viewerApproximate==0||viewerApproximate==1),"approximate must be 0 or 1");
            c.approximate=!measured||extrinsicApproximate||viewerApproximate;
            const double generation=a.number("--generation","1");require(generation>=1&&generation<=9007199254740991.&&std::floor(generation)==generation,"Invalid positive --generation");c.generation=static_cast<uint64_t>(generation);
            validateTrackingCalibration(c);
            writeAtomic(output,[&](cv::FileStorage& out){
                out<<"schema_version"<<1<<"image_width_px"<<c.imageWidth<<"image_height_px"<<c.imageHeight;
                writeNumbers(out,"camera_matrix",c.cameraMatrix.data(),9);writeNumbers(out,"distortion",c.distortion.data(),c.distortion.size());
                writeNumbers(out,"T_W_C_column_major",c.worldFromCamera.m.data(),16);
                out<<"face_points_head_m"<<"[";for(const auto& p:c.facePointsHeadM){out<<"["<<p.x<<p.y<<p.z<<"]";}out<<"]";
                const double eyeValues[]={c.eyeHeadM.x,c.eyeHeadM.y,c.eyeHeadM.z};writeNumbers(out,"eye_head_m",eyeValues,3);
                out<<"face_scale"<<c.faceScale<<"approximate"<<static_cast<int>(c.approximate)<<"calibration_generation"<<generation;
                out<<"source_camera"<<a.required("--camera")<<"source_extrinsics"<<a.required("--extrinsics")<<"source_viewer"<<a.required("--viewer");
            });
            std::cout<<"Combined tracking calibration, approximate="<<c.approximate<<", generation="<<c.generation<<"; "<<output<<'\n';return 0;
        }
        throw std::runtime_error("Unsupported calibration operation");
    } catch(const std::exception& e){std::cerr<<"Calibration failed: "<<e.what()<<'\n';return 1;}
}
} // namespace portal
#ifndef PORTAL_CALIBRATION_NO_MAIN
int main(int argc,char** argv){return portal::calibrationMain(argc,argv);}
#endif
