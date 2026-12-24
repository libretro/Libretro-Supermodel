#version 450
#include "scene.inc"
#include "scene_texture.inc"
#include "scene_light.inc"
#define X in
#include "quad_io.inc"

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
   vec4 a            = q_area;
   vec4 w4           = q_oneOverW;
   bool edge         = q_bary.w > 0.5 || q_bary.x <= tiny || q_bary.z <= tiny;
   int i;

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
      v[0] = q_v01.xy;
      v[1] = q_v01.zw;
      v[2] = q_v23.xy;
      v[3] = q_v23.zw;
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
   stored       = StoredDepth(depth);
   gl_FragDepth = stored;
#ifdef DIRECTX
   ShadeFragment(viewVertex, viewNormal, texCoord, q_colour, fixedShade, q_lodBase, gl_FragCoord.xy, oneOverW / sum);
#else
   ShadeFragment(viewVertex, viewNormal, texCoord, q_colour, fixedShade, q_lodBase, gl_FragCoord.xy, gl_FragCoord.w);
#endif
}
