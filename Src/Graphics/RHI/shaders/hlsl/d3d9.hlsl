/*
 * The Direct3D 9 renderer's shaders, for shader model 3 and, with SM2, for
 * shader model 2. Tools/shaders/d3d9.py makes the bytecode of all that
 * rhi_d3d9.c asks for.
 *
 * They draw what shaders/glsl draws with what shader model 3 has: no
 * integers, so a texel of the Real3D's memory comes as two bytes (A8L8) and is
 * taken apart with floor and frac, and what the draw's bits choose is chosen
 * by constants that rhi_d3d9.c makes from them. There are no branches.
 *
 * Shader model 2 has no level of its own choosing for a texture and no position
 * of the pixel. All levels of a page are in one texture there: level n is
 * 1 / 2^n as large, and begins at 1 - 1 / 2^n on both axes. The memory is there
 * twice, as A1R5G5B5 and as A4R4G4B4, which the sampler takes apart. What
 * depends on the pixel's position comes from the vertices, and which half of the
 * checkerboard it is on from a texture of 2x2 texels. scene_ps has some 250
 * instructions: it is for the devices that take 512 (ps_2_a, ps_2_b). Those that
 * take 64 have d3d9_lite.hlsl.
 *
 * scene_ps:   FORMAT 0 no texture, 1 T1RGB5, 2 the formats made of nibbles
 *             MICRO  1 with a microtexture
 *             SMEAR  0 without an alpha test (shader model 2 only)
 * tile_ps:    FILTER 0 as sampled, 1 biquintic, 3 bicubic
 * resolve_ps: SAMPLES per axis
 *             GAMMA 0 no colour conversion, 1 from sRGB, 2 from a gamma
 *             (shader model 2 only: shader model 3 has it in constants)
 */

/* --- vertex shaders --- */

float4 vs_projection[4] : register(c0);   /* rows */
float4 vs_model[3]      : register(c4);   /* rows of the modelview matrix */
float4 vs_params        : register(c7);   /* 1 / model scale, node alpha, colour factor, -cota */
float4 vs_viewport      : register(c8);   /* clip space to the viewport's part of the target: scale, offset */
float4 vs_rect          : register(c9);   /* a quad in clip space, or the overlay's scale and offset */
float4 vs_uv            : register(c10);
#if SM2
float4 vs_columns       : register(c11);
float4 vs_spot          : register(c12);  /* clip space to the spotlight's ellipse: scale, offset */
float4 vs_depth         : register(c15);  /* 1 / the depth's factor */
float4 vs_checker       : register(c17);  /* clip space to the checkerboard texture: scale, offset */
#endif

float4 to_viewport(float4 position)
{
   return float4(position.xy * vs_viewport.xy + position.w * vs_viewport.zw, position.zw);
}

void scene_vs(
      float4 position      : POSITION,    /* w: RHI_VERTEX_CORNER */
      float3 normal        : NORMAL,
      float2 tex_coord     : TEXCOORD0,
      float  fixed_shade   : TEXCOORD1,
      float3 face_normal   : TEXCOORD2,
      float4 colour        : COLOR0,      /* red and blue change places */
      float  texture_np    : TEXCOORD3,
      out float4 o_position : POSITION,
      out float4 o_view     : TEXCOORD0,  /* w: > 0 is a back face */
      out float4 o_normal   : TEXCOORD1,  /* w: fixed shade */
      out float4 o_colour   : TEXCOORD2,
      out float4 o_tex      : TEXCOORD3   /* z: LOD base, w: clip space w */
#if SM2
      , out float4 o_spot   : TEXCOORD4   /* where in the ellipse, times clip space w. w: what the depth is made of */
      , out float4 o_checker : TEXCOORD5
#else
      , out float3 o_edge   : TEXCOORD4   /* 0 on the side opposite each corner, times clip space w */
#endif
      )
{
   float4 view;
   float4 clip_position;
   float3 rotated;
   float back;
#if !SM2
   float inner  = floor(position.w * 0.25);
   float corner = position.w - inner * 4.0;
#endif

   position.w = 1.0;
   view.x    = dot(vs_model[0], position);
   view.y    = dot(vs_model[1], position);
   view.z    = dot(vs_model[2], position);
   view.w    = position.w;
   rotated.x = dot(vs_model[0].xyz, face_normal);
   rotated.y = dot(vs_model[1].xyz, face_normal);
   rotated.z = dot(vs_model[2].xyz, face_normal);
   back      = dot(view.xyz, rotated);
   o_view    = float4(view.xyz, back);
   rotated.x = dot(vs_model[0].xyz, normal);
   rotated.y = dot(vs_model[1].xyz, normal);
   rotated.z = dot(vs_model[2].xyz, normal);
   o_normal  = float4(rotated * vs_params.x, fixed_shade);
   o_colour  = float4(colour.bgr * vs_params.z, colour.a * vs_params.y);
   clip_position.x = dot(vs_projection[0], view);
   clip_position.y = dot(vs_projection[1], view);
   clip_position.z = dot(vs_projection[2], view);
   clip_position.w = dot(vs_projection[3], view);
   o_tex      = float4(tex_coord, back * vs_params.w * texture_np, clip_position.w);
   o_position = to_viewport(clip_position);
#if SM2
   o_spot     = float4(o_position.xy * vs_spot.xy + clip_position.w * vs_spot.zw, 0.0, clip_position.w * vs_depth.x);
   o_checker  = float4(o_position.xy * vs_checker.xy + clip_position.w * vs_checker.zw, 0.0, clip_position.w);
#else
   /* a side that is none of the polygon's is far away everywhere */
   o_edge     = saturate(1.0 - abs(corner - float3(0.0, 1.0, 2.0)));
   o_edge.yz  = abs(inner - float2(1.0, 2.0)) < 0.5 ? 4.0 : o_edge.yz;
   o_edge    *= clip_position.w;
#endif
}

/* @corner: 0 or 1 on each axis */
void post_vs(float2 corner : POSITION, out float4 o_position : POSITION, out float2 o_uv : TEXCOORD0)
{
   o_uv       = lerp(vs_uv.xy, vs_uv.zw, corner);
   o_position = to_viewport(float4(lerp(vs_rect.xy, vs_rect.zw, corner), 0.0, 1.0));
}

#if SM2
/* resolve_ps's samples lie in up to four columns: each has its coordinate */
void resolve_vs(float2 corner : POSITION, out float4 o_position : POSITION, out float2 o_uv0 : TEXCOORD0,
      out float2 o_uv1 : TEXCOORD1, out float2 o_uv2 : TEXCOORD2, out float2 o_uv3 : TEXCOORD3)
{
   float2 uv  = lerp(vs_uv.xy, vs_uv.zw, corner);
   o_uv0      = float2(uv.x + vs_columns.x, uv.y);
   o_uv1      = float2(uv.x + vs_columns.y, uv.y);
   o_uv2      = float2(uv.x + vs_columns.z, uv.y);
   o_uv3      = float2(uv.x + vs_columns.w, uv.y);
   o_position = to_viewport(float4(lerp(vs_rect.xy, vs_rect.zw, corner), 0.0, 1.0));
}
#endif

void ui_vs(float2 position : POSITION, float2 uv : TEXCOORD0, float4 colour : COLOR0,
      out float4 o_position : POSITION, out float2 o_uv : TEXCOORD0, out float4 o_colour : TEXCOORD1)
{
   o_uv       = uv;
   o_colour   = colour.bgra;
   o_position = to_viewport(float4(position * vs_rect.xy + vs_rect.zw, 0.0, 1.0));
}

/* --- the scene --- */

float4 fog_colour      : register(c0);    /* w: fog start */
float4 fog_params      : register(c1);    /* density, attenuation, ambient */
float4 spot_ellipse    : register(c2);    /* centre, 1 / size */
float4 spot_range      : register(c3);    /* start, extent, 1 / (1 + extent), 1 where the extent counts */
float4 spot_colour     : register(c4);    /* w: 1 clamps the sun */
float4 spot_fog_colour : register(c5);
float4 sun_vector      : register(c6);    /* w: sun intensity */
float4 view_misc       : register(c7);    /* ambient, depth scale, the light's maximum */
float4 draw_params     : register(c8);    /* fog intensity, specular value, 1: second translucency pattern, 1 lights */
float4 draw_shading    : register(c9);    /* 1: fixed shading, 1: specular, 1: smooth specular, its exponent */
float4 draw_luminous   : register(c10);   /* colour factor, its fixed shade's part, smooth specular's factor */
float4 tex_flags       : register(c11);   /* 1: transparent texels take a colour, the least alpha, 1: inverted, highest level */
float4 tex_rect        : register(c12);   /* position, size */
float4 tex_wrap        : register(c13);   /* for each axis: 1 repeats, 1 mirrors */
float4 micro_rect      : register(c14);   /* position, coordinate factor */
float4 micro_params    : register(c15);   /* the weight's factor */
float4 decode[4]       : register(c16);   /* a texel's nibbles to each component */
float4 decode_misc     : register(c20);   /* 1: white is transparent, depth factor, what the alpha is tested for */

sampler bank  : register(s0);             /* the polygon's page */
sampler micro : register(s1);             /* the other one */
#if SM2
sampler checker : register(s2);           /* 1 on the half of the checkerboard that has the translucent pixels */
#endif

/* The two texels a coordinate falls between, on both axes, and the weights of
 * the second ones */
float4 locations(float2 uv, float2 size, float4 wrap, out float2 weight)
{
   float2 s  = 1.0 / size;
   float2 r  = frac(uv);
   float2 odd = step(0.5, frac(uv * 0.5)) * wrap.zw;
   float2 u, c0, c1, r0, r1;

   u  = lerp(r, 1.0 - r, odd);
   u  = lerp(u, uv, wrap.xy) * size - 0.5;
   weight = frac(u);
   c0 = (floor(u) + 0.5) * s;
   r0 = frac(c0);
   r1 = frac(r0 + s);
   c1 = min(c0 + s, 1.0 - 0.5 * s);
   c0 = max(c0, 0.0);
   return float4(lerp(c0, r0, wrap.xy), lerp(c1, r1, wrap.xy));
}

/* Decodes four texels and mixes them. A component is a row of all four, in the
 * order top left, top right, bottom left, bottom right. With shader model 2 the
 * texels come as they are: @t0 to @t3 are their colours, or their nibbles. */
#if SM2
float4 mix_texels(float4 t0, float4 t1, float4 t2, float4 t3, float2 weight)
#else
float4 mix_texels(float4 low, float4 high, float2 weight)
#endif
{
   float4 share = float4(1.0 - weight.x, weight.x, 1.0 - weight.x, weight.x)
      * float4(1.0 - weight.y, 1.0 - weight.y, weight.y, weight.y);
   float4 alpha, across, down;
   float4 from0 = float4(1.0, 0.0, 0.0, 0.0);
   float4 from1 = float4(0.0, 1.0, 0.0, 0.0);
   float4 from2 = float4(0.0, 0.0, 1.0, 0.0);
   float4 from3 = float4(0.0, 0.0, 0.0, 1.0);
   float4 taken;
   float4 c;
#if SM2
   float4 mixed;
#if FORMAT == 1
   alpha = float4(t0.a, t1.a, t2.a, t3.a);
#else
   alpha = float4(dot(t0, decode[3]), dot(t1, decode[3]), dot(t2, decode[3]), dot(t3, decode[3]));
   alpha = lerp(alpha, 1.0 - step(0.9995, alpha), decode_misc.x);
#endif
#elif FORMAT == 1
   float4 red, green;

   low   = floor(low * 255.0 + 0.5) * (1.0 / 32.0);
   high  = floor(high * 255.0 + 0.5) * (1.0 / 128.0);
   alpha = floor(high);                   /* the top bit, which means transparent */
   red   = (high - alpha) * 32.0;         /* green's upper two bits are its fraction */
   high  = floor(red);
   green = floor(low);
   low   = (low - green) * 32.0;
   green = (red - high) * 32.0 + green;
   alpha = 1.0 - alpha;
#else
   float4 nibble1, nibble3;

   low     = floor(low * 255.0 + 0.5) * (1.0 / 16.0);
   high    = floor(high * 255.0 + 0.5) * (1.0 / 16.0);
   nibble1 = floor(low);
   nibble3 = floor(high);
   low     = (low - nibble1) * 16.0;
   high    = (high - nibble3) * 16.0;
   alpha   = nibble3 * decode[3].x + high * decode[3].y + nibble1 * decode[3].z + low * decode[3].w;
   alpha   = lerp(alpha, 1.0 - step(0.9999, alpha), decode_misc.x);
#endif
#if SM2 && !SMEAR
   taken  = share;
#else
   /* Transparent texels take their neighbours' colour, one after the other.
    * A row says whose colour a texel has. */
   across = (alpha.xzyw - alpha.ywxz) * tex_flags.x;   /* 0 to 1, 2 to 3, 1 to 0, 3 to 2 */
   down   = (alpha.xyzw - alpha.zwxy) * tex_flags.x;   /* 0 to 2, 1 to 3, 2 to 0, 3 to 1 */
   from1  = across.x > 0.0 ? from0 : from1;
   from2  = down.x > 0.0 ? from0 : from2;
   from0  = across.z > 0.0 ? from1 : from0;
   from3  = down.y > 0.0 ? from1 : from3;
   from0  = down.z > 0.0 ? from2 : from0;
   from3  = across.y > 0.0 ? from2 : from3;
   from2  = across.w > 0.0 ? from3 : from2;
   from1  = down.w > 0.0 ? from3 : from1;
   taken  = from0 * share.x + from1 * share.y + from2 * share.z + from3 * share.w;
#endif
#if SM2
   mixed  = t0 * taken.x + t1 * taken.y + t2 * taken.z + t3 * taken.w;
#if FORMAT == 1
   c.rgb  = mixed.rgb;
#else
   c.r = dot(mixed, decode[0]);
   c.g = dot(mixed, decode[1]);
   c.b = dot(mixed, decode[2]);
#endif
#elif FORMAT == 1
   c.r = dot(high, taken) * (1.0 / 31.0);
   c.g = dot(green, taken) * (1.0 / 31.0);
   c.b = dot(low, taken) * (1.0 / 31.0);
#else
   {
      float4 n;

      n.x = dot(nibble3, taken);
      n.y = dot(high, taken);
      n.z = dot(nibble1, taken);
      n.w = dot(low, taken);
      c.r = dot(n, decode[0]);
      c.g = dot(n, decode[1]);
      c.b = dot(n, decode[2]);
   }
#endif
   c.a = dot(alpha, share);
   return c;
}

/* What is less is translucent, as in shaders/glsl/scene_light.inc */
#define OPAQUE 0.999

#define BANK_SCALE float2(1.0 / 2048.0, 1.0 / 1024.0)

#if SM2
/* @shrink: 1 / 2^level */
#define FETCH(bank, at, shrink) \
   at   = frac(at) * float4(1.0, 0.5, 1.0, 0.5) * (shrink) + (1.0 - (shrink)); \
   t0   = tex2D(bank, at.xy); \
   t1   = tex2D(bank, at.zy); \
   t2   = tex2D(bank, at.xw); \
   t3   = tex2D(bank, at.zw)
#else
/* x: the low byte, w: the high one */
#define FETCH(bank, at, level) \
   t0   = tex2Dlod(bank, float4(at.xy, 0.0, level)); \
   t1   = tex2Dlod(bank, float4(at.zy, 0.0, level)); \
   t2   = tex2Dlod(bank, float4(at.xw, 0.0, level)); \
   t3   = tex2Dlod(bank, float4(at.zw, 0.0, level)); \
   low  = float4(t0.x, t1.x, t2.x, t3.x); \
   high = float4(t0.w, t1.w, t2.w, t3.w)
#endif

/* The texture's level, or the microtexture where @small is 1. That one is
 * always 128x128, and in the other page. */
float4 sample_level(float2 uv, float level, float small)
{
   float  shrink = exp2(-level);
   float2 grow   = exp2(level) * BANK_SCALE;
   float2 size   = floor(tex_rect.zw * shrink + (1.0 / 4096.0));
   float2 base   = floor(tex_rect.xy * shrink + (1.0 / 4096.0));
   float4 wrap   = tex_wrap;
   float2 weight;
   float4 t0, t1, t2, t3, low, high, at;
#if SM2 && MICRO
   float4 m0, m1, m2, m3, at_micro;
#elif MICRO
   float4 micro_low, micro_high;
#endif
#if MICRO
   uv   = small > 0.0 ? uv * micro_rect.zw : uv;
   grow = small > 0.0 ? BANK_SCALE : grow;
   size = small > 0.0 ? float2(128.0, 128.0) : size;
   base = small > 0.0 ? micro_rect.xy : base;
   wrap = small > 0.0 ? float4(1.0, 1.0, 0.0, 0.0) : wrap;
#endif
   at = locations(uv, size, wrap, weight);
   at = (floor(at * size.xyxy + (1.0 / 256.0)) + base.xyxy + 0.5) * grow.xyxy;
#if SM2
#if MICRO
   at_micro = at;
#endif
   FETCH(bank, at, shrink);
#if MICRO
   m0 = t0;
   m1 = t1;
   m2 = t2;
   m3 = t3;
   FETCH(micro, at_micro, 1.0);
   t0 = small > 0.0 ? t0 : m0;
   t1 = small > 0.0 ? t1 : m1;
   t2 = small > 0.0 ? t2 : m2;
   t3 = small > 0.0 ? t3 : m3;
#endif
   return mix_texels(t0, t1, t2, t3, weight);
#else
   FETCH(bank, at, level);
#if MICRO
   micro_low  = low;
   micro_high = high;
   FETCH(micro, at, 0.0);
   low  = small > 0.0 ? low : micro_low;
   high = small > 0.0 ? high : micro_high;
#endif
   return mix_texels(low, high, weight);
#endif
}

#if !SM2
/* The alpha of an opaque pixel: 127, or from 192 on where an edge of the polygon
 * is near, as in shaders/glsl/scene_light.inc. @at: 0 on the sides of the triangle */
float edge_alpha(float3 at)
{
   float3 dx    = ddx(at);
   float3 dy    = ddy(at);
   float3 is_x  = abs(dx) >= abs(dy) ? 1.0 : 0.0;
   float3 slope = is_x > 0.5 ? dx : dy;
   float3 off   = abs(slope) > 1e-20 ? -at / slope : 1.0;
   float2 near  = float2(off.x, is_x.x);

   near = abs(off.y) < abs(near.x) ? float2(off.y, is_x.y) : near;
   near = abs(off.z) < abs(near.x) ? float2(off.z, is_x.z) : near;
   return (abs(near.x) < 1.0 && view_misc.w > 0.0
         ? 192.0 + near.y * 32.0 + (near.x > 0.0 ? 16.0 : 0.0) + floor(abs(near.x) * 16.0) : 127.0) / 255.0;
}
#endif

void scene_ps(
#if SM2
      float4 spot    : TEXCOORD4,
      float4 board   : TEXCOORD5,
#else
      float2 pixel   : VPOS,
      float3 edge    : TEXCOORD4,
#endif
      float4 view    : TEXCOORD0,
      float4 normal  : TEXCOORD1,
      float4 colour  : TEXCOORD2,
      float4 tex     : TEXCOORD3,
      out float4 o_layer  : COLOR0,
#if !SM2
      out float4 o_los    : COLOR1,       /* reverse z, for the line of sight */
#endif
      out float  o_depth  : DEPTH)
{
   float  w = 1.0 / tex.w;
   float  z = view_misc.y * decode_misc.y * w;
   float  fog, enable, ellipse, range, sun, specular, flat_specular;
   float2 e;
   float3 light;
   float4 c, keep;

   keep.x = view.w > 0.0 ? -1.0 : 1.0;    /* back faces */
   keep.y = 1.0;
   /* selected, not blended: a value that is not used may be infinite */
   colour.rgb *= draw_luminous.x + (draw_luminous.y > 0.0 ? normal.w : 0.0);
   c = colour;
#if FORMAT
   {
      float  lod   = -log2(w * w * tex.z);
      float  at    = clamp(lod, 0.0, tex_flags.w);
      float  level = floor(at);
      float  part  = at - level;
      float  small = 0.0;
      float4 t     = sample_level(tex.xy, level, 0.0);

#if MICRO
      small = lod < 0.0 ? 1.0 : 0.0;
      part  = lod < 0.0 ? min(-lod * micro_params.x, 0.5) : part;
#endif
      t = lerp(t, sample_level(tex.xy, level + 1.0, small), part);
      t.rgb = lerp(t.rgb, 1.0 - t.rgb, tex_flags.z);
      keep.y = t.a - decode_misc.z;
      t.a    = max(t.a, tex_flags.y);
      c  *= t;
   }
#endif
   keep.z = c.a - 1.0 / 32.0;

   fog     = draw_params.x * saturate(fog_colour.w - view.z * fog_params.x);
#if SM2
   e       = spot.xy * w;
#else
   e       = (pixel + 0.5 - spot_ellipse.xy) * spot_ellipse.zw;
#endif
   ellipse = max(0.0, 1.0 - dot(e, e));
   enable  = step(spot_range.x, -view.z);
   range   = min(spot_range.x + spot_range.y + view.z, 0.0) * spot_range.z - 1.0;
   range   = enable * spot_range.w / (range * range);

   sun       = draw_shading.x > 0.0 ? normal.w : dot(sun_vector.xyz, normal.xyz);
   sun       = clamp(sun, -1.0, 1.0);
   /* translucent polygons are always clamped */
   sun       = max(sun, -step(0.999, c.a) * (1.0 - spot_colour.w));
   light     = sun * sun_vector.w + view_misc.x;
   light    += spot_colour.rgb * (range * ellipse);
   light     = min(light, view_misc.z);
   c.rgb    *= draw_params.w > 0.0 ? light : 1.0;

   /* the z of the sun's reflection, or a power of its cosine */
   flat_specular = max(0.0, 2.0 * dot(sun_vector.xyz, normal.xyz) * normal.z - sun_vector.z);
   specular      = pow(max(0.0001, sun), draw_shading.w) * draw_luminous.z;
   specular      = (draw_shading.z > 0.0 ? specular : flat_specular) * draw_params.y * sun_vector.w;
   specular      = draw_shading.y > 0.0 ? specular : 0.0;
   c.a           = colour.a < 1.0 ? saturate(max(c.a, specular)) : c.a;
   c.rgb         = min(c.rgb + specular, 1.0);

   c.rgb = lerp(c.rgb, fog_colour.rgb * fog_params.z
         + spot_fog_colour.rgb * fog_colour.rgb * (fog_params.y * enable * ellipse), fog);
   /* a translucent pixel is only drawn on its half of the checkerboard, where 1
    * is added */
#if SM2
   keep.w   = c.a - OPAQUE + tex2Dproj(checker, board).x;
#else
   keep.w   = c.a - OPAQUE + 1.0 - 2.0 * frac((pixel.x + pixel.y + draw_params.z) * 0.5);
#endif
   clip(keep);                            /* one texkill, with all of its register in use */
   o_layer  = float4(c.rgb, c.a * (127.0 / 255.0));
#if !SM2
   o_layer.a = c.a >= OPAQUE ? edge_alpha(edge * w) : o_layer.a;
#endif
#if SM2
   /* los_scene_ps makes the same of it, to the bit */
   o_depth  = saturate(1.0 - log2(spot.w) * (1.0 / 40.0));
#else
   /* reverse z, as a logarithm: the depth buffer is a fixed point one */
   o_los    = saturate(z);
   o_depth  = saturate(z > 0.0 ? log2(z) * (1.0 / 40.0) + 1.0 : 0.0);
#endif
}

#if SM2
/* The stored depth as a colour, 24 bits of it. Drawn again over the pixel of
 * the line of sight, where the depth is that of the scene. */
void los_scene_ps(float4 spot : TEXCOORD4, out float4 o_layer : COLOR0, out float o_depth : DEPTH)
{
   float  stored = saturate(1.0 - log2(spot.w) * (1.0 / 40.0));
   float3 part   = frac(min(stored, 0.99999) * float3(1.0, 255.0, 65025.0));

   part.xy -= part.yz * (1.0 / 255.0);
   o_layer  = float4(part, 1.0);
   o_depth  = stored;
}
#endif

/* --- passes over the finished layers: rhi_post_t --- */

float4 post_uv : register(c1);
float4 post_a  : register(c2);
float4 post_b  : register(c3);
float4 post_c  : register(c4);
float4 post_size : register(c5);          /* 1 / size of what is read */

sampler tex0 : register(s0);

#if SM2
#define SAMPLE(texture, at)   tex2D(texture, at)
#define SAMPLE_2(texture, at) tex2D(texture, at)
#else
#define SAMPLE(texture, at)   tex2Dlod(texture, at)
#define SAMPLE_2(texture, at) tex2Dlod(texture, float4(at, 0.0, 0.0))
#endif

#if SM2
/* @e: where in the spotlight's ellipse */
float4 fog_ps(float2 e : TEXCOORD0) : COLOR0
{
#else
/* post_b.zw: 1 / size of the ellipse */
float4 fog_ps(float2 pixel : VPOS) : COLOR0
{
   float2 e      = (pixel + 0.5 - post_b.xy) * post_b.zw;
#endif
   float ellipse = max(0.0, 1.0 - dot(e, e));
   /* the alpha: shaders/glsl/scene_light.inc */
   return float4(post_a.rgb + post_c.rgb * post_uv.rgb * (ellipse * post_c.w), post_a.w);
}

/* shaders/glsl/composite.frag. The scene is stored bottom row first; a.x is the
 * last row. b: 1.5 and 0.5 of a pixel, c: 1 less those */
#if SM2
float4 composite_ps(float2 at : TEXCOORD0) : COLOR0
{
#else
float4 composite_ps(float2 pixel : VPOS) : COLOR0
{
   float2 at     = (float2(pixel.x, post_a.x - pixel.y) + 0.5) * post_size.xy;
#endif
   /* at the borders there is the one opposite */
   float2 before = abs(at - post_b.xy) + post_b.zw;
   float2 after  = post_c.zw - abs(post_c.xy - at);
   float4 centre = SAMPLE_2(tex0, at);
   float4 n0     = SAMPLE_2(tex0, float2(before.x, at.y));
   float4 n1     = SAMPLE_2(tex0, float2(after.x, at.y));
   float4 n2     = SAMPLE_2(tex0, float2(at.x, before.y));
   float4 n3     = SAMPLE_2(tex0, float2(at.x, after.y));
   float4 alpha  = float4(n0.a, n1.a, n2.a, n3.a);
   float4 marked = alpha < 0.496 ? 1.0 : 0.0;
   float4 other  = alpha < 0.5 ? 1.0 - marked : alpha * (255.0 / 127.0) - (128.0 / 127.0);
   float  num    = dot(marked, 1.0);
   float  part   = 1.0 / max(num, 1.0);
   float  trans  = centre.a * (255.0 / 127.0);
   float  solid  = centre.a < 0.5 ? 1.0 : trans - (128.0 / 127.0);
   float4 there, behind, front, over;

   there      = (n0 * marked.x + n1 * marked.y + n2 * marked.z + n3 * marked.w) * part;
   there.a   *= 255.0 / 127.0;
   behind.rgb = (n0.rgb * other.x + n1.rgb * other.y + n2.rgb * other.z + n3.rgb * other.w) * 0.25;
   behind.a   = dot(other, 0.25);
   /* a translucent one, mixed with those of the other pattern */
   over       = float4(lerp(there.rgb, centre.rgb, (trans + 1.0 - there.a) * 0.5), 1.0);
   over       = num > 0.5 ? over : float4(centre.rgb, trans);
   /* one that is not, behind them */
   front      = num > 1.5 ? there : 0.0;
   front      = centre.a < 0.496 ? over : front;
   behind     = centre.a < 0.496 ? behind : float4(centre.rgb * solid, solid);
   return float4(front.rgb * front.a, front.a) + behind * (1.0 - front.a);    /* premultiplied */
}

#if !SM2
/* The same with anti-aliased edges, which have their own alphas */
float4 solid_edges(float4 c)
{
   float a = c.a * 255.0 - 128.0;

   a = c.a < 0.5 || a > 63.5 ? 1.0 : a / 63.0;
   return float4(c.rgb * a, a);
}

/* How far a pixel's edge is, if it is towards @side: along x (32) or y (0), and
 * after it (16) or before. 0.5 if not. */
float edge_away(float alpha, float side)
{
   float code = alpha * 255.0 - 192.0 - side;

   return code > -0.5 && code < 15.5 ? (floor(code + 0.5) + 0.5) / 16.0 : 0.5;
}

float4 composite_edges_ps(float2 pixel : VPOS) : COLOR0
{
   float2 at     = (float2(pixel.x, post_a.x - pixel.y) + 0.5) * post_size.xy;
   float2 before = abs(at - post_b.xy) + post_b.zw;
   float2 after  = post_c.zw - abs(post_c.xy - at);
   float4 centre = SAMPLE_2(tex0, at);
   float4 n0     = SAMPLE_2(tex0, float2(before.x, at.y));
   float4 n1     = SAMPLE_2(tex0, float2(after.x, at.y));
   float4 n2     = SAMPLE_2(tex0, float2(at.x, before.y));
   float4 n3     = SAMPLE_2(tex0, float2(at.x, after.y));
   float4 alpha  = float4(n0.a, n1.a, n2.a, n3.a);
   float4 marked = alpha < 0.496 ? 1.0 : 0.0;
   float  num    = dot(marked, 1.0);
   float  part   = 1.0 / max(num, 1.0);
   float  trans  = centre.a * (255.0 / 127.0);
   float4 s0     = solid_edges(n0);
   float4 s1     = solid_edges(n1);
   float4 s2     = solid_edges(n2);
   float4 s3     = solid_edges(n3);
   float4 there, behind, front, over, own, mixed;

   there      = (n0 * marked.x + n1 * marked.y + n2 * marked.z + n3 * marked.w) * part;
   there.a   *= 255.0 / 127.0;
   behind     = (s0 * (1.0 - marked.x) + s1 * (1.0 - marked.y) + s2 * (1.0 - marked.z) + s3 * (1.0 - marked.w)) * 0.25;
   over       = float4(lerp(there.rgb, centre.rgb, (trans + 1.0 - there.a) * 0.5), 1.0);
   over       = num > 0.5 ? over : float4(centre.rgb, trans);
   front      = num > 1.5 ? there : 0.0;
   front      = centre.a < 0.496 ? over : front;
   own        = solid_edges(centre);
   mixed      = own;
   {
      /* its own pixels let their neighbour through, */
      float4 diagonal = float4(SAMPLE_2(tex0, before).a, SAMPLE_2(tex0, after).a,
            SAMPLE_2(tex0, float2(before.x, after.y)).a, SAMPLE_2(tex0, float2(after.x, before.y)).a);
      float2 border   = min(at, 1.0 - at) - post_size.xy;

      mixed = lerp(mixed, s0, max(0.0, 0.5 - edge_away(centre.a, 32.0)));
      mixed = lerp(mixed, s1, max(0.0, 0.5 - edge_away(centre.a, 48.0)));
      mixed = lerp(mixed, s2, max(0.0, 0.5 - edge_away(centre.a, 0.0)));
      mixed = lerp(mixed, s3, max(0.0, 0.5 - edge_away(centre.a, 16.0)));
      /* and it reaches into those that are not its own */
      mixed = lerp(mixed, s0, max(0.0, edge_away(n0.a, 48.0) - 0.5));
      mixed = lerp(mixed, s1, max(0.0, edge_away(n1.a, 32.0) - 0.5));
      mixed = lerp(mixed, s2, max(0.0, edge_away(n2.a, 16.0) - 0.5));
      mixed = lerp(mixed, s3, max(0.0, edge_away(n3.a, 0.0) - 0.5));
      own   = num < 0.5 && min(border.x, border.y) > 0.0 && dot(diagonal < 0.496 ? 1.0 : 0.0, 1.0) < 0.5 ? mixed : own;
   }
   behind     = centre.a < 0.496 ? behind : own;
   return float4(front.rgb * front.a, front.a) + behind * (1.0 - front.a);    /* premultiplied */
}
#endif

/* The stencil test let the pixel through */
float4 los_ps() : COLOR0
{
   return -1.0;
}

#if SM2
/* Clears the alpha of los_scene_ps where the stencil test let the pixel through */
float4 none_ps() : COLOR0
{
   return 0.0;
}
#endif

float4 ui_ps(float2 uv : TEXCOORD0, float4 colour : TEXCOORD1) : COLOR0
{
   return colour * SAMPLE_2(tex0, uv).bgra;
}

#if FILTER == 3
float4 cubic(float v)
{
   float4 n = float4(1.0, 2.0, 3.0, 4.0) - v;
   float4 s = n * n * n;
   float x  = s.x;
   float y  = s.y - 4.0 * s.x;
   float z  = s.z - 4.0 * s.y + 6.0 * s.x;
   return float4(x, y, z, 6.0 - x - y - z) * (1.0 / 6.0);
}
#endif

/* a: size, 1 / size. Red and blue of a layer change places. */
float4 tile_ps(float2 v_uv : TEXCOORD0) : COLOR0
{
#if FILTER == 1
   float2 uv = v_uv * post_a.xy + 0.5;
   float2 i  = floor(uv);
   float2 f  = uv - i;
   f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0) - 0.5;
   return float4(SAMPLE_2(tex0, (i + f) * post_a.zw).bgr, SAMPLE_2(tex0, v_uv).a);
#elif FILTER == 3
   float2 uv  = v_uv * post_a.xy - 0.5;
   float2 uvi = floor(uv);
   float2 fxy = uv - uvi;
#if SM2
   /* the same, in less instructions */
   float2 back = 1.0 - fxy;
   float2 s0   = back * back * back * (1.0 / 6.0);
   float2 w1   = (2.0 / 3.0) - fxy * fxy * (1.0 - 0.5 * fxy);
   float2 w3   = fxy * fxy * fxy * (1.0 / 6.0);
   float2 o0, o1;

   s0 += w1;
   o0  = (uvi - 0.5 + w1 / s0) * post_a.zw;
   o1  = (uvi + 1.5 + w3 / (1.0 - s0)) * post_a.zw;
   return lerp(lerp(tex2D(tex0, o1), tex2D(tex0, float2(o0.x, o1.y)), s0.x),
         lerp(tex2D(tex0, float2(o1.x, o0.y)), tex2D(tex0, o0), s0.x), s0.y).bgra;
#else
   float4 xc  = cubic(fxy.x);
   float4 yc  = cubic(fxy.y);
   float4 s   = float4(xc.x + xc.y, xc.z + xc.w, yc.x + yc.y, yc.z + yc.w);
   float4 o   = uvi.xxyy + float4(-0.5, 1.5, -0.5, 1.5) + float4(xc.y, xc.w, yc.y, yc.w) / s;
   float sx   = s.x / (s.x + s.y);
   float sy   = s.z / (s.z + s.w);
   o *= post_a.zzww;
   return lerp(lerp(SAMPLE_2(tex0, o.yw), SAMPLE_2(tex0, o.xw), sx),
         lerp(SAMPLE_2(tex0, o.yz), SAMPLE_2(tex0, o.xz), sx), sy).bgra;
#endif
#else
   return SAMPLE_2(tex0, v_uv).bgra;
#endif
}

/* Averages the supersampled picture and turns CRT colours into sRGB.
 * uv.x: gamma of the source (<= 0: sRGB), uv.y: 1 converts
 * a, b, c: rows of the colour matrix */
#if SM2
/* The sampler averages here: two samples, or one, to a fetch on each axis.
 * @uv: a column each, at the first fetch */
#define TAPS ((SAMPLES + 1) / 2)
float4 resolve_ps(float2 uv[4] : TEXCOORD0) : COLOR0
{
   float3 sum = 0.0;
   float3 c, linear_c;
   int i, j;

   for (j = 0; j < TAPS; j++)
   {
      float3 row   = 0.0;
      float height = j * 2 + 1 < SAMPLES ? 2.0 : 1.0;
      float2 at    = float2(0.0, j * 2.0 + height * 0.5 - (SAMPLES > 1 ? 1.0 : 0.5)) * post_size.xy;

      for (i = 0; i < TAPS; i++)
         row += tex2D(tex0, uv[i] + at).rgb * (i * 2 + 1 < SAMPLES ? 2.0 : 1.0);
      sum += row * (height / (SAMPLES * SAMPLES));
   }
#if GAMMA == 0
   return float4(sum, 1.0);
#else
#if GAMMA == 2
   linear_c = pow(max(sum, 0.000001), post_uv.x);
#else
   linear_c = pow(sum * (1.0 / 1.055) + (0.055 / 1.055), 2.4);
   linear_c = sum <= 0.04045 ? sum * (1.0 / 12.92) : linear_c;
#endif
   c.r = dot(linear_c, post_a.xyz);
   c.g = dot(linear_c, post_b.xyz);
   c.b = dot(linear_c, post_c.xyz);
   c   = c <= 0.0031308 ? 12.92 * c : 1.055 * pow(max(c, 0.000001), 1.0 / 2.4) - 0.055;
   return float4(c, 1.0);
#endif
}
#else
float4 resolve_ps(float2 pixel : VPOS) : COLOR0
{
   float2 first = pixel * SAMPLES + 0.5;
   float3 sum   = 0.0;
   float3 c, linear_c;
   int i, j;

   for (i = 0; i < SAMPLES; i++)
      for (j = 0; j < SAMPLES; j++)
         sum += SAMPLE_2(tex0, (first + float2(i, j)) * post_size.xy).rgb;
   sum *= 1.0 / (SAMPLES * SAMPLES);
   linear_c = pow(max(sum * (1.0 / 1.055) + (0.055 / 1.055), 0.0001), 2.4);
   linear_c = sum <= 0.04045 ? sum * (1.0 / 12.92) : linear_c;
   linear_c = post_uv.x > 0.0 ? pow(max(sum, 0.000001), max(post_uv.x, 0.0001)) : linear_c;
   c.r = dot(linear_c, post_a.xyz);
   c.g = dot(linear_c, post_b.xyz);
   c.b = dot(linear_c, post_c.xyz);
   c   = c <= 0.0031308 ? 12.92 * c : 1.055 * pow(max(c, 0.000001), 1.0 / 2.4) - 0.055;
   return float4(lerp(sum, c, post_uv.y), 1.0);
}
#endif
