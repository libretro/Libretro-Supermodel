/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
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
 * libretroCrosshair.c
 *
 * The crosshairs of the light guns: four triangles, or a picture.
 */

#include <stdlib.h>
#include <string.h>

#include <compat/posix_string.h>
#include <file/file_path.h>
#include <retro_endianness.h>
#include <retro_miscellaneous.h>
#include <streams/file_stream.h>

#include "Game.h"
#include "OSD/Logger.h"

#include "libretroCrosshair.h"
#include "libretroUI.h"

/* Of the width of the game's area */
#define DISTANCE 0.004f    /* from the middle to a triangle's tip */
#define LENGTH   0.02f     /* of a triangle */
#define BREADTH  0.01f
#define PICTURE  0.1f      /* the side of a picture */

static bool use_pictures;

/*
 * Reads an uncompressed 32-bit BMP, the kind the crosshairs come in, and turns it
 * into RGBA8 where it is. It has the lowest row first, which is how it is drawn.
 */
static uint32_t *load_bmp(const char *directory, const char *name, uint32_t *width, uint32_t *height)
{
   char path[PATH_MAX_LENGTH];
   uint8_t *data = NULL;
   int64_t size  = 0;
   uint32_t offset, i, count;

   fill_pathname_join(path, directory, name, sizeof(path));
   if (!filestream_exists(path) || !filestream_read_file(path, (void **)&data, &size))
      return NULL;
   if (size >= 54 && data[0] == 'B' && data[1] == 'M' && data[28] == 32 && data[29] == 0)
   {
      memcpy(&offset, data + 10, 4);
      memcpy(width,   data + 18, 4);
      memcpy(height,  data + 22, 4);
      offset  = retro_le_to_cpu32(offset);
      *width  = retro_le_to_cpu32(*width);
      *height = retro_le_to_cpu32(*height);
      count   = *width <= 4096 && *height <= 4096 ? *width * *height : 0;
      if (count && (uint64_t)offset + (uint64_t)count * 4 <= (uint64_t)size)
      {
         const uint8_t *bgra = data + offset;
         uint8_t *rgba       = data;

         for (i = 0; i < count; i++, bgra += 4, rgba += 4)
         {
            const uint8_t b = bgra[0], g = bgra[1], r = bgra[2], a = bgra[3];

            rgba[0] = r;
            rgba[1] = g;
            rgba[2] = b;
            rgba[3] = a;
         }
         return (uint32_t *)data;
      }
   }
   free(data);
   return NULL;
}

void crosshair_init(const char *style, const char *directory)
{
   uint32_t *pictures[2];
   uint32_t width[2], height[2];
   unsigned i;

   use_pictures = false;
   if (strcasecmp(style, "bmp"))
   {
      if (strcasecmp(style, "vector"))
         ErrorLog("Invalid crosshair style '%s', must be 'vector' or 'bmp'. Reverting to 'vector'.", style);
      return;
   }
   pictures[0]  = load_bmp(directory, "p1crosshair.bmp", &width[0], &height[0]);
   pictures[1]  = load_bmp(directory, "p2crosshair.bmp", &width[1], &height[1]);
   use_pictures = pictures[0] && pictures[1];
   for (i = 0; i < 2; i++)
   {
      if (use_pictures)
         ui_texture(RHI_UI_CROSSHAIR1 + i, width[i], height[i], pictures[i]);
      free(pictures[i]);
   }
}

static void draw_one(float x, float y, unsigned player, const rhi_rect_t *view, unsigned output_height)
{
   static const float triangles[12][2] =
   {
      { 0.0f, DISTANCE }, { BREADTH / 2.0f, DISTANCE + LENGTH }, { -BREADTH / 2.0f, DISTANCE + LENGTH },
      { 0.0f, -DISTANCE }, { -BREADTH / 2.0f, -(DISTANCE + LENGTH) }, { BREADTH / 2.0f, -(DISTANCE + LENGTH) },
      { -DISTANCE, 0.0f }, { -DISTANCE - LENGTH, BREADTH / 2.0f }, { -DISTANCE - LENGTH, -BREADTH / 2.0f },
      { DISTANCE, 0.0f }, { DISTANCE + LENGTH, -BREADTH / 2.0f }, { DISTANCE + LENGTH, BREADTH / 2.0f }
   };
   static const float square[6][2] =
   {
      { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f }
   };
   rhi_ui_vertex_t vertices[12];
   rhi_ui_t ui;
   unsigned i;

   ui.vertex_count = use_pictures ? 6 : 12;
   for (i = 0; i < ui.vertex_count; i++)
   {
      rhi_ui_vertex_t *v = &vertices[i];

      if (use_pictures)
      {
         v->x = (square[i][0] - 0.5f) * PICTURE;
         v->y = (square[i][1] - 0.5f) * PICTURE;
         v->u = square[i][0];
         v->v = square[i][1];
      }
      else
      {
         v->x = triangles[i][0];
         v->y = triangles[i][1];
         v->u = 0.0f;
         v->v = 0.0f;
      }
      /* Red for the first player and green for the second */
      v->colour[0] = use_pictures || player == 0 ? 255 : 0;
      v->colour[1] = use_pictures || player != 0 ? 255 : 0;
      v->colour[2] = use_pictures ? 255 : 0;
      v->colour[3] = 255;
   }
   ui.vertices    = vertices;
   ui.indices     = NULL;
   ui.index_count = 0;
   ui.scale[0]    = 1.0f;
   ui.scale[1]    = (float)view->width / (float)view->height;
   ui.offset[0]   = x;
   ui.offset[1]   = y;
   ui.viewport    = *view;
   ui.scissor     = *view;
   ui.texture     = use_pictures ? RHI_UI_CROSSHAIR1 + player : RHI_UI_WHITE;
   ui.blend       = use_pictures;
   ui_draw(&ui, output_height);
}

void crosshair_draw(const inputs_t *inputs, uint32_t game_inputs, unsigned players,
      const rhi_rect_t *view, unsigned output_height)
{
   static const uint32_t analog[2]   = { GAME_INPUT_ANALOG_GUN1, GAME_INPUT_ANALOG_GUN2 };
   static const uint32_t lightgun[2] = { GAME_INPUT_GUN1, GAME_INPUT_GUN2 };
   unsigned i;

   for (i = 0; i < 2; i++)
   {
      bool off_screen = false;
      float x = 0.0f, y = 0.0f;

      if (!(players & (1 << i)))
         continue;
      if (game_inputs & analog[i])
      {
         x          = (float)inputs->analog_gun_x[i].value / 255.0f;
         y          = (255.0f - (float)inputs->analog_gun_y[i].value) / 255.0f;
         off_screen = inputs->analog_trigger_left[i].value || inputs->analog_trigger_right[i].value;
      }
      else if (game_inputs & lightgun[i])
      {
         x          = ((float)inputs->gun_x[i].value - 150.0f) / (651.0f - 150.0f);
         y          = ((float)inputs->gun_y[i].value - 80.0f) / (465.0f - 80.0f);
         off_screen = inputs->trigger_offscreen[i] != 0;
      }
      else
         continue;
      if (!off_screen)
         draw_one(x, y, i, view, output_height);
   }
}
