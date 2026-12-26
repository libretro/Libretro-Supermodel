/* A fragment of a quad, for quad.frag and, with LOG_DEPTH, quad_log.frag */
#include "scene.inc"
#include "scene_texture.inc"
#include "scene_light.inc"
#define X in
#include "quad_io.inc"
#ifndef LOG_DEPTH
/* quad.vert has the rasterizer give more than what is written here, so that
 * hidden fragments can be dropped before they are shaded */
layout(depth_less) out float gl_FragDepth;
#endif

/* @v: the corners relative to the fragment. How far they move from one
 * fragment to the next, @pixel, is a pixel. */
void FindEdges(vec2 v[4], vec2 pixel)
{
   int i;

   for (i = 0; i < 4; i++)
   {
      vec2 a = v[i] / pixel;
      vec2 e = v[(i + 1) & 3] / pixel - a;
      NearEdge(a.x * e.y - a.y * e.x, vec2(e.y, -e.x));
   }
}

void main()
{
   const float tiny  = 0.00006103515625;     /* the least normal half float */
   vec3 viewVertex   = vec3(0.0);
   vec3 viewNormal   = vec3(0.0);
   vec2 texCoord     = vec2(0.0);
   float fixedShade  = 0.0;
   float oneOverW    = 0.0;
   float sum         = 0.0;
   float depth, stored;
   float u[4];
   vec2 v[4];
#ifdef DIRECTX
   float screen      = 1.0 / q_bary.w;       /* see scene.frag */
#else
   float screen      = gl_FragCoord.w;
#endif
   vec4 a            = q_area * screen;
   vec4 w4           = q_oneOverW;
   bool edge         = q_lodBase.y > 0.5 || q_bary.x <= tiny || q_bary.z <= tiny;
   int i;

   v[0] = q_v01.xy * screen;
   v[1] = q_v01.zw * screen;
   v[2] = q_v23.xy * screen;
   v[3] = q_v23.zw * screen;
   if (view.viewMisc.w > 0.0)
      FindEdges(v, vec2(dFdx(v[0].x), dFdy(v[0].y)));

   if (IsLeftOut(q_colour.a, gl_FragCoord.xy))
      discard;
   if (edge)
   {
      /* the areas vanish along the edges: three corners are enough there */
      for (i = 0; i < 4; i++)
      {
         float bary = abs((i == 0) ? q_bary.x : ((i == 2) ? q_bary.z : q_bary.y));
         u[i] = bary / w4[i];
         if ((i == 1 && !(q_bary.y > 0.0)) || (i == 3 && q_bary.y > 0.0) || bary <= tiny)
            u[i] = 0.0;
      }
   }
   else
   {
      precise float t[4];
      int count = 0;
      for (i = 0; i < 4; i++)
         u[i] = length(v[i]) * sign(w4[i]);
      for (i = 0; i < 4; i++)
      {
         int next = (i + 1) & 3;
         t[i] = (a[i] == 0.0) ? 0.0 : fma(u[i], u[next], -dot(v[i], v[next])) / a[i];
      }
      for (i = 0; i < 4; i++)
      {
         int prev = (i + 3) & 3;
         u[i]   = (t[prev] + t[i]) / u[i];
         count += (t[prev] < -t[i]) ? -1 : 1;
      }
      if (count == 0)
         discard;                            /* outside of the quad */
      for (i = 0; i < 4; i++)
      {
         oneOverW = fma(w4[i], u[i], oneOverW);
         sum     += u[i];
      }
   }
   viewVertex = q_view0.xyz * u[0] + q_view1.xyz * u[1] + q_view2.xyz * u[2] + q_view3.xyz * u[3];
   viewNormal = q_normal0.xyz * u[0] + q_normal1.xyz * u[1] + q_normal2.xyz * u[2] + q_normal3.xyz * u[3];
   texCoord   = vec2(q_normal0.w, q_normal1.w) * u[0] + vec2(q_normal2.w, q_normal3.w) * u[1]
      + q_tex23.xy * u[2] + q_tex23.zw * u[3];
   fixedShade = q_view0.w * u[0] + q_view1.w * u[1] + q_view2.w * u[2] + q_view3.w * u[3];
   if (edge)
   {
      oneOverW = -1.0 / viewVertex.z;        /* the projection's w is -z */
      sum      = 1.0;
   }
   else
   {
      float w = 1.0 / oneOverW;
      viewVertex *= w;
      viewNormal *= w;
      texCoord   *= w;
      fixedShade *= w;
   }
   /* reverse z is near / w: polygons in one plane have to agree on it */
   if (q_oneOverW.x == q_oneOverW.y && q_oneOverW.y == q_oneOverW.z && q_oneOverW.z == q_oneOverW.w)
   {
      viewVertex.z = q_view0.z / q_oneOverW.x;
      depth        = view.projMat[3][2] / -viewVertex.z;
   }
   else
      depth = view.projMat[3][2] * (oneOverW / sum);
   if (depth > 1.00001)
      discard;                               /* before the near plane, where quad.vert does not clip */
   stored       = StoredDepth(depth);
#ifndef LOG_DEPTH
   stored       = min(stored, gl_FragCoord.z);  /* on slivers it is not as exact as the rasterizer */
#endif
   gl_FragDepth = stored;
#ifdef DIRECTX
   ShadeFragment(viewVertex, viewNormal, texCoord, q_colour, fixedShade, q_lodBase.x, gl_FragCoord.xy, oneOverW / sum);
#else
   ShadeFragment(viewVertex, viewNormal, texCoord, q_colour, fixedShade, q_lodBase.x, gl_FragCoord.xy, gl_FragCoord.w);
#endif
}
