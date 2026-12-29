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
 * Namco21Video.h
 *
 * The picture of the Namco System 21: quads of one colour each, in two lists of which one is seen while the DSPs
 * fill the other, the sprites of a C355, and the mix of both.
 *
 * The board draws the quads as they come, into a frame buffer with a Z buffer. Nothing can read those, so that here
 * the list is kept, and only drawn when somebody wants the picture.
 *
 * Winning Run has a bitmap in the place of the sprites, of which each line is taken when the picture gets there. For that
 * the layer has what is seen without a quad, and what a quad does there.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, David Haywood, R. Belmont and others), with
 * the corrections of Supermodel's port of it. Portions Copyright (c) the authors of those parts of MAME, used under
 * the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_NAMCO21VIDEO_H
#define INCLUDED_NAMCO21VIDEO_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAMCO21_WIDTH         496
#define NAMCO21_HEIGHT        480
#define NAMCO21_COLOURS       0x8000
#define NAMCO21_MAX_QUADS     8192       /* in a list. A frame has some hundreds. */
#define NAMCO21_POINT_RAM     0x20000    /* bytes */
#define NAMCO21_SPRITE_WORDS  0x10000
#define NAMCO21_BITMAP_LINE   0x200      /* of the bitmap, and all of its bytes: */
#define NAMCO21_BITMAP_SIZE   0x80000
#define NAMCO21_LAYER_PIXELS  (117 * 2048)   /* those of the picture, and up to a whole row of a GPU's memory */

typedef struct namco21_quad
{
   INT16 x[4], y[4];                     /* from the middle of the picture */
   UINT16 pen;
   UINT16 z;                             /* of all of it. The nearest is 0. */
} namco21_quad_t;

typedef struct namco21_video_memory
{
   const UINT16 *palette;                /* NAMCO21_COLOURS words, red and green, */
   const UINT16 *palette_more;           /* and with blue in the lower half. Bits 8 to 10 of the first one are how the
                                          * sprites of layer 0 mix. */
   const UINT16 *sprite_ram;             /* NAMCO21_SPRITE_WORDS */
   const UINT16 *sprite_position;        /* 4 words */
   const UINT8 *sprite_texels;           /* in tiles of 16 by 16 */
   UINT32 sprite_tiles;
   bool long_fades;                      /* 0x20 palettes of 0x100 for the depth, not 0x10 of 0x200 */
   bool driver;                          /* the sprites are mixed as in Driver's Eyes */
   bool bitmap;                          /* there is one, no sprites, and the palettes for the depth go up */
} namco21_video_memory_t;

typedef struct namco21_video
{
   /* What a state has comes first */
   namco21_quad_t quads[2][NAMCO21_MAX_QUADS];
   UINT32 count[2];
   UINT32 seen;                          /* which of them is */

   namco21_video_memory_t memory;
   UINT32 colours[NAMCO21_COLOURS];      /* 0x00RRGGBB */
   bool colours_changed;                 /* for whoever sends them to a GPU, and clears this */
   bool drawn;                           /* what is seen is in the frame buffer */
   bool full;                            /* it was said that there were too many */
   INT32 frame[NAMCO21_HEIGHT][NAMCO21_WIDTH];     /* Z - 0x8000 above the pen. 0 where there is no quad. */
   UINT16 sprites[NAMCO21_LAYER_PIXELS]; /* priority above the pen, FFFF for none */
   UINT16 looks[256];                    /* what the bitmap's pens are in that layer, */
   UINT32 looks_of;                      /* with this colour and mode, less than all bits */
} namco21_video_t;

void namco21_video_init(namco21_video_t *video, const namco21_video_memory_t *memory);

/* The list that is filled is seen from now on, and the other one starts again */
void namco21_video_swap(namco21_video_t *video);

/* @source: x, y and z of four corners */
void namco21_video_add_quad(namco21_video_t *video, const UINT16 *source, UINT32 colour);
/* Quads from the point RAM, from the one with this number to the last of the model. Their corners are places in
 * @source, of up to 256. */
void namco21_video_add_quads(namco21_video_t *video, const UINT16 *source, const UINT8 *point_ram, UINT32 number);

/* The lines of the bitmap from @first up to @end: the first one is its line @scroll_y. Black if it is not @enabled.
 * In the layer a pixel is a pen, and bits 13 and 14 say what a quad does there. After the pixels there is one more for
 * each line, that of what is at its sides. */
#define NAMCO21_QUAD_IS_SEEN   0
#define NAMCO21_QUAD_IS_DARKER 0x2000    /* or lighter, by the palette. There are two of these, */
#define NAMCO21_QUAD_IS_SHADED 0x4000
#define NAMCO21_QUAD_IS_HIDDEN 0x6000
#define NAMCO21_QUAD_BITS      0x6000
#define NAMCO21_IS_BLACK       0x8000
#define NAMCO21_SIDES          (NAMCO21_WIDTH * NAMCO21_HEIGHT)
void namco21_video_draw_bitmap(namco21_video_t *video, const UINT8 *bitmap, unsigned first, unsigned end,
      UINT32 scroll_x, UINT32 scroll_y, UINT32 colour, bool enabled);

/* A word of the palette was written, or all of it with a state */
void namco21_video_set_colour(namco21_video_t *video, UINT32 index);

/* Rows of @pitch bytes. Without @enabled it is black. */
void namco21_video_draw(namco21_video_t *video, UINT32 *out, size_t pitch, bool enabled);

/* What a GPU gets for the same: the sprites, in rows of NAMCO21_WIDTH pixels, */
void namco21_video_draw_sprites(namco21_video_t *video);
/* and whether those of layer 0 mix by how far they are, and how far that is by bits 8 to 11 of the pen */
bool namco21_video_mixes_by_depth(const namco21_video_t *video);
extern const UINT16 namco21_sprite_depths[16];

void namco21_video_save_state(const namco21_video_t *video, blockfile_t *file);
void namco21_video_load_state(namco21_video_t *video, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO21VIDEO_H */
