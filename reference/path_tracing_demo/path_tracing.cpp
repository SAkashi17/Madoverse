#include <GL/glew.h>
#include <GL/freeglut.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

constexpr int MAX_OBJECTS=32, PANEL=272;
constexpr float PI=3.14159265359f, FOV=0.41421356237f;
float clampf(float x,float lo,float hi) { return std::max(lo,std::min(hi,x)); }
struct Vec {
    float x=0,y=0,z=0;
    Vec operator+(Vec b)const{return {x+b.x,y+b.y,z+b.z};}
    Vec operator-(Vec b)const{return {x-b.x,y-b.y,z-b.z};}
    Vec operator*(float s)const{return {x*s,y*s,z*s};}
};
float dot(Vec a,Vec b){return a.x*b.x+a.y*b.y+a.z*b.z;}
Vec cross(Vec a,Vec b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
Vec unit(Vec v){return v*(1/std::sqrt(std::max(1e-12f,dot(v,v))));}
float coord(Vec v,int a){return a==0?v.x:a==1?v.y:v.z;}
struct Ray { Vec o,d; };
struct Object { Vec center,half,color; int type=0,material=1; };
struct Button { int y,h,id; std::string text; };
std::vector<Object> objects;
std::vector<Button> buttons;
Vec light={0,0.985f,-0.15f}, eye,forward,right,up;
float yaw=0.16f,pitch=0.10f,radius=3.35f,roughness=0.12f,exposure=1.0f,scale=0.75f;
int windowW=1072,windowH=640,viewW=800,renderW=600,renderH=480;
int selected=-1,defaultMaterial=1,environment=0,preset=2,frames=0,front=0,spp=1;
int testFrames=0,testPreset=2,testMaterial=-1,totalFrames=0;
int dragMode=0,mouseX=0,mouseY=0;
Vec dragNormal,dragPoint,dragCenter;
bool reset=true,showUI=true,fullscreen=false,wantScreenshot=false;
std::string testOutput="path_tracing.ppm";
GLuint textures[2]={},fbos[2]={},pathProgram=0,displayProgram=0;
double fps=0,lastFPS=0;
int fpsFrames=0;
double now(){using C=std::chrono::steady_clock;return std::chrono::duration<double>(C::now().time_since_epoch()).count();}
const char* materialNames[]={"Diffuse","Mirror","Glossy"};
const char* presetNames[]={"Sphere Column","Sphere Pyramid","Sphere and Cube","Cube and Spheres","Table and Chair","Stacks"};

const char* vertexSource = R"GLSL(
#version 120
varying vec2 uv;
void main(){uv=gl_MultiTexCoord0.xy;gl_Position=gl_Vertex;}
)GLSL";

const char* pathSource = R"GLSL(
#version 120
varying vec2 uv;
uniform sampler2D previous;
uniform vec2 resolution;
uniform vec3 eye,camForward,camRight,camUp,lightCenter;
uniform float sampleCount,frameSeed,aspect,roughness;
uniform int objectCount,environment,samplesPerFrame;
uniform vec3 objectCenter[32],objectHalf[32],objectColor[32];
uniform int objectType[32],objectMaterial[32];
const float PI=3.14159265359,EPS=0.0005;
vec3 seed;
float randomIndex;
float randomValue(){
    randomIndex+=1.0;
    vec3 p=fract((seed+vec3(randomIndex*0.71,randomIndex*1.37,randomIndex*2.91))*vec3(0.1031,0.1030,0.0973));
    p+=dot(p,p.yzx+33.33);
    return fract((p.x+p.y)*p.z);
}
struct Hit {float t;vec3 n,color;int material;};
void sphere(vec3 ro,vec3 rd,vec3 c,float r,vec3 color,int material,inout Hit h){
    vec3 q=ro-c;float b=dot(q,rd),d=b*b-dot(q,q)+r*r;
    if(d<0.0)return;
    float t=-b-sqrt(d);if(t<EPS)t=-b+sqrt(d);
    if(t>EPS&&t<h.t){h.t=t;h.n=normalize(ro+rd*t-c);h.color=color;h.material=material;}
}
void box(vec3 ro,vec3 rd,vec3 c,vec3 halfSize,vec3 color,int material,inout Hit h){
    vec3 safe=vec3(rd.x<0.0?-1.0:1.0,rd.y<0.0?-1.0:1.0,rd.z<0.0?-1.0:1.0)*max(abs(rd),vec3(0.0000001));
    vec3 t0=(c-halfSize-ro)/safe,t1=(c+halfSize-ro)/safe;
    vec3 nearT=min(t0,t1),farT=max(t0,t1);
    float a=max(max(nearT.x,nearT.y),nearT.z),b=min(min(farT.x,farT.y),farT.z);
    if(a>b||b<EPS)return;
    float t=a>EPS?a:b;
    if(t<h.t){
        vec3 p=(ro+rd*t-c)/halfSize,ap=abs(p);
        h.n=ap.x>ap.y&&ap.x>ap.z?vec3(sign(p.x),0,0):ap.y>ap.z?vec3(0,sign(p.y),0):vec3(0,0,sign(p.z));
        h.t=t;h.color=color;h.material=material;
    }
}
void panel(vec3 ro,vec3 rd,int axis,float level,vec3 lo,vec3 hi,vec3 n,vec3 color,int material,inout Hit h){
    float o=ro.x,d=rd.x;
    if(axis==1){o=ro.y;d=rd.y;}if(axis==2){o=ro.z;d=rd.z;}
    if(abs(d)<0.000001)return;
    float t=(level-o)/d;vec3 p=ro+rd*t;
    if(t>EPS&&t<h.t&&all(greaterThanEqual(p,lo-vec3(EPS)))&&all(lessThanEqual(p,hi+vec3(EPS)))){
        h.t=t;h.n=n;h.color=color;h.material=material;
    }
}
Hit scene(vec3 ro,vec3 rd){
    Hit h;h.t=10000.0;h.n=vec3(0);h.color=vec3(0);h.material=0;
    vec3 lo=vec3(-1),hi=vec3(1);
    vec3 left=vec3(0.74,0.12,0.09),right=vec3(0.12,0.62,0.15);
    if(environment==1){left=vec3(0.46,0.16,0.74);right=vec3(0.88,0.60,0.10);}
    if(environment==2){left=vec3(0.73);right=vec3(0.73);}
    panel(ro,rd,0,-1.0,lo,hi,vec3(1,0,0),left,0,h);
    panel(ro,rd,0,1.0,lo,hi,vec3(-1,0,0),right,0,h);
    panel(ro,rd,1,-1.0,lo,hi,vec3(0,1,0),vec3(0.73),0,h);
    panel(ro,rd,1,1.0,lo,hi,vec3(0,-1,0),vec3(0.73),0,h);
    panel(ro,rd,2,-1.0,lo,hi,vec3(0,0,1),vec3(0.73),0,h);
    panel(ro,rd,1,lightCenter.y,lightCenter-vec3(0.30,0,0.30),lightCenter+vec3(0.30,0,0.30),vec3(0,-1,0),vec3(18),3,h);
    for(int i=0;i<32;++i){
        if(i>=objectCount)break;
        if(objectType[i]==0)sphere(ro,rd,objectCenter[i],objectHalf[i].x,objectColor[i],objectMaterial[i],h);
        else box(ro,rd,objectCenter[i],objectHalf[i],objectColor[i],objectMaterial[i],h);
    }
    if(dot(h.n,rd)>0.0)h.n=-h.n;
    return h;
}
vec3 hemisphere(vec3 n){
    float r=sqrt(randomValue()),a=2.0*PI*randomValue();
    vec3 t=normalize(cross(abs(n.y)<0.9?vec3(0,1,0):vec3(1,0,0),n)),b=cross(n,t);
    return normalize(t*r*cos(a)+b*r*sin(a)+n*sqrt(max(0.0,1.0-r*r)));
}
vec3 trace(vec3 ro,vec3 rd){
    vec3 radiance=vec3(0),throughput=vec3(1);bool specular=true;
    for(int bounce=0;bounce<5;++bounce){
        Hit h=scene(ro,rd);
        if(h.t>9999.0){radiance+=throughput*vec3(0.025);break;}
        vec3 p=ro+rd*h.t;
        if(h.material==3){if(specular)radiance+=throughput*h.color;break;}
        if(h.material==0){
            vec3 lp=lightCenter+vec3((randomValue()-0.5)*0.60,0,(randomValue()-0.5)*0.60);
            vec3 delta=lp-p;float d2=dot(delta,delta),d=sqrt(d2);vec3 l=delta/d;
            float cs=max(0.0,dot(h.n,l)),cl=max(0.0,l.y);
            if(cs>0.0&&cl>0.0){
                Hit shadow=scene(p+h.n*EPS*2.0,l);
                if(shadow.t>=d-EPS*4.0)
                    radiance+=throughput*h.color*vec3(18)*(cs*cl*0.36/(PI*d2));
            }
            rd=hemisphere(h.n);specular=false;
        }else{
            vec3 reflected=reflect(rd,h.n);
            rd=h.material==2?normalize(reflected+hemisphere(h.n)*roughness):reflected;
            if(dot(rd,h.n)<=0.0)rd=reflected;
            specular=true;
        }
        throughput*=h.color;ro=p+h.n*EPS*2.0;
    }
    return radiance;
}
void main(){
    seed=vec3(gl_FragCoord.xy,frameSeed);randomIndex=0.0;vec3 c=vec3(0);
    for(int s=0;s<8;++s){
        if(s>=samplesPerFrame)break;
        vec2 p=(uv+(vec2(randomValue(),randomValue())-0.5)/resolution)*2.0-1.0;
        vec3 rd=normalize(camForward+camRight*p.x*aspect*0.41421356237+camUp*p.y*0.41421356237);
        c+=trace(eye,rd);
    }
    c/=float(samplesPerFrame);
    gl_FragColor=vec4(mix(texture2D(previous,uv).rgb,c,1.0/(sampleCount+1.0)),1);
}
)GLSL";

const char* displaySource = R"GLSL(
#version 120
varying vec2 uv;
uniform sampler2D image;
uniform float exposure;
void main(){
    vec3 c=max(vec3(0),texture2D(image,uv).rgb)*exposure;
    c=c/(vec3(1)+c);
    gl_FragColor=vec4(pow(c,vec3(1.0/2.2)),1);
}
)GLSL";

GLuint shader(GLenum type,const char* source){
    GLuint s=glCreateShader(type);glShaderSource(s,1,&source,nullptr);glCompileShader(s);
    GLint ok=0;glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if(!ok){char log[16384];glGetShaderInfoLog(s,sizeof(log),nullptr,log);throw std::runtime_error(log);}
    return s;
}
GLuint program(const char* source){
    GLuint vs=shader(GL_VERTEX_SHADER,vertexSource),fs=shader(GL_FRAGMENT_SHADER,source);
    GLuint p=glCreateProgram();glAttachShader(p,vs);glAttachShader(p,fs);glLinkProgram(p);
    glDeleteShader(vs);glDeleteShader(fs);GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);
    if(!ok){char log[16384];glGetProgramInfoLog(p,sizeof(log),nullptr,log);throw std::runtime_error(log);}
    return p;
}
void u1i(GLuint p,const char* n,int v){glUniform1i(glGetUniformLocation(p,n),v);}
void u1f(GLuint p,const char* n,float v){glUniform1f(glGetUniformLocation(p,n),v);}
void u3f(GLuint p,const char* n,Vec v){glUniform3f(glGetUniformLocation(p,n),v.x,v.y,v.z);}
void quad(){
    glBegin(GL_QUADS);
    glTexCoord2f(0,0);glVertex2f(-1,-1);glTexCoord2f(1,0);glVertex2f(1,-1);
    glTexCoord2f(1,1);glVertex2f(1,1);glTexCoord2f(0,1);glVertex2f(-1,1);glEnd();
}
void camera(){
    eye={radius*std::sin(yaw)*std::cos(pitch),radius*std::sin(pitch),radius*std::cos(yaw)*std::cos(pitch)};
    forward=unit(Vec{}-eye);right=unit(cross(forward,{0,1,0}));up=cross(right,forward);
}
Ray mouseRay(int x,int y){
    float nx=2*(x+0.5f)/viewW-1,ny=1-2*(y+0.5f)/windowH;
    return {eye,unit(forward+right*(nx*FOV*float(viewW)/windowH)+up*(ny*FOV))};
}
float boxHit(Ray r,Vec center,Vec half,Vec* normal=nullptr){
    float nearT=-1e20f,farT=1e20f;int face=0;float faceSign=0;
    for(int a=0;a<3;++a){
        float o=coord(r.o-center,a),d=coord(r.d,a),h=coord(half,a);
        if(std::abs(d)<1e-7f){if(o<-h||o>h)return 1e20f;continue;}
        float n=(-h-o)/d,f=(h-o)/d,sg=-1;
        if(n>f){std::swap(n,f);sg=1;}
        if(n>nearT){nearT=n;face=a;faceSign=sg;}farT=std::min(farT,f);
        if(nearT>farT)return 1e20f;
    }
    if(farT<0.0001f)return 1e20f;
    if(normal){*normal={};if(face==0)normal->x=faceSign;else if(face==1)normal->y=faceSign;else normal->z=faceSign;}
    return nearT>0.0001f?nearT:farT;
}
float objectHit(Ray ray,const Object& o){
    if(o.type==1)return boxHit(ray,o.center,o.half);
    Vec q=ray.o-o.center;float b=dot(q,ray.d),d=b*b-dot(q,q)+o.half.x*o.half.x;
    if(d<0)return 1e20f;
    float t=-b-std::sqrt(d);return t>0.0001f?t:1e20f;
}
void invalidate(){reset=true;}
void addObject(int type,Vec c,Vec h,int material,Vec color={0.92f,0.92f,0.92f}){
    if(objects.size()>=MAX_OBJECTS)return;
    objects.push_back({c,h,color,type,material});
}
void loadPreset(int n){
    objects.clear();selected=-1;preset=n;light={0,0.985f,-0.15f};
    if(n==0){for(int i=0;i<3;++i)addObject(0,{0,-0.72f+0.55f*i,0},{0.275f,0.275f,0.275f},defaultMaterial);}
    if(n==1){
        for(int layer=0;layer<3;++layer)for(int j=0;j<3-layer;++j)
            addObject(0,{(j-(2-layer)*0.5f)*0.46f,-0.77f+layer*0.40f,0},{0.23f,0.23f,0.23f},defaultMaterial);
    }
    if(n==2){
        addObject(0,{-0.42f,-0.55f,0.12f},{0.45f,0.45f,0.45f},defaultMaterial);
        addObject(1,{0.43f,-0.64f,-0.32f},{0.34f,0.36f,0.34f},defaultMaterial);
    }
    if(n==3){
        addObject(1,{0,-0.55f,-0.42f},{0.34f,0.45f,0.30f},defaultMaterial);
        addObject(0,{-0.55f,-0.70f,0.23f},{0.30f,0.30f,0.30f},defaultMaterial);
        addObject(0,{0.52f,-0.74f,0.32f},{0.26f,0.26f,0.26f},defaultMaterial);
    }
    if(n==4){
        addObject(1,{-0.20f,-0.26f,-0.20f},{0.55f,0.065f,0.36f},defaultMaterial);
        for(float x:{-0.63f,0.23f})for(float z:{-0.45f,0.05f})
            addObject(1,{x,-0.66f,z},{0.05f,0.34f,0.05f},defaultMaterial);
        addObject(1,{0.49f,-0.59f,0.48f},{0.25f,0.045f,0.25f},defaultMaterial);
        addObject(1,{0.49f,-0.27f,0.70f},{0.25f,0.34f,0.045f},defaultMaterial);
        for(float x:{0.29f,0.69f})for(float z:{0.28f,0.68f})
            addObject(1,{x,-0.82f,z},{0.04f,0.18f,0.04f},defaultMaterial);
    }
    if(n==5){
        for(int i=0;i<3;++i)for(int j=0;j<=i;++j)
            addObject(1,{-0.63f+i*0.60f,-0.80f+j*0.40f,-0.38f},{0.20f,0.20f,0.20f},defaultMaterial);
    }
    invalidate();
}
void allocateBuffers(){
    viewW=std::max(1,windowW-(showUI?PANEL:0));
    renderW=std::max(32,int(viewW*scale));renderH=std::max(32,int(windowH*scale));
    glDeleteTextures(2,textures);glDeleteFramebuffers(2,fbos);glGenTextures(2,textures);glGenFramebuffers(2,fbos);
    for(int i=0;i<2;++i){
        glBindTexture(GL_TEXTURE_2D,textures[i]);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,renderW,renderH,0,GL_RGBA,GL_FLOAT,nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER,fbos[i]);glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[i],0);
        if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)throw std::runtime_error("RGBA32F framebuffer unavailable.");
        glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT);
    }
    glBindFramebuffer(GL_FRAMEBUFFER,0);front=0;invalidate();
}
void uploadObjects(){
    std::array<GLfloat,MAX_OBJECTS*3> c{},h{},col{};
    std::array<GLint,MAX_OBJECTS> t{},m{};
    for(size_t i=0;i<objects.size();++i){
        for(int a=0;a<3;++a){c[i*3+a]=coord(objects[i].center,a);h[i*3+a]=coord(objects[i].half,a);col[i*3+a]=coord(objects[i].color,a);}
        t[i]=objects[i].type;m[i]=objects[i].material;
    }
    u1i(pathProgram,"objectCount",int(objects.size()));
    if(objects.empty())return;
    int n=int(objects.size());
    glUniform3fv(glGetUniformLocation(pathProgram,"objectCenter[0]"),n,c.data());
    glUniform3fv(glGetUniformLocation(pathProgram,"objectHalf[0]"),n,h.data());
    glUniform3fv(glGetUniformLocation(pathProgram,"objectColor[0]"),n,col.data());
    glUniform1iv(glGetUniformLocation(pathProgram,"objectType[0]"),n,t.data());
    glUniform1iv(glGetUniformLocation(pathProgram,"objectMaterial[0]"),n,m.data());
}
void rect(float x,float y,float w,float h,Vec c){
    glColor3f(c.x,c.y,c.z);glBegin(GL_QUADS);glVertex2f(x,y);glVertex2f(x+w,y);glVertex2f(x+w,y+h);glVertex2f(x,y+h);glEnd();
}
void text(float x,float y,const std::string& s,Vec c={0.18f,0.21f,0.25f},void* font=GLUT_BITMAP_HELVETICA_12){
    glColor3f(c.x,c.y,c.z);glRasterPos2f(x,y);for(unsigned char ch:s)glutBitmapCharacter(font,ch);
}
void buildButtons(){
    buttons={{66,30,0,"Add Sphere  [A]"},{104,30,1,"Add Cube  [B]"},{142,30,2,"Select Light  [L]"},
             {205,27,10,"Diffuse  [D]"},{239,27,11,"Mirror  [M]"},{273,27,12,"Glossy  [G]"},
             {307,27,13,"Apply material to all"},{377,27,20,"Environment  [E]"}};
    for(int i=0;i<6;++i)buttons.push_back({441+i*30,25,30+i,std::string(1,char('1'+i))+"  "+presetNames[i]});
}
void outline(){
    if(selected==-1)return;
    Vec c=selected==-2?light:objects[size_t(selected)].center;
    Vec h=selected==-2?Vec{0.30f,0.012f,0.30f}:objects[size_t(selected)].half;
    std::array<std::array<float,2>,8> p;
    for(int i=0;i<8;++i){
        Vec v=c+Vec{(i&1)?h.x:-h.x,(i&2)?h.y:-h.y,(i&4)?h.z:-h.z}-eye;
        float depth=dot(v,forward);if(depth<=0.01f)return;
        float nx=dot(v,right)/(depth*FOV*float(viewW)/windowH),ny=dot(v,up)/(depth*FOV);
        p[i]={(nx+1)*0.5f*viewW,(1-ny)*0.5f*windowH};
    }
    glEnable(GL_SCISSOR_TEST);glScissor(0,0,viewW,windowH);glColor3f(1,0.77f,0.25f);glLineWidth(1);
    glBegin(GL_LINES);
    for(int i=0;i<8;++i)for(int a=0;a<3;++a)if(!(i&(1<<a))){
        int j=i|(1<<a);glVertex2f(p[i][0],p[i][1]);glVertex2f(p[j][0],p[j][1]);
    }
    glEnd();glDisable(GL_SCISSOR_TEST);
}
void overlay(){
    glUseProgram(0);glDisable(GL_TEXTURE_2D);glViewport(0,0,windowW,windowH);
    glMatrixMode(GL_PROJECTION);glLoadIdentity();glOrtho(0,windowW,windowH,0,-1,1);glMatrixMode(GL_MODELVIEW);glLoadIdentity();
    if(!testFrames)outline();
    if(!showUI)return;
    rect(float(viewW),0,PANEL,float(windowH),{0.95f,0.96f,0.97f});
    float x=float(viewW+18);
    text(x,28,"OPENGL PATH TRACING",{0.13f,0.17f,0.21f},GLUT_BITMAP_HELVETICA_18);
    text(x,48,std::to_string(frames*spp)+" spp  /  "+std::to_string(int(fps))+" fps");
    text(x,192,"Material: "+std::string(selected>=0?materialNames[objects[size_t(selected)].material]:materialNames[defaultMaterial]));
    text(x,357,"Roughness: "+std::to_string(roughness).substr(0,4)+"  [ , / . ]");
    text(x,427,"Preset scenes");
    for(const auto& b:buttons){
        bool active=(b.id>=30&&b.id==30+preset)||(b.id>=10&&b.id<=12&&b.id==10+(selected>=0?objects[size_t(selected)].material:defaultMaterial));
        rect(x,float(b.y),PANEL-36,float(b.h),active?Vec{0.78f,0.86f,0.92f}:Vec{0.86f,0.88f,0.90f});
        std::string label=b.text;if(b.id==20)label+=" "+std::to_string(environment+1);
        text(x+10,float(b.y+b.h/2+4),label);
    }
    rect(0,float(windowH-30),float(viewW),30,{0.10f,0.13f,0.16f});
    std::string status=selected==-2?"Light selected":selected>=0?"Object "+std::to_string(selected+1)+" selected":"Drag background: orbit";
    text(14,float(windowH-11),status+"  |  wheel: zoom  |  Delete: remove  |  H: help",{0.85f,0.89f,0.93f});
}
void screenshot(const std::string& file){
    std::vector<unsigned char> pixels(size_t(viewW)*windowH*3);
    glReadBuffer(GL_BACK);glPixelStorei(GL_PACK_ALIGNMENT,1);glReadPixels(0,0,viewW,windowH,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
    std::ofstream out(file,std::ios::binary);if(!out)throw std::runtime_error("Cannot open screenshot: "+file);
    out<<"P6\n"<<viewW<<" "<<windowH<<"\n255\n";
    for(int y=windowH-1;y>=0;--y)out.write(reinterpret_cast<const char*>(pixels.data()+size_t(y)*viewW*3),viewW*3);
    if(!out)throw std::runtime_error("Screenshot write failed.");
    std::cout<<"Saved "<<file<<"\n";
}
void renderFrame(){
    camera();
    if(reset){frames=0;reset=false;}
    int back=1-front;
    glBindFramebuffer(GL_FRAMEBUFFER,fbos[back]);glViewport(0,0,renderW,renderH);
    glUseProgram(pathProgram);glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,textures[front]);
    u1i(pathProgram,"previous",0);u1f(pathProgram,"sampleCount",float(frames));u1f(pathProgram,"frameSeed",float(totalFrames%65536+1));
    u1i(pathProgram,"samplesPerFrame",spp);u1i(pathProgram,"environment",environment);u1f(pathProgram,"roughness",roughness);
    u1f(pathProgram,"aspect",float(viewW)/windowH);glUniform2f(glGetUniformLocation(pathProgram,"resolution"),float(renderW),float(renderH));
    u3f(pathProgram,"eye",eye);u3f(pathProgram,"camForward",forward);u3f(pathProgram,"camRight",right);u3f(pathProgram,"camUp",up);u3f(pathProgram,"lightCenter",light);
    uploadObjects();quad();front=back;++frames;++totalFrames;
    glBindFramebuffer(GL_FRAMEBUFFER,0);glViewport(0,0,viewW,windowH);glUseProgram(displayProgram);
    glBindTexture(GL_TEXTURE_2D,textures[front]);u1i(displayProgram,"image",0);u1f(displayProgram,"exposure",exposure);quad();
}
void display(){
    try{
        renderFrame();
        if(wantScreenshot){screenshot("path_tracing.ppm");wantScreenshot=false;}
        if(testFrames>0&&frames>=testFrames){
            screenshot(testOutput);GLenum e=glGetError();if(e!=GL_NO_ERROR)throw std::runtime_error("OpenGL error "+std::to_string(e));
            std::cout<<"Render test passed: "<<frames*spp<<" spp\n";glutLeaveMainLoop();
        }
        ++fpsFrames;double t=now();if(t-lastFPS>=1){fps=fpsFrames/(t-lastFPS);fpsFrames=0;lastFPS=t;}
        overlay();glutSwapBuffers();
    }catch(const std::exception& e){std::cerr<<e.what()<<"\n";std::exit(1);}
}
void help(){
    std::cout<<"Background drag: orbit, object drag: move along bounding-box face, right drag: orbit, wheel: zoom\n"
             <<"A: sphere, B: cube, L: light, D/M/G: diffuse/mirror/glossy, U: apply material to all\n"
             <<"1..6: presets, E: wall colors, arrows: X/Z, PageUp/Down: Y, [ ]: size\n"
             <<"Delete/Backspace: remove, , .: roughness, +/-: render scale, R: reset view\n"
             <<"Tab: panel, F: fullscreen, S: PPM screenshot, H: help, Esc: quit\n";
}
void setMaterial(int m){defaultMaterial=m;if(selected>=0)objects[size_t(selected)].material=m;else if(selected==-1)for(auto& o:objects)o.material=m;invalidate();}
void keepInside(Object& o){
    o.center.x=clampf(o.center.x,-1+o.half.x,1-o.half.x);
    o.center.y=clampf(o.center.y,-1+o.half.y,0.94f-o.half.y);
    o.center.z=clampf(o.center.z,-1+o.half.z,1-o.half.z);
}
void action(int id){
    if(id==0||id==1){
        if(objects.size()>=MAX_OBJECTS){std::cout<<"Object limit: 32\n";return;}
        float x=(int(objects.size())%3-1)*0.35f;
        addObject(id,{x,-0.73f,0.35f},{0.27f,0.27f,0.27f},defaultMaterial);selected=int(objects.size())-1;invalidate();
    }
    else if(id==2)selected=-2;
    else if(id>=10&&id<=12)setMaterial(id-10);
    else if(id==13){for(auto& o:objects)o.material=defaultMaterial;invalidate();}
    else if(id==20){environment=(environment+1)%3;invalidate();}
    else if(id>=30&&id<36)loadPreset(id-30);
}
void keyboard(unsigned char k,int,int){
    if(k>='1'&&k<='6'){loadPreset(k-'1');return;}
    switch(k){
        case 27:glutLeaveMainLoop();break;
        case 'a':case 'A':action(0);break;case 'b':case 'B':action(1);break;case 'l':case 'L':action(2);break;
        case 'd':case 'D':setMaterial(0);break;case 'm':case 'M':setMaterial(1);break;case 'g':case 'G':setMaterial(2);break;
        case 'u':case 'U':action(13);break;case 'e':case 'E':action(20);break;
        case 8:case 127:if(selected>=0){objects.erase(objects.begin()+selected);selected=-1;invalidate();}break;
        case ',':roughness=clampf(roughness-0.03f,0,1);invalidate();break;
        case '.':roughness=clampf(roughness+0.03f,0,1);invalidate();break;
        case '+':case '=':scale=clampf(scale+0.1f,0.2f,1);allocateBuffers();break;
        case '-':scale=clampf(scale-0.1f,0.2f,1);allocateBuffers();break;
        case 'r':case 'R':yaw=0.16f;pitch=0.10f;radius=3.35f;invalidate();break;
        case 's':case 'S':wantScreenshot=true;break;case 'h':case 'H':help();break;
        case '\t':showUI=!showUI;allocateBuffers();break;
        case 'f':case 'F':fullscreen=!fullscreen;if(fullscreen)glutFullScreen();else glutReshapeWindow(1072,640);break;
        case '[':case ']':if(selected>=0){auto& o=objects[size_t(selected)];o.half=o.half*(k=='['?0.9f:1.1f);
            o.half.x=clampf(o.half.x,0.03f,0.7f);o.half.y=clampf(o.half.y,0.03f,0.7f);o.half.z=clampf(o.half.z,0.03f,0.7f);
            keepInside(o);invalidate();}break;
    }
}
void special(int k,int,int){
    if(k==GLUT_KEY_DELETE){if(selected>=0){objects.erase(objects.begin()+selected);selected=-1;invalidate();}return;}
    if(selected==-1)return;
    Vec delta;
    if(k==GLUT_KEY_LEFT)delta.x=-0.05f;
    if(k==GLUT_KEY_RIGHT)delta.x=0.05f;
    if(k==GLUT_KEY_UP)delta.z=-0.05f;
    if(k==GLUT_KEY_DOWN)delta.z=0.05f;
    if(k==GLUT_KEY_PAGE_UP)delta.y=0.05f;
    if(k==GLUT_KEY_PAGE_DOWN)delta.y=-0.05f;
    if(selected==-2){light=light+delta;light.x=clampf(light.x,-0.65f,0.65f);light.z=clampf(light.z,-0.65f,0.65f);light.y=clampf(light.y,0.35f,0.985f);}
    else{auto& o=objects[size_t(selected)];o.center=o.center+delta;keepInside(o);}invalidate();
}
bool planePoint(Ray r,Vec& out){
    float d=dot(r.d,dragNormal);if(std::abs(d)<0.00001f)return false;
    float t=dot(dragPoint-r.o,dragNormal)/d;if(t<0)return false;out=r.o+r.d*t;return true;
}
void mouse(int button,int state,int x,int y){
    if(state==GLUT_UP){dragMode=0;return;}
    if(button==3||button==4){if(x<viewW){radius=clampf(radius+(button==3?-0.15f:0.15f),2.4f,6);invalidate();}return;}
    mouseX=x;mouseY=y;
    if(x>=viewW){if(button==GLUT_LEFT_BUTTON)for(const auto& b:buttons)if(y>=b.y&&y<b.y+b.h){action(b.id);break;}return;}
    camera();
    if(button==GLUT_RIGHT_BUTTON){dragMode=1;return;}
    if(button!=GLUT_LEFT_BUTTON)return;
    Ray ray=mouseRay(x,y);int pick=-1;float best=1e20f;
    for(size_t i=0;i<objects.size();++i){float t=objectHit(ray,objects[i]);if(t<best){best=t;pick=int(i);}}
    if(selected==-2){float t=boxHit(ray,light,{0.30f,0.012f,0.30f});if(t<best){best=t;pick=-2;}}
    selected=pick;
    if(pick==-1){dragMode=1;return;}
    dragMode=2;Vec half=pick==-2?Vec{0.30f,0.012f,0.30f}:objects[size_t(pick)].half;
    dragCenter=pick==-2?light:objects[size_t(pick)].center;
    float t=boxHit(ray,dragCenter,half,&dragNormal);dragPoint=ray.o+ray.d*t;
}
void motion(int x,int y){
    if(dragMode==1){yaw+=(x-mouseX)*0.006f;pitch=clampf(pitch+(y-mouseY)*0.006f,-0.65f,0.65f);invalidate();}
    if(dragMode==2&&selected!=-1){
        Vec point;if(planePoint(mouseRay(x,y),point)){
            Vec c=dragCenter+point-dragPoint;
            if(selected==-2){light={clampf(c.x,-0.65f,0.65f),clampf(c.y,0.35f,0.985f),clampf(c.z,-0.65f,0.65f)};}
            else{objects[size_t(selected)].center=c;keepInside(objects[size_t(selected)]);}invalidate();
        }
    }
    mouseX=x;mouseY=y;
}
void reshape(int w,int h){windowW=std::max(showUI?PANEL+160:160,w);windowH=std::max(160,h);allocateBuffers();}
void idle(){glutPostRedisplay();}
int main(int argc,char** argv){
    try{
        for(int i=1;i<argc;++i){
            std::string a=argv[i];auto value=[&](){if(i+1>=argc)throw std::runtime_error("Missing value for "+a);return std::string(argv[++i]);};
            if(a=="--scale")scale=std::stof(value());else if(a=="--spp")spp=std::stoi(value());
            else if(a=="--preset")testPreset=std::stoi(value())-1;else if(a=="--material")testMaterial=std::stoi(value());
            else if(a=="--yaw")yaw=std::stof(value());else if(a=="--pitch")pitch=std::stof(value());
            else if(a=="--environment")environment=std::stoi(value());else if(a=="--no-ui")showUI=false;
            else if(a=="--test"){testFrames=std::stoi(value());testOutput=value();showUI=false;}
            else if(a=="--help"){help();std::cout<<"--scale 0.2..1 --spp 1..8 --preset 1..6 --material 0..2 --environment 0..2\n--yaw RADIANS --pitch RADIANS --no-ui --test FRAMES output.ppm\n";return 0;}
            else throw std::runtime_error("Unknown option: "+a);
        }
        if(!std::isfinite(scale)||scale<0.2f||scale>1||spp<1||spp>8||testPreset<0||testPreset>5||
           testMaterial< -1||testMaterial>2||environment<0||environment>2||testFrames<0||
           !std::isfinite(yaw)||!std::isfinite(pitch))throw std::runtime_error("Invalid command-line settings. Use --help.");
        pitch=clampf(pitch,-0.65f,0.65f);if(testMaterial>=0)defaultMaterial=testMaterial;
        loadPreset(testPreset);buildButtons();camera();
        int glutArgc=1;glutInit(&glutArgc,argv);glutInitDisplayMode(GLUT_RGBA|GLUT_DOUBLE);glutInitWindowSize(windowW,windowH);
        glutCreateWindow("OpenGL Path Tracing");glutSetOption(GLUT_ACTION_ON_WINDOW_CLOSE,GLUT_ACTION_GLUTMAINLOOP_RETURNS);
        glewExperimental=GL_TRUE;if(glewInit()!=GLEW_OK)throw std::runtime_error("GLEW initialization failed.");
        while(glGetError()!=GL_NO_ERROR){}
        if(!GLEW_VERSION_3_0&&!(GLEW_ARB_framebuffer_object&&GLEW_ARB_texture_float))throw std::runtime_error("OpenGL 3.0 or framebuffer/float-texture extensions required.");
        std::cout<<"GPU: "<<glGetString(GL_RENDERER)<<" / OpenGL: "<<glGetString(GL_VERSION)<<"\n";
        pathProgram=program(pathSource);displayProgram=program(displaySource);allocateBuffers();lastFPS=now();help();
        glutDisplayFunc(display);glutReshapeFunc(reshape);glutKeyboardFunc(keyboard);glutSpecialFunc(special);
        glutMouseFunc(mouse);glutMotionFunc(motion);glutIdleFunc(idle);glutMainLoop();
        glDeleteProgram(pathProgram);glDeleteProgram(displayProgram);glDeleteTextures(2,textures);glDeleteFramebuffers(2,fbos);
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
