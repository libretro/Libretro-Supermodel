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
 * Model2Tilemap.h
 *
 * The 2D layers of the Sega Model 2: the tilemap chip of the System 24.
 *
 * How it works is from MAME's segaic24.cpp. Portions Copyright (c) Olivier
 * Galibert, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_MODEL2TILEMAP_H
#define INCLUDED_MODEL2TILEMAP_H

#include <boolean.h>

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MODEL2_TILE_RAM_WORDS  0x8000
#define MODEL2_CHAR_RAM_WORDS  0x40000

#define MODEL2_TILEMAP_LINES   384
#define MODEL2_TILE_ROWS       256      /* of all tilemaps, 64 tiles each */
#define MODEL2_TILE_GROUPS     64       /* that the patterns are looked after in, and the colours */

/* What a line was drawn with. It only has to be drawn again if some of it has changed. */
typedef struct model2_tilemap_line
{
   UINT32 drawn;                      /* when, or 0 for never */
   UINT32 patterns[2], colours[2];    /* the groups there are, by bit */
   UINT16 registers[8];
   UINT16 scroll[4];
   UINT16 masks[8];
   UINT8 rows[4];
   UINT8 num_rows;
   UINT8 stays;                       /* the tilemaps that may be scrolled to the right with no effect, by bit */
} model2_tilemap_line_t;

struct model2_layer;

typedef struct model2_tilemap
{
   const UINT16 *tile_ram;
   const UINT16 *char_ram;
   const UINT32 *palette;             /* 0x1000 colours of 8 bits each, with 0xFF in the upper ones */
   UINT32 tile_mask;                  /* the bits of a tile that tell which it is */

   /* When something was last written, counted in lines. Memory that gets what it has already
    * does not count. */
   UINT32 now;
   UINT32 tiles_written[MODEL2_TILE_ROWS];
   UINT32 patterns_written[MODEL2_TILE_GROUPS], last_pattern;
   UINT32 colours_written[MODEL2_TILE_GROUPS], last_colour;
   model2_tilemap_line_t lines[MODEL2_TILEMAP_LINES];

   /* That for the CPU, NULL until it is known */
   bool (*draw_span)(const struct model2_layer *layer, int x, int end);
} model2_tilemap_t;

/* All lines have to be drawn: what is in memory, or what was drawn, is something else */
void model2_tilemap_forget(model2_tilemap_t *tilemap);

/* @cpu: as cpu_features_get() has it. That is done by itself if it is not. */
void model2_tilemap_set_cpu(model2_tilemap_t *tilemap, UINT64 cpu);

/* After a write that changes the word @index of the tile RAM, the character RAM or the palette */
#define model2_tilemap_wrote_tile(tilemap, index) do { \
      if ((index) < MODEL2_TILE_ROWS * 64) \
         (tilemap)->tiles_written[(index) / 64] = (tilemap)->now; \
   } while (0)
#define model2_tilemap_wrote_pattern(tilemap, index) \
   ((tilemap)->patterns_written[(index) / (MODEL2_CHAR_RAM_WORDS / MODEL2_TILE_GROUPS)] = (tilemap)->last_pattern = (tilemap)->now)
#define model2_tilemap_wrote_colour(tilemap, index) \
   ((tilemap)->colours_written[(index) / (0x1000 / MODEL2_TILE_GROUPS)] = (tilemap)->last_colour = (tilemap)->now)

/* Draws a line of the screen, 496 pixels, as the memory is now: what is behind the
 * 3D, and what is in front, with 0 where that is not covered. False if it is the same as
 * the last time, and has not been drawn. */
bool model2_tilemap_draw_line(model2_tilemap_t *tilemap, unsigned y, UINT32 *behind, UINT32 *front);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL2TILEMAP_H */
