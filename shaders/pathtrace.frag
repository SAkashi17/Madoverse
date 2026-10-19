#version 330 core
// #include scene.glsl inserted by the resource loader.
#include "scene.glsl"
uniform vec3 uEye,uA,uB,uC;
uniform float uSceneDepthOffsetM;
uniform mat4 uView;
uniform ivec2 uSize;
uniform uint uSeed,uFrame,uSurface;
uniform int uScene,uSamples,uMaxInteractions,uPreview;
#ifdef SPECULAR_ONLY
vec4 positionDepth,normalRoughness,noisyDiffuse;uvec2 objectMaterial;
layout(location=0) out vec4 noisySpecular;
#else
layout(location=0) out vec4 positionDepth;
layout(location=1) out vec4 normalRoughness;
layout(location=2) out uvec2 objectMaterial;
layout(location=3) out vec4 noisyDiffuse;
#ifdef FOUR_MRT
vec4 noisySpecular;
#else
layout(location=4) out vec4 noisySpecular;
#endif
#endif
void main(){
 ivec2 pixel=ivec2(gl_FragCoord.xy);vec2 uv=gl_FragCoord.xy/vec2(uSize);
 vec3 ray=normalize(uA+uv.x*(uB-uA)+uv.y*(uC-uA)-uEye);
 // Trace in scene-local coordinates so geometry, lights and secondary rays
 // receive the same translation. Projection and G-buffer positions stay in W.
 vec3 sceneOffset=vec3(0,0,-uSceneDepthOffsetM),eyeLocal=uEye-sceneOffset;
 Hit primary=intersectScene(eyeLocal,ray,uScene);
 vec3 worldPosition=primary.id==0?vec3(0):primary.p+sceneOffset;
 positionDepth=vec4(worldPosition,primary.id==0?0.0:-(uView*vec4(worldPosition,1)).z);
 normalRoughness=vec4(primary.n,primary.roughness);objectMaterial=uvec2(primary.id,primary.material);
 vec3 result=vec3(0);float bad=0.0;
 if(uPreview!=0){
  if(primary.id!=0){
   vec3 p=primary.p,n=abs(primary.n);vec2 coordinates=n.y>.5?p.xz:n.x>.5?p.zy:p.xy;
   vec2 cell=fract(coordinates*10.0),edge=min(cell,1.0-cell);
   vec2 footprint=max(fwidth(coordinates*10.0),vec2(1e-5));
   vec2 lines=1.0-smoothstep(vec2(.02)-.5*footprint,vec2(.02)+.5*footprint,edge);
   float grid=max(lines.x,lines.y);
   result=primary.id>=70?primary.color:mix(primary.color*.55,vec3(.9),grid);
  }
 }else for(int sampleIndex=0;sampleIndex<64;sampleIndex++){
  if(sampleIndex>=uSamples)break;
  state=hash(uSeed^hash(uSurface)^hash(uint(pixel.x)+uint(pixel.y)*uint(uSize.x))^hash(uFrame)^hash(uint(sampleIndex)));
  vec3 ro=eyeLocal,rd=ray,throughput=vec3(1),radiance=vec3(0);bool previousDelta=true;
  for(int bounce=0;bounce<12;bounce++){
   if(bounce>=uMaxInteractions)break;
   Hit h=bounce==0?primary:intersectScene(ro,rd,uScene);if(h.id==0)break;
   if(h.material==3){
    // NEE handles continuous BSDF connections. Only camera/delta light hits add emission.
    if(previousDelta&&dot(h.n,-rd)>0.0)radiance+=throughput*h.color;break;
   }
   vec3 v=-rd;
   if(h.material!=1&&bounce+1<uMaxInteractions)radiance+=throughput*directLight(h,v,uScene);
   vec3 weight;rd=sampleBsdf(h,v,weight);throughput*=weight;
   previousDelta=h.material==1;ro=offsetRay(h,rd);
   if(!finite3(throughput)||!finite3(radiance)){bad+=1.0;break;}
   if(max(max(throughput.r,throughput.g),throughput.b)<=0.0)break;
  }
  if(finite3(radiance))result+=radiance;else bad+=1.0;
 }
 if(uPreview==0)result/=float(uSamples);
 noisyDiffuse=vec4(primary.material==0?result:vec3(0),bad);
 noisySpecular=vec4(primary.material!=0?result:vec3(0),bad);
}
