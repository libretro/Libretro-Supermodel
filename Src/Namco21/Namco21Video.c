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
 * Namco21Video.c
 *
 * The picture of the Namco System 21: see Namco21Video.h.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, David Haywood, R. Belmont and others), with
 * the corrections of Supermodel's port of it. Portions Copyright (c) the authors of those parts of MAME, used under
 * the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "Namco21Video.h"
#include "OSD/Logger.h"

#define PEN_QUADS      0x2000            /* where theirs begin */
#define PEN_BACKGROUND 0xFF
#define NO_SPRITE      0xFFFF

/******************************************************************************
 The Lists
******************************************************************************/

void namco21_video_swap(namco21_video_t *v)
{
   v->seen           ^= 1;
   v->count[v->seen ^ 1] = 0;
   v->drawn           = false;
}

static INLINE INT64 turn(const INT32 *x, const INT32 *y, int a, int b, int c)
{
   return (INT64)(x[b] - x[a]) * (y[c] - y[a]) - (INT64)(y[b] - y[a]) * (x[c] - x[a]);
}

static void add(namco21_video_t *v, const INT32 *x, const INT32 *y, const INT32 *z, UINT32 colour)
{
   const UINT32 fades = v->memory.long_fades ? 0x1F00 : 0x1E00;
   UINT32 *count      = &v->count[v->seen ^ 1];
   namco21_quad_t *quad;
   INT32 depth;
   int i;

   /* What faces away */
   if (turn(x, y, 0, 1, 2) >= 0 && turn(x, y, 2, 3, 0) >= 0)
      return;
   if (*count >= NAMCO21_MAX_QUADS)
   {
      if (!v->full)
         ErrorLog("Namco System 21: more quads in a frame than there is room for.");
      v->full = true;
      return;
   }
   quad  = &v->quads[v->seen ^ 1][(*count)++];
   depth = (z[0] + z[1] + z[2] + z[3]) / 4;
   depth = MAX(depth, 0);
   for (i = 0; i < 4; i++)
   {
      quad->x[i] = (INT16)x[i];
      quad->y[i] = (INT16)y[i];
   }
   quad->z   = (UINT16)depth;
   /* The palettes are for how far it is, and of the short fades there are two sets */
   if (v->memory.bitmap)
      quad->pen = (UINT16)(PEN_QUADS | (colour & 0xFF) | ((UINT32)depth >> 2 & fades));
   else
      quad->pen = (UINT16)((PEN_QUADS | fades | (colour & 0xFF) | (!v->memory.long_fades && !(colour & 0x200) ? 0x100 : 0))
      - ((UINT32)depth >> 2 & fades));
}

void namco21_video_add_quad(namco21_video_t *v, const UINT16 *source, UINT32 colour)
{
   INT32 x[4], y[4], z[4];
   int i;

   for (i = 0; i < 4; i++)
   {
      x[i] = (INT16)source[i * 3];
      y[i] = (INT16)source[i * 3 + 1];
      z[i] = (INT16)source[i * 3 + 2];
   }
   add(v, x, y, z, colour);
}

/* A quad has six bytes: bit 7 of the first one if it is the last, its colour, and the numbers of the corners */
void namco21_video_add_quads(namco21_video_t *v, const UINT16 *source, const UINT8 *point_ram, UINT32 number)
{
   UINT32 at    = number * 6;
   UINT32 count = NAMCO21_POINT_RAM / 6;

   while (count--)
   {
      const UINT8 code   = point_ram[at & (NAMCO21_POINT_RAM - 1)];
      const UINT8 colour = point_ram[(at + 1) & (NAMCO21_POINT_RAM - 1)];
      INT32 x[4], y[4], z[4];
      int i;

      for (i = 0; i < 4; i++)
      {
         const UINT16 *corner = &source[point_ram[(at + 2 + i) & (NAMCO21_POINT_RAM - 1)] * 3];
         x[i] = (INT16)corner[0];
         y[i] = (INT16)corner[1];
         z[i] = (INT16)corner[2];
      }
      add(v, x, y, z, (code & 0x7Fu) << 8 | colour);
      if (code & 0x80)
         return;
      at += 6;
   }
}

/******************************************************************************
 Drawing Them
******************************************************************************/

/* Where an edge is in a row: @x and @rest / @rows of a pixel */
typedef struct edge
{
   INT32 x, rest, rows;
   INT32 step, step_rest;
} edge_t;

/* From one corner to another that is at least a row below it, @skip rows after it */
static void begin_edge(edge_t *e, INT32 x0, INT32 y0, INT32 x1, INT32 y1, INT32 skip)
{
   INT64 past;

   e->rows      = y1 - y0;
   e->step      = (x1 - x0) / e->rows;
   e->step_rest = (x1 - x0) % e->rows;
   if (e->step_rest < 0)
   {
      e->step--;
      e->step_rest += e->rows;
   }
   past         = (INT64)e->step_rest * skip;
   e->x         = x0 + e->step * skip + (INT32)(past / e->rows);
   e->rest      = (INT32)(past % e->rows);
}

static INLINE void step_edge(edge_t *e)
{
   e->x    += e->step;
   e->rest += e->step_rest;
   if (e->rest >= e->rows)
   {
      e->rest -= e->rows;
      e->x++;
   }
}

/* What is as near as what is there stays behind it */
static INLINE void draw_span(INT32 *row, INT32 x0, INT32 x1, INT32 value)
{
   const INT32 behind = value | 0xFFFF;
   INT32 left         = MAX(MIN(x0, x1), 0);
   const INT32 right  = MIN(MAX(x0, x1), NAMCO21_WIDTH);

   for (; left < right; left++)
      if (row[left] > behind)
         row[left] = value;
}

static void draw_triangle(namco21_video_t *v, const namco21_quad_t *quad, int a, int b, int c, INT32 value)
{
   INT32 x[3], y[3];
   edge_t whole, half;
   int i, k;

   x[0] = quad->x[a];
   x[1] = quad->x[b];
   x[2] = quad->x[c];
   y[0] = quad->y[a];
   y[1] = quad->y[b];
   y[2] = quad->y[c];
   for (i = 0; i < 3; i++)
   {
      k = i == 1 ? 1 : 0;
      if (y[k] > y[k + 1])
      {
         const INT32 swapped_x = x[k];
         const INT32 swapped_y = y[k];
         x[k]     = x[k + 1];
         y[k]     = y[k + 1];
         x[k + 1] = swapped_x;
         y[k + 1] = swapped_y;
      }
   }
   for (i = 0; i < 3; i++)
   {
      x[i] += NAMCO21_WIDTH / 2;
      y[i] += NAMCO21_HEIGHT / 2;
   }
   if (y[0] == y[2] || y[2] <= 0 || y[0] >= NAMCO21_HEIGHT)
      return;
   begin_edge(&whole, x[0], y[0], x[2], y[2], MAX(-y[0], 0));
   for (i = 0; i < 2; i++)
   {
      const INT32 top    = MAX(y[i], 0);
      const INT32 bottom = MIN(y[i + 1], NAMCO21_HEIGHT);
      INT32 row;

      if (top >= bottom)
         continue;
      begin_edge(&half, x[i], y[i], x[i + 1], y[i + 1], top - y[i]);
      for (row = top; row < bottom; row++)
      {
         draw_span(v->frame[row], half.x, whole.x, value);
         step_edge(&half);
         step_edge(&whole);
      }
   }
}

static void draw_quads(namco21_video_t *v)
{
   const namco21_quad_t *quad = v->quads[v->seen];
   const namco21_quad_t *end  = quad + v->count[v->seen];

   memset(v->frame, 0, sizeof(v->frame));
   for (; quad < end; quad++)
   {
      const INT32 value = ((INT32)quad->z - 0x8000) * 0x10000 + quad->pen;
      draw_triangle(v, quad, 0, 1, 2, value);
      draw_triangle(v, quad, 2, 3, 0, value);
   }
   v->drawn = true;
}

/******************************************************************************
 The Sprites
******************************************************************************/

typedef struct area
{
   INT32 left, right, top, bottom;       /* the last ones too */
} area_t;

#define SIGN_EXTEND(value, bits) ((INT32)((UINT32)(value) << (32 - (bits))) >> (32 - (bits)))

static void draw_tile(namco21_video_t *v, const area_t *clip, UINT32 code, UINT32 colour, bool flip_x, bool flip_y,
      INT32 x, INT32 y, INT32 width, INT32 height)
{
   const UINT8 *texels = &v->memory.sprite_texels[(size_t)(code % v->memory.sprite_tiles) * 0x100];
   INT32 step_x        = 0x100000 / width;
   INT32 step_y        = 0x100000 / height;
   INT32 from_x        = 0;
   INT32 from_y        = 0;
   const INT32 right   = MIN(x + width, clip->right + 1);
   const INT32 bottom  = MIN(y + height, clip->bottom + 1);

   if (flip_x)
   {
      from_x = (width - 1) * step_x;
      step_x = -step_x;
   }
   if (flip_y)
   {
      from_y = (height - 1) * step_y;
      step_y = -step_y;
   }
   if (x < clip->left)
   {
      from_x += (clip->left - x) * step_x;
      x       = clip->left;
   }
   if (y < clip->top)
   {
      from_y += (clip->top - y) * step_y;
      y       = clip->top;
   }
   for (; y < bottom; y++, from_y += step_y)
   {
      const UINT8 *row = &texels[(from_y >> 16) * 16];
      UINT16 *to       = &v->sprites[y * NAMCO21_WIDTH];
      INT32 at         = from_x;
      INT32 i;

      for (i = x; i < right; i++, at += step_x)
         if (row[at >> 16] != 0xFF)
            to[i] = (UINT16)(colour | row[at >> 16]);
   }
}

/* How far a sprite is moved from its place, in pixels of the screen */
static INT32 scale_offset(UINT32 offset, UINT32 zoom)
{
   const INT32 moved = (INT32)(((offset & 0xFF) * zoom + 0x8000) >> 16);
   return offset & 0x100 ? -moved : moved;
}

/*
 * The sprite RAM, in words:
 *
 *    0000   sprites, 8 words: format, first tile, x, y, width, height (bit 15 turns them around), and palette in
 *           bits 0-3, priority 4-7, window 8-11
 *    1000   the list of those that are drawn, bit 8 for the last
 *    1200   windows: left, right, top, bottom
 *    2000   formats: first place in the table of tiles, rows 0-3 and columns 4-7, x and y of the middle
 *    4000   the table of tiles, bit 15 for none
 */
static void draw_sprite(namco21_video_t *v, const UINT16 *sprite, INT32 scroll_x, INT32 scroll_y)
{
   const UINT16 *ram      = v->memory.sprite_ram;
   const UINT16 *format   = &ram[0x2000 + (sprite[0] & 0x7FF) * 4];
   const UINT16 *window   = &ram[0x1200 + (sprite[6] >> 8 & 15) * 4];
   const UINT32 colour    = (sprite[6] >> 4 & 15u) << 12 | (sprite[6] & 15u) << 8;
   const bool flip_x      = (sprite[4] & 0x8000) != 0;
   const bool flip_y      = (sprite[5] & 0x8000) != 0;
   const UINT32 width     = sprite[4] & 0x3FF;
   UINT32 screen_rows     = sprite[5] & 0x3FF;
   const UINT32 columns   = format[1] & 0xF0 ? format[1] >> 4 & 15 : 16;
   const UINT32 rows      = format[1] & 0x0F ? format[1] & 15 : 16;
   UINT32 tile            = format[0];
   INT32 x                = SIGN_EXTEND(sprite[2] - scroll_x, 11);
   INT32 y                = SIGN_EXTEND(sprite[3] - scroll_y, 11);
   UINT32 row, column;
   area_t clip;

   clip.left              = MAX(window[0] - scroll_x, 0);
   clip.right             = MIN(window[1] - scroll_x, NAMCO21_WIDTH - 1);
   clip.top               = MAX(window[2] - scroll_y, 0);
   clip.bottom            = MIN(window[3] - scroll_y, NAMCO21_HEIGHT - 1);
   if (!width || !screen_rows || clip.left > clip.right || clip.top > clip.bottom)
      return;
   x -= scale_offset(format[2], (width << 16) / (columns * 16)) * (flip_x ? -1 : 1);
   y -= scale_offset(format[3], (screen_rows << 16) / (rows * 16)) * (flip_y ? -1 : 1);

   for (row = rows; row; row--)
   {
      const INT32 height    = (INT32)(screen_rows / row);
      const INT32 drawn_y   = (INT32)(((screen_rows << 16) / (row * 16) * 16 + 0x8000) >> 16);
      UINT32 screen_columns = width;
      INT32 at              = x;

      if (flip_y)
         y -= height;
      for (column = columns; column; column--, tile++)
      {
         const INT32 across  = (INT32)(screen_columns / column);
         const INT32 drawn_x = (INT32)(((screen_columns << 16) / (column * 16) * 16 + 0x8000) >> 16);
         const UINT16 code   = tile < 0xC000 ? ram[0x4000 + tile] : 0x8000;

         if (flip_x)
            at -= across;
         if (!(code & 0x8000) && drawn_x && drawn_y)
            draw_tile(v, &clip, (UINT32)code + sprite[1], colour, flip_x, flip_y, at, y, drawn_x, drawn_y);
         if (!flip_x)
            at += across;
         screen_columns -= (UINT32)across;
      }
      if (!flip_y)
         y += height;
      screen_rows -= (UINT32)height;
   }
}

void namco21_video_draw_sprites(namco21_video_t *v)
{
   const UINT16 *ram    = v->memory.sprite_ram;
   const INT32 scroll_x = SIGN_EXTEND(v->memory.sprite_position[1], 10);
   const INT32 scroll_y = SIGN_EXTEND(v->memory.sprite_position[0], 9) + 0x20;
   int i;

   memset(v->sprites, 0xFF, sizeof(v->sprites));
   if (!v->memory.sprite_tiles)
      return;
   for (i = 0; i < 0x100; i++)
   {
      const UINT16 which = ram[0x1000 + i];
      draw_sprite(v, &ram[(which & 0xFF) * 8], scroll_x, scroll_y);
      if (which & 0x100)
         return;
   }
}

/******************************************************************************
 The Bitmap
******************************************************************************/

/* The modes: 0 without quads, 5 with quads in front of all, else they are behind. Two of its pens are shadows then. */
static void find_looks(namco21_video_t *v, UINT32 colour, unsigned mode)
{
   const UINT32 above = (colour & 15) << 8;
   int i;

   for (i = 0; i < 256; i++)
      v->looks[i] = (UINT16)(0x1000 | above | (UINT32)i | (mode == 5 ? NAMCO21_QUAD_IS_SEEN : NAMCO21_QUAD_IS_HIDDEN));
   for (i = 0; i < 2; i++)
      v->looks[i] = (UINT16)(above | (UINT32)i
            | (mode == 5 ? NAMCO21_QUAD_IS_SEEN : mode == 0 ? NAMCO21_QUAD_IS_HIDDEN : i ? NAMCO21_QUAD_IS_SHADED : NAMCO21_QUAD_IS_DARKER));
   v->looks[0xFF]  = (UINT16)(above | 0xFF | (mode == 0 ? NAMCO21_QUAD_IS_HIDDEN : NAMCO21_QUAD_IS_SEEN));
}

void namco21_video_draw_bitmap(namco21_video_t *v, const UINT8 *bitmap, unsigned first, unsigned end,
      UINT32 scroll_x, UINT32 scroll_y, UINT32 colour, bool enabled)
{
   const unsigned mode  = v->memory.palette_more[1] >> 8 & 7;
   const UINT32 looks   = (colour & 15) << 3 | mode;
   const unsigned left  = scroll_x & 0xFF;
   const unsigned whole = MIN(NAMCO21_BITMAP_LINE - left, NAMCO21_WIDTH);
   unsigned x;

   if (looks != v->looks_of)
      find_looks(v, colour, mode);
   v->looks_of = looks;
   for (; first < end; first++, scroll_y++)
   {
      const UINT8 *row = &bitmap[(scroll_y * NAMCO21_BITMAP_LINE) & (NAMCO21_BITMAP_SIZE - 1)];
      UINT16 *to       = &v->sprites[first * NAMCO21_WIDTH];

      v->sprites[NAMCO21_SIDES + first] = enabled ? v->looks[0xFF] : NAMCO21_IS_BLACK;
      if (!enabled)
      {
         for (x = 0; x < NAMCO21_WIDTH; x++)
            to[x] = NAMCO21_IS_BLACK;
         continue;
      }
      for (x = 0; x < whole; x++)
         to[x] = v->looks[row[left + x]];
      for (; x < NAMCO21_WIDTH; x++)     /* from the start of the line again */
         to[x] = v->looks[row[left + x - NAMCO21_BITMAP_LINE]];
   }
}

/******************************************************************************
 The Mix
******************************************************************************/

/* How far the sprites of layer 0 are, by bits 8 to 11 of the pen */
const UINT16 namco21_sprite_depths[16] =
{
   0x7FC0, 0x6706, 0x5315, 0x4300, 0x3608, 0x2B92, 0x2323, 0x1C56,
   0x16DA, 0x126D, 0x0EDC, 0x0BFB, 0x09A9, 0x07CA, 0x0648, 0x0510
};

/* Two of a sprite's colours are shadows for what is below them, if that is not the background */
static INLINE UINT32 put_sprite(UINT32 pen, UINT32 sprite)
{
   const UINT32 source = (sprite & 0xFFF) ^ 0xF00;

   switch (source & 0xFF)
   {
      case 0xFF: return pen == PEN_BACKGROUND ? source : pen;
      case 0x00: return pen == PEN_BACKGROUND ? source : 0x4000 | (pen & 0x1FFF);
      case 0x01: return pen == PEN_BACKGROUND ? source : 0x6000 | (pen & 0x1FFF);
   }
   return 0x1000 | source;
}

/* @quad: as in the frame buffer */
static UINT32 mix(UINT32 sprite, INT32 quad, bool by_depth)
{
   const unsigned layer = sprite >> 12 & 3;
   const UINT32 below   = quad ? (UINT32)quad & 0xFFFF : PEN_BACKGROUND;
   UINT32 pen;

   if (layer == 2)
      return quad ? below : put_sprite(PEN_BACKGROUND, sprite);
   if (layer == 1)
      return below;
   pen = put_sprite(below, sprite);
   if (layer == 0 && by_depth && pen >= 0x1000
         && (!(pen & 0x5000) || namco21_sprite_depths[pen >> 8 & 15] > (quad >> 16) + 0x8000))
      return below;
   return pen;
}

/* That of Driver's Eyes: 14 is behind the quads and 15 in front of them */
static UINT32 mix_driver(UINT32 sprite, INT32 quad)
{
   const unsigned layer = sprite >> 12;
   const UINT32 below   = quad ? (UINT32)quad & 0xFFFF : PEN_BACKGROUND;

   if (layer == 14 && !quad)
      return put_sprite(PEN_BACKGROUND, sprite);
   return layer == 15 ? put_sprite(below, sprite) : below;
}

static INLINE UINT32 mix_bitmap(UINT32 look, INT32 quad)
{
   if (quad)
      switch (look & NAMCO21_QUAD_BITS)
      {
         case NAMCO21_QUAD_IS_SEEN:   return (UINT32)quad & 0x7FFF;
         case NAMCO21_QUAD_IS_DARKER: return 0x4000 | ((UINT32)quad & 0x1FFF);
         case NAMCO21_QUAD_IS_SHADED: return 0x6000 | ((UINT32)quad & 0x1FFF);
      }
   return look & 0x1FFF;
}

bool namco21_video_mixes_by_depth(const namco21_video_t *v)
{
   const unsigned way = v->memory.palette_more[0] >> 8 & 7;
   return way != 0 && way != 2;
}

void namco21_video_set_colour(namco21_video_t *v, UINT32 index)
{
   v->colours[index] = (UINT32)v->memory.palette[index] << 8 | (v->memory.palette_more[index] & 0xFF);
   v->colours_changed = true;
}

void namco21_video_draw(namco21_video_t *v, UINT32 *out, size_t pitch, bool enabled)
{
   const bool by_depth = namco21_video_mixes_by_depth(v);
   int x, y;

   if (enabled)
   {
      if (!v->drawn)
         draw_quads(v);
      if (!v->memory.bitmap)
         namco21_video_draw_sprites(v);
   }
   for (y = 0; y < NAMCO21_HEIGHT; y++, out = (UINT32 *)((UINT8 *)out + pitch))
   {
      const INT32 *quads    = v->frame[y];
      const UINT16 *sprites = &v->sprites[y * NAMCO21_WIDTH];

      if (!enabled)
         memset(out, 0, NAMCO21_WIDTH * sizeof(*out));
      else if (v->memory.bitmap)
         for (x = 0; x < NAMCO21_WIDTH; x++)
            out[x] = sprites[x] & NAMCO21_IS_BLACK ? 0 : v->colours[mix_bitmap(sprites[x], quads[x])];
      else
         for (x = 0; x < NAMCO21_WIDTH; x++)
         {
            UINT32 pen = quads[x] ? (UINT32)quads[x] & 0xFFFF : PEN_BACKGROUND;
            if (sprites[x] != NO_SPRITE)
               pen     = v->memory.driver ? mix_driver(sprites[x], quads[x]) : mix(sprites[x], quads[x], by_depth);
            out[x]     = v->colours[pen & (NAMCO21_COLOURS - 1)];
         }
   }
}

/******************************************************************************
 Setup and States
******************************************************************************/

void namco21_video_init(namco21_video_t *v, const namco21_video_memory_t *memory)
{
   memset(v, 0, sizeof(*v));
   v->memory   = *memory;
   v->looks_of = ~(UINT32)0;
}

void namco21_video_save_state(const namco21_video_t *v, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 21 Quads", "");
   blockfile_write(file, v, offsetof(namco21_video_t, memory));
}

void namco21_video_load_state(namco21_video_t *v, blockfile_t *file)
{
   UINT32 i;

   if (blockfile_find_block(file, "Namco System 21 Quads"))
      blockfile_read(file, v, offsetof(namco21_video_t, memory));
   v->seen &= 1;
   for (i = 0; i < 2; i++)
      v->count[i] = MIN(v->count[i], NAMCO21_MAX_QUADS);
   for (i = 0; i < NAMCO21_COLOURS; i++)
      namco21_video_set_colour(v, i);
   v->drawn = false;
}
