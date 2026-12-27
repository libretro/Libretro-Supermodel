/* Two pages of 16-bit values: the Real3D's textures, or all that the Model 2 has in tables */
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
