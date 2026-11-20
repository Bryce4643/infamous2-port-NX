#version 450
layout(set=0,binding=1,std140) uniform FP { vec4 adjustment; } fp;
layout(location=0) flat in vec4 mark;
void main(){ gl_FragDepth=0.7*gl_FragCoord.z+fp.adjustment.x+0.01*mark.x; }
