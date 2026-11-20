#version 450
layout(set=0,binding=0,std140) uniform VP { vec4 c[512]; vec4 scale; vec4 offset; } vp;
layout(location=0) flat out vec4 mark;
void main() {
    vec2 xy=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2);
    gl_Position=vec4((xy*vp.c[19].xy+vp.offset.xy)*vp.scale.xy,vp.c[23].x,1);
    mark=vp.c[101];
}
