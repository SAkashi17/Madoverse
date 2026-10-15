#version 330 core
uniform sampler2D uColor,uPosition,uNormal,uMoments;
uniform usampler2D uIds;
uniform ivec2 uSize;
uniform int uStep;
layout(location=0) out vec4 filtered;
void main(){
 ivec2 p=ivec2(gl_FragCoord.xy);vec4 center=texelFetch(uColor,p,0),pos=texelFetch(uPosition,p,0);
 uvec2 id=texelFetch(uIds,p,0).rg;vec3 normal=texelFetch(uNormal,p,0).xyz;
 if(id.y!=0u||pos.w<=0.0){filtered=center;return;}
 float variance=max(texelFetch(uMoments,p,0).a/max(center.a,1.0),.0001),lum=dot(center.rgb,vec3(.2126,.7152,.0722));
 vec3 sum=vec3(0);float weightSum=0.0;
 const float kernel[5]=float[5](1.0,4.0,6.0,4.0,1.0);
 for(int y=-2;y<=2;y++)for(int x=-2;x<=2;x++){
  ivec2 q=p+ivec2(x,y)*uStep;if(any(lessThan(q,ivec2(0)))||any(greaterThanEqual(q,uSize)))continue;
  if(any(notEqual(id,texelFetch(uIds,q,0).rg)))continue;
  vec4 qpos=texelFetch(uPosition,q,0);vec3 qnormal=texelFetch(uNormal,q,0).xyz;
  vec3 c=texelFetch(uColor,q,0).rgb;float l=dot(c,vec3(.2126,.7152,.0722));
  float n=pow(max(0.0,dot(normal,qnormal)),64.0);
  // Plane distance preserves oblique planar surfaces while stopping across geometry edges.
  float plane=abs(dot(qpos.xyz-pos.xyz,normal));
  float z=exp(-plane/(.001+.002*pos.w));
  float varianceQ=max(texelFetch(uMoments,q,0).a/max(texelFetch(uColor,q,0).a,1.0),.0001);
  float w=kernel[x+2]*kernel[y+2]*n*z*exp(-abs(l-lum)/(2.0*sqrt(variance+varianceQ)+.01));
  sum+=w*c;weightSum+=w;
 }
 filtered=vec4(sum/max(weightSum,1e-10),center.a);
}
