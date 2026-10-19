#include "portal/renderer.hpp"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#define GL_GLEXT_PROTOTYPES 1
#include <GL/glcorearb.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace portal {
namespace {
void checkGl(const char* where){GLenum error=glGetError();if(error!=GL_NO_ERROR)throw std::runtime_error(std::string(where)+": GL error "+std::to_string(error));}
std::string readText(const std::filesystem::path& path){std::ifstream in(path);if(!in)throw std::runtime_error("Missing renderer resource: "+path.string());return {std::istreambuf_iterator<char>(in),{}};}
GLuint shader(GLenum type,const std::string& source){GLuint s=glCreateShader(type);const char* ptr=source.c_str();glShaderSource(s,1,&ptr,nullptr);glCompileShader(s);GLint ok=0;glGetShaderiv(s,GL_COMPILE_STATUS,&ok);if(!ok){char log[16384];glGetShaderInfoLog(s,sizeof(log),nullptr,log);glDeleteShader(s);throw std::runtime_error(std::string("GLSL compile: ")+log);}return s;}
GLuint program(const std::filesystem::path& root,const std::string& file,const std::string& defines=""){std::string text=readText(root/file),include="#include \"scene.glsl\"";if(!defines.empty())text.insert(text.find('\n')+1,defines+"\n");auto at=text.find(include);if(at!=std::string::npos)text.replace(at,include.size(),readText(root/"scene.glsl"));GLuint v=shader(GL_VERTEX_SHADER,readText(root/"fullscreen.vert")),f=shader(GL_FRAGMENT_SHADER,text),p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);glLinkProgram(p);glDeleteShader(v);glDeleteShader(f);GLint ok;glGetProgramiv(p,GL_LINK_STATUS,&ok);if(!ok){char log[16384];glGetProgramInfoLog(p,sizeof(log),nullptr,log);glDeleteProgram(p);throw std::runtime_error(std::string("GLSL link: ")+log);}return p;}
GLuint texture(int width,int height,GLint format=GL_RGBA32F){GLuint t;glGenTextures(1,&t);glBindTexture(GL_TEXTURE_2D,t);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);glTexImage2D(GL_TEXTURE_2D,0,format,width,height,0,format==GL_RG32UI?GL_RG_INTEGER:GL_RGBA,format==GL_RG32UI?GL_UNSIGNED_INT:format==GL_RGBA8?GL_UNSIGNED_BYTE:GL_FLOAT,nullptr);return t;}
GLuint framebuffer(const std::vector<GLuint>& textures){GLuint f;glGenFramebuffers(1,&f);glBindFramebuffer(GL_FRAMEBUFFER,f);std::vector<GLenum> targets;for(size_t i=0;i<textures.size();++i){GLenum target=GL_COLOR_ATTACHMENT0+static_cast<GLenum>(i);glFramebufferTexture2D(GL_FRAMEBUFFER,target,GL_TEXTURE_2D,textures[i],0);targets.push_back(target);}glDrawBuffers(static_cast<GLsizei>(targets.size()),targets.data());GLenum status=glCheckFramebufferStatus(GL_FRAMEBUFFER);if(status!=GL_FRAMEBUFFER_COMPLETE)throw std::runtime_error("Renderer framebuffer incomplete: "+std::to_string(status));return f;}
void integer(GLuint p,const char* name,int value){glUniform1i(glGetUniformLocation(p,name),value);}
void unsignedInteger(GLuint p,const char* name,uint32_t value){glUniform1ui(glGetUniformLocation(p,name),value);}
void sizeUniform(GLuint p,const char* name,int x,int y){glUniform2i(glGetUniformLocation(p,name),x,y);}
void vectorUniform(GLuint p,const char* name,Vec3 v){glUniform3f(glGetUniformLocation(p,name),v.x,v.y,v.z);}
void matrixUniform(GLuint p,const char* name,const Mat4& m){std::array<float,16> v;for(size_t i=0;i<16;i++)v[i]=static_cast<float>(m.m[i]);glUniformMatrix4fv(glGetUniformLocation(p,name),1,GL_FALSE,v.data());}
void sampler(GLuint p,const char* name,int unit,GLuint textureName){glActiveTexture(GL_TEXTURE0+unit);glBindTexture(GL_TEXTURE_2D,textureName);integer(p,name,unit);}
void draw(GLuint f,int w,int h){glBindFramebuffer(GL_FRAMEBUFFER,f);glViewport(0,0,w,h);glDrawArrays(GL_TRIANGLES,0,3);}
uint32_t surfaceHash(const std::string& id){uint32_t h=2166136261u;for(unsigned char c:id){h^=c;h*=16777619u;}return h;}
bool sameSurface(const Surface& a,const Surface& b){return a.id==b.id&&length(a.a-b.a)<1e-12&&length(a.b-b.b)<1e-12&&length(a.c-b.c)<1e-12&&a.outputWidth==b.outputWidth&&a.outputHeight==b.outputHeight&&a.internalWidth==b.internalWidth&&a.internalHeight==b.internalHeight&&a.revision==b.revision;}
std::string jsonEscape(const std::string& value){std::string out;for(char c:value){if(c=='"'||c=='\\')out+='\\';if(static_cast<unsigned char>(c)>=32)out+=c;}return out;}
}
struct Renderer::Impl {
 struct Slot{GLuint pbo=0;GLsync fence=nullptr;CpuFrame frame;};
 struct State {
  Surface surface;GLuint gtex[2][5]{},gfbo[2]{},specFbo[2]{},history[2][2]{},hfbo[2]{},scratch[2]{},sfbo[2]{},out=0,outFbo=0,hdr=0,hdrFbo=0;
  std::array<Slot,3> slots;int current=0,resetReason=6;bool hasHistory=false;Mat4 previousView=Mat4::identity(),previousVP=Mat4::identity();Vec3 previousEye;uint64_t sceneRevision=0,frames=0,resets=0;
  ~State(){for(auto& s:slots){if(s.fence)glDeleteSync(s.fence);if(s.pbo)glDeleteBuffers(1,&s.pbo);}glDeleteTextures(10,&gtex[0][0]);glDeleteTextures(4,&history[0][0]);glDeleteTextures(2,scratch);glDeleteTextures(1,&out);glDeleteTextures(1,&hdr);glDeleteFramebuffers(2,gfbo);glDeleteFramebuffers(2,specFbo);glDeleteFramebuffers(2,hfbo);glDeleteFramebuffers(2,sfbo);glDeleteFramebuffers(1,&outFbo);glDeleteFramebuffers(1,&hdrFbo);}
 };
 RendererOptions options;EGLDisplay display=EGL_NO_DISPLAY;EGLSurface eglSurface=EGL_NO_SURFACE;EGLContext context=EGL_NO_CONTEXT;
 GLuint vao=0,path=0,pathSpecular=0,temporal=0,filter=0,compose=0,validate=0;std::deque<GLuint> invalidQueries;struct TimerQuery{GLuint begin=0,end=0;std::string stage;};std::deque<TimerQuery> timerQueries;size_t outstandingTimers=0;uint64_t skippedTimers=0;
 struct Timing{std::deque<double> samples;uint64_t count=0;double sum=0;void add(double value){count++;sum+=value;samples.push_back(value);if(samples.size()>4096)samples.pop_front();}std::string json()const{std::vector<double> sorted(samples.begin(),samples.end());std::sort(sorted.begin(),sorted.end());auto quantile=[&](double q){return sorted.empty()?0.0:sorted[static_cast<size_t>(q*(sorted.size()-1))];};std::ostringstream out;out<<"{\"count\":"<<count<<",\"window_samples\":"<<sorted.size()<<",\"mean\":"<<(count?sum/count:0)<<",\"p50\":"<<quantile(.50)<<",\"p95\":"<<quantile(.95)<<",\"p99\":"<<quantile(.99)<<",\"max\":"<<(sorted.empty()?0:sorted.back())<<"}";return out.str();}};
 std::map<std::string,Timing> gpuTimings,cpuTimings;std::map<std::string,std::unique_ptr<State>> states;std::deque<GLsync> cycles;
 uint64_t submitted=0,backpressure=0,readbackSkipped=0,readbacks=0,invalidSurface=0,invalidValues=0;double cpuMilliseconds=0,gpuMilliseconds=0;uint64_t gpuTimerSamples=0;std::string vendor,renderer,version;GLint maxDrawBuffers=0;bool fourMrt=false;int scene=0,diagnostic=0;
 explicit Impl(const RendererOptions& o):options(o){
  if(options.scene=="aquarium_preview")throw std::runtime_error("aquarium_preview unavailable: original two-surface aquarium code was not supplied");
  if(options.scene=="portal_showcase")scene=0;else if(options.scene=="mirror_test")scene=1;else if(options.scene=="disocclusion_test")scene=2;else if(options.scene=="calibration_grid")scene=3;else throw std::runtime_error("Unknown scene: "+options.scene);
  if(options.mode!="pt_reference"&&options.mode!="pt_realtime"&&options.mode!="preview")throw std::runtime_error("Unsupported render mode: "+options.mode);
  if(options.samplesPerFrame<1||options.samplesPerFrame>64||options.maxInteractions<1||options.maxInteractions>12||options.maxInflightCycles<1||options.maxInflightCycles>2)throw std::runtime_error("Invalid renderer sample/interaction/inflight budget");
  if(!std::isfinite(options.sceneDepthOffsetM)||options.sceneDepthOffsetM<0||options.sceneDepthOffsetM>10)throw std::runtime_error("Scene depth offset must be 0..10 metres");
  const std::vector<std::string> names={"none","history","rejection","normal","depth","variance"};auto n=std::find(names.begin(),names.end(),options.diagnostics);if(n==names.end())throw std::runtime_error("Unknown diagnostic: "+options.diagnostics);diagnostic=static_cast<int>(n-names.begin());
  try{initialize();}catch(...){release();throw;}
 }
 void initialize(){
  auto platform=reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));if(!platform)throw std::runtime_error("EGL surfaceless platform unavailable");display=platform(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,nullptr);EGLint major,minor;if(display==EGL_NO_DISPLAY||!eglInitialize(display,&major,&minor))throw std::runtime_error("surfaceless EGL initialize failed");if(!eglBindAPI(EGL_OPENGL_API))throw std::runtime_error("EGL OpenGL API unavailable");
  const EGLint attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_NONE};EGLConfig config;EGLint count;if(!eglChooseConfig(display,attrs,&config,1,&count)||count!=1)throw std::runtime_error("EGL OpenGL pbuffer configuration unavailable");
  const EGLint pbuffer[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE},ctx[]={EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};eglSurface=eglCreatePbufferSurface(display,config,pbuffer);context=eglCreateContext(display,config,EGL_NO_CONTEXT,ctx);if(context==EGL_NO_CONTEXT||eglSurface==EGL_NO_SURFACE||!eglMakeCurrent(display,eglSurface,eglSurface,context))throw std::runtime_error("EGL OpenGL 3.3 Core context failed");
  vendor=reinterpret_cast<const char*>(glGetString(GL_VENDOR));renderer=reinterpret_cast<const char*>(glGetString(GL_RENDERER));version=reinterpret_cast<const char*>(glGetString(GL_VERSION));glGetIntegerv(GL_MAX_DRAW_BUFFERS,&maxDrawBuffers);if(maxDrawBuffers<4)throw std::runtime_error("Renderer requires four MRT draw buffers; hardware reports "+std::to_string(maxDrawBuffers));fourMrt=maxDrawBuffers<5||options.forceFourMrt;
  glGenVertexArrays(1,&vao);glBindVertexArray(vao);glDisable(GL_DEPTH_TEST);glDisable(GL_BLEND);glDisable(GL_FRAMEBUFFER_SRGB);glPixelStorei(GL_PACK_ALIGNMENT,1);
  auto root=std::filesystem::path(options.resourceRoot)/"shaders";path=program(root,"pathtrace.frag",fourMrt?"#define FOUR_MRT 1":"");if(fourMrt)pathSpecular=program(root,"pathtrace.frag","#define SPECULAR_ONLY 1");temporal=program(root,"temporal.frag");filter=program(root,"filter.frag");compose=program(root,"compose.frag");validate=program(root,"validate.frag");checkGl("renderer initialization");
 }
 ~Impl(){release();}
 void release(){if(context!=EGL_NO_CONTEXT){states.clear();for(auto f:cycles)glDeleteSync(f);cycles.clear();for(GLuint q:invalidQueries)glDeleteQueries(1,&q);invalidQueries.clear();for(auto q:timerQueries){glDeleteQueries(1,&q.begin);glDeleteQueries(1,&q.end);}timerQueries.clear();for(auto p:{path,pathSpecular,temporal,filter,compose,validate})if(p)glDeleteProgram(p);if(vao)glDeleteVertexArrays(1,&vao);eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);eglDestroyContext(display,context);context=EGL_NO_CONTEXT;}if(eglSurface!=EGL_NO_SURFACE)eglDestroySurface(display,eglSurface);if(display!=EGL_NO_DISPLAY)eglTerminate(display);}
 std::unique_ptr<State> allocate(const Surface& s){
  validateSurface(s);if(s.internalWidth<1||s.internalHeight<1)throw std::runtime_error("Invalid internal render size");
  GLint maximum;glGetIntegerv(GL_MAX_TEXTURE_SIZE,&maximum);if(std::max({s.internalWidth,s.internalHeight,s.outputWidth,s.outputHeight})>maximum)throw std::runtime_error("Surface exceeds GL_MAX_TEXTURE_SIZE");
  auto t=std::make_unique<State>();t->surface=s;int w=s.internalWidth,h=s.internalHeight;
  for(int i=0;i<2;i++){for(int j=0;j<5;j++)t->gtex[i][j]=texture(w,h,j==2?GL_RG32UI:GL_RGBA32F);t->gfbo[i]=fourMrt?framebuffer({t->gtex[i][0],t->gtex[i][1],t->gtex[i][2],t->gtex[i][3]}):framebuffer({t->gtex[i][0],t->gtex[i][1],t->gtex[i][2],t->gtex[i][3],t->gtex[i][4]});if(fourMrt)t->specFbo[i]=framebuffer({t->gtex[i][4]});for(int j=0;j<2;j++)t->history[i][j]=texture(w,h);t->hfbo[i]=framebuffer({t->history[i][0],t->history[i][1]});t->scratch[i]=texture(w,h);t->sfbo[i]=framebuffer({t->scratch[i]});}
  t->out=texture(s.outputWidth,s.outputHeight,GL_RGBA8);t->outFbo=framebuffer({t->out});t->hdr=texture(w,h);t->hdrFbo=framebuffer({t->hdr});
  for(auto& slot:t->slots){glGenBuffers(1,&slot.pbo);glBindBuffer(GL_PIXEL_PACK_BUFFER,slot.pbo);glBufferData(GL_PIXEL_PACK_BUFFER,static_cast<GLsizeiptr>(s.outputWidth)*s.outputHeight*4,nullptr,GL_STREAM_READ);}glBindBuffer(GL_PIXEL_PACK_BUFFER,0);checkGl("surface allocation");return t;
 }
 void configure(const std::vector<Surface>& surfaces){
  std::set<std::string> ids;std::map<std::string,std::unique_ptr<State>> added;
  // Allocate every changed surface before replacing live resources: failure leaves prior layout intact.
  for(const auto& s:surfaces){if(!ids.insert(s.id).second)throw std::runtime_error("Duplicate renderer surface ID: "+s.id);if(!s.enabled)continue;auto old=states.find(s.id);if(old==states.end()||!sameSurface(old->second->surface,s)){auto replacement=allocate(s);if(old!=states.end())replacement->resetReason=5;added.emplace(s.id,std::move(replacement));}}
  for(auto it=states.begin();it!=states.end();){auto input=std::find_if(surfaces.begin(),surfaces.end(),[&](const Surface& s){return s.id==it->first&&s.enabled;});if(input==surfaces.end()||added.count(it->first))it=states.erase(it);else ++it;}
  states.merge(added);
 }
 void collectCycles(){while(!timerQueries.empty()){GLint available=0;glGetQueryObjectiv(timerQueries.front().end,GL_QUERY_RESULT_AVAILABLE,&available);if(!available)break;GLuint64 begin=0,end=0;glGetQueryObjectui64v(timerQueries.front().begin,GL_QUERY_RESULT,&begin);glGetQueryObjectui64v(timerQueries.front().end,GL_QUERY_RESULT,&end);if(end>=begin){double elapsed=static_cast<double>(end-begin)/1e6;gpuTimings[timerQueries.front().stage].add(elapsed);if(timerQueries.front().stage=="cycle"){gpuMilliseconds+=elapsed;gpuTimerSamples++;}}outstandingTimers--;auto q=timerQueries.front();glDeleteQueries(1,&q.begin);glDeleteQueries(1,&q.end);timerQueries.pop_front();}while(!invalidQueries.empty()){GLint available=0;glGetQueryObjectiv(invalidQueries.front(),GL_QUERY_RESULT_AVAILABLE,&available);if(!available)break;GLuint count=0;glGetQueryObjectuiv(invalidQueries.front(),GL_QUERY_RESULT,&count);invalidValues+=count;GLuint q=invalidQueries.front();glDeleteQueries(1,&q);invalidQueries.pop_front();}while(!cycles.empty()){GLenum result=glClientWaitSync(cycles.front(),0,0);if(result==GL_WAIT_FAILED)throw std::runtime_error("GPU render fence wait failed");if(result!=GL_ALREADY_SIGNALED&&result!=GL_CONDITION_SATISFIED)break;glDeleteSync(cycles.front());cycles.pop_front();}}
 TimerQuery beginTimer(const std::string& stage){if(outstandingTimers>=512){skippedTimers++;return {};}TimerQuery timer;timer.stage=stage;glGenQueries(1,&timer.begin);glGenQueries(1,&timer.end);glQueryCounter(timer.begin,GL_TIMESTAMP);outstandingTimers++;return timer;}
 void endTimer(TimerQuery timer){if(timer.begin){glQueryCounter(timer.end,GL_TIMESTAMP);timerQueries.push_back(std::move(timer));}}
 bool render(const RenderSnapshot& snap){
  collectCycles();if(cycles.size()>=static_cast<size_t>(options.maxInflightCycles)){backpressure++;return false;}
  auto start=std::chrono::steady_clock::now();TimerQuery timer=beginTimer("cycle");bool reference=options.mode=="pt_reference";glBindVertexArray(vao);
  for(auto& entry:states){State& s=*entry.second;auto projection=makeProjection(s.surface,snap.eye,options.minEyeDistance);if(!projection.valid){invalidSurface++;if(s.hasHistory){s.hasHistory=false;s.resetReason=5;s.resets++;}continue;}
   int k=s.current,old=1-k,w=s.surface.internalWidth,h=s.surface.internalHeight;
   bool reset=snap.resetHistory||(s.frames>0&&s.sceneRevision!=snap.sceneRevision)||(reference&&s.hasHistory&&length(s.previousEye-snap.eye)>1e-10);if(reset){s.hasHistory=false;s.resetReason=5;s.resets++;}
   auto stageTimer=beginTimer("pathtrace");auto tracePass=[&](GLuint path,GLuint destination){glUseProgram(path);glUniform1f(glGetUniformLocation(path,"uSceneDepthOffsetM"),static_cast<float>(options.sceneDepthOffsetM));vectorUniform(path,"uEye",snap.eye);vectorUniform(path,"uA",s.surface.a);vectorUniform(path,"uB",s.surface.b);vectorUniform(path,"uC",s.surface.c);matrixUniform(path,"uView",projection.view);sizeUniform(path,"uSize",w,h);unsignedInteger(path,"uSeed",options.seed);unsignedInteger(path,"uFrame",static_cast<uint32_t>(snap.frameId));unsignedInteger(path,"uSurface",surfaceHash(entry.first));integer(path,"uScene",scene);integer(path,"uSamples",options.samplesPerFrame);integer(path,"uMaxInteractions",options.maxInteractions);integer(path,"uPreview",options.mode=="preview"||scene==3);draw(destination,w,h);};tracePass(path,s.gfbo[k]);if(fourMrt)tracePass(pathSpecular,s.specFbo[k]);endTimer(stageTimer);stageTimer=beginTimer("temporal");
   glUseProgram(temporal);sampler(temporal,"uPosition",0,s.gtex[k][0]);sampler(temporal,"uNormal",1,s.gtex[k][1]);sampler(temporal,"uIds",2,s.gtex[k][2]);sampler(temporal,"uDiffuse",3,s.gtex[k][3]);sampler(temporal,"uSpecular",4,s.gtex[k][4]);sampler(temporal,"uOldPosition",5,s.gtex[old][0]);sampler(temporal,"uOldNormal",6,s.gtex[old][1]);sampler(temporal,"uOldIds",7,s.gtex[old][2]);sampler(temporal,"uOldHistory",8,s.history[old][0]);sampler(temporal,"uOldMoments",9,s.history[old][1]);matrixUniform(temporal,"uPreviousVP",s.previousVP);matrixUniform(temporal,"uPreviousView",s.previousView);integer(temporal,"uHasHistory",s.hasHistory);integer(temporal,"uResetReason",s.resetReason);integer(temporal,"uTemporal",options.temporal||reference);integer(temporal,"uReference",reference);sizeUniform(temporal,"uSize",w,h);draw(s.hfbo[k],w,h);endTimer(stageTimer);
   GLuint diffuse=s.history[k][0];if(options.spatial&&!reference&&options.mode!="preview"){stageTimer=beginTimer("filter");
    for(int pass=0;pass<3;pass++){glUseProgram(filter);sampler(filter,"uColor",0,diffuse);sampler(filter,"uPosition",1,s.gtex[k][0]);sampler(filter,"uNormal",2,s.gtex[k][1]);sampler(filter,"uIds",3,s.gtex[k][2]);sampler(filter,"uMoments",4,s.history[k][1]);sizeUniform(filter,"uSize",w,h);integer(filter,"uStep",1<<pass);draw(s.sfbo[pass%2],w,h);diffuse=s.scratch[pass%2];}endTimer(stageTimer);
   }
   stageTimer=beginTimer("compose");glUseProgram(compose);sampler(compose,"uDiffuse",0,diffuse);sampler(compose,"uSpecular",1,s.gtex[k][4]);sampler(compose,"uHistory",2,s.history[k][0]);sampler(compose,"uMoments",3,s.history[k][1]);sampler(compose,"uNormal",4,s.gtex[k][1]);sampler(compose,"uPosition",5,s.gtex[k][0]);sampler(compose,"uIds",6,s.gtex[k][2]);sizeUniform(compose,"uInternalSize",w,h);sizeUniform(compose,"uOutputSize",w,h);integer(compose,"uReference",reference);integer(compose,"uToneMap",0);integer(compose,"uDiagnostic",diagnostic);integer(compose,"uCalibration",scene==3);draw(s.hdrFbo,w,h);
   sizeUniform(compose,"uOutputSize",s.surface.outputWidth,s.surface.outputHeight);integer(compose,"uToneMap",1);draw(s.outFbo,s.surface.outputWidth,s.surface.outputHeight);endTimer(stageTimer);
   stageTimer=beginTimer("readback");auto slot=std::find_if(s.slots.begin(),s.slots.end(),[](const Slot& slot){return !slot.fence;});if(slot==s.slots.end())readbackSkipped++;else{
    slot->frame.surfaceId=entry.first;slot->frame.frameId=snap.frameId;slot->frame.sceneTime=snap.sceneTime;slot->frame.eyeSequence=snap.eyeSequence;slot->frame.renderStartedNs=snap.renderStartedNs;slot->frame.width=s.surface.outputWidth;slot->frame.height=s.surface.outputHeight;
    glBindBuffer(GL_PIXEL_PACK_BUFFER,slot->pbo);glReadBuffer(GL_COLOR_ATTACHMENT0);glReadPixels(0,0,s.surface.outputWidth,s.surface.outputHeight,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);slot->fence=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
   }
   endTimer(stageTimer);if(invalidQueries.size()<32){GLuint query;glGenQueries(1,&query);glUseProgram(validate);sampler(validate,"uDiffuse",0,s.gtex[k][3]);glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);glBeginQuery(GL_SAMPLES_PASSED,query);draw(s.hdrFbo,w,h);glEndQuery(GL_SAMPLES_PASSED);glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);invalidQueries.push_back(query);}
   s.previousView=projection.view;s.previousVP=projection.vp;s.previousEye=snap.eye;s.sceneRevision=snap.sceneRevision;s.hasHistory=true;s.resetReason=6;s.current=old;s.frames++;
  }
  endTimer(timer);cycles.push_back(glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0));glFlush();submitted++;double elapsedCpu=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();cpuMilliseconds+=elapsedCpu;cpuTimings["submit"].add(elapsedCpu);checkGl("render cycle");return true;
 }
 std::vector<CpuFrame> poll(){
  collectCycles();std::vector<CpuFrame> ready;for(auto& entry:states)for(auto& slot:entry.second->slots){if(!slot.fence)continue;GLenum result=glClientWaitSync(slot.fence,0,0);if(result==GL_WAIT_FAILED)throw std::runtime_error("PBO fence wait failed");if(result!=GL_ALREADY_SIGNALED&&result!=GL_CONDITION_SATISFIED)continue;
   glBindBuffer(GL_PIXEL_PACK_BUFFER,slot.pbo);size_t row=static_cast<size_t>(slot.frame.width)*4,bytes=row*slot.frame.height;const auto* data=static_cast<const uint8_t*>(glMapBufferRange(GL_PIXEL_PACK_BUFFER,0,static_cast<GLsizeiptr>(bytes),GL_MAP_READ_BIT));if(!data)throw std::runtime_error("Completed PBO map failed");slot.frame.rgba.resize(bytes);for(int y=0;y<slot.frame.height;y++)std::memcpy(slot.frame.rgba.data()+static_cast<size_t>(y)*row,data+static_cast<size_t>(slot.frame.height-1-y)*row,row);if(!glUnmapBuffer(GL_PIXEL_PACK_BUFFER))throw std::runtime_error("PBO contents corrupted");glBindBuffer(GL_PIXEL_PACK_BUFFER,0);glDeleteSync(slot.fence);slot.fence=nullptr;ready.push_back(std::move(slot.frame));slot.frame=CpuFrame{};readbacks++;
  }checkGl("PBO poll");return ready;
 }
 // A rejected temporal history does not erase the last valid output held for display/export.
 State& find(const std::string& id){auto s=states.find(id);if(s==states.end()||s->second->frames==0)throw std::runtime_error("No rendered surface: "+id);return *s->second;}
 std::vector<float> capture(const std::string& id,int kind){State& s=find(id);int k=1-s.current,w=s.surface.internalWidth,h=s.surface.internalHeight;glBindBuffer(GL_PIXEL_PACK_BUFFER,0);glBindFramebuffer(GL_FRAMEBUFFER,kind==0?s.hdrFbo:s.hfbo[k]);glReadBuffer(kind==2?GL_COLOR_ATTACHMENT1:GL_COLOR_ATTACHMENT0);std::vector<float> data(static_cast<size_t>(w)*h*4);glReadPixels(0,0,w,h,GL_RGBA,GL_FLOAT,data.data());for(float value:data)if(!std::isfinite(value))invalidValues++;checkGl("HDR diagnostic read");return data;}
 std::string metrics()const{
  std::ostringstream out;out<<"{\"vendor\":\""<<jsonEscape(vendor)<<"\",\"renderer\":\""<<jsonEscape(renderer)<<"\",\"gl_version\":\""<<jsonEscape(version)<<"\",\"software_renderer\":"<<(renderer.find("llvmpipe")!=std::string::npos||renderer.find("softpipe")!=std::string::npos?"true":"false")<<",\"max_draw_buffers\":"<<maxDrawBuffers<<",\"four_mrt_fallback\":"<<(fourMrt?"true":"false")<<",\"submitted_cycles\":"<<submitted<<",\"gpu_backpressure\":"<<backpressure<<",\"pbo_skipped\":"<<readbackSkipped<<",\"readbacks\":"<<readbacks<<",\"invalid_surfaces\":"<<invalidSurface<<",\"nonfinite_diagnostic_values\":"<<invalidValues<<",\"mean_submit_cpu_ms\":"<<(submitted?cpuMilliseconds/submitted:0)<<",\"mean_cycle_gpu_ms\":"<<(gpuTimerSamples?gpuMilliseconds/gpuTimerSamples:0)<<",\"gpu_timer_samples\":"<<gpuTimerSamples<<",\"inflight_cycles\":"<<cycles.size()<<",\"max_inflight_cycles\":"<<options.maxInflightCycles<<",\"surfaces\":[";
  bool first=true;for(const auto& entry:states){if(!first)out<<',';first=false;const auto& s=*entry.second;uint64_t pixels=static_cast<uint64_t>(s.surface.internalWidth)*s.surface.internalHeight,outputPixels=static_cast<uint64_t>(s.surface.outputWidth)*s.surface.outputHeight;
   out<<"{\"id\":\""<<jsonEscape(entry.first)<<"\",\"frames\":"<<s.frames<<",\"resets\":"<<s.resets<<",\"internal_width\":"<<s.surface.internalWidth<<",\"internal_height\":"<<s.surface.internalHeight<<",\"gpu_bytes\":"<<pixels*256+outputPixels*16<<",\"pbo_slots\":3}";
  }out<<"],\"scene_depth_offset_m\":"<<options.sceneDepthOffsetM<<",\"gpu_timer_queries_skipped\":"<<skippedTimers<<",\"timing_percentile_window\":4096,\"timings_gpu_ms\":{";first=true;for(const auto& entry:gpuTimings){if(!first)out<<',';first=false;out<<'"'<<entry.first<<"\":"<<entry.second.json();}out<<"},\"timings_cpu_ms\":{";first=true;for(const auto& entry:cpuTimings){if(!first)out<<',';first=false;out<<'"'<<entry.first<<"\":"<<entry.second.json();}out<<"}}";return out.str();
 }
};
Renderer::Renderer(const RendererOptions& options):impl_(std::make_unique<Impl>(options)){}
Renderer::~Renderer()=default;
void Renderer::configure(const std::vector<Surface>& surfaces){impl_->configure(surfaces);}
void Renderer::invalidateSurface(const std::string& id){auto found=impl_->states.find(id);if(found==impl_->states.end())return;auto& s=*found->second;s.hasHistory=false;s.resetReason=5;s.previousVP=Mat4::identity();s.previousView=Mat4::identity();s.resets++;
 // Discard old-generation readbacks and allocate fresh storage. GL defers deletion while a GPU command uses a buffer.
 for(auto& slot:s.slots){if(slot.fence){glDeleteSync(slot.fence);slot.fence=nullptr;}if(slot.pbo)glDeleteBuffers(1,&slot.pbo);glGenBuffers(1,&slot.pbo);glBindBuffer(GL_PIXEL_PACK_BUFFER,slot.pbo);glBufferData(GL_PIXEL_PACK_BUFFER,static_cast<GLsizeiptr>(s.surface.outputWidth)*s.surface.outputHeight*4,nullptr,GL_STREAM_READ);slot.frame=CpuFrame{};}glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
}
void Renderer::setMinEyeDistance(double minimumMetres){if(!std::isfinite(minimumMetres)||minimumMetres<=0.0)throw std::runtime_error("Invalid minimum eye distance");impl_->options.minEyeDistance=minimumMetres;}
bool Renderer::render(const RenderSnapshot& snapshot){return impl_->render(snapshot);}
std::vector<CpuFrame> Renderer::poll(){return impl_->poll();}
bool Renderer::pending()const{if(!impl_->cycles.empty()||!impl_->invalidQueries.empty()||!impl_->timerQueries.empty())return true;for(const auto& e:impl_->states)for(const auto& s:e.second->slots)if(s.fence)return true;return false;}
std::vector<float> Renderer::captureHdr(const std::string& id){return impl_->capture(id,0);}
std::vector<float> Renderer::captureHistory(const std::string& id){return impl_->capture(id,1);}
std::vector<float> Renderer::captureMoments(const std::string& id){return impl_->capture(id,2);}
std::vector<float> Renderer::capturePositions(const std::string& id){auto& s=impl_->find(id);glBindBuffer(GL_PIXEL_PACK_BUFFER,0);glBindFramebuffer(GL_FRAMEBUFFER,s.gfbo[1-s.current]);glReadBuffer(GL_COLOR_ATTACHMENT0);std::vector<float> data(static_cast<size_t>(s.surface.internalWidth)*s.surface.internalHeight*4);glReadPixels(0,0,s.surface.internalWidth,s.surface.internalHeight,GL_RGBA,GL_FLOAT,data.data());checkGl("Position diagnostic read");return data;}
std::vector<uint32_t> Renderer::captureIds(const std::string& id){auto& s=impl_->find(id);glBindBuffer(GL_PIXEL_PACK_BUFFER,0);glBindFramebuffer(GL_FRAMEBUFFER,s.gfbo[1-s.current]);glReadBuffer(GL_COLOR_ATTACHMENT2);std::vector<uint32_t> data(static_cast<size_t>(s.surface.internalWidth)*s.surface.internalHeight*2);glReadPixels(0,0,s.surface.internalWidth,s.surface.internalHeight,GL_RG_INTEGER,GL_UNSIGNED_INT,data.data());checkGl("ID diagnostic read");return data;}
void Renderer::saveHdr(const std::string& id,const std::string& path){auto& s=impl_->find(id);auto data=captureHdr(id);std::ofstream out(path,std::ios::binary);if(!out)throw std::runtime_error("Cannot write HDR: "+path);uint16_t endian=1;out<<"PF\n"<<s.surface.internalWidth<<" "<<s.surface.internalHeight<<"\n"<<(*reinterpret_cast<uint8_t*>(&endian)?"-1.0":"1.0")<<"\n";for(size_t p=0;p<data.size();p+=4)out.write(reinterpret_cast<const char*>(data.data()+p),3*sizeof(float));if(!out)throw std::runtime_error("HDR write failed: "+path);}
std::string Renderer::metrics()const{return impl_->metrics();}
}
