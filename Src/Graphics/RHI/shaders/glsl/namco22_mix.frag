#version 450
#define BANK_BINDING 2
#include "scene_bank.inc"
#include "namco22_bank.inc"
/* The text over the scene of a Namco System 22 or 23, then the gamma. The scene is stored bottom row first, and with
 * OpenGL the picture is too. What there is of a pixel is in its alpha: see namco22.frag. */
layout(set = 0, binding = 1) uniform sampler2D tex0;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragColour;

float Place(int number)
{
   return float(Word(TABLE_PLACE + number, PAGE_FRAME, ROW_TABLES));
}

void main()
{
   ivec2 pixel = ivec2(int(gl_FragCoord.x), int(gl_FragCoord.y));
   int other   = int(Place(5)) - pixel.y;    /* from the last row */
   bool is_up  = Place(6) > 0.5;
   vec4 scene  = texelFetch(tex0, ivec2(pixel.x, is_up ? pixel.y : other), 0);
   vec2 at     = floor((vec2(float(pixel.x), float(is_up ? other : pixel.y)) + 0.5 - vec2(Place(0), Place(1))) * vec2(640.0, 480.0) / vec2(Place(2), Place(3)));
   float more  = Place(4);                   /* columns at each side of the screen */
   ivec3 rgb   = ivec3(int(scene.x * 255.0 + 0.5), int(scene.y * 255.0 + 0.5), int(scene.z * 255.0 + 0.5));

   if (at.x < -more || at.y < 0.0 || at.x >= 640.0 + more || at.y > 479.0)
      discard;
   if (at.x >= 0.0 && at.x < 640.0 && scene.w > 0.25 && scene.w < 0.75)
   {
      int text = Word(int(at.y) * 640 + int(at.x), PAGE_FRAME, 0);
      if (text != 0xFFFF)
         rgb = Text(rgb, 0, text);
   }
   fragColour = vec4(float(Word(TABLE_GAMMA + rgb.x, PAGE_FRAME, ROW_TABLES)), float(Word(TABLE_GAMMA + 256 + rgb.y, PAGE_FRAME, ROW_TABLES)),
         float(Word(TABLE_GAMMA + 512 + rgb.z, PAGE_FRAME, ROW_TABLES)), 255.0) / 255.0;
}
