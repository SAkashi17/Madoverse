#include "portal/calibration.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <unistd.h>

using namespace portal;
namespace {
int checks=0;
void expect(bool ok,const std::string& message){++checks;if(!ok)throw std::runtime_error(message);}
void near(double got,double wanted,double tolerance,const std::string& message){expect(std::isfinite(got)&&std::abs(got-wanted)<=tolerance,message+": "+std::to_string(got)+" vs "+std::to_string(wanted));}
template<class F>void rejects(F f,const std::string& message){bool caught=false;try{f();}catch(const std::exception&){caught=true;}expect(caught,message);}
Mat4 rigid(cv::Vec3d r,cv::Vec3d t){cv::Matx33d rotation;cv::Rodrigues(r,rotation);Mat4 m=Mat4::identity();for(int row=0;row<3;++row){for(int col=0;col<3;++col)m.m[col*4+row]=rotation(row,col);m.m[12+row]=t[row];}return m;}
int cli(const std::vector<std::string>& input){auto args=input;std::vector<char*> pointers;for(auto& arg:args)pointers.push_back(arg.data());std::ostringstream quiet;auto* out=std::cout.rdbuf(quiet.rdbuf());auto* err=std::cerr.rdbuf(quiet.rdbuf());const int result=calibrationMain(static_cast<int>(pointers.size()),pointers.data());std::cout.rdbuf(out);std::cerr.rdbuf(err);if(result!=0)std::cout<<"Expected/error diagnostic: "<<quiet.str();return result;}
struct TempDir {std::string path;TempDir(){char name[]="/tmp/portal-calibration-test-XXXXXX";const char* result=mkdtemp(name);if(!result)throw std::runtime_error("mkdtemp failed");path=result;}~TempDir(){std::filesystem::remove_all(path);}};
CameraCalibrationResult knownCamera(){CameraCalibrationResult c;c.width=1280;c.height=960;c.cameraMatrix={900,0,640,0,920,480,0,0,1};c.distortion={0,0,0,0,0};return c;}
void mathTests(){
    const ChessboardSpec board{7,6,0.025};const auto points=chessboardPoints(board);const auto truth=knownCamera();
    expect(points.size()==42,"Grid corner count");near(points[0].x,0,0,"Grid origin");near(points[1].x,.025,1e-8,"Grid X metres");near(points[7].y,.025,1e-8,"Grid Y metres");
    std::vector<std::vector<cv::Point2f>> observations;
    for(int i=0;i<12;++i){const cv::Vec3d r(-.30+.055*i,.22*std::sin(i*.8),-.08+.014*i),t(-.10+.012*(i%4),-.08+.012*(i%3),.48+.016*i);std::vector<cv::Point2f> pixels;cv::projectPoints(points,r,t,truth.cameraMatrix,cv::Mat(truth.distortion),pixels);observations.push_back(pixels);}
    const auto recovered=calibrateCameraObservations(board,{1280,960},observations);
    near(recovered.cameraMatrix(0,0),900,.02,"Recovered fx from synthetic views");near(recovered.cameraMatrix(1,1),920,.02,"Recovered fy");near(recovered.cameraMatrix(0,2),640,.02,"Recovered cx");near(recovered.cameraMatrix(1,2),480,.02,"Recovered cy");
    expect(recovered.rmsPx<.001&&recovered.perViewRmsPx.size()==12,"Synthetic intrinsics residual/per-view report");
    const auto worldFromCamera=rigid({.1,-.18,.25},{.15,.22,.72});const cv::Vec3d rCB(.12,-.18,.04),tCB(-.09,-.06,.64);const auto worldFromBoard=worldFromCamera*rigid(rCB,tCB);
    std::vector<cv::Point2f> image;cv::projectPoints(points,rCB,tCB,truth.cameraMatrix,cv::Mat(truth.distortion),image);
    const auto extrinsic=calibrateCameraExtrinsic(board,image,truth,worldFromBoard);
    for(size_t i=0;i<16;++i)near(extrinsic.worldFromCamera.m[i],worldFromCamera.m[i],3e-6,"Known rigid transform composition entry "+std::to_string(i));
    expect(extrinsic.rmsPx<.001,"Synthetic extrinsic residual");
    // Independent physical point: camera origin must map to the known world optical center.
    const auto opticalCenter=extrinsic.worldFromCamera.apply({0,0,0,1});near(opticalCenter[0],.15,3e-6,"World optical centre x");near(opticalCenter[1],.22,3e-6,"World optical centre y");near(opticalCenter[2],.72,3e-6,"World optical centre z");
    rejects([&]{calibrateCameraObservations(board,{1280,960},{observations[0]});},"Too few views rejected");
    rejects([&]{calibrateCameraObservations(board,{1280,960},std::vector<std::vector<cv::Point2f>>(6,observations[0]));},"Repeated identical views rejected");
    auto invalid=worldFromBoard;invalid.m[0]*=2;rejects([&]{calibrateCameraExtrinsic(board,image,truth,invalid);},"Nonrigid world board transform rejected");
    auto shortImage=image;shortImage.pop_back();rejects([&]{calibrateCameraExtrinsic(board,shortImage,truth,worldFromBoard);},"Wrong corner count rejected");
    rejects([&]{chessboardPoints({2,6,.025});},"Invalid board rejected");
}
cv::Mat boardImage(const ChessboardSpec& b,const CameraCalibrationResult& c,cv::Vec3d r,cv::Vec3d t){
    const int square=100;cv::Mat texture((b.rows+1)*square,(b.cols+1)*square,CV_8U,cv::Scalar(255));
    for(int y=0;y<=b.rows;++y)for(int x=0;x<=b.cols;++x)if((x+y)%2==0)cv::rectangle(texture,{x*square,y*square,square,square},cv::Scalar(0),cv::FILLED);
    const float s=static_cast<float>(b.squareM);std::vector<cv::Point3f> border{{-s,-s,0},{b.cols*s,-s,0},{b.cols*s,b.rows*s,0},{-s,b.rows*s,0}};std::vector<cv::Point2f> projected;cv::projectPoints(border,r,t,c.cameraMatrix,cv::Mat(c.distortion),projected);
    const std::vector<cv::Point2f> source{{0,0},{static_cast<float>(texture.cols),0},{static_cast<float>(texture.cols),static_cast<float>(texture.rows)},{0,static_cast<float>(texture.rows)}};
    cv::Mat output;cv::warpPerspective(texture,output,cv::getPerspectiveTransform(source,projected),{c.width,c.height},cv::INTER_LINEAR,cv::BORDER_CONSTANT,cv::Scalar(190));return output;
}
void fileTests(){
    TempDir tmp;const auto base=tmp.path;const ChessboardSpec board{7,6,.025};const auto camera=knownCamera();
    expect(cli({"portal-calibrate","template","--kind","board-world","--output",base+"/board.yml"})==0,"Board template CLI");
    expect(cli({"portal-calibrate","template","--kind","viewer","--output",base+"/viewer.yml"})==0,"Viewer template CLI");
    {cv::FileStorage f(base+"/board.yml",cv::FileStorage::READ);expect(static_cast<int>(f["world_pose_measured"])==0,"Template explicitly unmeasured");}
    for(int i=0;i<10;++i){const cv::Vec3d r(-.26+.052*i,.22*std::sin(i*.8),-.08+.014*i),t(-.10+.012*(i%4),-.08+.012*(i%3),.48+.016*i);expect(cv::imwrite(base+"/view"+std::to_string(i)+".png",boardImage(board,camera,r,t)),"Synthetic image fixture saved");}
    const std::vector<std::string> common{"--cols","7","--rows","6","--square-m",".025"};
    std::vector<std::string> command{"portal-calibrate","intrinsics","--images",base+"/view*.png","--output",base+"/camera.yml"};command.insert(command.end(),common.begin(),common.end());
    expect(cli(command)==0,"Image-detection intrinsics CLI end to end");
    {cv::FileStorage f(base+"/camera.yml",cv::FileStorage::READ);expect(static_cast<int>(f["calibrated"])==1&&static_cast<int>(f["view_count"])==10,"Camera output marked measured from images");expect(static_cast<double>(f["rms_px"])<1,"Image calibration residual stored");expect(!f["created_utc"].empty(),"Timestamp stored");}
    command={"portal-calibrate","extrinsics","--camera",base+"/camera.yml","--image",base+"/view0.png","--board-world",base+"/board.yml","--corners-output",base+"/corners.png","--output",base+"/extrinsics.yml"};command.insert(command.end(),common.begin(),common.end());
    expect(cli(command)==1,"Unmeasured board template cannot generate extrinsics");
    // Synthetic fixture only: these values are never persisted as user calibration.
    {cv::FileStorage f(base+"/board.yml",cv::FileStorage::WRITE);f<<"schema_version"<<1<<"world_pose_measured"<<1<<"approximate"<<0<<"T_W_B_column_major"<<"[";for(double v:Mat4::identity().m)f<<v;f<<"]";}
    expect(cli(command)==0,"Image-detection extrinsics CLI end to end");
    expect(!cv::imread(base+"/corners.png").empty(),"Numbered corner diagnostics saved without a window");
    const std::vector<std::string> combine{"portal-calibrate","combine","--camera",base+"/camera.yml","--extrinsics",base+"/extrinsics.yml","--viewer",base+"/viewer.yml","--output",base+"/tracking.yml","--generation","7"};
    expect(cli(combine)==0,"Combine CLI end to end");const auto combined=loadTrackingCalibration(base+"/tracking.yml");expect(combined.approximate&&combined.generation==7,"Unmeasured personal scale remains approximate");expect(combined.imageWidth==1280&&combined.imageHeight==960,"Combined tracker format accepted");
    std::ifstream cameraBeforeStream(base+"/camera.yml");const std::string cameraBefore((std::istreambuf_iterator<char>(cameraBeforeStream)),{});cameraBeforeStream.close();
    expect(cli({"portal-calibrate","intrinsics","--images",base+"/missing*.png","--cols","7","--rows","6","--square-m",".025","--output",base+"/camera.yml"})==1,"Bad input rejects update");
    std::ifstream cameraAfterStream(base+"/camera.yml");const std::string cameraAfter((std::istreambuf_iterator<char>(cameraAfterStream)),{});
    expect(cameraBefore==cameraAfter,"Failed calibration preserves previous target byte for byte");
    expect(loadTrackingCalibration(base+"/tracking.yml").generation==7,"Prior combined calibration remains valid");
    {cv::FileStorage f(base+"/viewer.yml",cv::FileStorage::WRITE);const TrackingCalibration c;f<<"schema_version"<<1<<"personal_scale_measured"<<1<<"known_distance_m"<<.7<<"face_scale"<<1.1<<"approximate"<<0<<"eye_head_m"<<"["<<c.eyeHeadM.x<<c.eyeHeadM.y<<c.eyeHeadM.z<<"]"<<"face_points_head_m"<<"[";for(const auto& p:c.facePointsHeadM)f<<"["<<p.x<<p.y<<p.z<<"]";f<<"]";}
    expect(cli(combine)==0,"Explicit measured viewer combines");
    const auto measured=loadTrackingCalibration(base+"/tracking.yml");expect(!measured.approximate,"Measured flags propagate into combined calibration");near(measured.faceScale,1.1,1e-12,"Personal scale preserved");
    expect(cli({"portal-calibrate","intrinsics","--kind","viewer","--output",base+"/bad.yml"})==1,"Wrong command option rejected");
    const std::vector<std::string> manual{"portal-calibrate","manual-extrinsics","--camera",base+"/camera.yml",
        "--position-x-m",".02","--position-y-m",".14","--position-z-m","-.003",
        "--assume-screen-normal","--output",base+"/manual.yml"};
    expect(cli(manual)==0,"Explicit manual position and orientation assumption accepted");
    {cv::FileStorage f(base+"/manual.yml",cv::FileStorage::READ);
        expect(static_cast<int>(f["approximate"])==1&&static_cast<int>(f["orientation_assumed"])==1,"Manual pose always labelled approximate");
        expect(f["rms_px"].empty()&&static_cast<int>(f["reprojection_rms_available"])==0,"No invented residual for manual pose");}
    auto manualCombine=combine;
    for(auto& argument:manualCombine)if(argument==base+"/extrinsics.yml")argument=base+"/manual.yml";
    expect(cli(manualCombine)==0,"Manual pose combines with measured viewer");
    const auto approximate=loadTrackingCalibration(base+"/tracking.yml");
    expect(approximate.approximate,"Measured viewer cannot promote an assumed camera pose to measured");
    const auto& transform=approximate.worldFromCamera;
    const auto origin=transform.apply({0,0,0,1});
    near(origin[0],.02,1e-12,"Manual optical centre X");near(origin[1],.14,1e-12,"Manual optical centre Y");near(origin[2],-.003,1e-12,"Manual optical centre Z");
    const auto right=transform.apply({1,0,0,0}),down=transform.apply({0,1,0,0}),forward=transform.apply({0,0,1,0});
    near(right[0],-1,0,"Outward camera image-right points to screen-left");
    near(down[1],-1,0,"Camera image-down points to screen-down");
    near(forward[2],1,0,"Camera forward points toward viewer; positive world Z");
    std::ifstream beforeManual(base+"/manual.yml");const std::string previousManual((std::istreambuf_iterator<char>(beforeManual)),{});beforeManual.close();
    auto missingAssumption=manual;missingAssumption.erase(std::find(missingAssumption.begin(),missingAssumption.end(),"--assume-screen-normal"));
    expect(cli(missingAssumption)==1,"No implicit orientation assumption");
    auto nonfinite=manual;nonfinite[std::find(nonfinite.begin(),nonfinite.end(),"--position-y-m")-nonfinite.begin()+1]="nan";
    expect(cli(nonfinite)==1,"Nonfinite manual position rejected");
    auto missingPosition=manual;auto position=std::find(missingPosition.begin(),missingPosition.end(),"--position-z-m");missingPosition.erase(position,position+2);
    expect(cli(missingPosition)==1,"All three position coordinates required");
    auto wrongMode=combine;wrongMode.push_back("--assume-screen-normal");expect(cli(wrongMode)==1,"Assumption flag rejected on other commands");
    std::ifstream afterManual(base+"/manual.yml");const std::string retainedManual((std::istreambuf_iterator<char>(afterManual)),{});
    expect(retainedManual==previousManual,"Invalid manual updates preserve prior pose byte for byte");
}
}
int main(){try{mathTests();fileTests();std::cout<<"calibration: "<<checks<<" synthetic checks passed; no real calibration performed\n";return 0;}catch(const std::exception& e){std::cerr<<"calibration FAILED: "<<e.what()<<'\n';return 1;}}
