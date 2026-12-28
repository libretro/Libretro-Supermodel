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
#include <libretro.h>
#include <retro_inline.h>
#include <features/features_cpu.h>

#include "Model2Tilemap.h"
#include "CPU/VectorTargets.h"

#define WIDTH       496
#define CELLS       (WIDTH / 8)

#define LINE_SCROLL 0x4000
#define SCROLL_X    0x5000
#define SCROLL_Y    0x5004
#define MASKS       0x6000

/* What a line of a tilemap is drawn with */
typedef struct model2_layer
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
   int i;

   for (i = 0; i < count; i++)
   {
      const UINT32 pixel  = pixels >> (28 - i * 4) & 15;
      const UINT32 colour = colours[pixel];
      const UINT32 before = out[i];

      out[i] = pixel ? colour : before;
   }
}

static INLINE void draw_opaque(UINT32 *out, UINT32 pixels, const UINT32 *colours, int count)
{
   int i;

   if (!pixels)
   {
      const UINT32 colour = colours[0];

      for (i = 0; i < count; i++)
         out[i] = colour;
      return;
   }
   for (i = 0; i < count; i++)
      out[i] = colours[pixels >> (28 - i * 4) & 15];
}

#define SPAN(name)                          name ## _c
#define SPAN_TARGET
#define SPAN_OPAQUE(out, pixels, colours)   draw_opaque(out, pixels, colours, 8)
#define SPAN_PIXELS(out, pixels, colours)   draw_pixels(out, pixels, colours, 8)
#include "Model2Span.h"
#undef SPAN
#undef SPAN_TARGET
#undef SPAN_OPAQUE
#undef SPAN_PIXELS

#if defined(HAVE_KERNELS_AVX2)
/* The lower three bits of a pixel select one of 8 colours, and the upper one which 8 */
FOR_TARGET("avx2") static INLINE __m256i spread(UINT32 pixels)
{
   return _mm256_srlv_epi32(_mm256_set1_epi32((int)pixels), _mm256_setr_epi32(28, 24, 20, 16, 12, 8, 4, 0));
}

FOR_TARGET("avx2") static INLINE __m256i look_up(__m256i numbers, const UINT32 *colours)
{
   const __m256i lower = _mm256_permutevar8x32_epi32(_mm256_loadu_si256((const __m256i *)colours), numbers);
   const __m256i upper = _mm256_permutevar8x32_epi32(_mm256_loadu_si256((const __m256i *)(colours + 8)), numbers);

   return _mm256_castps_si256(_mm256_blendv_ps(_mm256_castsi256_ps(lower), _mm256_castsi256_ps(upper),
            _mm256_castsi256_ps(_mm256_slli_epi32(numbers, 28))));
}

FOR_TARGET("avx2") static INLINE void draw_opaque_avx2(UINT32 *out, UINT32 pixels, const UINT32 *colours)
{
   _mm256_storeu_si256((__m256i *)out, look_up(spread(pixels), colours));
}

FOR_TARGET("avx2") static INLINE void draw_pixels_avx2(UINT32 *out, UINT32 pixels, const UINT32 *colours)
{
   const __m256i numbers = spread(pixels);
   const __m256i empty   = _mm256_cmpeq_epi32(_mm256_slli_epi32(numbers, 28), _mm256_setzero_si256());

   _mm256_storeu_si256((__m256i *)out, _mm256_blendv_epi8(look_up(numbers, colours),
            _mm256_loadu_si256((const __m256i *)out), empty));
}

#define SPAN(name)                          name ## _avx2
#define SPAN_TARGET                         FOR_TARGET("avx2")
#define SPAN_OPAQUE(out, pixels, colours)   draw_opaque_avx2(out, pixels, colours)
#define SPAN_PIXELS(out, pixels, colours)   draw_pixels_avx2(out, pixels, colours)
#include "Model2Span.h"
#endif

/* Whether the two of the 64 tiles that a line may not show are empty as well, so that it does not
 * matter how far it is scrolled to the right */
static bool is_empty(const layer_t *layer)
{
   const model2_tilemap_t *tilemap = layer->tilemap;
   UINT32 column = layer->scroll + WIDTH;
   int i;

   for (i = 0; i < 2; i++, column += 8)
   {
      const UINT32 tile    = layer->tiles[(column & 511) >> 3];
      const UINT32 address = ((tile & tilemap->tile_mask) * 16 + layer->row) & (MODEL2_CHAR_RAM_WORDS - 1);

      if (     tilemap->char_ram[address] || tilemap->char_ram[address + 1]
            || (layer->opaque && ((tile ^ layer->tiles[((column + 16) & 511) >> 3]) & 0x7F80)))
         return false;
      layer->patterns[address >> 17]   |= 1u << ((address >> 12) & 31);
      layer->colours[tile >> 14 & 1]   |= 1u << ((tile >> 9) & 31);
   }
   return true;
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
   const UINT32 since      = line->drawn;
   const UINT16 *registers = &tilemap->tile_ram[SCROLL_X];
   unsigned i;

   if (!since || memcmp(&line->registers[4], &registers[4], 4 * sizeof(registers[0])) || memcmp(line->masks, masks, sizeof(line->masks)))
      return false;
   for (i = 0; i < 4; i++)
      if (!(line->stays >> i & 1) && (line->registers[i] != registers[i] || ((registers[i] & 0x8000) && line->scroll[i] != scroll[i])))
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

void model2_tilemap_set_cpu(model2_tilemap_t *tilemap, UINT64 cpu)
{
   tilemap->draw_span = draw_span_c;
#if defined(HAVE_KERNELS_AVX2)
   if (cpu & RETRO_SIMD_AVX2)
      tilemap->draw_span = draw_span_avx2;
#endif
   (void)cpu;
}

bool model2_tilemap_draw_line(model2_tilemap_t *tilemap, unsigned y, UINT32 *behind, UINT32 *front)
{
   const UINT16 *ram           = tilemap->tile_ram;
   model2_tilemap_line_t *line = &tilemap->lines[y];
   UINT16 scroll[4], masks[8];
   bool (*draw_span)(const layer_t *layer, int x, int end);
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
   line->stays       = 0;
   line->patterns[0] = line->patterns[1] = 0;
   line->colours[0]  = 1;                         /* that of the background */
   line->colours[1]  = 0;
   memcpy(line->registers, &ram[SCROLL_X], sizeof(line->registers));
   memcpy(line->scroll, scroll, sizeof(scroll));
   memcpy(line->masks, masks, sizeof(masks));

   behind[0]         = tilemap->palette[0];
   for (x = 1; x < WIDTH; x *= 2)
      memcpy(&behind[x], behind, (size_t)(x * 2 < WIDTH ? x : WIDTH - x) * sizeof(*behind));
   memset(front, 0, WIDTH * sizeof(*front));

   if (!tilemap->draw_span)
      model2_tilemap_set_cpu(tilemap, cpu_features_get());
   draw_span         = tilemap->draw_span;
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
      {
         line->stays       |= 1u << number;
         continue;
      }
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
         /* The last word has 14 cells */
         const UINT32 all    = mask[0] & mask[1] & mask[2] & (mask[3] | 3u);
         const UINT32 any    = mask[0] | mask[1] | mask[2] | (mask[3] & 0xFFFCu);
         int cell            = 0;

         line->rows[line->num_rows++] = (UINT8)((number << 6) | (row >> 3));
         layer.tiles         = &ram[(number << 12) | ((row >> 3) << 6)];
         /* Mostly all of the line is of one of the two */
         if (want ? !any : all == 0xFFFF)
         {
            line->stays     |= 1u << number;
            continue;
         }
         if (want ? all == 0xFFFF : !any)
         {
            if (draw_span(&layer, 0, WIDTH) && is_empty(&layer))
               line->stays  |= 1u << number;
            continue;
         }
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
