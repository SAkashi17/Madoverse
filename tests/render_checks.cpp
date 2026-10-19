#include "portal/renderer.hpp"
#include "portal/tracking.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <limits>
#include <stdexcept>
#include <thread>
using namespace portal;
namespace {
void require(bool condition,const std::string& message){if(!condition)throw std::runtime_error(message);}
Surface front(std::string id="A"){Surface s;s.id=id;s.a={-.30,-.20,0};s.b={.30,-.20,0};s.c={-.30,.20,0};s.internalWidth=s.outputWidth=64;s.internalHeight=s.outputHeight=48;return s;}
void drain(Renderer& r){auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(30);while(r.pending()){r.poll();require(std::chrono::steady_clock::now()<limit,"GPU completion timeout");std::this_thread::sleep_for(std::chrono::milliseconds(1));}}
void frame(Renderer& r,uint64_t index,Vec3 eye={0,0,.8},bool reset=false){RenderSnapshot s;s.eye=eye;s.frameId=index;s.sceneTime=index/30.0;s.resetHistory=reset;while(!r.render(s)){r.poll();std::this_thread::sleep_for(std::chrono::milliseconds(1));}r.poll();}
void run(Renderer& r,uint64_t first,int count,Vec3 eye={0,0,.8}){for(int i=0;i<count;i++)frame(r,first+i,eye);drain(r);}
double mse(const std::vector<float>& x,const std::vector<float>& ref,const std::vector<uint32_t>& ids,bool diffuseOnly=false){require(x.size()==ref.size(),"Image sizes differ");double error=0;size_t n=0;for(size_t p=0;p<x.size()/4;p++){if(diffuseOnly&&(ids[p*2+1]!=0||ids[p*2]==0))continue;for(int c=0;c<3;c++){double d=x[p*4+c]-ref[p*4+c];error+=d*d;n++;}}require(n>0,"Empty image error mask");return error/n;}
void finiteImage(const std::vector<float>& image){double energy=0;for(size_t p=0;p<image.size();p++){require(std::isfinite(image[p]),"Nonfinite HDR value");if(p%4!=3){require(image[p]>=0,"Negative radiance");energy+=image[p];}}require(energy>1,"Scene rendered black");}
}
int main(int argc,char** argv){try{
 std::string root=argc>1?argv[1]:".",output=argc>2?argv[2]:"artifacts/render";std::filesystem::create_directories(output);
 RendererOptions base;base.resourceRoot=root;base.mode="pt_reference";base.samplesPerFrame=64;base.seed=619;auto surface=front();
 std::vector<float> ref,secondRef;std::vector<uint32_t> ids;double emitterError=0,directLightRelativeError=0,seedDifference=0,referenceSeedMse=0,seed2OneError=0,seed2MediumError=0,oneError=0,mediumError=0,temporalError=0,filteredError=0;
 double baselineSequenceError=0,temporalSequenceError=0,filteredSequenceError=0,baselineFlicker=0,temporalFlicker=0,filteredFlicker=0;std::string glMetrics,realtimeMetrics;
 {
  Renderer r(base);r.configure({surface});run(r,0,16);ref=r.captureHdr("A");ids=r.captureIds("A");finiteImage(ref);r.saveHdr("A",output+"/reference-1024spp.pfm");glMetrics=r.metrics();
  auto hist=r.captureHistory("A");require(*std::max_element(hist.begin(),hist.end())>1,"Reference accumulation missing");

 }
 {
  Renderer r(base);Surface ceiling=front("light");ceiling.a={-.20,.3,-.88};ceiling.b={.20,.3,-.88};ceiling.c={-.20,.3,-.38};ceiling.internalWidth=ceiling.outputWidth=8;ceiling.internalHeight=ceiling.outputHeight=8;r.configure({ceiling});run(r,0,1,{0,.2,-.65});auto hdr=r.captureHdr("light");size_t p=(4*8+4)*4;for(int c=0;c<3;c++)emitterError=std::max(emitterError,std::abs(double(hdr[p+c])-(c==0?9.0:c==1?8.4:7.5)));require(emitterError<.00001,"Direct area-light emission differs from physical Le");
 }
 {
  auto o=base;o.seed=620;Renderer r(o);r.configure({surface});run(r,0,1);auto medium=r.captureHdr("A");run(r,1,15);auto image=r.captureHdr("A");secondRef=image;seed2MediumError=mse(medium,image,ids);referenceSeedMse=mse(image,ref,ids);finiteImage(image);require(referenceSeedMse<.002,"1024spp reference is unstable across seeds");r.saveHdr("A",output+"/reference-seed2-1024spp.pfm");
 }
 // Independent numerical irradiance for an unobstructed Lambertian floor point.
 {
  auto o=base;o.maxInteractions=2;Renderer r(o);Surface point=front("point");point.a={-.501,.1,.101};point.b={-.499,.1,.101};point.c={-.501,.1,.099};point.outputWidth=point.outputHeight=point.internalWidth=point.internalHeight=1;r.configure({point});run(r,0,64,{-.5,.3,.1});auto hdr=r.captureHdr("point");require(r.captureIds("point")[0]==1,"Analytic Lambert test missed floor");auto position=r.capturePositions("point");require(std::abs(position[0]+.5)<1e-6&&std::abs(position[1]+.15)<1e-6&&std::abs(position[2]-.1)<1e-6,"Known floor-plane intersection differs");
  double irradiance=0;const int steps=512;const double height=.445+.15,dx=.44/steps,dz=.55/steps;
  for(int x=0;x<steps;x++)for(int z=0;z<steps;z++){double lx=-.22+(x+.5)*dx+.5,lz=-.92+(z+.5)*dz-.1,d2=height*height+lx*lx+lz*lz;irradiance+=height*height/(d2*d2)*dx*dz;}
  for(int c=0;c<3;c++){double expected=.72/3.14159265358979323846*irradiance*(c==0?9.0:c==1?8.4:7.5);directLightRelativeError=std::max(directLightRelativeError,std::abs(hdr[c]-expected)/expected);}require(directLightRelativeError<.02,"Area-light Lambert estimator disagrees with independent quadrature");
 }
 // Known analytic entry points, independent of the production intersection formulas.
 for(int shape=0;shape<2;shape++){
  auto o=base;o.samplesPerFrame=1;Renderer r(o);Surface point=front("probe");double x=shape==0?-.13:-.21,y=-.075;point.a={x-.001,y-.001,0};point.b={x+.001,y-.001,0};point.c={x-.001,y+.001,0};point.outputWidth=point.outputHeight=point.internalWidth=point.internalHeight=1;r.configure({point});run(r,0,1,{x,y,.8});auto p=r.capturePositions("probe");auto id=r.captureIds("probe");double expectedZ=shape==0?-.425:-.77;require(id[0]==(shape==0?10u:20u),"Known sphere/box object ID differs");require(std::abs(p[0]-x)<1e-6&&std::abs(p[1]-y)<1e-6&&std::abs(p[2]-expectedZ)<1e-5,"Known sphere/box intersection position differs");require(std::abs(p[3]-(.8-expectedZ))<1e-5,"Known linear view depth differs");
 }
 std::vector<float> one;
 {
  auto o=base;o.samplesPerFrame=1;Renderer r(o);r.configure({surface});run(r,0,1);one=r.captureHdr("A");finiteImage(one);oneError=mse(one,ref,ids);r.saveHdr("A",output+"/one-spp.pfm");run(r,1,63);auto medium=r.captureHdr("A");mediumError=mse(medium,ref,ids);require(mediumError<oneError*.30,"64spp reference did not converge toward 1024spp");
  frame(r,0,{0,0,.8},true);drain(r);auto identical=r.captureHdr("A");require(mse(one,identical,ids)<1e-16,"Fixed-seed/frame render not deterministic");
 }
 {
  auto o=base;o.samplesPerFrame=1;o.forceFourMrt=true;Renderer r(o);r.configure({surface});run(r,0,1);require(mse(one,r.captureHdr("A"),ids)<1e-16,"Four-MRT fallback differs from five-target path");
 }
 {
  auto o=base;o.samplesPerFrame=1;o.seed=620;Renderer r(o);r.configure({surface});run(r,0,1);auto seed2One=r.captureHdr("A");seed2OneError=mse(seed2One,secondRef,ids);require(seed2MediumError<seed2OneError*.3,"Second seed failed 1-to-64spp convergence");seedDifference=mse(one,seed2One,ids);require(seedDifference>1e-6,"Seed does not change sampling");
 }
 {
  auto o=base;o.mode="pt_realtime";o.samplesPerFrame=1;o.spatial=false;Renderer r(o);r.configure({surface});run(r,0,32);auto image=r.captureHdr("A");temporalError=mse(image,ref,ids,true);r.saveHdr("A",output+"/temporal-32frames.pfm");require(temporalError<mse(one,ref,ids,true),"Temporal diffuse error did not improve");
  frame(r,32,{.012,0,.8});drain(r);auto history=r.captureHistory("A"),m=r.captureMoments("A");auto movedIds=r.captureIds("A");size_t reused=0,mirror=0;for(size_t p=0;p<history.size()/4;p++){require(m[p*4+3]>=0&&std::isfinite(m[p*4+3]),"Invalid variance");if(movedIds[p*2+1]==0&&history[p*4+3]>1)reused++;if(movedIds[p*2+1]==1||movedIds[p*2+1]==2){mirror++;require(history[p*4+3]==1,"Specular history was accumulated");}}require(reused>100,"Ordinary camera motion reset diffuse history globally");require(mirror>5,"Specular history test lacks mirror pixels");r.saveHdr("A",output+"/moved-eye.pfm");
  // Registry uses stable IDs; another surface may be added/removed/reordered without resetting A.
  Surface b=front("B");b.a.x+=.05;b.b.x+=.05;b.c.x+=.05;r.configure({b,surface});frame(r,33,{.012,0,.8});drain(r);auto a=r.captureHistory("A"),newB=r.captureHistory("B");require(a[3]>1,"Unchanged A history reset on surface insertion");require(newB[3]==1,"New surface inherited another surface history");r.configure({surface});frame(r,34,{.012,0,.8});drain(r);require(r.captureHistory("A")[3]>2,"A history reset on removal/reorder");
  // A deliberate discontinuity resets, and the first subsequent sample is fresh.
  frame(r,35,{.012,0,.8},true);drain(r);require(r.captureHistory("A")[3]==1,"Explicit reset failed");
 }
 {
  auto o=base;o.mode="pt_realtime";o.samplesPerFrame=1;Renderer r(o);r.configure({surface});run(r,0,32);auto image=r.captureHdr("A");filteredError=mse(image,ref,ids,true);r.saveHdr("A",output+"/filtered-32frames.pfm");realtimeMetrics=r.metrics();require(filteredError<mse(one,ref,ids,true),"Filtered diffuse error did not improve over 1spp");
 }
 {
  auto o=base;o.mode="pt_realtime";o.samplesPerFrame=1;Renderer r(o);std::vector<Surface> four;for(int i=0;i<4;i++)four.push_back(front(std::string(1,char('A'+i))));r.configure(four);RenderSnapshot snap;snap.eye={0,0,.8};require(r.render(snap),"First four-surface cycle rejected");std::map<std::string,uint64_t> received;auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(30);while(r.pending()){for(auto& f:r.poll()){require(f.rgba.size()==64*48*4,"PBO frame size mismatch");received[f.surfaceId]=f.frameId;}require(std::chrono::steady_clock::now()<limit,"Four-surface PBO timeout");std::this_thread::sleep_for(std::chrono::milliseconds(1));}require(received.size()==4,"PBO did not return four independent surfaces");
 }
 // Equal 32-frame, 1spp input sequences: compare error and temporal change after warmup.
 for(int mode=0;mode<3;mode++){
  auto o=base;o.mode="pt_realtime";o.samplesPerFrame=1;o.temporal=mode>0;o.spatial=mode>1;Renderer r(o);r.configure({surface});std::vector<float> previous;double errors=0,flicker=0;
  for(int f=0;f<32;f++){frame(r,f);drain(r);auto image=r.captureHdr("A");if(f>=16)errors+=mse(image,ref,ids,true);if(f>=17)flicker+=mse(image,previous,ids,true);previous=std::move(image);}
  errors/=16;flicker/=15;if(mode==0){baselineSequenceError=errors;baselineFlicker=flicker;r.saveHdr("A",output+"/fresh-frame31.pfm");}if(mode==1){temporalSequenceError=errors;temporalFlicker=flicker;}if(mode==2){filteredSequenceError=errors;filteredFlicker=flicker;}
 }
 require(temporalSequenceError<baselineSequenceError&&filteredSequenceError<baselineSequenceError,"Equal-frame diffuse mean error did not improve");require(temporalFlicker<baselineFlicker&&filteredFlicker<baselineFlicker,"Temporal flicker did not improve");
 {
  auto o=base;o.mode="pt_realtime";o.samplesPerFrame=1;o.scene="disocclusion_test";Renderer r(o);r.configure({surface});run(r,0,8);frame(r,8,{.14,0,.8});drain(r);auto moments=r.captureMoments("A"),history=r.captureHistory("A");size_t rejected=0,reused=0;
  for(size_t p=0;p<moments.size()/4;p++){int reason=static_cast<int>(moments[p*4+2]);if(reason>=1&&reason<=4){rejected++;require(history[p*4+3]==1,"Invalid disoccluded history was retained");}if(reason==0&&history[p*4+3]>1)reused++;}
  require(rejected>20&&reused>20,"Disocclusion trajectory did not exercise both rejection and reuse");r.saveHdr("A",output+"/disocclusion-moved.pfm");
 }
 // A viewport generation reset must discard every already queued old-generation PBO.
 {
  auto o=base;o.mode="pt_realtime";o.samplesPerFrame=1;Renderer r(o);r.configure({surface});RenderSnapshot old;old.eye={0,0,.8};old.frameId=51;require(r.render(old),"Old viewport cycle failed");r.invalidateSurface("A");RenderSnapshot fresh=old;fresh.frameId=52;while(!r.render(fresh)){for(const auto& f:r.poll())require(f.frameId!=51,"Old viewport PBO escaped reset");std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  while(r.pending()){for(const auto& f:r.poll())require(f.frameId!=51,"Old viewport PBO escaped reset");std::this_thread::sleep_for(std::chrono::milliseconds(1));}
 }
 {
  auto o=base;o.mode="preview";o.scene="calibration_grid";Renderer r(o);auto a=front();auto floor=front("floor");floor.a={-.15,-.11,.3};floor.b={.15,-.11,.3};floor.c={-.15,-.11,0};r.configure({a,floor});run(r,0,1);auto frontImage=r.captureHdr("A"),floorImage=r.captureHdr("floor");finiteImage(frontImage);finiteImage(floorImage);require(mse(frontImage,floorImage,r.captureIds("A"))>.001,"Floor calibration projection duplicates front image");auto ids=r.captureIds("A");bool bar=false;for(size_t p=0;p<ids.size();p+=2)bar=bar||ids[p]>=70;require(bar,"World calibration bars were not visible");r.saveHdr("A",output+"/calibration-front.pfm");r.saveHdr("floor",output+"/calibration-floor.pfm");
 }
 {
  auto o=base;o.mode="preview";o.scene="calibration_grid";Renderer r(o);Surface probe=front("depth");
  probe.a={.059,.039,0};probe.b={.061,.039,0};probe.c={.059,.041,0};
  probe.outputWidth=probe.outputHeight=probe.internalWidth=probe.internalHeight=1;r.configure({probe});
  uint64_t f=0;
  for(double z:{.4,.8,1.2}) {
   run(r,f++,1,{0,0,z});const auto hit=r.capturePositions("depth");const auto id=r.captureIds("depth");
   require(id[0]==5,"Depth probe must hit the fixed back wall");
   require(std::abs(hit[0]-.06*(z+1.2)/z)<1e-5&&std::abs(hit[1]-.04*(z+1.2)/z)<1e-5,"GPU window ray must reveal a wider region when the eye approaches");
  }
 }
 {
  auto o=base;o.mode="preview";o.scene="calibration_grid";Renderer r(o);
  std::vector<Surface> surfaces;for(int i=0;i<4;i++)surfaces.push_back(front(std::string(1,char('A'+i))));r.configure(surfaces);
  EyePresentation presentation(.05);EyeSample eye;eye.accepted=true;eye.state=TrackingState::tracking;eye.eyeFilteredWorldM={0,0,.8};
  for(int f=0;f<12;f++) {
   if(f%2==0){eye.sequence++;eye.eyeFilteredWorldM.x=f*.002;}
   RenderSnapshot snap;snap.frameId=f;snap.eyeSequence=eye.sequence;snap.eye=presentation.update(eye,1000000000ll+f*33333333ll);
   require(r.render(snap),"Interpolated shared snapshot rejected");drain(r);
   for(const auto& surface:surfaces)finiteImage(r.captureHdr(surface.id));
  }
 }
 // A translated scene and equally translated observer/display must preserve
 // illumination, including the area light and mirror/secondary-ray paths.
 {
  auto o=base;o.samplesPerFrame=4;Renderer original(o);original.configure({surface});run(original,0,1);
  const auto hdr=original.captureHdr("A"),positions=original.capturePositions("A");const auto ids=original.captureIds("A");
  o.sceneDepthOffsetM=.5;o.forceFourMrt=true;Renderer shifted(o);auto moved=surface;
  moved.a.z-=.5;moved.b.z-=.5;moved.c.z-=.5;shifted.configure({moved});run(shifted,0,1,{0,0,.3});
  require(mse(shifted.captureHdr("A"),hdr,ids)<1e-10,"Scene translation changed lighting or the four-MRT specular path");
  require(shifted.captureIds("A")==ids,"Joint translation changed visible object IDs");
  const auto world=shifted.capturePositions("A");
  for(size_t p=0;p<ids.size()/2;p++) if(ids[p*2]) {
   require(std::abs(world[p*4+2]-(positions[p*4+2]-.5))<1e-5,"G-buffer retained scene-local positions");
   require(std::abs(world[p*4+3]-positions[p*4+3])<1e-5,"World-space view depth changed under a joint translation");
  }
 }
 {
  for(double offset:{0.,.5,1.}) {
   auto o=base;o.sceneDepthOffsetM=offset;o.samplesPerFrame=1;Renderer r(o);Surface probe=front("scene-depth");
   probe.a={.054,-.056,0};probe.b={.056,-.056,0};probe.c={.054,-.054,0};
   probe.outputWidth=probe.outputHeight=probe.internalWidth=probe.internalHeight=1;
   r.configure({probe});run(r,0,1,{.055,-.055,.8});
   const auto hit=r.capturePositions("scene-depth");require(r.captureIds("scene-depth")[0]==11,"Depth probe missed mirror sphere");
   require(std::abs(hit[2]-(-.525-offset))<1e-5&&std::abs(hit[3]-(1.325+offset))<1e-5,"Scene offset did not move the object away from the fixed physical screen/eye");
  }
 }
 for(double bad:{-.1,10.1,std::numeric_limits<double>::quiet_NaN()}) {
  auto o=base;o.sceneDepthOffsetM=bad;bool rejected=false;
  try{Renderer invalid(o);}catch(const std::runtime_error& e){rejected=std::string(e.what()).find("depth offset")!=std::string::npos;}
  require(rejected,"Invalid scene-depth setting was accepted");
 }
 std::cout<<"Scene depth PASS: fixed-screen object depth, translated world G-buffer, lights/mirror covariance, four-MRT path, invalid setting rejection\n";
 bool aquariumRefused=false;try{auto o=base;o.scene="aquarium_preview";Renderer unavailable(o);}catch(const std::runtime_error& e){aquariumRefused=std::string(e.what()).find("not supplied")!=std::string::npos;}require(aquariumRefused,"Missing aquarium source must be reported unavailable");
 std::ofstream report(output+"/checks.json");report<<"{\"ok\":true,\"scope\":\"software EGL only; not Ubuntu GPU/display validation\",\"emitter_max_abs_error\":"<<emitterError<<",\"lambert_area_light_relative_error\":"<<directLightRelativeError<<",\"reference_1024spp_different_seed_mse\":"<<referenceSeedMse<<",\"seed2_1spp_mse\":"<<seed2OneError<<",\"seed2_64spp_mse\":"<<seed2MediumError<<",\"one_spp_mse\":"<<oneError<<",\"reference_64spp_mse\":"<<mediumError<<",\"temporal_diffuse_mse\":"<<temporalError<<",\"filtered_diffuse_mse\":"<<filteredError<<",\"different_seed_mse\":"<<seedDifference<<",\"equal_32frame_diffuse_mse\":["<<baselineSequenceError<<","<<temporalSequenceError<<","<<filteredSequenceError<<"],\"diffuse_temporal_change_mse\":["<<baselineFlicker<<","<<temporalFlicker<<","<<filteredFlicker<<"],\"environment\":"<<glMetrics<<",\"realtime_profile\":"<<realtimeMetrics<<"}\n";std::cout<<"Render checks PASS: deterministic, finite, light Le, 64/1024spp convergence, diffuse reprojection, specular history=1, filtering, stable IDs, four PBO outputs\n";return 0;
 }catch(const std::exception& e){std::cerr<<"Render checks FAILED: "<<e.what()<<'\n';return 1;}}
