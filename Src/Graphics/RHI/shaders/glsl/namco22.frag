#version 450
#include "scene.inc"
#include "scene_bank.inc"
#include "namco22_bank.inc"
/* A pixel of a polygon of the Namco System 22, or a sprite, or the background, before the text.
 * Alpha is what there is then: 0 none that text is over, 1/2 that, and 1 what is over the text. With
 * view.viewMisc.x it is how much of the colour there is.
 *
 * A look has: 0 the colour of the fog, 2 what all fades to, and how far in the high byte, 4 the factors
 * of polygons, 5 in its high byte how much there is of it, 6 the pen that it is for, more for all of
 * them, 7 the number of a sprite, and 8 the window: left, top, right, bottom */
layout(location = 0) in vec4 v_left;
layout(location = 1) in vec4 v_right;
layout(location = 2) in vec4 v_at;
layout(location = 3) flat in vec4 v_look;
layout(location = 4) flat in vec2 v_more;
layout(location = 0) out vec4 fragColour;

#define IS_TEXTURED   1
#define IS_SHADED     2
#define IS_SUPER      4
#define IS_CUT        8
#define IS_SPRITE     16
#define IS_BACKGROUND 32
#define IS_LIT        64
#define IS_OVER_TEXT  128

ivec3 Mix(ivec3 a, ivec3 b, int factor)
{
   return (a * factor + b * (256 - factor)) >> 8;
}

int Side(int value)
{
   return (value > 32767) ? value - 65536 : value;
}

/* Which pixel of the screen it is. At its sides there can be more of the scene, without text. */
int Screen(ivec2 at)
{
   return (at.x < 0 || at.x > 639) ? -1 : at.y * 640 + at.x;
}

int TextAt(ivec2 at)
{
   int pixel = Screen(at);
   return (pixel < 0) ? 0xFFFF : Word(pixel, 5, 0);
}

int Texel(ivec2 uv, int bank)
{
   int x     = uv.x & 0xFFF;
   int y     = (uv.y & 0xFFF) | bank;
   int entry = ((y << 4) & 0xFFF00) | (x >> 4);
   int tile  = Word(entry, 4, 0);
   int turn  = (Word(entry >> 2, 4, ROW_ATTRIBUTES) >> ((((entry >> 1) & 1) << 3) + ((entry & 1) << 2 ^ 4))) & 15;
   int at;

   x  = ((turn & 4) != 0) ? 15 - (x & 15) : x & 15;
   y  = ((turn & 2) != 0) ? 15 - (y & 15) : y & 15;
   at = ((turn & 8) != 0) ? (x << 4) | y : (y << 4) | x;
   at = (tile << 8) | at;
   return (Word((at >> 1) & 0x1FFFFF, at >> 22, 0) >> ((at & 1) << 3)) & 255;
}

void main()
{
   int bits      = int(v_look.x + 0.5);
   int look      = int(v_more.y + 0.5) * LOOK;
   int pen       = int(v_look.z + 0.5) | (int(v_look.w + 0.5) << 8);
   int fog       = int(v_look.y + 0.5);
   int kind      = int(v_more.x + 0.5);      /* 4 bits of the bank, 4 of a shift and 8 of a mask */
   int texel     = 0;
   int light     = 256;
   ivec2 at      = ivec2(int(floor(v_at.z)), int(floor(v_at.w)));
   float amount  = 1.0;
   float there   = ((bits & IS_OVER_TEXT) != 0) ? 1.0 : 128.0 / 255.0;
   ivec3 rgb, other;

   if ((bits & IS_BACKGROUND) != 0)
   {
      int text = TextAt(at);

      other  = ivec3(Word(TABLE_BACK, 5, ROW_TABLES), Word(TABLE_BACK + 1, 5, ROW_TABLES), 0);
      rgb    = ivec3(other.y, other.x >> 8, other.x & 255);
      if ((bits & IS_SUPER) != 0)
      {
         there = 0.0;
         if (text != 0xFFFF)
            rgb = Text(rgb, TABLE_UNDER, text);
      }
      fragColour = vec4(vec3(rgb) / 255.0, there);
      return;
   }
   if ((bits & IS_CUT) != 0)
   {
      ivec2 first = ivec2(Side(Word(look + 8, 5, ROW_LOOKS)), Word(look + 9, 5, ROW_LOOKS));
      ivec2 last  = ivec2(Side(Word(look + 10, 5, ROW_LOOKS)), Word(look + 11, 5, ROW_LOOKS));

      if (at.x < first.x || at.y < first.y || at.x > last.x || at.y > last.y)
         discard;
   }
   if ((bits & IS_SPRITE) != 0)
   {
      int pixel = Screen(at);

      if (pixel < 0)
         discard;
      if (Word(pixel, 5, ROW_NUMBERS) != Word(look + 7, 5, ROW_LOOKS))
         discard;
      pen   = Word(pixel, 5, ROW_SPRITES);
      texel = pen & 255;
   }
   else if ((bits & (IS_TEXTURED | IS_SHADED)) != 0)
   {
      float wide  = v_at.y - v_at.x;
      vec4 values = v_left;
      vec3 now;

      if (wide > 0.0)
         values = v_left + (v_right - v_left) * clamp((v_at.z - v_at.x) / wide, 0.0, 1.0);
      now = values.yzw / values.x;
      if ((bits & IS_TEXTURED) != 0)
      {
         texel = Texel(ivec2(int(now.x), int(now.y)), (kind & 15) << 12);
         pen   = pen + ((texel >> ((kind >> 4) & 15)) & (kind >> 8));
      }
      if ((bits & IS_SHADED) != 0)
         light = max(int(now.z), 0) << 2;
   }
   rgb = Pen(pen);

   if ((bits & IS_SUPER) != 0)
      rgb = min((rgb * light) >> 8, ivec3(255));
   if (fog != 255)
   {
      int first = Word(look, 5, ROW_LOOKS);
      rgb = Mix(rgb, ivec3(Word(look + 1, 5, ROW_LOOKS), first >> 8, first & 255), fog);
   }
   if ((bits & IS_SUPER) == 0)
      rgb = min((rgb * light) >> 8, ivec3(255));
   else
   {
      int second  = Word(look + 3, 5, ROW_LOOKS);
      int factor  = second >> 8;
      int factors = Word(look + 4, 5, ROW_LOOKS);
      int last    = Word(look + 5, 5, ROW_LOOKS);
      int only    = Word(look + 6, 5, ROW_LOOKS);

      if ((bits & IS_LIT) != 0)
      {
         int text  = TextAt(at);
         int level = (text != 0xFFFF && (text & 0xF0) == 0xF0) ? text & 15 : 15;
         rgb = (rgb * (256 - Word(TABLE_LIGHT + level, 5, ROW_TABLES))) >> 8;
      }
      if (factors != 0xFFFF || (last & 255) != 255)
         rgb = (rgb * ivec3(last & 255, factors >> 8, factors & 255)) >> 8;
      if (factor != 255)
      {
         int first = Word(look + 2, 5, ROW_LOOKS);
         rgb = Mix(rgb, ivec3(second & 255, first >> 8, first & 255), factor);
      }
      if ((last >> 8) != 255 && (only > 255 || only == texel))
         amount = float(last >> 8) / 256.0;
   }
   fragColour = vec4(vec3(rgb) / 255.0, (view.viewMisc.x > 0.5) ? amount : there);
}
