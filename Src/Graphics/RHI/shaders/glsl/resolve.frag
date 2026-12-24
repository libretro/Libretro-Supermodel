#version 450
#include "post.inc"
/* Averages the supersampled picture and turns CRT colours into sRGB.
 * uv: w: samples per axis, x: gamma of the source (<= 0: sRGB), y: > 0 converts
 * a, b, c: rows of the colour matrix */
layout(set = 0, binding = 1) uniform sampler2D tex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragColour;

float toSRGB(float v)
{
   if (v <= 0.0031308)
      return 12.92 * v;
   return 1.055 * pow(v, 1.0 / 2.4) - 0.055;
}

float fromSRGB(float v)
{
   if (v <= 0.04045)
      return v * (1.0 / 12.92);
   return pow(v * (1.0 / 1.055) + (0.055 / 1.055), 2.4);
}

void main()
{
   int aa    = int(post.uv.w);
   ivec2 pos = ivec2(gl_FragCoord.xy) * aa;
   vec3 c    = vec3(0.0);
   int i, j;
   for (i = 0; i < aa; i++)
      for (j = 0; j < aa; j++)
         c += texelFetch(tex, ivec2(pos.x + i, pos.y + j), 0).rgb;
   c *= 1.0 / float(aa * aa);
   if (post.uv.y > 0.0)
   {
      if (post.uv.x > 0.0)
         c = pow(c, vec3(post.uv.x));
      else
         c = vec3(fromSRGB(c.r), fromSRGB(c.g), fromSRGB(c.b));
      c = vec3(dot(c, post.a.xyz), dot(c, post.b.xyz), dot(c, post.c.xyz));
      c = vec3(toSRGB(c.r), toSRGB(c.g), toSRGB(c.b));
   }
   fragColour = vec4(c, 1.0);
}
