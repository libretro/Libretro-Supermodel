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
 * Model2Render.c
 *
 * The 3D of the Sega Model 2 on a GPU: see Model2Render.h.
 *
 * The shaders are model2.vert and model2.frag, and model2_frag.inc tells where the
 * tables are. The renderers of Graphics/RHI have a depth buffer. There, polygons have
 * where they come in the order as their depth and are drawn from front to back, so
 * that pixels that are not seen are not calculated.
 */

#include <stdlib.h>
#include <string.h>

#include <retro_miscellaneous.h>

#include "Model2Render.h"
#include "Model2RenderGL.h"

/* Where the tables are, in rows. The sheets are at the start of a page each. */
#define ROW_LUMAS    512
#define ROW_COLOURS  520
#define ROW_LOGS     584
#define ROWS         585
#define LUMA_ROWS    8

#define NEAREST      (1.0f / 16384.0f)    /* as close to the eye as anything is drawn */
#define MAX_CORNERS  5                    /* of a polygon that has what is closer cut off */

typedef struct model2_render
{
   const rhi_backend_t *rhi;              /* NULL for OpenGL */
   model2_video_t *video;
   model2_tables_t *tables;
   model2_gl_t gl;
   unsigned target;
   int extension;                         /* pixels of the machine that are seen at each side of its own */
   rhi_rect_t viewport;                   /* y up */
   bool wide_screen;
   bool logs_sent;
   uint16_t logs[RHI_BANK_WIDTH];
} model2_render_t;

static void upload(model2_render_t *r, unsigned page, unsigned row, unsigned count, const void *data)
{
   if (r->rhi)
      r->rhi->bank_upload(page, 0, 0, row, RHI_BANK_WIDTH, count, (const uint16_t*)data);
   else
      model2_gl_upload(&r->gl, page, row, count, (const uint16_t*)data);
}

/* The rows that have changed, as few times as there are gaps between them */
static void upload_changed(model2_render_t *r, unsigned page, unsigned row, UINT8 *changed, unsigned rows, const UINT8 *data)
{
   unsigned i = 0;

   while (i < rows)
   {
      unsigned first;

      if (!changed[i])
      {
         i++;
         continue;
      }
      for (first = i; i < rows && changed[i]; i++)
         changed[i] = 0;
      upload(r, page, row + first, i - first, &data[first * MODEL2_ROW]);
   }
}

void model2_render_begin(void *object)
{
   model2_render_t *r = (model2_render_t*)object;
   model2_tables_t *t = r->tables;

   upload_changed(r, 0, 0, t->sheet_changed[0], MODEL2_SHEET_ROWS, (const UINT8*)t->sheets[0]);
   upload_changed(r, 1, 0, t->sheet_changed[1], MODEL2_SHEET_ROWS, (const UINT8*)t->sheets[1]);
   upload_changed(r, 0, ROW_COLOURS, t->colour_changed, MODEL2_COLOUR_ROWS, (const UINT8*)t->colours);
   if (t->lumas_changed)
      upload(r, 0, ROW_LUMAS, LUMA_ROWS, t->lumas);
   t->lumas_changed   = false;
   if (!r->logs_sent)
      upload(r, 0, ROW_LOGS, 1, r->logs);
   r->logs_sent       = true;
}

/******************************************************************************
 Polygons
******************************************************************************/

/* What is in front of the eye. The GPU can't have the rest. */
static unsigned cut_off(const model2_vertex_t *from, unsigned count, model2_vertex_t *to)
{
   unsigned num = 0;
   unsigned i;

   for (i = 0; i < count; i++)
   {
      const model2_vertex_t *a = &from[i];
      const model2_vertex_t *b = &from[i + 1 < count ? i + 1 : 0];

      if (a->w >= NEAREST)
         to[num++] = *a;
      if ((a->w >= NEAREST) != (b->w >= NEAREST))
      {
         const float part   = (NEAREST - a->w) / (b->w - a->w);
         model2_vertex_t *c = &to[num++];

         *c   = *a;
         c->x = a->x + (b->x - a->x) * part;
         c->y = a->y + (b->y - a->y) * part;
         c->w = NEAREST;
         c->u = a->u + (b->u - a->u) * part;
         c->v = a->v + (b->v - a->v) * part;
      }
   }
   return num;
}

static rhi_vertex_t *put_corner(rhi_vertex_t *out, const model2_vertex_t *corner, float depth)
{
   out->position[0]    = corner->x;
   out->position[1]    = corner->y;
   out->position[2]    = corner->w;
   out->position[3]    = depth;
   out->normal[0]      = corner->clip[0];
   out->normal[1]      = corner->clip[1];
   out->normal[2]      = corner->clip[2];
   out->tex_coord[0]   = corner->u;
   out->tex_coord[1]   = corner->v;
   out->fixed_shade    = corner->clip[3];
   out->face_normal[0] = (float)(corner->header01 & 0xFFFF);
   out->face_normal[1] = (float)(corner->header23 & 0xFFFF);
   out->face_normal[2] = (float)(corner->header23 >> 16);
   out->colour[0]      = (uint8_t)corner->luma_lod;
   out->colour[1]      = (uint8_t)(corner->header01 >> 16);
   out->colour[2]      = 0;
   out->colour[3]      = 0;
   out->texture_np     = (float)((INT32)corner->luma_lod >> 16);
   return out + 1;
}

static rhi_vertex_t *put_polygon(rhi_vertex_t *out, const model2_vertex_t *corners, float depth)
{
   const model2_vertex_t *last = &corners[3];
   model2_vertex_t cut[MAX_CORNERS];
   unsigned count = last->x == corners[2].x && last->y == corners[2].y && last->w == corners[2].w ? 3 : 4;
   unsigned i;

   for (i = 0; i < count && corners[i].w >= NEAREST; i++);
   if (i < count)
   {
      count       = cut_off(corners, count, cut);
      corners     = cut;
   }
   for (i = 2; i < count; i++)
   {
      out = put_corner(out, &corners[0], depth);
      out = put_corner(out, &corners[i - 1], depth);
      out = put_corner(out, &corners[i], depth);
   }
   return out;
}

void model2_render_draw(void *object)
{
   model2_render_t *r = (model2_render_t*)object;
   const float width  = (float)(MODEL2_WIDTH + 2 * r->extension);
   const model2_vertex_t *corners;
   rhi_vertex_t *vertices, *end;
   rhi_view_t view;
   unsigned count, i;
   bool changed;

   count = model2_video_build(r->video, &corners, &changed) / 4;
   if (!count)
      return;
   /* A quad that has a corner cut off is of three triangles */
   vertices = r->rhi ? (rhi_vertex_t*)r->rhi->ram_map() : model2_gl_map(&r->gl, count * 3 * (MAX_CORNERS - 2));
   if (!vertices)
      return;
   end      = vertices;
   for (i = 0; i < count; i++)
   {
      const unsigned number = r->rhi ? count - 1 - i : i;

      end   = put_polygon(end, &corners[number * 4], (float)(number + 1) / (float)(count + 1));
   }
   count    = (unsigned)(end - vertices);

   /* A column and a line of the machine's screen, and the first of them */
   memset(&view, 0, sizeof(view));
   view.projection[0] = 2.0f / width;
   view.projection[1] = -2.0f / MODEL2_HEIGHT;
   view.projection[2] = -1.0f + 2.0f * (float)r->extension / width;
   view.projection[3] = 1.0f;
   view.misc[2]       = 1.0f;
   if (r->rhi)
   {
      rhi_draw_t draw;

      memset(&draw, 0, sizeof(draw));
      draw.bits[0]    = RHI_BIT_NO_LOS;
      r->rhi->ram_unmap(count);
      r->rhi->scene_begin();
      r->rhi->scene_pass();
      r->rhi->scene_view(&view, &r->viewport);
      r->rhi->scene_draw(&draw, RHI_ROM_VERTS, count);
      r->rhi->scene_end();
   }
   else
      model2_gl_draw(&r->gl, count, &view, &r->viewport, r->target);
}

/******************************************************************************
 The renderer
******************************************************************************/

void model2_render_attach(void *object, model2_video_t *video, model2_tables_t *tables)
{
   model2_render_t *r    = (model2_render_t*)object;

   r->video              = video;
   r->tables             = tables;
   r->logs_sent          = false;
   memset(tables->sheet_changed, 1, sizeof(tables->sheet_changed));
   memset(tables->colour_changed, 1, sizeof(tables->colour_changed));
   tables->lumas_changed = true;
   model2_video_set_extension(video, r->extension);
}

static bool configure(void *object, unsigned x_offset, unsigned y_offset, unsigned x_res, unsigned y_res,
      unsigned total_x_res, unsigned total_y_res, unsigned target)
{
   model2_render_t *r    = (model2_render_t*)object;

   r->target             = target;
   r->extension          = 0;
   r->viewport.x         = (int)x_offset;
   r->viewport.y         = (int)(total_y_res - y_offset - y_res);
   r->viewport.width     = (int)x_res;
   r->viewport.height    = (int)y_res;
   if (r->wide_screen && total_x_res > x_res)
   {
      /* In whole pixels of the machine, which reach a bit out of the display */
      r->extension       = (int)(((total_x_res - x_res) * MODEL2_WIDTH + 2 * x_res - 1) / (2 * x_res));
      r->viewport.width  = (int)((x_res * (MODEL2_WIDTH + 2 * (unsigned)r->extension) + MODEL2_WIDTH / 2) / MODEL2_WIDTH);
      r->viewport.x      = (int)x_offset - (r->viewport.width - (int)x_res) / 2;
   }
   return true;
}

static void set_render_target(void *object, unsigned target)
{
   ((model2_render_t*)object)->target = target;
}

static void free_render(void *object)
{
   model2_render_t *r = (model2_render_t*)object;

   if (!r->rhi)
      model2_gl_free(&r->gl);
   free(r);
}

bool model2_render_create(render3d_t *render, const rhi_backend_t *rhi, bool wide_screen)
{
   model2_render_t *r;
   unsigned i;

   if (rhi && !(rhi->caps() & RHI_CAP_MODEL2))
      return false;
   if (!(r = (model2_render_t*)calloc(1, sizeof(*r))))
      return false;
   r->rhi                    = rhi;
   r->wide_screen            = wide_screen;
   if (!rhi && !model2_gl_init(&r->gl, ROWS))
   {
      free(r);
      return false;
   }
   for (i = 0; i < MODEL2_LOGS; i++)
      r->logs[i]             = model2_video_log(i);
   render->real3d.object     = r;
   render->configure         = configure;
   render->set_render_target = set_render_target;
   render->free              = free_render;
   return true;
}
