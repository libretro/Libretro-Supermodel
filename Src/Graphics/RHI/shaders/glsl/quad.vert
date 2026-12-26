#version 450
#include "scene.inc"
#define X out
#include "quad_io.inc"
/* Draws a quad as the surface its four corners span, not as two flat
 * triangles. There is no vertex input: each corner reads all four. The index is
 * four times the quad, from draw.bits.w on, and the corner (RHI_QUAD_INDICES). */
layout(std430, set = 0, binding = 2) readonly buffer Vertices { float data[]; } vertices;
#define VERTEX_FLOATS 15

vec3 Read3(int at)
{
   return vec3(vertices.data[at], vertices.data[at + 1], vertices.data[at + 2]);
}

/* a * b - c * d without cancellation (Kahan) */
float DifferenceOfProducts(float a, float b, float c, float d)
{
   precise float cd  = c * d;
   precise float err = fma(-c, d, cd);
   precise float dop = fma(a, b, -cd);
   return dop + err;
}

/* What the rasterizer gets as the reverse z of a corner: such that it has more
 * than quad.frag's at every fragment, and by as little as possible. Between
 * the surface through four corners and the two triangles there is at most the
 * distance of a triangle to the fourth corner, and never more than between the
 * corners. @z: theirs. @areas: twice those of the triangles 012, 023, 013, 123. */
float DepthBound(vec4 z, vec4 areas, int corner)
{
   float most  = max(max(z.x, z.y), max(z.z, z.w));
   float least = min(min(z.x, z.y), min(z.z, z.w));
   float apart = abs(areas.w * z.x - areas.y * z.y + areas.z * z.z - areas.x * z.w)
      / max(min(abs(areas.x), abs(areas.y)), 1e-30);
   float more  = min(apart, most - least) + most * (1.0 / 16384.0);

   /* A corner behind the near plane, or a surface that reaches out of its corners
    * as the outline is not convex: the nearest there is, for all of it */
   if (!(least > 0.0 && (most + more) * (1.0 + 1.0 / 512.0) < 1.0) || areas.x * areas.y < 0.0 || areas.z * areas.w < 0.0)
      return 1.0;
   return (z[corner] + more) * (HAS(BIT_LAYERED) ? 1.0 + 1.0 / 512.0 : 1.0);
}

void main()
{
   int first  = (int(draw.bits.w) + (gl_VertexIndex >> 2)) * (4 * VERTEX_FLOATS);
   int ii     = gl_VertexIndex & 3;
   mat4 modelMat = mat4(
         vec4(draw.model0.x, draw.model1.x, draw.model2.x, 0.0),
         vec4(draw.model0.y, draw.model1.y, draw.model2.y, 0.0),
         vec4(draw.model0.z, draw.model1.z, draw.model2.z, 0.0),
         vec4(draw.model0.w, draw.model1.w, draw.model2.w, 1.0));
   mat3 rot   = mat3(modelMat);
   mat4 mvp   = view.projMat * modelMat;
   vec4 pos[4];
   vec4 viewVertex[4];
   vec3 normal[4];
   vec2 tex[4];
   vec2 v[4];
   vec4 oneOverW;
   vec4 colour;
   float back;
   vec4 areas;
   bool triangle;
   int i, j;

   for (i = 0; i < 4; i++)
   {
      int at         = first + i * VERTEX_FLOATS;
      vec4 p         = vec4(Read3(at), 1.0);
      vec3 viewPos   = (modelMat * p).xyz;
      float w;
      if (i == 0)
         back = dot(viewPos, rot * Read3(at + 10));
      pos[i]         = mvp * p;
      w              = 1.0 / pos[i].w;
      oneOverW[i]    = w;
      viewVertex[i]  = vec4(viewPos * w, vertices.data[at + 9] * w);
      normal[i]      = (rot / draw.params.x) * Read3(at + 4) * w;
      tex[i]         = vec2(vertices.data[at + 7], vertices.data[at + 8]) * w;
      v[i]           = pos[i].xy * w;
   }
   colour = unpackUnorm4x8(floatBitsToUint(vertices.data[first + 13]));
   if (HAS(BIT_TRANSLATOR))
      colour.rgb *= 16.0;
   colour.a  *= draw.params.y;
   q_colour   = colour;
   q_oneOverW = oneOverW;
   q_tex23    = vec4(tex[2], tex[3]);
   q_view0    = viewVertex[0];
   q_view1    = viewVertex[1];
   q_view2    = viewVertex[2];
   q_view3    = viewVertex[3];
   q_normal0  = vec4(normal[0], tex[0].x);
   q_normal1  = vec4(normal[1], tex[0].y);
   q_normal2  = vec4(normal[2], tex[1].x);
   q_normal3  = vec4(normal[3], tex[1].y);

   /* A triangle has corner 2 twice. The surface is not defined there: it is drawn
    * by its plain barycentric coordinates, and the second triangle is empty. */
   triangle = pos[3].x == pos[2].x && pos[3].y == pos[2].y && pos[3].w == pos[2].w;
   q_lodBase = vec2(back * -view.fogParams.w * vertices.data[first + 14], triangle ? 1.0 : 0.0);
   q_v01    = vec4(v[0] * pos[ii].w - pos[ii].xy, v[1] * pos[ii].w - pos[ii].xy);
   q_v23    = vec4(v[2] * pos[ii].w - pos[ii].xy, v[3] * pos[ii].w - pos[ii].xy);
   q_area   = vec4(0.0);
   q_bary   = vec4((ii == 0) ? 1.0 : 0.0, (ii == 1) ? 1.0 : ((ii == 3) ? -1.0 : 0.0), (ii == 2) ? 1.0 : 0.0,
         pos[ii].w);
   areas    = vec4(0.0);
   if (!triangle)
   {
      precise float cross[16];
      vec4 area;
      for (i = 0; i < 4; i++)
      {
         cross[i * 4 + i] = 0.0;
         for (j = i + 1; j < 4; j++)
         {
            cross[i * 4 + j] = DifferenceOfProducts(pos[i].x, pos[j].y, pos[j].x, pos[i].y) / (pos[i].w * pos[j].w);
            cross[j * 4 + i] = -cross[i * 4 + j];
         }
      }
      for (j = 0; j < 4; j++)
      {
         int next = (j + 1) % 4;
         area[j]  = cross[j * 4 + next] + cross[next * 4 + ii] + cross[ii * 4 + j];
      }
      q_area = area * pos[ii].w;
      areas = vec4(cross[1] + cross[6] + cross[8], cross[2] + cross[11] + cross[12],
            cross[1] + cross[7] + cross[12], cross[6] + cross[11] + cross[13]);
   }
   /* back faces become a point */
   if (back > 0.0)
      gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
   else
      gl_Position = vec4(pos[ii].x, pos[ii].y * view.viewMisc.z, DepthBound(oneOverW * view.projMat[3][2], areas, ii) * pos[ii].w,
            pos[ii].w);
}
