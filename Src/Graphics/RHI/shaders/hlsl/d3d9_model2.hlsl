/*
 * The Direct3D 9 renderer's polygons of the Model 2: what model2.vert and
 * model2_frag.inc of shaders/glsl draw, without integers.
 *
 * rhi_d3d9.c takes the machine's memory apart for them. Its textures are
 *    sheets   2048 x 2048, a texel each: its brightness, and 0 as the alpha where it
 *             is white, which is a hole in some polygons. The second sheet is below
 *             the first.
 *    lumas    128 x 256: by the brightness of a texel, for each material
 *    colours  64 x 1024: by the brightness of a pixel, for each colour. Red and blue
 *             change places.
 *
 * model2_ps      calculates as the machine does. For shader model 3 and, with SM2, for
 *                devices of shader model 2 with 512 instructions to a pixel.
 * model2_lite_ps for the 64 instructions that all of shader model 2 have: the sampler
 *                filters. There is nothing of the microtextures.
 */

float4 vs_projection[4] : register(c0);   /* rows. The first column is what model2.vert has */
float4 vs_viewport      : register(c8);   /* clip space to the viewport's part of the target: scale, offset */
#if SM2
float4 vs_checker       : register(c17);  /* clip space to the checkerboard texture: scale, offset */
#endif

/* Bit @n of a number, which is 2 to the power of it */
float bit(float number, float n)
{
   return step(0.5, frac(floor(number / n) * 0.5));
}

struct pixel
{
   float4 tex    : TEXCOORD0;   /* texel, distance, LOD */
   float4 sides  : TEXCOORD1;   /* how far it is within the viewport */
   float4 rect   : TEXCOORD2;   /* where the texture is, and its size */
   float4 wrap   : TEXCOORD3;   /* for each axis: 1 mirrors, 1 mixes the texels at its sides */
   float4 look   : TEXCOORD4;   /* brightness, 1: textured, the rows of the material and the colour */
   float4 mode   : TEXCOORD5;   /* 1: has holes, highest level, sheet, 1: has a microtexture */
   float4 micro  : TEXCOORD6;   /* where that is, how much finer, the weight's factor */
   float4 checker : TEXCOORD7;  /* where in the texture (shader model 2). z: 1 if only every other pixel is there */
};

/* What d3d9_lite.hlsl would call vertex work: the same for the whole of a polygon */
struct pixel_lite
{
   float4 tex    : TEXCOORD0;   /* texel by the size of the texture, distance, LOD */
   float4 sides  : TEXCOORD1;
   float4 rect   : TEXCOORD2;   /* from the last texel of the sheet to it, its size. By 2048. */
   float4 wrap   : TEXCOORD3;   /* for each axis: factor, offset */
   float4 look   : TEXCOORD4;   /* the light's factor, a flat colour's column, the two rows */
   float4 mode   : TEXCOORD5;   /* 1: has holes, highest level, sheet, half of 1 / 2048 */
   float4 half_  : TEXCOORD6;   /* half a texel of level 0 by the size */
   float4 checker : TEXCOORD7;
};

void decode(float3 clip_area, float bottom, float3 header, float4 colour, float4 position, float2 uv, float lod,
      out float4 o_position, out pixel o)
{
   float w      = position.z;
   float h0     = header.x;
   float h2     = header.y;
   float4 place = float4(vs_projection[0].x, vs_projection[1].x, vs_projection[2].x, vs_projection[3].x);
   float2 size  = float2(frac(h0 / 8.0), frac(floor(h0 / 8.0) / 8.0)) * 8.0;
   float finest = floor(frac(h0 / 4096.0) * 4.0);         /* the microtexture's least LOD */

   o_position   = float4(position.x * place.x + w * place.z, position.y * place.y + w * place.w, position.w * w, w);
   o_position.xy = o_position.xy * vs_viewport.xy + w * vs_viewport.zw;
   o.tex        = float4(uv, w, lod);
   o.sides      = float4(position.x - clip_area.x * w, (clip_area.z + 1.0) * w - position.x,
         position.y - clip_area.y * w, (bottom + 1.0) * w - position.y);
   /* without a texture there is nothing that could be there */
   o.sides      = bit(h0, 8192.0) > bit(h0, 16384.0) ? -1.0 : o.sides;
   o.rect       = float4(frac(h2 / 64.0) * 2048.0, floor(frac(h2 / 2048.0) * 32.0) * 32.0,
         exp2(floor(size + 0.5)) * 32.0);
   o.wrap       = float4(bit(h0, 256.0), bit(h0, 512.0), bit(h0, 64.0), bit(h0, 128.0));
   o.wrap.zw   *= 1.0 - o.wrap.xy;
   o.look       = float4(colour.b * 255.0, bit(h0, 16384.0), (colour.g * 255.0 + 0.5) / 256.0,
         (floor(header.z / 64.0) + 0.5) / 1024.0);
   o.mode       = float4(bit(h0, 8192.0), min(size.x, size.y) + 4.0, bit(h2, 4096.0), bit(h0, 4096.0));
   o.micro      = float4(bit(h2, 8192.0) * 128.0, floor(h2 / 16384.0) * 128.0, exp2(floor(exp2(finest) + 0.5)), exp2(-finest));
   o.checker    = float4(0.0, 0.0, bit(h0, 32768.0), w);
#if SM2
   o.checker.xy = o_position.xy * vs_checker.xy + w * vs_checker.zw;
#endif
}

void model2_vs(
      float4 position      : POSITION,
      float3 normal        : NORMAL,
      float2 tex_coord     : TEXCOORD0,
      float  fixed_shade   : TEXCOORD1,
      float3 face_normal   : TEXCOORD2,
      float4 colour        : COLOR0,      /* red and blue change places */
      float  texture_np    : TEXCOORD3,
      out float4 o_position : POSITION,
      out pixel o)
{
   decode(normal, fixed_shade, face_normal, colour, position, tex_coord, texture_np, o_position, o);
}

void model2_lite_vs(
      float4 position      : POSITION,
      float3 normal        : NORMAL,
      float2 tex_coord     : TEXCOORD0,
      float  fixed_shade   : TEXCOORD1,
      float3 face_normal   : TEXCOORD2,
      float4 colour        : COLOR0,
      float  texture_np    : TEXCOORD3,
      out float4 o_position : POSITION,
      out pixel_lite o)
{
   pixel p;

   decode(normal, fixed_shade, face_normal, colour, position, tex_coord, texture_np, o_position, p);
   /* mirrored it is as large again */
   o.tex     = float4(tex_coord / (p.rect.zw * (1.0 + p.wrap.xy)) + 0.5 * p.wrap.xy, p.tex.z, texture_np / 128.0);
   o.sides   = p.sides;
   o.rect    = float4(float2(2048.0, 1024.0) - p.rect.xy, p.rect.zw) / 2048.0;
   o.wrap    = float4(1.0 + p.wrap.xy, -p.wrap.xy);
   /* a flat one has the same column whatever its texture is */
   o.look    = float4(p.look.x * p.look.y * (255.0 / 256.0 / 64.0),
         p.look.y > 0.5 ? 0.5 / 64.0 : (floor(p.look.x / 4.0) + 0.5) / 64.0, p.look.zw);
   o.mode    = float4(p.mode.xyz, 0.0);
   o.half_   = float4(0.5 / p.rect.zw, 0.0, 0.0);
   o.checker = p.checker;
}

sampler sheets  : register(s0);
sampler lumas   : register(s1);
sampler checkerboard : register(s2);      /* 1 on one half of the pixels */
sampler colours : register(s3);

#if SM2
#define TEXEL(at) tex2D(sheets, at)
#else
#define TEXEL(at) tex2Dlod(sheets, float4(at, 0.0, 0.0))
#endif

/* Sixteen steps, as 0 to 240, and whether there is one */
#define STEP(t) floor((t) * 15.0 + 0.5) * 16.0

/* The brightness, 0 to 255, and how much of it is there, up to 128. @at is in 256ths of
 * a texel, @small is 1 for the microtexture. */
float2 sample_level(pixel p, float2 at, float level, float small)
{
   float  scale = exp2(-level);
   float2 size  = floor(floor(p.rect.zw + 0.5) * scale + 0.5);
   float2 end   = float2(2048.0, 1024.0);
   float2 from  = floor((floor(p.rect.xy + 0.5) - end) * scale + (1.0 / 4096.0)) + end;
   float  sheet = abs(floor(p.mode.z + 0.5) - step(0.25, frac(level * 0.5)));
   float2 uv    = floor(at * scale + (1.0 / 4096.0));
   float2 is_mirror = step(0.5, p.wrap.xy);
   float2 first, second, part, edge, odd;
   float4 x, y, row, l, a;
   float2 mixed, there;

   size   = small > 0.5 ? 128.0 : size;
   from   = small > 0.5 ? floor(p.micro.xy + 0.5) : from;
   sheet  = small > 0.5 ? 1.0 - floor(p.mode.z + 0.5) : sheet;
   uv     = small > 0.5 ? at * floor(p.micro.z + 0.5) : uv;

   odd    = step(0.25, frac(floor(uv / (size * 256.0)) * 0.5)) * is_mirror;
   uv     = lerp(uv, -1.0 - uv, odd) - 128.0;
   first  = floor(uv / 256.0);
   part   = uv - first * 256.0;
   first -= floor(first / size) * size;
   second = first + 1.0 < size - 0.5 ? first + 1.0 : 0.0;
   /* The texels at its sides are not mixed with those of the opposite, unless it says so */
   edge   = second < 0.5 ? step(p.wrap.zw, 0.5) : 0.0;
   second = edge > 0.5 ? (part > 127.5 ? 1.0 : first) : second;
   first  = edge > 0.5 ? (part > 127.5 ? 0.0 : first - 1.0) : first;
   part   = edge > 0.5 ? (part > 127.5 ? 0.0 : 256.0) : part;

   /* what comes after the left half of the sheet is the right one */
   x      = float4(first.x, second.x, first.x, second.x) + from.x;
   y      = float4(first.y, first.y, second.y, second.y) + from.y;
   row    = step(1023.5, y) * 1024.0;
   x      = (x + row + 0.5) / 2048.0;
   y      = (y - row + sheet * 1024.0 + 0.5) / 2048.0;
   {
      float4 t0 = TEXEL(float2(x.x, y.x));
      float4 t1 = TEXEL(float2(x.y, y.y));
      float4 t2 = TEXEL(float2(x.z, y.z));
      float4 t3 = TEXEL(float2(x.w, y.w));

      l   = STEP(float4(t0.r, t1.r, t2.r, t3.r));
      a   = max(float4(t0.a, t1.a, t2.a, t3.a), step(p.mode.x, 0.5));
   }
   /* One that is not there takes the brightness of its neighbour */
   l.x    = a.x < 0.5 ? l.y : l.x;
   l.y    = a.y < 0.5 ? l.x : l.y;
   l.z    = a.z < 0.5 ? l.w : l.z;
   l.w    = a.w < 0.5 ? l.z : l.w;
   mixed  = l.xz + floor((l.yw - l.xz) * part.x / 256.0);
   there  = (a.xz + (a.yw - a.xz) * part.x / 256.0) * 128.0;
   there  = floor(there + (1.0 / 256.0));
   mixed.x = a.x + a.y < 0.5 ? mixed.y : mixed.x;
   mixed.y = a.z + a.w < 0.5 ? mixed.x : mixed.y;
   return float2(mixed.x + floor((mixed.y - mixed.x) * part.y / 256.0),
         floor(there.x + (there.y - there.x) * part.y / 256.0 + (1.0 / 256.0)));
}

float4 model2_ps(pixel p
#if !SM2
      , float2 at_pixel : VPOS
#endif
      ) : COLOR0
{
   float  z      = p.tex.z;
   float  whole  = floor(log2(z) + (1.0 / 65536.0));
   float  number = floor((z * exp2(-whole) - 1.0) * 128.0 + (1.0 / 1024.0));
   float  lod    = whole * 256.0 + floor(log2(1.0 + number / 128.0) * 256.0 + (1.0 / 256.0)) - floor(p.tex.w + 0.5);
   float  most   = floor(p.mode.y + 0.5);
   float  level  = clamp(floor(lod / 128.0), 0.0, most);
   float2 at     = p.tex.xy * 256.0;
   float  more   = lod > 0.0 && level < most ? floor(frac(lod / 128.0) * 128.0 + 0.5) * 2.0 : 0.0;
   float  small  = lod < 0.0 ? step(0.5, p.mode.w) : 0.0;
   float2 value, next;
   float  light, column;
   float4 keep;

   at     = sign(at) * floor(abs(at));
   more   = small > 0.5 ? min(floor(-lod * p.micro.w + (1.0 / 256.0)), 127.0) : more;
   value  = sample_level(p, at, level, 0.0);
   next   = sample_level(p, at, level + 1.0, small);
   value += floor((next - value) * more / 256.0 + (1.0 / 1024.0));

   /* one kill for the viewport and one for the rest */
   clip(p.sides);
   keep.x = p.look.y > 0.5 ? value.y - 63.5 : 1.0;
#if SM2
   keep.y = p.checker.z > 0.5 ? tex2Dproj(checkerboard, p.checker).x - 0.5 : 1.0;
#else
   keep.y = p.checker.z > 0.5 ? 0.5 - 2.0 * frac((at_pixel.x + at_pixel.y) * 0.5) : 1.0;
#endif
   keep.zw = 1.0;
   clip(keep);

   light  = floor(p.look.x + 0.5);
   column = floor(tex2D(lumas, float2((floor(value.x / 2.0) + 0.5) / 128.0, p.look.z)).r * 255.0 + 0.5);
   column = p.look.y > 0.5 ? min(floor(column * light / 256.0 + (1.0 / 1024.0)), 63.0) : floor(light / 4.0);
   return float4(tex2D(colours, float2((column + 0.5) / 64.0, p.look.w)).bgr, 1.0);
}

float4 model2_lite_ps(pixel_lite p) : COLOR0
{
   float  at     = clamp(log2(p.tex.z) * 2.0 - p.tex.w, 0.0, p.mode.y);
   float  part   = frac(at);
   float  shrink = exp2(part - at);
   float2 v      = abs(frac(p.tex.xy) * p.wrap.xy + p.wrap.zw);
   float2 limit  = p.half_.xy / shrink;
   float  sheet  = abs(p.mode.z - step(0.25, frac((at - part) * 0.5))) * 0.5;
   float2 end    = float2(1.0, 0.5 + sheet);
   float2 other  = float2(1.0, 1.0 - sheet);
   float2 uv, uv1;
   float4 t, keep;
   float  hole, light;

   uv     = end - (p.rect.xy - clamp(v, limit, 1.0 - limit) * p.rect.zw) * shrink;
   limit *= 2.0;
   uv1    = other - (p.rect.xy - clamp(v, limit, 1.0 - limit) * p.rect.zw) * (shrink * 0.5);
   t      = lerp(tex2D(sheets, uv), tex2D(sheets, uv1), part);
   /* without what is white because it is not there */
   hole   = p.mode.x * (1.0 - t.a);
   light  = tex2D(lumas, float2((t.r - hole) / (1.001 - hole) * (120.0 / 128.0) + (0.5 / 128.0), p.look.z)).r;
   keep   = float4(p.sides.xy, min(p.sides.z, p.sides.w), min(0.5 - hole, tex2Dproj(checkerboard, p.checker).x - p.checker.z * 0.5));
   clip(keep);
   return float4(tex2D(colours, float2(light * p.look.x + p.look.y, p.look.w)).bgr, 1.0);
}
