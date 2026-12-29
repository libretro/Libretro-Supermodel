/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011-2012 Bart Trzynadlowski, Nik Henson 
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
 * TileGen.c
 *
 * Sega Model 3 tile generator device: its memory and registers, and the
 * drawing of its layers.
 *
 * The four layers are A, A', B and B'. Each pair shares a colour offset
 * register and a palette decoded with it; a mask, a bit for every 32 pixels
 * of every line, chooses between the primary layer of a pair and its
 * alternate. A layer has 8x8 tiles of 4 or 8 bits per pixel, named two to a
 * word, and is scrolled as a whole or line by line.
 *
 * VRAM:
 *    0x00000-0xF5FFF  Tile patterns
 *    0xF6000-0xF6FFF  Line scroll tables, 0x400 bytes per layer
 *    0xF7000-0xF77FF  Line masks
 *    0xF8000-0xFFFFF  Name tables, 0x2000 bytes per layer
 *    0x100000-0x11FFFF Palette, 32768 colours of 15 bits and a transparency bit
 */

#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define TILEGEN_SSE2
#elif defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(_M_ARM64)
#include <arm_neon.h>
#define TILEGEN_NEON
#endif

#include "TileGen.h"
#include "OSD/Logger.h"

#define VRAM_SIZE       0x120000
#define PALETTE_SIZE    0x8000
#define OPAQUE          0x1000000   /* a colour of at least this has alpha */
#define TABLES          0xF6000     /* what is not for patterns starts here */
#define NAMES           0xF8000

/*
 * Colours
 */

static void update_colour_offset(tilegen_colour_offset_t *offset, UINT32 reg)
{
   int i;

   offset->b = 2 * (INT32)(INT8)((reg >> 16) & 0xFF);
   offset->g = 2 * (INT32)(INT8)((reg >> 8) & 0xFF);
   offset->r = 2 * (INT32)(INT8)((reg >> 0) & 0xFF);

   for (i = 0; i < 32; i++)
   {
      const int c = (i * 255) / 31;
      const int r = offset->r + c;
      const int g = offset->g + c;
      const int b = offset->b + c;
      offset->table_r[i] = (UINT32)(r > 255 ? 255 : r < 0 ? 0 : r);
      offset->table_g[i] = (UINT32)(g > 255 ? 255 : g < 0 ? 0 : g) << 8;
      offset->table_b[i] = (UINT32)(b > 255 ? 255 : b < 0 ? 0 : b) << 16;
   }
}

/* A palette entry as the colour that is drawn: 0 if it is transparent */
static UINT32 colour32(const tilegen_colour_offset_t *offset, UINT32 data)
{
   const UINT32 opaque = ((data >> 15) & 1) - 1;   /* all bits set if opaque */
   return opaque & (0xFF000000 | offset->table_b[(data >> 10) & 0x1F] | offset->table_g[(data >> 5) & 0x1F]
      | offset->table_r[data & 0x1F]);
}

/* The colours have changed: they are made again when something is drawn with them */
static void forget_palette(tilegen_t *tilegen, int pair)
{
   if (!++tilegen->pal_version[pair])
   {
      memset(tilegen->pal16_version[pair], 0, sizeof(tilegen->pal16_version[pair]));
      memset(tilegen->pal256_version[pair], 0, sizeof(tilegen->pal256_version[pair]));
      tilegen->pal_version[pair] = 1;
   }
}

static void make_colours(tilegen_t *tilegen, int pair, unsigned first)
{
   const tilegen_colour_offset_t *offset = &tilegen->colour_offset[pair];
   const UINT32 *src                     = (const UINT32 *)(tilegen->vram + 0x100000) + first;
   UINT32 *dst                           = tilegen->pal[pair] + first;
   int i;

   for (i = 0; i < 16; i++)
      dst[i] = colour32(offset, src[i]);
   tilegen->pal16_version[pair][first / 16] = tilegen->pal_version[pair];
}

/* The 16 colours from @first on, or the 256, for the line that is drawn */
static INLINE const UINT32 *colours_16(tilegen_t *tilegen, int pair, unsigned first)
{
   tilegen->uses[first / 8192] |= (UINT32)1 << (first / 256 % 32);
   if (tilegen->pal16_version[pair][first / 16] != tilegen->pal_version[pair])
      make_colours(tilegen, pair, first);
   return tilegen->pal[pair] + first;
}

static INLINE const UINT32 *colours_256(tilegen_t *tilegen, int pair, unsigned first)
{
   tilegen->uses[first / 8192] |= (UINT32)1 << (first / 256 % 32);
   if (tilegen->pal256_version[pair][first / 256] != tilegen->pal_version[pair])
   {
      unsigned i;
      for (i = 0; i < 256; i += 16)
         colours_16(tilegen, pair, first + i);
      tilegen->pal256_version[pair][first / 256] = tilegen->pal_version[pair];
   }
   return tilegen->pal[pair] + first;
}

/*
 * Memory and registers
 */

/* Nothing is known of what is shown any more */
static void forget_lines(tilegen_t *tilegen)
{
   tilegen->patterns_version++;
   memset(tilegen->names_written, true, sizeof(tilegen->names_written));
}

void tilegen_write_ram32(tilegen_t *tilegen, unsigned addr, UINT32 data)
{
   UINT32 *word = (UINT32 *)&tilegen->vram[addr];

   if (*word == data)
      return;
   *word = data;
   if (addr >= 0x100000)
   {
      /* A colour: into both decoded palettes */
      const unsigned colour   = (addr - 0x100000) / 4;
      tilegen->pal[0][colour] = colour32(&tilegen->colour_offset[0], data);
      tilegen->pal[1][colour] = colour32(&tilegen->colour_offset[1], data);
      tilegen->colours_changed[colour / 256] = ++tilegen->colours_version;
   }
   else if (addr < TABLES)
      tilegen->patterns_version++;
   else
   {
      /* Lines have the values of the other tables */
      if (addr >= NAMES)
         tilegen->names_written[(addr - NAMES) / 0x2000][(addr / 128) & 63] = true;
      tilegen->tables_version++;
   }
}

void tilegen_write_ram8(tilegen_t *tilegen, unsigned addr, UINT8 data)
{
   const UINT32 shift = (addr & 3) * 8;
   UINT32 word        = tilegen_read_ram32(tilegen, addr & ~3u);
   word               = (word & ~((UINT32)0xff << shift)) | ((UINT32)data << shift);
   tilegen_write_ram32(tilegen, addr & ~3u, word);
}

void tilegen_write_ram16(tilegen_t *tilegen, unsigned addr, UINT16 data)
{
   /* As before, an odd address is that of the half after it */
   const unsigned at  = (addr & 1) ? addr + 1 : addr;
   const UINT32 shift = (at & 2) * 8;
   UINT32 word;

   if (at >= VRAM_SIZE)
      return;
   word = tilegen_read_ram32(tilegen, at & ~3u);
   word = (word & ~((UINT32)0xffff << shift)) | ((UINT32)data << shift);
   tilegen_write_ram32(tilegen, at & ~3u, word);
}

void tilegen_write_register(tilegen_t *tilegen, unsigned reg, UINT32 data)
{
   reg &= 0xFF;

   switch (reg)
   {
      case 0x40:  /* layer A/A' colour offset */
      case 0x44:  /* layer B/B' colour offset */
         if (tilegen->regs[reg / 4] != data)
         {
            update_colour_offset(&tilegen->colour_offset[(reg - 0x40) / 4], data);
            forget_palette(tilegen, (int)(reg - 0x40) / 4);
         }
         break;
      case 0x10:  /* IRQ acknowledge */
         irq_deassert(tilegen->irq, data & 0xFF);
         break;
      default:    /* 0x08 the line of the ping-pong flip, 0x0C, 0x20 layer modes, 0x60-0x6C scrolling */
         break;
   }

   /* Modify register */
   tilegen->regs[reg / 4] = data;
}

/*
 * Drawing
 */

/* A pixel over another: that one stays if the colour is transparent, which is 0. There is
 * no saying which it will be, so this does not jump. */
#define PUT_PIXEL(dest, colour) \
   (*(dest) = (colour) | (*(dest) & ~(UINT32)((INT32)(colour) >> 31)))

/* Two 4-bit tiles, from pixel @h_start to @h_end of their 16. Gives all the
 * colours drawn in one. */
static UINT32 draw_4bit_pair(tilegen_t *tilegen, int pair, UINT32 tile_data, int h_start, int h_end, int v_fine,
      UINT32 *dest)
{
   const UINT32 *vram = (const UINT32 *)tilegen->vram;
   UINT32 drawn       = 0;
   int tile;

   for (tile = 0; tile < 2; tile++)
   {
      const UINT32 name = (tile ? tile_data : tile_data >> 16) & 0xFFFF;  /* first 8 pixels use the upper half */
      const int start   = h_start > tile * 8 ? h_start : tile * 8;
      const int end     = h_end < tile * 8 + 8 ? h_end : tile * 8 + 8;
      const UINT32 *colours;
      UINT32 pattern, at;
      int i;

      if (start >= end)
         continue;

      /* Each pattern word has the 8 pixels of a line of a tile, 4 bits each */
      at                     = (((name & 0x3FFF) << 1) | (name >> 15)) * 8 + v_fine;
      pattern                = vram[at];
      tilegen->reads_tables |= at >= TABLES / 4;
      colours = colours_16(tilegen, pair, name & 0x7FF0);
      if (pattern == 0 && colours[0] < OPAQUE)   /* blank tile */
         continue;

      if (end - start == 8)      /* nearly always all of it */
      {
         UINT32 *to = dest + start - h_start;
         for (i = 0; i < 8; i++)
         {
            const UINT32 colour = colours[(pattern >> (28 - i * 4)) & 15];
            drawn |= colour;
            PUT_PIXEL(&to[i], colour);
         }
         continue;
      }
      pattern <<= (start & 7) * 4;
      for (i = start; i < end; i++)
      {
         const UINT32 colour = colours[pattern >> 28];
         pattern <<= 4;
         drawn   |= colour;
         PUT_PIXEL(&dest[i - h_start], colour);
      }
   }
   return drawn;
}

/* The same of 8-bit tiles */
static UINT32 draw_8bit_pair(tilegen_t *tilegen, int pair, UINT32 tile_data, int h_start, int h_end, int v_fine,
      UINT32 *dest)
{
   const UINT32 *vram = (const UINT32 *)tilegen->vram;
   UINT32 drawn       = 0;
   int part;

   for (part = 0; part < 4; part++)    /* each pattern word contains 4 pixels, two of them make a tile */
   {
      const UINT32 name = ((part & 2) ? tile_data : tile_data >> 16) & 0xFFFF;
      const int start   = h_start > part * 4 ? h_start : part * 4;
      const int end     = h_end < part * 4 + 4 ? h_end : part * 4 + 4;
      const UINT32 *colours;
      UINT32 pattern, at;
      int i;

      if (start >= end)
         continue;

      at                     = (name & 0x3FFF) * 16 + v_fine * 2 + (part & 1);
      pattern                = vram[at];
      tilegen->reads_tables |= at >= TABLES / 4;
      colours = colours_256(tilegen, pair, name & 0x7F00);
      if (pattern == 0 && colours[0] < OPAQUE)   /* blank */
         continue;

      if (end - start == 4)
      {
         UINT32 *to = dest + start - h_start;
         for (i = 0; i < 4; i++)
         {
            const UINT32 colour = colours[(pattern >> (24 - i * 8)) & 0xFF];
            drawn |= colour;
            PUT_PIXEL(&to[i], colour);
         }
         continue;
      }
      pattern <<= (start & 3) * 8;
      for (i = start; i < end; i++)
      {
         const UINT32 colour = colours[pattern >> 24];
         pattern <<= 8;
         drawn   |= colour;
         PUT_PIXEL(&dest[i - h_start], colour);
      }
   }
   return drawn;
}

/*
 * Nearly all of what is drawn is whole pairs of tiles, many next to each other. These are
 * four pixels of them at a time.
 */
#if defined(TILEGEN_SSE2)
typedef __m128i drawn_t;

#define NOTHING_DRAWN()       _mm_setzero_si128()
#define HAS_DRAWN(drawn)      (_mm_movemask_ps(_mm_castsi128_ps(drawn)) != 0)

static INLINE drawn_t put_4_pixels(UINT32 *dest, UINT32 a, UINT32 b, UINT32 c, UINT32 d, drawn_t drawn)
{
   const __m128i colours = _mm_unpacklo_epi64(_mm_unpacklo_epi32(_mm_cvtsi32_si128((int)a), _mm_cvtsi32_si128((int)b)),
         _mm_unpacklo_epi32(_mm_cvtsi32_si128((int)c), _mm_cvtsi32_si128((int)d)));
   const __m128i behind  = _mm_andnot_si128(_mm_srai_epi32(colours, 31), _mm_loadu_si128((const __m128i *)dest));

   _mm_storeu_si128((__m128i *)dest, _mm_or_si128(colours, behind));
   return _mm_or_si128(drawn, colours);
}
#elif defined(TILEGEN_NEON)
typedef uint32x4_t drawn_t;

#define NOTHING_DRAWN()       vdupq_n_u32(0)
#define HAS_DRAWN(drawn)      ((vgetq_lane_u32(drawn, 0) | vgetq_lane_u32(drawn, 1) | vgetq_lane_u32(drawn, 2) \
      | vgetq_lane_u32(drawn, 3)) >= OPAQUE)

static INLINE drawn_t put_4_pixels(UINT32 *dest, UINT32 a, UINT32 b, UINT32 c, UINT32 d, drawn_t drawn)
{
   uint32x4_t colours = vdupq_n_u32(a);

   colours = vsetq_lane_u32(b, colours, 1);
   colours = vsetq_lane_u32(c, colours, 2);
   colours = vsetq_lane_u32(d, colours, 3);
   vst1q_u32(dest, vbslq_u32(vcltq_s32(vreinterpretq_s32_u32(colours), vdupq_n_s32(0)), colours, vld1q_u32(dest)));
   return vorrq_u32(drawn, colours);
}
#else
typedef UINT32 drawn_t;

#define NOTHING_DRAWN()       0
#define HAS_DRAWN(drawn)      ((drawn) >= OPAQUE)

static INLINE drawn_t put_4_pixels(UINT32 *dest, UINT32 a, UINT32 b, UINT32 c, UINT32 d, drawn_t drawn)
{
   PUT_PIXEL(&dest[0], a);
   PUT_PIXEL(&dest[1], b);
   PUT_PIXEL(&dest[2], c);
   PUT_PIXEL(&dest[3], d);
   return drawn | a | b | c | d;
}
#endif

/* @count pairs of 4-bit tiles, from @column of the 32 in the row @names on. Gives whether there
 * is anything to see. */
static bool draw_4bit_tiles(tilegen_t *tilegen, int pair, const UINT32 *names, unsigned column, int count, int v_fine,
      UINT32 *dest)
{
   const UINT32 *vram    = (const UINT32 *)tilegen->vram;
   const UINT32 *colours = NULL;
   UINT32 last           = 0;
   UINT32 highest        = 0;
   UINT32 blank          = 0;
   bool has_blank        = false;
   drawn_t drawn         = NOTHING_DRAWN();

   for (; count > 0; count--, column++)
   {
      const UINT32 data = names[column & 31];
      bool is_blank     = true;
      int tile;

      /* Most of a layer is blank, and that mostly the same tiles again and again */
      if (has_blank && data == blank)
      {
         dest += 16;
         continue;
      }
      for (tile = 0; tile < 2; tile++, dest += 8)
      {
         const UINT32 name    = (tile ? data : data >> 16) & 0xFFFF;
         const UINT32 at      = (((name & 0x3FFF) << 1) | (name >> 15)) * 8 + v_fine;
         const UINT32 pattern = vram[at];

         if (at > highest)
            highest = at;
         if (!colours || (name & 0x7FF0) != last)
         {
            last    = name & 0x7FF0;
            colours = colours_16(tilegen, pair, last);
         }
         if (pattern == 0 && colours[0] < OPAQUE)
            continue;
         is_blank = false;
         drawn    = put_4_pixels(dest, colours[pattern >> 28], colours[(pattern >> 24) & 15],
               colours[(pattern >> 20) & 15], colours[(pattern >> 16) & 15], drawn);
         drawn    = put_4_pixels(dest + 4, colours[(pattern >> 12) & 15], colours[(pattern >> 8) & 15],
               colours[(pattern >> 4) & 15], colours[pattern & 15], drawn);
      }
      if (is_blank)
      {
         blank     = data;
         has_blank = true;
      }
   }
   tilegen->reads_tables |= highest >= TABLES / 4;
   return HAS_DRAWN(drawn);
}

/* The same of 8-bit tiles */
static bool draw_8bit_tiles(tilegen_t *tilegen, int pair, const UINT32 *names, unsigned column, int count, int v_fine,
      UINT32 *dest)
{
   const UINT32 *vram    = (const UINT32 *)tilegen->vram;
   const UINT32 *colours = NULL;
   UINT32 last           = 0;
   UINT32 highest        = 0;
   UINT32 blank          = 0;
   bool has_blank        = false;
   drawn_t drawn         = NOTHING_DRAWN();

   for (; count > 0; count--, column++)
   {
      const UINT32 data = names[column & 31];
      bool is_blank     = true;
      int tile;

      /* Most of a layer is blank, and that mostly the same tiles again and again */
      if (has_blank && data == blank)
      {
         dest += 16;
         continue;
      }
      for (tile = 0; tile < 2; tile++, dest += 8)
      {
         const UINT32 name  = (tile ? data : data >> 16) & 0xFFFF;
         const UINT32 at    = (name & 0x3FFF) * 16 + v_fine * 2;
         const UINT32 left  = vram[at];
         const UINT32 right = vram[at + 1];

         if (at > highest)
            highest = at;
         if (!colours || (name & 0x7F00) != last)
         {
            last    = name & 0x7F00;
            colours = colours_256(tilegen, pair, last);
         }
         if ((left | right) == 0 && colours[0] < OPAQUE)
            continue;
         is_blank = false;
         drawn    = put_4_pixels(dest, colours[left >> 24], colours[(left >> 16) & 0xFF], colours[(left >> 8) & 0xFF],
               colours[left & 0xFF], drawn);
         drawn    = put_4_pixels(dest + 4, colours[right >> 24], colours[(right >> 16) & 0xFF],
               colours[(right >> 8) & 0xFF], colours[right & 0xFF], drawn);
      }
      if (is_blank)
      {
         blank     = data;
         has_blank = true;
      }
   }
   tilegen->reads_tables |= highest >= TABLES / 4;
   return HAS_DRAWN(drawn);
}

/* Whether there is nothing to see of a line of a pair of tiles, wherever it is drawn */
static bool is_blank_4bit(tilegen_t *tilegen, int pair, UINT32 tile_data, int v_fine)
{
   const UINT32 *vram = (const UINT32 *)tilegen->vram;
   const UINT32 left  = tile_data >> 16;
   const UINT32 right = tile_data & 0xFFFF;
   const UINT32 at[2] = { (((left & 0x3FFF) << 1) | (left >> 15)) * 8 + v_fine,
                          (((right & 0x3FFF) << 1) | (right >> 15)) * 8 + v_fine };

   tilegen->reads_tables |= at[0] >= TABLES / 4 || at[1] >= TABLES / 4;
   return (vram[at[0]] | vram[at[1]]) == 0 && colours_16(tilegen, pair, left & 0x7FF0)[0] < OPAQUE
      && colours_16(tilegen, pair, right & 0x7FF0)[0] < OPAQUE;
}

static bool is_blank_8bit(tilegen_t *tilegen, int pair, UINT32 tile_data, int v_fine)
{
   const UINT32 *vram = (const UINT32 *)tilegen->vram;
   const UINT32 left  = tile_data >> 16;
   const UINT32 right = tile_data & 0xFFFF;
   const UINT32 at[2] = { (left & 0x3FFF) * 16 + v_fine * 2, (right & 0x3FFF) * 16 + v_fine * 2 };

   tilegen->reads_tables |= at[0] >= TABLES / 4 || at[1] >= TABLES / 4;
   return (vram[at[0]] | vram[at[0] + 1] | vram[at[1]] | vram[at[1] + 1]) == 0
      && colours_256(tilegen, pair, left & 0x7F00)[0] < OPAQUE
      && colours_256(tilegen, pair, right & 0x7F00)[0] < OPAQUE;
}

/* Whether the mask of a line has the primary layer at @x */
#define PIXEL_MASK(line_mask, x)  ((((line_mask) >> (15 - ((x) / 32))) & 1) != 0)

/* The line of each layer that is on, over what is there. @used: whether that gave each surface
 * anything to see */
static void draw_layers(tilegen_t *tilegen, int line, bool *used)
{
   const UINT32 *vram = (const UINT32 *)tilegen->vram;
   const UINT32 *regs = tilegen->regs;
   int pair;

   for (pair = 2; pair-- > 0;)
   {
      UINT32 *dest[2];
      UINT32 drawn[2];
      UINT32 blank[2];           /* the last pair of tiles with nothing to see */
      bool has_layer[2], is_4bit[2], has_blank[2];
      int above_3d[2], scroll_x[2], scroll_y[2];
      int line_mask, i, x;

      /* The primary layer of the pair and its alternate */
      for (i = 0; i < 2; i++)
      {
         const int layer    = pair * 2 + i;
         const UINT32 reg   = regs[0x60 / 4 + layer];
         has_layer[i]       = (reg & 0x80000000) != 0;
         above_3d[i]        = (int)((regs[0x20 / 4] >> (8 + layer)) & 1);
         is_4bit[i]         = (regs[0x20 / 4] & (1u << (12 + layer))) != 0;
         scroll_y[i]        = (int)((reg >> 16) & 0x1FF);
         if (reg & 0x8000)  /* line scroll: a 16-bit value for each line */
            scroll_x[i]     = (int)((vram[(0xF6000 + layer * 0x400) / 4 + line / 2] >> ((1 - (line % 2)) * 16)) & 0xFFFF);
         else
            scroll_x[i]     = (int)(reg & 0x3FF);
         dest[i]            = tilegen->draw[above_3d[i]]->data + TILEGEN_WIDTH * line;
         drawn[i]           = 0;
         blank[i]           = 0;
         has_blank[i]       = false;
      }
      if (!has_layer[0] && !has_layer[1])
         continue;      /* both off: the next pair */

      line_mask = (int)((vram[0xF7000 / 4 + line] >> (pair < 1 ? 16 : 0)) & 0xFFFF);

      for (x = 0; x < TILEGEN_SHOWN; )
      {
         /* Zero in the mask means the alternate layer */
         const int layer = PIXEL_MASK(line_mask, x) ? 0 : 1;

         if (has_layer[layer] && ((x + scroll_x[layer]) & 15) == 0)
         {
            /* Whole pairs up to where the mask changes */
            const bool primary = layer == 0;
            const int tile_y   = line + scroll_y[layer];
            const UINT32 *row  = &vram[(NAMES + (pair * 2 + layer) * 0x2000) / 4 + ((tile_y / 8) & 0x3F) * 32];
            int end            = (x | 31) + 1;
            int count;

            while (end < TILEGEN_SHOWN && PIXEL_MASK(line_mask, end) == primary)
               end += 32;
            count = (end - x) / 16;
            if (count > 0)
            {
               const unsigned column = (unsigned)(x + scroll_x[layer]) / 16;

               if (is_4bit[layer] ? draw_4bit_tiles(tilegen, pair, row, column, count, tile_y & 7, dest[layer] + x)
                     : draw_8bit_tiles(tilegen, pair, row, column, count, tile_y & 7, dest[layer] + x))
                  drawn[layer] = OPAQUE;
               x += count * 16;
               continue;
            }
         }

         if (has_layer[layer])
         {
            /* The mask changes every 32 pixels and a pair of tiles is 16 wide:
             * scrolled, one can lie across the change and is then drawn up to it */
            const bool mask_switch = PIXEL_MASK(line_mask, x) != PIXEL_MASK(line_mask, x + 15 < 512 ? x + 15 : 511);
            const int tile_x       = (mask_switch ? x - 16 : x) + scroll_x[layer];
            const int tile_y       = line + scroll_y[layer];
            const int h_start      = (x + scroll_x[layer]) & 15;
            int h_end              = mask_switch ? 16 - (x & 15) : 16;
            UINT32 *to             = dest[layer] + x;
            const UINT32 data      = vram[(0xF8000 + (pair * 2 + layer) * 0x2000) / 4
                  + ((tile_y / 8) & 0x3F) * 32 + ((tile_x / 16) & 0x1F)];

            if (x + h_end - h_start > TILEGEN_WIDTH)
               h_end = h_start + TILEGEN_WIDTH - x;
            x += h_end - h_start;
            /* Most of a layer is blank, and that mostly the same tiles again and again */
            if (has_blank[layer] && data == blank[layer])
               continue;
            if (is_4bit[layer] ? is_blank_4bit(tilegen, pair, data, tile_y & 7) : is_blank_8bit(tilegen, pair, data, tile_y & 7))
            {
               blank[layer]     = data;
               has_blank[layer] = true;
               continue;
            }

            if (is_4bit[layer])
               drawn[layer] |= draw_4bit_pair(tilegen, pair, data, h_start, h_end, tile_y & 7, to);
            else
               drawn[layer] |= draw_8bit_pair(tilegen, pair, data, h_start, h_end, tile_y & 7, to);
         }
         else
            x += 32 - (x & 15);
      }

      if (drawn[0] >= OPAQUE)
         used[above_3d[0]] = true;
      if (drawn[1] >= OPAQUE)
         used[above_3d[1]] = true;
   }
}

/* Games clear names and write the same again, every frame. That is not another version. */
static UINT32 find_names_version(tilegen_t *tilegen, int layer, int row)
{
   if (tilegen->names_written[layer][row])
   {
      const UINT8 *names = tilegen->vram + NAMES + layer * 0x2000 + row * 128;

      tilegen->names_written[layer][row] = false;
      if (memcmp(tilegen->names_seen[layer][row], names, 128))
      {
         memcpy(tilegen->names_seen[layer][row], names, 128);
         tilegen->names_version[layer][row]++;
      }
   }
   return tilegen->names_version[layer][row];
}

/* Whether the colours of a line are still those it was drawn with */
static bool has_same_colours(const tilegen_t *tilegen, tilegen_line_t *line)
{
   int i, k;

   if (line->colours == tilegen->colours_version)
      return true;
   for (i = 0; i < 4; i++)
   {
      UINT32 uses = line->uses[i];
      for (k = i * 32; uses; k++, uses >>= 1)
         if ((uses & 1) && (INT32)(tilegen->colours_changed[k] - line->colours) > 0)
            return false;
   }
   line->colours = tilegen->colours_version;
   return true;
}

static void find_source(tilegen_t *tilegen, int line, tilegen_source_t *source)
{
   const UINT32 *vram = (const UINT32 *)tilegen->vram;
   int i;

   source->patterns = tilegen->patterns_version;
   source->mask     = vram[0xF7000 / 4 + line];
   source->regs[0]  = tilegen->regs[0x20 / 4];
   source->regs[1]  = tilegen->regs[0x40 / 4];
   source->regs[2]  = tilegen->regs[0x44 / 4];
   for (i = 0; i < 4; i++)
   {
      const UINT32 reg = tilegen->regs[0x60 / 4 + i];

      source->regs[3 + i] = reg;
      source->names[i]    = 0;
      source->scroll[i]   = 0;
      if (!(reg & 0x80000000))
         continue;
      source->names[i] = find_names_version(tilegen, i, ((line + (int)((reg >> 16) & 0x1FF)) / 8) & 63);
      if (reg & 0x8000)
         source->scroll[i] = (vram[(0xF6000 + i * 0x400) / 4 + line / 2] >> ((1 - (line % 2)) * 16)) & 0xFFFF;
   }
}

static UINT32 *row_of(tilegen_buffer_t *surface, int line)
{
   return surface->data + TILEGEN_WIDTH * line;
}

static UINT32 next_pixels(tilegen_t *tilegen)
{
   if (!++tilegen->last_pixels)
      tilegen->last_pixels = 1;
   return tilegen->last_pixels;
}

static void clear_line(tilegen_t *tilegen, int line)
{
   int i;

   for (i = 0; i < 2; i++)
   {
      if (tilegen->lines[line].pixels[i])
         memset(row_of(tilegen->draw[i], line), 0, TILEGEN_WIDTH * sizeof(UINT32));
      tilegen->lines[line].pixels[i] = 0;
   }
}

/* A line as it is shown, which it may still be */
static void copy_line(tilegen_t *tilegen, int line)
{
   const tilegen_line_t *shown = &tilegen->shown_lines[line];
   int i;

   for (i = 0; i < 2; i++)
      if (tilegen->lines[line].pixels[i] != shown->pixels[i])
         memcpy(row_of(tilegen->draw[i], line), row_of(tilegen->shown[i], line), TILEGEN_WIDTH * sizeof(UINT32));
   tilegen->lines[line] = *shown;
}

/* This frame gets surfaces of its own: with the lines that did not need any so far */
static void begin_drawing(tilegen_t *tilegen)
{
   int line;

   if (!tilegen->unchanged)
      return;
   for (line = 0; line < tilegen->next_line; line++)
      copy_line(tilegen, line);
   tilegen->unchanged = false;
}

/* Lines that come in another order are drawn over what the frame has there */
static void leave_order(tilegen_t *tilegen)
{
   int line;

   begin_drawing(tilegen);
   for (line = tilegen->next_line; line < TILEGEN_HEIGHT; line++)
      clear_line(tilegen, line);
   tilegen->in_order = false;
}

void tilegen_draw_line(tilegen_t *tilegen, int line)
{
   tilegen_line_t *drawn = &tilegen->lines[line];
   tilegen_line_t *shown = &tilegen->shown_lines[line];
   tilegen_source_t source;
   bool used[2];
   int i;

   used[0] = used[1] = false;
   if (line != tilegen->next_line && tilegen->in_order)
      leave_order(tilegen);
   if (!tilegen->in_order)
   {
      draw_layers(tilegen, line, used);
      for (i = 0; i < 2; i++)
         if (used[i])
            drawn->pixels[i] = next_pixels(tilegen);
      return;
   }

   find_source(tilegen, line, &source);
   if (     shown->known && !memcmp(&source, &shown->source, sizeof(source))
         && (!shown->reads_tables || shown->tables == tilegen->tables_version)
         && has_same_colours(tilegen, shown))
   {
      if (!tilegen->unchanged)
         copy_line(tilegen, line);
      tilegen->next_line = line + 1;
      return;
   }

   begin_drawing(tilegen);
   clear_line(tilegen, line);
   tilegen->reads_tables = false;
   memset(tilegen->uses, 0, sizeof(tilegen->uses));
   draw_layers(tilegen, line, used);
   drawn->source         = source;
   memcpy(drawn->uses, tilegen->uses, sizeof(drawn->uses));
   drawn->colours        = tilegen->colours_version;
   drawn->tables         = tilegen->tables_version;
   drawn->reads_tables   = tilegen->reads_tables;
   drawn->known          = true;
   for (i = 0; i < 2; i++)
      if (used[i])
         drawn->pixels[i] = shown->pixels[i] && !memcmp(row_of(tilegen->draw[i], line), row_of(tilegen->shown[i], line),
               TILEGEN_WIDTH * sizeof(UINT32)) ? shown->pixels[i] : next_pixels(tilegen);
   tilegen->next_line = line + 1;
}

void tilegen_begin_vblank(tilegen_t *tilegen)
{
   tilegen->next_line = 0;
   tilegen->in_order  = true;
   tilegen->unchanged = true;
}

/* Of all there have been: a renderer can outlive a tile generator */
static UINT32 next_version(void)
{
   static UINT32 last_version;

   if (!++last_version)
      last_version = 1;
   return last_version;
}

void tilegen_sync_snapshots(tilegen_t *tilegen)
{
   const bool whole = tilegen->in_order && tilegen->next_line == TILEGEN_HEIGHT;
   tilegen_line_t *lines;
   int i;

   if (whole && tilegen->unchanged)
   {
      tilegen->in_order = false;    /* until there is a new frame */
      return;
   }
   if (!whole)
   {
      if (tilegen->in_order)
         leave_order(tilegen);
      for (i = 0; i < TILEGEN_HEIGHT; i++)
         tilegen->lines[i].known = false;
   }
   for (i = 0; i < 2; i++)
   {
      tilegen_buffer_t *drawn = tilegen->draw[i];
      int first               = TILEGEN_HEIGHT;
      int last                = -1;
      int line;

      drawn->used = false;
      for (line = 0; line < TILEGEN_HEIGHT; line++)
      {
         const UINT32 pixels = tilegen->lines[line].pixels[i];

         drawn->used |= pixels != 0;
         if (pixels == tilegen->shown_lines[line].pixels[i])
            continue;
         if (last < 0)
            first = line;
         last = line;
      }
      drawn->base       = tilegen->shown[i]->version;
      drawn->first_row  = first;
      drawn->num_rows   = last < 0 ? 0 : last - first + 1;
      drawn->version    = last < 0 ? drawn->base : next_version();
      tilegen->draw[i]  = tilegen->shown[i];
      tilegen->shown[i] = drawn;
   }
   lines                = tilegen->lines;
   tilegen->lines       = tilegen->shown_lines;
   tilegen->shown_lines = lines;
   tilegen->in_order    = false;
}

/*
 * Save states
 */

void tilegen_save_state(tilegen_t *tilegen, blockfile_t *file)
{
   blockfile_new_block(file, "Tile Generator", "Src/Model3/TileGen.cpp");
   /* VRAM with the palette; not what is made from them */
   blockfile_write(file, tilegen->vram, VRAM_SIZE);
   blockfile_write(file, tilegen->regs, sizeof(tilegen->regs));
}

void tilegen_load_state(tilegen_t *tilegen, blockfile_t *file)
{
   UINT32 regs[64];
   const UINT8 *vram;
   unsigned at, i;

   if (!blockfile_find_block(file, "Tile Generator"))
   {
      ErrorLog("Unable to load tile generator state. Save state file is corrupt.");
      return;
   }

   /* Much of it is the same mostly, and so are then the lines that are drawn from it */
   vram = blockfile_borrow(file, VRAM_SIZE);
   for (at = 0; vram && at < VRAM_SIZE; at += 128)
   {
      if (!memcmp(tilegen->vram + at, vram + at, 128))
         continue;
      for (i = at; i < at + 128; i += 4)
      {
         UINT32 word;
         memcpy(&word, vram + i, sizeof(word));
         tilegen_write_ram32(tilegen, i, word);
      }
   }

   memcpy(regs, tilegen->regs, sizeof(regs));
   blockfile_read(file, regs, sizeof(regs));
   for (i = 0; i < 2; i++)
      if (regs[0x40 / 4 + i] != tilegen->regs[0x40 / 4 + i])
      {
         update_colour_offset(&tilegen->colour_offset[i], regs[0x40 / 4 + i]);
         forget_palette(tilegen, (int)i);
      }
   memcpy(tilegen->regs, regs, sizeof(regs));
   tilegen_begin_vblank(tilegen);
}

void tilegen_redraw_frame(tilegen_t *tilegen)
{
   int i;

   tilegen_begin_vblank(tilegen);
   for (i = 0; i < TILEGEN_HEIGHT; i++)
      tilegen_draw_line(tilegen, i);
   tilegen_sync_snapshots(tilegen);
   tilegen_begin_vblank(tilegen);
}

void tilegen_save_frame(const tilegen_t *tilegen, blockfile_t *file)
{
   int i;

   blockfile_new_block(file, TILEGEN_FRAME_BLOCK, "Src/Model3/TileGen.c");
   for (i = 0; i < 2; i++)
   {
      blockfile_write(file, &tilegen->shown[i]->used, 1);
      blockfile_write(file, tilegen->shown[i]->data, sizeof(tilegen->shown[i]->data));
   }
}

void tilegen_load_frame(tilegen_t *tilegen, blockfile_t *file)
{
   bool same = true;
   int i;

   if (!blockfile_find_block(file, TILEGEN_FRAME_BLOCK))
   {
      tilegen_redraw_frame(tilegen);
      return;
   }
   for (i = 0; i < 2; i++)
   {
      tilegen_buffer_t *shown = tilegen->shown[i];
      bool used               = false;
      const UINT8 *data;
      int line;

      blockfile_read_bool(file, &used);
      data = blockfile_borrow(file, sizeof(shown->data));
      if (!data || (!used && !shown->used) || (used && shown->used && !memcmp(shown->data, data, sizeof(shown->data))))
         continue;
      if (used)
         memcpy(shown->data, data, sizeof(shown->data));
      else
         memset(shown->data, 0, sizeof(shown->data));
      for (line = 0; line < TILEGEN_HEIGHT; line++)
         tilegen->shown_lines[line].pixels[i] = used ? next_pixels(tilegen) : 0;
      shown->used    = used;
      shown->version = next_version();
      shown->base    = 0;
      same           = false;
   }
   for (i = 0; !same && i < TILEGEN_HEIGHT; i++)
      tilegen->shown_lines[i].known = false;
}

/*
 * Set up
 */

void tilegen_reset(tilegen_t *tilegen)
{
   int i;

   memset(tilegen->vram, 0, VRAM_SIZE);
   memset(tilegen->regs, 0, sizeof(tilegen->regs));
   for (i = 0; i < 2; i++)
   {
      update_colour_offset(&tilegen->colour_offset[i], 0);
      forget_palette(tilegen, i);
   }
   forget_lines(tilegen);
}

bool tilegen_init(tilegen_t *tilegen, irq_t *irq)
{
   int i;

   memset(tilegen, 0, sizeof(*tilegen));
   tilegen->irq  = irq;
   tilegen->vram = (UINT8 *)calloc(1, VRAM_SIZE);
   for (i = 0; i < 2; i++)
   {
      tilegen->pal[i]   = (UINT32 *)calloc(PALETTE_SIZE, sizeof(UINT32));
      tilegen->draw[i]  = (tilegen_buffer_t *)calloc(1, sizeof(tilegen_buffer_t));
      tilegen->shown[i] = (tilegen_buffer_t *)calloc(1, sizeof(tilegen_buffer_t));
      update_colour_offset(&tilegen->colour_offset[i], 0);
      forget_palette(tilegen, i);
   }
   tilegen->lines       = (tilegen_line_t *)calloc(TILEGEN_HEIGHT, sizeof(tilegen_line_t));
   tilegen->shown_lines = (tilegen_line_t *)calloc(TILEGEN_HEIGHT, sizeof(tilegen_line_t));
   if (!tilegen->lines || !tilegen->shown_lines || !tilegen->vram || !tilegen->pal[0] || !tilegen->pal[1]
         || !tilegen->draw[0] || !tilegen->draw[1] || !tilegen->shown[0] || !tilegen->shown[1])
   {
      tilegen_free(tilegen);
      ErrorLog("Insufficient memory for tile generator object (needs %1.1f MB).",
            (float)(VRAM_SIZE + 2 * PALETTE_SIZE * 4 + 4 * sizeof(tilegen_buffer_t)) / (float)0x100000);
      return false;
   }
   return true;
}

void tilegen_free(tilegen_t *tilegen)
{
   int i;
   free(tilegen->vram);
   free(tilegen->lines);
   free(tilegen->shown_lines);
   tilegen->vram        = NULL;
   tilegen->lines       = NULL;
   tilegen->shown_lines = NULL;
   for (i = 0; i < 2; i++)
   {
      free(tilegen->pal[i]);
      free(tilegen->draw[i]);
      free(tilegen->shown[i]);
      tilegen->pal[i]   = NULL;
      tilegen->draw[i]  = NULL;
      tilegen->shown[i] = NULL;
   }
   tilegen->irq = NULL;
}
