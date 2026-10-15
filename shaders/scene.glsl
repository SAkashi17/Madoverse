// Shared analytic intersection and BSDF definitions. All world distances are metres.
const float PI=3.14159265358979323846;
const float EPS=0.00002;
struct Hit{float t;vec3 p;vec3 n;vec3 color;int id;int material;float roughness;};
Hit emptyHit(){return Hit(1e20,vec3(0),vec3(0),vec3(0),0,0,0.0);}
void acceptHit(inout Hit h,float t,vec3 ro,vec3 rd,vec3 n,vec3 color,int id,int mat,float roughness){
 if(t>EPS&&t<h.t){h=Hit(t,ro+t*rd,n,color,id,mat,roughness);}
}
void sphere(inout Hit h,vec3 ro,vec3 rd,vec3 c,float r,vec3 color,int id,int mat,float roughness){
 vec3 q=ro-c;float b=dot(q,rd),d=b*b-dot(q,q)+r*r;if(d<0.0)return;
 float s=sqrt(d),t=-b-s;if(t<=EPS)t=-b+s;
 acceptHit(h,t,ro,rd,normalize(ro+t*rd-c),color,id,mat,roughness);
}
void box(inout Hit h,vec3 ro,vec3 rd,vec3 lo,vec3 hi,vec3 color,int id,int mat){
 vec3 inv=1.0/mix(rd,vec3(1e-12),lessThan(abs(rd),vec3(1e-12)));
 vec3 a=(lo-ro)*inv,b=(hi-ro)*inv,mn=min(a,b),mx=max(a,b);
 float nearT=max(max(mn.x,mn.y),mn.z),farT=min(min(mx.x,mx.y),mx.z);
 if(nearT>farT||farT<=EPS)return;float t=nearT>EPS?nearT:farT;
 vec3 p=ro+t*rd,n=vec3(0);vec3 d=min(abs(p-lo),abs(p-hi));
 if(d.x<=d.y&&d.x<=d.z)n.x=p.x<(lo.x+hi.x)*0.5?-1.0:1.0;
 else if(d.y<=d.z)n.y=p.y<(lo.y+hi.y)*0.5?-1.0:1.0;else n.z=p.z<(lo.z+hi.z)*0.5?-1.0:1.0;
 acceptHit(h,t,ro,rd,n,color,id,mat,0.0);
}
void quad(inout Hit h,vec3 ro,vec3 rd,vec3 origin,vec3 u,vec3 v,vec3 n,vec3 color,int id,int mat){
 float den=dot(rd,n);if(abs(den)<1e-8)return;float t=dot(origin-ro,n)/den;
 vec3 d=ro+t*rd-origin;float a=dot(d,u)/dot(u,u),b=dot(d,v)/dot(v,v);
 if(a>=0.0&&a<=1.0&&b>=0.0&&b<=1.0)acceptHit(h,t,ro,rd,n,color,id,mat,0.0);
}
const vec3 LIGHT_ORIGIN=vec3(-0.22,0.445,-0.92);
const vec3 LIGHT_U=vec3(0.44,0,0),LIGHT_V=vec3(0,0,0.55);
const vec3 LIGHT_N=vec3(0,-1,0),LIGHT_LE=vec3(9.0,8.4,7.5);
Hit intersectScene(vec3 ro,vec3 rd,int scene){
 Hit h=emptyHit();
 float floorY=(scene==0||scene==3)?-.15:-.4;
 quad(h,ro,rd,vec3(-.75,floorY,-1.2),vec3(1.5,0,0),vec3(0,0,1.6),vec3(0,1,0),vec3(.72),1,0);
 quad(h,ro,rd,vec3(-.75,.5,-1.2),vec3(1.5,0,0),vec3(0,0,1.6),vec3(0,-1,0),vec3(.72),2,0);
 quad(h,ro,rd,vec3(-.75,-.4,-1.2),vec3(0,.9,0),vec3(0,0,1.6),vec3(1,0,0),vec3(.65,.12,.09),3,0);
 quad(h,ro,rd,vec3(.75,-.4,-1.2),vec3(0,.9,0),vec3(0,0,1.6),vec3(-1,0,0),vec3(.12,.48,.18),4,0);
 quad(h,ro,rd,vec3(-.75,-.4,-1.2),vec3(1.5,0,0),vec3(0,.9,0),vec3(0,0,1),vec3(.68),5,0);
 quad(h,ro,rd,LIGHT_ORIGIN,LIGHT_U,LIGHT_V,LIGHT_N,LIGHT_LE,40,3);
 if(scene==1){
  sphere(h,ro,rd,vec3(.11,-.18,-.52),.21,vec3(.94),11,1,0.0);
  quad(h,ro,rd,vec3(-.65,-.39,-.9),vec3(.6,0,0),vec3(0,.75,0),vec3(0,0,1),vec3(.95),31,1);
  box(h,ro,rd,vec3(-.43,-.4,-.31),vec3(-.36,.17,-.24),vec3(.04,.15,.9),20,0);
  box(h,ro,rd,vec3(.38,-.4,-.8),vec3(.45,.18,-.73),vec3(.9,.08,.05),21,0);
 }else if(scene==2){
  box(h,ro,rd,vec3(-.13,-.4,-.35),vec3(.13,.17,-.24),vec3(.75,.5,.12),20,0);
  for(int i=0;i<9;i++){float x=-.5+float(i)*.12;box(h,ro,rd,vec3(x,-.39,-1.05),vec3(x+.012,.3,-1.03),vec3(.08,.15,.7),50+i,0);}
 }else if(scene==3){
  // World-space 8 mm bars span front/side/floor viewports without per-screen copies.
  box(h,ro,rd,vec3(-.55,-.004,-.025),vec3(.55,.004,-.015),vec3(.95,.08,.04),70,0);
  box(h,ro,rd,vec3(-.004,-.14,-.025),vec3(.004,.30,-.015),vec3(.04,.85,.12),71,0);
  box(h,ro,rd,vec3(-.004,-.124,-.18),vec3(.004,-.116,.30),vec3(.05,.18,.95),72,0);
 }else{
  sphere(h,ro,rd,vec3(-.13,-.075,-.50),.075,vec3(.18,.42,.85),10,0,0.0);
  sphere(h,ro,rd,vec3(.055,-.055,-.62),.095,vec3(.94),11,1,0.0);
  sphere(h,ro,rd,vec3(.22,-.09,-.80),.06,vec3(.86,.55,.19),12,2,.24);
  box(h,ro,rd,vec3(-.25,-.15,-.90),vec3(-.17,-.005,-.77),vec3(.72,.49,.18),20,0);
 }
 return h;
}
uint state;
uint hash(uint x){x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return x;}
float random01(){state=hash(state+0x9e3779b9u);return (float(state>>8)+.5)/16777216.0;}
vec3 basisSample(vec3 n,vec3 local){vec3 t=normalize(cross(abs(n.y)<.99?vec3(0,1,0):vec3(1,0,0),n));return t*local.x+cross(n,t)*local.y+n*local.z;}
vec3 cosineSample(vec3 n){float u=random01(),phi=2.0*PI*random01();return basisSample(n,vec3(sqrt(u)*cos(phi),sqrt(u)*sin(phi),sqrt(1.0-u)));}
vec3 fresnel(vec3 f0,float cosTheta){return f0+(1.0-f0)*pow(1.0-clamp(cosTheta,0.0,1.0),5.0);}
float ggxD(float nh,float a){float a2=a*a,q=nh*nh*(a2-1.0)+1.0;return a2/(PI*q*q);}
float smithG1(float nv,float a){return 2.0*nv/(nv+sqrt(a*a+(1.0-a*a)*nv*nv));}
vec3 bsdf(Hit h,vec3 v,vec3 l){
 float nv=max(dot(h.n,v),0.0),nl=max(dot(h.n,l),0.0);if(nv<=0.0||nl<=0.0)return vec3(0);
 if(h.material==0)return h.color/PI;
 if(h.material!=2)return vec3(0);
 vec3 halfV=normalize(v+l);float a=max(.02,h.roughness*h.roughness);
 return fresnel(h.color,max(dot(v,halfV),0.0))*ggxD(max(dot(h.n,halfV),0.0),a)*smithG1(nv,a)*smithG1(nl,a)/(4.0*nv*nl);
}
vec3 offsetRay(Hit h,vec3 dir){return h.p+h.n*(dot(h.n,dir)>0.0?1.0:-1.0)*EPS*max(1.0,length(h.p));}
vec3 sampleBsdf(Hit h,vec3 v,out vec3 weight){
 if(h.material==0){weight=h.color;return cosineSample(h.n);}
 if(h.material==1){vec3 l=reflect(-v,h.n);weight=fresnel(h.color,max(dot(v,h.n),0.0));return l;}
 float a=max(.02,h.roughness*h.roughness),u=random01(),phi=2.0*PI*random01();
 float cosH=sqrt((1.0-u)/(1.0+(a*a-1.0)*u)),sinH=sqrt(max(0.0,1.0-cosH*cosH));
 vec3 halfV=basisSample(h.n,vec3(sinH*cos(phi),sinH*sin(phi),cosH));
 vec3 l=reflect(-v,halfV);float vh=dot(v,halfV),nl=dot(h.n,l);
 float pdf=vh>0.0?ggxD(cosH,a)*cosH/(4.0*vh):0.0;
 weight=pdf>0.0&&nl>0.0?bsdf(h,v,l)*nl/pdf:vec3(0);return l;
}
vec3 directLight(Hit h,vec3 v,int scene){
 vec3 lp=LIGHT_ORIGIN+random01()*LIGHT_U+random01()*LIGHT_V;
 vec3 d=lp-h.p;float d2=dot(d,d);vec3 l=d*inversesqrt(d2);
 float ns=max(dot(h.n,l),0.0),lc=max(dot(LIGHT_N,-l),0.0);if(ns<=0.0||lc<=0.0)return vec3(0);
 Hit shadow=intersectScene(offsetRay(h,l),l,scene);
 if(shadow.id!=40)return vec3(0);
 // Uniform area density: p_A=1/area, p_omega=d^2/(area*cos(light)).
 float area=length(cross(LIGHT_U,LIGHT_V));return bsdf(h,v,l)*LIGHT_LE*ns*lc*area/d2;
}
bool finite3(vec3 x){return !any(isnan(x))&&!any(isinf(x));}
