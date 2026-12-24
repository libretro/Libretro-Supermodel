#version 450
#include "scene.inc"
#include "scene_texture.inc"
#include "scene_light.inc"
layout(location = 0) in vec4 v_view;
layout(location = 1) in vec4 v_normal;
layout(location = 2) in vec4 v_colour;
layout(location = 3) in vec4 v_tex;

void main()
{
#ifdef DIRECTX
   /* the last component of SV_Position is w, or its reciprocal, depending on who
    * runs the bytecode */
   float w = 1.0 / v_tex.w;
#else
   float w = gl_FragCoord.w;
#endif
   if (v_view.w > 0.0)
      discard;                            /* back faces */
   gl_FragDepth = StoredDepth(view.projMat[3][2] * w);
   ShadeFragment(v_view.xyz, v_normal.xyz, v_tex.xy, v_colour, v_normal.w, v_tex.z, gl_FragCoord.xy, w);
}
