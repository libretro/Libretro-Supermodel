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
 * Namco22Video.c
 *
 * The text layer and the mixers: see Namco22Video.h.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, R. Belmont), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Phil Stroffolino, hap, R.
 * Belmont, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * The text layer has 64 by 64 tiles of 16 by 16 pixels:
 *
 *    xxxx---- --------   colour: 16 pens each
 *    ----x--- --------   upside down
 *    -----x-- --------   mirrored
 *    ------xx xxxxxxxx   tile: 128 bytes, the left pixel in the high half of a byte
 *
 * Pen 15 is transparent.
 *
 * The mixer of a System 22:
 *
 *    00-01   bit 8: the pens FC to FE are shadows
 *    04      palette of the background, whose pen is FF
 *    07      palette of the text
 *    08-10   factors for red, green and blue of the shadows FC, FD and FE
 *    11-16   and of all, 16 bits each, 100 being 1
 *
 * That of a Super System 22:
 *
 *    00-02   factors for polygons            0D-0E   that of spots, low byte first
 *    05-07   colour of the fog               0F      polygons with it are not translucent,
 *    08-0A   background                      10      but for this pen, by
 *                                            11      this factor
 *    12-13   text that is translucent: these pens,
 *    14      and those that end in this, by
 *    15      this factor
 *    16-18   colour that all fades to        19      how far
 *    1A      what does: bit 0 polygons and the background, bit 1 text and sprites
 *    1B      palette of the text             1F      layers that are on
 *    100     tables of gamma for red, green and blue
 */

#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "Namco22Video.h"

static INLINE UINT32 scale_colours(UINT32 rgb, const UINT32 *factors)
{
   const UINT32 r = (rgb >> 16 & 0xFF) * factors[0] >> 8;
   const UINT32 g = (rgb >> 8 & 0xFF) * factors[1] >> 8;
   const UINT32 b = (rgb & 0xFF) * factors[2] >> 8;
   return MIN(r, 255) << 16 | MIN(g, 255) << 8 | MIN(b, 255);
}

static INLINE UINT32 get_rgb(const UINT8 *p)
{
   return (UINT32)p[0] << 16 | (UINT32)p[1] << 8 | p[2];
}

static void read_palette(namco22_video_t *video)
{
   const UINT8 *red   = video->memory.palette;
   const UINT8 *green = red + NAMCO22_PENS;
   const UINT8 *blue  = green + NAMCO22_PENS;
   UINT32 *pens       = video->pens;
   int i;

   for (i = 0; i < NAMCO22_PENS; i++)
      pens[i] = (UINT32)red[i] << 16 | (UINT32)green[i] << 8 | blue[i];
}

/******************************************************************************
 Text
******************************************************************************/

void namco22_video_scroll(namco22_video_t *video, unsigned line, UINT32 frame)
{
   const UINT16 scroll = (UINT16)((video->memory.attributes[0] - 0x35C) & 0x3FF);

   if (frame != video->row_scroll_frame)
   {
      video->row_scroll_frame = frame;
      video->last_row         = 0;
   }
   line = MIN(line, NAMCO22_HEIGHT);
   while (video->last_row < line)
      video->row_scroll[video->last_row++] = scroll;
}

/* 8 bytes: transparent pixels, or 4 pens that are none */
static INLINE bool is_transparent(const void *data)
{
   UINT32 words[2];
   memcpy(words, data, sizeof(words));
   return (words[0] & words[1]) == 0xFFFFFFFF;
}

/* The scroll of a line is four lines late. All that the rows of tiles have to do with
 * the line is which of the 16 of a tile it is. */
static void draw_text(namco22_video_t *video, UINT32 palette, int top, int bottom)
{
   const UINT8 *characters = video->memory.characters;
   const unsigned scroll_y = video->memory.attributes[1] & 0x3FF;
   UINT16 *out             = &video->text[top * NAMCO22_WIDTH];
   int y;

   for (y = top; y < bottom; y++, out += NAMCO22_WIDTH)
   {
      const unsigned tile_y = ((unsigned)y + scroll_y) & 0x3FF;
      const unsigned scroll = video->row_scroll[y >= 4 ? y - 4 : 0];
      const UINT8 *map      = &characters[0x1E000 + (tile_y >> 4) * 128];
      int x                 = -(int)(scroll & 15);
      unsigned column       = scroll >> 4;

      for (; x < NAMCO22_WIDTH; x += 16, column++)
      {
         const UINT8 *entry  = &map[(column & 63) * 2];
         const unsigned tile = (unsigned)entry[0] << 8 | entry[1];
         const unsigned row  = (tile & 0x800 ? ~tile_y : tile_y) & 15;
         const UINT8 *pixels = &characters[(tile & 0x3FF) * 128 + row * 8];
         const UINT32 pens   = palette + (tile >> 12) * 16;
         const unsigned flip = tile & 0x400 ? 15 : 0;
         const int first     = x < 0 ? -x : 0;
         const int end       = MIN(16, NAMCO22_WIDTH - x);
         int i;

         if (is_transparent(pixels))         /* as most of it is */
         {
            memset(&out[x + first], 0xFF, (size_t)(end - first) * sizeof(*out));
            continue;
         }
         for (i = first; i < end; i++)
         {
            const unsigned at    = (unsigned)i ^ flip;
            const unsigned pixel = at & 1 ? pixels[at >> 1] & 15u : pixels[at >> 1] >> 4;
            out[x + i] = (UINT16)(pixel == 15 ? NAMCO22_NO_TEXT : pens + pixel);
         }
      }
   }
}

/******************************************************************************
 System 22
******************************************************************************/

/* The gamma, and before it the factors that all fades by. To get brighter black has to be something first. */
static void get_gamma(const namco22_video_t *video, UINT16 tables[3][256])
{
   const UINT8 *mixer = video->memory.mixer;
   unsigned i, k;

   for (k = 0; k < 3; k++)
   {
      const UINT32 fade = (UINT32)mixer[0x11 + k * 2] << 8 | mixer[0x12 + k * 2];
      for (i = 0; i < 256; i++)
      {
         const UINT32 value = (i || fade <= 0x100 ? i : 1) * fade >> 8;
         tables[k][i] = video->memory.gamma[k * 0x100 + MIN(value, 255)];
      }
   }
}

/* The text over a line */
static void mix_line(namco22_video_t *video, int y)
{
   const UINT8 *mixer    = video->memory.mixer;
   UINT32 *image         = &video->image[y * NAMCO22_WIDTH];
   const UINT16 *text    = &video->text[y * NAMCO22_WIDTH];
   const UINT8 *priority = &video->priority[y * NAMCO22_WIDTH];
   const bool shadows    = (mixer[0x00] & 1) != 0;
   int x;

   for (x = 0; x < NAMCO22_WIDTH; x++)
   {
      const unsigned pen = text[x];

      if (!(x & 3) && is_transparent(&text[x]))
      {
         x += 3;
         continue;
      }
      if (pen != NAMCO22_NO_TEXT && !(priority[x] & NAMCO22_OVER_TEXT))
      {
         const unsigned low = pen & 0xFF;
         if (shadows && low >= 0xFC && low <= 0xFE)
         {
            UINT32 factors[3];
            factors[0] = mixer[0x08 + (low - 0xFC) * 3];
            factors[1] = mixer[0x09 + (low - 0xFC) * 3];
            factors[2] = mixer[0x0A + (low - 0xFC) * 3];
            image[x]   = scale_colours(image[x], factors);
         }
         else
            image[x] = video->pens[pen & (NAMCO22_PENS - 1)];
      }
   }
}

/******************************************************************************
 Super System 22
******************************************************************************/

int namco22_video_spot_light(const namco22_video_t *video)
{
   const UINT8 *mixer = video->memory.mixer;
   return mixer[0x0E] && !video->spots_on ? mixer[0x0D] : -1;
}

/*
 * Text that is behind everything, or in front of the scene. With the spots on, pens are
 * looked up in their RAM, and from 80 on are how much to take off what is behind. Without,
 * but with their factor, the text of palette F is the same for polygons, and not drawn.
 */
static void mix_text(namco22_video_t *video, unsigned where, int top, int bottom)
{
   const UINT8 *mixer     = video->memory.mixer;
   const UINT16 *spots    = video->spots_on ? video->memory.spots : NULL;
   const bool light       = namco22_video_spot_light(video) >= 0;
   const UINT32 palette   = mixer[0x1B] << 8 & 0x7F00;
   const unsigned bank    = palette >> 8 & 3;
   const UINT32 spot      = mixer[0x0E] ? mixer[0x0D] : 0;
   const UINT32 fade      = (mixer[0x1A] & 2) ? mixer[0x19] : 0;
   const UINT32 fade_rgb  = get_rgb(&mixer[0x16]);
   const UINT32 alpha     = mixer[0x15];
   UINT32 *image          = video->image;
   int i;

   for (i = top * NAMCO22_WIDTH; i < bottom * NAMCO22_WIDTH; i++)
   {
      unsigned pen = video->text[i];
      UINT32 rgb;

      if (!(i & 3) && is_transparent(&video->text[i]))
      {
         i += 3;
         continue;
      }
      if (video->priority[i] != where)
         continue;
      if (light && (pen & 0xF0) == 0xF0)
         continue;
      if (spots)
      {
         pen = spots[(pen << 2 | bank) & 0x3FF] & 0xFF;
         if (pen >= 0x80)
         {
            if (where & NAMCO22_SCENE)
               image[i] = namco22_scale(image[i], 0x100 - (spot * (pen & 0x7F) >> 7));
            continue;
         }
         rgb = video->pens[pen | palette];
      }
      else
      {
         rgb  = video->pens[pen & (NAMCO22_PENS - 1)];
         pen &= 0xFF;
      }
      if (fade)
         rgb = NAMCO22_BLEND(rgb, fade_rgb, 0xFF - fade);
      if (alpha && ((pen & 0x0F) == (mixer[0x14] & 0x0Fu) || (pen >= mixer[0x12] && pen <= mixer[0x13])))
         rgb = NAMCO22_BLEND(rgb, image[i], 0xFF - alpha);
      image[i] = rgb;
   }
}

/* Where the text has palette F its colour is a level, F elsewhere */
static void get_levels(unsigned factor, UINT16 *levels)
{
   unsigned i;
   for (i = 0; i < 16; i++)
      levels[i] = (UINT16)(factor * (i << 3 | i >> 1) >> 7);
}

static void light_spots(namco22_video_t *video, unsigned factor, int top, int bottom)
{
   UINT16 levels[16];
   int i;

   get_levels(factor, levels);
   for (i = top * NAMCO22_WIDTH; i < bottom * NAMCO22_WIDTH; i++)
   {
      const unsigned pen = video->text_drawn ? video->text[i] : NAMCO22_NO_TEXT;
      video->spot_light[i] = (UINT8)levels[pen != NAMCO22_NO_TEXT && (pen & 0xF0) == 0xF0 ? pen & 15 : 15];
   }
}

static UINT32 get_background(const UINT8 *mixer)
{
   const UINT32 background = get_rgb(&mixer[0x08]);

   return (mixer[0x1A] & 1) && mixer[0x19] ? NAMCO22_BLEND(background, get_rgb(&mixer[0x16]), 0xFFu - mixer[0x19]) : background;
}

/******************************************************************************
 A Frame
******************************************************************************/

void namco22_video_begin(namco22_video_t *video, UINT32 frame, bool super, bool spots_on)
{
   const UINT8 *mixer = video->memory.mixer;
   UINT16 tables[3][256];
   unsigned i, k;

   video->super      = super;
   video->spots_on   = spots_on;
   video->text_drawn = !super || (mixer[0x1F] & NAMCO22_LAYER_TEXT);
   read_palette(video);
   if (video->text_drawn)
      namco22_video_scroll(video, NAMCO22_HEIGHT, frame);
   if (!super)
      get_gamma(video, tables);
   for (k = 0; k < 3; k++)
      for (i = 0; i < 256; i++)
         video->gamma[k][i] = (UINT32)(super ? mixer[0x100 + k * 0x100 + i] : tables[k][i]) << (16 - 8 * k);
}

void namco22_video_begin_lines(namco22_video_t *video, int top, int bottom)
{
   const UINT8 *mixer = video->memory.mixer;
   const UINT32 rgb   = video->super ? get_background(mixer) : video->pens[(mixer[0x04] << 8 & 0x7F00) | 0xFF];
   const int end      = bottom * NAMCO22_WIDTH;
   int light, i;

   for (i = top * NAMCO22_WIDTH; i < end; i++)
      video->image[i] = rgb;
   if (video->text_drawn)
      draw_text(video, mixer[video->super ? 0x1B : 0x07] << 8 & 0x7F00, top, bottom);
   if (!video->super || !video->text_drawn)
      memset(&video->priority[top * NAMCO22_WIDTH], 0, (size_t)(bottom - top) * NAMCO22_WIDTH);
   else
   {
      for (i = top * NAMCO22_WIDTH; i < end; i++)
         video->priority[i] = video->text[i] != NAMCO22_NO_TEXT ? NAMCO22_TEXT : 0;
      mix_text(video, NAMCO22_TEXT, top, bottom);
   }
   light = video->super ? namco22_video_spot_light(video) : -1;
   if (light >= 0)
      light_spots(video, (unsigned)light, top, bottom);
}

void namco22_video_end_lines(namco22_video_t *video, UINT32 *out, size_t pitch, int top, int bottom)
{
   int x, y;

   if (video->super && video->text_drawn)
      mix_text(video, NAMCO22_TEXT | NAMCO22_SCENE, top, bottom);
   for (y = top; y < bottom; y++)
   {
      const UINT32 *image = &video->image[y * NAMCO22_WIDTH];
      UINT32 *line        = (UINT32 *)((UINT8 *)out + (size_t)y * pitch);

      if (!video->super)
         mix_line(video, y);
      for (x = 0; x < NAMCO22_WIDTH; x++)
      {
         const UINT32 rgb = image[x];
         line[x] = video->gamma[0][rgb >> 16 & 0xFF] | video->gamma[1][rgb >> 8 & 0xFF] | video->gamma[2][rgb & 0xFF];
      }
   }
}

/******************************************************************************
 For a GPU
******************************************************************************/

void namco22_video_prepare(namco22_video_t *video, UINT32 frame, bool super, bool spots_on)
{
   const UINT8 *mixer = video->memory.mixer;

   video->spots_on    = spots_on;
   video->text_drawn  = !super || (mixer[0x1F] & NAMCO22_LAYER_TEXT);
   read_palette(video);
   if (video->text_drawn)
   {
      namco22_video_scroll(video, NAMCO22_HEIGHT, frame);
      draw_text(video, mixer[super ? 0x1B : 0x07] << 8 & 0x7F00, 0, NAMCO22_HEIGHT);
   }
   else
      memset(video->text, 0xFF, NAMCO22_PIXELS * sizeof(*video->text));
}

/* @part: of 256 */
static void set_text(UINT16 *entry, UINT32 rgb, UINT32 part)
{
   int k;
   for (k = 0; k < 3; k++)
   {
      entry[k]     = (UINT16)((rgb >> (16 - k * 8) & 0xFF) * part);
      entry[k + 3] = (UINT16)(0x100 - part);
   }
}

static void set_factor(UINT16 *entry, UINT32 factor)
{
   set_text(entry, 0, 0x100 - factor);
}

/* What namco22_video_end() does with it */
static void get_text(const namco22_video_t *video, namco22_tables_t *tables)
{
   const UINT8 *mixer   = video->memory.mixer;
   const UINT32 palette = mixer[0x07] << 8 & 0x7F00;
   unsigned pen, k;

   for (pen = 0; pen < 256; pen++)
      set_text(tables->over[pen], video->pens[palette | pen], 0x100);
   if (mixer[0x00] & 1)
      for (pen = 0xFC; pen <= 0xFE; pen++)
      {
         set_factor(tables->over[pen], 0);
         for (k = 0; k < 3; k++)
            tables->over[pen][k + 3] = mixer[0x08 + (pen - 0xFC) * 3 + k];
      }
}

/* and mix_text() */
static void get_text_of_super(const namco22_video_t *video, bool light, namco22_tables_t *tables)
{
   const UINT8 *mixer    = video->memory.mixer;
   const UINT32 palette  = mixer[0x1B] << 8 & 0x7F00;
   const UINT32 spot     = mixer[0x0E] ? mixer[0x0D] : 0;
   const UINT32 fade     = (mixer[0x1A] & 2) ? mixer[0x19] : 0;
   const UINT32 fade_rgb = get_rgb(&mixer[0x16]);
   const UINT32 alpha    = mixer[0x15];
   unsigned i;

   for (i = 0; i < 256; i++)
   {
      unsigned pen = i;
      UINT32 rgb;

      set_factor(tables->over[i], 0x100);
      set_factor(tables->under[i], 0x100);
      if (light && i >= 0xF0)
         continue;
      if (video->spots_on)
      {
         pen = video->memory.spots[(i << 2 | (palette >> 8 & 3)) & 0x3FF] & 0xFF;
         if (pen >= 0x80)
         {
            set_factor(tables->over[i], 0x100 - (spot * (pen & 0x7F) >> 7));
            continue;
         }
      }
      rgb = video->pens[pen | palette];
      if (fade)
         rgb = NAMCO22_BLEND(rgb, fade_rgb, 0xFF - fade);
      set_text(tables->over[i], rgb, alpha && ((pen & 0x0F) == (mixer[0x14] & 0x0Fu) || (pen >= mixer[0x12] && pen <= mixer[0x13]))
            ? 0xFF - alpha : 0x100);
      memcpy(tables->under[i], tables->over[i], sizeof(tables->under[i]));
   }
}

void namco22_video_get_tables(const namco22_video_t *video, bool super, namco22_tables_t *tables)
{
   const UINT8 *mixer = video->memory.mixer;
   const int light    = super ? namco22_video_spot_light(video) : -1;
   unsigned i, k;

   memset(tables, 0, sizeof(*tables));
   if (!super)
   {
      tables->background = video->pens[(mixer[0x04] << 8 & 0x7F00) | 0xFF];
      get_text(video, tables);
      get_gamma(video, tables->gamma);
      return;
   }
   tables->background = get_background(mixer);
   get_text_of_super(video, light >= 0, tables);
   for (k = 0; k < 3; k++)
      for (i = 0; i < 256; i++)
         tables->gamma[k][i] = mixer[0x100 + k * 0x100 + i];
   if (light >= 0)
      get_levels((unsigned)light, tables->light);
}

/******************************************************************************
 Setup, States
******************************************************************************/

bool namco22_video_init(namco22_video_t *video, const namco22_video_memory_t *memory)
{
   memset(video, 0, sizeof(*video));
   video->memory = *memory;
   video->image  = (UINT32 *)calloc(NAMCO22_PIXELS, sizeof(*video->image) + sizeof(*video->text) + 2);
   if (!video->image)
      return false;
   video->text       = (UINT16 *)(video->image + NAMCO22_PIXELS);
   video->priority   = (UINT8 *)(video->text + NAMCO22_PIXELS);
   video->spot_light = video->priority + NAMCO22_PIXELS;
   return true;
}

void namco22_video_free(namco22_video_t *video)
{
   free(video->image);
   video->image = NULL;
}

void namco22_video_reset(namco22_video_t *video)
{
   memset(video->row_scroll, 0, sizeof(video->row_scroll));
   video->last_row         = 0;
   video->row_scroll_frame = 0;
}

void namco22_video_save_state(const namco22_video_t *video, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 22 Video", "");
   blockfile_write(file, video->row_scroll, sizeof(video->row_scroll));
   blockfile_write(file, &video->last_row, sizeof(video->last_row));
   blockfile_write(file, &video->row_scroll_frame, sizeof(video->row_scroll_frame));
}

void namco22_video_load_state(namco22_video_t *video, blockfile_t *file)
{
   if (!blockfile_find_block(file, "Namco System 22 Video"))
      return;
   blockfile_read(file, video->row_scroll, sizeof(video->row_scroll));
   blockfile_read(file, &video->last_row, sizeof(video->last_row));
   blockfile_read(file, &video->row_scroll_frame, sizeof(video->row_scroll_frame));
}
