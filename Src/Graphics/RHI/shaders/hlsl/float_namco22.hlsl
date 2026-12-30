/*
 * The polygons, sprites and text of the Namco System 21, 22 and 23 for what has no
 * integers: Direct3D 9 with shader model 3, and from the same bytecode the assembly
 * programs of the ARB2 renderer. They draw what namco22.vert, namco22.frag and
 * namco22_mix.frag of shaders/glsl do, whose comments say what all is about. What is the
 * same for a whole polygon is taken apart by its vertices, and each kind of draw
 * has a shader without what it does not need. None of them has flow control.
 *
 * The backends have the pages of the memory in three textures of single texels:
 *    frame   1024 x 1024, 8 bits a component: page 0, two values to a texel. The first is
 *            in blue and green, the low byte first, the second in red and alpha.
 *    tiles   2048 x 1024, luminance and alpha: page 1. The low byte is the luminance.
 *    texels  2048 or 4096 x 4096, the same: the pages from 2 on, four below each
 *            other and then the next four beside them.
 *
 * PART: 0 polygons, 1 sprites, 2 the background. SYSTEM: 21, 22 or 23.
 */

float4 vs_screen   : register(c0);        /* a column and a line in clip space, and the first of each */
float4 vs_looks    : register(c1);        /* values of a look by 2, 1 / looks to a row, */
float4 vs_viewport : register(c8);        /* clip space to the viewport's part of the target: scale, offset */

float4 ps_mode     : register(c0);        /* 1 if it blends, pixels of the picture to one of the board, rows of tiles */
float4 ps_place    : register(c1);        /* of the screen in the picture: left column, top row, 1 / size */
float4 ps_side     : register(c2);        /* columns seen at each side, the last row, columns, 1 if rows count from the bottom */
float4 ps_scene    : register(c3);        /* 1 / the picture's size */
float4 ps_mix      : register(c4);        /* of a System 21, 1 each: on, by depth, a driver's, a bitmap */

sampler frame      : register(s0);
sampler tiles      : register(s1);
sampler texels     : register(s2);
sampler scene      : register(s1);

#define ROW_TEXT     0.0
#define ROW_SPRITES  150.0
#define ROW_NUMBERS  300.0
#define ROW_PENS     450.0
#define ROW_TABLES   482.0
#define ROW_LOOKS    486.0
#define ROW_STENCIL  645.0
#define ROW_TURNS    709.0
#define TABLE_UNDER  1536.0
#define TABLE_GAMMA  3072.0
#define TABLE_LIGHT  3840.0
#define TABLE_BACK   3856.0
#define NONE         65535.0

/* The rest of a whole number, which is 0 or more */
#define REST(a, b)   (frac((a) / (b)) * (b))
#define ROUND(a)     floor((a) + 0.5)

struct pixel
{
   float4 left   : TEXCOORD0;             /* 1/z, and u, v and brightness over z */
   float4 right  : TEXCOORD1;
   float4 at     : TEXCOORD2;             /* both ends, and the place on the screen */
   float4 pen    : TEXCOORD3;             /* pen, fog, where the look is */
   float4 is     : TEXCOORD4;             /* 1 each: textured, shaded, super, cut */
   float4 has    : TEXCOORD5;             /* 1 each: lit, over the text, a stencil, half of the pixels */
   float4 tile   : TEXCOORD6;             /* the bank's first row of texels, 1 / shift, one more than the mask */
};

void namco22_vs(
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
   float4 look  = floor(colour.zyxw * 255.0 + 0.5);
   float  right = step(127.5, look.w);
   float  x     = lerp(position.y, position.z, right);
   float4 bits  = floor(look.x / float4(1.0, 2.0, 4.0, 8.0));
   float2 more  = floor(look.x / float2(64.0, 128.0));
   float4 kind  = floor(face_normal.z / float4(1.0, 16.0, 256.0, 65536.0));
   float3 high  = floor(kind.w / float3(1.0, 4.0, 8.0));
   float  row   = floor(texture_np * vs_looks.y);

   o_position = float4(x * vs_screen.x + vs_screen.z, position.x * vs_screen.y + vs_screen.w, position.w, 1.0);
   o_position.xy = o_position.xy * vs_viewport.xy + vs_viewport.zw;
   o.left     = float4(normal, tex_coord.x);
   o.right    = float4(tex_coord.y, fixed_shade, face_normal.xy);
   o.at       = float4(position.y, position.z, x, position.x);
#if SYSTEM == 21
   o.pen      = float4(look.z, look.w - 128.0 * right, REST(kind.x, 256.0), REST(kind.z, 256.0)) / 255.0;
#else
   o.pen      = float4(look.z + 256.0 * (look.w - 128.0 * right), look.y, (texture_np * vs_looks.y - row) * 1024.0, ROW_LOOKS + row);
#endif
   o.is       = REST(bits, 2.0);
   o.has      = float4(REST(more, 2.0), REST(high.yz, 2.0));
   o.tile     = float4(REST(kind.x, 16.0) * 4096.0 + REST(high.x, 2.0) * 65536.0, exp2(-REST(kind.y, 16.0)), REST(kind.z, 256.0) + 1.0, 0.0);
}

/* Two values as four bytes, the low ones first */
float4 pair(float2 at)
{
   return ROUND(tex2Dlod(frame, float4((at + 0.5) / 1024.0, 0.0, 0.0)).zyxw * 255.0);
}

float4 pair_at(float number, float row)
{
   float below = floor(number / 1024.0);
   return pair(float2(number - below * 1024.0, row + below));
}

float2 words(float4 bytes)
{
   return bytes.xz + bytes.yw * 256.0;
}

float word_at(float number, float row)
{
   float  first = floor(number * 0.5);
   float2 both  = words(pair_at(first, row));
   return (number - first * 2.0 > 0.5) ? both.y : both.x;
}

float3 pen_colour(float number)
{
   return pair_at(REST(number, 32768.0), ROW_PENS).zyx;
}

/* What is seen through the text of a pen, or that itself */
float3 through_text(float3 rgb, float table, float text)
{
   float at     = table * 0.5 + REST(text, 256.0) * 3.0;
   float2 first = words(pair_at(at, ROW_TABLES));
   float2 next  = words(pair_at(at + 1.0, ROW_TABLES));
   float2 last  = words(pair_at(at + 2.0, ROW_TABLES));

   return min(floor((float3(first, next.x) + rgb * float3(next.y, last)) / 256.0), 255.0);
}

/* -1 for what is beside the screen */
float screen_pixel(float2 at)
{
   return (at.x < 0.0 || at.x > 639.0) ? -1.0 : at.y * 640.0 + at.x;
}

float text_at(float pixel)
{
   return (pixel < 0.0) ? NONE : word_at(max(pixel, 0.0), ROW_TEXT);
}

float3 blend(float3 a, float3 b, float factor)
{
   return floor((a * factor + b * (256.0 - factor)) / 256.0);
}

float2 whole(float2 a)
{
   return sign(a) * floor(abs(a));
}

/* The number of the texel's pen */
float get_texel(float2 uv, float bank)
{
#if SYSTEM == 23
   float2 tile = float2(floor(REST(uv.x, 4096.0) / 16.0), REST(floor((uv.y + bank) / 16.0), ps_mode.w));
#else
   float2 tile = floor((REST(uv, 4096.0) + float2(0.0, bank)) / 16.0);
#endif
   float  line_ = floor(tile.y / 8.0);
   float2 at    = float2((tile.y - line_ * 8.0) * 256.0 + tile.x, line_);
   float2 name  = ROUND(tex2Dlod(tiles, float4((at + 0.5) / float2(2048.0, 1024.0), 0.0, 0.0)).xw * 255.0);
   float2 inside = REST(uv, 16.0);
   /* how it is turned: a byte for two, whose upper half is that of the first */
   float  four  = floor(tile.x / 4.0);
   float  part  = tile.x - four * 4.0;
   float  below = floor(tile.y / 32.0);
   float  pairs = (tile.y - below * 32.0) * 64.0 + four;
   float2 turns;
   float  turn, number, row;
   float4 is;
   float2 byte_;

   {
      float  both  = floor(pairs * 0.5);
      float4 bytes = pair(float2(both, ROW_TURNS + below));
      turns = (pairs - both * 2.0 > 0.5) ? bytes.zw : bytes.xy;
   }
   turn   = (part > 1.5) ? turns.y : turns.x;
   turn   = (REST(part, 2.0) > 0.5) ? REST(turn, 16.0) : floor(turn / 16.0);
   is     = REST(floor(turn / float4(1.0, 2.0, 4.0, 8.0)), 2.0);
   inside = abs(inside - 15.0 * is.zy);
   inside = (is.w > 0.5) ? inside.yx : inside;

   number = name.x + name.y * 256.0;
#if SYSTEM == 23
   number += is.x * 65536.0;
#endif
   row    = floor(number / 16.0);
   at     = float2((number - row * 16.0) * 128.0 + inside.y * 8.0 + floor(inside.x * 0.5), row);
#if SYSTEM == 23
   {
      float beside = step(4095.5, at.y);
      at  = (at + float2(beside * 2048.0, beside * -4096.0) + 0.5) / 4096.0;
   }
#else
   at     = (at + 0.5) / float2(2048.0, 4096.0);
#endif
   byte_  = tex2Dlod(texels, float4(at, 0.0, 0.0)).xw;
   return ROUND(((REST(inside.x, 2.0) > 0.5) ? byte_.y : byte_.x) * 255.0);
}

float4 namco22_ps(pixel p) : COLOR0
{
#if SYSTEM == 21
   return p.pen;
#else
   float2 at     = floor(p.at.zw);
   float  board  = screen_pixel(at);
   float  over   = step(0.5, p.has.y);
   float  there  = (over > 0.5) ? 1.0 : 128.0 / 255.0;
   float2 where  = ROUND(p.pen.zw);
   float  pen    = ROUND(p.pen.x);
   float  fog    = ROUND(p.pen.y);
   float  texel  = 0.0;
   float  light  = 256.0;
   float  amount = 1.0;
   float4 keep   = 1.0;
   float4 first, second, third;
   float3 rgb;

#if PART == 2
   {
      float text = text_at(board);

      first      = pair(float2(REST(TABLE_BACK * 0.5, 1024.0), ROW_TABLES + 1.0));
      rgb        = first.zyx;
      if (p.is.z > 0.5)
      {
         rgb     = (text < NONE - 0.5) ? through_text(rgb, TABLE_UNDER, text) : rgb;
         there   = 0.0;
      }
      return float4(rgb / 255.0, there);
   }
#else
   first  = pair(where);
   second = pair(where + float2(1.0, 0.0));
   third  = pair(where + float2(2.0, 0.0));
#if PART == 1
   {
      float number = word_at(max(board, 0.0), ROW_NUMBERS);
      float4 name  = pair(where + float2(3.0, 0.0));

      keep.x = board;
      keep.y = 0.5 - abs(number - words(name).y);
      pen    = word_at(max(board, 0.0), ROW_SPRITES);
      texel  = REST(pen, 256.0);
   }
#else
   {
      float  wide   = max(p.at.y - p.at.x, 1.0 / 1048576.0);
      float4 values = p.left + (p.right - p.left) * saturate((p.at.z - p.at.x) / wide);
      float3 now    = values.yzw / values.x;
      float2 uv;

#if SYSTEM == 23
      now += 1.0 / 1024.0;
      {
         /* a place in the stencil without a hole */
         float  column, line_, bits;
         float2 low, high;

         uv     = whole(now.xy);
         line_  = REST(uv.y, 2048.0);
         column = floor(REST(uv.x, 1024.0) / 16.0);
         /* the two bits above the column are or'ed with the lowest ones of the line */
         low    = floor(REST(line_, 4.0) / float2(1.0, 2.0));
         high   = floor(REST(floor(uv.x / 1024.0), 4.0) / float2(1.0, 2.0));
         line_ += dot(max(REST(low, 2.0), REST(high, 2.0)) - REST(low, 2.0), float2(1.0, 2.0));
         bits   = word_at(REST(line_, 32.0) * 64.0 + column, ROW_STENCIL + floor(line_ / 32.0));
         bits   = REST(floor(bits / exp2(15.0 - REST(uv.x, 16.0)) + (1.0 / 65536.0)), 2.0);
         keep.x = (p.has.z > 0.5) ? bits - 0.5 : 1.0;
      }
#else
      uv     = whole(now.xy);
      {
         float4 start = pair(where + float2(4.0, 0.0));
         float4 end   = pair(where + float2(5.0, 0.0));
         float2 a     = words(start);
         float2 b     = words(end);
         float4 inside;

         a.x   -= (a.x > 32767.5) ? 65536.0 : 0.0;
         b.x   -= (b.x > 32767.5) ? 65536.0 : 0.0;
         inside = float4(at - a, b - at) + 0.5;
         keep.x = (p.is.w > 0.5) ? min(min(inside.x, inside.y), min(inside.z, inside.w)) : 1.0;
      }
#endif
      texel  = (p.is.x > 0.5) ? get_texel(uv, ROUND(p.tile.x)) : 0.0;
      pen   += (p.is.x > 0.5) ? REST(floor(texel * p.tile.y + (1.0 / 1024.0)), ROUND(p.tile.z)) : 0.0;
      light  = (p.is.y > 0.5) ? max(floor(now.z), 0.0) * 4.0 : 256.0;
#if SYSTEM == 23
      light  = min(light, 1020.0);
#endif
   }
#endif

   rgb = pen_colour(pen);
   {
      /* 0 fog, 2 the fade, 4 the factors: blue, green, red, and how much there is of it */
      float4 fade    = second;
      float3 part    = float3(third.z, third.y, third.x);
      float  is_part = step(part.x + part.y + part.z, 764.5);
      float  is_over = step(0.5, p.is.z);

      rgb = (is_over > 0.5) ? min(floor(rgb * light / 256.0), 255.0) : rgb;
#if SYSTEM == 23
      rgb = (is_part > 0.5) ? floor(rgb * part / 256.0) : rgb;
#endif
      rgb = (fog < 254.5) ? blend(rgb, first.zyx, fog) : rgb;
#if SYSTEM == 22
      rgb = (is_over > 0.5) ? rgb : min(floor(rgb * light / 256.0), 255.0);
#if PART == 0
      {
         float  text  = text_at(board);
         float  level = REST(text, 256.0);
         float2 dark;

         level = (text < NONE - 0.5 && level > 239.5) ? level - 240.0 : 15.0;
         dark  = words(pair_at(TABLE_LIGHT * 0.5 + floor(level * 0.5), ROW_TABLES));
         rgb   = (p.has.x > 0.5) ? floor(rgb * (256.0 - ((REST(level, 2.0) > 0.5) ? dark.y : dark.x)) / 256.0) : rgb;
      }
#endif
      rgb = (is_part * is_over > 0.5) ? floor(rgb * part / 256.0) : rgb;
#else
      is_over = 1.0;
#endif
      rgb = (is_over > 0.5 && fade.w < 254.5) ? blend(rgb, fade.zyx, fade.w) : rgb;
      {
         float only = words(pair(where + float2(3.0, 0.0))).x;
         float seen = max(step(255.5, only), step(abs(only - texel), 0.5));

#if SYSTEM == 23 && PART == 1
         seen   = max(seen, step(only + 0.5, texel));
#endif
         seen  *= step(third.w, 254.5) * is_over;
         amount = (seen > 0.5) ? third.w / 256.0 : 1.0;
#if SYSTEM == 23 && PART == 0
         {
            /* Every second pixel, of the picture and not of the board */
            float2 dot_ = floor(p.at.zw * ps_mode.yz);
            keep.z = (p.has.w * (1.0 - seen) > 0.5) ? 0.5 - REST(abs(dot_.x + dot_.y), 2.0) : 1.0;
         }
#endif
      }
   }
   rgb /= 255.0;
#if SYSTEM == 23 && PART == 1
   {
      /* What is behind a sprite over the text has that already, but not in the picture */
      float  text   = text_at(board);
      float  table  = REST(text, 256.0) * 3.0;
      float2 one    = words(pair_at(table, ROW_TABLES));
      float2 two    = words(pair_at(table + 1.0, ROW_TABLES));
      float3 more   = float3(one, two.x) / (256.0 * 255.0);
      float  covers = 1.0 - two.y / 256.0 * (1.0 - amount);
      float  is_it  = step(amount, 0.9999) * over * step(text, NONE - 0.5);

      rgb    = (is_it > 0.5) ? (rgb * amount + more * (1.0 - amount)) / covers : rgb;
      amount = (is_it > 0.5) ? covers : amount;
   }
#endif
   clip(keep);
   return float4(rgb, (ps_mode.x > 0.5) ? amount : there);
#endif
#endif
}

/* Two of a sprite's colours are shadows for what is below them, if that is not the background */
float put_sprite(float below, float sprite)
{
   float high   = REST(floor(sprite / 256.0), 16.0);
   float low    = REST(sprite, 256.0);
   float source = (15.0 - high) * 256.0 + low;
   float shadow = ((low < 0.5) ? 16384.0 : 24576.0) + REST(below, 8192.0);

   shadow = (low > 254.5) ? below : shadow;
   shadow = (abs(below - 255.0) < 0.5) ? source : shadow;
   return (low > 254.5 || low < 1.5) ? shadow : source + 4096.0;
}

float4 namco22_mix_ps(float2 at_pixel : VPOS) : COLOR0
{
   float2 place  = floor(at_pixel);
   float  other  = ps_side.y - place.y;
   float  top    = (ps_side.w > 0.5) ? other : place.y;      /* counted from there, */
   float  bottom = (ps_side.w > 0.5) ? place.y : other;      /* and from the bottom, as the scene's rows are */
   float4 seen   = tex2Dlod(scene, float4((float2(place.x, bottom) + 0.5) * ps_scene.xy, 0.0, 0.0));
   float  wide   = ps_side.z;
   float2 at     = floor((float2(place.x, top) + 0.5 - ps_place.xy) * float2(wide, 480.0) * ps_place.zw + 1.0 / 65536.0);
   float4 full   = ROUND(seen * 255.0);
   float4 keep   = float4(at.x + ps_side.x, at.y, wide + ps_side.x - 0.5 - at.x, 479.5 - at.y);
   float  inside = step(-0.5, at.x) * step(at.x, wide - 0.5);
   float3 rgb;

   clip(keep);
#if SYSTEM == 21
   {
      float polygon = full.y * 256.0 + full.x;
      float distant = full.w * 256.0 + full.z;
      float is_map  = step(0.5, ps_mix.w);
      float number  = (inside > 0.5) ? at.y * 496.0 + at.x : 238080.0 + at.y;
      float sprite  = word_at(number, ROW_TEXT);
      float below   = (polygon > 0.5) ? polygon : 255.0;
      float layer, quad_, map, put, driver, tile, low4, near_, pen;

      sprite = (max(inside, is_map) > 0.5) ? sprite : NONE;
      /* a bitmap */
      quad_  = REST(floor(sprite / 8192.0), 4.0);
      map    = ((quad_ < 1.5) ? 16384.0 : 24576.0) + REST(polygon, 8192.0);
      map    = (quad_ < 0.5) ? REST(polygon, 32768.0) : map;
      map    = (polygon < 0.5 || quad_ > 2.5) ? REST(sprite, 8192.0) : map;
      map    = (sprite > 32767.5) ? -1.0 : map;
      /* sprites, of a driver's screen */
      put    = put_sprite(below, sprite);
      layer  = floor(sprite / 4096.0);
      driver = (layer > 14.5 || (layer > 13.5 && polygon < 0.5)) ? put : below;
      /* and of all others */
      layer  = REST(layer, 4.0);
      low4   = REST(floor(put / 256.0), 16.0);
      near_  = word_at(TABLE_LIGHT + low4, ROW_TABLES);
      {
         float high    = floor(put / 4096.0);
         float is_none = step(REST(high, 2.0) + REST(floor(high / 4.0), 2.0), 0.5);
         float is_far  = (polygon > 0.5 && near_ > distant) ? 1.0 : 0.0;
         float hidden  = (layer < 0.5 && ps_mix.y > 0.5 && put > 4095.5) ? max(is_none, is_far) : 0.0;

         tile = (hidden > 0.5) ? below : put;
         tile = ((layer > 0.5 && layer < 1.5) || (layer > 1.5 && layer < 2.5 && polygon > 0.5)) ? below : tile;
      }
      pen    = (ps_mix.z > 0.5) ? driver : tile;
      pen    = (sprite > NONE - 0.5) ? below : pen;
      pen    = (is_map > 0.5) ? map : pen;
      rgb    = pen_colour(max(pen, 0.0));
      rgb    = (ps_mix.x > 0.5 && pen > -0.5) ? rgb : 0.0;
      return float4(rgb / 255.0, 1.0);
   }
#else
   {
      float text = word_at(max(at.y * 640.0 + clamp(at.x, 0.0, 639.0), 0.0), ROW_TEXT);

      rgb   = full.xyz;
      text  = (inside > 0.5 && seen.w > 0.25 && seen.w < 0.75) ? text : NONE;
      rgb   = (text < NONE - 0.5) ? through_text(rgb, 0.0, text) : rgb;
      return float4(float3(word_at(TABLE_GAMMA + rgb.x, ROW_TABLES), word_at(TABLE_GAMMA + 256.0 + rgb.y, ROW_TABLES),
            word_at(TABLE_GAMMA + 512.0 + rgb.z, ROW_TABLES)) / 255.0, 1.0);
   }
#endif
}
