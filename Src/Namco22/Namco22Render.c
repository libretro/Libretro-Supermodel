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
 * The board draws a polygon row by row: on each it goes along the edges, and then from the left end to the
 * right one. Triangles are the same if it is flat. One that is not is cut into parts that have an edge at the
 * left and one at the right, and the shader goes from one to the other (namco22.vert, namco22.frag).
 *
 * There is a depth buffer, which has where a polygon comes in the order: the nearest are drawn first, so
 * that pixels that are not seen are not calculated. After them come, from the farthest on, those that others are
 * seen through, and then the sprites. Which sprite has a pixel is found by Namco22Polygons.c. What is over
 * the text is a second pass.
 *
 * Then the text comes over the scene, and the gamma (namco22_mix.frag).
 */

#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "Namco22PolygonsCore.h"
#include "Namco22Render.h"
#include "Namco22RenderGL.h"
#include "OSD/Logger.h"

/* Where all is: see namco22_bank.inc */
#define PAGE_TILES     4
#define PAGE_FRAME     5
#define ROW_ATTRIBUTES 512
#define ROW_SPRITES    150
#define ROW_NUMBERS    300
#define ROW_PENS       450
#define ROW_LOOKS      482
#define ROW_TABLES     624
#define SCREEN_ROWS    150
#define LOOK           16
#define PLACES         8
#define TABLES         (2 * 256 * 6 + 3 * 256 + 16 + 2 + PLACES)

/* Bits of a vertex, as in namco22.frag */
#define IS_TEXTURED    1
#define IS_SHADED      2
#define IS_SUPER       4
#define IS_CUT         8
#define IS_SPRITE      16
#define IS_BACKGROUND  32
#define IS_LIT         64
#define IS_OVER_TEXT   128
#define IS_RIGHT       0x80          /* above the pen */

#define MOST_PARTS     (2 * MAX_CORNERS)    /* of a polygon */
#define MOST_VERTICES  (6 * MOST_PARTS)
#define VERTICES       24            /* for each there is room for so many, which few need */
#define MOST_LOOKS     (MAX_QUADS + MAX_SPRITES + 1)

/* What can be drawn at once */
enum
{
   PART_POLYGONS = 0,
   PART_TRANSLUCENT,
   PART_SPRITES,
   PART_TRANSLUCENT_SPRITES,
   PARTS
};

typedef struct tables
{
   UINT16 text[2][256][6];
   UINT16 gamma[3][256];
   UINT16 light[16];
   UINT16 background[2];
   UINT16 place[PLACES];
   UINT16 unused[2 * RHI_BANK_WIDTH - TABLES];
} tables_t;

typedef struct namco22_render
{
   const rhi_backend_t *rhi;         /* NULL for OpenGL */
   namco22_gl_t gl;
   namco22_scene_t scene;
   bool super;
   bool wide_screen;
   bool memory_sent;
   unsigned target;
   int extension;                    /* pixels of the board that are seen at each side of its own */
   rhi_rect_t viewport;              /* y up */
   int left, top, width, height;     /* the screen in it, y down */
   unsigned last_row;
   unsigned first[2][PARTS];         /* vertices, by whether they are over the text */
   unsigned count[2][PARTS];
   rhi_vertex_t *next, *end;
   bool full;
   UINT16 *sent_text;                /* what the GPU has */
   tables_t tables;
   UINT16 looks[(MOST_LOOKS * LOOK + RHI_BANK_WIDTH - 1) / RHI_BANK_WIDTH * RHI_BANK_WIDTH];
} namco22_render_t;

/******************************************************************************
 Memory
******************************************************************************/

static void upload(namco22_render_t *r, unsigned page, unsigned row, unsigned count, const void *data)
{
   if (r->rhi)
      r->rhi->bank_upload(page, 0, 0, row, RHI_BANK_WIDTH, count, (const uint16_t *)data);
   else
      namco22_gl_upload(&r->gl, page, row, count, (const uint16_t *)data);
}

/* In parts, as it has to go through a buffer */
static void upload_all(namco22_render_t *r, unsigned page, unsigned row, unsigned count, const void *data)
{
   const UINT16 *from = (const UINT16 *)data;
   while (count)
   {
      const unsigned part = MIN(count, 256);
      upload(r, page, row, part, from);
      from  += part * RHI_BANK_WIDTH;
      row   += part;
      count -= part;
   }
}

static void send_memory(namco22_render_t *r)
{
   const namco22_polygons_memory_t *memory = &r->scene.polygons->memory;
   unsigned page;

   for (page = 0; page < PAGE_TILES; page++)
      upload_all(r, page, 0, RHI_BANK_HEIGHT, &memory->texels[page * RHI_BANK_WIDTH * RHI_BANK_HEIGHT * 2]);
   upload_all(r, PAGE_TILES, 0, 0x100000 / RHI_BANK_WIDTH, memory->tiles);
   upload_all(r, PAGE_TILES, ROW_ATTRIBUTES, 0x40000 / RHI_BANK_WIDTH, memory->tile_attributes);
   memset(r->sent_text, 0, NAMCO22_PIXELS * sizeof(*r->sent_text));
   upload(r, PAGE_FRAME, 0, SCREEN_ROWS, r->sent_text);
}

/* The text is mostly that of the frame before */
static void send_text(namco22_render_t *r, const UINT16 *text)
{
   unsigned row = 0;

   while (row < SCREEN_ROWS)
   {
      const unsigned first = row;
      while (row < SCREEN_ROWS && memcmp(&r->sent_text[row * RHI_BANK_WIDTH], &text[row * RHI_BANK_WIDTH],
               RHI_BANK_WIDTH * sizeof(*text)))
         row++;
      if (row == first)
      {
         row++;
         continue;
      }
      memcpy(&r->sent_text[first * RHI_BANK_WIDTH], &text[first * RHI_BANK_WIDTH],
            (row - first) * RHI_BANK_WIDTH * sizeof(*text));
      upload(r, PAGE_FRAME, first, row - first, &text[first * RHI_BANK_WIDTH]);
   }
}

static void send_tables(namco22_render_t *r)
{
   namco22_tables_t from;
   tables_t *to = &r->tables;

   namco22_video_get_tables(r->scene.video, r->super, &from);
   memcpy(to->text[0], from.over, sizeof(from.over));
   memcpy(to->text[1], from.under, sizeof(from.under));
   memcpy(to->gamma, from.gamma, sizeof(from.gamma));
   memcpy(to->light, from.light, sizeof(from.light));
   to->background[0] = (UINT16)from.background;
   to->background[1] = (UINT16)(from.background >> 16);
   to->place[0]      = (UINT16)r->left;
   to->place[1]      = (UINT16)r->top;
   to->place[2]      = (UINT16)r->width;
   to->place[3]      = (UINT16)r->height;
   to->place[4]      = (UINT16)r->extension;
   to->place[5]      = (UINT16)r->last_row;
   to->place[6]      = !r->rhi;
   upload(r, PAGE_FRAME, ROW_TABLES, sizeof(*to) / (RHI_BANK_WIDTH * sizeof(UINT16)), to);
}

/******************************************************************************
 Polygons
******************************************************************************/

/* What the vertices of one have in common */
typedef struct common
{
   float depth, kind, look;
   UINT8 bits, fog;
   UINT32 pen;
} common_t;

/* An end of a row: x, 1/z, and u, v and brightness over z */
typedef struct side
{
   double x;
   double values[4];
} side_t;

/* Written once and from the start to the end: it is memory of the GPU */
static INLINE void put_corner(namco22_render_t *r, const common_t *c, double y, const side_t *left, const side_t *right, bool at_right)
{
   rhi_vertex_t *to   = r->next++;

   to->position[0]    = (float)y;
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
static void get_corner(const polygon_t *q, int number, side_t *out)
{
   const corner_t *corner = &q->corner[number];
   int k;

   out->x         = corner->x;
   out->values[0] = corner->values[0];
   for (k = 1; k < 4; k++)
      out->values[k] = corner->values[k] + (double)q->base[k - 1] * corner->values[0];
}

/* Whether all corners go around it the same way, and what is at the others is what the first three say.
 * Then triangles are the same as the rows. */
static bool is_flat(const polygon_t *q, const side_t *corners)
{
   const int count = q->corners;
   double ax, ay, bx, by, area;
   bool turns_left = false, turns_right = false;
   int i, k;

   for (i = 0; i < count; i++)
   {
      const corner_t *a = &q->corner[i];
      const corner_t *b = &q->corner[(i + 1) % count];
      const corner_t *c = &q->corner[(i + 2) % count];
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
static bool find_ends(const polygon_t *q, const side_t *corners, double middle, double top, double bottom, side_t ends[2][2])
{
   const double rows[2] = { top, bottom };
   double least = 0.0, most = 0.0;
   int first = -1, last = -1;
   int i, k, row, end;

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
static int find_rows(const polygon_t *q, double *rows, int most)
{
   int count = 0;
   int kept  = 0;
   int i, k;

   for (i = 0; i < q->corners; i++)
      rows[count++] = q->corner[i].y;
   for (i = 0; i < q->corners; i++)
      for (k = i + 2; k < q->corners && count < most; k++)
      {
         const corner_t *a = &q->corner[i];
         const corner_t *b = &q->corner[i + 1];
         const corner_t *c = &q->corner[k];
         const corner_t *d = &q->corner[k + 1 == q->corners ? 0 : k + 1];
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

static void put_polygon(namco22_render_t *r, const common_t *c, const polygon_t *q)
{
   side_t corners[MAX_CORNERS];
   double rows[MOST_PARTS + 1];
   int count, i;

   for (i = 0; i < q->corners; i++)
      get_corner(q, i, &corners[i]);
   if (is_flat(q, corners))
   {
      for (i = 2; i < q->corners; i++)
      {
         put_corner(r, c, q->corner[0].y, &corners[0], &corners[0], false);
         put_corner(r, c, q->corner[i - 1].y, &corners[i - 1], &corners[i - 1], false);
         put_corner(r, c, q->corner[i].y, &corners[i], &corners[i], false);
      }
      return;
   }
   count = find_rows(q, rows, MOST_PARTS + 1);
   for (i = 1; i < count; i++)
   {
      side_t ends[2][2];

      if (find_ends(q, corners, (rows[i - 1] + rows[i]) * 0.5, rows[i - 1], rows[i], ends))
         put_part(r, c, rows[i - 1], &ends[0][0], &ends[0][1], rows[i], &ends[1][0], &ends[1][1]);
   }
}

static void put_rectangle(namco22_render_t *r, const common_t *c, int left, int top, int right, int bottom)
{
   side_t ends[2];

   memset(ends, 0, sizeof(ends));
   ends[0].x         = left;
   ends[1].x         = right;
   ends[0].values[0] = 1.0;
   ends[1].values[0] = 1.0;
   put_part(r, c, top, &ends[0], &ends[1], bottom, &ends[0], &ends[1]);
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

static void set_look(UINT16 *to, UINT32 fog, UINT32 fade, UINT32 fade_factor, UINT32 factors, UINT32 alpha, UINT32 only)
{
   to[0] = (UINT16)fog;
   to[1] = (UINT16)(fog >> 16);
   to[2] = (UINT16)fade;
   to[3] = (UINT16)(fade >> 16 | fade_factor << 8);
   to[4] = (UINT16)factors;
   to[5] = (UINT16)(factors >> 16 | alpha << 8);
   to[6] = (UINT16)only;
}

static bool has_room(namco22_render_t *r, int count)
{
   if (r->end - r->next >= count)
      return true;
   if (!r->full)
      ErrorLog("Namco System 22: more polygons in a frame than there is room for.");
   r->full = true;
   return false;
}

/* Only if it is one that others are seen through, or is not */
static void put_quad(namco22_render_t *r, const mix_t *mix, unsigned number, bool translucent)
{
   const namco22_polygons_t *p = r->scene.polygons;
   const UINT32 index          = p->order[number];
   const polygon_t *q          = &p->quads[index];
   UINT16 *words               = &r->looks[index * LOOK];
   common_t c;
   look_t look;

   namco22_polygons_get_look(p, q, mix, &look);
   if ((look.alpha != 0xFF) != translucent || !has_room(r, MOST_VERTICES))
      return;
   set_look(words, look.fog_rgb, look.fade_rgb, look.fade, look.polygon_fade, look.alpha, look.all_translucent ? 0x100 : look.alpha_pen);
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
   put_polygon(r, &c, q);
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
   const namco22_polygons_t *p = r->scene.polygons;
   const sprite_t *s           = &p->sprites[number];
   UINT16 *words               = &r->looks[(p->count + number) * LOOK];
   common_t c;

   if ((s->alpha != 0) != translucent || s->seen.left >= s->seen.right || !has_room(r, 6))
      return;
   set_look(words, mix->fog, mix->fade, (mix->flags & 2) || s->fades ? mix->fade_factor : 0xFF, 0xFFFFFF, 0xFFu - s->alpha,
         (s->colour & 0x7Fu) != mix->alpha_colour ? 0x100 : mix->alpha_pen);
   words[7] = (UINT16)(number + 1);
   c.bits   = (UINT8)(IS_SPRITE | IS_SUPER | (s->over_text ? IS_OVER_TEXT : 0));
   c.fog    = (UINT8)(!(s->colour & 0x80) && s->fog ? 0xFF - s->fog : 0xFF);
   c.pen    = 0;
   c.kind   = 0.0f;
   c.look   = (float)(p->count + number);
   c.depth  = get_sprite_depth(p, s->depth);
   put_rectangle(r, &c, s->seen.left, s->seen.top, s->seen.right, s->seen.bottom);
}

/******************************************************************************
 A Frame
******************************************************************************/

/* It is behind all, and so it is the last of the polygons that are drawn */
static void put_background(namco22_render_t *r)
{
   common_t c;

   if (!has_room(r, 6))
      return;
   memset(&c, 0, sizeof(c));
   c.bits = (UINT8)(IS_BACKGROUND | (r->super ? IS_SUPER : 0));
   c.fog  = 0xFF;
   put_rectangle(r, &c, -r->extension, 0, NAMCO22_WIDTH + r->extension, NAMCO22_HEIGHT);
}

static bool is_over_text(const polygon_t *q)
{
   return (q->mode & 7) == 1;
}

static void put_all(namco22_render_t *r, const rhi_vertex_t *start)
{
   const namco22_polygons_t *p = r->scene.polygons;
   unsigned over, i;
   mix_t mix;

   if (r->super)
      namco22_polygons_read_mix(p, &mix);
   for (over = 0; over < 2; over++)
   {
      unsigned part;

      for (part = 0; part < PARTS; part++)
      {
         const bool translucent = part == PART_TRANSLUCENT || part == PART_TRANSLUCENT_SPRITES;

         r->first[over][part] = (unsigned)(r->next - start);
         if (!r->super)
         {
            if (!over && part == PART_POLYGONS)
               for (i = p->count; i-- > 0; )
                  put_quad(r, NULL, i, false);
         }
         else if (part == PART_POLYGONS)
         {
            for (i = p->count; i-- > 0; )
               if (is_over_text(&p->quads[p->order[i]]) == (over != 0))
                  put_quad(r, &mix, i, false);
         }
         else if (part == PART_TRANSLUCENT)
         {
            if (mix.alpha != 0xFF)
               for (i = 0; i < p->count; i++)
                  if (is_over_text(&p->quads[p->order[i]]) == (over != 0))
                     put_quad(r, &mix, i, true);
         }
         else
            for (i = 0; i < p->sprite_count; i++)
               if (p->sprites[i].over_text == over)
                  put_sprite(r, &mix, i, translucent);
         if (!over && part == PART_POLYGONS)
            put_background(r);
         r->count[over][part] = (unsigned)(r->next - start) - r->first[over][part];
      }
   }
}

static void set_view(namco22_render_t *r, bool blends)
{
   const float width = (float)(NAMCO22_WIDTH + 2 * r->extension);
   rhi_view_t view;

   /* A column and a line of the board's screen, and the first of them */
   memset(&view, 0, sizeof(view));
   view.projection[0] = 2.0f / width;
   view.projection[1] = -2.0f / NAMCO22_HEIGHT;
   view.projection[2] = -1.0f + 2.0f * (float)r->extension / width;
   view.projection[3] = 1.0f;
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
      if (r->rhi)
         r->rhi->scene_pass();
      else
         namco22_gl_pass();
      set_view(r, false);
      for (part = 0; part < PARTS; part++)
      {
         const unsigned first = r->first[over][part];
         const unsigned count = r->count[over][part];

         if (!count)
            continue;
         if (part == PART_POLYGONS || part == PART_SPRITES)
         {
            draw(r, 0, first, count);
            continue;
         }
         set_view(r, true);
         draw(r, RHI_BIT_BLENDED, first, count);
         set_view(r, false);
         draw(r, RHI_BIT_ONLY_ALPHA, first, count);
      }
   }
}

void namco22_render_draw(void *object)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
   namco22_render_t *r         = (namco22_render_t *)object;
   const namco22_polygons_t *p = r->scene.polygons;
   const unsigned most         = p->count * VERTICES + MOST_VERTICES + (2 * p->sprite_count + 1) * 6;
   const unsigned room         = MIN(most, RHI_RAM_VERTS);
   const unsigned looks        = p->count + p->sprite_count;
   rhi_vertex_t *vertices;
   bool there                  = true;

   if (!r->memory_sent)
      send_memory(r);
   r->memory_sent = true;
   send_text(r, r->scene.video->text);
   upload(r, PAGE_FRAME, ROW_PENS, NAMCO22_PENS * 2 / RHI_BANK_WIDTH, r->scene.video->pens);
   if (p->sprite_count)
   {
      upload(r, PAGE_FRAME, ROW_SPRITES, SCREEN_ROWS, p->sprite_pens);
      upload(r, PAGE_FRAME, ROW_NUMBERS, SCREEN_ROWS, p->sprite_numbers);
   }
   send_tables(r);

   vertices = r->rhi ? (rhi_vertex_t *)r->rhi->ram_map() : namco22_gl_map(&r->gl, room);
   if (!vertices)
      return;
   r->next  = vertices;
   r->end   = vertices + room;
   put_all(r, vertices);
   if (r->rhi)
      r->rhi->ram_unmap((unsigned)(r->next - vertices));
   else
      there = namco22_gl_unmap(&r->gl);
   if (looks)
      upload(r, PAGE_FRAME, ROW_LOOKS, (looks * LOOK + RHI_BANK_WIDTH - 1) / RHI_BANK_WIDTH, r->looks);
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

void namco22_render_attach(void *object, const namco22_scene_t *scene, bool super)
{
   namco22_render_t *r = (namco22_render_t *)object;

   r->scene            = *scene;
   r->super            = super;
   r->memory_sent      = false;
   namco22_polygons_keep(scene->polygons, true, r->extension);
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
      r->extension      = (int)(((total_x_res - x_res) * NAMCO22_WIDTH + 2 * x_res - 1) / (2 * x_res));
      r->viewport.width = (int)((x_res * (NAMCO22_WIDTH + 2 * (unsigned)r->extension) + NAMCO22_WIDTH / 2) / NAMCO22_WIDTH);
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
   free(r);
}

bool namco22_render_create(render3d_t *render, const rhi_backend_t *rhi, bool wide_screen)
{
   namco22_render_t *r;

   if (rhi && !(rhi->caps() & RHI_CAP_NAMCO22))
      return false;
   if (!(r = (namco22_render_t *)calloc(1, sizeof(*r))))
      return false;
   r->rhi         = rhi;
   r->wide_screen = wide_screen;
   r->sent_text   = (UINT16 *)malloc(NAMCO22_PIXELS * sizeof(*r->sent_text));
   if (!r->sent_text || (!rhi && !namco22_gl_init(&r->gl)))
   {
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
