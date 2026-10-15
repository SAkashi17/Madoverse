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
PoseEstimate estimateFacePose(const TrackingCalibration& c,const std::array<std::array<double,2>,5>& pixels) {
    validateTrackingCalibration(c);
    PoseEstimate result;
    std::vector<cv::Point3d> object;
    std::vector<cv::Point2d> image;
    for(size_t i=0;i<5;i++) {
        if(!std::isfinite(pixels[i][0])||!std::isfinite(pixels[i][1])) {result.reason="nonfinite_landmarks";return result;}
        auto p=c.facePointsHeadM[i]*c.faceScale; object.emplace_back(p.x,p.y,p.z); image.emplace_back(pixels[i][0],pixels[i][1]);
    }
    const cv::Matx33d K(c.cameraMatrix.data());
    const cv::Mat dist(c.distortion,true);
    cv::Vec3d rotation,translation;
    try {
        // Five noncoplanar points need EPNP first. ITERATIVE receives this valid initial solution.
        if(!cv::solvePnP(object,image,K,dist,rotation,translation,false,cv::SOLVEPNP_EPNP)) {result.reason="epnp_failed";return result;}
        if(!cv::checkRange(cv::Mat(rotation))||!cv::checkRange(cv::Mat(translation))||translation[2]<=0) {result.reason="invalid_epnp_pose";return result;}
        if(!cv::solvePnP(object,image,K,dist,rotation,translation,true,cv::SOLVEPNP_ITERATIVE)) {result.reason="iterative_failed";return result;}
        cv::Matx33d R;cv::Rodrigues(rotation,R);
        for(auto p:object) if((R*cv::Vec3d(p.x,p.y,p.z)+translation)[2]<=0) {result.reason="landmark_behind_camera";return result;}
        const auto eye=c.eyeHeadM*c.faceScale;
        const cv::Vec3d eyeCamera=R*cv::Vec3d(eye.x,eye.y,eye.z)+translation;
        const auto world=c.worldFromCamera.apply({eyeCamera[0],eyeCamera[1],eyeCamera[2],1});
        result.eyeWorldM={world[0],world[1],world[2]};result.cameraDepthM=eyeCamera[2];
        result.yawDegrees=std::atan2(R(0,2),R(2,2))*180.0/CV_PI;
        std::vector<cv::Point2d> projected;cv::projectPoints(object,rotation,translation,K,dist,projected);
        double squared=0;
        for(size_t i=0;i<5;i++) {const auto d=projected[i]-image[i];squared+=d.dot(d);}
        result.reprojectionRmsPx=std::sqrt(squared/5.0);
        for(size_t i=0;i<3;i++) {result.rotationVector[i]=rotation[int(i)];result.translationM[i]=translation[int(i)];}
        result.valid=finite(result.eyeWorldM)&&std::isfinite(result.reprojectionRmsPx)&&result.cameraDepthM>0&&std::isfinite(result.yawDegrees);
        if(!result.valid) result.reason="nonfinite_pose";
    } catch(const cv::Exception& e) {result.reason=std::string("pnp_error: ")+e.what();}
    return result;
}
} // namespace portal
