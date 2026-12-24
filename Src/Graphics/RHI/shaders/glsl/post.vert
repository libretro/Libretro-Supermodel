#version 450
#include "post.inc"
layout(location = 0) out vec2 v_uv;

/* a triangle strip of four vertices */
void main()
{
   bool right = (gl_VertexIndex & 2) != 0;
   bool top   = (gl_VertexIndex & 1) != 0;
   v_uv        = vec2(right ? post.uv.z : post.uv.x, top ? post.uv.w : post.uv.y);
   gl_Position = vec4(right ? post.rect.z : post.rect.x, top ? post.rect.w : post.rect.y, 0.0, 1.0);
}
