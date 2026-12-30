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
 * Namco22RenderCore.c
 *
 * A GPU's picture of the Namco System 21, 22 or 23: see Namco22Render.h, Namco21/Namco21Render.h and
 * Namco23/Namco23Render.h.
 *
 * The boards draw a polygon row by row: on each they go along the edges, and then from the left end to the
 * right one. Triangles are the same if it is flat. One that is not is cut into parts that have an edge at the
 * left and one at the right, and the shader goes from one to the other (namco22.vert, namco22.frag).
 *
 * There is a depth buffer, which has where a polygon comes in the order: the nearest are drawn first, so
 * that pixels that are not seen are not calculated. After them come, from the farthest on, those that others are
 * seen through, and then the sprites. Which sprite has a pixel is found without the GPU. What is over the
 * text is a second pass.
 *
 * Then the text comes over the scene, and the gamma (namco22_mix.frag).
 */

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "Namco22RenderCore.h"
#include "OSD/Logger.h"

/* A polygon */
typedef struct shape
{
   const render_corner_t *corner;
   const float *base;
   int corners;
} shape_t;

/******************************************************************************
 Memory
******************************************************************************/

void namco22_render_upload(namco22_render_t *r, unsigned page, unsigned row, unsigned count, const void *data)
{
   if (r->rhi)
      r->rhi->bank_upload(page, 0, 0, row, RHI_BANK_WIDTH, count, (const uint16_t *)data);
   else
      namco22_gl_upload(&r->gl, page, row, count, (const uint16_t *)data);
}

/* In parts, as it has to go through a buffer */
void namco22_render_upload_all(namco22_render_t *r, unsigned page, unsigned row, unsigned count, const void *data)
{
   const UINT16 *from = (const UINT16 *)data;
   while (count)
   {
      const unsigned part = MIN(count, 256);
      namco22_render_upload(r, page, row, part, from);
      from  += part * RHI_BANK_WIDTH;
      row   += part;
      count -= part;
   }
}

/* The text is mostly that of the frame before */
void namco22_render_send_text(namco22_render_t *r, const UINT16 *text)
{
   const unsigned rows = ((unsigned)r->system->width * SCREEN_HEIGHT + RHI_BANK_WIDTH - 1) / RHI_BANK_WIDTH;
   unsigned row        = 0;

   while (row < rows)
   {
      const unsigned first = row;
      while (row < rows && memcmp(&r->sent_text[row * RHI_BANK_WIDTH], &text[row * RHI_BANK_WIDTH],
               RHI_BANK_WIDTH * sizeof(*text)))
         row++;
      if (row == first)
      {
         row++;
         continue;
      }
      memcpy(&r->sent_text[first * RHI_BANK_WIDTH], &text[first * RHI_BANK_WIDTH],
            (row - first) * RHI_BANK_WIDTH * sizeof(*text));
      namco22_render_upload(r, PAGE_FRAME, first, row - first, &text[first * RHI_BANK_WIDTH]);
   }
}

void namco22_render_send_tables(namco22_render_t *r, unsigned mix)
{
   tables_t *to = &r->tables;

   to->place[0] = (UINT16)r->left;
   to->place[1] = (UINT16)r->top;
   to->place[2] = (UINT16)r->width;
   to->place[3] = (UINT16)r->height;
   to->place[4] = (UINT16)r->extension;
   to->place[5] = (UINT16)r->last_row;
   to->place[6] = (UINT16)(mix | (r->rhi ? 0 : MIX_IS_UP));
   namco22_render_upload(r, PAGE_FRAME, ROW_TABLES, sizeof(*to) / (RHI_BANK_WIDTH * sizeof(UINT16)), to);
}

/******************************************************************************
 Polygons
******************************************************************************/

/* An end of a row: x, 1/z, and u, v and brightness over z */
typedef struct side
{
   double x;
   double values[4];
} side_t;

/* A row belongs to a polygon that begins in the middle of it, and not to one that ends there. With OpenGL it is the
 * other way round, as its first row is the last one: an edge there goes up by the least that a GPU knows. */
static INLINE double nudge(double y)
{
   const double off = y - floor(y) - 0.5;
   return off > -1.0 / 512.0 && off < 1.0 / 512.0 ? y - 1.0 / 256.0 : y;
}

/* Written once and from the start to the end: it is memory of the GPU */
static INLINE void put_corner(namco22_render_t *r, const common_t *c, double y, const side_t *left, const side_t *right, bool at_right)
{
   rhi_vertex_t *to   = r->next++;

   to->position[0]    = (float)(r->system->nudges ? nudge(y) : y);
   to->position[1]    = (float)left->x;
   to->position[2]    = (float)right->x;
   to->position[3]    = c->depth;
   to->normal[0]      = (float)left->values[0];
   to->normal[1]      = (float)left->values[1];
   to->normal[2]      = (float)left->values[2];
   to->tex_coord[0]   = (float)left->values[3];
   to->tex_coord[1]   = (float)right->values[0];
   to->fixed_shade    = (float)right->values[1];
   to->face_normal[0] = (float)right->values[2];
   to->face_normal[1] = (float)right->values[3];
   to->face_normal[2] = c->kind;
   to->colour[0]      = c->bits;
   to->colour[1]      = c->fog;
   to->colour[2]      = (UINT8)c->pen;
   to->colour[3]      = (UINT8)((c->pen >> 8 & 0x7F) | (at_right ? IS_RIGHT : 0));
   to->texture_np     = c->look;
}

/* What is between two rows. The ends are those of both. */
static void put_part(namco22_render_t *r, const common_t *c, double top, const side_t *top_left, const side_t *top_right,
      double bottom, const side_t *bottom_left, const side_t *bottom_right)
{
   put_corner(r, c, top, top_left, top_right, false);
   put_corner(r, c, top, top_left, top_right, true);
   put_corner(r, c, bottom, bottom_left, bottom_right, false);
   put_corner(r, c, bottom, bottom_left, bottom_right, false);
   put_corner(r, c, top, top_left, top_right, true);
   put_corner(r, c, bottom, bottom_left, bottom_right, true);
}

/* A corner with u, v and brightness that nothing is taken off of */
static void get_corner(const shape_t *q, int number, side_t *out)
{
   const render_corner_t *corner = &q->corner[number];
   int k;

   out->x         = corner->x;
   out->values[0] = corner->values[0];
   for (k = 1; k < 4; k++)
      out->values[k] = corner->values[k] + (double)q->base[k - 1] * corner->values[0];
}

/* Whether all corners go around it the same way, and what is at the others is what the first three say.
 * Then triangles are the same as the rows. */
static bool is_flat(const shape_t *q, const side_t *corners)
{
   const int count = q->corners;
   double ax, ay, bx, by, area;
   bool turns_left = false, turns_right = false;
   int i, k;

   for (i = 0; i < count; i++)
   {
      const render_corner_t *a = &q->corner[i];
      const render_corner_t *b = &q->corner[(i + 1) % count];
      const render_corner_t *c = &q->corner[(i + 2) % count];
      const double turn = ((double)b->x - a->x) * ((double)c->y - b->y) - ((double)b->y - a->y) * ((double)c->x - b->x);
      turns_left  |= turn > 0.0;
      turns_right |= turn < 0.0;
   }
   if (turns_left && turns_right)
      return false;
   if (count == 3)
      return true;

   ax   = corners[1].x - corners[0].x;
   ay   = (double)q->corner[1].y - q->corner[0].y;
   bx   = corners[2].x - corners[0].x;
   by   = (double)q->corner[2].y - q->corner[0].y;
   area = ax * by - ay * bx;
   if (area > -0.5 && area < 0.5)
      return false;
   for (i = 3; i < count; i++)
   {
      const double x = corners[i].x - corners[0].x;
      const double y = (double)q->corner[i].y - q->corner[0].y;
      const double s = (x * by - y * bx) / area;
      const double t = (y * ax - x * ay) / area;
      const double limit = corners[i].values[0] * (1.0 / 512.0);

      for (k = 0; k < 4; k++)
      {
         const double first = corners[0].values[k];
         const double off   = first + s * (corners[1].values[k] - first) + t * (corners[2].values[k] - first) - corners[i].values[k];
         /* a part of a texel, whose place is up to 4096 / z */
         const double most  = k ? limit : limit * (1.0 / 4096.0);
         if (off > most || off < -most)
            return false;
      }
   }
   return true;
}

/* The ends of the row at @y, of those edges that are there at @middle */
static bool find_ends(const shape_t *q, const side_t *corners, double middle, double top, double bottom, side_t ends[2][2])
{
   double rows[2];
   double least = 0.0, most = 0.0;
   int first = -1, last = -1;
   int i, k, row, end;

   rows[0] = top;
   rows[1] = bottom;
   for (i = 0; i < q->corners; i++)
   {
      const int n     = i + 1 == q->corners ? 0 : i + 1;
      const double ay = q->corner[i].y;
      const double by = q->corner[n].y;
      double x;

      if ((ay <= middle) == (by <= middle))
         continue;
      x = corners[i].x + (middle - ay) / (by - ay) * (corners[n].x - corners[i].x);
      if (first < 0 || x < least)
      {
         least = x;
         first = i;
      }
      if (last < 0 || x > most)
      {
         most = x;
         last = i;
      }
   }
   if (first < 0 || first == last)
      return false;
   for (end = 0; end < 2; end++)
   {
      const int from  = end ? last : first;
      const int to    = from + 1 == q->corners ? 0 : from + 1;
      const side_t *a = &corners[from];
      const side_t *b = &corners[to];

      for (row = 0; row < 2; row++)
      {
         const double t = (rows[row] - q->corner[from].y) / ((double)q->corner[to].y - q->corner[from].y);
         side_t *out    = &ends[row][end];

         out->x = a->x + t * (b->x - a->x);
         for (k = 0; k < 4; k++)
            out->values[k] = a->values[k] + t * (b->values[k] - a->values[k]);
      }
   }
   return true;
}

/* Rows between which the ends are straight: those of the corners, and where edges cross each other */
static int find_rows(const shape_t *q, double *rows, int most)
{
   int count = 0;
   int kept  = 0;
   int i, k;

   for (i = 0; i < q->corners; i++)
      rows[count++] = q->corner[i].y;
   for (i = 0; i < q->corners; i++)
      for (k = i + 2; k < q->corners && count < most; k++)
      {
         const render_corner_t *a = &q->corner[i];
         const render_corner_t *b = &q->corner[i + 1];
         const render_corner_t *c = &q->corner[k];
         const render_corner_t *d = &q->corner[k + 1 == q->corners ? 0 : k + 1];
         const double ux = (double)b->x - a->x, uy = (double)b->y - a->y;
         const double vx = (double)d->x - c->x, vy = (double)d->y - c->y;
         const double wx = (double)c->x - a->x, wy = (double)c->y - a->y;
         const double area = ux * vy - uy * vx;
         double s, t;

         if (d == a || area == 0.0)
            continue;
         s = (wx * vy - wy * vx) / area;
         t = (wx * uy - wy * ux) / area;
         if (s > 0.0 && s < 1.0 && t > 0.0 && t < 1.0)
            rows[count++] = a->y + s * uy;
      }
   for (i = 1; i < count; i++)
   {
      const double row = rows[i];
      for (k = i; k > 0 && rows[k - 1] > row; k--)
         rows[k] = rows[k - 1];
      rows[k] = row;
   }
   for (i = 0; i < count; i++)
      if (!kept || rows[i] > rows[kept - 1])
         rows[kept++] = rows[i];
   return kept;
}

void namco22_render_put_polygon(namco22_render_t *r, const common_t *c, const render_corner_t *corners, int count, const float *base)
{
   shape_t q;
   side_t sides[CORNERS];
   double rows[MOST_PARTS + 1];
   int i, row_count;

   q.corner  = corners;
   q.base    = base;
   q.corners = count;
   for (i = 0; i < count; i++)
      get_corner(&q, i, &sides[i]);
   if (is_flat(&q, sides))
   {
      for (i = 2; i < count; i++)
      {
         put_corner(r, c, corners[0].y, &sides[0], &sides[0], false);
         put_corner(r, c, corners[i - 1].y, &sides[i - 1], &sides[i - 1], false);
         put_corner(r, c, corners[i].y, &sides[i], &sides[i], false);
      }
      return;
   }
   row_count = find_rows(&q, rows, MOST_PARTS + 1);
   for (i = 1; i < row_count; i++)
   {
      side_t ends[2][2];

      if (find_ends(&q, sides, (rows[i - 1] + rows[i]) * 0.5, rows[i - 1], rows[i], ends))
         put_part(r, c, rows[i - 1], &ends[0][0], &ends[0][1], rows[i], &ends[1][0], &ends[1][1]);
   }
}

void namco22_render_put_rectangle(namco22_render_t *r, const common_t *c, int left, int top, int right, int bottom)
{
   side_t ends[2];

   memset(ends, 0, sizeof(ends));
   ends[0].x         = left;
   ends[1].x         = right;
   ends[0].values[0] = 1.0;
   ends[1].values[0] = 1.0;
   put_part(r, c, top, &ends[0], &ends[1], bottom, &ends[0], &ends[1]);
}

void namco22_render_set_look(UINT16 *to, UINT32 fog, UINT32 fade, UINT32 fade_factor, UINT32 factors, UINT32 alpha, UINT32 only)
{
   to[0] = (UINT16)fog;
   to[1] = (UINT16)(fog >> 16);
   to[2] = (UINT16)fade;
   to[3] = (UINT16)(fade >> 16 | fade_factor << 8);
   to[4] = (UINT16)factors;
   to[5] = (UINT16)(factors >> 16 | alpha << 8);
   to[6] = (UINT16)only;
}

bool namco22_render_has_room(namco22_render_t *r, int count)
{
   if (r->end - r->next >= count)
      return true;
   if (!r->full)
      ErrorLog("%s: more polygons in a frame than there is room for.", r->system->name);
   r->full = true;
   return false;
}

void namco22_render_put_background(namco22_render_t *r, unsigned bits)
{
   common_t c;

   if (!namco22_render_has_room(r, 6))
      return;
   memset(&c, 0, sizeof(c));
   c.bits = (UINT8)(IS_BACKGROUND | bits);
   c.fog  = 0xFF;
   r->background = (unsigned)(r->next - r->vertices);
   namco22_render_put_rectangle(r, &c, -r->extension, 0, r->system->width + r->extension, SCREEN_HEIGHT);
}

/******************************************************************************
 A Frame
******************************************************************************/

static void put_all(namco22_render_t *r)
{
   const rhi_vertex_t *start = r->vertices;
   unsigned over, part;

   r->background             = UINT_MAX;
   for (over = 0; over < 2; over++)
      for (part = 0; part < PARTS; part++)
      {
         r->first[over][part] = (unsigned)(r->next - start);
         r->system->put(r, over != 0, part);
         r->count[over][part] = (unsigned)(r->next - start) - r->first[over][part];
      }
}

static void set_view(namco22_render_t *r, bool blends)
{
   const float width = (float)(r->system->width + 2 * r->extension);
   rhi_view_t view;

   /* A column and a line of the board's screen, and the first of them */
   memset(&view, 0, sizeof(view));
   view.projection[RHI_NAMCO_COLUMN]       = 2.0f / width;
   view.projection[RHI_NAMCO_LINE]         = -2.0f / SCREEN_HEIGHT;
   view.projection[RHI_NAMCO_FIRST_COLUMN] = -1.0f + 2.0f * (float)r->extension / width;
   view.projection[RHI_NAMCO_FIRST_LINE]   = 1.0f;
   view.projection[RHI_NAMCO_WIDTH]     = (float)r->width;
   view.projection[RHI_NAMCO_HEIGHT]    = (float)r->height;
   view.projection[RHI_NAMCO_LEFT]      = (float)r->left;
   view.projection[RHI_NAMCO_TOP]       = (float)r->top;
   view.projection[RHI_NAMCO_EXTENSION] = (float)r->extension;
   view.projection[RHI_NAMCO_COLUMNS]   = (float)r->system->width;
   view.projection[RHI_NAMCO_TILE_ROWS] = (float)(r->tables.place[7] + 1);
   view.projection[RHI_NAMCO_LOOK]      = (float)r->system->look_words;
   view.projection[RHI_NAMCO_MIX]       = (float)(r->tables.place[6] & 0xFF);
   view.misc[0]       = blends ? 1.0f : 0.0f;
   view.misc[2]       = 1.0f;
   if (r->rhi)
      r->rhi->scene_view(&view, &r->viewport);
   else
      namco22_gl_view(&r->gl, &view, &r->viewport);
}

static void draw(namco22_render_t *r, uint32_t bits, unsigned first, unsigned count)
{
   if (r->rhi)
   {
      rhi_draw_t part;

      memset(&part, 0, sizeof(part));
      part.bits[0] = bits | RHI_BIT_NO_LOS;
      r->rhi->scene_draw(&part, RHI_ROM_VERTS + first, count);
   }
   else
      namco22_gl_draw(bits, first, count);
}

static void draw_scene(namco22_render_t *r)
{
   unsigned over, part;

   for (over = 0; over < 2; over++)
   {
      if (over && !(r->count[1][0] | r->count[1][1] | r->count[1][2] | r->count[1][3]))
         break;
      if (!over || !r->system->one_depth)
      {
         if (r->rhi)
            r->rhi->scene_pass();
         else
            namco22_gl_pass();
      }
      set_view(r, false);
      for (part = 0; part < PARTS; part++)
      {
         const unsigned first = r->first[over][part];
         const unsigned end   = first + r->count[over][part];
         const uint32_t bits  = part >= PART_SPRITES ? RHI_BIT_SPRITES : 0;

         if (first == end)
            continue;
         if (part == PART_POLYGONS && r->background < end)
         {
            if (r->background > first)
               draw(r, 0, first, r->background - first);
            draw(r, RHI_BIT_BACKGROUND, r->background, end - r->background);
            continue;
         }
         if (part == PART_POLYGONS || part == PART_SPRITES)
         {
            draw(r, bits, first, end - first);
            continue;
         }
         set_view(r, true);
         draw(r, bits | RHI_BIT_BLENDED, first, end - first);
         set_view(r, false);
         draw(r, bits | RHI_BIT_ONLY_ALPHA, first, end - first);
      }
   }
}

void namco22_render_draw_scene(namco22_render_t *r)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
   unsigned room, looks;
   rhi_vertex_t *vertices;
   bool there = true;

   if (!r->memory_sent)
   {
      r->system->send_memory(r);
      memset(r->sent_text, 0, SCREEN_PIXELS * sizeof(*r->sent_text));
      namco22_render_upload(r, PAGE_FRAME, 0, SCREEN_ROWS, r->sent_text);
      r->memory_sent = true;
   }
   room  = r->system->send_frame(r);
   room  = MIN(room, RHI_RAM_VERTS);
   looks = (r->look_count * r->system->look_words + RHI_BANK_WIDTH - 1) / RHI_BANK_WIDTH;

   vertices = r->rhi ? (rhi_vertex_t *)r->rhi->ram_map() : namco22_gl_map(&r->gl, room);
   if (!vertices)
      return;
   r->vertices = vertices;
   r->next     = vertices;
   r->end      = vertices + room;
   put_all(r);
   if (r->rhi)
      r->rhi->ram_unmap((unsigned)(r->next - vertices));
   else
      there = namco22_gl_unmap(&r->gl);
   if (looks)
      namco22_render_upload(r, PAGE_FRAME, ROW_LOOKS, looks, r->looks);
   if (!there)
      return;

   if (r->rhi)
   {
      r->rhi->main_clear(black);
      r->rhi->scene_begin();
      draw_scene(r);
      r->rhi->scene_end();
   }
   else
   {
      namco22_gl_begin(&r->gl);
      draw_scene(r);
      namco22_gl_end(&r->gl, r->target);
   }
}

/******************************************************************************
 The Renderer
******************************************************************************/

void namco22_render_attach_scene(namco22_render_t *r, const void *scene)
{
   r->scene       = scene;
   r->memory_sent = false;
}

static bool configure(void *object, unsigned x_offset, unsigned y_offset, unsigned x_res, unsigned y_res,
      unsigned total_x_res, unsigned total_y_res, unsigned target)
{
   namco22_render_t *r = (namco22_render_t *)object;

   r->target           = target;
   r->extension        = 0;
   r->left             = (int)x_offset;
   r->top              = (int)y_offset;
   r->width            = (int)x_res;
   r->height           = (int)y_res;
   r->last_row         = total_y_res - 1;
   r->viewport.x       = (int)x_offset;
   r->viewport.y       = (int)(total_y_res - y_offset - y_res);
   r->viewport.width   = (int)x_res;
   r->viewport.height  = (int)y_res;
   if (r->wide_screen && total_x_res > x_res)
   {
      /* In whole pixels of the board, which reach a bit out of the display */
      const unsigned columns = (unsigned)r->system->width;

      r->extension      = (int)(((total_x_res - x_res) * columns + 2 * x_res - 1) / (2 * x_res));
      r->viewport.width = (int)((x_res * (columns + 2 * (unsigned)r->extension) + columns / 2) / columns);
      r->viewport.x     = (int)x_offset - (r->viewport.width - (int)x_res) / 2;
   }
   return r->rhi || namco22_gl_resize(&r->gl, total_x_res, total_y_res);
}

static void set_render_target(void *object, unsigned target)
{
   ((namco22_render_t *)object)->target = target;
}

static void free_render(void *object)
{
   namco22_render_t *r = (namco22_render_t *)object;

   if (!r->rhi)
      namco22_gl_free(&r->gl);
   free(r->sent_text);
   free(r->looks);
   free(r);
}

bool namco22_render_create_for(render3d_t *render, const rhi_backend_t *rhi, bool wide_screen, const namco22_render_system_t *system)
{
   namco22_render_t *r;
   size_t words;

   if (rhi && !(rhi->caps() & RHI_CAP_NAMCO22))
      return false;
   words          = (system->looks * system->look_words + RHI_BANK_WIDTH - 1) / RHI_BANK_WIDTH * RHI_BANK_WIDTH;
   if (!(r = (namco22_render_t *)calloc(1, sizeof(*r))))
      return false;
   r->rhi         = rhi;
   r->system      = system;
   r->wide_screen = wide_screen;
   r->sent_text   = (UINT16 *)malloc(SCREEN_PIXELS * sizeof(*r->sent_text));
   r->looks       = (UINT16 *)calloc(words, sizeof(*r->looks));
   if (!r->sent_text || !r->looks || (!rhi && !namco22_gl_init(&r->gl, system->pages)))
   {
      free(r->looks);
      free(r->sent_text);
      free(r);
      return false;
   }
   render->real3d.object     = r;
   render->configure         = configure;
   render->set_render_target = set_render_target;
   render->free              = free_render;
   return true;
}
