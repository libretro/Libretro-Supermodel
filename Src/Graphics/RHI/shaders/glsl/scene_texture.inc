/* Sampling the Real3D's texture memory: 16-bit texels, decoded by format */
#ifdef METAL
/* Metal: one sheet with the second page below the first, of normalized values,
 * which hold the sixteen bits exactly */
layout(set = 0, binding = 1) uniform sampler2D textureBank;
#define BANK_TEXEL(at, page, level) \
   uint(texelFetch(textureBank, (at) + ivec2(0, (page) * (1024 >> (level))), level).r * 65535.0 + 0.5)
#else
layout(set = 0, binding = 1) uniform usampler2DArray textureBank;
#define BANK_TEXEL(at, page, level) texelFetch(textureBank, ivec3(at, page), level).r
#endif

vec4 ExtractColour(int type, uint value)
{
   vec4 c = vec4(0.0);
   if (type == 0)          /* T1RGB5 */
   {
      c.r    = float((value >> 10) & 0x1Fu);
      c.g    = float((value >> 5) & 0x1Fu);
      c.b    = float(value & 0x1Fu);
      c.rgb *= (1.0 / 31.0);
      c.a    = 1.0 - float((value >> 15) & 0x1u);
   }
   else if (type == 7)     /* RGBA4 */
   {
      c.r = float((value >> 12) & 0xFu);
      c.g = float((value >> 8) & 0xFu);
      c.b = float((value >> 4) & 0xFu);
      c.a = float(value & 0xFu);
      c  *= (1.0 / 15.0);
   }
   else if (type <= 4)     /* L4A4 and A4L4, low or high byte */
   {
      uint b  = (type >= 3) ? (value >> 8) : value;
      float l = float(b & 0xFu);
      float h = float((b >> 4) & 0xFu);
      c  = ((type & 1) != 0) ? vec4(l, l, l, h) : vec4(h, h, h, l);
      c *= (1.0 / 15.0);
   }
   else if (type <= 6)     /* L8, low or high byte: white is transparent */
   {
      c   = vec4(float(((type == 6) ? (value >> 8) : value) & 0xFFu) / 255.0);
      c.a = (c.a == 1.0) ? 0.0 : 1.0;
   }
   else                    /* L4, one of four nibbles: white is transparent */
   {
      c   = vec4(float((value >> (uint(type - 8) * 4u)) & 0xFu) / 15.0);
      c.a = (c.a == 1.0) ? 0.0 : 1.0;
   }
   return c;
}

/* The two texels a coordinate falls between, and the weight of the second */
vec3 LinearTexLocations(int wrapMode, float size, float u)
{
   float texelSize     = 1.0 / size;
   float halfTexelSize = 0.5 / size;
   float u0, u1;
   if (wrapMode == 0)      /* repeat */
   {
      u  = u * size - 0.5;
      u0 = (floor(u) + 0.5) / size;
      u0 = fract(u0);
      u1 = u0 + texelSize;
      u1 = fract(u1);
      return vec3(u0, u1, fract(u));
   }
   if (wrapMode == 1)      /* repeat and clamp */
      u = fract(u);
   else                    /* mirror */
   {
      float odd = floor(mod(u, 2.0));
      u = (odd > 0.0) ? 1.0 - fract(u) : fract(u);
   }
   u  = u * size - 0.5;
   u0 = (floor(u) + 0.5) / size;
   u1 = u0 + texelSize;
   if (u0 < 0.0)
      u0 = 0.0;
   if (u1 >= 1.0)
      u1 = 1.0 - halfTexelSize;
   return vec3(u0, u1, fract(u));
}

vec4 texBiLinear(int type, int page, ivec2 wrapMode, vec2 texSize, ivec2 texPos, vec2 texCoord, int level)
{
   vec3 a    = LinearTexLocations(wrapMode.x, texSize.x, texCoord.x);
   vec3 b    = LinearTexLocations(wrapMode.y, texSize.y, texCoord.y);
   ivec2 mask = ivec2(2047 >> level, 1023 >> level);
   vec2 base = vec2(texPos);
   vec4 p0q0 = ExtractColour(type, BANK_TEXEL(ivec2(vec2(a.x, b.x) * texSize + base) & mask, page, level));
   vec4 p1q0 = ExtractColour(type, BANK_TEXEL(ivec2(vec2(a.y, b.x) * texSize + base) & mask, page, level));
   vec4 p0q1 = ExtractColour(type, BANK_TEXEL(ivec2(vec2(a.x, b.y) * texSize + base) & mask, page, level));
   vec4 p1q1 = ExtractColour(type, BANK_TEXEL(ivec2(vec2(a.y, b.y) * texSize + base) & mask, page, level));

   if (HAS(BIT_ALPHA_TEST))
   {
      /* transparent texels take their neighbours' colour */
      if (p0q0.a > p1q0.a) p1q0.rgb = p0q0.rgb;
      if (p0q0.a > p0q1.a) p0q1.rgb = p0q0.rgb;
      if (p1q0.a > p0q0.a) p0q0.rgb = p1q0.rgb;
      if (p1q0.a > p1q1.a) p1q1.rgb = p1q0.rgb;
      if (p0q1.a > p0q0.a) p0q0.rgb = p0q1.rgb;
      if (p0q1.a > p1q1.a) p1q1.rgb = p0q1.rgb;
      if (p1q1.a > p0q1.a) p0q1.rgb = p1q1.rgb;
      if (p1q1.a > p1q0.a) p1q0.rgb = p1q1.rgb;
   }
   return mix(mix(p0q0, p1q0, a.z), mix(p0q1, p1q1, a.z), b.z);
}

/* @w: 1 / clip space w of the fragment */
vec4 GetTextureValue(vec2 texCoord, float lodBase, float w, float colourAlpha)
{
   int type       = TEX_FORMAT;
   int page       = HAS(BIT_PAGE) ? 1 : 0;
   ivec2 wrapMode = TEX_WRAP;
   ivec2 pos      = ivec2(int(draw.bits.y & 0xFFFFu), int(draw.bits.y >> 16));
   ivec2 size     = ivec2(int(draw.bits.z & 0xFFFFu), int(draw.bits.z >> 16));
   float lod      = -log2(w * w * lodBase);
   /* the Real3D generates levels down to 2 texels */
   float numLevels = floor(log2(min(float(size.x), float(size.y)))) - 1.0;
   float fLevel   = clamp(lod, 0.0, numLevels);
   int iLevel     = int(fLevel);
   float ffL      = fract(fLevel);
   float blend    = 0.0;
   vec4 tex1      = texBiLinear(type, page, wrapMode, vec2(size >> iLevel), pos >> iLevel, texCoord, iLevel);
   vec4 tex2      = vec4(0.0);

   if (ffL > 0.0)
   {
      tex2  = texBiLinear(type, page, wrapMode, vec2(size >> (iLevel + 1)), pos >> (iLevel + 1), texCoord, iLevel + 1);
      blend = ffL;
   }
   else if (HAS(BIT_MICROTEXTURE) && lod < 0.0)
   {
      /* always 128x128, in the other page */
      int id     = MICRO_ID;
      int minLod = MICRO_MIN_LOD;
      float k    = (minLod == 0) ? 2.0 : ((minLod == 1) ? 4.0 : ((minLod == 2) ? 16.0 : 256.0));
      vec2 scale = (vec2(size) / 128.0) * k;
      ivec2 mpos = ivec2((id & 2) * 64, (id & 1) * 128 + ((id >= 4) ? 256 : 0));
      tex2  = texBiLinear(type, 1 - page, ivec2(0), vec2(128.0), mpos, texCoord * scale, 0);
      blend = -lod * exp2(-float(minLod)) * 0.5;
      blend = min(blend, 0.5);
   }
   tex1 = mix(tex1, tex2, blend);

   if (HAS(BIT_INVERTED))
      tex1.rgb = vec3(1.0) - tex1.rgb;
   if (HAS(BIT_ALPHA_TEST) && tex1.a < (32.0 / 255.0))
      discard;
   if (HAS(BIT_TEXTURE_ALPHA))
   {
      if (view.viewMisc.w > 0.0)     /* the opaque pass */
      {
         if (tex1.a < 1.0)
            discard;
      }
      else if ((tex1.a * colourAlpha) >= 1.0)
         discard;
   }
   else if (!HAS(BIT_ALPHA_TEST))
      tex1.a = 1.0;
   return tex1;
}
