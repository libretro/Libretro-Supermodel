#version 450
#include "post.inc"
/* a: fog colour, amount  b: spotlight ellipse  c: spotlight colour, attenuation.
 * The ambient factor is already in a.rgb; uv.x..z hold the unscaled fog colour. */
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out0;
layout(location = 1) out vec4 out1;
layout(location = 2) out vec4 out2;

void main()
{
   float ellipse = length((gl_FragCoord.xy - post.b.xy) / post.b.zw);
   vec3 spot;
   ellipse = max(0.0, 1.0 - ellipse * ellipse);
   spot    = mix(vec3(0.0), post.c.rgb * ellipse * post.uv.rgb, post.c.w);
   out0    = vec4(post.a.rgb + spot, post.a.w);
   out1    = vec4(0.0);
   out2    = vec4(0.0);
}
