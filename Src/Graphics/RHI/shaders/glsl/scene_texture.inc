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

/* Where the four channels of the texture's format are in the sixteen bits, and
 * how many bits each has. The same for all texels of a draw, which has them
 * decoded without a branch, and scaled to 1 after they are filtered. */
ivec4 texelShift;
int texelBits     = 4;
uint texelClear   = 0u;      /* the last channel of a transparent texel. Others are opaque then. */
bool texelIsClear = true;    /* there is such a value, or else the last channel is the alpha */

void SetTexelFormat(int type)
{
   if (type == 0)                      /* T1RGB5. The alpha is its highest bit alone. */
   {
      texelShift = ivec4(10, 5, 0, 15);
      texelBits  = 5;
      texelClear = 1u;
   }
   else if (type == 7)                 /* RGBA4 */
   {
      texelShift   = ivec4(12, 8, 4, 0);
      texelIsClear = false;
   }
   else if (type <= 4)                 /* L4A4 and A4L4, low or high byte */
   {
      int low      = (type >= 3) ? 8 : 0;
      texelShift   = ((type & 1) != 0) ? ivec4(low, low, low, low + 4) : ivec4(low + 4, low + 4, low + 4, low);
      texelIsClear = false;
   }
   else if (type <= 6)                 /* L8, low or high byte: white is transparent */
   {
      texelShift = ivec4((type == 6) ? 8 : 0);
      texelBits  = 8;
      texelClear = 255u;
   }
   else                                /* L4, one of four nibbles: white is transparent */
   {
      texelShift = ivec4((type - 8) * 4);
      texelClear = 15u;
   }
}

#if defined(DIRECTX) || defined(METAL)
#define TEXEL_BITS(value, shift, bits) (((value) >> uint(shift)) & ((1u << uint(bits)) - 1u))
#else
#define TEXEL_BITS(value, shift, bits) bitfieldExtract(value, shift, bits)
#endif

vec4 DecodeTexel(uint value)
{
   uint a = TEXEL_BITS(value, texelShift.a, texelBits);
   vec4 c = vec4(float(TEXEL_BITS(value, texelShift.r, texelBits)),
         float(TEXEL_BITS(value, texelShift.g, texelBits)),
         float(TEXEL_BITS(value, texelShift.b, texelBits)), float(a));

   if (texelIsClear)
      c.a = (a == texelClear) ? 0.0 : 255.0;
   return c;
}

/* What the wrap modes other than repeat do to a coordinate */
float WrapCoord(int wrapMode, float u)
{
   if (wrapMode == 1)      /* repeat and clamp */
      return fract(u);
   if (wrapMode >= 2)      /* mirror */
      return (floor(mod(u, 2.0)) > 0.0) ? 1.0 - fract(u) : fract(u);
   return u;
}

/* The two texels a coordinate, in texels, falls between. The sizes are powers of two. */
ivec2 WrapTexels(int wrapMode, int size, int first)
{
   if (wrapMode == 0)
      return ivec2(first, first + 1) & ivec2(size - 1);
   return ivec2(max(first, 0), min(first + 1, size - 1));
}

vec4 texBiLinear(int page, ivec2 wrapMode, ivec2 texSize, ivec2 texPos, vec2 texCoord, int level)
{
   vec2 at    = texCoord * vec2(texSize) - vec2(0.5);
   vec2 whole = floor(at);
   vec2 part  = at - whole;
   ivec2 x    = (WrapTexels(wrapMode.x, texSize.x, int(whole.x)) + ivec2(texPos.x)) & ivec2(2047 >> level);
   ivec2 y    = (WrapTexels(wrapMode.y, texSize.y, int(whole.y)) + ivec2(texPos.y)) & ivec2(1023 >> level);
   vec4 p0q0  = DecodeTexel(BANK_TEXEL(ivec2(x.x, y.x), page, level));
   vec4 p1q0  = DecodeTexel(BANK_TEXEL(ivec2(x.y, y.x), page, level));
   vec4 p0q1  = DecodeTexel(BANK_TEXEL(ivec2(x.x, y.y), page, level));
   vec4 p1q1  = DecodeTexel(BANK_TEXEL(ivec2(x.y, y.y), page, level));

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
   return mix(mix(p0q0, p1q0, part.x), mix(p0q1, p1q1, part.x), part.y);
}

/* @w: 1 / clip space w of the fragment */
vec4 GetTextureValue(vec2 texCoord, float lodBase, float w)
{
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
   vec2 coord     = vec2(WrapCoord(wrapMode.x, texCoord.x), WrapCoord(wrapMode.y, texCoord.y));
   vec4 tex1, tex2;

   SetTexelFormat(TEX_FORMAT);
   tex1 = texBiLinear(page, wrapMode, size >> iLevel, pos >> iLevel, coord, iLevel);
   tex2 = vec4(0.0);

   if (ffL > 0.0)
   {
      tex2  = texBiLinear(page, wrapMode, size >> (iLevel + 1), pos >> (iLevel + 1), coord, iLevel + 1);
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
      tex2  = texBiLinear(1 - page, ivec2(0), ivec2(128), mpos, texCoord * scale, 0);
      blend = -lod * exp2(-float(minLod)) * 0.5;
      blend = min(blend, 0.5);
   }
   tex1     = mix(tex1, tex2, blend);
   tex1.rgb *= (texelBits == 4) ? 1.0 / 15.0 : ((texelBits == 5) ? 1.0 / 31.0 : 1.0 / 255.0);
   tex1.a   *= texelIsClear ? 1.0 / 255.0 : 1.0 / 15.0;

   if (HAS(BIT_INVERTED))
      tex1.rgb = vec3(1.0) - tex1.rgb;
   if (HAS(BIT_ALPHA_TEST) && !HAS(BIT_TRANS_EDGE))
   {
      /* a contour: one bit, and what passes is opaque */
      if (tex1.a < (32.0 / 255.0))
         discard;
      tex1.a = 1.0;
   }
   else if (!HAS(BIT_ALPHA_TEST) && !HAS(BIT_TEXTURE_ALPHA))
      tex1.a = 1.0;
   return tex1;
}
