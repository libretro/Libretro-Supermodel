#version 450
#include "post.inc"
/* The opaque and the two transparent layers over what is below them.
 * The scene is stored bottom row first; a.x is the last row. */
layout(set = 0, binding = 1) uniform sampler2D tex0;
layout(set = 0, binding = 2) uniform sampler2D tex1;
layout(set = 0, binding = 3) uniform sampler2D tex2;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragColour;

void main()
{
   ivec2 tc    = ivec2(int(gl_FragCoord.x), int(post.a.x) - int(gl_FragCoord.y));
   vec4 base   = texelFetch(tex0, tc, 0);
   vec4 trans1 = texelFetch(tex1, tc, 0);
   vec4 trans2 = texelFetch(tex2, tc, 0);
   vec4 trans;
   if (trans1.a * trans2.a > 0.0)
      trans = vec4(mix(trans1.rgb, trans2.rgb, (trans2.a + (1.0 - trans1.a)) / 2.0), 1.0);
   else if (trans1.a > 0.0)
      trans = trans1;
   else
      trans = trans2;
   /* premultiplied */
   fragColour = vec4(trans.a * trans.rgb + (1.0 - trans.a) * base.a * base.rgb,
         trans.a + base.a - trans.a * base.a);
}
