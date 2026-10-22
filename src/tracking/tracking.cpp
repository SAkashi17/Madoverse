#include "portal/tracking.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace portal {
namespace {
double alpha(double cutoff,double dt) { const double r=2.0*3.14159265358979323846*cutoff*dt; return r/(1+r); }
bool positive(double x) { return std::isfinite(x)&&x>0; }
double seconds(int64_t a,int64_t b) { return double(a-b)*1e-9; }
std::string invalidCandidate(const EyeCandidate& c,const TrackingConfig& k) {
    if(!c.rejectionReason.empty()) return c.rejectionReason;
    if(!finite(c.eyeWorldM)||!std::isfinite(c.confidence)||!std::isfinite(c.reprojectionRmsPx)||
       !std::isfinite(c.cameraDepthM)||!std::isfinite(c.yawDegrees)) return "nonfinite_observation";
    if(c.confidence<k.minConfidence||c.confidence>1.0) return "low_confidence";
    if(k.maxReprojectionRmsMm>0&&c.reprojectionRmsM>0) {
        if(!std::isfinite(c.reprojectionRmsM)||c.reprojectionRmsPx<0||c.reprojectionRmsM*1e3>k.maxReprojectionRmsMm) return "reprojection_error";
    } else if(c.reprojectionRmsPx<0||c.reprojectionRmsPx>k.maxReprojectionRmsPx) return "reprojection_error";
    if(c.cameraDepthM<=0) return "behind_camera";
    if(std::abs(c.yawDegrees)>k.maxAbsYawDegrees) return "head_orientation";
    if(c.hasImageGeometry) {
        for(double x:c.rectanglePx) if(!std::isfinite(x)) return "nonfinite_image_geometry";
        if(c.rectanglePx[2]<=0||c.rectanglePx[3]<=0) return "invalid_face_rectangle";
        for(auto p:c.landmarksPx) for(double x:p) if(!std::isfinite(x)) return "nonfinite_landmarks";
    }
    return {};
}
double associationScore(const EyeCandidate& c,const EyeCandidate& last) {
    double score=length(c.eyeWorldM-last.eyeWorldM);
    if(c.hasImageGeometry&&last.hasImageGeometry) {
        const double w=std::max(1.0,last.rectanglePx[2]);
        const double dx=c.rectanglePx[0]+c.rectanglePx[2]*0.5-last.rectanglePx[0]-last.rectanglePx[2]*0.5;
        const double dy=c.rectanglePx[1]+c.rectanglePx[3]*0.5-last.rectanglePx[1]-last.rectanglePx[3]*0.5;
        double sq=0;
        for(size_t i=0;i<5;i++) for(size_t j=0;j<2;j++) {
            const double d=c.landmarksPx[i][j]-last.landmarksPx[i][j]; sq+=d*d;
        }
        score+=0.05*std::hypot(dx,dy)/w+0.02*std::sqrt(sq/5)/w;
    }
    return score;
}
}

int64_t monotonicNowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
const char* toString(TrackingState s) {
    switch(s) {
    case TrackingState::unacquired:return "unacquired";
    case TrackingState::tracking:return "tracking";
    case TrackingState::holding:return "holding";
    case TrackingState::waiting:return "waiting";
    case TrackingState::recovering:return "recovering";
    }
    throw std::invalid_argument("unknown tracking state");
}
TrackingState trackingStateFromString(const std::string& s) {
    for(auto k:{TrackingState::unacquired,TrackingState::tracking,TrackingState::holding,TrackingState::waiting,TrackingState::recovering})
        if(s==toString(k)) return k;
    throw std::runtime_error("unknown tracking state: "+s);
}
EyePresentation::EyePresentation(double transitionSeconds) {
    if(!std::isfinite(transitionSeconds)||transitionSeconds<0||transitionSeconds>.1)
        throw std::invalid_argument("eye transition must be 0..0.1 seconds");
    durationNs_=int64_t(std::llround(transitionSeconds*1e9));
}
Vec3 EyePresentation::update(const EyeSample& sample,int64_t nowNs) {
    if(nowNs<0||!finite(sample.eyeFilteredWorldM)) throw std::invalid_argument("presentation requires finite eye and nonnegative clock");
    const bool discontinuity=!initialized_||nowNs<lastNowNs_||sample.resetGeneration!=reset_||
        sample.targetGeneration!=target_||sample.calibrationGeneration!=calibration_;
    if(discontinuity||durationNs_==0) {
        if(!initialized_||sample.accepted||sample.state==TrackingState::unacquired||durationNs_==0)
            eye_=sample.eyeFilteredWorldM;
        moving_=false;
    } else if(!sample.accepted||(sample.state!=TrackingState::tracking&&sample.state!=TrackingState::recovering)) {
        moving_=false; // Loss freezes the exact displayed position, including an unfinished transition.
    } else {
        if(moving_) {
            const double t=std::clamp(double(nowNs-startedNs_)/durationNs_,0.0,1.0);
            eye_=from_*(1-t)+to_*t;
            if(t>=1) moving_=false;
        }
        if(sample.sequence!=sequence_) {
            from_=eye_;to_=sample.eyeFilteredWorldM;startedNs_=nowNs;moving_=true;
        }
    }
    initialized_=true;lastNowNs_=nowNs;sequence_=sample.sequence;reset_=sample.resetGeneration;
    target_=sample.targetGeneration;calibration_=sample.calibrationGeneration;
    return eye_;
}
OneEuroFilter::OneEuroFilter(OneEuroConfig config):config_(config) {
    if(!positive(config.minCutoffHz)||!positive(config.derivativeCutoffHz)||!std::isfinite(config.beta)||config.beta<0)
        throw std::invalid_argument("One Euro cutoffs must be positive Hz; beta must be finite and nonnegative");
}
void OneEuroFilter::reset() { initialized_=false; }
Vec3 OneEuroFilter::filter(Vec3 sample,int64_t observedNs) {
    if(!finite(sample)) throw std::invalid_argument("One Euro requires finite world metres");
    if(!initialized_||observedNs<=time_) {
        initialized_=true; time_=observedNs; raw_=filtered_=sample; derivative_={}; cutoff_=config_.minCutoffHz; return sample;
    }
    const double dt=seconds(observedNs,time_),da=alpha(config_.derivativeCutoffHz,dt);
    derivative_=derivative_*(1-da)+(sample-raw_)*(da/dt);
    cutoff_=config_.minCutoffHz+config_.beta*length(derivative_);
    const double a=alpha(cutoff_,dt);
    filtered_=filtered_*(1-a)+sample*a; raw_=sample; time_=observedNs;
    return filtered_;
}

TrackingEngine::TrackingEngine(Vec3 referenceEye,TrackingConfig config)
    :config_(config),filter_(config.filter),reference_(referenceEye) {
    if(!finite(referenceEye)||!positive(config.holdSeconds)||!positive(config.recoverSeconds)||
       !positive(config.longLossSeconds)||config.longLossSeconds<config.holdSeconds||config.recoveryObservations<1||
       !positive(config.maxReprojectionRmsPx)||!std::isfinite(config.maxReprojectionRmsMm)||config.maxReprojectionRmsMm<0||
       !positive(config.maxSpeedMps)||!positive(config.maxAbsYawDegrees)||
       !positive(config.maxAssociationDistanceM)||!positive(config.ambiguityDistanceM)||
       !std::isfinite(config.minConfidence)||config.minConfidence<0||config.minConfidence>1)
        throw std::invalid_argument("invalid tracking thresholds");
    sample_.eyeRawWorldM=sample_.eyeFilteredWorldM=referenceEye;
}
void TrackingEngine::lose(int64_t now,const std::string& reason,bool ambiguous) {
    sample_.accepted=false; sample_.rejectionReason=reason;
    recoveryCount_=0; recoveryStartNs_=-1;
    if(ambiguous||reason=="timestamp_regression") lastAcceptedWasTracking_=false;
    if(!targetSet_) { sample_.state=ambiguous?TrackingState::waiting:TrackingState::unacquired; return; }
    const double age=lastAcceptedNs_<0?config_.longLossSeconds:seconds(now,lastAcceptedNs_);
    sample_.state=(!ambiguous&&age<=config_.holdSeconds)?TrackingState::holding:TrackingState::waiting;
    if(age>=config_.longLossSeconds&&!longLossReset_) {
        filter_.reset(); sample_.resetGeneration++; longLossReset_=true;lastAcceptedWasTracking_=false;
    }
}
EyeSample TrackingEngine::advance(int64_t nowNs) {
    // Do not treat missing render ticks as observations. Only age the last accepted input.
    if(targetSet_&&lastAcceptedNs_>=0&&nowNs>lastAcceptedNs_) {
        const double age=seconds(nowNs,lastAcceptedNs_);
        // While observations keep arriving, the last rejection says why none was accepted;
        // input_stale only when no input came within the hold time.
        const bool recentInput=lastInputNs_>=0&&seconds(nowNs,lastInputNs_)<=config_.holdSeconds;
        if(age>config_.holdSeconds)
            lose(nowNs,recentInput&&!sample_.rejectionReason.empty()?sample_.rejectionReason:std::string("input_stale"));
    }
    return sample_;
}
void TrackingEngine::resetTarget(int64_t notBeforeCaptureNs) {
    if(notBeforeCaptureNs<0) throw std::invalid_argument("target reset requires a nonnegative capture cutoff");
    notBeforeCaptureNs_=notBeforeCaptureNs;
    targetSet_=false; lastInputNs_=lastAcceptedNs_=recoveryStartNs_=-1;
    recoveryCount_=0; reacquireCount_=0; filter_.reset(); longLossReset_=false;lastAcceptedWasTracking_=false;
    sample_.resetGeneration++; sample_.state=TrackingState::unacquired;
    sample_.accepted=false; sample_.rejectionReason="target_reset";
    sample_.eyeRawWorldM=sample_.eyeFilteredWorldM=reference_;
}
EyeSample TrackingEngine::process(uint64_t sequence,int64_t captureNs,int64_t completedNs,
                                  const std::vector<EyeCandidate>& candidates,uint64_t calibrationGeneration) {
    if(calibrationGeneration==0) throw std::invalid_argument("calibration generation must be positive");
    if(captureNs>=0&&captureNs<notBeforeCaptureNs_) {
        // A DNN result already in flight at reset must not acquire a target in the new session.
        auto rejected=sample_;rejected.sequence=sequence;rejected.captureReceivedNs=captureNs;
        rejected.estimateCompletedNs=completedNs;rejected.accepted=false;rejected.rejectionReason="before_target_reset";
        return rejected;
    }
    if(lastInputNs_>=0&&sequence==sample_.sequence) return sample_; // same sample never filtered twice
    const uint64_t previousSequence=sample_.sequence;
    sample_.sequence=sequence; sample_.captureReceivedNs=captureNs; sample_.estimateCompletedNs=completedNs;
    sample_.accepted=false;
    if(sample_.calibrationGeneration!=0&&sample_.calibrationGeneration!=calibrationGeneration) {
        filter_.reset(); sample_.resetGeneration++; recoveryCount_=0; recoveryStartNs_=-1;
        // Old and new world coordinates cannot be compared for target association or speed.
        // Restart the association session; multiple candidates still require an unambiguous target.
        targetSet_=false; lastAcceptedNs_=-1;
        lastAcceptedWasTracking_=false;
        sample_.state=TrackingState::waiting; longLossReset_=true;
    }
    sample_.calibrationGeneration=calibrationGeneration;
    if(captureNs<0||completedNs<captureNs||(lastInputNs_>=0&&(captureNs<=lastInputNs_||sequence<previousSequence))) {
        filter_.reset(); sample_.resetGeneration++;
        lose(std::max(lastInputNs_,completedNs),"timestamp_regression");
        return sample_;
    }
    lastInputNs_=captureNs;
    // A gap is a loss even when no render tick or explicit missing-input callback ran in between.
    if(targetSet_&&lastAcceptedNs_>=0&&seconds(captureNs,lastAcceptedNs_)>config_.holdSeconds)
        lose(captureNs,"input_gap");
    // After a long loss, a single face that stays in one place for recovery_observations becomes
    // the new target (the viewer back somewhere else, e.g. after looking in from above). A short
    // loss never switches to a distant face, and several faces never re-acquire.
    if(targetSet_&&lastAcceptedNs_>=0&&seconds(captureNs,lastAcceptedNs_)>=config_.longLossSeconds) {
        const EyeCandidate* only=nullptr;int qualified=0;
        for(const auto& c:candidates) if(invalidCandidate(c,config_).empty()) {++qualified;only=&c;}
        if(qualified==1&&length(only->eyeWorldM-lastRaw_)>config_.maxAssociationDistanceM) {
            const bool consistent=reacquireCount_>0&&length(only->eyeWorldM-reacquireEye_)<=config_.maxAssociationDistanceM&&
                                  seconds(captureNs,reacquireNs_)<=config_.holdSeconds;
            reacquireCount_=consistent?reacquireCount_+1:1;reacquireEye_=only->eyeWorldM;reacquireNs_=captureNs;
            if(reacquireCount_<config_.recoveryObservations) {lose(completedNs,"target_reacquiring");return sample_;}
            targetSet_=false;lastAcceptedNs_=-1;reacquireCount_=0; // acquired below as a new target
        } else reacquireCount_=0;
    } else reacquireCount_=0;
    std::vector<std::pair<double,const EyeCandidate*>> valid;
    std::string reject="no_face";
    for(const auto& c:candidates) {
        auto reason=invalidCandidate(c,config_);
        if(!reason.empty()) { reject=reason; continue; }
        if(targetSet_&&length(c.eyeWorldM-lastRaw_)>config_.maxAssociationDistanceM) { reject="target_mismatch"; continue; }
        valid.push_back({targetSet_?associationScore(c,lastCandidate_):0,&c});
    }
    if(valid.empty()) { lose(completedNs,reject); return sample_; }
    std::sort(valid.begin(),valid.end(),[](auto a,auto b){return a.first<b.first;});
    if(valid.size()>1&&(!targetSet_||valid[1].first-valid[0].first<config_.ambiguityDistanceM)) {
        lose(completedNs,"ambiguous_candidates",true); return sample_;
    }
    const auto& c=*valid[0].second;
    if(lastAcceptedNs_>=0&&!longLossReset_) {
        const double dt=seconds(captureNs,lastAcceptedNs_);
        if(dt<=0||length(c.eyeWorldM-lastRaw_)/dt>config_.maxSpeedMps) {
            lose(completedNs,"implausible_speed"); return sample_;
        }
    }
    if(!targetSet_) {
        targetSet_=true; sample_.targetGeneration++; sample_.resetGeneration++;
        filter_.reset(); sample_.state=TrackingState::tracking;
    } else if(lastAcceptedWasTracking_&&lastAcceptedNs_>=0&&!longLossReset_&&seconds(captureNs,lastAcceptedNs_)<=config_.holdSeconds) {
        // A brief rejected observation does not lose an established target. All
        // quality/association/speed gates above still pass before this resume.
        sample_.state=TrackingState::tracking;recoveryCount_=0;recoveryStartNs_=-1;
    } else if(sample_.state!=TrackingState::tracking) {
        if(recoveryCount_==0) { recoveryStartEye_=sample_.eyeFilteredWorldM; recoveryStartNs_=-1; }
        recoveryCount_++;
        sample_.state=TrackingState::recovering;
        if(recoveryCount_>=config_.recoveryObservations&&recoveryStartNs_<0) recoveryStartNs_=captureNs;
    }
    sample_.eyeRawWorldM=c.eyeWorldM;
    const Vec3 filtered=filter_.filter(c.eyeWorldM,captureNs);
    sample_.filterCutoffHz=filter_.cutoffHz();
    if(sample_.state==TrackingState::recovering) {
        const double blend=recoveryStartNs_<0?0:std::min(1.0,std::max(0.0,seconds(captureNs,recoveryStartNs_)/config_.recoverSeconds));
        sample_.eyeFilteredWorldM=recoveryStartEye_*(1-blend)+filtered*blend;
        if(blend>=1) sample_.state=TrackingState::tracking;
    } else sample_.eyeFilteredWorldM=filtered;
    sample_.detectionConfidence=float(c.confidence); sample_.reprojectionRmsPx=float(c.reprojectionRmsPx);
    sample_.accepted=true; sample_.rejectionReason.clear();
    lastAcceptedNs_=captureNs; lastRaw_=c.eyeWorldM; lastCandidate_=c; longLossReset_=false;
    lastAcceptedWasTracking_=sample_.state==TrackingState::tracking;
    return sample_;
}
} // namespace portal
