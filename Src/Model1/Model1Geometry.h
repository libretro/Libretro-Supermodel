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
 * Model1Geometry.h
 *
 * The 3D of the Sega Model 1: the display list that the game has made, the geometry
 * engine that goes through it, and the rasterizer, which draws polygons of one colour
 * from back to front.
 *
 * How the hardware works is what MAME found out (Olivier Galibert), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Olivier Galibert,
 * used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * The geometry engine is four DSPs. What their programs do is done here directly.
 */

#ifndef INCLUDED_MODEL1GEOMETRY_H
#define INCLUDED_MODEL1GEOMETRY_H

#include <boolean.h>

#include "BlockFile.h"
#include "Model2/Model2Video.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The screen is that of the Model 2 */
#define MODEL1_WIDTH      MODEL2_WIDTH
#define MODEL1_HEIGHT     MODEL2_HEIGHT

#define MODEL1_LIST_WORDS 0x8000      /* of 16 bits, in each of the two display lists */
#define MODEL1_ROM_WORDS  0x400000    /* of 32 bits, with the polygons */
#define MODEL1_COLOURS    0x10000     /* that a polygon can have: see model1_geometry_colours() */

/* What of the memory of the board is looked at. All has to stay there. */
typedef struct model1_memory
{
   const UINT16 *lists[2];
   const UINT16 *palette_ram;         /* 0x2000 words */
   const UINT16 *colour_tables;       /* 0x6000: for red, green and blue */
   const UINT32 *polygon_rom;
} model1_memory_t;

enum model1_layer
{
   MODEL1_BELOW = 0,                  /* what comes behind the tilemaps in front */
   MODEL1_ABOVE,                      /* and before them, where they are dark */
   MODEL1_LAYERS
};

typedef struct model1_geometry model1_geometry_t;

/* NULL if there is no memory */
model1_geometry_t *model1_geometry_new(const model1_memory_t *memory);
void model1_geometry_free(model1_geometry_t *geometry);
void model1_geometry_reset(model1_geometry_t *geometry);

/* The two registers that select the list and start it */
UINT16 model1_geometry_read(const model1_geometry_t *geometry, unsigned reg);
void model1_geometry_write(model1_geometry_t *geometry, unsigned reg, UINT16 data, UINT16 mask);

/* The vertical blank of a frame begins */
void model1_geometry_vblank(model1_geometry_t *geometry, UINT32 frame);

/* It is over: goes through the display list, for the polygons that are seen from here on */
void model1_geometry_run(model1_geometry_t *geometry, UINT32 frame);

/* The same once more after that, for a state that was loaded: only the polygons are others */
void model1_geometry_show(model1_geometry_t *geometry, UINT32 frame);

/* Lets viewports at the left and right side of the screen reach that many pixels beyond it */
void model1_geometry_set_extension(model1_geometry_t *geometry, int pixels);

unsigned model1_geometry_num_polygons(const model1_geometry_t *geometry, enum model1_layer layer);

/* Draws them over a picture of MODEL1_WIDTH by MODEL1_HEIGHT pixels of 8 bits a colour, red in
 * the lowest and 0xFF in the upper ones. @pitch: pixels from row to row. */
void model1_geometry_draw(model1_geometry_t *geometry, enum model1_layer layer, UINT32 *picture, unsigned pitch);

/* Makes holes in the picture of the tilemaps in front, for the polygons of MODEL1_ABOVE that
 * come out there. *@first to *@last are the rows that this may have changed, none with
 * the first above the last. */
void model1_geometry_make_holes(model1_geometry_t *geometry, UINT32 *picture, unsigned pitch, int *first, int *last);

/* Those of both layers from back to front, as model2_video_build(): the renderer of the Model 2 draws
 * them too, as polygons that have no texture and are at the distance 1 */
unsigned model1_geometry_build(model1_geometry_t *geometry, const model2_vertex_t **vertices, bool *changed);

/* The MODEL1_COLOURS that there are, as a picture has them: 5 bits each from red on, and with bit
 * 15 half as bright */
void model1_geometry_colours(UINT32 *colours);

void model1_geometry_save_state(const model1_geometry_t *geometry, blockfile_t *file);
void model1_geometry_load_state(model1_geometry_t *geometry, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL1GEOMETRY_H */
