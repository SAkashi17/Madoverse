#include <GL/glew.h>
#include <GL/freeglut.h>
#include <opencv2/opencv.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;
double seconds() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }
float clampf(float v, float a, float b) { return std::max(a, std::min(b, v)); }
struct Vec { float x=0, y=0, z=0; };
float distance(Vec a, Vec b) { return std::sqrt((a.x-b.x)*(a.x-b.x)+(a.y-b.y)*(a.y-b.y)+(a.z-b.z)*(a.z-b.z)); }

const char* vertexSource = R"GLSL(
#version 120
varying vec2 uv;
void main() { uv=gl_MultiTexCoord0.xy; gl_Position=gl_Vertex; }
)GLSL";

const char* pathSource = R"GLSL(
#version 120
varying vec2 uv;
uniform sampler2D previous;
uniform vec2 resolution, screenSize;
uniform vec3 eye;
uniform float sampleCount, frameSeed;
uniform int moving, maxBounces;
const float PI=3.14159265;
const float EPS=0.001;
vec3 randomSeed;
float randomIndex;
float randomValue() {
    randomIndex+=1.0;
    vec3 p=fract((randomSeed+vec3(randomIndex*0.71,randomIndex*1.37,randomIndex*2.91))*vec3(0.1031,0.1030,0.0973));
    p+=dot(p,p.yzx+33.33);
    return fract((p.x+p.y)*p.z);
}
struct Hit { float t; vec3 n; vec3 color; float material; };
void sphere(vec3 ro, vec3 rd, vec3 c, float r, vec3 color, float material, inout Hit h) {
    vec3 q=ro-c;
    float b=dot(q,rd), d=b*b-dot(q,q)+r*r;
    if(d<0.0) return;
    float t=-b-sqrt(d);
    if(t<EPS) t=-b+sqrt(d);
    if(t>EPS && t<h.t) { h.t=t; h.n=normalize(ro+rd*t-c); h.color=color; h.material=material; }
}
void panel(vec3 ro, vec3 rd, int axis, float level, vec3 lo, vec3 hi, vec3 normal,
           vec3 color, float material, inout Hit h) {
    float o=ro.x, d=rd.x;
    if(axis==1) { o=ro.y; d=rd.y; }
    if(axis==2) { o=ro.z; d=rd.z; }
    if(abs(d)<0.00001) return;
    float t=(level-o)/d;
    vec3 p=ro+rd*t;
    if(t>EPS && t<h.t && all(greaterThanEqual(p,lo-vec3(EPS))) && all(lessThanEqual(p,hi+vec3(EPS)))) {
        h.t=t; h.n=normal; h.color=color; h.material=material;
    }
}
Hit scene(vec3 ro, vec3 rd) {
    Hit h; h.t=10000.0; h.n=vec3(0); h.color=vec3(0); h.material=0.0;
    vec3 lo=vec3(-1.55,-0.95,-3.6), hi=vec3(1.55,0.95,-0.025);
    panel(ro,rd,0,-1.55,lo,hi,vec3(1,0,0),vec3(0.72,0.11,0.08),0.0,h);
    panel(ro,rd,0, 1.55,lo,hi,vec3(-1,0,0),vec3(0.08,0.55,0.52),0.0,h);
    panel(ro,rd,1,-0.95,lo,hi,vec3(0,1,0),vec3(0.72),0.0,h);
    panel(ro,rd,1, 0.95,lo,hi,vec3(0,-1,0),vec3(0.78),0.0,h);
    panel(ro,rd,2,-3.6,lo,hi,vec3(0,0,1),vec3(0.72,0.73,0.77),0.0,h);
    if(h.n.y>0.5) {
        vec3 p=ro+rd*h.t;
        float tile=mod(floor(p.x*4.0)+floor(p.z*4.0),2.0);
        h.color=mix(vec3(0.58),vec3(0.8),tile);
    }
    panel(ro,rd,1,0.938,vec3(-0.45,0.938,-2.35),vec3(0.45,0.938,-1.3),vec3(0,-1,0),vec3(14.0,12.6,10.8),3.0,h);
    sphere(ro,rd,vec3(-0.58,-0.48,-1.10),0.47,vec3(0.94,0.96,0.98),1.0,h);
    sphere(ro,rd,vec3(0.55,-0.56,-2.05),0.39,vec3(0.94,0.63,0.20),2.0,h);
    sphere(ro,rd,vec3(0.17,-0.73,-0.54),0.22,vec3(0.78,0.13,0.25),0.0,h);
    vec3 a=vec3(-0.24,-0.95,-3.05), b=vec3(0.25,-0.25,-2.52);
    panel(ro,rd,0,a.x,a,b,vec3(-1,0,0),vec3(0.33,0.43,0.73),0.0,h);
    panel(ro,rd,0,b.x,a,b,vec3(1,0,0),vec3(0.33,0.43,0.73),0.0,h);
    panel(ro,rd,1,b.y,a,b,vec3(0,1,0),vec3(0.33,0.43,0.73),0.0,h);
    panel(ro,rd,2,a.z,a,b,vec3(0,0,-1),vec3(0.33,0.43,0.73),0.0,h);
    panel(ro,rd,2,b.z,a,b,vec3(0,0,1),vec3(0.33,0.43,0.73),0.0,h);
    if(dot(h.n,rd)>0.0) h.n=-h.n;
    return h;
}
vec3 hemisphere(vec3 n) {
    float r=sqrt(randomValue()), angle=2.0*PI*randomValue();
    vec3 t=normalize(cross(abs(n.y)<0.9?vec3(0,1,0):vec3(1,0,0),n));
    vec3 b=cross(n,t);
    return normalize(t*r*cos(angle)+b*r*sin(angle)+n*sqrt(max(0.0,1.0-r*r)));
}
vec3 trace(vec3 ro, vec3 rd) {
    vec3 radiance=vec3(0), throughput=vec3(1);
    bool specular=true;
    for(int bounce=0; bounce<6; ++bounce) {
        if(bounce>=maxBounces) break;
        Hit h=scene(ro,rd);
        if(h.t>9999.0) { radiance+=throughput*vec3(0.015,0.02,0.03); break; }
        vec3 p=ro+rd*h.t;
        if(h.material>2.5) {
            if(specular) radiance+=throughput*h.color;
            break;
        }
        if(h.material<0.5) {
            vec3 light=vec3(mix(-0.45,0.45,randomValue()),0.938,mix(-2.35,-1.3,randomValue()));
            vec3 delta=light-p;
            float d2=dot(delta,delta), d=sqrt(d2);
            vec3 l=delta/d;
            float cs=max(0.0,dot(h.n,l)), cl=max(0.0,l.y);
            if(cs>0.0 && cl>0.0) {
                Hit shadow=scene(p+h.n*EPS*2.0,l);
                if(shadow.material>2.5 || shadow.t>=d-EPS*4.0)
                    radiance+=throughput*h.color*vec3(14.0,12.6,10.8)*(cs*cl*0.945/(PI*d2));
            }
            rd=hemisphere(h.n); specular=false;
        } else {
            vec3 reflected=reflect(rd,h.n);
            rd=h.material>1.5?normalize(reflected+hemisphere(h.n)*0.07):reflected;
            if(dot(rd,h.n)<=0.0) rd=reflected;
            specular=true;
        }
        throughput*=h.color;
        ro=p+h.n*EPS*2.0;
    }
    return radiance;
}
void main() {
    randomSeed=vec3(gl_FragCoord.xy,frameSeed);
    randomIndex=0.0;
    vec3 color=vec3(0);
    float count=moving==1?1.0:2.0;
    for(int i=0;i<2;++i) {
        if(float(i)>=count) break;
        vec2 jitter=vec2(randomValue(),randomValue())-0.5;
        vec2 pixel=(uv+jitter/resolution-0.5)*screenSize;
        vec3 screenPoint=vec3(pixel,0.0);
        // Fixed display plane: the ray changes with the observer, not with a look-at target.
        color+=trace(eye,normalize(screenPoint-eye));
    }
    color/=count;
    vec3 old=texture2D(previous,uv).rgb;
    gl_FragColor=vec4(mix(old,color,1.0/(sampleCount+1.0)),1.0);
}
)GLSL";

const char* displaySource = R"GLSL(
#version 120
varying vec2 uv;
uniform sampler2D image;
void main() {
    vec3 c=max(vec3(0),texture2D(image,uv).rgb);
    c=c/(vec3(1)+c);
    gl_FragColor=vec4(pow(c,vec3(1.0/2.2)),1.0);
}
)GLSL";

struct Config {
    bool camera=true;
    int cameraIndex=0, testFrames=0;
    float scale=0.55f, screenWidth=0.31f, distance=0.55f, cameraFov=60;
    Vec initialEye;
    std::string cascade, screenshot;
} config;

struct Observation { float cx=0,cy=0,width=0,focal=0; double timestamp=0; } latest;
std::mutex observationMutex;
std::atomic<bool> stopCamera{false};
std::atomic<int> cameraStatus{0};
std::thread cameraThread;
std::string cameraError;

std::string findCascade() {
    if(!config.cascade.empty()) return config.cascade;
    std::vector<std::string> paths={
        "/usr/share/opencv4/haarcascades/haarcascade_frontalface_alt.xml",
        "/usr/share/opencv4/haarcascades/haarcascade_frontalface_default.xml",
        "/usr/share/opencv/haarcascades/haarcascade_frontalface_default.xml"
    };
    for(const auto& p:paths) { std::ifstream f(p); if(f.good()) return p; }
    return "";
}

void cameraWorker() {
    try {
        cv::CascadeClassifier cascade;
        auto filename=findCascade();
        if(filename.empty() || !cascade.load(filename)) throw std::runtime_error("Face cascade not found. Install opencv-data or pass --cascade PATH.");
        cv::VideoCapture cap(config.cameraIndex, cv::CAP_V4L2);
        if(!cap.isOpened()) cap.open(config.cameraIndex);
        if(!cap.isOpened()) throw std::runtime_error("Camera could not be opened. Use --no-camera to try mouse control.");
        cap.set(cv::CAP_PROP_FRAME_WIDTH,640);
        cap.set(cv::CAP_PROP_FRAME_HEIGHT,480);
        cap.set(cv::CAP_PROP_FPS,30);
        cameraStatus=1;
        cv::Mat frame,gray,small;
        cv::Rect last;
        while(!stopCamera) {
            if(!cap.read(frame) || frame.empty()) throw std::runtime_error("Camera stopped returning frames.");
            cv::cvtColor(frame,gray,cv::COLOR_BGR2GRAY);
            float ratio=320.0f/frame.cols;
            cv::resize(gray,small,cv::Size(320,int(frame.rows*ratio)));
            cv::equalizeHist(small,small);
            std::vector<cv::Rect> faces;
            cascade.detectMultiScale(small,faces,1.1,5,0,cv::Size(45,45));
            if(faces.empty()) continue;
            auto score=[&](const cv::Rect& r) {
                if(last.empty()) return float(r.area());
                float dx=(r.x+r.width*0.5f)-(last.x+last.width*0.5f);
                float dy=(r.y+r.height*0.5f)-(last.y+last.height*0.5f);
                return float(r.area())-3*(dx*dx+dy*dy);
            };
            cv::Rect best=*std::max_element(faces.begin(),faces.end(),[&](const cv::Rect&a,const cv::Rect&b){return score(a)<score(b);});
            last=best;
            Observation o;
            o.cx=(best.x+best.width*0.5f)/ratio;
            o.cy=(best.y+best.height*0.4f)/ratio;
            o.width=best.width/ratio;
            o.focal=frame.cols/(2*std::tan(config.cameraFov*float(M_PI)/360));
            o.timestamp=seconds();
            std::lock_guard<std::mutex> lock(observationMutex); latest=o;
        }
    } catch(const std::exception& e) {
        std::lock_guard<std::mutex> lock(observationMutex);
        cameraError=e.what(); cameraStatus=-1;
    }
}

int windowW=1024,windowH=640,renderW=0,renderH=0,front=0;
GLuint textures[2]={0,0},fbos[2]={0,0},pathProgram=0,displayProgram=0;
Vec eye,filteredEye,targetEye;
Observation reference;
bool calibrated=false, tracking=true, depthTracking=true,dragging=false,fullscreen=false;
bool clearAccum=true;
bool previousMoving=false, screenshotRequested=false;
double lastUpdate=0,lastMovement=0,titleTime=0,fpsTime=0;
int accumulatedFrames=0,frameNumber=0,fpsFrames=0;
float fps=0;

GLuint shader(GLenum type,const char* source) {
    GLuint s=glCreateShader(type); glShaderSource(s,1,&source,nullptr); glCompileShader(s);
    GLint ok=0; glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if(!ok) { char log[8192]; glGetShaderInfoLog(s,sizeof(log),nullptr,log); throw std::runtime_error(log); }
    return s;
}
GLuint program(const char* source) {
    GLuint vs=shader(GL_VERTEX_SHADER,vertexSource), fs=shader(GL_FRAGMENT_SHADER,source);
    GLuint p=glCreateProgram(); glAttachShader(p,vs); glAttachShader(p,fs); glLinkProgram(p);
    glDeleteShader(vs); glDeleteShader(fs);
    GLint ok=0; glGetProgramiv(p,GL_LINK_STATUS,&ok);
    if(!ok) { char log[8192]; glGetProgramInfoLog(p,sizeof(log),nullptr,log); throw std::runtime_error(log); }
    return p;
}
void uniform1i(GLuint p,const char* n,int v) { glUniform1i(glGetUniformLocation(p,n),v); }
void uniform1f(GLuint p,const char* n,float v) { glUniform1f(glGetUniformLocation(p,n),v); }
void quad() {
    glBegin(GL_QUADS);
    glTexCoord2f(0,0);glVertex2f(-1,-1);
    glTexCoord2f(1,0);glVertex2f(1,-1);
    glTexCoord2f(1,1);glVertex2f(1,1);
    glTexCoord2f(0,1);glVertex2f(-1,1);
    glEnd();
}
void allocateBuffers() {
    renderW=std::max(64,int(windowW*config.scale)); renderH=std::max(64,int(windowH*config.scale));
    glDeleteTextures(2,textures); glDeleteFramebuffers(2,fbos);
    glGenTextures(2,textures); glGenFramebuffers(2,fbos);
    for(int i=0;i<2;++i) {
        glBindTexture(GL_TEXTURE_2D,textures[i]);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,renderW,renderH,0,GL_RGBA,GL_FLOAT,nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER,fbos[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[i],0);
        if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("Floating-point framebuffer unavailable.");
        glViewport(0,0,renderW,renderH); glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
    }
    glBindFramebuffer(GL_FRAMEBUFFER,0); front=0; clearAccum=true;
}
void calibrate() {
    Observation o;
    { std::lock_guard<std::mutex> lock(observationMutex); o=latest; }
    if(o.width>0 && seconds()-o.timestamp<0.5) {
        reference=o; calibrated=true; eye={0,0,config.distance*2/config.screenWidth};
        filteredEye=targetEye=eye; clearAccum=true; lastMovement=seconds();
        std::cout<<"Calibrated. Keep the camera centered above the display; press C to recalibrate.\n";
    }
}
void updateEye() {
    double now=seconds(),dt=std::min(0.1,std::max(0.001,now-lastUpdate)); lastUpdate=now;
    Observation o;
    { std::lock_guard<std::mutex> lock(observationMutex); o=latest; }
    if(tracking && config.camera && !calibrated && o.width>0) calibrate();
    if(tracking && config.camera && calibrated && now-o.timestamp<0.5) {
        float z=config.distance*2/config.screenWidth;
        if(depthTracking) z*=reference.width/o.width;
        z=clampf(z,1.2,7.0);
        targetEye={clampf((reference.cx-o.cx)/o.focal*z,-1.1,1.1),
                   clampf((reference.cy-o.cy)/o.focal*z,-0.65,0.65),z};
    }
    float a=1-std::exp(-float(dt)/0.075f),az=1-std::exp(-float(dt)/0.16f);
    filteredEye.x+=a*(targetEye.x-filteredEye.x);
    filteredEye.y+=a*(targetEye.y-filteredEye.y);
    filteredEye.z+=az*(targetEye.z-filteredEye.z);
    // A small dead zone prevents detection jitter from continuously resetting samples.
    if(distance(filteredEye,eye)>0.015f) {
        eye=filteredEye; lastMovement=now; clearAccum=true;
    }
}
void saveScreenshot(const std::string& filename) {
    cv::Mat image(windowH,windowW,CV_8UC3);
    glReadBuffer(GL_BACK); glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(0,0,windowW,windowH,GL_BGR,GL_UNSIGNED_BYTE,image.data);
    cv::flip(image,image,0);
    if(!cv::imwrite(filename,image)) throw std::runtime_error("Screenshot could not be written.");
    std::cout<<"Saved "<<filename<<"\n";
}
void shutdown() {
    stopCamera=true;
    if(cameraThread.joinable()) cameraThread.join();
}
void display() {
    try {
        updateEye();
        bool moving=seconds()-lastMovement<0.20;
        if(previousMoving && !moving) clearAccum=true;
        previousMoving=moving;
        if(clearAccum) {
            for(int i=0;i<2;++i) {
                glBindFramebuffer(GL_FRAMEBUFFER,fbos[i]);
                glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
            }
            accumulatedFrames=0; clearAccum=false;
        }
        int back=1-front;
        glBindFramebuffer(GL_FRAMEBUFFER,fbos[back]); glViewport(0,0,renderW,renderH);
        glUseProgram(pathProgram); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,textures[front]);
        uniform1i(pathProgram,"previous",0); uniform1i(pathProgram,"moving",moving?1:0);
        uniform1i(pathProgram,"maxBounces",moving?3:6);
        uniform1f(pathProgram,"sampleCount",float(accumulatedFrames));
        uniform1f(pathProgram,"frameSeed",float(frameNumber+1));
        glUniform2f(glGetUniformLocation(pathProgram,"resolution"),float(renderW),float(renderH));
        glUniform2f(glGetUniformLocation(pathProgram,"screenSize"),2.0f,2.0f*windowH/windowW);
        glUniform3f(glGetUniformLocation(pathProgram,"eye"),eye.x,eye.y,eye.z);
        quad(); front=back; ++accumulatedFrames; ++frameNumber;
        glBindFramebuffer(GL_FRAMEBUFFER,0); glViewport(0,0,windowW,windowH);
        glUseProgram(displayProgram); glBindTexture(GL_TEXTURE_2D,textures[front]); uniform1i(displayProgram,"image",0); quad();
        glUseProgram(0);
        ++fpsFrames;
        double now=seconds();
        if(now-fpsTime>1) { fps=fpsFrames/float(now-fpsTime);fpsFrames=0;fpsTime=now; }
        if(now-titleTime>0.3) {
            std::ostringstream title;
            title<<"Portal Path Tracing | "<<(moving?"moving":"refining")<<" | "<<int(fps)<<" fps | "<<accumulatedFrames
                 <<" frames | "<<(tracking?"head":"mouse")<<" | C calibrate / T tracking / Z depth / F fullscreen / H help";
            double observationTime;
            { std::lock_guard<std::mutex> lock(observationMutex); observationTime=latest.timestamp; }
            if(config.camera && (cameraStatus<0 || now-observationTime>0.5)) title<<" | face unavailable";
            glutSetWindowTitle(title.str().c_str()); titleTime=now;
        }
        if(config.testFrames>0 && frameNumber>=config.testFrames) {
            saveScreenshot(config.screenshot);
            GLenum e=glGetError();
            if(e!=GL_NO_ERROR) throw std::runtime_error("OpenGL error: "+std::to_string(e));
            std::cout<<"Render smoke test passed: "<<frameNumber<<" frames, eye "<<eye.x<<","<<eye.y<<","<<eye.z<<"\n";
            glutLeaveMainLoop();
        }
        if(screenshotRequested) { saveScreenshot("portal_screenshot.png");screenshotRequested=false; }
        glutSwapBuffers();
    } catch(const std::exception& e) { std::cerr<<e.what()<<"\n"; shutdown(); std::exit(1); }
}
void reshape(int w,int h) { windowW=std::max(1,w);windowH=std::max(1,h); allocateBuffers(); }
void help() {
    std::cout<<"C: calibrate face at center, T: head/mouse, Z: depth estimate, F: fullscreen\n"
             <<"Drag: move viewpoint, wheel: distance, +/-: resolution, R: reset, S: screenshot, Esc: quit\n";
}
void keyboard(unsigned char key,int,int) {
    switch(key) {
        case 27: glutLeaveMainLoop();break;
        case 'c':case 'C': calibrate();break;
        case 't':case 'T': tracking=!tracking;break;
        case 'z':case 'Z': depthTracking=!depthTracking;break;
        case 'f':case 'F': fullscreen=!fullscreen;if(fullscreen)glutFullScreen();else glutReshapeWindow(1024,640);break;
        case '+':case '=': config.scale=clampf(config.scale+0.1f,0.2,1);allocateBuffers();break;
        case '-': config.scale=clampf(config.scale-0.1f,0.2,1);allocateBuffers();break;
        case 'r':case 'R': targetEye={0,0,config.distance*2/config.screenWidth};clearAccum=true;break;
        case 's':case 'S': screenshotRequested=true;break;
        case 'h':case 'H':help();break;
    }
}
void mouseMove(int x,int y) {
    if(!dragging) return;
    targetEye.x=(float(x)/windowW-0.5f)*1.8f;
    targetEye.y=(0.5f-float(y)/windowH)*1.1f;
}
void mouse(int button,int state,int x,int y) {
    if(button==GLUT_LEFT_BUTTON) { dragging=state==GLUT_DOWN; if(dragging) { tracking=false;mouseMove(x,y); } }
    if(state==GLUT_DOWN && (button==3||button==4)) { tracking=false;targetEye.z=clampf(targetEye.z+(button==3?-0.15f:0.15f),1.2,7); }
}
void idle() { glutPostRedisplay(); }

int main(int argc,char**argv) {
    try {
        for(int i=1;i<argc;++i) {
            std::string a=argv[i];
            auto value=[&](){ if(i+1>=argc) throw std::runtime_error("Missing argument for "+a);return std::string(argv[++i]); };
            if(a=="--no-camera")config.camera=false;
            else if(a=="--camera")config.cameraIndex=std::stoi(value());
            else if(a=="--cascade")config.cascade=value();
            else if(a=="--scale")config.scale=std::stof(value());
            else if(a=="--screen-width")config.screenWidth=std::stof(value());
            else if(a=="--distance")config.distance=std::stof(value());
            else if(a=="--camera-fov")config.cameraFov=std::stof(value());
            else if(a=="--eye-x")config.initialEye.x=std::stof(value());
            else if(a=="--eye-y")config.initialEye.y=std::stof(value());
            else if(a=="--test") { config.camera=false;config.testFrames=std::stoi(value());config.screenshot=value(); }
            else if(a=="--help") { std::cout<<"./portal_path_tracing [--no-camera] [--camera N] [--cascade XML] [--scale 0.55]\n"
                <<"[--screen-width 0.31] [--distance 0.55] [--camera-fov 60] [--eye-x X] [--eye-y Y]\n"
                <<"[--test FRAMES output.png]\n";return 0; }
            else throw std::runtime_error("Unknown option: "+a);
        }
        if(!std::isfinite(config.scale)||config.scale<0.2||config.scale>1 ||
           !std::isfinite(config.screenWidth)||config.screenWidth<=0 ||
           !std::isfinite(config.distance)||config.distance<=0 ||
           !std::isfinite(config.cameraFov)||config.cameraFov<20||config.cameraFov>120 ||
           !std::isfinite(config.initialEye.x)||!std::isfinite(config.initialEye.y) ||config.testFrames<0)
            throw std::runtime_error("Invalid settings: scale 0.2..1, positive width/distance, FOV 20..120, finite eye position.");
        eye=config.initialEye;eye.z=config.distance*2/config.screenWidth;filteredEye=targetEye=eye;
        tracking=config.camera;
        int glutArgc=1;glutInit(&glutArgc,argv);
        glutInitDisplayMode(GLUT_RGBA|GLUT_DOUBLE);glutInitWindowSize(windowW,windowH);
        glutCreateWindow("Portal Path Tracing");glutSetOption(GLUT_ACTION_ON_WINDOW_CLOSE,GLUT_ACTION_GLUTMAINLOOP_RETURNS);
        glewExperimental=GL_TRUE;
        if(glewInit()!=GLEW_OK)throw std::runtime_error("GLEW initialization failed.");
        while(glGetError()!=GL_NO_ERROR) {}
        if(!GLEW_VERSION_3_0 && !(GLEW_ARB_framebuffer_object&&GLEW_ARB_texture_float))
            throw std::runtime_error("OpenGL 3.0 or framebuffer/float-texture extensions required.");
        std::cout<<"GPU: "<<glGetString(GL_RENDERER)<<" | OpenGL: "<<glGetString(GL_VERSION)<<"\n";
        pathProgram=program(pathSource);displayProgram=program(displaySource);allocateBuffers();
        if(config.camera) cameraThread=std::thread(cameraWorker);
        help();lastUpdate=fpsTime=seconds();lastMovement=config.testFrames?0:seconds();
        glutDisplayFunc(display);glutReshapeFunc(reshape);glutKeyboardFunc(keyboard);
        glutMouseFunc(mouse);glutMotionFunc(mouseMove);glutIdleFunc(idle);glutMainLoop();
        shutdown();
        if(cameraStatus<0) { std::lock_guard<std::mutex> lock(observationMutex);std::cerr<<cameraError<<"\n"; }
        return 0;
    } catch(const std::exception&e) { std::cerr<<e.what()<<"\n";shutdown();return 1; }
}
