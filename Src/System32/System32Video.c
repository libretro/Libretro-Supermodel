/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free 
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * System32Video.c
 *
 * The picture of the Sega System 32: see System32Video.h.
 *
 * It is drawn at once, when the vertical blank begins, a line of each layer after the other. Such a line has numbers of
 * colours, 4 bits of which are a pen. Pen 0 is a hole, unless SOLID_PEN_0 is set.
 *
 * Registers of the tilemaps, in the last 256 bytes of the video RAM:
 *    00  what is on, and turned around. 02 and 06 windows, 04 tables of lines.
 *    10  scroll of each tilemap, x and y with fractions. 30 what is in their middle. 40 their pages. 50 zoom.
 *    5C  where the text is. 5E the background. 60 the windows. 88 the pixels. 8E what is off, and has an opaque pen 0.
 */

#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "System32Video.h"

#define BIT(value, n)   ((value) >> (n) & 1)
#define REG(v, at)      ((v)->memory.video_ram[0xFF80 + (at) / 2])
#define SOLID_PEN_0          0x8000
#define NO_SPRITE       0xFFFF
#define LAST_LINE       (SYSTEM32_HEIGHT - 1)
#define MOST_ENTRIES    0x2000
/* How fast sprites are drawn after a wait, which is a guess. Else a list is done at once. */
#define PIXELS_PER_LINE 1024

enum { LETTERS = 0, NBG0, NBG1, NBG2, NBG3, PIXELS, SPRITES, BACKDROP, NUM_LAYERS };

typedef UINT16 plane_t[SYSTEM32_HEIGHT][SYSTEM32_MAX_WIDTH];
typedef UINT8 flags_t[SYSTEM32_HEIGHT][SYSTEM32_MAX_WIDTH];

/* The lowest @bits of it, with a sign */
static INLINE INT32 extend(UINT32 value, int bits)
{
   const UINT32 sign = (UINT32)1 << (bits - 1);
   return (INT32)((value & (sign * 2 - 1)) ^ sign) - (INT32)sign;
}

static INLINE INT32 clamp(INT32 value, INT32 least, INT32 most)
{
   return value < least ? least : value > most ? most : value;
}

/******************************************************************************
 Windows
******************************************************************************/

/* Makes holes in a line: outside of all the @windows, or else inside of any. Two of them can have other ends for each line. */
static void cut_line(const system32_video_t *v, UINT16 *line, int scale, int y, int width, bool is_on, bool inside, unsigned windows)
{
   const bool flip     = BIT(REG(v, 0), 9);
   const UINT16 tables = REG(v, 4);
   const int row       = flip ? LAST_LINE - y : y;
   UINT8 seen[SYSTEM32_MAX_WIDTH];
   int i, x;

   if (!is_on)
      return;
   memset(seen, inside, (size_t)width);
   for (i = 0; i < 5; i++)
   {
      int x1 = REG(v, 0x60 + i * 8) & 0x1FF;
      int x2 = REG(v, 0x64 + i * 8) & 0x1FF;

      if (!BIT(windows, i) || row < (REG(v, 0x62 + i * 8) & 0xFF) || row > (REG(v, 0x66 + i * 8) & 0xFF))
         continue;
      if ((i == 2 || i == 3) && BIT(tables, i + 2))
      {
         const UINT16 *table = &v->memory.video_ram[(tables >> 10) * 0x400 + (i - 2) * 0x100 + row];

         if (table[0] == 0xFFFF || table[0x200] == 0xFFFF)
            continue;
         x1 = table[0] & 0x1FF;
         x2 = table[0x200] & 0x1FF;
      }
      if (flip)
      {
         const int other = width - 1 - x1;
         x1              = width - 1 - x2;
         x2              = other;
      }
      x1 = MAX(x1, 0);
      x2 = MIN(x2, width - 1);
      if (x1 <= x2)
         memset(&seen[x1], !inside, (size_t)(x2 - x1 + 1));
   }
   if (scale == 1)
   {
      for (x = 0; x < width; x++)
         line[x] = (UINT16)(line[x] & (0 - (unsigned)seen[x]));
      return;
   }
   for (x = 0; x < width; x++)
      if (!seen[x])
         memset(&line[x * scale], 0, (size_t)scale * sizeof(*line));
}

/******************************************************************************
 Tilemaps
******************************************************************************/

typedef struct tilemap
{
   const UINT16 *pages[4];               /* of 32 x 16 tiles: the upper left one first, then the one at its right */
   UINT32 bank;
   bool flip_x, flip_y;
   bool has_opaque;                      /* pen 0 is a colour in tiles that say so */
} tilemap_t;

static void get_tilemap(const system32_video_t *v, int n, UINT8 bank, tilemap_t *t)
{
   const UINT16 control = REG(v, 0);
   const bool flip      = BIT(control, 9);
   int i;

   for (i = 0; i < 4; i++)
      t->pages[i] = &v->memory.video_ram[(REG(v, 0x40 + n * 4 + (i & 2)) >> (i & 1) * 8 & 0x7F) << 9];
   t->bank        = v->memory.multi32 ? (bank >> n * 2 & 3) : ((bank & 1) << 1 | BIT(control, 10));
   t->bank      <<= 13;
   t->flip_x      = flip != BIT(control, n);
   t->flip_y      = flip != (BIT(control, n) && !BIT(control, 8));
   t->has_opaque  = BIT(REG(v, 0x8E), 8 + n);
}

static INLINE UINT16 get_pixel(const system32_video_t *v, const tilemap_t *t, UINT16 tile, unsigned x, unsigned y)
{
   const UINT8 *pens = &v->memory.tiles[((t->bank | (tile & 0x1FFF)) & v->memory.tile_mask) << 8];
   const UINT8 pen   = pens[(BIT(tile, 15) ? ~y & 15 : y & 15) << 4 | (BIT(tile, 14) ? ~x & 15 : x & 15)];

   if (pen)
      return (UINT16)(tile & 0x1FF0) | pen;
   return t->has_opaque && BIT(tile, 13) ? (tile & 0x1FF0) | SOLID_PEN_0 : 0;
}

/* A line whose pixels are as large as the board's, a tile after the other: @column is that of its first pixel. Gives whether
 * there is anything in it. */
static bool draw_tiles(const system32_video_t *v, const tilemap_t *t, unsigned column, unsigned row, int width, UINT16 *line)
{
   static const UINT8 nothing[16] = { 0 };
   const UINT16 *const *pages     = &t->pages[row & 0x100 ? 2 : 0];
   const unsigned names           = (row >> 4 & 15) << 5;
   const unsigned turned          = t->flip_x ? 15 : 0;
   bool is_there                  = false;
   int x                          = 0;

   while (x < width)
   {
      const UINT16 tile   = pages[column >> 9 & 1][names | (column >> 4 & 31)];
      const UINT8 *pens   = &v->memory.tiles[((t->bank | (tile & 0x1FFF)) & v->memory.tile_mask) << 8
                                             | (BIT(tile, 15) ? ~row & 15 : row & 15) << 4];
      const UINT16 colour = tile & 0x1FF0;
      const UINT16 hole   = t->has_opaque && BIT(tile, 13) ? colour | SOLID_PEN_0 : 0;
      unsigned from       = (column ^ turned) & 15;      /* 0 is where the line gets to the tile */
      const int count     = MIN(16 - (int)from, width - x);
      const unsigned flip = (BIT(tile, 14) ? 15 : 0) ^ turned;

      if (!hole && !memcmp(pens, nothing, sizeof(nothing)))
         memset(&line[x], 0, (size_t)count * sizeof(*line));
      else
      {
         const int end    = x + count;
         UINT16 *to       = &line[x];

         is_there         = true;
         if (count == 16)
         {
            UINT8 row_pens[16];
            int i;

            for (i = 0; i < 16; i++)
               row_pens[i] = pens[(unsigned)i ^ flip];
            for (i = 0; i < 16; i++)
               to[i]       = row_pens[i] ? (UINT16)(colour | row_pens[i]) : hole;
         }
         else
            for (; to < &line[end]; from++)
            {
               const UINT8 pen = pens[from ^ flip];
               *to++           = pen ? (UINT16)(colour | pen) : hole;
            }
      }
      x                  += count;
      column             += (unsigned)(turned ? -count : count);
   }
   return is_there;
}

static bool is_zoomed(const system32_video_t *v, int n)
{
   return (REG(v, 0x50 + n * 4) & 0xFFF) != 0x200 || (BIT(REG(v, 0), 14) && (REG(v, 0x52 + n * 4) & 0xFFF) != 0x200);
}

/* The row of a zoomed tilemap that is seen in a line of the picture, which is the @part of @scale lines for one of the board */
static unsigned find_zoomed_row(const system32_video_t *v, int n, int scale, int y, int part)
{
   const UINT16 control = REG(v, 0);
   const int step_x     = MAX(REG(v, 0x50 + n * 4) & 0xFFF, 0x80);
   const int step_y     = BIT(control, 14) ? MAX(REG(v, 0x52 + n * 4) & 0xFFF, 0x80) : step_x;
   const bool flip_y    = BIT(control, 9) != (BIT(control, n) && !BIT(control, 8));
   /* with 20 bits of a fraction */
   UINT32 by            = ((UINT32)0x200 << 20) / (UINT32)step_y;
   UINT32 at            = (UINT32)(REG(v, 0x16 + n * 8) & 0x1FF) << 20 | (UINT32)(REG(v, 0x14 + n * 8) & 0xFE00) << 4;

   at                  -= (UINT32)extend(REG(v, 0x32 + n * 4), step_y != 0x200 ? 10 : 9) * by;
   if (flip_y)
   {
      at               += LAST_LINE * by;
      by                = 0 - by;
   }
   /* The first part is where the board looks, and the last one if the picture is turned around */
   at                  += (UINT32)y * by;
   at                  += flip_y ? (0 - by) * (UINT32)(scale - 1 - part) / (UINT32)scale : by * (UINT32)part / (UINT32)scale;
   return at >> 20 & 0x1FF;
}

/* @scale: pixels of the line for each of the board's. @row: of the tilemap. */
static bool draw_zoomed(const system32_video_t *v, int n, int scale, unsigned row, int width, UINT8 bank, UINT16 *line)
{
   const int step_x = MAX(REG(v, 0x50 + n * 4) & 0xFFF, 0x80);
   /* with 20 bits of a fraction */
   UINT32 by_x      = ((UINT32)0x200 << 20) / (UINT32)step_x;
   UINT32 at_x      = (UINT32)(REG(v, 0x12 + n * 8) & 0x3FF) << 20 | (UINT32)(REG(v, 0x10 + n * 8) & 0xFF00) << 4;
   const UINT16 *const *pages;
   tilemap_t t;
   UINT32 parts[SYSTEM32_MAX_SCALE];
   int x, i;

   get_tilemap(v, n, bank, &t);
   at_x    -= (UINT32)extend(REG(v, 0x30 + n * 4), step_x != 0x200 ? 10 : 9) * by_x;
   if (t.flip_x)
   {
      at_x += (UINT32)(width - 1) * by_x;
      by_x  = 0 - by_x;
   }
   /* As with the rows */
   for (i = 0; i < scale; i++)
      parts[i] = t.flip_x ? (0 - by_x) * (UINT32)(scale - 1 - i) / (UINT32)scale : by_x * (UINT32)i / (UINT32)scale;
   if (scale == 1 && step_x == 0x200)
      return draw_tiles(v, &t, at_x >> 20, row, width, line);
   pages    = &t.pages[row >> 8 ? 2 : 0];
   row     &= 0xFF;
   for (x = 0; x < width; x++, at_x += by_x)
      for (i = 0; i < scale; i++)
      {
         const unsigned column = (at_x + parts[i]) >> 20 & 0x3FF;
         *line++ = get_pixel(v, &t, pages[column >> 9][(row >> 4) << 5 | (column >> 4 & 31)], column, row);
      }
   return true;
}

static bool draw_scrolled(const system32_video_t *v, int n, int y, int width, UINT8 bank, UINT16 *line)
{
   const UINT16 control = REG(v, 4);
   const UINT16 *table  = &v->memory.video_ram[(control >> 10) * 0x400 + (n - 2) * 0x100];
   const bool has_table = !BIT(control, n + 2);
   unsigned column      = (REG(v, 0x12 + n * 8) & 0x3FFu) - (REG(v, 0x30 + n * 4) & 0x1FFu);
   unsigned row         = REG(v, 0x16 + n * 8) & 0x1FF;
   tilemap_t t;
   int from;

   get_tilemap(v, n, bank, &t);
   from      = t.flip_y ? LAST_LINE - y : y;
   if (t.flip_x)
      column += (unsigned)width - 1;
   if (has_table && BIT(control, n - 2))
      column += table[from];
   row       += has_table && BIT(control, n) ? table[0x200 + from] : (unsigned)from;
   return draw_tiles(v, &t, column, row, width, line);
}

/* Tiles of 8 x 8, which are in the video RAM too */
static bool draw_text(const system32_video_t *v, int y, int width, UINT16 *line)
{
   const UINT16 *ram     = v->memory.video_ram;
   const UINT16 control  = REG(v, 0x5C);
   const bool flip       = BIT(REG(v, 0), 9);
   const unsigned row    = (unsigned)(flip ? LAST_LINE - y : y);
   const UINT16 *names   = &ram[(control >> 4 & 31) << 11 | row >> 3 << 6];
   const unsigned first  = (control & 7u) << 9;
   bool is_there         = false;
   int x, i;

   /* The width is one of whole tiles */
   for (x = 0; x < width; x += 8)
   {
      const UINT16 name     = names[x >> 3];
      const UINT16 *pixels  = &ram[(first | (name & 0x1FF)) << 4 | (row & 7) << 1];
      const UINT16 colour   = (UINT16)(name >> 9 << 4);
      UINT16 *to            = &line[flip ? width - 1 - x : x];
      UINT32 both           = pixels[0] | (UINT32)pixels[1] << 16;

      if (!both)
      {
         memset(&line[flip ? width - 8 - x : x], 0, 8 * sizeof(*line));
         continue;
      }
      is_there              = true;
      /* the first of two is the upper half of a byte, and the first byte is the lower one */
      both                  = (both >> 4 & 0x0F0F0F0F) | (both & 0x0F0F0F0F) << 4;
      for (i = 0; i < 8; i++, both >>= 4, to += flip ? -1 : 1)
         *to                = both & 15 ? (UINT16)(colour | (both & 15)) : 0;
   }
   return is_there;
}

static bool draw_bitmap(const system32_video_t *v, int y, int width, UINT16 *line)
{
   const UINT16 *ram     = v->memory.video_ram;
   const bool is_wide    = BIT(REG(v, 0), 11);
   const unsigned mask   = is_wide ? 0xFF : 15;
   const unsigned colour = (UINT32)REG(v, 0x8C) << 4 & 0x1FF0 & ~mask;
   const unsigned row    = (unsigned)y + (REG(v, 0x8A) & 0x1FF);
   const unsigned left   = REG(v, 0x88) & 0x1FF;
   UINT32 any            = 0;
   int x;

   ram += is_wide ? (row & 0xFF) << 8 : (row & 0x1FF) << 7;
   if (is_wide)
      for (x = 0; x < width; x++)
      {
         const unsigned column = ((unsigned)x + left) & 0x1FF;
         const unsigned pen    = ram[column >> 1] >> (column & 1) * 8 & 0xFF;

         line[x]               = pen ? (UINT16)(colour | pen) : 0;
         any                  |= pen;
      }
   else
      for (x = 0; x < width; x++)
      {
         const unsigned column = ((unsigned)x + left) & 0x1FF;
         const unsigned pen    = ram[column >> 2] >> (column & 3) * 4 & 15;

         line[x]               = pen ? (UINT16)(colour | pen) : 0;
         any                  |= pen;
      }
   return any != 0;
}

static UINT16 get_background(const system32_video_t *v, int y)
{
   const UINT16 control = REG(v, 0x5E);
   const int row        = BIT(REG(v, 0), 9) ? LAST_LINE - y : y;

   return (UINT16)((control & 0x1E00) | (BIT(control, 15) ? (control + row) & 0x1FF : 0));
}

/******************************************************************************
 Sprites

 A list of entries of 8 words, whose first has in its upper 2 bits what it is: 0 a sprite, 1 what sprites are cut to,
 2 a jump, 3 the end. A sprite:
    0  13 its pens stand for colours of a table, 12 which comes after it, 11 a shadow, 10 it is in the sprite RAM, 9 8 bits,
       8 pen 15 is a colour, 7 upside down, 6 mirrored, 5 and 4 the jump moves it, 3 and 1 where its place is
    1  its height and width, 2 and 3 those on the screen, and the bank
    4  y, 5 x, 6 where it begins, 7 its colours
******************************************************************************/

static UINT32 get_pixels(const system32_video_t *v, bool in_ram, UINT32 bank, UINT32 at)
{
   if (in_ram)
   {
      const UINT16 *ram = &v->memory.sprite_ram[(at & (SYSTEM32_SPRITE_WORDS / 2 - 1)) * 2];
      const UINT32 both = (UINT32)ram[0] << 16 | ram[1];
      return (both << 8 & 0xFF00FF00) | (both >> 8 & 0xFF00FF);
   }
   return v->memory.sprites[bank << 20 | (at & 0xFFFFF)];
}

static int find_start(UINT32 how, int at, int size)
{
   return how == 2 ? at : how == 1 ? at - (size - 1) : at - (size - 1) / 2;
}

typedef struct sprite
{
   UINT16 colours[256];                  /* what a pen gives */
   UINT8 kinds[2][256];                  /* 0 nothing, 1 a colour, 2 a shadow: in the middle of a word, and at both of its ends */
   int clip_in[2], clip_out[2];
   int clip_out_rows[2];
   UINT32 by;                            /* pixels of it to one of the screen, with 16 bits of a fraction */
   int step;                             /* 1, or -1 */
   int last;                             /* of its pixels in a row the board gets to. What is behind that is not meant to be seen. */
   int end;                              /* the pen that ends a row, or 0 */
   UINT32 bank;
   bool in_ram, is_wide, blends;
   bool is_shadow;                       /* if it is anything */
   bool is_empty;                        /* pen 0 is nothing anywhere */
} sprite_t;

static void draw_row(const system32_video_t *v, const sprite_t *s, UINT32 at, int x, int end, bool has_hole, UINT16 *pixels,
      UINT8 *blended)
{
   const int bits      = s->is_wide ? 8 : 4;
   const int shift     = s->is_wide ? 2 : 3;
   const unsigned last = s->is_wide ? 3 : 7;
   const unsigned ends = s->is_wide ? 0x09 : 0x81;
   const UINT32 mask   = s->is_wide ? 0xFF : 15;
   const int step      = s->step;
   /* What can be seen is from pixel @i on, and before @count */
   const int first     = MAX(step > 0 ? s->clip_in[0] - x : x - s->clip_in[1], 0);
   int count           = step > 0 ? MIN(end, s->clip_in[1] + 1) - x : x - MAX(end, s->clip_in[0] - 1);
   int i               = 0;
   UINT32 number       = 0;              /* of the word */
   UINT32 passed       = 0;              /* where the pixel is in the row, which is the same for all those that are left out */

   if (first >= count)
      return;
   i                   = first;
   passed              = (UINT32)first * s->by;
   x                  += first * step;
   for (;;)
   {
      const UINT32 wanted = passed >> (16 + shift);
      UINT32 word         = get_pixels(v, s->in_ram, s->bank, at + number);
      UINT32 limit;

      /* One that ends the row can be before the first that is wanted */
      while (number < wanted)
      {
         if (s->end && (int)(word & mask) == s->end)
            return;
         word             = get_pixels(v, s->in_ram, s->bank, at + ++number);
      }
      limit               = (number + 1) << (16 + shift);
      if (!word && s->is_empty)
         for (; passed < limit && i < count; i++)
         {
            passed       += s->by;
            x            += step;
         }
      else
         for (; passed < limit && i < count; i++, passed += s->by, x += step)
         {
            const unsigned place = passed >> 16 & last;
            const unsigned pen   = word >> (last - place) * bits & mask;
            const int kind       = s->kinds[ends >> place & 1][pen];

            if (!kind || (has_hole && x >= s->clip_out[0] && x <= s->clip_out[1]))
               continue;
            if (kind == 2)
               pixels[x] &= 0x7FFF;
            else
            {
               pixels[x]  = s->colours[pen];
               blended[x] = s->blends;
            }
         }
      if (i >= count || (s->end && (int)(word & mask) == s->end))
         return;
      number++;
   }
}

/* Pixels of a row that are next to each other and there */
typedef struct span
{
   INT16 from, to;
} span_t;

/* A row has at most 63 words, of 8 pixels */
#define MOST_SPANS 512

static INLINE int add_span(span_t *spans, int count, int step, int from, int to)
{
   if (count && step > 0 && spans[count - 1].to + 1 == from)
      spans[count - 1].to   = (INT16)to;
   else if (count && step < 0 && spans[count - 1].from - 1 == to)
      spans[count - 1].from = (INT16)from;
   else
   {
      spans[count].from     = (INT16)from;
      spans[count].to       = (INT16)to;
      return count + 1;
   }
   return count;
}

/* A row as draw_row() has it, with the pixels at @scale: @x and @end as well. It is the same for several rows of the picture.
 * Gives how many @spans of it can be seen. What goes there is in @values, unless it is a shadow. */
static int find_row(const system32_video_t *v, const sprite_t *s, UINT32 at, int scale, int x, int end, UINT32 *values, span_t *spans)
{
   const int bits      = s->is_wide ? 8 : 4;
   const int shift     = s->is_wide ? 2 : 3;
   const int last      = s->is_wide ? 3 : 7;
   const unsigned ends = s->is_wide ? 0x09 : 0x81;
   const UINT32 mask   = s->is_wide ? 0xFF : 15;
   const UINT32 whole  = (UINT32)0x10000 * (UINT32)scale;
   const int step      = s->step;
   const int least     = s->clip_in[0] * scale;
   const int most      = s->clip_in[1] * scale + scale - 1;
   const int first     = MAX(step > 0 ? least - x : x - most, 0);
   const int each      = (int)(whole / s->by);
   const UINT32 rest   = whole % s->by;
   const UINT32 blends = (UINT32)s->blends << 16;
   int left            = (step > 0 ? MIN(end, most + 1) - x : x - MAX(end, least - 1)) - first;
   int count           = 0;
   int word_number     = 0;
   int number;                           /* of the sprite's pixel */
   UINT32 passed, word;

   if (left <= 0)
      return 0;
   x                  += first * step;
   {
      const UINT64 before = (UINT64)(unsigned)first * s->by;

      number              = (int)(before / whole);
      passed              = (UINT32)(before % whole);
   }
   word                = get_pixels(v, s->in_ram, s->bank, at);
   if (s->by >= whole)
   {
      /* Each pixel of the picture is another one of the sprite */
      const int more    = (int)(s->by / whole);
      const UINT32 over = s->by % whole;

      for (; left > 0; left--, x += step)
      {
         const int here = MIN(number, s->last);
         unsigned pen;

         while (word_number < here >> shift)
         {
            if (s->end && (int)(word & mask) == s->end)
               return count;
            word        = get_pixels(v, s->in_ram, s->bank, at + (UINT32)++word_number);
         }
         pen            = word >> (last - (here & last)) * bits & mask;
         if (s->kinds[ends >> (here & last) & 1][pen])
         {
            values[x]   = s->colours[pen] | blends;
            count       = add_span(spans, count, step, x, x);
         }
         number        += more;
         passed        += over;
         if (passed >= whole)
         {
            passed     -= whole;
            number++;
         }
      }
      return count;
   }
   if (number >= s->last)
   {
      number            = s->last;
      passed            = 0;
   }
   for (; left > 0; number++)
   {
      const int place   = number & last;
      unsigned pen;
      int wide;

      while (word_number < number >> shift)
      {
         if (s->end && (int)(word & mask) == s->end)
            return count;
         word           = get_pixels(v, s->in_ram, s->bank, at + (UINT32)++word_number);
      }
      /* As many steps as there are until all of the pixel has passed */
      if (number == s->last)
         wide           = left;
      else if (passed < s->by)
      {
         wide           = each + (passed < rest);
         passed         = passed < rest ? passed + s->by - rest : passed - rest;
      }
      else
      {
         wide           = (int)((whole - passed + s->by - 1) / s->by);
         passed        += (UINT32)wide * s->by - whole;
      }
      wide              = MIN(wide, left);
      left             -= wide;
      pen               = word >> (last - place) * bits & mask;
      if (s->kinds[ends >> place & 1][pen])
      {
         const UINT32 value = s->colours[pen] | blends;
         const int from     = step > 0 ? x : x - wide + 1;
         UINT32 *to         = &values[from];
         int i;

         for (i = 0; i < wide; i++)
            to[i]           = value;
         count              = add_span(spans, count, step, from, from + wide - 1);
      }
      x                += step * wide;
   }
   return count;
}

/* The sprites of a list are drawn from the last one to the first, as most of their pixels are under others: a bit for each
 * pixel of a row says that there is one already. Another says that one is in a shadow, whatever it will be. */
#define ROW_WORDS(scale) (SYSTEM32_MAX_WIDTH / 32 * (scale))

/* The bits of a word for the pixels @from to @to, of which there are some in it */
static INLINE UINT32 get_bits(int word, int from, int to)
{
   const int first = MAX(from - word * 32, 0);
   const int last  = MIN(to - word * 32, 31);

   return (UINT32)0xFFFFFFFF << first & (UINT32)0xFFFFFFFF >> (31 - last);
}

static bool is_covered(const UINT32 *cover, int from, int to)
{
   int word;

   for (word = from >> 5; word <= to >> 5; word++)
      if (get_bits(word, from, to) & ~cover[word])
         return false;
   return true;
}

/* What of a row is from @least to @most. @shade is NULL if there are no shadows. */
static INLINE void put_row(UINT32 *pixels, const UINT32 *values, const span_t *spans, int count, int least, int most,
      UINT32 *cover, UINT32 *shade, bool is_shadow)
{
   for (; count > 0; count--, spans++)
   {
      const int from = MAX(spans->from, least);
      const int to   = MIN(spans->to, most);
      int word;

      if (from > to)
         continue;
      for (word = from >> 5; word <= to >> 5; word++)
      {
         const UINT32 bits = get_bits(word, from, to);
         const UINT32 left = bits & ~cover[word];
         const int end     = MIN(to, word * 32 + 31);
         int x             = MAX(from, word * 32);

         if (!left)
            continue;
         if (is_shadow)
         {
            shade[word]   |= left;
            continue;
         }
         cover[word]      |= bits;
         if (shade && (shade[word] & left))
         {
            for (; x <= end; x++)
               if (left >> (x & 31) & 1)
                  pixels[x] = shade[word] >> (x & 31) & 1 ? values[x] & ~(UINT32)0x8000 : values[x];
         }
         else if (left == bits)
            for (; x <= end; x++)
               pixels[x]  = values[x];
         else
            for (; x <= end; x++)
               if (left >> (x & 31) & 1)
                  pixels[x] = values[x];
      }
   }
}

/* All of a sprite: its rows from @y on, each from @x to @end, in pixels of the board. The scale comes when it is drawn. */
typedef struct system32_fine_job
{
   sprite_t sprite;
   UINT32 *pixels;
   UINT32 at;
   UINT32 row_step;
   int words;
   int x, end, y, height;
   int by;                               /* 1, or -1 */
   int top, bottom;                      /* that it is cut to */
   int last;                             /* of its rows the board gets to */
} fine_job_t;

#define MOST_JOBS  256
#define BAND_LINES 16
#define BANDS      (SYSTEM32_HEIGHT / BAND_LINES)

/* What of it is in the rows @first to @last of the picture with the scale */
static void draw_fine(const system32_video_t *v, const fine_job_t *job, const system32_lines_t *lines, UINT32 *shade, int first,
      int last)
{
   const sprite_t *s  = &job->sprite;
   const int scale    = v->scale;
   const UINT32 whole = (UINT32)0x10000 * (UINT32)scale;
   const int pitch    = SYSTEM32_MAX_WIDTH * scale;
   const int x        = s->step > 0 ? job->x * scale : job->x * scale + scale - 1;
   const int end      = s->step > 0 ? job->end * scale : job->end * scale + scale - 1;
   const int left     = s->clip_out[0] * scale;
   const int right    = s->clip_out[1] * scale + scale - 1;
   /* Its first and last columns that can be seen */
   const int least    = MAX(s->step > 0 ? x : end + 1, s->clip_in[0] * scale);
   const int most     = MIN(s->step > 0 ? end - 1 : x, s->clip_in[1] * scale + scale - 1);
   const int words    = ROW_WORDS(scale);
   const int start    = first;
   int y              = job->by > 0 ? job->y * scale : job->y * scale + scale - 1;
   int number;                           /* of the sprite's row */
   bool is_known      = false;
   int count          = 0;
   span_t spans[MOST_SPANS];
   UINT64 passed;
   int i, to;

   first              = MAX(first, job->top * scale);
   last               = MIN(last, job->bottom * scale + scale - 1);
   i                  = MAX(job->by > 0 ? first - y : y - last, 0);
   to                 = MIN(job->by > 0 ? last - y : y - first, job->height * scale - 1);
   if (i > to || least > most)
      return;
   y                 += i * job->by;
   passed             = (UINT64)(unsigned)i * job->row_step;
   number             = MIN((int)(passed / whole), job->last);
   passed            %= whole;
   for (; i <= to; i++, y += job->by)
   {
      UINT32 *cover   = &lines->cover[(y - start) * words];
      UINT32 *shaded  = shade ? &shade[(y - start) * words] : NULL;

      if (!is_covered(cover, least, most))
      {
         const int line  = y / scale;
         const bool hole = line >= s->clip_out_rows[0] && line <= s->clip_out_rows[1] && left <= right;
         UINT32 *row     = &job->pixels[y * pitch];

         if (!is_known)
            count        = find_row(v, s, job->at + (UINT32)(job->words * number), scale, x, end, lines->values, spans);
         is_known        = true;
         put_row(row, lines->values, spans, count, 0, hole ? left - 1 : pitch - 1, cover, shaded, s->is_shadow);
         if (hole)
            put_row(row, lines->values, spans, count, right + 1, pitch - 1, cover, shaded, s->is_shadow);
      }
      passed         += job->row_step;
      if (passed >= whole)
      {
         is_known     = is_known && number >= job->last;
         number       = MIN(number + (int)((UINT32)passed / whole), job->last);
         passed       = (UINT32)passed % whole;
      }
   }
}

static void draw_job_band(void *data, int band, int thread)
{
   const system32_video_t *v     = (const system32_video_t *)data;
   const system32_lines_t *lines = &v->lines[thread];
   const int scale               = v->scale;
   const int pitch               = SYSTEM32_MAX_WIDTH * scale;
   const int rows                = BAND_LINES * scale;
   const int words               = ROW_WORDS(scale) * rows;
   const int first               = band * rows;
   UINT32 *shade                 = lines->cover + words;
   UINT32 *pixels                = v->jobs[v->job_count - 1].pixels;
   UINT32 *other                 = NULL;   /* those of the other screen */
   int i, x;

   for (; pixels; pixels = other, other = NULL)
   {
      bool has_shadows           = false;

      for (i = 0; i < v->job_count; i++)
         if (v->jobs[i].pixels == pixels)
            has_shadows         |= v->jobs[i].sprite.is_shadow;
      memset(lines->cover, 0, (size_t)(has_shadows ? words * 2 : words) * sizeof(UINT32));
      for (i = v->job_count - 1; i >= 0; i--)
         if (v->jobs[i].pixels == pixels)
            draw_fine(v, &v->jobs[i], lines, has_shadows ? shade : NULL, first, first + rows - 1);
      if (has_shadows)
         for (i = 0; i < words; i++)
         {
            /* On what was there before */
            const UINT32 left    = shade[i] & ~lines->cover[i];

            if (left)
            {
               UINT32 *row       = &pixels[(first + i / ROW_WORDS(scale)) * pitch + i % ROW_WORDS(scale) * 32];

               for (x = 0; x < 32; x++)
                  if (left >> x & 1)
                     row[x]     &= ~(UINT32)0x8000;
            }
         }
      /* The other screen comes in a second round */
      if (pixels == v->jobs[v->job_count - 1].pixels)
         for (i = 0; i < v->job_count && !other; i++)
            if (v->jobs[i].pixels != pixels)
               other = v->jobs[i].pixels;
   }
}

/* While their pixels in the sprite RAM are still the same */
static void draw_jobs(system32_video_t *v)
{
   if (v->job_count)
      board_bands_run(v->bands, draw_job_band, v, BANDS);
   v->job_count = 0;
}

/* What a pen of a sprite is */
static void get_colours(const system32_video_t *v, const UINT16 *entry, bool separate, sprite_t *s)
{
   static const UINT16 holes[7]  = { 0x7FFF, 0x3FFF, 0x1FFF, 0x0FFF, 0x07FF, 0x03FF };
   const UINT8 *control          = v->state.latched;
   const unsigned mode4          = control[4] & 3;
   const unsigned mode5          = control[5] & 3;
   const int kind                = BIT(entry[0], 11) && BIT(control[5], 0) ? 2 : 1;
   const unsigned pens           = s->is_wide ? 256 : 16;
   const UINT16 *table           = NULL;
   unsigned colour               = entry[7] & (s->is_wide ? 0x7F00 : 0x7FF0);
   unsigned hole                 = holes[(mode4 == 3 ? 2 : mode4 != 0) + mode5];
   unsigned i;

   if (BIT(entry[0], 13))
      table = BIT(entry[0], 12) ? &entry[8] : &v->memory.sprite_ram[8 * (entry[7] & 0x1FFF)];
   s->is_shadow = kind == 2;
   if (s->is_wide)
      hole  &= 0xFFF0;
   colour   |= separate ? 0x8000 : entry[7] & 0x8000;
   for (i = 0; i < pens; i++)
   {
      if (!table)
      {
         s->colours[i]  = (UINT16)(colour | i);
         s->kinds[1][i] = (UINT8)(i ? kind : 0);
      }
      else
      {
         unsigned value = s->is_wide ? (table[i >> 4] & 0xFFF0) | (i & 15) : table[i];

         value         |= BIT(control[5], 0) ? 0x8000 : 0;
         s->colours[i]  = (UINT16)value;
         s->kinds[1][i] = (UINT8)((value & hole) != hole ? kind : 0);
      }
   }
}

/* Something is drawn there, in the buffer at the scale */
static void mark_lines(system32_video_t *v, int screen, int top, int bottom, int from, int to)
{
   system32_extent_t *lines = v->extents[screen][v->fine_of[v->state.front ^ 1]];
   int y;

   top     = MAX(top, v->state.clip_in[2]);
   bottom  = MIN(bottom, v->state.clip_in[3]);
   for (y = top; from <= to && y <= bottom; y++)
   {
      lines[y].from = (INT16)MIN(lines[y].from, from);
      lines[y].to   = (INT16)MAX(lines[y].to, to);
   }
}

/* Gives how many entries its table of colours has */
static UINT32 draw_sprite(system32_video_t *v, const UINT16 *entry)
{
   const int screen       = v->memory.multi32 && BIT(entry[3], 11);
   const unsigned mode    = v->memory.mixer[screen][0x4C / 2] & 12;
   const UINT32 more      = (entry[0] & 0x3000) == 0x3000 ? 2 : 0;
   const bool is_wide     = BIT(entry[0], 9);
   const int words        = is_wide ? entry[1] & 0x3F : entry[1] >> 1 & 0x3F;
   const int rows         = entry[1] >> 8;
   const int height       = entry[2] & 0x3FF;
   const int width        = entry[3] & 0x3FF;
   const INT32 *clip_in   = v->state.clip_in;
   const INT32 *clip_out  = v->state.clip_out;
   UINT32 at              = entry[6] | (UINT32)(entry[2] & 0xF000) << 4;
   plane_t *pixels        = &v->pixels[screen][v->state.front ^ 1];
   flags_t *blended       = &v->blended[screen][v->state.front ^ 1];
   UINT32 passed          = 0;
   sprite_t here;
   sprite_t *const s      = v->scale > 1 ? &v->jobs[v->job_count].sprite : &here;
   int x, y, end, by, i;
   UINT32 row_step;

   if (!words || !rows || !height || !width)
      return more;
   x                      = find_start(entry[0] & 3, extend(entry[5], 12) + (BIT(entry[0], 4) ? v->state.x : 0), width);
   y                      = find_start(entry[0] >> 2 & 3, extend(entry[4], 12) + (BIT(entry[0], 5) ? v->state.y : 0), height);
   if (BIT(entry[0], 6))
   {
      s->step              = -1;
      end                 = MAX(x - 1, clip_in[0] - 1);
      x                  += width - 1;
      if (x <= end)
         return more;
   }
   else
   {
      s->step              = 1;
      end                 = MIN(x + width, clip_in[1] + 1);
      if (x >= end)
         return more;
   }
   by                     = BIT(entry[0], 7) ? -1 : 1;
   if (by < 0)
      y                  += height - 1;
   s->is_wide              = is_wide;
   s->in_ram               = BIT(entry[0], 10);
   s->end                  = BIT(entry[0], 8) ? 0 : is_wide ? 0xFF : 15;
   s->by                   = ((UINT32)(words * (is_wide ? 4 : 8)) << 16) / (UINT32)width;
   s->last                = (int)(((UINT32)width - 1) * s->by >> 16);
   s->bank                 = v->memory.multi32 ? (UINT32)(BIT(entry[3], 13) | BIT(entry[3], 15) << 1)
                          :                     (UINT32)(BIT(entry[3], 11) | BIT(entry[3], 14) << 1);
   if (v->memory.sprite_banks)
      s->bank             %= v->memory.sprite_banks;
   s->blends               = !(entry[7] & (mode == 12 ? 0xC000 : 0x8000));
   for (i = 0; i < 2; i++)
   {
      s->clip_in[i]        = clip_in[i];
      s->clip_out[i]       = clip_out[i];
      s->clip_out_rows[i]  = clip_out[i + 2];
   }
   get_colours(v, entry, mode != 0, s);
   s->is_empty            = !s->kinds[1][0];
   /* At both ends of a word there can be a hole that ends a row, and pen 0 is one within it */
   memcpy(s->kinds[0], s->kinds[1], is_wide ? 256 : 16);
   s->kinds[0][0]         = 0;
   s->kinds[1][s->end]    = 0;
   row_step               = ((UINT32)rows << 16) / (UINT32)height;
   if (v->scale > 1)
   {
      fine_job_t *job     = &v->jobs[v->job_count];

      job->pixels         = v->fine_slots[screen][v->fine_of[v->state.front ^ 1]];
      job->at             = at;
      job->row_step       = row_step;
      job->words          = words;
      job->x              = x;
      job->end            = end;
      job->y              = y;
      job->height         = height;
      job->by             = by;
      job->top            = clip_in[2];
      job->bottom         = clip_in[3];
      job->last           = (int)(((UINT32)height - 1) * row_step >> 16);
      v->job_count++;
      mark_lines(v, screen, by > 0 ? y : y - height + 1, by > 0 ? y + height - 1 : y,
            MAX(s->step > 0 ? x : end + 1, clip_in[0]), MIN(s->step > 0 ? end - 1 : x, clip_in[1]));
   }
   for (i = 0; i < height; i++, y += by)
   {
      if (y >= clip_in[2] && y <= clip_in[3])
         draw_row(v, s, at, x, end, y >= clip_out[2] && y <= clip_out[3], (*pixels)[y], (*blended)[y]);
      passed             += row_step;
      at                 += (UINT32)words * (passed >> 16);
      passed             &= 0xFFFF;
   }
   if (v->job_count == MOST_JOBS)
      draw_jobs(v);
   return more;
}

/******************************************************************************
 The pictures of the sprites at a scale
******************************************************************************/

#define FINE_PIXELS(v) ((size_t)SYSTEM32_MAX_WIDTH * SYSTEM32_HEIGHT * (size_t)(v)->scale * (size_t)(v)->scale)
/* Two of zoomed tilemaps, one of sprites and one of the picture, and twice a bit for each pixel of a band */
#define LINE_BYTES(v)  ((size_t)SYSTEM32_MAX_WIDTH * (size_t)(v)->scale * (2 * sizeof(UINT16) + 2 * sizeof(UINT32)) \
                        + (size_t)ROW_WORDS((v)->scale) * BAND_LINES * (size_t)(v)->scale * 2 * sizeof(UINT32))
#define SCREENS(v)     ((v)->memory.multi32 ? 2 : 1)

/* Of what the board has for a buffer. Only this process has to know it again. */
static UINT64 hash_buffer(const system32_video_t *v, int buffer)
{
   UINT64 hash = 0;
   int i;

   for (i = 0; i < SCREENS(v); i++)
   {
      const UINT8 *parts[2];
      size_t sizes[2];
      int k;

      parts[0]       = (const UINT8 *)v->pixels[i][buffer];
      parts[1]       = (const UINT8 *)v->blended[i][buffer];
      sizes[0]       = sizeof(plane_t);
      sizes[1]       = sizeof(flags_t);
      for (k = 0; k < 2; k++)
      {
         size_t at;

         for (at = 0; at < sizes[k]; at += 8)
         {
            UINT64 eight;

            memcpy(&eight, &parts[k][at], 8);
            hash     = (hash ^ eight) * (((UINT64)0x9E3779B9 << 32) | 0x7F4A7C15);
            hash    ^= hash >> 32;
         }
      }
   }
   return hash;
}

/* Another slot for a buffer: the one that was not used for the longest time */
static void take_slot(system32_video_t *v, int buffer)
{
   int best = -1;
   int i;

   for (i = 0; i < SYSTEM32_FINE_SLOTS; i++)
      if (i != v->fine_of[0] && i != v->fine_of[1] && (best < 0 || v->fine_ages[i] < v->fine_ages[best]))
         best = i;
   v->fine_of[buffer]   = (UINT8)best;
   v->fine_ages[best]   = ++v->fine_age;
   v->fine_kept[best]   = false;
}

/* Before something is drawn there. What a state can come back to stays. */
static void change_buffer(system32_video_t *v, int buffer, bool is_erased)
{
   const int old = v->fine_of[buffer];
   int i;

   if (v->scale == 1 || !v->fine_kept[old])
      return;
   take_slot(v, buffer);
   for (i = 0; !is_erased && i < SCREENS(v); i++)
   {
      memcpy(v->fine_slots[i][v->fine_of[buffer]], v->fine_slots[i][old], FINE_PIXELS(v) * sizeof(UINT32));
      memcpy(v->extents[i][v->fine_of[buffer]], v->extents[i][old], sizeof(v->extents[i][old]));
   }
}

typedef struct erase
{
   system32_video_t *v;
   int slot;
} erase_t;

/* Only where there is something */
static void erase_band(void *data, int band, int thread)
{
   const erase_t *e    = (const erase_t *)data;
   system32_video_t *v = e->v;
   const int scale     = v->scale;
   const int pitch     = SYSTEM32_MAX_WIDTH * scale;
   int i, y, k, x;

   (void)thread;
   for (i = 0; i < SCREENS(v); i++)
      for (y = band * BAND_LINES; y < (band + 1) * BAND_LINES; y++)
      {
         system32_extent_t *line = &v->extents[i][e->slot][y];
         const int from          = line->from * scale;
         const int to            = line->to * scale + scale;
         UINT32 *row             = &v->fine_slots[i][e->slot][y * scale * pitch];

         for (k = 0; k < scale; k++, row += pitch)
            for (x = from; x < to; x++)
               row[x]            = NO_SPRITE;
         line->from              = SYSTEM32_MAX_WIDTH;
         line->to                = -1;
      }
}

static void erase_buffer(system32_video_t *v, int buffer)
{
   erase_t e;
   int i;

   for (i = 0; i < SCREENS(v); i++)
   {
      memset(v->pixels[i][buffer], 0xFF, sizeof(plane_t));
      memset(v->blended[i][buffer], 0, sizeof(flags_t));
   }
   if (v->scale == 1)
      return;
   change_buffer(v, buffer, true);
   e.v    = v;
   e.slot = v->fine_of[buffer];
   board_bands_run(v->bands, erase_band, &e, BANDS);
}

/* What is in a slot is not known, or anywhere */
static void fill_extents(system32_extent_t *lines)
{
   int y;

   for (y = 0; y < SYSTEM32_HEIGHT; y++)
   {
      lines[y].from = 0;
      lines[y].to   = SYSTEM32_MAX_WIDTH - 1;
   }
}

/* Out of what the board has */
static void enlarge_buffer(system32_video_t *v, int buffer)
{
   const int scale = v->scale;
   int i, x, y, k;

   take_slot(v, buffer);
   for (i = 0; i < SCREENS(v); i++)
   {
      UINT32 *to = v->fine_slots[i][v->fine_of[buffer]];

      fill_extents(v->extents[i][v->fine_of[buffer]]);
      for (y = 0; y < SYSTEM32_HEIGHT; y++)
      {
         UINT32 *first = to;

         for (x = 0; x < SYSTEM32_MAX_WIDTH; x++)
         {
            const UINT32 value = v->pixels[i][buffer][y][x] | (UINT32)(v->blended[i][buffer][y][x] & 1) << 16;

            for (k = 0; k < scale; k++)
               *to++   = value;
         }
         for (k = 1; k < scale; k++, to += SYSTEM32_MAX_WIDTH * scale)
            memcpy(to, first, (size_t)SYSTEM32_MAX_WIDTH * (size_t)scale * sizeof(*to));
      }
   }
}

/* After a state or a reset */
static void find_buffers(system32_video_t *v)
{
   int i, k;

   if (v->scale == 1)
      return;
   for (i = 0; i < 2; i++)
   {
      const UINT64 hash = hash_buffer(v, i);

      int found         = -1;            /* the last one that had the same, of this buffer if there is one */

      for (k = 0; k < SYSTEM32_FINE_SLOTS; k++)
      {
         const bool is_own  = v->fine_from[k] == i;
         const bool had_own = found >= 0 && v->fine_from[found] == i;

         if (     v->fine_kept[k] && v->fine_hashes[k] == hash
               && (found < 0 || (is_own && !had_own) || (is_own == had_own && v->fine_ages[k] > v->fine_ages[found])))
            found           = k;
      }
      if (found >= 0)
      {
         v->fine_of[i]       = (UINT8)found;
         v->fine_ages[found] = ++v->fine_age;
      }
      else
         enlarge_buffer(v, i);
   }
}

static void keep_buffers(system32_video_t *v)
{
   int i;

   for (i = 0; v->scale > 1 && i < 2; i++)
   {
      v->fine_ages[v->fine_of[i]] = ++v->fine_age;
      v->fine_from[v->fine_of[i]] = (UINT8)i;
      if (!v->fine_kept[v->fine_of[i]])
      {
         v->fine_hashes[v->fine_of[i]] = hash_buffer(v, i);
         v->fine_kept[v->fine_of[i]]   = true;
      }
   }
}

bool system32_video_set_scale(system32_video_t *v, int scale)
{
   size_t pixels;
   int i, k;

   if (scale == v->scale)
      return true;
   free(v->fine);
   v->fine         = NULL;
   v->scale        = clamp(scale, 1, SYSTEM32_MAX_SCALE);
   if (v->scale == 1)
      return true;
   pixels          = FINE_PIXELS(v);
   v->fine         = (UINT32 *)malloc(pixels * sizeof(UINT32) * SYSTEM32_FINE_SLOTS * (size_t)SCREENS(v)
         + MOST_JOBS * sizeof(*v->jobs) + LINE_BYTES(v) * BOARD_BANDS_THREADS);
   if (!v->fine)
   {
      v->scale     = 1;
      return false;
   }
   for (i = 0; i < SCREENS(v); i++)
      for (k = 0; k < SYSTEM32_FINE_SLOTS; k++)
      {
         v->fine_slots[i][k] = v->fine + pixels * (size_t)(i * SYSTEM32_FINE_SLOTS + k);
         fill_extents(v->extents[i][k]);
      }
   v->jobs         = (fine_job_t *)(v->fine + pixels * SYSTEM32_FINE_SLOTS * (size_t)SCREENS(v));
   v->job_count    = 0;
   for (i = 0; i < BOARD_BANDS_THREADS; i++)
   {
      v->lines[i].values   = (UINT32 *)(void *)((UINT8 *)(v->jobs + MOST_JOBS) + LINE_BYTES(v) * (size_t)i);
      v->lines[i].picture  = v->lines[i].values + SYSTEM32_MAX_WIDTH * v->scale;
      v->lines[i].cover    = v->lines[i].picture + SYSTEM32_MAX_WIDTH * v->scale;
      v->lines[i].fine[0]  = (UINT16 *)(v->lines[i].cover + ROW_WORDS(v->scale) * BAND_LINES * v->scale * 2);
      v->lines[i].fine[1]  = v->lines[i].fine[0] + SYSTEM32_MAX_WIDTH * v->scale;
   }
   memset(v->fine_kept, 0, sizeof(v->fine_kept));
   v->fine_of[0]   = 0;
   v->fine_of[1]   = 1;
   find_buffers(v);
   return true;
}

/* Goes on with the list, as far as the budget lets it if it is @timed */
static void go_on(system32_video_t *v, bool timed)
{
   const int right = BIT(v->state.latched[6], 0) ? SYSTEM32_MAX_WIDTH - 1 : SYSTEM32_WIDTH - 1;
   int i;

   v->state.list = SYSTEM32_LIST_DONE;
   for (; v->state.entries < MOST_ENTRIES; v->state.entries++)
   {
      /* A table of colours can be past the end of the RAM, where it begins again */
      UINT16 entry[24];
      const UINT32 at = (v->state.entry & 0x1FFF) * 8;

      if (timed && v->state.budget <= 0)
      {
         v->state.list = SYSTEM32_LIST_DRAWS;
         return;
      }
      for (i = 0; i < 24; i++)
         entry[i] = v->memory.sprite_ram[(at + (UINT32)i) & (SYSTEM32_SPRITE_WORDS - 1)];
      switch (entry[0] >> 14)
      {
         case 0:
            if (timed)
               v->state.budget -= (entry[2] & 0x3FF) * (entry[3] & 0x3FF);
            v->state.entry     += 1 + draw_sprite(v, entry);
            break;
         case 1:
            if (BIT(entry[0], 12))
            {
               v->state.clip_in[0]  = MAX(extend(entry[2], 12), 0);
               v->state.clip_in[1]  = MIN(extend(entry[3], 12), right);
               v->state.clip_in[2]  = MAX(extend(entry[0], 12), 0);
               v->state.clip_in[3]  = MIN(extend(entry[1], 12), LAST_LINE);
            }
            if (BIT(entry[0], 13))
            {
               v->state.clip_out[0] = extend(entry[6], 12);
               v->state.clip_out[1] = extend(entry[7], 12);
               v->state.clip_out[2] = extend(entry[4], 12);
               v->state.clip_out[3] = extend(entry[5], 12);
            }
            v->state.entry++;
            break;
         case 2:
            if (BIT(entry[0], 13))
            {
               v->state.y = extend(entry[1], 12);
               v->state.x = extend(entry[2], 12);
            }
            if (((entry[0] ^ v->state.entry) & 0x1FFF) == 0)   /* To itself: until that is changed */
            {
               v->state.list = SYSTEM32_LIST_WAITS;
               return;
            }
            v->state.entry = entry[0] & 0x1FFF;
            break;
         default:
            return;
      }
   }
}

static void run_list(system32_video_t *v, bool timed)
{
   change_buffer(v, v->state.front ^ 1, false);
   go_on(v, timed);
   draw_jobs(v);
}

/* One that is on its way is done at once then */
static void finish_list(system32_video_t *v)
{
   if (v->state.list == SYSTEM32_LIST_DRAWS)
      run_list(v, false);
}

static void begin_list(system32_video_t *v)
{
   finish_list(v);
   memset(v->state.clip_in, 0, sizeof(v->state.clip_in));
   memset(v->state.clip_out, 0, sizeof(v->state.clip_out));
   v->state.clip_in[1]  = BIT(v->state.latched[6], 0) ? SYSTEM32_MAX_WIDTH - 1 : SYSTEM32_WIDTH - 1;
   v->state.clip_in[3]  = LAST_LINE;
   v->state.clip_out[1] = -1;
   v->state.clip_out[3] = -1;
   v->state.budget      = 0;
   v->state.entry       = 0;
   v->state.entries     = 0;
   run_list(v, false);
}

void system32_video_poll_sprites(system32_video_t *v)
{
   if (v->state.list == SYSTEM32_LIST_WAITS)
   {
      const UINT16 entry = v->memory.sprite_ram[(v->state.entry & 0x1FFF) * 8];

      if (entry >> 14 == 2 && ((entry ^ v->state.entry) & 0x1FFF) == 0)
         return;
      v->state.budget    = 0;
   }
   else if (v->state.list != SYSTEM32_LIST_DRAWS)
      return;
   v->state.budget      += PIXELS_PER_LINE;
   run_list(v, true);
}

void system32_video_run_sprites(system32_video_t *v)
{
   /* By itself in every frame, or every other one */
   if (!BIT(v->state.control[3], 1) && v->state.delay-- == 0)
   {
      v->state.control[0] = 3;
      v->state.delay      = v->state.control[3] & 1;
   }
   if (BIT(v->state.control[0], 1))
      erase_buffer(v, v->state.front);
   if (BIT(v->state.control[0], 0))
   {
      finish_list(v);
      v->state.front     ^= 1;
      memcpy(v->state.latched, v->state.control, sizeof(v->state.latched));
      begin_list(v);
   }
   v->state.control[0]    = 0;
}

UINT8 system32_video_read_control(const system32_video_t *v, unsigned reg)
{
   switch (reg & 7)
   {
      case 0:
         return 0xFC | !v->state.front;
      case 1:                            /* nothing goes on */
         return 0xFD;
      case 6:
         return 0xFC | (v->state.latched[6] & 1);
      case 7:
         return 0xFC;
      default:
         return 0xFC | v->state.latched[reg & 7];
   }
}

void system32_video_write_control(system32_video_t *v, unsigned reg, UINT8 data)
{
   v->state.control[reg & 7] = data;
}

/******************************************************************************
 The mixer
******************************************************************************/

typedef struct place
{
   const UINT16 *line;
   UINT32 is_fine;                       /* the line has pixels of the scale */
   UINT32 palette;
   UINT32 blends_sprites;                /* groups, or priorities of those above it */
   UINT8 layer;
   UINT8 priority;
   UINT8 order;                          /* its priority, and then the layer */
   UINT8 shift;
   UINT8 blends;                         /* layers below */
   UINT8 blends_above;                   /* sprites above it blend with it */
   UINT8 offsets;                        /* which of three */
} place_t;

typedef struct mixer
{
   place_t orders[16][NUM_LAYERS + 1];   /* from the front to the background, for each group of sprites */
   place_t places[NUM_LAYERS];           /* and the same without sprites */
   int count;                            /* of these */
   int slots[16];                        /* where the sprites are in an order, for each group */
   const UINT32 *shown[3];               /* the palette as it is in the picture, with each of the offsets */
   UINT32 blend_offsets[3][3];           /* of two that are blended, as blend_pixels() adds them */
   UINT8 levels[96];                     /* what comes out of that */
   bool has_blends;                      /* of layers with what is below them */
   const UINT16 *palette;
   int offsets[3][3];
   int group_shift;
   int group_mask;
   int pixel_mask;
   int shadow_mask;
   int shadow;
   int factor;
   bool upper_pens;                      /* 8 to 15 of a layer are before sprites of its priority */
} mixer_t;

static UINT8 choose_offsets(const UINT16 *regs, int layer, bool is_second)
{
   if (!BIT(regs[0x3E / 2], 15))
      return BIT(regs[0x3E / 2], layer) ? 2 : !is_second;
   return BIT(regs[0x3E / 2], layer) ? !is_second : is_second ? 0 : 2;
}

static UINT32 choose_sprites(unsigned how)
{
   const UINT32 bit = (UINT32)1 << (how & 15);

   switch (how >> 4 & 3)
   {
      case 0:
         return bit;
      case 1:
         return bit | (bit - 1);
      case 2:
         return ~(bit - 1) & 0xFFFF;
      default:
         return 0xFFFF;
   }
}

/* The palette with the offsets that the mixer adds to a colour. This is done once for a picture, and only once for those that
 * are the same. */
static void show_palette(system32_video_t *v, int screen)
{
   const UINT16 *regs    = v->memory.mixer[screen];
   const UINT16 *palette = v->memory.palette[screen];
   int offsets[3][3];
   int n, i;

   for (i = 0; i < 3; i++)
   {
      offsets[0][i]      = extend(regs[0x40 / 2 + i], 6);
      offsets[1][i]      = extend(regs[0x46 / 2 + i], 6);
      offsets[2][i]      = 0;
   }
   for (n = 2; n >= 0; n--)
   {
      const int red      = offsets[n][0];
      const int green    = offsets[n][1];
      const int blue     = offsets[n][2];
      UINT32 *to         = v->colours[n];

      for (i = 2; i > n && memcmp(offsets[i], offsets[n], sizeof(offsets[n])); i--)
         ;
      v->shown[n]        = v->colours[i];
      if (i > n)
         continue;
      if (!red && !green && !blue)
         for (i = 0; i < SYSTEM32_COLOURS; i++)
         {
            const UINT32 colour = palette[i];

            to[i]        = (colour & 31) << 19 | (colour & 0x3E0) << 6 | (colour & 0x7C00) >> 7;
         }
      else
         for (i = 0; i < SYSTEM32_COLOURS; i++)
         {
            const int colour = palette[i];
            int r        = (colour & 31) + red;
            int g        = (colour >> 5 & 31) + green;
            int b        = (colour >> 10 & 31) + blue;

            r            = r < 0 ? 0 : r;
            g            = g < 0 ? 0 : g;
            b            = b < 0 ? 0 : b;
            r            = r > 31 ? 31 : r;
            g            = g > 31 ? 31 : g;
            b            = b > 31 ? 31 : b;
            to[i]        = (UINT32)(r << 19 | g << 11 | b << 3);
         }
   }
}

static void set_up_mixer(const system32_video_t *v, int screen, unsigned enabled, const system32_lines_t *lines, mixer_t *m)
{
   static const UINT8 shifts[16] = { 15, 14, 13, 12, 14, 13, 12, 11, 14, 13, 12, 11, 13, 12, 11, 10 };
   const UINT16 *regs            = v->memory.mixer[screen];
   const unsigned mode           = regs[0x4C / 2] & 15;
   const bool blends             = BIT(regs[0x4E / 2], 11);
   place_t *places               = m->places;
   int count                     = 0;
   int group, i, k;

   m->palette     = v->memory.palette[screen];
   memcpy(m->shown, v->shown, sizeof(m->shown));
   m->factor      = regs[0x4E / 2] >> 8 & 7;
   m->upper_pens  = BIT(regs[0x4E / 2], 12);
   m->group_shift = shifts[mode];
   m->group_mask  = (2 << (mode & 3)) - 1;
   m->shadow_mask = mode & 4 ? 0x8000 : 0;
   m->pixel_mask  = ((1 << m->group_shift) - 1) & 0x3FFF;
   m->shadow      = 0x7FFE & m->pixel_mask;
   for (i = 0; i < 3; i++)
   {
      m->offsets[0][i] = extend(regs[0x40 / 2 + i], 6);
      m->offsets[1][i] = extend(regs[0x46 / 2 + i], 6);
      m->offsets[2][i] = 0;
   }
   for (i = 0; i < 3; i++)
      for (k = 0; k < 3; k++)
      {
         const int factor = m->factor;
         int value;

         m->blend_offsets[i][k] = 0;
         for (value = 0; value < 3; value++)
            m->blend_offsets[i][k] |= (UINT32)(m->offsets[i][value] * (7 - factor) + m->offsets[k][value] * (factor + 1) + 256)
                                      << value * 10;
      }
   for (i = 0; i < 96; i++)
      m->levels[i]   = (UINT8)clamp(i - 32, 0, 31);

   for (i = LETTERS; i <= PIXELS; i++)
   {
      const UINT16 control  = regs[0x20 / 2 + i];
      const UINT16 blending = regs[0x30 / 2 + i];
      place_t *p            = &places[count];

      if (!BIT(enabled, i) || !(control & 15))
         continue;
      p->layer          = (UINT8)i;
      p->line           = lines->layers[i];
      p->is_fine        = 0;
      p->priority       = control & 15;
      p->order          = (UINT8)(p->priority << 3 | (6 - i));
      p->palette        = (UINT32)(control & 0xF0) << 6;
      p->shift          = control >> 8 & 3;
      p->blends         = (UINT8)(blends ? blending >> 6 & 0xFF : 0);
      p->blends_sprites = choose_sprites(blending & 0x3F);
      p->blends_above   = blends && BIT(blending, 12) && (blending & 0x30) != 0x30;
      p->offsets        = choose_offsets(regs, i, BIT(blending, 14));
      /* Those with the same are after the ones before */
      for (k = count++; k > 0 && places[k - 1].order < places[k].order; k--)
      {
         const place_t other = places[k];
         places[k]           = places[k - 1];
         places[k - 1]       = other;
      }
   }
   memset(&places[count], 0, sizeof(places[count]));
   places[count].layer    = BACKDROP;
   places[count].line     = lines->layers[BACKDROP];
   places[count].priority = 1;
   places[count].order    = 1 << 3;
   places[count].palette  = (UINT32)(regs[0x2C / 2] & 0xF0) << 6;
   places[count].shift    = regs[0x2C / 2] >> 8 & 3;
   places[count].offsets  = choose_offsets(regs, 8, BIT(regs[0x3E / 2], 14));
   for (k = count++; k > 0 && places[k - 1].order < places[k].order; k--)
   {
      const place_t other = places[k];
      places[k]           = places[k - 1];
      places[k - 1]       = other;
   }
   m->count               = count;
   m->has_blends          = false;
   for (i = 0; i < count; i++)
      m->has_blends      |= places[i].blends != 0;

   for (group = 0; group <= m->group_mask; group++)
   {
      const unsigned priority = regs[group] & 15;
      place_t *to             = m->orders[group];
      place_t *sprites;

      for (i = 0; i < count && (priority << 3 | 7) <= places[i].order; i++)
         *to++ = places[i];
      sprites = to++;
      m->slots[group]   = i;
      for (; i < count; i++)
         *to++ = places[i];
      memset(sprites, 0, sizeof(*sprites));
      sprites->layer    = SPRITES;
      sprites->priority = (UINT8)priority;
      sprites->palette  = (UINT32)((mode & 3) != 3 ? regs[group] & 0xF0 : regs[0x4C / 2] & 0xF0) << 6;
      sprites->shift    = regs[group] >> 8 & 3;
      sprites->offsets  = choose_offsets(regs, 6, BIT(regs[0x4C / 2], 15));
   }
}

/* The first one from @p on that is there, and its pixel. The background is always there, unless sprites are behind it. */
static INLINE const place_t *find_pixel(const mixer_t *m, const place_t *p, int x, int fine_x, int sprite, int *pixel, int *shadow)
{
   for (;; p++)
   {
      if (p->layer != SPRITES)
      {
         const UINT16 value = p->line[p->is_fine ? fine_x : x];

         if (value || p->layer == BACKDROP)
         {
            *pixel = value & 0x1FFF;
            return p;
         }
      }
      else
      {
         *shadow = ~sprite & m->shadow_mask;
         if ((sprite & 0x7FFF) != 0x7FFF)
         {
            *pixel  = sprite & m->pixel_mask;
            if ((*pixel & 0x7FFE) != m->shadow)
               return p;
            *shadow = 1;
         }
      }
   }
}

static INLINE UINT32 get_colour(const mixer_t *m, const place_t *p, int pixel)
{
   return m->palette[(p->palette + ((UINT32)pixel >> p->shift & 0xFFF0) + (pixel & 15)) & (SYSTEM32_COLOURS - 1)];
}

/* @is_blended: the sprite there, if it is one that lets a layer through */
static INLINE UINT32 mix_pixel(const mixer_t *m, int x, int fine_x, int sprite, int is_blended)
{
   const int group      = sprite >> m->group_shift & m->group_mask;
   int pixel            = 0;
   int shadow           = 0;
   int other            = 0;
   const place_t *first = find_pixel(m, m->orders[group], x, fine_x, sprite, &pixel, &shadow);
   const place_t *below = NULL;
   const int *offsets;
   UINT32 colour;
   int r, g, b;

   if (m->upper_pens && first->layer == SPRITES)
   {
      int unused        = 0;
      const place_t *p  = find_pixel(m, first + 1, x, fine_x, sprite, &other, &unused);

      if (p->layer != BACKDROP && p->priority == first->priority && (other & 8))
      {
         first          = p;
         pixel          = other;
      }
   }
   colour               = get_colour(m, first, pixel);
   offsets              = m->offsets[first->offsets];
   r                    = (int)(colour & 31) + offsets[0];
   g                    = (int)(colour >> 5 & 31) + offsets[1];
   b                    = (int)(colour >> 10 & 31) + offsets[2];

   if (first->blends)
   {
      below             = find_pixel(m, first + 1, x, fine_x, sprite, &other, &shadow);
      if (!BIT(first->blends, below->layer) || (below->layer == SPRITES && !BIT(first->blends_sprites, group)))
         below          = NULL;
   }
   else if (first->layer == SPRITES && is_blended)
   {
      below             = find_pixel(m, first + 1, x, fine_x, sprite, &other, &shadow);
      if (!below->blends_above || !BIT(below->blends_sprites, first->priority))
         below          = NULL;
   }
   if (below)
   {
      colour            = get_colour(m, below, other);
      offsets           = m->offsets[below->offsets];
      r                 = (r * (7 - m->factor) + ((int)(colour & 31) + offsets[0]) * (m->factor + 1)) >> 3;
      g                 = (g * (7 - m->factor) + ((int)(colour >> 5 & 31) + offsets[1]) * (m->factor + 1)) >> 3;
      b                 = (b * (7 - m->factor) + ((int)(colour >> 10 & 31) + offsets[2]) * (m->factor + 1)) >> 3;
   }
   if (shadow)
   {
      r >>= 1;
      g >>= 1;
      b >>= 1;
   }
   r                    = clamp(r, 0, 31);
   g                    = clamp(g, 0, 31);
   b                    = clamp(b, 0, 31);
   return (UINT32)r << 19 | (UINT32)g << 11 | (UINT32)b << 3;
}

#define TOP_PLACE 13

typedef struct tops
{
   UINT16 first[SYSTEM32_MAX_WIDTH * SYSTEM32_MAX_SCALE];
   UINT16 second[SYSTEM32_MAX_WIDTH * SYSTEM32_MAX_SCALE];  /* only if there is one that blends */
} tops_t;

/* The first layer that is there in each column, if there were no sprites, and the one below it: a pixel, and above that its
 * number in the order. With a @scale above 1 the columns are those of the scale. */
static void find_tops(const mixer_t *m, const system32_lines_t *lines, int width, int scale, tops_t *tops)
{
   const int last       = m->count - 1;
   const int all        = width * scale;
   const UINT16 back    = (UINT16)((m->places[last].line[0] & 0x1FFF) | last << TOP_PLACE);
   UINT16 *first        = tops->first;
   UINT16 *second       = tops->second;
   int i, k, x;

   for (x = 0; x < all; x++)
      first[x]          = back;
   if (m->has_blends)
      for (x = 0; x < all; x++)
         second[x]      = back;
   for (i = last - 1; i >= 0; i--)
   {
      const place_t *p   = &m->places[i];
      const UINT16 *line = p->line;
      const UINT16 bits  = (UINT16)(i << TOP_PLACE);

      if (BIT(lines->empty, p->layer))
         continue;
      if (scale > 1 && !p->is_fine)
      {
         for (x = 0; x < width; x++)
            if (line[x])
               for (k = x * scale; k < (x + 1) * scale; k++)
               {
                  second[k] = first[k];
                  first[k]  = (UINT16)((line[x] & 0x1FFF) | bits);
               }
         continue;
      }
      if (m->has_blends)
         for (x = 0; x < all; x++)
            second[x]   = line[x] ? first[x] : second[x];
      for (x = 0; x < all; x++)
         first[x]       = line[x] ? (UINT16)((line[x] & 0x1FFF) | bits) : first[x];
   }
}

static INLINE UINT32 show_pixel(const mixer_t *m, const place_t *p, int pixel)
{
   return m->shown[p->offsets][(p->palette + ((UINT32)pixel >> p->shift & 0xFFF0) + (pixel & 15)) & (SYSTEM32_COLOURS - 1)];
}

/* The channels at 10 bits each */
static INLINE UINT32 spread(UINT32 colour)
{
   return (colour & 31) | (colour & 0x3E0) << 5 | (colour & 0x7C00) << 10;
}

/* The same as mix_pixel() has for two, but for all channels at once: with their offsets and 256 they are 0 to 752 */
static INLINE UINT32 blend_pixels(const mixer_t *m, const place_t *p, int pixel, const place_t *below, int other)
{
   const UINT32 sum    = spread(get_colour(m, p, pixel)) * (UINT32)(7 - m->factor)
                       + spread(get_colour(m, below, other)) * (UINT32)(m->factor + 1) + m->blend_offsets[p->offsets][below->offsets];
   const UINT8 *levels = m->levels;

   return (UINT32)levels[sum >> 3 & 127] << 19 | (UINT32)levels[sum >> 13 & 127] << 11 | (UINT32)levels[sum >> 23 & 127] << 3;
}

/* What mix_pixel() gives. Nothing has to be looked for, except where there are shadows. */
static INLINE UINT32 mix_top(const mixer_t *m, int x, int fine_x, int sprite, int is_blended, const tops_t *tops, int at)
{
   const int top         = tops->first[at];
   const place_t *p      = &m->places[top >> TOP_PLACE];
   const int group       = sprite >> m->group_shift & m->group_mask;
   const int slot        = m->slots[group];
   const bool has_sprite = (sprite & 0x7FFF) != 0x7FFF && !(~sprite & m->shadow_mask) && (sprite & m->pixel_mask & 0x7FFE) != m->shadow;
   const int pixel       = sprite & m->pixel_mask;

   if (sprite == NO_SPRITE || slot > top >> TOP_PLACE)
   {
      int second;
      const place_t *below;

      if (!p->blends)
         return show_pixel(m, p, top & 0x1FFF);
      second             = tops->second[at];
      below              = &m->places[second >> TOP_PLACE];
      if (sprite == NO_SPRITE || slot > second >> TOP_PLACE)
      {
         if (BIT(p->blends, below->layer))
            return blend_pixels(m, p, top & 0x1FFF, below, second & 0x1FFF);
         return show_pixel(m, p, top & 0x1FFF);
      }
      if (has_sprite)
      {
         if (BIT(p->blends, SPRITES) && BIT(p->blends_sprites, group))
            return blend_pixels(m, p, top & 0x1FFF, &m->orders[group][slot], pixel);
         return show_pixel(m, p, top & 0x1FFF);
      }
   }
   else if (has_sprite && !m->upper_pens)
   {
      const place_t *s   = &m->orders[group][slot];

      if (is_blended && p->blends_above && BIT(p->blends_sprites, s->priority))
         return blend_pixels(m, s, pixel, p, top & 0x1FFF);
      return show_pixel(m, s, pixel);
   }
   return mix_pixel(m, x, fine_x, sprite, is_blended);
}

static void mix_line(const system32_video_t *v, int screen, const mixer_t *m, const tops_t *tops, int y, int width, UINT32 *out)
{
   static const UINT16 no_sprites[8] = { NO_SPRITE, NO_SPRITE, NO_SPRITE, NO_SPRITE, NO_SPRITE, NO_SPRITE, NO_SPRITE, NO_SPRITE };
   const UINT8 flips     = v->state.latched[2];
   const int row         = BIT(flips, 1) ? LAST_LINE - y : y;
   const UINT16 *sprites = v->pixels[screen][v->state.front][row];
   const UINT8 *blended  = v->blended[screen][v->state.front][row];
   int from              = BIT(flips, 0) ? width - 1 : 0;
   const int by          = BIT(flips, 0) ? -1 : 1;
   int x;

   /* Eight at a time, as mostly there are no sprites in all of them */
   for (x = 0; x + 8 <= width; x += 8)
   {
      const UINT16 *eight = &sprites[by > 0 ? from : from - 7];
      int i;

      if (!m->has_blends && !memcmp(eight, no_sprites, sizeof(no_sprites)))
         for (i = 0; i < 8; i++)
            out[x + i]    = show_pixel(m, &m->places[tops->first[x + i] >> TOP_PLACE], tops->first[x + i] & 0x1FFF);
      else
         for (i = 0; i < 8; i++)
            out[x + i]    = mix_top(m, x + i, x + i, sprites[from + i * by], blended[from + i * by], tops, x + i);
      from               += 8 * by;
   }
   for (; x < width; x++, from += by)
      out[x]             = mix_top(m, x, x, sprites[from], blended[from], tops, x);
}

/* The row @line of the picture at a scale, from the column @first of the board to the one before @end. What @values and
 * @colours have is that of the rows before it, for each pixel of the board. */
static void mix_fine_line(const system32_video_t *v, int screen, const mixer_t *m, const tops_t *tops, int line, int width, int first,
      int end, bool has_fine, UINT32 *values, UINT32 *colours, UINT32 *out)
{
   const int scale       = v->scale;
   const int pitch       = SYSTEM32_MAX_WIDTH * scale;
   const UINT8 flips     = v->state.latched[2];
   const int row         = BIT(flips, 1) ? SYSTEM32_HEIGHT * scale - 1 - line : line;
   const UINT32 *sprites = &v->fine_slots[screen][v->fine_of[v->state.front]][row * pitch];
   const int by          = BIT(flips, 0) ? -1 : 1;
   int fine_x            = first * scale;
   int x, i;

   sprites              += by < 0 ? width * scale - 1 - fine_x : fine_x;
   out                  += fine_x;
   if (has_fine)
   {
      for (; fine_x < end * scale; fine_x++, sprites += by)
         *out++          = mix_top(m, fine_x / scale, fine_x, (int)(*sprites & 0xFFFF), (int)(*sprites >> 16), tops, fine_x);
      return;
   }
   for (x = first; x < end; x++)
   {
      UINT32 value       = values[x];
      UINT32 colour      = colours[x];

      /* Mostly it is the same as before, also for all of them */
      for (i = 0; i < scale;)
      {
         for (; i < scale && *sprites == value; i++, sprites += by)
            *out++       = colour;
         if (i < scale)
         {
            value        = *sprites;
            colour       = mix_top(m, x, x, (int)(value & 0xFFFF), (int)(value >> 16), tops, x);
         }
      }
      values[x]          = value;
      colours[x]         = colour;
   }
}

/* The same where no sprites are */
static void fill_fine_line(const mixer_t *m, const tops_t *tops, int scale, int first, int end, bool has_fine, UINT32 *out)
{
   int x, i;

   out                   += first * scale;
   if (has_fine)
      for (x = first * scale; x < end * scale; x++)
         *out++           = mix_top(m, x / scale, x, NO_SPRITE, 0, tops, x);
   else
      for (x = first; x < end; x++)
      {
         const UINT32 colour = mix_top(m, x, x, NO_SPRITE, 0, tops, x);

         for (i = 0; i < scale; i++)
            *out++        = colour;
      }
}

unsigned system32_video_width(const system32_video_t *v)
{
   return BIT(REG(v, 0), 15) ? SYSTEM32_MAX_WIDTH : SYSTEM32_WIDTH;
}

/* The lines of the layers for one of the board. Those of zoomed ones are left out if there are @fine ones. */
static void draw_layers(const system32_video_t *v, system32_lines_t *lines, unsigned enabled, int y, int width, UINT8 bank, unsigned fine)
{
   const UINT16 off        = REG(v, 2);
   const UINT16 background = get_background(v, y);
   bool is_there;
   int i;

   lines->empty            = 0;
   if (BIT(enabled, LETTERS) && !draw_text(v, y, width, lines->layers[LETTERS]))
      lines->empty        |= 1u << LETTERS;
   for (i = 0; i < 4; i++)
   {
      if (!BIT(enabled, NBG0 + i) || BIT(fine, i))
         continue;
      if (i < 2)
         is_there          = draw_zoomed(v, i, 1, find_zoomed_row(v, i, 1, y, 0), width, bank, lines->layers[NBG0 + i]);
      else
         is_there          = draw_scrolled(v, i, y, width, bank, lines->layers[NBG0 + i]);
      if (!is_there)
         lines->empty     |= 1u << (NBG0 + i);
      else
         cut_line(v, lines->layers[NBG0 + i], 1, y, width, BIT(off, 11 + i), BIT(off, 6 + i), REG(v, 6) >> i * 4 & 15u);
   }
   if (BIT(enabled, PIXELS))
   {
      if (!draw_bitmap(v, y, width, lines->layers[PIXELS]))
         lines->empty     |= 1u << PIXELS;
      else
         cut_line(v, lines->layers[PIXELS], 1, y, width, BIT(off, 15), BIT(off, 10), 0x10);
   }
   if (lines->layers[BACKDROP][0] != background)
      for (i = 0; i < SYSTEM32_MAX_WIDTH; i++)
         lines->layers[BACKDROP][i] = background;
}

static unsigned find_layers(const system32_video_t *v)
{
   const UINT16 off  = REG(v, 2);
   unsigned enabled  = ~(unsigned)REG(v, 0x8E) & 0x3F;
   int i;

   if (BIT(off, 4))
      enabled       &= ~(1u << LETTERS);
   if (BIT(off, 5))
      enabled       &= ~(1u << PIXELS);
   for (i = 0; i < 4; i++)
      if (BIT(off, i) || (i >= 2 && BIT(REG(v, 0), 10 + i)))
         enabled    &= ~(1u << (NBG0 + i));
   return enabled;
}

typedef struct fine_picture
{
   system32_video_t *v;
   UINT8 *pixels;
   size_t pitch;
   int screen;
   int wanted;                           /* of the board's columns */
   unsigned enabled;
   UINT8 bank;
} fine_picture_t;

/* Tilemaps that are not zoomed have nothing more to show at a scale, and lines that are the same as the one before them are
 * only copied */
static void draw_picture_band(void *data, int band, int thread)
{
   const fine_picture_t *f = (const fine_picture_t *)data;
   system32_video_t *v     = f->v;
   system32_lines_t *lines = &v->lines[thread];
   const UINT16 off        = REG(v, 2);
   const int scale         = v->scale;
   const int width         = (int)system32_video_width(v);
   const int seen          = MIN(width, f->wanted);
   const bool is_flipped   = BIT(v->state.latched[2], 1);
   const UINT32 *sprites   = v->fine_slots[f->screen][v->fine_of[v->state.front]];
   /* Most rows have something of the one before. That is not read from memory of the frontend that is slow to read: there
    * each row is made here, and only written to it. */
   UINT32 *made            = v->is_slow_to_read ? lines->picture : NULL;
   UINT8 *out              = f->pixels + f->pitch * (size_t)(band * BAND_LINES * scale);
   unsigned fine           = 0;
   UINT32 values[SYSTEM32_MAX_WIDTH], colours[SYSTEM32_MAX_WIDTH];
   tops_t tops;
   mixer_t mixer;
   int y, part, i, k;

   for (i = 0; i < 2; i++)
      if (BIT(f->enabled, NBG0 + i) && is_zoomed(v, i))
         fine             |= 1u << i;
   set_up_mixer(v, f->screen, f->enabled, lines, &mixer);
   for (i = 0; i < mixer.count; i++)
   {
      place_t *p           = &mixer.places[i];

      if ((p->layer == NBG0 || p->layer == NBG1) && BIT(fine, p->layer - NBG0))
      {
         p->line           = lines->fine[p->layer - NBG0];
         p->is_fine        = 1;
      }
   }
   for (i = 0; i <= mixer.group_mask; i++)
      for (k = 0; mixer.orders[i][k].layer != BACKDROP; k++)
      {
         place_t *p        = &mixer.orders[i][k];

         if ((p->layer == NBG0 || p->layer == NBG1) && BIT(fine, p->layer - NBG0))
         {
            p->line        = lines->fine[p->layer - NBG0];
            p->is_fine     = 1;
         }
      }
   for (y = band * BAND_LINES; y < (band + 1) * BAND_LINES; y++)
   {
      const system32_extent_t extent = v->extents[f->screen][v->fine_of[v->state.front]][is_flipped ? LAST_LINE - y : y];
      /* Columns of the sprites' picture with something in them, and where they are in this one */
      const int first                = MIN(extent.from, width);
      const int until                = MAX(MIN(extent.to + 1, width), first);
      const int from                 = MIN(BIT(v->state.latched[2], 0) ? width - until : first, seen);
      const int end                  = MIN(BIT(v->state.latched[2], 0) ? width - first : until, seen);
      unsigned rows[2];

      draw_layers(v, lines, f->enabled, y, width, f->bank, fine);
      memset(values, 0xFF, sizeof(values));
      for (part = 0; part < scale; part++, out += f->pitch)
      {
         const int line    = y * scale + part;
         const int row     = is_flipped ? SYSTEM32_HEIGHT * scale - 1 - line : line;
         const UINT32 *now = &sprites[(row * SYSTEM32_MAX_WIDTH + first) * scale];
         const int before  = (is_flipped ? 1 : -1) * SYSTEM32_MAX_WIDTH * scale;
         UINT32 *to         = made ? made : (UINT32 *)out;
         const UINT32 *last = made ? made : (const UINT32 *)(out - f->pitch);
         bool is_same       = part > 0;  /* as the line before it, but for the sprites */

         for (i = 0; i < 2; i++)
            if (BIT(fine, i))
            {
               const unsigned wanted = find_zoomed_row(v, i, scale, y, part);

               if (part && wanted == rows[i])
                  continue;
               rows[i]     = wanted;
               is_same     = false;
               draw_zoomed(v, i, scale, wanted, width, f->bank, lines->fine[i]);
               cut_line(v, lines->fine[i], scale, y, width, BIT(off, 11 + i), BIT(off, 6 + i), REG(v, 6) >> i * 4 & 15u);
            }
         if (!is_same)
            find_tops(&mixer, lines, seen, fine ? scale : 1, &tops);
         else if (from >= end || !memcmp(now, now + before, (size_t)((until - first) * scale) * sizeof(*now)))
         {
            memcpy(out, last, (size_t)(f->wanted * scale) * sizeof(*last));
            continue;
         }
         mix_fine_line(v, f->screen, &mixer, &tops, line, width, from, end, fine != 0, values, colours, to);
         if (!is_same)
         {
            fill_fine_line(&mixer, &tops, scale, 0, from, fine != 0, to);
            fill_fine_line(&mixer, &tops, scale, end, seen, fine != 0, to);
         }
         else if (!made)
         {
            memcpy(to, last, (size_t)(from * scale) * sizeof(*last));
            memcpy(to + end * scale, last + end * scale, (size_t)((seen - end) * scale) * sizeof(*last));
         }
         if (seen < f->wanted)
            memset(to + seen * scale, 0, (size_t)((f->wanted - seen) * scale) * sizeof(*to));
         if (made)
            memcpy(out, made, (size_t)(f->wanted * scale) * sizeof(*made));
      }
   }
}

void system32_video_draw(system32_video_t *v, int screen, UINT32 *picture, size_t pitch, unsigned wanted, bool is_on, UINT8 bank)
{
   const int width   = (int)system32_video_width(v);
   const int seen    = MIN(width, (int)wanted);
   tops_t tops;
   unsigned enabled;
   mixer_t mixer;
   int y;

   if (!is_on)
   {
      for (y = 0; y < SYSTEM32_HEIGHT * v->scale; y++, picture = (UINT32 *)((UINT8 *)picture + pitch))
         memset(picture, 0, wanted * (size_t)v->scale * sizeof(*picture));
      return;
   }
   show_palette(v, screen);
   if (v->scale > 1)
   {
      fine_picture_t f;

      f.v            = v;
      f.pixels       = (UINT8 *)picture;
      f.pitch        = pitch;
      f.screen       = screen;
      f.wanted       = (int)wanted;
      f.enabled      = find_layers(v);
      f.bank         = bank;
      board_bands_run(v->bands, draw_picture_band, &f, BANDS);
      return;
   }
   enabled           = find_layers(v);
   set_up_mixer(v, screen, enabled, &v->lines[0], &mixer);
   for (y = 0; y < SYSTEM32_HEIGHT; y++, picture = (UINT32 *)((UINT8 *)picture + pitch))
   {
      draw_layers(v, &v->lines[0], enabled, y, width, bank, 0);
      find_tops(&mixer, &v->lines[0], seen, 1, &tops);
      mix_line(v, screen, &mixer, &tops, y, seen, picture);
      if ((unsigned)seen < wanted)
         memset(&picture[seen], 0, (wanted - (unsigned)seen) * sizeof(*picture));
   }
}

/******************************************************************************
 Setting it up
******************************************************************************/

#define BUFFERS_SIZE(screens) ((size_t)(screens) * 2 * (sizeof(plane_t) + sizeof(flags_t)))

void system32_video_unpack(UINT8 *to, const UINT8 *rom, size_t size)
{
   /* Of the 8 bytes of a row, the one that two pixels are in */
   static const UINT8 places[8] = { 0, 2, 1, 3, 4, 6, 5, 7 };
   size_t at;
   int i;

   for (at = 0; at + 8 <= size; at += 8)
      for (i = 0; i < 8; i++)
      {
         const UINT8 both = rom[at + places[i]];

         *to++            = both >> 4;
         *to++            = both & 15;
      }
}

void system32_video_reset(system32_video_t *v)
{
   memset(&v->state, 0, sizeof(v->state));
   memset(v->buffers, 0, BUFFERS_SIZE(v->memory.multi32 ? 2 : 1));
   find_buffers(v);
}

bool system32_video_init(system32_video_t *v, const system32_video_memory_t *memory)
{
   const int screens = memory->multi32 ? 2 : 1;
   int i;

   memset(v, 0, sizeof(*v));
   v->memory         = *memory;
   v->scale          = 1;
   if (!(v->buffers = (UINT8 *)malloc(BUFFERS_SIZE(screens))))
      return false;
   for (i = 0; i < screens; i++)
   {
      v->pixels[i]   = (plane_t *)v->buffers + i * 2;
      v->blended[i]  = (flags_t *)(v->buffers + (size_t)screens * 2 * sizeof(plane_t)) + i * 2;
   }
   system32_video_reset(v);
   return true;
}

void system32_video_free(system32_video_t *v)
{
   free(v->buffers);
   free(v->fine);
   v->buffers = NULL;
   v->fine    = NULL;
}

void system32_video_save_state(system32_video_t *v, blockfile_t *file, const char *name)
{
   keep_buffers(v);
   blockfile_new_block(file, name, "");
   blockfile_write(file, &v->state, sizeof(v->state));
   blockfile_write(file, v->buffers, BUFFERS_SIZE(v->memory.multi32 ? 2 : 1));
}

void system32_video_load_state(system32_video_t *v, blockfile_t *file, const char *name)
{
   int i;

   if (!blockfile_find_block(file, name))
      return;
   blockfile_read(file, &v->state, sizeof(v->state));
   blockfile_read(file, v->buffers, BUFFERS_SIZE(v->memory.multi32 ? 2 : 1));
   v->state.front      &= 1;
   for (i = 0; i < 4; i += 2)
   {
      const INT32 most  = i ? LAST_LINE : SYSTEM32_MAX_WIDTH - 1;

      v->state.clip_in[i]     = clamp(v->state.clip_in[i], 0, 0x800);
      v->state.clip_in[i + 1] = clamp(v->state.clip_in[i + 1], -0x800, most);
   }
   find_buffers(v);
}
