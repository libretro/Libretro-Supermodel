#version 450
#include "scene.inc"
layout(location = 0) in vec4 inVertex;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in float inFixedShade;
layout(location = 4) in vec3 inFaceNormal;
layout(location = 5) in vec4 inColour;
layout(location = 6) in float inTextureNP;
layout(location = 0) out vec4 v_view;     /* w: > 0 is a back face */
layout(location = 1) out vec4 v_normal;   /* w: fixed shade */
layout(location = 2) out vec4 v_colour;
layout(location = 3) out vec4 v_tex;      /* z: LOD base, w: clip space w */

void main()
{
   mat4 modelMat = mat4(
         vec4(draw.model0.x, draw.model1.x, draw.model2.x, 0.0),
         vec4(draw.model0.y, draw.model1.y, draw.model2.y, 0.0),
         vec4(draw.model0.z, draw.model1.z, draw.model2.z, 0.0),
         vec4(draw.model0.w, draw.model1.w, draw.model2.w, 1.0));
   mat3 rot = mat3(modelMat);
   vec3 viewVertex = (modelMat * inVertex).xyz;
   vec4 colour = inColour;
   vec4 pos;
   float back = dot(viewVertex, rot * inFaceNormal);
   if (HAS(BIT_TRANSLATOR))
      colour.rgb *= 16.0;
   colour.a *= draw.params.y;
   v_view   = vec4(viewVertex, back);
   v_normal = vec4((rot / draw.params.x) * inNormal, inFixedShade);
   v_colour = colour;
   pos      = (view.projMat * modelMat) * inVertex;
   v_tex    = vec4(inTexCoord, back * -view.fogParams.w * inTextureNP, pos.w);
   pos.y   *= view.viewMisc.z;
#ifdef METAL
   /* No depth is written by scene.frag, so that a tile GPU can drop hidden
    * fragments before it shades them. The projection puts the near plane's
    * distance in z and nothing else: z / w is the reverse z that StoredDepth()
    * gets, and a layered polygon is as much nearer as it makes it. */
   if (HAS(BIT_LAYERED))
      pos.z *= 1.0 + 1.0 / 512.0;
#endif
   gl_Position = pos;
}
