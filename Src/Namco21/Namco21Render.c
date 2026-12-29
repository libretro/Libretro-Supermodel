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
 * Namco21Render.c
 *
 * The picture of the Namco System 21 on a GPU: see Namco21Render.h.
 *
 * Namco22/Namco22RenderCore.c draws the quads, which leave their pen and how far they are in the place of a colour.
 * Then they are mixed with the sprites, or a bitmap, for each pixel of the picture, and only that has colours (namco22_mix.frag).
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "Namco21Render.h"
#include "Namco22/Namco22RenderCore.h"

#define SCENE(r)    ((const namco21_scene_t *)(r)->scene)

/* The board begins with the pixel that an edge is in, on rows as they begin. The middle of a pixel of the GPU is a
 * bit less than half of one from there: what is less is for corners that would be right on it. */
#define TO_MIDDLE   (0.5f - 1.0f / 256.0f)

/* There is nothing but the colours, which come with a frame */
static void send_memory(namco22_render_t *r)
{
   SCENE(r)->video->colours_changed = true;
}

static unsigned send_frame(namco22_render_t *r)
{
   const namco21_scene_t *scene = SCENE(r);
   namco21_video_t *video       = scene->video;
   unsigned mix                 = MIX_SYSTEM_21;

   if (scene->enabled)
   {
      if (!video->memory.bitmap)
         namco21_video_draw_sprites(video);
      namco22_render_send_text(r, video->sprites);
      mix |= MIX_IS_ON;
   }
   if (video->colours_changed)
      namco22_render_upload(r, PAGE_FRAME, ROW_PENS, NAMCO21_COLOURS * 2 / RHI_BANK_WIDTH, video->colours);
   video->colours_changed = false;
   if (video->memory.bitmap)
      mix |= MIX_BITMAP;
   else if (video->memory.driver)
      mix |= MIX_DRIVER;
   else if (namco21_video_mixes_by_depth(video))
      mix |= MIX_BY_DEPTH;
   memcpy(r->tables.light, namco21_sprite_depths, sizeof(namco21_sprite_depths));
   namco22_render_send_tables(r, mix);
   r->look_count          = 0;
   return video->count[video->seen] * 6 + 6;
}

/* The bands of a sky and what is below it end not far from the screen of the board. In widescreen those are made twice
 * as long, about their middle, which is nothing that the board's own screen shows. */
#define SKY         0x7000
#define SKY_LENGTH  NAMCO21_WIDTH

static float length_of(const render_corner_t *a, const render_corner_t *b)
{
   const float x = b->x - a->x;
   const float y = b->y - a->y;
   return x * x + y * y;
}

static void stretch_edge(render_corner_t *a, render_corner_t *b)
{
   const float x = (b->x - a->x) * 0.5f;
   const float y = (b->y - a->y) * 0.5f;

   a->x -= x;
   a->y -= y;
   b->x += x;
   b->y += y;
}

static void stretch_sky(render_corner_t *corners)
{
   const float least = (float)SKY_LENGTH * SKY_LENGTH;
   const float even  = MIN(length_of(&corners[0], &corners[1]), length_of(&corners[2], &corners[3]));
   const float odd   = MIN(length_of(&corners[1], &corners[2]), length_of(&corners[3], &corners[0]));
   const int first   = odd > even ? 1 : 0;

   if (MAX(even, odd) < least)
      return;
   stretch_edge(&corners[first], &corners[first + 1]);
   stretch_edge(&corners[first + 2], &corners[(first + 3) & 3]);
}

/* Of two that are as far the first is seen, and with a GPU the last */
static void put(namco22_render_t *r, bool over_text, unsigned part)
{
   static const float none[3]   = { 0.0f, 0.0f, 0.0f };
   const namco21_video_t *video = SCENE(r)->video;
   const namco21_quad_t *quads  = video->quads[video->seen];
   const float right            = NAMCO21_WIDTH / 2 - TO_MIDDLE * NAMCO21_WIDTH / (float)r->width;
   const float down             = NAMCO21_HEIGHT / 2 + TO_MIDDLE * NAMCO21_HEIGHT / (float)r->height;
   UINT32 i;

   if (over_text || part != PART_POLYGONS || !SCENE(r)->enabled)
      return;
   for (i = video->count[video->seen]; i-- > 0;)
   {
      const namco21_quad_t *quad = &quads[i];
      render_corner_t corners[5];
      common_t c;
      int k;

      if (!namco22_render_has_room(r, 6))
         return;
      memset(&c, 0, sizeof(c));
      c.pen   = quad->pen;
      c.kind  = (float)(KIND_SYSTEM_21 | quad->z);
      c.depth = (float)(0x8000 - quad->z) / 32769.0f;
      memset(corners, 0, sizeof(corners));
      for (k = 0; k < 4; k++)
      {
         corners[k].x = quad->x[k] + right;
         corners[k].y = quad->y[k] + down;
      }
      if (r->extension && quad->z >= SKY)
         stretch_sky(corners);
      corners[4] = corners[0];
      /* The triangles that the board draws */
      namco22_render_put_polygon(r, &c, &corners[0], 3, none);
      namco22_render_put_polygon(r, &c, &corners[2], 3, none);
   }
}

bool namco21_render_create(render3d_t *render, const rhi_backend_t *rhi, bool wide_screen)
{
   static const namco22_render_system_t system =
   {
      "Namco System 21", SCREEN_21_WIDTH, RHI_NAMCO21_PAGES, 1, RHI_BANK_WIDTH, true, false, send_memory, send_frame, put
   };
   return namco22_render_create_for(render, rhi, wide_screen, &system);
}

void namco21_render_attach(void *object, const namco21_scene_t *scene)
{
   namco22_render_attach_scene((namco22_render_t *)object, scene);
}

void namco21_render_draw(void *object)
{
   namco22_render_draw_scene((namco22_render_t *)object);
}
