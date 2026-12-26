/* What a scene draw reads. The C side is rhi_view_t and rhi_draw_t (rhi.h). */
layout(std140, set = 0, binding = 0) uniform View
{
   mat4 projMat;
   vec4 fogColour;      /* w: fog start */
   vec4 fogParams;      /* density, attenuation, ambient, cota */
   vec4 spotEllipse;
   vec4 spotRange;      /* x: start, y: extent, z: > 0 on step 1.5, w: > 0 clamps the light */
   vec4 spotColour;     /* w: > 0 clamps the sun */
   vec4 spotFogColour;
   vec4 sunVector;      /* w: sun intensity */
   vec4 viewMisc;       /* x: ambient, y: > 0 stores depth as a logarithm, z: clip space y sign, w: > 0 writes edges */
} view;

layout(push_constant) uniform Draw
{
   vec4 model0;         /* rows of the modelview matrix */
   vec4 model1;
   vec4 model2;
   vec4 params;         /* model scale, node alpha, fog intensity, specular value */
   uvec4 bits;          /* x: BIT_*, y: texture x | y << 16, z: width | height << 16, w: see quad.vert */
} draw;

#define BIT_TEXTURED      0x1u
#define BIT_MICROTEXTURE  0x2u
#define BIT_INVERTED      0x4u
#define BIT_TEXTURE_ALPHA 0x8u
#define BIT_ALPHA_TEST    0x10u
#define BIT_LIGHTING      0x20u
#define BIT_SPECULAR      0x40u
#define BIT_FIXED_SHADING 0x80u
#define BIT_SMOOTH        0x100u
#define BIT_TRANSLATOR    0x200u
#define BIT_LAYERED       0x400u
#define BIT_PAGE          0x800u
#define HAS(bit)          ((draw.bits.x & (bit)) != 0u)
#define TEX_FORMAT        int((draw.bits.x >> 12) & 15u)
#define TEX_WRAP          ivec2(int((draw.bits.x >> 16) & 3u), int((draw.bits.x >> 18) & 3u))
#define MICRO_ID          int((draw.bits.x >> 20) & 7u)
#define MICRO_MIN_LOD     int((draw.bits.x >> 23) & 3u)
#define SHININESS         int((draw.bits.x >> 25) & 3u)
#define BIT_SECOND_LAYER  0x10000000u
#define BIT_TRANS_EDGE    0x20000000u
