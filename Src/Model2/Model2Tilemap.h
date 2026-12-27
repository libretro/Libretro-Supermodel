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

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MODEL2_TILE_RAM_WORDS  0x8000
#define MODEL2_CHAR_RAM_WORDS  0x40000

typedef struct model2_tilemap
{
   const UINT16 *tile_ram;
   const UINT16 *char_ram;
   const UINT32 *palette;             /* 0x1000 colours of 8 bits each, with 0xFF in the upper ones */
   UINT32 tile_mask;                  /* the bits of a tile that tell which it is */
} model2_tilemap_t;

/* Draws a line of the screen, 496 pixels, as the memory is now: what is behind the
 * 3D, and what is in front, with 0 where that is not covered. */
void model2_tilemap_draw_line(const model2_tilemap_t *tilemap, unsigned y, UINT32 *behind, UINT32 *front);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL2TILEMAP_H */
