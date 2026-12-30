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
 * Namco22Polygons.h
 *
 * The 3D of the Namco System 22: the display list, what the slave DSP makes of it, and the
 * chips that draw it. That DSP's program is not run, its work is done here. With these the
 * sprites of a Super System 22 are drawn, as they are sorted with the polygons.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, R. Belmont), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Phil Stroffolino, hap, R.
 * Belmont, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_NAMCO22POLYGONS_H
#define INCLUDED_NAMCO22POLYGONS_H

#include <boolean.h>

#include "BlockFile.h"
#include "Namco22Video.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAMCO22_DIRECT_WORDS   0x1C      /* of a polygon that the master DSP sends itself */
#define NAMCO22_POLYGON_WORDS  0x8000
#define NAMCO22_POINT_RAM      0x20000
#define NAMCO22_CZ_BANKS       4
#define NAMCO22_CZ_WORDS       0x100
#define NAMCO22_CZ_DEPTHS      0x2000

typedef struct namco22_polygons_memory
{
   const UINT32 *polygon_ram;       /* 24 bits with their sign. Has the display list. */
   const INT32 *point_rom;          /* models: 24 bits with their sign */
   UINT32 point_rom_words;
   const UINT32 *point_ram;         /* NAMCO22_POINT_RAM words */
   UINT32 point_ram_start;
   const UINT8 *texels;             /* 16 MB, in tiles of 16 by 16 */
   const UINT16 *tiles;             /* 100000 for all of the textures, 256 by 4096, */
   const UINT8 *tile_attributes;    /* and how each is turned: 4 bits, the first in the high ones */
   const UINT8 *mixer;
   const UINT8 *fog;                /* 8000, not of a Super System 22 */
   bool super;
   /* The rest is of that */
   const UINT16 *cz_attributes;     /* 8 */
   const UINT16 *cz_banks;          /* NAMCO22_CZ_BANKS of them */
   const UINT8 *sprite_texels;      /* 16 MB, in tiles of 32 by 32 */
   const UINT8 *sprite_ram;         /* 8000, */
   const UINT8 *sprite_attributes;  /* and A00, in the order of the 68020 */
} namco22_polygons_memory_t;

struct namco22_polygons;
typedef struct namco22_polygons namco22_polygons_t;

/* NULL if there is no memory */
namco22_polygons_t *namco22_polygons_create(const namco22_polygons_memory_t *memory, namco22_video_t *video);
void namco22_polygons_free(namco22_polygons_t *polygons);
void namco22_polygons_reset(namco22_polygons_t *polygons);

/* For the title of Alpine Racer 2, whose display list has commands of another chip */
void namco22_polygons_skip_commands(namco22_polygons_t *polygons, bool skip);

/* For the next frame: a polygon that the master DSP has made, */
void namco22_polygons_add(namco22_polygons_t *polygons, const UINT16 *words);
/* the display list, */
void namco22_polygons_run_list(namco22_polygons_t *polygons);
/* and the sprites */
void namco22_polygons_add_sprites(namco22_polygons_t *polygons);

/* Table @bank of the fog is another */
void namco22_polygons_change_fog(namco22_polygons_t *polygons, unsigned bank);

/* For a GPU, what there is stays until the next frame begins.
 * @extension: pixels that are seen at each side of the screen, where windows that reach its sides go on */
void namco22_polygons_keep(namco22_polygons_t *polygons, bool keeps, int extension);

/* Sorts what there is. @skip: forgets what there was to be drawn. */
void namco22_polygons_draw(namco22_polygons_t *polygons, bool skip);
/* Not for a GPU: draws the lines from @top to before @bottom, between the beginning and the end of the video's.
 * They can be drawn in any order, also by several threads, of which each has another @thread. */
void namco22_polygons_draw_lines(namco22_polygons_t *polygons, int thread, int top, int bottom);

void namco22_polygons_save_state(const namco22_polygons_t *polygons, blockfile_t *file);
void namco22_polygons_load_state(namco22_polygons_t *polygons, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO22POLYGONS_H */
