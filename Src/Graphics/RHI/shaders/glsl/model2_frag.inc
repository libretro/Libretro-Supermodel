/* A pixel of a polygon of the Model 2, with the arithmetic of its rasterizer.
 *
 * All that it looks up is in two pages of 16-bit values, 2048 in a row:
 *
 *    0, 1  row 0     the two sheets of textures, as the RAM has them
 *    0     row 512   the brightness of texels: a byte for each two of 256 values,
 *                    for each of 256 materials
 *    0     row 520   the colours: red and green, then blue, for each of 64 levels of
 *                    brightness of 1024
 *    0     row 584   the logarithms of 128 numbers from 1 on, times 256
 */
layout(location = 0) in vec4 v_at;
layout(location = 1) in float v_distance;
layout(location = 2) flat in vec4 v_clip;
layout(location = 3) flat in vec4 v_header;
layout(location = 4) flat in vec2 v_light;
layout(location = 0) out vec4 fragColour;

#define ROW_LIGHT  512
#define ROW_COLOUR 520
#define ROW_LOG    584

uint Lookup(int index, int page, int row)
{
   return BANK_TEXEL(ivec2(index & 2047, row + (index >> 11)), page, 0);
}

/* The right half of a sheet comes after the left in memory, with its upper and
 * lower half swapped */
uint Texel(int sheet, int x, int y)
{
   int column = x;
   int line   = y;
   uint four;

   if (column >= 1024)
   {
      column -= 1024;
      line    = line ^ 1024;
   }
   four = Lookup((((line >> 1) << 9) + (column >> 1)) & 0xFFFFF, sheet, 0);
   return (four >> uint(((~line & 1) << 3) + ((~column & 1) << 2))) & 15u;
}

/* The brightness, 0 to 255, and how much of it is there */
vec2 Sample(int h0, int h2, int level, ivec2 at, bool holes)
{
   ivec2 size   = ivec2(128);
   ivec2 from   = ivec2(((h2 >> 13) & 1) << 7, ((h2 >> 14) & 3) << 7);
   int sheet    = ((h2 >> 12) & 1) ^ 1;
   bvec2 mirror = bvec2((h0 & 0x100) != 0, (h0 & 0x200) != 0);
   ivec2 uv     = at;
   ivec2 part, first, second;
   ivec4 t;
   ivec4 there  = ivec4(128);
   ivec2 row, amount;

   if (level < 0)                         /* the microtexture */
      uv    = uv << (1 << ((h0 >> 10) & 3));
   else
   {
      size  = ivec2(32 << (h0 & 7), 32 << ((h0 >> 3) & 7)) >> level;
      from  = ivec2((((h2 & 63) * 32 - 2048) >> level) & 2047, ((((h2 >> 6) & 31) * 32 - 1024) >> level) & 1023);
      sheet = ((h2 >> 12) ^ level) & 1;
      uv    = uv >> level;
   }
   if (mirror.x && (uv.x & (size.x << 8)) != 0)
      uv.x = ~uv.x;
   if (mirror.y && (uv.y & (size.y << 8)) != 0)
      uv.y = ~uv.y;

   uv     = uv - 128;
   part   = uv & 255;
   first  = (uv >> 8) & (size - 1);
   second = (first + 1) & (size - 1);
   /* The texels at its sides are not mixed with those of the opposite */
   if (second.x == 0 && ((h0 & 0x40) == 0 || mirror.x))
   {
      if (part.x >= 128)
      {
         first.x  = 0;
         second.x = 1;
         part.x   = 0;
      }
      else
      {
         second.x = first.x;
         first.x  = first.x - 1;
         part.x   = 256;
      }
   }
   if (second.y == 0 && ((h0 & 0x80) == 0 || mirror.y))
   {
      if (part.y >= 128)
      {
         first.y  = 0;
         second.y = 1;
         part.y   = 0;
      }
      else
      {
         second.y = first.y;
         first.y  = first.y - 1;
         part.y   = 256;
      }
   }
   first  = first + from;
   second = second + from;
   t      = ivec4(int(Texel(sheet, first.x, first.y)), int(Texel(sheet, second.x, first.y)),
         int(Texel(sheet, first.x, second.y)), int(Texel(sheet, second.x, second.y))) << 4;
   if (holes)
   {
      /* One that is not there takes the brightness of its neighbour */
      if (t.x == 0xF0)
      {
         there.x = 0;
         t.x     = t.y;
      }
      if (t.y == 0xF0)
      {
         there.y = 0;
         t.y     = t.x;
      }
      if (t.z == 0xF0)
      {
         there.z = 0;
         t.z     = t.w;
      }
      if (t.w == 0xF0)
      {
         there.w = 0;
         t.w     = t.z;
      }
   }
   row    = (t.xz + (((t.yw - t.xz) * part.x) >> 8)) & 255;
   amount = (there.xz + (((there.yw - there.xz) * part.x) >> 8)) & 255;
   if (holes)
   {
      if (row.x == 0xF0 && amount.x == 0)
         row.x = row.y;
      if (row.y == 0xF0 && amount.y == 0)
         row.y = row.x;
   }
   return vec2(float((row.x + (((row.y - row.x) * part.y) >> 8)) & 255),
         float((amount.x + (((amount.y - amount.x) * part.y) >> 8)) & 255));
}

ivec2 Mix(vec2 a, vec2 b, int part)
{
   ivec2 from = ivec2(int(a.x), int(a.y));
   ivec2 to   = ivec2(int(b.x), int(b.y));

   return (from + (((to - from) * part) >> 8)) & 255;
}

vec4 Colour(int number, int light)
{
   int index   = ((number << 6) + light) << 1;
   uint first  = Lookup(index, 0, ROW_COLOUR);
   uint second = Lookup(index + 1, 0, ROW_COLOUR);

   return vec4(float(first & 255u), float(first >> 8), float(second & 255u), 255.0) / 255.0;
}

void main()
{
   int h0        = int(v_header.x + 0.5);
   int h2        = int(v_header.z + 0.5);
   int number    = int(v_header.w + 0.5) >> 6;
   int light     = int(v_light.x + 0.5);
   float z       = v_distance;
   vec2 place    = floor(v_at.zw / z);
   bool textured = (h0 & 0x4000) != 0;
   bool holes    = (h0 & 0x2000) != 0;
   bvec2 odd     = bvec2(mod(floor(gl_FragCoord.x), 2.0) > 0.5, mod(floor(gl_FragCoord.y), 2.0) > 0.5);

   if (place.x < v_clip.x || place.y < v_clip.y || place.x > v_clip.z || place.y > v_clip.w)
      discard;
   if ((h0 & 0x8000) != 0 && odd.x != odd.y)
      discard;                            /* every other pixel */
   if (!textured)
   {
      if (holes)
         discard;
      fragColour = Colour(number, light >> 2);
      return;
   }

   {
      ivec2 at     = ivec2(int(v_at.x * 256.0), int(v_at.y * 256.0));
      uint bits    = floatBitsToUint(z) >> 16;
      int most     = min(h0 & 7, (h0 >> 3) & 7) + 4;    /* the level with two texels */
      int lod      = (int(bits >> 7) - 127) * 256 + int(Lookup(int(bits & 127u), 0, ROW_LOG)) - int(floor(v_light.y + 0.5));
      int level    = clamp(lod >> 7, 0, most);
      vec2 first   = Sample(h0, h2, level, at, holes);
      ivec2 value  = ivec2(int(first.x), int(first.y));
      int material = int(v_header.y + 0.5);
      int index;

      if (lod > 0 && level < most)
      {
         int part = (lod & 127) << 1;
         if (part != 0)
            value = Mix(first, Sample(h0, h2, level + 1, at, holes), part);
      }
      else if (lod < 0 && (h0 & 0x1000) != 0)
      {
         int part = min(-lod >> ((h0 >> 10) & 3), 127);
         if (part != 0)
            value = Mix(first, Sample(h0, h2, -1, at, holes), part);
      }
      if (holes && value.y < 64)
         discard;
      index = (material << 7) + (value.x >> 1);
      light = (int((Lookup(index >> 1, 0, ROW_LIGHT) >> uint((index & 1) << 3)) & 255u) * light) >> 8;
      fragColour = Colour(number, min(light, 63));
   }
}
