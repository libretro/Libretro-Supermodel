/*
 * The Direct3D 9 renderer's scene for a device that has the 64 arithmetic and
 * the 32 texture instructions of pixel shader 2.0 and no more, as the Radeon
 * 9500 to X600. d3d9.hlsl has all other shaders.
 *
 * What d3d9.hlsl works out for each pixel is mostly linear over a polygon: the
 * vertex shader does it here, and rhi_d3d9.c what is the same for the whole of
 * one. The sampler filters where it can.
 *
 * All levels of a page are in one texture: level n is 1 / 2^n as large, and
 * begins at 1 - 1 / 2^n on both axes.
 *
 * scene_lite_ps:
 *    KIND    0 no texture
 *            1 colours, without alpha
 *            2 the same with an alpha test: its texture is multiplied by the
 *              alpha, which leaves the colour of transparent texels out of the mix
 *            3 luminance, without alpha
 *            4 luminance with transparent white: from the nearest level, texel by texel
 *            5 colours and alpha
 *            6 luminance and alpha
 *    MICRO   1 with a microtexture (not with 0 and 4)
 *    LIGHT   0 none, 1 the sun, 2 with a flat specular reflection, 3 with a smooth one
 * more_lite_ps: what does not fit there, added in a second pass
 *    MORE    1 the spotlight, 2 flat specular reflection, 3 smooth one
 *    KIND    0 to 3, LIGHT 0 or 1 with MORE 1, MICRO 0
 *
 * los_lite_ps: the line of sight
 *
 * All of them make o_depth the same way: what is added is drawn where the depth
 * is equal.
 */

float4 vs_projection[4] : register(c0);   /* rows */
float4 vs_model[3]      : register(c4);   /* rows of the modelview matrix */
float4 vs_params        : register(c7);   /* 1 / model scale, node alpha, colour factor, -cota */
float4 vs_viewport      : register(c8);   /* clip space to the viewport's part of the target: scale, offset */
float4 vs_wrap          : register(c9);   /* texture coordinates: factor, offset */
float4 vs_sun           : register(c10);  /* vector, 1: fixed shading */
float4 vs_fog           : register(c11);  /* start, density, luminous colour's factor and fixed shade's part */
float4 vs_spot          : register(c12);  /* clip space to the spotlight's ellipse */
float4 vs_range         : register(c13);  /* spotlight: start, factor, offset. The specular factor of z */
float4 vs_kill          : register(c14);  /* yzw: see px_kill */
float4 vs_depth         : register(c15);  /* 1 / z's factor, the square of that */
float4 vs_micro         : register(c16);  /* microtexture: factor */
float4 vs_checker       : register(c17);  /* clip space to the checkerboard texture: scale, offset */

void scene_lite_vs(
      float4 position      : POSITION,
      float3 normal        : NORMAL,
      float2 tex_coord     : TEXCOORD0,
      float  fixed_shade   : TEXCOORD1,
      float3 face_normal   : TEXCOORD2,
      float4 colour        : COLOR0,      /* red and blue change places */
      float  texture_np    : TEXCOORD3,
      out float4 o_position : POSITION,
      out float4 o_tex      : TEXCOORD0,  /* coordinates, LOD base, w */
      out float4 o_shade    : TEXCOORD1,  /* fog, shade, cosine, factor of the specular reflection */
      out float4 o_colour   : TEXCOORD2,
      out float4 o_kill     : TEXCOORD3,
      out float4 o_spot     : TEXCOORD4,  /* ellipse, start, distance */
      out float3 o_micro    : TEXCOORD5,  /* coordinates, 1: not opaque */
      out float4 o_checker  : TEXCOORD6)
{
   float4 view, clip_position;
   float3 rotated;
   float back, cosine, factor;

   position.w = 1.0;                      /* RHI_VERTEX_CORNER */
   view.x    = dot(vs_model[0], position);
   view.y    = dot(vs_model[1], position);
   view.z    = dot(vs_model[2], position);
   view.w    = position.w;
   rotated.x = dot(vs_model[0].xyz, face_normal);
   rotated.y = dot(vs_model[1].xyz, face_normal);
   rotated.z = dot(vs_model[2].xyz, face_normal);
   back      = dot(view.xyz, rotated);
   rotated.x = dot(vs_model[0].xyz, normal);
   rotated.y = dot(vs_model[1].xyz, normal);
   rotated.z = dot(vs_model[2].xyz, normal);
   rotated  *= vs_params.x;
   cosine    = dot(vs_sun.xyz, rotated);
   /* a value that is not used may be infinite */
   fixed_shade  = clamp(fixed_shade, -65536.0, 65536.0);
   clip_position.x = dot(vs_projection[0], view);
   clip_position.y = dot(vs_projection[1], view);
   clip_position.z = dot(vs_projection[2], view);
   clip_position.w = dot(vs_projection[3], view);
   o_position = float4(clip_position.xy * vs_viewport.xy + clip_position.w * vs_viewport.zw, clip_position.zw);

   o_tex.xy   = tex_coord * vs_wrap.xy + vs_wrap.zw;
   o_tex.z    = back * vs_params.w * texture_np * vs_depth.y;
   o_tex.w    = clip_position.w * vs_depth.x;
   o_shade.x  = vs_fog.x - view.z * vs_fog.y;
   o_shade.y  = lerp(cosine, fixed_shade, vs_sun.w);
   o_shade.z  = cosine;
   o_shade.w  = rotated.z * vs_range.w;
   factor     = vs_params.z * (vs_fog.z + vs_fog.w * fixed_shade);
   o_colour   = float4(colour.bgr * factor, colour.a * vs_params.y);
   o_kill     = float4(-back, vs_kill.yzw);
   o_spot.xy  = (o_position.xy * vs_spot.xy + clip_position.w * vs_spot.zw) * vs_depth.x;
   o_spot.z   = -view.z - vs_range.x;
   o_spot.w   = view.z * vs_range.y + vs_range.z;
   o_micro.xy = tex_coord * vs_micro.xy;
   o_micro.z  = o_colour.a < 1.0 ? 1.0 : 0.0;
   o_checker  = float4(o_position.xy * vs_checker.xy + clip_position.w * vs_checker.zw, 0.0, clip_position.w);
}

float4 px_fog       : register(c0);    /* colour, intensity */
float4 px_fog_spot  : register(c1);    /* what the spotlight adds to it */
float4 px_light     : register(c2);    /* the sun's intensity, ambient, maximum, the least cosine */
float4 px_spot      : register(c3);    /* colour */
float4 px_specular  : register(c4);    /* flat: offset. Smooth: exponent, logarithm of the factor */
float4 px_kill      : register(c5);    /* the alpha times this, and o_kill, is negative where nothing is drawn */
float4 px_wrap0     : register(c7);
float4 px_wrap1     : register(c8);
float4 px_limit     : register(c9);    /* half a texel of level 0 */
float4 px_size      : register(c10);
float4 px_centre    : register(c11);   /* less 1 */
float4 px_size1     : register(c12);   /* the same for the next level */
float4 px_centre1   : register(c13);
float4 px_level     : register(c14);   /* highest one, the microtexture's weight factor */
float4 px_micro     : register(c15);   /* position */
float4 px_row       : register(c16);   /* a texel's nibbles to luminance, inverted already but with KIND 4 */
float4 px_alpha     : register(c17);   /* and to alpha */
float4 px_invert    : register(c18);   /* factor, offset. The same for the alpha: a contour is one bit */

sampler bank  : register(s0);
sampler micro : register(s1);
sampler checker : register(s2);        /* 1 on the half of the checkerboard that has the translucent pixels */

#if KIND
float4 texture_lite(float2 uv, float lod, float2 micro_uv)
{
   float at     = min(max(lod, 0.0), px_level.x);
#if KIND == 4
   float part   = frac(at + 0.5);
   float shrink = exp2(part - at - 0.5);
#else
   float part   = frac(at);
   float shrink = exp2(part - at);
#endif
   float2 v     = abs(frac(uv) * px_wrap0.xy + px_wrap1.xy) - 0.5;
   float2 limit = 0.5 - px_limit.xy / shrink;
   float2 p     = (max(min(v, limit), -limit) * px_size.xy + px_centre.xy) * shrink + 1.0;
   float4 t;

#if KIND == 4
   {
      float2 weight = frac(p * 2048.0 - 0.5);
      float4 share, n0, n1, n2, n3;

      p    -= weight * (1.0 / 2048.0);
      n0    = tex2D(bank, p);
      n1    = tex2D(bank, p + float2(1.0 / 2048.0, 0.0));
      n2    = tex2D(bank, p + float2(0.0, 1.0 / 2048.0));
      n3    = tex2D(bank, p + float2(1.0 / 2048.0, 1.0 / 2048.0));
      t.x    = dot(n0, px_row);
      t.y    = dot(n1, px_row);
      t.z    = dot(n2, px_row);
      t.w    = dot(n3, px_row);
      share  = weight.x * float4(-1.0, 1.0, -1.0, 1.0) + float4(1.0, 0.0, 1.0, 0.0);
      share *= weight.y * float4(-1.0, -1.0, 1.0, 1.0) + float4(1.0, 1.0, 0.0, 0.0);
      share *= saturate(255.0 - t * 255.0);     /* nothing of a white one */
      t.rgb  = dot(t, share);
      t.a    = dot(share, 1.0);
      t.rgb  = t.rgb * (px_invert.x / t.a) + px_invert.y;
   }
#else
   {
      float2 limit1 = 2.0 * limit - 0.5;
      float4 next   = tex2D(bank, (max(min(v, limit1), -limit1) * px_size1.xy + px_centre1.xy) * shrink + 1.0);

#if MICRO
      float4 near_by = tex2D(micro, frac(micro_uv) * (127.0 / 2048.0) + px_micro.xy);
      next = lod < 0.0 ? near_by : next;
      part = lod < 0.0 ? min(lod * px_level.y, 0.5) : part;
#endif
      t = lerp(tex2D(bank, p), next, part);
   }
#if KIND == 1
   t.rgb = t.rgb * px_invert.x + px_invert.y;
#elif KIND == 2
   t.rgb = t.rgb * (px_invert.x / t.a) + px_invert.y;
#elif KIND == 3
   t.rgb = dot(t, px_row) + px_invert.y;
#elif KIND == 5
   t.rgb = t.rgb * px_invert.x + px_invert.y;
#elif KIND == 6
   t = float4((dot(t, px_row) + px_invert.y).xxx, dot(t, px_alpha));
#endif
#endif
   return t;
}
#endif

void scene_lite_ps(
      float4 tex    : TEXCOORD0,
      float4 shade  : TEXCOORD1,
      float4 colour : TEXCOORD2,
      float4 kill   : TEXCOORD3,
      float3 more   : TEXCOORD5,
      float4 board  : TEXCOORD6,
      out float4 o_layer : COLOR0,
      out float  o_depth : DEPTH)
{
   float  height = log2(tex.w);
   float4 c      = colour;
   float  fog, sun, specular;

   o_depth = saturate(1.0 - height * (1.0 / 40.0));
#if KIND
   {
      float4 t = texture_lite(tex.xy, height * 2.0 - log2(tex.z), more.xy);

      c.rgb *= t.rgb;
#if KIND == 2 || KIND > 3
      c.a   *= saturate(t.a * px_invert.z + px_invert.w);
#endif
   }
#endif
#if LIGHT
   sun      = min(max(shade.y, px_light.w), 1.0);
   c.rgb   *= min(sun * px_light.x + px_light.y, px_light.z);
#if LIGHT == 2
   specular = max(shade.z * shade.w + px_specular.x, 0.0);
#elif LIGHT == 3
   specular = exp2(log2(max(sun, 0.0001)) * px_specular.y + px_specular.z);
#endif
#if LIGHT > 1
   c.rgb   += specular;
   c.a      = saturate(max(c.a, specular * more.z));
#endif
#endif
   kill.z  += tex2Dproj(checker, board).x;
   clip(c.a * px_kill + kill);
   fog      = saturate(shade.x) * px_fog.w;
   o_layer  = float4(lerp(saturate(c.rgb), px_fog.rgb, fog), c.a * (127.0 / 255.0));
}

/* d3d9.hlsl's los_scene_ps */
void los_lite_ps(float4 tex : TEXCOORD0, out float4 o_layer : COLOR0, out float o_depth : DEPTH)
{
   float  stored = saturate(1.0 - log2(tex.w) * (1.0 / 40.0));
   float3 part   = frac(min(stored, 0.99999) * float3(1.0, 255.0, 65025.0));

   part.xy -= part.yz * (1.0 / 255.0);
   o_layer  = float4(part, 1.0);
   o_depth  = stored;
}

#ifdef MORE
void more_lite_ps(
      float4 tex    : TEXCOORD0,
      float4 shade  : TEXCOORD1,
      float4 colour : TEXCOORD2,
      float4 kill   : TEXCOORD3,
      float4 spot   : TEXCOORD4,
      float3 more   : TEXCOORD5,
      out float4 o_layer : COLOR0,
      out float  o_depth : DEPTH)
{
   float height = log2(tex.w);
   float fog    = saturate(shade.x) * px_fog.w;
   float sun    = min(max(shade.y, px_light.w), 1.0);

   clip(kill.x);           /* the back of a double-sided polygon is just as deep */
   o_depth = saturate(1.0 - height * (1.0 / 40.0));
#if MORE == 1
   {
      float2 e        = spot.xy / tex.w;
      float  in_spot  = saturate(1.0 - dot(e, e)) * (spot.z >= 0.0 ? 1.0 : 0.0);
      float3 c        = 0.0;

#if LIGHT
      float  distance = min(spot.w, -1.0);
      float  light    = sun * px_light.x + px_light.y;
      c = min(px_spot.rgb * (in_spot / (distance * distance)) + light, px_light.z) - min(light, px_light.z);
      c *= colour.rgb;
#if KIND
      c *= texture_lite(tex.xy, height * 2.0 - log2(tex.z), more.xy).rgb;
#endif
#endif
      o_layer = float4(lerp(c, px_fog_spot.rgb * in_spot, fog), 0.0);
   }
#else
   {
      float specular;

#if MORE == 2
      specular = max(shade.z * shade.w + px_specular.x, 0.0);
#else
      specular = exp2(log2(max(sun, 0.0001)) * px_specular.y + px_specular.z);
#endif
      /* (it stays one of a translucent pixel) */
      o_layer = float4((specular - specular * fog).xxx, saturate(specular) * more.z * (126.0 / 255.0));
   }
#endif
}
#endif
