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
 * Model2Layers.c
 *
 * The pictures of the tilemaps of the Sega Model 1 and 2: see Model2Layers.h.
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "Model2Layers.h"

void model2_layers_begin(model2_layers_t *layers)
{
   layers->first_changed[0] = layers->first_changed[1] = TILEGEN_HEIGHT;
   layers->last_changed[0]  = layers->last_changed[1]  = 0;
}

void model2_layers_change(model2_layers_t *layers, unsigned layer, int first, int last)
{
   layers->first_changed[layer] = MIN(layers->first_changed[layer], first + 2);
   layers->last_changed[layer]  = MAX(layers->last_changed[layer], last + 2);
}

void model2_layers_draw_line(model2_layers_t *layers, model2_tilemap_t *tilemap, unsigned line, bool stays)
{
   UINT32 behind[MODEL2_WIDTH], front[MODEL2_WIDTH];

   if (!model2_tilemap_draw_line(tilemap, line, behind, front))
      return;
   if (!stays || memcmp(MODEL2_LAYER_ROW(layers, 0, line), behind, sizeof(behind)))
   {
      memcpy(MODEL2_LAYER_ROW(layers, 0, line), behind, sizeof(behind));
      model2_layers_change(layers, 0, (int)line, (int)line);
   }
   if (memcmp(MODEL2_LAYER_ROW(layers, 1, line), front, sizeof(front)))
   {
      unsigned i;

      memcpy(MODEL2_LAYER_ROW(layers, 1, line), front, sizeof(front));
      for (i = 0; i < MODEL2_WIDTH && !front[i]; i++);
      layers->line_used[line] = i < MODEL2_WIDTH;
      model2_layers_change(layers, 1, (int)line, (int)line);
   }
}

/* A layer has other pixels from the row @first to @last. The renderer only gets those,
 * if it has all of what was there before. */
static void change_buffer(tilegen_buffer_t *buffer, int first, int last)
{
   if (first > last)
      return;
   buffer->base      = buffer->version;
   buffer->first_row = first;
   buffer->num_rows  = last - first + 1;
   if (!++buffer->version)
      buffer->version = 1;
}

void model2_layers_end(model2_layers_t *layers)
{
   unsigned line;

   change_buffer(&layers->buffers[0], layers->first_changed[0], layers->last_changed[0]);
   change_buffer(&layers->buffers[1], layers->first_changed[1], layers->last_changed[1]);
   layers->buffers[0].used = true;
   for (line = 0; line < MODEL2_HEIGHT && !layers->line_used[line]; line++);
   layers->buffers[1].used = line < MODEL2_HEIGHT;
}

void model2_layers_join(model2_layers_t *layers)
{
   unsigned x, y;

   for (y = 0; y < MODEL2_HEIGHT; y++)
   {
      const UINT32 *front = MODEL2_LAYER_ROW(layers, 1, y);
      UINT32 *row         = MODEL2_LAYER_ROW(layers, 0, y);

      for (x = 0; layers->line_used[y] && x < MODEL2_WIDTH; x++)
         row[x]           = front[x] ? front[x] : row[x];
   }
}
