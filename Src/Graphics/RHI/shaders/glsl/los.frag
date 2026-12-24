#version 450
#include "post.inc"
/* Depth and stencil at a.xy, for the APIs that cannot copy one pixel of them */
layout(set = 0, binding = 1) uniform sampler2D depthTex;
layout(set = 0, binding = 2) uniform usampler2D stencilTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out uvec4 value;

void main()
{
   ivec2 at = ivec2(post.a.xy);
   value = uvec4(floatBitsToUint(texelFetch(depthTex, at, 0).r), texelFetch(stencilTex, at, 0).g, 0u, 0u);
}
