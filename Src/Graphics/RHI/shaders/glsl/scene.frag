#version 450
#include "scene.inc"
#include "scene_texture.inc"
#include "scene_light.inc"
layout(location = 0) in vec4 v_view;
layout(location = 1) in vec4 v_normal;
layout(location = 2) in vec4 v_colour;
layout(location = 3) in vec4 v_tex;
layout(location = 4) in vec3 v_edge;

void main()
{
#if defined(DIRECTX) || defined(METAL)
   /* the last component of SV_Position is w, or its reciprocal, depending on who
    * runs the bytecode */
   float w = 1.0 / v_tex.w;
#else
   float w = gl_FragCoord.w;
#endif
   vec3 at = v_edge * w;
   vec3 dx = dFdx(at);
   vec3 dy = dFdy(at);

   if (view.viewMisc.w > 0.0)
   {
      NearEdge(at.x, vec2(dx.x, dy.x));
      NearEdge(at.y, vec2(dx.y, dy.y));
      NearEdge(at.z, vec2(dx.z, dy.z));
   }
   if (v_view.w > 0.0)
      discard;                            /* back faces */
#ifndef METAL
   /* (Metal: the rasterizer's own depth is this number, see scene.vert) */
   gl_FragDepth = StoredDepth(view.projMat[3][2] * w);
#endif
   ShadeFragment(v_view.xyz, v_normal.xyz, v_tex.xy, v_colour, v_normal.w, v_tex.z, gl_FragCoord.xy, w);
}
