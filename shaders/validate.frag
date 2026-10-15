#version 330 core
uniform sampler2D uDiffuse;
out vec4 ignored;
void main(){if(texelFetch(uDiffuse,ivec2(gl_FragCoord.xy),0).a<=0.0)discard;ignored=vec4(1);}
