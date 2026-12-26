#version 450
#include "post.inc"
/* The scene over what is below it. Translucent pixels are on half of a
 * checkerboard, and their alpha says which they are (scene_light.inc). The four
 * neighbours of one are on the other half:
 *   - it goes over their average, which is what is behind it,
 *   - but if some are translucent too the other pattern overlaps, and the two
 *     are mixed: opaque.
 *   - What is not translucent and has two or more translucent neighbours is
 *     behind them. With only one it is beside them.
 * With anti-aliased edges a polygon covers a pixel that its edge crosses as far
 * as it reaches into it, as with the Real3D: its own pixels let their neighbour
 * through, and it reaches into those that are not its own. There is none of that
 * next to what is translucent, or at the borders.
 * The scene is stored bottom row first; a.xy is the last row and column, a.z is
 * > 0 with anti-aliased edges. */
layout(set = 0, binding = 1) uniform sampler2D tex0;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragColour;

/* What is not translucent, premultiplied */
vec4 Solid(vec4 c)
{
   float a = c.a * 255.0 - 128.0;

   if (post.a.z > 0.0)
      a = (a > 63.5) ? 1.0 : a / 63.0;
   else
      a = a / 127.0;
   a = (c.a < 0.5) ? 1.0 : a;
   return vec4(c.rgb * a, a);
}

ivec2 Neighbour(int i)
{
   return ivec2((i == 0) ? -1 : ((i == 1) ? 1 : 0), (i == 2) ? -1 : ((i == 3) ? 1 : 0));
}

/* The neighbour an edge is towards, and in z how far that is in 32nds */
ivec3 Edge(float alpha)
{
   int code = int(alpha * 255.0 + 0.5) - 192;
   int side = ((code & 16) != 0) ? 1 : -1;
   int away = (code & 15) * 2 + 1;

   if (code < 0)
      return ivec3(0, 0, away);
   return ((code & 32) != 0) ? ivec3(side, 0, away) : ivec3(0, side, away);
}

void main()
{
   ivec2 last  = ivec2(int(post.a.y), int(post.a.x));
   ivec2 at    = ivec2(int(gl_FragCoord.x), last.y - int(gl_FragCoord.y));
   vec4 centre = texelFetch(tex0, at, 0);
   vec4 there  = vec4(0.0);      /* the sum of the translucent neighbours, */
   vec4 behind = vec4(0.0);      /* and that of the others, premultiplied */
   vec4 front  = vec4(0.0);
   float num   = 0.0;
   vec4 next[4];
   int i;

   for (i = 0; i < 4; i++)
   {
      ivec2 to = at + Neighbour(i);

      /* at the borders there is the one opposite, which is on the same half */
      to.x    = (to.x < 0) ? 1 : ((to.x > last.x) ? last.x - 1 : to.x);
      to.y    = (to.y < 0) ? 1 : ((to.y > last.y) ? last.y - 1 : to.y);
      next[i] = texelFetch(tex0, to, 0);
      if (next[i].a < 0.496)
      {
         there += vec4(next[i].rgb, next[i].a * (255.0 / 127.0));
         num   += 1.0;
      }
      else
         behind += Solid(next[i]);
   }
   if (num > 0.0)
      front = there / num;
   if (centre.a < 0.496)
   {
      centre.a *= 255.0 / 127.0;
      if (num > 0.0)
      {
         front  = vec4(mix(front.rgb, centre.rgb, (centre.a + (1.0 - front.a)) / 2.0), 1.0);
         behind = vec4(0.0);
      }
      else
         front = centre;
      behind *= 0.25;
   }
   else
   {
      behind = Solid(centre);
      if (num < 1.5)
         front = vec4(0.0);
      if (post.a.z > 0.0 && num < 0.5 && at.x > 0 && at.y > 0 && at.x < last.x && at.y < last.y)
      {
         /* the pixels on the diagonals are on the same half */
         float least = min(min(texelFetch(tex0, at + ivec2(-1, -1), 0).a, texelFetch(tex0, at + ivec2(1, 1), 0).a),
               min(texelFetch(tex0, at + ivec2(-1, 1), 0).a, texelFetch(tex0, at + ivec2(1, -1), 0).a));

         if (least > 0.496)
         {
            ivec3 own = Edge(centre.a);
            ivec3 edge;

            for (i = 0; i < 4; i++)
            {
               ivec2 to = Neighbour(i);
               if (own.z < 16 && own.x == to.x && own.y == to.y)
                  behind = mix(behind, Solid(next[i]), 0.5 - float(own.z) / 32.0);
            }
            for (i = 0; i < 4; i++)
            {
               ivec2 to = Neighbour(i);
               edge     = Edge(next[i].a);
               if (edge.z > 16 && edge.x == -to.x && edge.y == -to.y)
                  behind = mix(behind, Solid(next[i]), float(edge.z) / 32.0 - 0.5);
            }
         }
      }
   }
   fragColour = vec4(front.rgb * front.a, front.a) + behind * (1.0 - front.a);   /* premultiplied */
}
