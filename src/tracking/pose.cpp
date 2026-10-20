#include "portal/tracking.hpp"
#include "latest_slot.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/core.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <set>

namespace portal {
namespace {
void readArray(const cv::FileNode& node,double* out,size_t count,const std::string& key) {
    if(!node.isSeq()||node.size()!=count) throw std::runtime_error("tracking calibration: "+key+" requires "+std::to_string(count)+" numbers");
    size_t i=0;
    for(const auto& value:node) {
        if(!value.isInt()&&!value.isReal()) throw std::runtime_error("tracking calibration: nonnumeric "+key);
        out[i++]=double(value);
    }
}
}
TrackingConfig loadTrackingConfig(const std::string& path) {
    cv::FileStorage file(path,cv::FileStorage::READ);
    if(!file.isOpened())throw std::runtime_error("cannot read tracking runtime config: "+path);
    const std::set<std::string> known{"schema_version","hold_seconds","recover_seconds","long_loss_seconds","recovery_observations","min_confidence","max_reprojection_rms_px","max_speed_mps","max_abs_yaw_degrees","max_association_distance_m","ambiguity_distance_m","filter"};
    for(const auto& n:file.root())if(!known.count(n.name()))throw std::runtime_error("unknown tracking runtime key: "+n.name());
    auto number=[&](const cv::FileNode& parent,const std::string& key) {
        const auto n=parent[key];
        if(!n.isInt()&&!n.isReal())throw std::runtime_error("tracking runtime requires numeric "+key);
        const double value=double(n);if(!std::isfinite(value))throw std::runtime_error("tracking runtime requires finite "+key);return value;
    };
    if(number(file.root(),"schema_version")!=1)throw std::runtime_error("tracking runtime requires schema_version 1");
    TrackingConfig c;c.holdSeconds=number(file.root(),"hold_seconds");c.recoverSeconds=number(file.root(),"recover_seconds");
    c.longLossSeconds=number(file.root(),"long_loss_seconds");
    const double observations=number(file.root(),"recovery_observations");
    if(observations<1||observations>1000||std::floor(observations)!=observations)throw std::runtime_error("recovery_observations requires an integer 1..1000");
    c.recoveryObservations=int(observations);
    c.minConfidence=number(file.root(),"min_confidence");c.maxReprojectionRmsPx=number(file.root(),"max_reprojection_rms_px");
    c.maxSpeedMps=number(file.root(),"max_speed_mps");c.maxAbsYawDegrees=number(file.root(),"max_abs_yaw_degrees");
    c.maxAssociationDistanceM=number(file.root(),"max_association_distance_m");c.ambiguityDistanceM=number(file.root(),"ambiguity_distance_m");
    const auto filter=file["filter"];if(!filter.isMap())throw std::runtime_error("tracking runtime requires filter object");
    for(const auto& n:filter)if(n.name()!="min_cutoff_hz"&&n.name()!="beta"&&n.name()!="derivative_cutoff_hz")throw std::runtime_error("unknown tracking filter key: "+n.name());
    c.filter.minCutoffHz=number(filter,"min_cutoff_hz");c.filter.beta=number(filter,"beta");c.filter.derivativeCutoffHz=number(filter,"derivative_cutoff_hz");
    TrackingEngine validation({},c);(void)validation;return c;
}
void validateTrackingCalibration(const TrackingCalibration& c) {
    if(c.schemaVersion!=1||!tracking_detail::validCaptureDimensions(c.imageWidth,c.imageHeight)||c.generation==0)
        throw std::runtime_error("tracking calibration requires schema 1, positive generation, dimensions 1..8192 and at most 16777216 pixels");
    for(double x:c.cameraMatrix) if(!std::isfinite(x)) throw std::runtime_error("nonfinite camera matrix");
    const auto& k=c.cameraMatrix;
    if(k[0]<=0||k[4]<=0||std::abs(k[6])+std::abs(k[7])+std::abs(k[8]-1)+std::abs(k[3])>1e-9)
        throw std::runtime_error("invalid pinhole camera matrix");
    if(c.distortion.size()!=0&&c.distortion.size()!=4&&c.distortion.size()!=5&&c.distortion.size()!=8&&c.distortion.size()!=12&&c.distortion.size()!=14)
        throw std::runtime_error("distortion must have 0/4/5/8/12/14 coefficients");
    for(double x:c.distortion) if(!std::isfinite(x)) throw std::runtime_error("nonfinite distortion");
    for(double x:c.worldFromCamera.m) if(!std::isfinite(x)) throw std::runtime_error("nonfinite T_W_C");
    const auto& m=c.worldFromCamera.m;
    if(std::abs(m[3])+std::abs(m[7])+std::abs(m[11])+std::abs(m[15]-1)>1e-8)
        throw std::runtime_error("T_W_C must be an affine rigid transform, column-major");
    Vec3 x{m[0],m[1],m[2]},y{m[4],m[5],m[6]},z{m[8],m[9],m[10]};
    if(std::abs(length(x)-1)+std::abs(length(y)-1)+std::abs(length(z)-1)+std::abs(dot(x,y))+std::abs(dot(x,z))+std::abs(dot(y,z))>1e-6||dot(cross(x,y),z)<0.999999)
        throw std::runtime_error("T_W_C rotation must be orthonormal and right-handed");
    if(!std::isfinite(c.faceScale)||c.faceScale<=0||!finite(c.eyeHeadM)) throw std::runtime_error("invalid personal face scale or eye_H");
    for(auto p:c.facePointsHeadM) if(!finite(p)) throw std::runtime_error("nonfinite 3D face point");
    double volume=0;
    for(size_t i=0;i<5;i++) for(size_t j=i+1;j<5;j++) for(size_t k2=j+1;k2<5;k2++) for(size_t l=k2+1;l<5;l++)
        volume=std::max(volume,std::abs(dot(c.facePointsHeadM[j]-c.facePointsHeadM[i],cross(c.facePointsHeadM[k2]-c.facePointsHeadM[i],c.facePointsHeadM[l]-c.facePointsHeadM[i]))));
    if(volume<1e-10) throw std::runtime_error("five face model points must be noncoplanar (metres)");
}
TrackingCalibration loadTrackingCalibration(const std::string& path) {
    cv::FileStorage file(path,cv::FileStorage::READ);
    if(!file.isOpened()) throw std::runtime_error("cannot read tracking calibration: "+path);
    TrackingCalibration c;
    for(auto key:{"schema_version","image_width_px","image_height_px","camera_matrix","distortion","T_W_C_column_major","face_points_head_m","eye_head_m","face_scale","approximate","calibration_generation"})
        if(file[key].empty()) throw std::runtime_error(std::string("tracking calibration missing ")+key);
    c.schemaVersion=int(file["schema_version"]); c.imageWidth=int(file["image_width_px"]); c.imageHeight=int(file["image_height_px"]);
    readArray(file["camera_matrix"],c.cameraMatrix.data(),9,"camera_matrix");
    readArray(file["T_W_C_column_major"],c.worldFromCamera.m.data(),16,"T_W_C_column_major");
    double eye[3];readArray(file["eye_head_m"],eye,3,"eye_head_m");c.eyeHeadM={eye[0],eye[1],eye[2]};
    auto faces=file["face_points_head_m"];
    if(!faces.isSeq()||faces.size()!=5) throw std::runtime_error("face_points_head_m requires five 3D points");
    for(size_t i=0;i<5;i++) { double p[3];readArray(faces[int(i)],p,3,"face point");c.facePointsHeadM[i]={p[0],p[1],p[2]}; }
    auto distortion=file["distortion"];
    if(!distortion.isSeq()) throw std::runtime_error("distortion requires array");
    for(const auto& n:distortion) { if(!n.isReal()&&!n.isInt()) throw std::runtime_error("nonnumeric distortion");c.distortion.push_back(double(n)); }
    c.faceScale=double(file["face_scale"]); c.approximate=int(file["approximate"])!=0;
    const double generation=double(file["calibration_generation"]);
    if(!std::isfinite(generation)||generation<1||generation>9007199254740991.0||std::floor(generation)!=generation)
        throw std::runtime_error("calibration_generation requires a positive exactly representable integer");
    c.generation=uint64_t(generation); validateTrackingCalibration(c); return c;
}
namespace {
using Landmarks=std::array<std::array<double,2>,5>;
PoseEstimate finishPose(const TrackingCalibration& c,const std::vector<cv::Point3d>& object,const std::vector<cv::Point2d>& image,
                        const cv::Matx33d& K,const cv::Mat& dist,const cv::Vec3d& rotation,const cv::Vec3d& translation) {
    PoseEstimate result;
    if(!cv::checkRange(cv::Mat(rotation))||!cv::checkRange(cv::Mat(translation))) {result.reason="nonfinite_pose";return result;}
    cv::Matx33d R;cv::Rodrigues(rotation,R);
    for(auto p:object) if((R*cv::Vec3d(p.x,p.y,p.z)+translation)[2]<=0) {result.reason="landmark_behind_camera";return result;}
    const auto eye=c.eyeHeadM*c.faceScale;
    const cv::Vec3d eyeCamera=R*cv::Vec3d(eye.x,eye.y,eye.z)+translation;
    const auto world=c.worldFromCamera.apply({eyeCamera[0],eyeCamera[1],eyeCamera[2],1});
    result.eyeWorldM={world[0],world[1],world[2]};result.cameraDepthM=eyeCamera[2];
    result.yawDegrees=std::atan2(R(0,2),R(2,2))*180.0/CV_PI;
    std::vector<cv::Point2d> projected;cv::projectPoints(object,rotation,translation,K,dist,projected);
    double squared=0;
    for(size_t i=0;i<projected.size();i++) {const auto d=projected[i]-image[i];squared+=d.dot(d);}
    result.reprojectionRmsPx=std::sqrt(squared/double(projected.size()));
    result.landmarksUsed=int(projected.size());
    for(size_t i=0;i<3;i++) {result.rotationVector[i]=rotation[int(i)];result.translationM[i]=translation[int(i)];}
    result.valid=finite(result.eyeWorldM)&&std::isfinite(result.reprojectionRmsPx)&&result.cameraDepthM>0&&std::isfinite(result.yawDegrees);
    if(!result.valid) result.reason="nonfinite_pose";
    return result;
}
double landmarkSpan(const Landmarks& l) {
    double lo=l[0][0],hi=l[0][0];
    for(const auto& p:l) {lo=std::min(lo,p[0]);hi=std::max(hi,p[0]);}
    return hi-lo;
}
double largestShift(const Landmarks& a,const Landmarks& b) {
    double worst=0;
    for(size_t i=0;i<5;i++) worst=std::max(worst,std::hypot(a[i][0]-b[i][0],a[i][1]-b[i][1]));
    return worst;
}
} // namespace

PoseEstimate estimateFacePose(const TrackingCalibration& c,const Landmarks& pixels,const PoseEstimate* initial,const LandmarkVisibility* visible) {
    validateTrackingCalibration(c);
    PoseEstimate result;
    std::vector<cv::Point3d> object;
    std::vector<cv::Point2d> image;
    for(size_t i=0;i<5;i++) {
        if(visible&&!(*visible)[i]) continue;
        if(!std::isfinite(pixels[i][0])||!std::isfinite(pixels[i][1])) {result.reason="nonfinite_landmarks";return result;}
        auto p=c.facePointsHeadM[i]*c.faceScale; object.emplace_back(p.x,p.y,p.z); image.emplace_back(pixels[i][0],pixels[i][1]);
    }
    const bool warmAvailable=initial&&initial->valid&&initial->translationM[2]>0;
    if(object.size()<3) {result.reason="too_few_landmarks";return result;}
    if(object.size()<5&&!warmAvailable) {result.reason="partial_face_without_previous_pose";return result;}
    const cv::Matx33d K(c.cameraMatrix.data());
    const cv::Mat dist(c.distortion,true);
    try {
        // Five noncoplanar points need EPNP first. ITERATIVE receives this valid initial solution.
        // A partial face is solved from the previous pose only (three or four points).
        cv::Vec3d rotation,translation;
        if(object.size()<5) result.reason="partial_face";
        else if(!cv::solvePnP(object,image,K,dist,rotation,translation,false,cv::SOLVEPNP_EPNP)) result.reason="epnp_failed";
        else if(!cv::checkRange(cv::Mat(rotation))||!cv::checkRange(cv::Mat(translation))||translation[2]<=0) result.reason="invalid_epnp_pose";
        else if(!cv::solvePnP(object,image,K,dist,rotation,translation,true,cv::SOLVEPNP_ITERATIVE)) result.reason="iterative_failed";
        else result=finishPose(c,object,image,K,dist,rotation,translation);
        if(warmAvailable) {
            cv::Vec3d warmRotation(initial->rotationVector[0],initial->rotationVector[1],initial->rotationVector[2]);
            cv::Vec3d warmTranslation(initial->translationM[0],initial->translationM[1],initial->translationM[2]);
            if(cv::solvePnP(object,image,K,dist,warmRotation,warmTranslation,true,cv::SOLVEPNP_ITERATIVE)) {
                PoseEstimate warm=finishPose(c,object,image,K,dist,warmRotation,warmTranslation);
                warm.warmStarted=true;
                if(warm.valid&&(!result.valid||warm.reprojectionRmsPx<=result.reprojectionRmsPx+0.05)) result=warm;
                else if(!warm.valid&&!result.valid) result.reason=warm.reason;
            }
        }
    } catch(const cv::Exception& e) {result=PoseEstimate{};result.reason=std::string("pnp_error: ")+e.what();}
    return result;
}

FacePoseSolver::FacePoseSolver(TrackingCalibration calibration,FacePoseSolverConfig config)
    :calibration_(std::move(calibration)),config_(config) {
    validateTrackingCalibration(calibration_);
    if(config_.maxAgeNs<=0||!std::isfinite(config_.maxLandmarkShiftFraction)||config_.maxLandmarkShiftFraction<=0)
        throw std::invalid_argument("invalid pose solver warm-start limits");
}

std::vector<PoseEstimate> FacePoseSolver::solve(const std::vector<Landmarks>& faces,int64_t captureNs) {
    return solve(faces,std::vector<LandmarkVisibility>(faces.size(),LandmarkVisibility{{true,true,true,true,true}}),captureNs);
}

std::vector<PoseEstimate> FacePoseSolver::solve(const std::vector<Landmarks>& faces,const std::vector<LandmarkVisibility>& visibility,int64_t captureNs) {
    if(visibility.size()!=faces.size()) throw std::invalid_argument("one landmark visibility per face");
    // The face continuing the previous one: the smallest landmark shift within the limit.
    int match=-1;
    double best=0;
    const bool fresh=config_.warmStart&&have_&&captureNs>lastNs_&&captureNs-lastNs_<=config_.maxAgeNs;
    if(fresh) for(size_t i=0;i<faces.size();i++) {
        const double shift=largestShift(faces[i],lastLandmarks_);
        const double span=std::max(landmarkSpan(lastLandmarks_),1.0);
        if(shift<=config_.maxLandmarkShiftFraction*span&&(match<0||shift<best)) {match=int(i);best=shift;}
    }
    std::vector<PoseEstimate> poses;
    poses.reserve(faces.size());
    for(size_t i=0;i<faces.size();i++) {
        poses.push_back(estimateFacePose(calibration_,faces[i],int(i)==match?&last_:nullptr,&visibility[i]));
        if(poses.back().warmStarted) ++warm_;
    }
    // Remember the continuing face, else the largest (nearest) valid one.
    int keep=match>=0&&poses[size_t(match)].valid?match:-1;
    if(keep<0) for(size_t i=0;i<faces.size();i++)
        if(poses[i].valid&&(keep<0||landmarkSpan(faces[i])>landmarkSpan(faces[size_t(keep)]))) keep=int(i);
    if(keep>=0) {have_=true;last_=poses[size_t(keep)];lastLandmarks_=faces[size_t(keep)];lastNs_=captureNs;}
    return poses;
}

void FacePoseSolver::reset() {have_=false;last_=PoseEstimate{};lastNs_=0;}

bool faceNearImageEdge(const std::array<double,4>& r,int imageWidth,int imageHeight,double fraction) {
    const double border=std::min({r[0],r[1],double(imageWidth)-(r[0]+r[2]),double(imageHeight)-(r[1]+r[3])});
    return border<fraction*std::max(r[2],1.0);
}
} // namespace portal
