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
 * Namco22Render.c
 *
 * The picture of the Namco System 22 on a GPU: see Namco22Render.h.
 *
 * What Namco22Polygons.c and Namco22Video.c have for a frame goes to Namco22RenderCore.c, which draws it.
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "Namco22PolygonsCore.h"
#include "Namco22Render.h"
#include "Namco22RenderCore.h"

#define TILE_PAGES     4
#define LOOK           16
#define VERTICES       24            /* for each polygon there is room for so many, which few need */
#define SCENE(r)       ((const namco22_scene_t *)(r)->scene)

/******************************************************************************
 Memory
******************************************************************************/

static void send_memory(namco22_render_t *r)
{
   const namco22_polygons_memory_t *memory = &SCENE(r)->polygons->memory;
   unsigned page;

   for (page = 0; page < TILE_PAGES; page++)
      namco22_render_upload_all(r, PAGE_TEXELS + page, 0, RHI_BANK_HEIGHT, &memory->texels[page * RHI_BANK_WIDTH * RHI_BANK_HEIGHT * 2]);
   namco22_render_upload_all(r, PAGE_TILES, 0, 0x100000 / RHI_BANK_WIDTH, memory->tiles);
   namco22_render_upload_all(r, PAGE_FRAME, ROW_TURNS, 0x40000 / RHI_BANK_WIDTH, memory->tile_attributes);
}

static unsigned send_frame(namco22_render_t *r)
{
   const namco22_scene_t *scene = SCENE(r);
   const namco22_polygons_t *p  = scene->polygons;
   tables_t *to                 = &r->tables;
   namco22_tables_t from;

   namco22_render_send_text(r, scene->video->text);
   namco22_render_upload(r, PAGE_FRAME, ROW_PENS, NAMCO22_PENS * 2 / RHI_BANK_WIDTH, scene->video->pens);
   if (p->sprite_count)
   {
      namco22_render_upload(r, PAGE_FRAME, ROW_SPRITES, SCREEN_ROWS, p->sprite_pens);
      namco22_render_upload(r, PAGE_FRAME, ROW_NUMBERS, SCREEN_ROWS, p->sprite_numbers);
   }
   namco22_video_get_tables(scene->video, scene->super, &from);
   memcpy(to->text[0], from.over, sizeof(from.over));
   memcpy(to->text[1], from.under, sizeof(from.under));
   memcpy(to->gamma, from.gamma, sizeof(from.gamma));
   memcpy(to->light, from.light, sizeof(from.light));
   to->background[0] = (UINT16)from.background;
   to->background[1] = (UINT16)(from.background >> 16);
   namco22_render_send_tables(r, 0);
   r->look_count     = p->count + p->sprite_count;
   return p->count * VERTICES + MOST_VERTICES + (2 * p->sprite_count + 1) * 6;
}

/******************************************************************************
 Looks
******************************************************************************/

/* A window that something is outside of. The sides of the screen are none, and those that a polygon was cut at
 * are where they were to a small part of a pixel. */
static bool is_cut(const namco22_render_t *r, const polygon_t *q)
{
   int i;
   for (i = 0; i < q->corners; i++)
   {
      const corner_t *corner = &q->corner[i];
      if (     (q->left > -r->extension && corner->x < (float)q->left - 0.01f)
            || (q->top > 0 && corner->y < (float)q->top - 0.01f)
            || (q->right < NAMCO22_WIDTH - 1 + r->extension && corner->x > (float)q->right + 1.01f)
            || (q->bottom < NAMCO22_HEIGHT - 1 && corner->y > (float)q->bottom + 1.01f))
         return true;
   }
   return false;
}

/* Only if it is one that others are seen through, or is not */
static void put_quad(namco22_render_t *r, const mix_t *mix, unsigned number, bool translucent)
{
   const namco22_polygons_t *p = SCENE(r)->polygons;
   const UINT32 index          = p->order[number];
   const polygon_t *q          = &p->quads[index];
   UINT16 *words               = &r->looks[index * LOOK];
   common_t c;
   look_t look;

   namco22_polygons_get_look(p, q, mix, &look);
   if ((look.alpha != 0xFF) != translucent || !namco22_render_has_room(r, MOST_VERTICES))
      return;
   namco22_render_set_look(words, look.fog_rgb, look.fade_rgb, look.fade, look.polygon_fade, look.alpha, look.all_translucent ? 0x100 : look.alpha_pen);
   c.bits   = (UINT8)((look.texture ? IS_TEXTURED : 0) | (look.shade ? IS_SHADED : 0) | (mix ? IS_SUPER : 0)
      | (look.spot_light ? IS_LIT : 0) | (look.priority & NAMCO22_OVER_TEXT ? IS_OVER_TEXT : 0));
   if (is_cut(r, q))
   {
      c.bits  |= IS_CUT;
      words[8]  = (UINT16)q->left;
      words[9]  = (UINT16)q->top;
      words[10] = (UINT16)q->right;
      words[11] = (UINT16)q->bottom;
   }
   c.fog    = (UINT8)look.fog;
   c.pen    = look.pen;
   c.kind   = (float)(look.bank >> 12 | look.pen_shift << 4 | look.pen_mask << 8);
   c.look   = (float)index;
   c.depth  = (float)(number + 1) / (float)(p->count + 1);
   namco22_render_put_polygon(r, &c, (const render_corner_t *)q->corner, q->corners, q->base);
}

/* In front of all polygons that are farther */
static float get_sprite_depth(const namco22_polygons_t *p, UINT32 depth)
{
   unsigned first = 0;
   unsigned end   = p->count;

   while (first < end)
   {
      const unsigned middle = (first + end) / 2;
      if (p->quads[p->order[middle]].depth > depth)
         first = middle + 1;
      else
         end   = middle;
   }
   return ((float)first + 0.5f) / (float)(p->count + 1);
}

static void put_sprite(namco22_render_t *r, const mix_t *mix, unsigned number, bool translucent)
{
   const namco22_polygons_t *p = SCENE(r)->polygons;
   const sprite_t *s           = &p->sprites[number];
   UINT16 *words               = &r->looks[(p->count + number) * LOOK];
   common_t c;

   if ((s->alpha != 0) != translucent || s->seen.left >= s->seen.right || !namco22_render_has_room(r, 6))
      return;
   namco22_render_set_look(words, mix->fog, mix->fade, (mix->flags & 2) || s->fades ? mix->fade_factor : 0xFF, 0xFFFFFF, 0xFFu - s->alpha,
         (s->colour & 0x7Fu) != mix->alpha_colour ? 0x100 : mix->alpha_pen);
   words[7] = (UINT16)(number + 1);
   c.bits   = (UINT8)(IS_SPRITE | IS_SUPER | (s->over_text ? IS_OVER_TEXT : 0));
   c.fog    = (UINT8)(!(s->colour & 0x80) && s->fog ? 0xFF - s->fog : 0xFF);
   c.pen    = 0;
   c.kind   = 0.0f;
   c.look   = (float)(p->count + number);
   c.depth  = get_sprite_depth(p, s->depth);
   namco22_render_put_rectangle(r, &c, s->seen.left, s->seen.top, s->seen.right, s->seen.bottom);
}

/******************************************************************************
 A Frame
******************************************************************************/

static bool is_over_text(const polygon_t *q)
{
   return (q->mode & 7) == 1;
}

static void put(namco22_render_t *r, bool over_text, unsigned part)
{
   const namco22_polygons_t *p = SCENE(r)->polygons;
   const bool super            = SCENE(r)->super;
   const bool translucent      = part == PART_TRANSLUCENT || part == PART_TRANSLUCENT_SPRITES;
   unsigned i;
   mix_t mix;

   if (super)
      namco22_polygons_read_mix(p, &mix);
   if (!super)
   {
      if (!over_text && part == PART_POLYGONS)
         for (i = p->count; i-- > 0; )
            put_quad(r, NULL, i, false);
   }
   else if (part == PART_POLYGONS)
   {
      for (i = p->count; i-- > 0; )
         if (is_over_text(&p->quads[p->order[i]]) == over_text)
            put_quad(r, &mix, i, false);
   }
   else if (part == PART_TRANSLUCENT)
   {
      if (mix.alpha != 0xFF)
         for (i = 0; i < p->count; i++)
            if (is_over_text(&p->quads[p->order[i]]) == over_text)
               put_quad(r, &mix, i, true);
   }
   else
      for (i = 0; i < p->sprite_count; i++)
         if ((p->sprites[i].over_text != 0) == over_text)
            put_sprite(r, &mix, i, translucent);
   if (!over_text && part == PART_POLYGONS)
      namco22_render_put_background(r, super ? IS_SUPER : 0);
}

/******************************************************************************
 Interface
******************************************************************************/

bool namco22_render_create(render3d_t *render, const rhi_backend_t *rhi, bool wide_screen)
{
   static const namco22_render_system_t system =
   {
      "Namco System 22", SCREEN_WIDTH, RHI_NAMCO22_PAGES, MAX_QUADS + MAX_SPRITES, LOOK, false, false, send_memory, send_frame, put
   };
   return namco22_render_create_for(render, rhi, wide_screen, &system);
}

void namco22_render_attach(void *object, const namco22_scene_t *scene)
{
   namco22_render_t *r = (namco22_render_t *)object;

   namco22_render_attach_scene(r, scene);
   namco22_polygons_keep(scene->polygons, true, r->extension);
}

void namco22_render_draw(void *object)
{
   namco22_render_draw_scene((namco22_render_t *)object);
}
