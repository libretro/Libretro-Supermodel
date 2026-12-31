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
 * Namco23Picture.h
 *
 * The picture of the Namco System 23, made without a GPU, as the board does it: the background, the polygons, the
 * text and the sprites, with the fades and the gamma of the mixer.
 *
 * How the hardware works is what MAME found out (Ville Linde, Olivier Galibert, R. Belmont and others), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Ville Linde, Olivier Galibert, R. Belmont, used
 * under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_NAMCO23PICTURE_H
#define INCLUDED_NAMCO23PICTURE_H

#include <boolean.h>

#include "Namco23Geometry.h"
#include "OSD/libretro/board_bands.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAMCO23_TEXELS   0x2000000       /* bytes, in tiles of 16 by 16 */
#define NAMCO23_COLOURS  0x8000
#define NAMCO23_STENCIL  0x20000         /* words, 64 to a row */

typedef struct namco23_picture_memory
{
   const UINT8 *texels;                  /* NAMCO23_TEXELS */
   const UINT32 *tiles;                  /* where one is in them, with bit 29 upside down, 30 left to right and
                                          * 31 with its rows as columns. 256 to a row. */
   UINT32 tile_mask;                     /* of the row, times 256 */
   const UINT16 *stencil;                /* a bit for each texel, 0 for a hole. The first is the high one. */
   const UINT16 *mixer;                  /* see enum namco23_mixer */
   const UINT32 *palette;                /* 0x30000 bytes in 32-bit words, the first is the high one: a color is
                                          * every second byte, in three parts for red, green and blue */
   const UINT32 *text;                   /* 0x20000 bytes: 0x400 tiles of 16 by 16, and at 1E000 64 by 64 of them */
   const UINT8 *sprite_texels;           /* 16 MB in tiles of 32 by 32, only of a System 22.5 */
   /* where the text begins, for each line */
   const UINT16 *scroll_x;
   const UINT16 *scroll_y;               /* and for all of them */
} namco23_picture_memory_t;

struct namco23_picture;
typedef struct namco23_picture namco23_picture_t;

/* NULL if there is no memory */
namco23_picture_t *namco23_picture_create(const namco23_picture_memory_t *memory);
void namco23_picture_free(namco23_picture_t *p);

/* Either this or namco23_picture_prepare() once for each frame, which gets what it has from the one before.
 * @bands: the threads for it, or NULL. @g: for the tiles of the sprites. @pixels: 0x00RRGGBB, in rows that are @pitch bytes apart. */
void namco23_picture_draw(namco23_picture_t *p, board_bands_t *bands, const namco23_geometry_t *g,
      namco23_frame_t *frame, UINT32 *pixels, size_t pitch);

/*
 * The same for a GPU: what there is of the frame but for the polygons. It stays until the next one.
 *
 * A pixel with text of a pen, of which the lower 8 bits tell, has (text + image * factor) / 256 of each colour then.
 */
typedef struct namco23_layers
{
   const UINT32 *pens;                   /* NAMCO23_COLOURS of 0xRRGGBB */
   const UINT16 *text;                   /* a pen for each pixel, or NAMCO23_NO_TEXT */
   const UINT16 *sprites;                /* and of the sprites, not drawn if there are none */
   const UINT16 *sprite_numbers;         /* which one has a pixel, from 1 on, or 0 */
   UINT16 text_mix[256][6];              /* for each colour what is added, and the factors */
   UINT32 background;
   UINT32 fog_rgb, fade_rgb;
   UINT32 fade, polygon_fade;            /* of the sprites, and of the polygons. FF for none. */
   UINT32 polygon_alpha, behind;         /* and what is seen through them: the background before the fade */
   unsigned alpha_pen;                   /* those from here on have the alpha of a sprite */
} namco23_layers_t;

#define NAMCO23_NO_TEXT 0xFFFF

void namco23_picture_prepare(namco23_picture_t *p, const namco23_geometry_t *g, namco23_frame_t *frame);
const namco23_layers_t *namco23_picture_layers(const namco23_picture_t *p);
const namco23_picture_memory_t *namco23_picture_memory(const namco23_picture_t *p);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO23PICTURE_H */
