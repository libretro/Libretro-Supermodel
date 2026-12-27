#version 450
/* A corner of a polygon of the Model 2. The C side is Model2/Model2Render.c. */
#include "scene.inc"
layout(location = 0) in vec4 inVertex;    /* on the screen, times the distance, which is z. w: the depth in the picture */
layout(location = 1) in vec3 inNormal;    /* the viewport: left, top, right */
layout(location = 2) in vec2 inTexCoord;  /* texels */
layout(location = 3) in float inFixedShade;  /* bottom */
layout(location = 4) in vec3 inFaceNormal;   /* the first, third and fourth word of the texture header */
layout(location = 5) in vec4 inColour;    /* the brightness, and the lower half of the second word */
layout(location = 6) in float inTextureNP;   /* LOD */
layout(location = 0) out vec4 v_at;       /* texel, and place on the screen times the distance */
layout(location = 1) out float v_distance;
layout(location = 2) flat out vec4 v_clip;
layout(location = 3) flat out vec4 v_header;
layout(location = 4) flat out vec2 v_light;  /* brightness and LOD */

void main()
{
   float w    = inVertex.z;
   vec4 place = view.projMat[0];          /* what a column and a line are in clip space, and the first of each */
   vec4 pos   = vec4(inVertex.x * place.x + w * place.z, inVertex.y * place.y + w * place.w, inVertex.w * w, w);

   v_at       = vec4(inTexCoord, inVertex.xy);
   v_distance = w;
   v_clip     = vec4(inNormal, inFixedShade);
   v_header   = vec4(inFaceNormal.x, inColour.y * 255.0, inFaceNormal.yz);
   v_light    = vec2(inColour.x * 255.0, inTextureNP);
   pos.y     *= view.viewMisc.z;
   gl_Position = pos;
}
