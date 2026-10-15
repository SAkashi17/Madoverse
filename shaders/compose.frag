#version 330 core
uniform sampler2D uDiffuse,uSpecular,uHistory,uMoments,uNormal,uPosition;
uniform usampler2D uIds;
uniform ivec2 uInternalSize,uOutputSize;
uniform int uReference,uToneMap,uDiagnostic,uCalibration;
layout(location=0) out vec4 outputColor;
vec3 srgb(vec3 x){return mix(12.92*x,1.055*pow(max(x,vec3(0)),vec3(1.0/2.4))-.055,greaterThan(x,vec3(.0031308)));}
void main(){
 vec2 uv=gl_FragCoord.xy/vec2(uOutputSize);ivec2 p=clamp(ivec2(uv*vec2(uInternalSize)),ivec2(0),uInternalSize-1);
 vec3 color=texelFetch(uDiffuse,p,0).rgb;if(uReference==0)color+=texelFetch(uSpecular,p,0).rgb;
 if(uToneMap==0){outputColor=vec4(color,0);return;}
 if(uDiagnostic==1){float n=texelFetch(uHistory,p,0).a;color=vec3(n/32.0,0.0,1.0-n/32.0);}
 if(uDiagnostic==2){int reason=int(texelFetch(uMoments,p,0).b);const vec3 colors[7]=vec3[7](vec3(0,.7,0),vec3(1,0,0),vec3(1,.5,0),vec3(0,0,1),vec3(1,0,1),vec3(.4),vec3(0,1,1));color=colors[clamp(reason,0,6)];}
 if(uDiagnostic==3)color=texelFetch(uNormal,p,0).xyz*.5+.5;
 if(uDiagnostic==4)color=vec3(1.0-exp(-texelFetch(uPosition,p,0).a));
 if(uDiagnostic==5){float v=sqrt(texelFetch(uMoments,p,0).a);color=vec3(v/(1.0+v));}
 if(uDiagnostic==0)color=srgb(max(color,vec3(0))/(1.0+max(color,vec3(0))));
 if(uCalibration!=0&&(gl_FragCoord.x<1.0||gl_FragCoord.y<1.0||gl_FragCoord.x>float(uOutputSize.x)-1.0||gl_FragCoord.y>float(uOutputSize.y)-1.0))color=vec3(1.0,.8,.1);
 outputColor=vec4(color,1);
}
