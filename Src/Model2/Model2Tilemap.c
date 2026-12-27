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
 * Model2Tilemap.c
 *
 * The 2D layers of the Sega Model 2: see Model2Tilemap.h.
 *
 * There are four tilemaps of 64 by 64 tiles with 8 by 8 pixels, in two pairs. In
 * tile RAM, in words:
 *
 *    0000  the tilemaps, 1000 each: bits 7-14 are the 16 colours, bit 15 has the
 *          tile in front of the 3D
 *    4000  for each of them and line how far it is scrolled to the right, 200 each
 *    5000  the same for all lines, or with bit 15 to use those
 *    5004  how far they are scrolled up, or with bit 15 that they are off. Bits 13
 *          and 14 of the first of a pair have the screen split between the two.
 *    6000  a bit for each 8 pixels of a line, which of the pair is there if the
 *    6800  screen is not split
 */

#include <string.h>

#include <boolean.h>
#include <retro_inline.h>

#include "Model2Tilemap.h"

#define WIDTH       496
#define CELLS       (WIDTH / 8)

#define LINE_SCROLL 0x4000
#define SCROLL_X    0x5000
#define SCROLL_Y    0x5004
#define MASKS       0x6000

/* What a line of a tilemap is drawn with */
typedef struct layer
{
   const model2_tilemap_t *tilemap;
   const UINT16 *tiles;
   UINT32 row;                        /* of the tiles, in words */
   UINT32 scroll;
   UINT32 *behind;
   UINT32 *front;
   UINT32 *patterns;                  /* the groups that it has, by bit */
   UINT32 *colours;
   bool opaque;                       /* there is nothing behind it */
   bool split;
} layer_t;

static INLINE void draw_pixels(UINT32 *out, UINT32 pixels, const UINT32 *colours, int count)
{
   for (; count && pixels; count--, pixels <<= 4, out++)
      if (pixels >> 28)
         *out = colours[pixels >> 28];
}

static INLINE void draw_opaque(UINT32 *out, UINT32 pixels, const UINT32 *colours, int count)
{
   for (; count; count--, pixels <<= 4)
      *out++ = colours[pixels >> 28];
}

/* The pixels @x to @end of a line */
static void draw_span(const layer_t *layer, int x, int end)
{
   const UINT16 *char_ram = layer->tilemap->char_ram;

   while (x < end)
   {
      const UINT32 column   = ((UINT32)x + layer->scroll) & 511;
      const UINT32 tile     = layer->tiles[column >> 3];
      const UINT32 address  = ((tile & layer->tilemap->tile_mask) * 16 + layer->row) & (MODEL2_CHAR_RAM_WORDS - 1);
      const UINT32 *colours = &layer->tilemap->palette[((tile >> 7) & 0xFF) * 16];
      const bool front      = (tile & 0x8000) != 0;
      UINT32 pixels         = ((UINT32)char_ram[address] << 16) | char_ram[address + 1];
      const UINT32 group    = (tile >> 9) & 63;      /* of 4 times 16 colours */
      int count             = 8 - (int)(column & 7);

      layer->patterns[address >> 17] |= 1u << ((address >> 12) & 31);
      layer->colours[group >> 5]     |= 1u << (group & 31);
      pixels              <<= (column & 7) * 4;
      if (count > end - x)
         count              = end - x;
      if (layer->opaque && (!front || !layer->split))
      {
         if (count == 8)
            draw_opaque(&layer->behind[x], pixels, colours, 8);
         else
            draw_opaque(&layer->behind[x], pixels, colours, count);
      }
      if (pixels && (front || !layer->opaque))
      {
         UINT32 *out        = front ? layer->front : layer->behind;

         if (count == 8)
            draw_pixels(&out[x], pixels, colours, 8);
         else
            draw_pixels(&out[x], pixels, colours, count);
      }
      x                    += count;
   }
}

/* Whether any of the groups has been written to since */
static bool is_written(const UINT32 *written, const UINT32 *groups, UINT32 since)
{
   unsigned i;

   for (i = 0; i < MODEL2_TILE_GROUPS; i++)
      if (written[i] >= since && (groups[i >> 5] >> (i & 31) & 1))
         return true;
   return false;
}

/* Whether a line is as it was drawn the last time */
static bool is_same(const model2_tilemap_t *tilemap, const model2_tilemap_line_t *line, const UINT16 *scroll,
      const UINT16 *masks)
{
   const UINT32 since = line->drawn;
   unsigned i;

   if (!since || memcmp(line->registers, &tilemap->tile_ram[SCROLL_X], sizeof(line->registers))
         || memcmp(line->scroll, scroll, sizeof(line->scroll)) || memcmp(line->masks, masks, sizeof(line->masks)))
      return false;
   for (i = 0; i < line->num_rows; i++)
      if (tilemap->tiles_written[line->rows[i]] >= since)
         return false;
   return (tilemap->last_pattern < since || !is_written(tilemap->patterns_written, line->patterns, since))
       && (tilemap->last_colour < since || !is_written(tilemap->colours_written, line->colours, since));
}

void model2_tilemap_forget(model2_tilemap_t *tilemap)
{
   unsigned i;

   for (i = 0; i < MODEL2_TILEMAP_LINES; i++)
      tilemap->lines[i].drawn = 0;
   memset(tilemap->tiles_written, 0, sizeof(tilemap->tiles_written));
   memset(tilemap->patterns_written, 0, sizeof(tilemap->patterns_written));
   memset(tilemap->colours_written, 0, sizeof(tilemap->colours_written));
   tilemap->last_pattern = 0;
   tilemap->last_colour  = 0;
   tilemap->now          = 0;
}

bool model2_tilemap_draw_line(model2_tilemap_t *tilemap, unsigned y, UINT32 *behind, UINT32 *front)
{
   const UINT16 *ram           = tilemap->tile_ram;
   model2_tilemap_line_t *line = &tilemap->lines[y];
   UINT16 scroll[4], masks[8];
   layer_t layer;
   int number, x;

   /* What is written from here on is newer than this line */
   if (!++tilemap->now)
   {
      model2_tilemap_forget(tilemap);
      tilemap->now   = 1;
   }
   for (x = 0; x < 4; x++)
   {
      scroll[x]      = ram[LINE_SCROLL + (x << 9) + y];
      masks[x]       = ram[MASKS + y * 4 + x];
      masks[4 + x]   = ram[MASKS + 0x800 + y * 4 + x];
   }
   if (is_same(tilemap, line, scroll, masks))
   {
      line->drawn    = tilemap->now;
      return false;
   }
   line->drawn       = tilemap->now;
   line->num_rows    = 0;
   line->patterns[0] = line->patterns[1] = 0;
   line->colours[0]  = 1;                         /* that of the background */
   line->colours[1]  = 0;
   memcpy(line->registers, &ram[SCROLL_X], sizeof(line->registers));
   memcpy(line->scroll, scroll, sizeof(scroll));
   memcpy(line->masks, masks, sizeof(masks));

   for (x = 0; x < WIDTH; x++)
      behind[x]      = tilemap->palette[0];
   memset(front, 0, WIDTH * sizeof(*front));

   layer.tilemap     = tilemap;
   layer.behind      = behind;
   layer.front       = front;
   layer.patterns    = line->patterns;
   layer.colours     = line->colours;
   for (number = 3; number >= 0; number--)
   {
      const UINT32 scroll_y = ram[SCROLL_Y + number];
      const UINT32 row      = (scroll_y + y) & 511;
      const UINT32 mode     = (ram[SCROLL_Y + (number & 2)] >> 13) & 3;
      UINT32 scroll_x       = ram[SCROLL_X + number];
      int first, split;

      if ((scroll_y & 0x8000) || (mode && (number & 1)))
         continue;
      if (scroll_x & 0x8000)
         scroll_x           = scroll[number];
      layer.row             = (row & 7) * 2;
      layer.scroll          = 0u - scroll_x;
      layer.opaque          = number >= 2;
      layer.split           = mode != 0;

      if (!mode)
      {
         const UINT16 *mask  = &masks[(number & 2) * 2];
         const UINT32 want   = number & 1;
         int cell            = 0;

         line->rows[line->num_rows++] = (UINT8)((number << 6) | (row >> 3));
         layer.tiles         = &ram[(number << 12) | ((row >> 3) << 6)];
#define IS_MINE(cell) ((((UINT32)mask[(cell) >> 4] >> (~(cell) & 15)) & 1) == want)
         while (cell < CELLS)
         {
            const int start  = cell;

            while (cell < CELLS && IS_MINE(cell))
               cell++;
            draw_span(&layer, start * 8, cell * 8);
            while (cell < CELLS && !IS_MINE(cell))
               cell++;
         }
#undef IS_MINE
         continue;
      }

      /* Which one is above, or to the left */
      if (mode == 1)
      {
         const UINT32 line  = 0u - scroll_y;

         first              = number ^ ((line & 0x200) ? 0 : 1) ^ (y >= (line & 511));
         split              = WIDTH;
      }
      else
      {
         first              = number ^ ((scroll_x & 0x200) ? 0 : 1);
         split              = (int)(scroll_x & 511);
         if (split > WIDTH)
            split           = WIDTH;
      }
      line->rows[line->num_rows++] = (UINT8)((first << 6) | (row >> 3));
      line->rows[line->num_rows++] = (UINT8)(((first ^ 1) << 6) | (row >> 3));
      layer.tiles           = &ram[(first << 12) | ((row >> 3) << 6)];
      draw_span(&layer, 0, split);
      layer.tiles           = &ram[((first ^ 1) << 12) | ((row >> 3) << 6)];
      draw_span(&layer, split, WIDTH);
   }
   return true;
}
