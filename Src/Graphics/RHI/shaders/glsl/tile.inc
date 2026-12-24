#include "post.inc"
/* A 2D layer. TILE_FILTER: 0 as sampled, 1 biquintic, 3 bicubic. a: size, 1 / size */
layout(set = 0, binding = 1) uniform sampler2D tex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragColour;

#if TILE_FILTER == 3
vec4 cubic(float v)
{
   vec4 n  = vec4(1.0, 2.0, 3.0, 4.0) - vec4(v);
   vec4 s  = n * n * n;
   float x = s.x;
   float y = s.y - 4.0 * s.x;
   float z = s.z - 4.0 * s.y + 6.0 * s.x;
   float w = 6.0 - x - y - z;
   return vec4(x, y, z, w) * (1.0 / 6.0);
}
#endif

void main()
{
#if TILE_FILTER == 1
   vec2 uv = v_uv * post.a.xy + vec2(0.5);
   vec2 i  = floor(uv);
   vec2 f  = uv - i;
   f = f * f * f * (f * (f * 6.0 - vec2(15.0)) + vec2(10.0)) - vec2(0.5);
   fragColour = vec4(textureLod(tex, (i + f) / post.a.xy, 0.0).rgb, textureLod(tex, v_uv, 0.0).a);
#elif TILE_FILTER == 3
   vec2 uv  = v_uv * post.a.xy - vec2(0.5);
   vec2 uvi = floor(uv);
   vec2 fxy = uv - uvi;
   vec4 xc  = cubic(fxy.x);
   vec4 yc  = cubic(fxy.y);
   vec4 s   = vec4(xc.x + xc.y, xc.z + xc.w, yc.x + yc.y, yc.z + yc.w);
   vec4 o   = uvi.xxyy + vec4(-0.5, 1.5, -0.5, 1.5) + vec4(xc.y, xc.w, yc.y, yc.w) / s;
   float sx = s.x / (s.x + s.y);
   float sy = s.z / (s.z + s.w);
   o *= post.a.zzww;
   fragColour = mix(mix(textureLod(tex, o.yw, 0.0), textureLod(tex, o.xw, 0.0), sx),
         mix(textureLod(tex, o.yz, 0.0), textureLod(tex, o.xz, 0.0), sx), sy);
#else
   fragColour = textureLod(tex, v_uv, 0.0);
#endif
}
