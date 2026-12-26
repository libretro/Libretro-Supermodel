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
 * The scene is stored bottom row first; a.xy is the last row and column. */
layout(set = 0, binding = 1) uniform sampler2D tex0;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragColour;

void main()
{
   ivec2 last  = ivec2(int(post.a.y), int(post.a.x));
   ivec2 at    = ivec2(int(gl_FragCoord.x), last.y - int(gl_FragCoord.y));
   vec4 centre = texelFetch(tex0, at, 0);
   vec4 there  = vec4(0.0);      /* the sum of the translucent neighbours, */
   vec4 behind = vec4(0.0);      /* and that of the others, premultiplied */
   vec4 front  = vec4(0.0);
   float num   = 0.0;
   int i;

   for (i = 0; i < 4; i++)
   {
      ivec2 to = at + ivec2((i == 0) ? -1 : ((i == 1) ? 1 : 0), (i == 2) ? -1 : ((i == 3) ? 1 : 0));
      vec4 c;

      /* at the borders there is the one opposite, which is on the same half */
      to.x = (to.x < 0) ? 1 : ((to.x > last.x) ? last.x - 1 : to.x);
      to.y = (to.y < 0) ? 1 : ((to.y > last.y) ? last.y - 1 : to.y);
      c    = texelFetch(tex0, to, 0);
      if (c.a < 0.496)
      {
         there += vec4(c.rgb, c.a * (255.0 / 127.0));
         num   += 1.0;
      }
      else
      {
         float a = (c.a < 0.5) ? 1.0 : c.a * (255.0 / 127.0) - (128.0 / 127.0);
         behind += vec4(c.rgb * a, a);
      }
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
      float a = (centre.a < 0.5) ? 1.0 : centre.a * (255.0 / 127.0) - (128.0 / 127.0);
      behind  = vec4(centre.rgb * a, a);
      if (num < 1.5)
         front = vec4(0.0);
   }
   fragColour = vec4(front.rgb * front.a, front.a) + behind * (1.0 - front.a);   /* premultiplied */
}
