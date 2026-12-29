#version 450
/* A corner of a part of a polygon of the Namco System 22 or 23. Its left and right end are on the
 * same rows, and the pixels between them have what is between those of both ends. The C side is
 * Namco22/Namco22RenderCore.c. */
#include "scene.inc"
layout(location = 0) in vec4 inVertex;       /* row, x of the left and of the right end there, depth in the picture */
layout(location = 1) in vec3 inNormal;       /* at the left end: 1/z, u/z, v/z */
layout(location = 2) in vec2 inTexCoord;     /* brightness/z, and the right end's 1/z */
layout(location = 3) in float inFixedShade;  /* u/z */
layout(location = 4) in vec3 inFaceNormal;   /* v/z, brightness/z. The texture. */
layout(location = 5) in vec4 inColour;       /* bits, fog, pen */
layout(location = 6) in float inTextureNP;   /* the number of its look */
layout(location = 0) out vec4 v_left;
layout(location = 1) out vec4 v_right;
layout(location = 2) out vec4 v_at;          /* both ends, and place on the screen */
layout(location = 3) flat out vec4 v_look;
layout(location = 4) flat out vec2 v_more;   /* texture, number of the look */

void main()
{
   vec4 place = view.projMat[0];             /* what a column and a line are in clip space, and the first of each */
   float side = inColour.w * 255.0;
   float x    = (side > 127.5) ? inVertex.z : inVertex.y;
   vec4 pos   = vec4(x * place.x + place.z, inVertex.x * place.y + place.w, inVertex.w, 1.0);

   v_left     = vec4(inNormal, inTexCoord.x);
   v_right    = vec4(inTexCoord.y, inFixedShade, inFaceNormal.xy);
   v_at       = vec4(inVertex.y, inVertex.z, x, inVertex.x);
   v_look     = vec4(inColour.xyz * 255.0, (side > 127.5) ? side - 128.0 : side);
   v_more     = vec2(inFaceNormal.z, inTextureNP);
   pos.y     *= view.viewMisc.z;
   gl_Position = pos;
}
