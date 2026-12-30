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
 * Namco22Video.h
 *
 * The text layer of the Namco System 22, and what mixes it with the 3D: the C305, or on a
 * Super System 22 another chip.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, R. Belmont), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Phil Stroffolino, hap, R.
 * Belmont, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_NAMCO22VIDEO_H
#define INCLUDED_NAMCO22VIDEO_H

#include <boolean.h>
#include <retro_inline.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAMCO22_WIDTH  640
#define NAMCO22_HEIGHT 480
#define NAMCO22_PIXELS (NAMCO22_WIDTH * NAMCO22_HEIGHT)
#define NAMCO22_PENS   0x8000

#define NAMCO22_NO_TEXT 0xFFFF      /* no pen: here it is transparent */

/* Of a Super System 22 the layers that are on, in its mixer */
#define NAMCO22_LAYER_POLYGONS 1
#define NAMCO22_LAYER_SPRITES  2
#define NAMCO22_LAYER_TEXT     4

/* What there is of a pixel, on a Super System 22 */
#define NAMCO22_OVER_TEXT 1         /* and a System 22: something in front of the text */
#define NAMCO22_SCENE     2         /* a polygon or a sprite */
#define NAMCO22_TEXT      4

/* The board's memory. Bytes are in the order of its 68020. */
typedef struct namco22_video_memory
{
   const UINT8 *characters;         /* 20000, with the tilemap at 1E000 */
   const UINT8 *palette;            /* 18000: 8000 of red, then green, blue */
   const UINT8 *mixer;              /* 8000 */
   const UINT16 *attributes;        /* the 8 registers of the text layer */
   const UINT8 *gamma;              /* 300, not of a Super System 22 */
   const UINT16 *spots;             /* 800, only of that */
} namco22_video_memory_t;

typedef struct namco22_video
{
   namco22_video_memory_t memory;
   UINT32 pens[NAMCO22_PENS];       /* the palette as 0xRRGGBB, for a frame */
   UINT32 *image;                   /* of a frame before the text: 0xRRGGBB */
   UINT16 *text;                    /* pens */
   UINT8 *priority;
   UINT8 *spot_light;               /* what it takes off the polygons */
   UINT32 gamma[3][256];            /* where each colour is in a pixel, with the fade */
   bool super;                      /* for this frame */
   bool spots_on;
   bool text_drawn;

   /* What a state has */
   UINT16 row_scroll[NAMCO22_HEIGHT];
   UINT32 last_row;
   UINT32 row_scroll_frame;
} namco22_video_t;

bool namco22_video_init(namco22_video_t *video, const namco22_video_memory_t *memory);
void namco22_video_free(namco22_video_t *video);
void namco22_video_reset(namco22_video_t *video);

/* Before the horizontal scroll is written: the lines up to the beam still have the old */
void namco22_video_scroll(namco22_video_t *video, unsigned line, UINT32 frame);

/*
 * A frame. After namco22_video_begin() its lines can be drawn in any order, also by several threads, and those
 * from @top to before @bottom are: first the background to image, and on a Super System 22 the text that is
 * behind it all. Then come the polygons, which say in priority where they are over the text, and then the
 * rest: the text, the mixer and the gamma.
 *
 * @spots_on: only of a Super System 22, the RAM for them is in use
 * @out: rows of 0xXXRRGGBB, @pitch bytes apart
 */
void namco22_video_begin(namco22_video_t *video, UINT32 frame, bool super, bool spots_on);
void namco22_video_begin_lines(namco22_video_t *video, int top, int bottom);
void namco22_video_end_lines(namco22_video_t *video, UINT32 *out, size_t pitch, int top, int bottom);

/*
 * The same for a GPU, which gets the pens, the text and what becomes of both. A pixel with text of a pen, of which
 * the lower 8 bits tell, has (text + image * factor) / 256 of each colour then, up to 255.
 */
typedef struct namco22_tables
{
   UINT16 over[256][6];             /* what is seen through text or not: for each colour what is added, */
   UINT16 under[256][6];            /* and the factors. And that of the background. */
   UINT16 gamma[3][256];            /* with the fade */
   UINT16 light[16];                /* by the level of the text: what is taken off polygons, of 256 */
   UINT32 background;
} namco22_tables_t;

/* @spots_on: only of a Super System 22 */
void namco22_video_prepare(namco22_video_t *video, UINT32 frame, bool super, bool spots_on);
void namco22_video_get_tables(const namco22_video_t *video, bool super, namco22_tables_t *tables);

/* How much the mixer of a Super System 22 takes off polygons where the text says so, or -1
 * if it does not do that */
int namco22_video_spot_light(const namco22_video_t *video);

/* (a * factor + b * (256 - factor)) / 256 of each colour */
#define NAMCO22_BLEND(a, b, factor) \
   (((((a) & 0xFF00FF) * (UINT32)(factor) + ((b) & 0xFF00FF) * (256u - (factor))) >> 8 & 0xFF00FF) \
    | ((((a) >> 8 & 0xFF) * (UINT32)(factor) + ((b) >> 8 & 0xFF) * (256u - (factor))) & 0xFF00))

/* All colours times factor / 256, which can be more than 1 */
static INLINE UINT32 namco22_scale(UINT32 rgb, UINT32 factor)
{
   const UINT32 r = (rgb >> 16 & 0xFF) * factor >> 8;
   const UINT32 g = (rgb >> 8 & 0xFF) * factor >> 8;
   const UINT32 b = (rgb & 0xFF) * factor >> 8;
   return (r < 255 ? r : 255) << 16 | (g < 255 ? g : 255) << 8 | (b < 255 ? b : 255);
}

void namco22_video_save_state(const namco22_video_t *video, blockfile_t *file);
void namco22_video_load_state(namco22_video_t *video, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO22VIDEO_H */
