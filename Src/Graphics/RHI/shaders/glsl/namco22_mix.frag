#version 450
#define BANK_BINDING 2
#include "scene_bank.inc"
#include "namco22_bank.inc"
/* The text over the scene of a Namco System 22 or 23, then the gamma, or the sprites of a System 21 and its scene.
 * The scene is stored bottom row first, and with
 * OpenGL the picture is too. What there is of a pixel is in its alpha: see namco22.frag. */
layout(set = 0, binding = 1) uniform sampler2D tex0;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragColour;

float Place(int number)
{
   return float(Word(TABLE_PLACE + number, PAGE_FRAME, ROW_TABLES));
}

/* The bits of place 6 */
#define IS_UP         1
#define IS_SYSTEM_21  2
#define IS_ON         4
#define IS_BY_DEPTH   8
#define IS_DRIVER     16
#define IS_BITMAP     32
#define NO_SPRITE     0xFFFF
#define BACKGROUND    255

/* Two of a sprite's colours are shadows for what is below them, if that is not the background */
int PutSprite(int below, int sprite)
{
   int source = (sprite & 0xFFF) ^ 0xF00;
   int pen    = source & 255;

   if (pen == 255 || pen < 2)
      return (below == BACKGROUND) ? source : (pen == 255) ? below : ((pen == 0) ? 0x4000 : 0x6000) | (below & 0x1FFF);
   return 0x1000 | source;
}

/* See mix() and mix_driver() of Namco21Video.c. @polygon: 0 for none. */
int MixSystem21(int polygon, int distant, int sprite, int bits)
{
   int below = (polygon != 0) ? polygon : BACKGROUND;
   int layer = sprite >> 12;
   int pen;

   if (sprite == NO_SPRITE)
      return below;
   if ((bits & IS_DRIVER) != 0)
      return (layer == 15 || (layer == 14 && polygon == 0)) ? PutSprite(below, sprite) : below;
   layer = layer & 3;
   if (layer == 1 || (layer == 2 && polygon != 0))
      return below;
   pen = PutSprite(below, sprite);
   if (layer == 0 && (bits & IS_BY_DEPTH) != 0 && pen >= 0x1000)
   {
      if ((pen & 0x5000) == 0 || (polygon != 0 && Word(TABLE_FAR + ((pen >> 8) & 15), PAGE_FRAME, ROW_TABLES) > distant))
         return below;
   }
   return pen;
}

/* See mix_bitmap(). -1 for black. */
int MixBitmap(int polygon, int look)
{
   int quad = (look >> 13) & 3;

   if (look >= 0x8000)
      return -1;
   if (polygon == 0 || quad == 3)
      return look & 0x1FFF;
   return (quad == 0) ? polygon & 0x7FFF : ((quad == 1) ? 0x4000 : 0x6000) | (polygon & 0x1FFF);
}

void main()
{
   ivec2 pixel = ivec2(int(gl_FragCoord.x), int(gl_FragCoord.y));
   int other   = int(Place(5)) - pixel.y;    /* from the last row */
   int bits    = int(Place(6));
   bool is_up  = (bits & IS_UP) != 0;
   int wide    = ((bits & IS_SYSTEM_21) != 0) ? 496 : 640;
   vec4 scene  = texelFetch(tex0, ivec2(pixel.x, is_up ? pixel.y : other), 0);
   vec2 at     = floor((vec2(float(pixel.x), float(is_up ? other : pixel.y)) + 0.5 - vec2(Place(0), Place(1))) * vec2(float(wide), 480.0) / vec2(Place(2), Place(3)));
   float more  = Place(4);                   /* columns at each side of the screen */
   ivec4 full  = ivec4(int(scene.x * 255.0 + 0.5), int(scene.y * 255.0 + 0.5), int(scene.z * 255.0 + 0.5), int(scene.w * 255.0 + 0.5));
   ivec3 rgb   = full.xyz;
   bool inside = at.x >= 0.0 && at.x < float(wide);

   if (at.x < -more || at.y < 0.0 || at.x >= float(wide) + more || at.y > 479.0)
      discard;
   if ((bits & IS_SYSTEM_21) != 0)
   {
      int polygon = (full.y << 8) | full.x;
      int sprite  = NO_SPRITE;
      int pen     = -1;

      if (inside)
         sprite   = Word(int(at.y) * 496 + int(at.x), PAGE_FRAME, 0);
      else if ((bits & IS_BITMAP) != 0)
         sprite   = Word(496 * 480 + int(at.y), PAGE_FRAME, 0);
      if ((bits & IS_BITMAP) != 0)
         pen      = MixBitmap(polygon, sprite);
      else
         pen      = MixSystem21(polygon, (full.w << 8) | full.z, sprite, bits);
      rgb        = ivec3(0);
      if ((bits & IS_ON) != 0 && pen >= 0)
         rgb     = Pen(pen);
      fragColour = vec4(vec3(rgb) / 255.0, 1.0);
      return;
   }
   if (inside && scene.w > 0.25 && scene.w < 0.75)
   {
      int text = Word(int(at.y) * 640 + int(at.x), PAGE_FRAME, 0);
      if (text != 0xFFFF)
         rgb = Text(rgb, 0, text);
   }
   fragColour = vec4(float(Word(TABLE_GAMMA + rgb.x, PAGE_FRAME, ROW_TABLES)), float(Word(TABLE_GAMMA + 256 + rgb.y, PAGE_FRAME, ROW_TABLES)),
         float(Word(TABLE_GAMMA + 512 + rgb.z, PAGE_FRAME, ROW_TABLES)), 255.0) / 255.0;
}
