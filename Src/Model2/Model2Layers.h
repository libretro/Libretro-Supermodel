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
 * Model2Layers.h
 *
 * The pictures of the tilemaps of the Sega Model 1 and 2: what is behind the 3D and what is
 * in front of it, for the 2D renderer. Without a GPU the first becomes all of the picture.
 */

#ifndef INCLUDED_MODEL2LAYERS_H
#define INCLUDED_MODEL2LAYERS_H

#include <boolean.h>

#include "Model2Tilemap.h"
#include "Model2Video.h"
#include "Model3/TileGen.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct model2_layers
{
   tilegen_buffer_t buffers[2];
   int first_changed[2], last_changed[2];         /* rows of the frame being run */
   UINT8 line_used[MODEL2_HEIGHT];    /* there is something in front */
} model2_layers_t;

/* They are as the 2D of the Model 3, which begins two pixels above and to the left of the
 * display. Rows are TILEGEN_WIDTH apart. */
#define MODEL2_LAYER_ROW(layers, layer, line) (&(layers)->buffers[layer].data[((line) + 2) * TILEGEN_WIDTH + 2])

/* Before the first line of a frame, and after the last */
void model2_layers_begin(model2_layers_t *layers);
void model2_layers_end(model2_layers_t *layers);

/* @stays: the picture behind is still what this has made, with nothing drawn over it */
void model2_layers_draw_line(model2_layers_t *layers, model2_tilemap_t *tilemap, unsigned line, bool stays);

/* Something else has been drawn to these rows */
void model2_layers_change(model2_layers_t *layers, unsigned layer, int first, int last);

/* Draws what is in front over what is behind */
void model2_layers_join(model2_layers_t *layers);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL2LAYERS_H */
