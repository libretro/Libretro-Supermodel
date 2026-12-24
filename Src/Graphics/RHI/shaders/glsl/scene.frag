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
   if (v_view.w > 0.0)
      discard;                            /* back faces */
   gl_FragDepth = StoredDepth(view.projMat[3][2] * gl_FragCoord.w);
   ShadeFragment(v_view.xyz, v_normal.xyz, v_tex.xy, v_colour, v_normal.w, v_tex.z, gl_FragCoord.xy, gl_FragCoord.w);
}
