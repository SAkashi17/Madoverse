#version 330 core
uniform sampler2D uPosition,uNormal,uDiffuse,uSpecular,uOldPosition,uOldNormal,uOldHistory,uOldMoments;
uniform usampler2D uIds,uOldIds;
uniform mat4 uPreviousVP,uPreviousView;
uniform int uHasHistory,uTemporal,uReference,uResetReason;
uniform ivec2 uSize;
layout(location=0) out vec4 history;
// m1, m2, rejection reason, variance
layout(location=1) out vec4 moments;
float luminance(vec3 v){return dot(v,vec3(.2126,.7152,.0722));}
bool finite4(vec4 x){return !any(isnan(x))&&!any(isinf(x));}
void main(){
 ivec2 p=ivec2(gl_FragCoord.xy);vec4 pos=texelFetch(uPosition,p,0),normal=texelFetch(uNormal,p,0);
 uvec2 ids=texelFetch(uIds,p,0).rg;
 vec3 current=texelFetch(uDiffuse,p,0).rgb;if(uReference!=0)current+=texelFetch(uSpecular,p,0).rgb;
 float reason=0.0;bool valid=uHasHistory!=0&&uTemporal!=0&&(ids.y==0u||uReference!=0)&&pos.w>0.0;
 if(!valid)reason=uHasHistory==0?float(uResetReason):6.0;
 ivec2 oldPixel=p;
 if(valid&&uReference==0){
  vec4 clip=uPreviousVP*vec4(pos.xyz,1);vec2 uv=clip.xy/clip.w*.5+.5;
  if(clip.w<=0.0||any(lessThan(uv,vec2(0)))||any(greaterThanEqual(uv,vec2(1)))){valid=false;reason=1.0;}
  else oldPixel=ivec2(uv*vec2(uSize));
 }
 vec4 oldColor=vec4(0),oldM=vec4(0);
 if(valid){
  uvec2 oldIds=texelFetch(uOldIds,oldPixel,0).rg;
  vec4 oldPos=texelFetch(uOldPosition,oldPixel,0),oldN=texelFetch(uOldNormal,oldPixel,0);
  float predicted=-(uPreviousView*vec4(pos.xyz,1)).z;
  if(any(notEqual(ids,oldIds))){valid=false;reason=2.0;}
  else if(abs(predicted-oldPos.w)>.002+.01*abs(predicted)){valid=false;reason=3.0;}
  else if(dot(normal.xyz,oldN.xyz)<.90){valid=false;reason=4.0;}
  oldColor=texelFetch(uOldHistory,oldPixel,0);oldM=texelFetch(uOldMoments,oldPixel,0);
  if(!finite4(oldColor)||!finite4(oldM)||oldColor.a<1.0){valid=false;reason=6.0;}
 }
 float n=valid?min(oldColor.a+1.0,uReference!=0?16777216.0:32.0):1.0;
 float alpha=1.0/n,y=luminance(current);
 vec3 color=valid?mix(oldColor.rgb,current,alpha):current;
 vec2 m=valid?mix(oldM.rg,vec2(y,y*y),alpha):vec2(y,y*y);
 history=vec4(color,n);moments=vec4(m,reason,max(0.0,m.y-m.x*m.x));
}
