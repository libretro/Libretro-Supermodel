#version 450
#include "post.inc"
/* Crosshairs and the timing overlay: rect is scale and offset to clip space */
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) in vec4 inColour;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_colour;

void main()
{
   v_uv        = inTexCoord;
   v_colour    = inColour;
   gl_Position = vec4(inPosition * post.rect.xy + post.rect.zw, 0.0, 1.0);
}
