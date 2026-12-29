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
 * Model1Geometry.c
 *
 * The 3D of the Sega Model 1: see Model1Geometry.h.
 *
 * A display list has commands of 32-bit words, each with its lower half first:
 *
 *    0   nothing
 *    1   an object: where its colours, its polygons are, and how many
 *    41  the same, seen in front of the tilemaps where those are dark
 *    2   polygons as they are on the screen
 *    3   the viewport. What came before is drawn, the farthest polygons first.
 *    4   writes to the RAM with the colours of polygons
 *    5   to that with polygons
 *    6   and to that with materials
 *    7   the mode: whether polygons are shiny, and where their normals are from
 *    8   (unknown)
 *    9   the zoom
 *    A   where the light comes from
 *    B   the matrix
 *    C   the centre of the view
 *    F   the end
 *
 * An object is a strip. It begins with two points, and a polygon adds one or two to those
 * that it shares with that before it: 10 words with what it is, its normal and its points.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "Model1Geometry.h"
#include "OSD/Logger.h"

#define COLOUR_RAM_BASE   0x40000u
#define COLOUR_RAM_WORDS  0xC0000u    /* of 16 bits */
#define POLYGON_RAM_BASE  0x800000u
#define POLYGON_RAM_WORDS 0x400000u
#define SAVED_WORDS       0x40000u    /* of them, which is more than games use */
#define NUM_MATERIALS     256

#define MAX_POLYGONS      16384       /* in a frame. The board draws some 3000. */
#define MAX_BATCHES       512
#define MAX_STEPS         0x40000     /* polygons that the engine gets to in a frame */
#define MAX_COMMANDS      0x10000

/* Of a polygon */
#define FLAG_KIND         0x00000003u /* 0 ends the object, 2 is a triangle */
#define FLAG_TRIANGLE     2
#define FLAG_LINK_SHIFT   8           /* what the next one shares with it. 0 if it is not drawn. */
#define FLAG_DEPTH_SHIFT  10          /* what it is sorted by: enum depth */
#define FLAG_NEXT_COLOUR  0x00001000u
#define FLAG_CHECKERED    0x00002000u /* only every other pixel */
#define FLAG_TWO_SIDED    0x00004000u
#define FLAG_MATERIAL     17          /* 4 bits, */
#define FLAG_UPPER        0x00400000u /* and the upper half of them */
#define FLAG_EDGES        23          /* 8 bits: the points that the normal is from */

enum depth
{
   DEPTH_SAME = 0,                    /* as that before it */
   DEPTH_NEAREST,                     /* of its points */
   DEPTH_FARTHEST,
   DEPTH_FRONT
};

/* Of a colour word */
#define COLOUR_BLINKS     0x0400      /* bits 10 and 11 */
#define COLOUR_MODE       0x0C00

#define CONTROL_FLIP      0x04        /* the lists take turns */
#define CONTROL_SELECT    0x08        /* which it is if not */
#define CONTROL_LIST      0x40
#define CONTROL_RUN       0x1F

typedef struct point
{
   float x, y, z;
   float column, line;                /* where it is on the screen */
} point_t;

typedef struct material
{
   UINT8 diffuse, ambient, specular, power;
} material_t;

/* A polygon on the screen */
typedef struct polygon
{
   float x[4], y[4];
   float depth;                       /* it is sorted by that */
   UINT16 colour;
   UINT8 checkered;
   UINT8 line;                        /* all of it is a line from the first corner to this one, if it is not 0 */
} polygon_t;

/* Those that share a viewport */
typedef struct batch
{
   int left, top, right, bottom;      /* all inside */
   unsigned first, count;             /* in the order of the layer */
} batch_t;

/* Some that are on the screen, in the order in which they are drawn */
typedef struct layer
{
   unsigned num_polygons;
   unsigned num_batches;
   unsigned first;                    /* of those that are not in a batch yet */
   UINT16 order[MAX_POLYGONS];
   batch_t batches[MAX_BATCHES];
} layer_t;

typedef struct view
{
   float matrix[12];
   float light[3];
   float zoom[2], centre[2];
   int origin[2];
   int left, top, right, bottom;
   material_t materials[NUM_MATERIALS];
   bool shiny;
   bool finds_normals;
} view_t;

struct model1_geometry
{
   model1_memory_t memory;
   const UINT16 *list;
   UINT16 control[2];
   bool ran;
   bool full;
   bool built;
   int extension;
   unsigned num_polygons, num_vertices;
   unsigned steps;                    /* polygons that may still be got to */
   UINT32 frame;
   view_t view;
   /* What a coordinate over the distance is at the sides of the viewport. No part of the state: it
    * goes by the extension as well. */
   float lowest, highest, leftmost, rightmost;

   polygon_t polygons[MAX_POLYGONS];
   layer_t layers[MODEL1_LAYERS];
   model2_vertex_t vertices[MAX_POLYGONS * 2 * 4];
   UINT32 keys[2][MAX_POLYGONS];
   UINT16 sorted[MAX_POLYGONS];
   UINT32 colours[MODEL1_COLOURS];
   UINT8 covered[MODEL1_HEIGHT][MODEL1_WIDTH];
   UINT16 colour_ram[COLOUR_RAM_WORDS];
   UINT32 polygon_ram[POLYGON_RAM_WORDS];
};

static INLINE float as_float(UINT32 word)
{
   union
   {
      UINT32 word;
      float number;
   } both;

   both.word = word;
   return both.number;
}

static INLINE bool is_minus(float number)
{
   union
   {
      UINT32 word;
      float number;
   } both;

   both.number = number;
   return (both.word >> 31) != 0;
}

/******************************************************************************
 Memory
******************************************************************************/

static INLINE UINT32 list_word(const model1_geometry_t *g, UINT32 at)
{
   return g->list[at & (MODEL1_LIST_WORDS - 1)] | ((UINT32)g->list[(at + 1) & (MODEL1_LIST_WORDS - 1)] << 16);
}

static INLINE int list_short(const model1_geometry_t *g, UINT32 at)
{
   return (INT16)g->list[at & (MODEL1_LIST_WORDS - 1)];
}

static INLINE float list_float(const model1_geometry_t *g, UINT32 at)
{
   return as_float(list_word(g, at));
}

/* The words that an upload has. There can't be more than fit in the list. */
static UINT32 list_length(UINT32 count)
{
   return MIN(count, MODEL1_LIST_WORDS / 2);
}

static UINT16 read_colour(const model1_geometry_t *g, UINT32 address)
{
   address -= COLOUR_RAM_BASE;
   return address < COLOUR_RAM_WORDS ? g->colour_ram[address] : 0;
}

/* The commands that write to memory. Gives where the next one is. */
static UINT32 write_colours(model1_geometry_t *g, UINT32 at)
{
   const UINT32 address = list_word(g, at + 2) - COLOUR_RAM_BASE;
   const UINT32 count   = list_length(list_word(g, at + 4) + 1);
   UINT32 i;

   for (i = 0; i < count; i++)
      if (address + i < COLOUR_RAM_WORDS)
         g->colour_ram[address + i] = (UINT16)list_short(g, at + 6 + 2 * i);
   return at + 6 + 2 * count;
}

static UINT32 write_polygons(model1_geometry_t *g, UINT32 at)
{
   const UINT32 address = list_word(g, at + 2) - POLYGON_RAM_BASE;
   const UINT32 count   = list_length(list_word(g, at + 4));
   UINT32 i;

   for (i = 0; i < count; i++)
      if (address + i < POLYGON_RAM_WORDS)
         g->polygon_ram[address + i] = list_word(g, at + 6 + 2 * i);
   return at + 6 + 2 * count;
}

static UINT32 write_materials(model1_geometry_t *g, UINT32 at)
{
   const UINT32 address = list_word(g, at + 2);
   const UINT32 count   = list_length(list_word(g, at + 4));
   UINT32 i;

   for (i = 0; i < count; i++)
   {
      const UINT32 data    = list_word(g, at + 6 + 2 * i);
      material_t *material = &g->view.materials[(address + i) & (NUM_MATERIALS - 1)];

      material->diffuse    = (UINT8)data;
      material->ambient    = (UINT8)(data >> 8);
      material->specular   = (UINT8)(data >> 16);
      material->power      = (UINT8)(data >> 24);
   }
   return at + 6 + 2 * count;
}

/******************************************************************************
 The view
******************************************************************************/

/* The last column and line are inside, so that the sides are where those end */
static void find_sides(model1_geometry_t *g)
{
   view_t *v         = &g->view;
   const float left  = g->extension && v->left <= 0 ? (float)v->left - (float)g->extension : (float)v->left;
   const float right = g->extension && v->right >= MODEL1_WIDTH - 1 ? (float)v->right + (float)g->extension : (float)v->right;

   g->leftmost       = (left - (float)v->origin[0] - v->centre[0]) / v->zoom[0];
   g->rightmost      = (right + 1 - (float)v->origin[0] - v->centre[0]) / v->zoom[0];
   g->highest        = ((float)(v->origin[1] - v->top) - v->centre[1]) / v->zoom[1];
   g->lowest         = ((float)(v->origin[1] - (v->bottom + 1)) - v->centre[1]) / v->zoom[1];
}

static INLINE void project(const view_t *v, point_t *p)
{
   p->column = (float)v->origin[0] + (p->x / p->z * v->zoom[0] + v->centre[0]);
   p->line   = (float)v->origin[1] - (p->y / p->z * v->zoom[1] + v->centre[1]);
}

static void read_point(const view_t *v, const UINT32 *memory, UINT32 at, point_t *p)
{
   const float *m = v->matrix;
   const float x  = as_float(memory[at & (MODEL1_ROM_WORDS - 1)]);
   const float y  = as_float(memory[(at + 1) & (MODEL1_ROM_WORDS - 1)]);
   const float z  = as_float(memory[(at + 2) & (MODEL1_ROM_WORDS - 1)]);

   p->x           = m[0] * x + m[3] * y + m[6] * z + m[9] + 0.0f;   /* never minus 0 */
   p->y           = m[1] * x + m[4] * y + m[7] * z + m[10] + 0.0f;
   p->z           = m[2] * x + m[5] * y + m[8] * z + m[11] + 0.0f;
   p->column      = 0.0f;
   p->line        = 0.0f;
   if (p->z > 0.0f)
      project(v, p);
}

/******************************************************************************
 Polygons
******************************************************************************/

/* The same on all processors, with what is far off as the x86 has it */
static INLINE INT32 to_pixel(float number)
{
   return number > -2147483648.0f && number < 2147483648.0f ? (INT32)number : (INT32)(-2147483647 - 1);
}

/* A polygon with only two places on the screen is a line. Gives the corner at its other
 * end, or 0 if it is none. */
static unsigned find_line(const polygon_t *polygon)
{
   const INT32 x = to_pixel(polygon->x[0]);
   const INT32 y = to_pixel(polygon->y[0]);
   unsigned other = 0;
   unsigned i;

   for (i = 1; i < 4; i++)
   {
      const INT32 at_x = to_pixel(polygon->x[i]);
      const INT32 at_y = to_pixel(polygon->y[i]);

      if (at_x == x && at_y == y)
         continue;
      if (!other)
         other = i;
      else if (at_x != to_pixel(polygon->x[other]) || at_y != to_pixel(polygon->y[other]))
         return 0;
   }
   return other;
}

/* What a polygon is drawn with */
typedef struct surface
{
   float depth;
   UINT16 colour;
   UINT8 checkered;
   enum model1_layer layer;
} surface_t;

static void add_polygon(model1_geometry_t *g, const surface_t *surface, const point_t *const *corners)
{
   layer_t *layer = &g->layers[surface->layer];
   polygon_t *polygon;
   int i;

   if (g->num_polygons >= MAX_POLYGONS)
   {
      g->full = true;
      return;
   }
   polygon            = &g->polygons[g->num_polygons];
   for (i = 0; i < 4; i++)
   {
      polygon->x[i]   = corners[i]->column;
      polygon->y[i]   = corners[i]->line;
   }
   polygon->depth     = surface->depth;
   polygon->colour    = surface->colour;
   polygon->checkered = surface->checkered;
   polygon->line      = (UINT8)find_line(polygon);
   layer->order[layer->num_polygons++] = (UINT16)g->num_polygons++;
}

/* The sides of the viewport, in the order in which polygons are cut at them */
enum side
{
   SIDE_TOP = 0,
   SIDE_BOTTOM,
   SIDE_LEFT,
   SIDE_RIGHT,
   NUM_SIDES
};

static INLINE float side_of(const model1_geometry_t *g, int side)
{
   return side == SIDE_TOP ? g->highest : side == SIDE_BOTTOM ? g->lowest : side == SIDE_LEFT ? g->leftmost : g->rightmost;
}

static INLINE bool is_outside(const point_t *p, int side, float limit)
{
   switch (side)
   {
      case SIDE_TOP:
         return p->y > p->z * limit;
      case SIDE_BOTTOM:
         return p->y < p->z * limit;
      case SIDE_LEFT:
         return p->x < p->z * limit;
      default:
         return p->x > p->z * limit;
   }
}

/* Where the line between two points goes through the side */
static void cut_line(const model1_geometry_t *g, int side, const point_t *a, const point_t *b, point_t *to)
{
   const float limit = side_of(g, side);
   const float a_at  = side <= SIDE_BOTTOM ? a->y : a->x;
   const float b_at  = side <= SIDE_BOTTOM ? b->y : b->x;
   const float t     = (b->z * limit - b_at) / ((b->z - a->z) * limit - (b_at - a_at));

   to->x             = a->x * t + b->x * (1 - t);
   to->y             = a->y * t + b->y * (1 - t);
   to->z             = a->z * t + b->z * (1 - t);
   project(&g->view, to);
}

static void cut_polygon(model1_geometry_t *g, const surface_t *surface, const point_t *const *corners, int side)
{
   const point_t *from[4], *part[4];
   point_t cuts[4];
   bool outside[4];
   unsigned out = 0;
   int first, i;

   for (; side < NUM_SIDES; side++)
   {
      const float limit = side_of(g, side);

      for (i = 0, out = 0; i < 4; i++)
      {
         outside[i]     = is_outside(corners[i], side, limit);
         out           += outside[i];
      }
      if (out == 4)
         return;
      if (out)
         break;
   }
   if (!out)
   {
      add_polygon(g, surface, corners);
      return;
   }

   /* The first corner outside with that before it inside becomes number 0 */
   for (first = 0; first < 3 && !(outside[first] && !outside[(first - 1) & 3]); first++);
   for (i = 0; i < 4; i++)
      from[i] = corners[(first + i) & 3];
   if (outside[(first + 1) & 3])
   {
      const int last = outside[(first + 2) & 3] ? 2 : 1;   /* a triangle or a quad is left */

      cut_line(g, side, from[last], from[last + 1], &cuts[0]);
      cut_line(g, side, from[3], from[0], &cuts[1]);
      part[0] = &cuts[0];
      part[1] = from[last + 1];
      part[2] = last == 2 ? &cuts[1] : from[3];
      part[3] = &cuts[1];
      cut_polygon(g, surface, part, side + 1);
      return;
   }
   cut_line(g, side, from[0], from[1], &cuts[0]);
   part[0]    = &cuts[0];
   part[1]    = from[1];
   if (outside[(first + 2) & 3])      /* two opposite corners: two triangles are left */
   {
      cut_line(g, side, from[1], from[2], &cuts[1]);
      part[2] = &cuts[1];
      part[3] = &cuts[1];
      cut_polygon(g, surface, part, side + 1);
      cut_line(g, side, from[2], from[3], &cuts[2]);
      cut_line(g, side, from[3], from[0], &cuts[3]);
      part[0] = &cuts[2];
      part[1] = from[3];
      part[2] = &cuts[3];
      part[3] = &cuts[3];
      cut_polygon(g, surface, part, side + 1);
      return;
   }
   /* five corners: a quad and a triangle */
   cut_line(g, side, from[3], from[0], &cuts[1]);
   part[2]    = from[2];
   part[3]    = from[3];
   cut_polygon(g, surface, part, side + 1);
   part[0]    = from[3];
   part[1]    = &cuts[1];
   part[2]    = &cuts[0];
   part[3]    = &cuts[0];
   cut_polygon(g, surface, part, side + 1);
}

/******************************************************************************
 Light and colour
******************************************************************************/

/* @luma: 0 to 63 */
static UINT16 find_colour(const model1_geometry_t *g, UINT32 word, unsigned luma)
{
   const UINT16 *tables = g->memory.colour_tables;
   const UINT32 colour  = g->memory.palette_ram[0x1000 | (word & 0x3FF)];
   UINT32 red           = colour & 31;
   UINT32 green         = (colour >> 5) & 31;
   UINT32 blue          = (colour >> 10) & 31;

   if ((word & COLOUR_MODE) == COLOUR_BLINKS && (g->frame & 1))
   {
      const UINT32 before = blue;

      blue              = red;
      red               = green;
      green             = before;
   }
   red                  = (tables[(red << 8) | luma] >> 3) & 31;
   green                = (tables[0x2000 | (green << 8) | luma] >> 3) & 31;
   blue                 = (tables[0x4000 | (blue << 8) | luma] >> 3) & 31;
   return (UINT16)(red | (green << 5) | (blue << 10));
}

/* The highlight, 0 to 255: how much the reflected light goes towards the viewer, to the power
 * of 1, 2, 4 or 8 */
static float find_highlight(const view_t *v, const material_t *material, const float *normal, float dot)
{
   const int power = material->power & 7;
   float shine;

   if (!v->shiny || !power || !material->specular)
      return 0.0f;
   shine           = 2.0f * dot * normal[2] - v->light[2];
   if (!(shine > 0.0f))
      return 0.0f;
   if (power >= 2)
      shine       *= shine;
   if (power >= 4)
      shine       *= shine;
   if (power >= 7)
      shine       *= shine;
   shine          *= (float)material->specular;
   return shine < 255.0f ? shine : 255.0f;
}

/* 0 to 255 */
static unsigned find_luma(const view_t *v, const material_t *material, const float *normal, bool is_front)
{
   const float dot  = normal[0] * v->light[0] + normal[1] * v->light[1] + normal[2] * v->light[2];
   const float seen = is_front ? dot : -dot;
   float diffuse    = seen * (float)material->diffuse;
   float total;

   if (!(diffuse > 0.0f))
      diffuse       = 0.0f;
   if (diffuse > 255.0f)
      diffuse       = 255.0f;
   total            = diffuse + (float)material->ambient;
   if (seen > 0.0f)
      total        += find_highlight(v, material, normal, dot);
   return total > 0.0f ? (unsigned)(total < 255.0f ? total : 255.0f) : 0;
}

/* From the points of the polygon, and not what is stored with it */
static void find_normal(const point_t *a, const point_t *b, const point_t *c, float *normal)
{
   const float ax = a->x - c->x, ay = a->y - c->y, az = a->z - c->z;
   const float bx = b->x - c->x, by = b->y - c->y, bz = b->z - c->z;
   float length;

   normal[0]      = ay * bz - az * by;
   normal[1]      = az * bx - ax * bz;
   normal[2]      = ax * by - ay * bx;
   length         = (float)sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
   if (length > 0.0f)
   {
      normal[0]  /= length;
      normal[1]  /= length;
      normal[2]  /= length;
   }
}

/******************************************************************************
 Objects
******************************************************************************/

static INLINE float nearest_of(const point_t *const *corners)
{
   float z = corners[0]->z;
   int i;

   for (i = 1; i < 4; i++)
      if (corners[i]->z < z)
         z = corners[i]->z;
   return z;
}

static INLINE float farthest_of(const point_t *const *corners)
{
   float z = corners[0]->z;
   int i;

   for (i = 1; i < 4; i++)
      if (corners[i]->z > z)
         z = corners[i]->z;
   return z;
}

/* The two points that the next polygon begins with. There are four in all, so that two
 * are always free. */
typedef struct strip
{
   point_t points[4];
   UINT8 first, second;               /* of those before, */
   UINT8 next, last;                  /* and of the polygon */
} strip_t;

static void start_strip(strip_t *s)
{
   s->first  = 0;
   s->second = 1;
   s->next   = 2;
   s->last   = 3;
}

static INLINE void go_on(strip_t *s, unsigned link)
{
   UINT8 swap;

   switch (link)
   {
      case 1:
         swap      = s->second;
         s->second = s->next;
         s->next   = swap;
         break;
      case 3:
         swap      = s->first;
         s->first  = s->last;
         s->last   = swap;
         break;
      default:
         swap      = s->first;
         s->first  = s->next;
         s->next   = swap;
         swap      = s->second;
         s->second = s->last;
         s->last   = swap;
         break;
   }
}

/* *@depth: that of the polygon before it, which may be one of another object */
static void draw_object(model1_geometry_t *g, UINT32 at, enum model1_layer layer, float *depth)
{
   const view_t *v      = &g->view;
   const float *m       = v->matrix;
   UINT32 colour_at     = list_word(g, at + 2);
   UINT32 address       = list_word(g, at + 4);
   UINT32 count         = list_word(g, at + 6);
   const UINT32 *memory = (address & 0x800000) ? g->polygon_ram : g->memory.polygon_rom;
   strip_t s;

   if (colour_at == 0xFFFFFFFF || count >= 0x1000000)
      return;
   if (!count)
      count             = 0xFFFFFFFF;
   start_strip(&s);
   read_point(v, memory, address, &s.points[0]);
   read_point(v, memory, address + 3, &s.points[1]);
   for (address += 6; count && !g->full && g->steps; address += 10, count--, g->steps--)
   {
      const UINT32 flags  = memory[address & (MODEL1_ROM_WORDS - 1)];
      const unsigned kind = flags & FLAG_KIND;
      const unsigned link = (flags >> FLAG_LINK_SHIFT) & 3;
      point_t *const p0   = &s.points[s.next];
      point_t *const p1   = &s.points[s.last];
      const point_t *corners[4];
      float normal[3];
      bool is_front;

      if (!kind)
         break;
      if (flags & FLAG_NEXT_COLOUR)
         colour_at++;
      read_point(v, memory, address + 4, p0);
      if (kind == FLAG_TRIANGLE)
         *p1 = *p0;
      else
         read_point(v, memory, address + 7, p1);
      if (!link)
      {
         go_on(&s, link);
         continue;
      }

      if (v->finds_normals)
      {
         const UINT32 edges = (flags >> FLAG_EDGES) & 0xFF;

         if (kind != FLAG_TRIANGLE && (edges == 0 || edges > 3))
         {
            normal[0] = 1.0f;
            normal[1] = 0.0f;
            normal[2] = 0.0f;
         }
         else
            find_normal(&s.points[s.first], &s.points[s.second], kind != FLAG_TRIANGLE && edges == 3 ? p1 : p0, normal);
      }
      else
      {
         const float x = as_float(memory[(address + 1) & (MODEL1_ROM_WORDS - 1)]);
         const float y = as_float(memory[(address + 2) & (MODEL1_ROM_WORDS - 1)]);
         const float z = as_float(memory[(address + 3) & (MODEL1_ROM_WORDS - 1)]);

         normal[0]   = x * m[0] + y * m[3] + z * m[6];
         normal[1]   = x * m[1] + y * m[4] + z * m[7];
         normal[2]   = x * m[2] + y * m[5] + z * m[8];
      }

      /* The normal tells which side is seen, and not how it turns out on the screen */
      is_front = !is_minus(p0->x * normal[0] + p0->y * normal[1] + p0->z * normal[2]);
      if (is_front || (flags & FLAG_TWO_SIDED))
      {
         const unsigned material = ((flags >> FLAG_MATERIAL) & 15) | ((flags & FLAG_UPPER) ? 0x80 : 0);
         const UINT32 word       = read_colour(g, colour_at);
         surface_t surface;
         unsigned luma;

         corners[0] = &s.points[s.second];
         corners[1] = &s.points[s.first];
         corners[2] = p0;
         corners[3] = p1;
         switch ((flags >> FLAG_DEPTH_SHIFT) & 3)
         {
            case DEPTH_SAME:
               surface.depth = *depth;
               break;
            case DEPTH_NEAREST:
               surface.depth = *depth = nearest_of(corners);
               break;
            case DEPTH_FARTHEST:
               surface.depth = *depth = farthest_of(corners);
               break;
            default:
               surface.depth = 0.0f;
               break;
         }
         luma              = (word & COLOUR_BLINKS) ? 63 : find_luma(v, &v->materials[material], normal, is_front) >> 2;
         surface.colour    = find_colour(g, word, luma);
         surface.checkered = (flags & FLAG_CHECKERED) != 0;
         surface.layer     = layer;
         cut_polygon(g, &surface, corners, 0);
      }
      go_on(&s, link);
   }
}

static void read_direct_point(const model1_geometry_t *g, UINT32 at, point_t *p)
{
   p->x      = list_float(g, at);
   p->y      = list_float(g, at + 2);
   p->z      = list_float(g, at + 4);
   p->column = (float)g->view.origin[0] + p->x;
   p->line   = (float)g->view.origin[1] - p->y;
}

/* A polygon that is on the screen already. It is not cut, but nothing is drawn outside of the
 * viewport. */
static void add_direct(model1_geometry_t *g, UINT32 flags, UINT32 colour_at, UINT32 luma, float depth, const point_t *const *corners)
{
   const UINT32 word = read_colour(g, colour_at) & ~(UINT32)COLOUR_MODE;
   surface_t surface;

   surface.depth     = depth;
   surface.checkered = (flags & FLAG_CHECKERED) != 0;
   surface.layer     = MODEL1_BELOW;
   if (surface.checkered && !(word & 0x3FF))
   {
      /* This colour is the backdrop's: something fades away */
      const UINT16 backdrop = g->memory.palette_ram[0];

      surface.colour = (UINT16)(backdrop ^ 0x8000);
   }
   else
      surface.colour = find_colour(g, word, MIN(luma >> 2, 63));
   if (surface.checkered)
   {
      const INT32 x  = to_pixel(corners[0]->column);
      const INT32 y  = to_pixel(corners[0]->line);
      int i;

      /* Wing War has one that is all in a place, and not seen */
      for (i = 1; i < 4 && to_pixel(corners[i]->column) == x && to_pixel(corners[i]->line) == y; i++);
      if (i == 4)
         return;
   }
   add_polygon(g, &surface, corners);
}

/* Gives where the next command is */
static UINT32 draw_direct(model1_geometry_t *g, UINT32 at)
{
   UINT32 colour_at = list_word(g, at + 2);
   strip_t s;

   start_strip(&s);
   read_direct_point(g, at + 6, &s.points[0]);
   read_direct_point(g, at + 14, &s.points[1]);
   for (at += 18; g->steps; g->steps--)
   {
      const UINT32 flags  = list_word(g, at + 2);
      const UINT32 luma   = (list_word(g, at + 4) >> 24) * 2;
      const unsigned kind = flags & FLAG_KIND;
      const unsigned link = (flags >> FLAG_LINK_SHIFT) & 3;
      point_t *const p0   = &s.points[s.next];
      point_t *const p1   = &s.points[s.last];
      float depth;

      if (!kind)
         break;
      if (flags & FLAG_NEXT_COLOUR)
         colour_at++;
      read_direct_point(g, at + 8, p0);
      if (kind == FLAG_TRIANGLE)
      {
         *p1              = *p0;
         depth            = p0->z;
         at              += 12;
      }
      else
      {
         read_direct_point(g, at + 16, p1);
         depth            = list_float(g, at + 14);
         at              += 20;
      }
      if (link)
      {
         const point_t *corners[4];

         corners[0]       = &s.points[s.second];
         corners[1]       = &s.points[s.first];
         corners[2]       = p0;
         corners[3]       = p1;
         add_direct(g, flags, colour_at, luma, depth, corners);
      }
      go_on(&s, link);
   }
   return at + 4;
}

static UINT32 skip_direct(const model1_geometry_t *g, UINT32 at)
{
   UINT32 left = MODEL1_LIST_WORDS;
   UINT32 kind;

   for (at += 18; left && (kind = list_word(g, at + 2) & FLAG_KIND) != 0; left--)
      at      += kind == FLAG_TRIANGLE ? 12 : 20;
   return at + 4;
}

/******************************************************************************
 The order
******************************************************************************/

/* So that what is farther has a lower key: a float with its sign turned around counts up as
 * a number of 32 bits */
static INLINE UINT32 depth_key(float depth)
{
   union
   {
      UINT32 word;
      float number;
   } both;

   both.number = depth + 0.0f;        /* minus 0 is the same as 0 */
   return (both.word >> 31) ? both.word : ~both.word & 0x7FFFFFFF;
}

/* Those with the same depth stay in the order in which they came */
static void sort_polygons(model1_geometry_t *g, UINT16 *order, unsigned count)
{
   UINT32 *from_keys = g->keys[0], *to_keys = g->keys[1];
   UINT16 *from      = order, *to = g->sorted;
   unsigned counts[3][2048];
   unsigned i, pass;

   memset(counts, 0, sizeof(counts));
   for (i = 0; i < count; i++)
   {
      const UINT32 key = depth_key(g->polygons[order[i]].depth);

      from_keys[i]     = key;
      counts[0][key & 2047]++;
      counts[1][(key >> 11) & 2047]++;
      counts[2][key >> 22]++;
   }
   for (pass = 0; pass < 3; pass++)
   {
      const unsigned shift = pass * 11;
      unsigned sum         = 0;
      UINT32 *swap_keys;
      UINT16 *swap;

      if (counts[pass][(from_keys[0] >> shift) & 2047] == count)
         continue;
      for (i = 0; i < 2048; i++)
      {
         const unsigned here = counts[pass][i];

         counts[pass][i]     = sum;
         sum                += here;
      }
      for (i = 0; i < count; i++)
      {
         const unsigned place = counts[pass][(from_keys[i] >> shift) & 2047]++;

         to[place]            = from[i];
         to_keys[place]       = from_keys[i];
      }
      swap      = from;
      from      = to;
      to        = swap;
      swap_keys = from_keys;
      from_keys = to_keys;
      to_keys   = swap_keys;
   }
   if (from != order)
      memcpy(order, from, count * sizeof(*order));
}

/* What has come since the last time is drawn, in the viewport that there is */
static void end_batch(model1_geometry_t *g, layer_t *layer)
{
   const view_t *v = &g->view;
   batch_t *batch;

   if (layer->num_polygons == layer->first)
      return;
   if (layer->num_batches >= MAX_BATCHES)
   {
      layer->num_polygons = layer->first;
      return;
   }
   batch         = &layer->batches[layer->num_batches++];
   batch->left   = g->extension && v->left <= 0 ? -g->extension : MAX(v->left, 0);
   batch->right  = g->extension && v->right >= MODEL1_WIDTH - 1 ? MODEL1_WIDTH - 1 + g->extension : MIN(v->right, MODEL1_WIDTH - 1);
   batch->top    = MAX(v->top, 0);
   batch->bottom = MIN(v->bottom, MODEL1_HEIGHT - 1);
   batch->first  = layer->first;
   batch->count  = layer->num_polygons - layer->first;
   sort_polygons(g, &layer->order[batch->first], batch->count);
   layer->first  = layer->num_polygons;
}

/******************************************************************************
 The display list
******************************************************************************/

static bool is_running(const model1_geometry_t *g)
{
   return (g->control[1] & CONTROL_RUN) == CONTROL_RUN;
}

static void select_list(model1_geometry_t *g)
{
   if (!(g->control[0] & CONTROL_FLIP))
      g->control[0] = (UINT16)((g->control[0] & ~CONTROL_LIST) | ((g->control[0] & CONTROL_SELECT) ? CONTROL_LIST : 0));
   g->list          = g->memory.lists[(g->control[0] & CONTROL_LIST) ? 1 : 0];
}

static void set_viewport(model1_geometry_t *g, UINT32 at)
{
   view_t *v    = &g->view;

   v->origin[0] = list_short(g, at + 4);
   v->origin[1] = 383 - (list_short(g, at + 6) - 39);
   v->left      = list_short(g, at + 8);
   v->bottom    = 383 - (list_short(g, at + 10) - 39);
   v->right     = list_short(g, at + 12);
   v->top       = 383 - (list_short(g, at + 14) - 39);
   find_sides(g);
}

/* A command that is not one of those that draw. Gives where the next is, or the same if this is
 * the end. */
static UINT32 run_setting(model1_geometry_t *g, UINT32 command, UINT32 at)
{
   view_t *v = &g->view;
   int i;

   switch (command)
   {
      case 0x0:
         return at + 2;
      case 0x4:
         return write_colours(g, at);
      case 0x5:
         return write_polygons(g, at);
      case 0x6:
         return write_materials(g, at);
      case 0x7:
         v->shiny         = (list_word(g, at + 2) & 1) != 0;
         v->finds_normals = (list_word(g, at + 2) & 2) != 0;
         return at + 4;
      case 0x8:
         return at + 4;
      case 0x9:
         v->zoom[0]       = list_float(g, at + 2) * 4;
         v->zoom[1]       = list_float(g, at + 4) * 4;
         find_sides(g);
         return at + 6;
      case 0xA:
         for (i = 0; i < 3; i++)
            v->light[i]   = list_float(g, at + 2 + 2 * i);
         return at + 8;
      case 0xB:
         for (i = 0; i < 12; i++)
            v->matrix[i]  = list_float(g, at + 2 + 2 * i);
         return at + 26;
      case 0xC:
         v->centre[0]     = list_float(g, at + 2);
         v->centre[1]     = list_float(g, at + 4);
         find_sides(g);
         return at + 6;
      case 0xF:
         break;
      default:
         DebugLog("Model 1 geometry: no command %X at %04X\n", (unsigned)command, (unsigned)at & 0x7FFF);
         break;
   }
   return at;
}

void model1_geometry_run(model1_geometry_t *g, UINT32 frame)
{
   float depths[MODEL1_LAYERS];
   unsigned commands = MAX_COMMANDS;
   UINT32 at         = 0;
   int i;

   g->frame          = frame;
   g->ran            = true;
   g->built          = false;
   g->full           = false;
   g->num_polygons   = 0;
   g->steps          = MAX_STEPS;
   for (i = 0; i < MODEL1_LAYERS; i++)
   {
      g->layers[i].num_polygons = 0;
      g->layers[i].num_batches  = 0;
      g->layers[i].first        = 0;
      depths[i]                 = 0.0f;
   }
   if (!is_running(g))
      return;
   select_list(g);
   memset(g->view.matrix, 0, sizeof(g->view.matrix));
   g->view.matrix[0] = g->view.matrix[4] = g->view.matrix[8] = 1.0f;

   while (commands--)
   {
      const UINT32 command = list_word(g, at);
      const UINT32 before  = at;

      switch (command)
      {
         case 0x01:
         case 0x41:
            i   = command == 0x41 ? MODEL1_ABOVE : MODEL1_BELOW;
            draw_object(g, at, (enum model1_layer)i, &depths[i]);
            at += 8;
            break;
         case 0x02:
            at  = draw_direct(g, at);
            break;
         case 0x03:
            for (i = 0; i < MODEL1_LAYERS; i++)
               end_batch(g, &g->layers[i]);
            set_viewport(g, at);
            at += 16;
            break;
         default:
            at  = run_setting(g, command, at);
            break;
      }
      if (at == before)
         break;
   }
   for (i = 0; i < MODEL1_LAYERS; i++)
      end_batch(g, &g->layers[i]);
   if (g->full)
      DebugLog("Model 1 geometry: there are more polygons than %u.\n", MAX_POLYGONS);
}

void model1_geometry_show(model1_geometry_t *g, UINT32 frame)
{
   const view_t view    = g->view;
   const UINT16 control = g->control[0];
   const bool ran       = g->ran;

   model1_geometry_run(g, frame);
   g->view              = view;
   g->control[0]        = control;
   g->ran               = ran;
}

/* A list that was not drawn still writes to memory */
static void scan_list(model1_geometry_t *g)
{
   unsigned commands = MAX_COMMANDS;
   UINT32 at         = 0;

   select_list(g);
   while (commands--)
   {
      switch (list_word(g, at))
      {
         case 0x0:
            at += 2;
            break;
         case 0x1:
         case 0x41:
         case 0xA:
            at += 8;
            break;
         case 0x2:
            at  = skip_direct(g, at);
            break;
         case 0x3:
            at += 16;
            break;
         case 0x4:
            at  = write_colours(g, at);
            break;
         case 0x5:
            at  = write_polygons(g, at);
            break;
         case 0x6:
            at  = write_materials(g, at);
            break;
         case 0x7:
         case 0x8:
            at += 4;
            break;
         case 0x9:
         case 0xC:
            at += 6;
            break;
         case 0xB:
            at += 26;
            break;
         default:
            return;
      }
   }
}

void model1_geometry_vblank(model1_geometry_t *g, UINT32 frame)
{
   if (!g->ran && is_running(g))
      scan_list(g);
   g->ran            = false;
   if ((g->control[0] & CONTROL_FLIP) && (frame & 1))
      g->control[0] ^= CONTROL_LIST;
}

UINT16 model1_geometry_read(const model1_geometry_t *g, unsigned reg)
{
   return reg ? g->control[1] : (UINT16)(g->control[0] | 0x30);
}

void model1_geometry_write(model1_geometry_t *g, unsigned reg, UINT16 data, UINT16 mask)
{
   g->control[reg & 1] = (UINT16)((g->control[reg & 1] & ~mask) | (data & mask));
}

/******************************************************************************
 For the GPU
******************************************************************************/

#define GROWTH     0.5f               /* pixels */
#define MAX_GROWTH (1.5f * GROWTH)    /* of a corner */

/* As the vertices of the Model 2 have it */
static void set_vertices(model2_vertex_t *to, const polygon_t *polygon, const batch_t *batch)
{
   int i;

   memset(to, 0, 4 * sizeof(*to));
   for (i = 0; i < 4; i++, to++)
   {
      to->w        = 1.0f;
      to->clip[0]  = (float)batch->left;
      to->clip[1]  = (float)batch->top;
      to->clip[2]  = (float)batch->right;
      to->clip[3]  = (float)batch->bottom;
      to->header01 = polygon->checkered ? 0x8000 : 0;
      to->header23 = (UINT32)(polygon->colour & ~63u) << 16;
      to->luma_lod = (polygon->colour & 63u) << 2;
   }
}

static bool is_number(float number)
{
   return number > -1e30f && number < 1e30f;
}

/* A line is a pixel wide, from the middle of one to that of the other */
static model2_vertex_t *put_line(model2_vertex_t *to, const polygon_t *polygon, const batch_t *batch)
{
   const float ax     = polygon->x[0] + 0.5f, ay = polygon->y[0] + 0.5f;
   const float bx     = polygon->x[polygon->line] + 0.5f, by = polygon->y[polygon->line] + 0.5f;
   float dx           = bx - ax, dy = by - ay;
   const float length = (float)sqrt(dx * dx + dy * dy);

   if (!(length > 0.0f) || !is_number(length))
      return to;
   dx      = dx / length * 0.5f;
   dy      = dy / length * 0.5f;
   set_vertices(to, polygon, batch);
   to[0].x = ax - dx - dy;
   to[0].y = ay - dy + dx;
   to[1].x = ax - dx + dy;
   to[1].y = ay - dy - dx;
   to[2].x = bx + dx + dy;
   to[2].y = by + dy - dx;
   to[3].x = bx + dx - dy;
   to[3].y = by + dy + dx;
   return to + 4;
}

static INLINE bool is_same_place(const float *x, const float *y, unsigned a, unsigned b)
{
   return fabs(x[a] - x[b]) < 1e-4f && fabs(y[a] - y[b]) < 1e-4f;
}

/* Moves the corners to the outside, by as much as the sides */
static void grow(float *x, float *y, unsigned count)
{
   float area = 0.0f;
   float across[4][2], by[4][2];
   unsigned i;

   for (i = 0; i < count; i++)
   {
      const unsigned next = i + 1 < count ? i + 1 : 0;

      area               += x[i] * y[next] - x[next] * y[i];
   }
   if (!(fabs(area) > 1e-6f))
      return;
   for (i = 0; i < count; i++)
   {
      const unsigned next = i + 1 < count ? i + 1 : 0;
      const float dx      = x[next] - x[i], dy = y[next] - y[i];
      const float length  = (float)sqrt(dx * dx + dy * dy);
      const float scale   = length > 0.0f ? (area > 0.0f ? 1.0f : -1.0f) / length : 0.0f;

      across[i][0]        = scale * dy;
      across[i][1]        = -scale * dx;
   }
   for (i = 0; i < count; i++)
   {
      const float *before = across[i ? i - 1 : count - 1];
      const float d       = 1.0f + before[0] * across[i][0] + before[1] * across[i][1];
      const float part    = GROWTH / (d > 1e-3f ? d : 1e-3f);
      float length;

      by[i][0]            = part * (before[0] + across[i][0]);
      by[i][1]            = part * (before[1] + across[i][1]);
      length              = (float)sqrt(by[i][0] * by[i][0] + by[i][1] * by[i][1]);
      if (length > MAX_GROWTH)        /* a sharp corner would become a spike */
      {
         by[i][0]        *= MAX_GROWTH / length;
         by[i][1]        *= MAX_GROWTH / length;
      }
   }
   for (i = 0; i < count; i++)
   {
      x[i]               += by[i][0];
      y[i]               += by[i][1];
   }
}

static model2_vertex_t *put_polygon(model2_vertex_t *to, const polygon_t *polygon, const batch_t *batch, bool grown)
{
   float x[4], y[4];
   unsigned count = 0;
   unsigned i;

   for (i = 0; i < 4; i++)
   {
      if (!is_number(polygon->x[i]) || !is_number(polygon->y[i]))
         return to;
      x[count] = polygon->x[i];
      y[count] = polygon->y[i];
      if (!count || !is_same_place(x, y, count, count - 1))
         count++;
   }
   if (count > 1 && is_same_place(x, y, count - 1, 0))
      count--;
   if (count < 3)
      return to;
   if (grown)
      grow(x, y, count);
   set_vertices(to, polygon, batch);
   for (i = 0; i < 4; i++)
   {
      to[i].x = x[MIN(i, count - 1)];
      to[i].y = y[MIN(i, count - 1)];
   }
   return to + 4;
}

/*
 * The rasterizer of the board drops the fractions of the corners and draws all pixels from
 * one side to the other, so that a polygon has up to a pixel more than its shape. Models count
 * on it: parts of them only nearly touch. So all polygons of a viewport are there twice. First
 * they are half a pixel larger on all sides, which fills the gaps, and then as they are.
 */
unsigned model1_geometry_build(model1_geometry_t *g, const model2_vertex_t **vertices, bool *changed)
{
   model2_vertex_t *to = g->vertices;
   int i;

   *vertices           = g->vertices;
   *changed            = !g->built;
   if (g->built)
      return g->num_vertices;
   for (i = 0; i < MODEL1_LAYERS; i++)
   {
      const layer_t *layer = &g->layers[i];
      unsigned k;

      for (k = 0; k < layer->num_batches; k++)
      {
         const batch_t *batch = &layer->batches[k];
         const UINT16 *order  = &layer->order[batch->first];
         unsigned n;

         if (batch->left > batch->right || batch->top > batch->bottom)
            continue;
         for (n = 0; n < batch->count; n++)
            if (!g->polygons[order[n]].line)
               to = put_polygon(to, &g->polygons[order[n]], batch, true);
         for (n = 0; n < batch->count; n++)
         {
            const polygon_t *polygon = &g->polygons[order[n]];

            to = polygon->line ? put_line(to, polygon, batch) : put_polygon(to, polygon, batch, false);
         }
      }
   }
   g->num_vertices = (unsigned)(to - g->vertices);
   g->built        = true;
   return g->num_vertices;
}

/******************************************************************************
 Drawing without a GPU, as the board does
******************************************************************************/

typedef struct target
{
   UINT32 *pixels;
   unsigned pitch;
   UINT8 (*covered)[MODEL1_WIDTH];    /* NULL if all pixels may be drawn to, and not only the dark ones */
   bool holes;                        /* there is nothing where it is drawn */
   int left, top, right, bottom;
   UINT32 colour;
   bool checkered;
} target_t;

/* None of its colours is brighter than 8 */
static INLINE bool is_dark(UINT32 pixel)
{
   return (pixel & 0xFF) <= 8 && ((pixel >> 8) & 0xFF) <= 8 && ((pixel >> 16) & 0xFF) <= 8;
}

static INLINE void draw_pixel(const target_t *t, int x, int y)
{
   UINT32 *pixel = &t->pixels[(size_t)y * t->pitch + x];

   if (t->covered && !t->covered[y][x])
   {
      if (!is_dark(*pixel))
         return;
      t->covered[y][x] = 1;
   }
   *pixel        = t->holes ? 0 : t->colour;
}

/* From one place to another, in 65536ths of a pixel */
static void draw_row(const target_t *t, INT32 y, INT32 from, INT32 to)
{
   int x     = from >> 16;
   int last  = to >> 16;

   if (y < t->top || y > t->bottom)
      return;
   x         = MAX(x, t->left);
   last      = MIN(last, t->right);
   if (t->checkered)
      for (x += (x ^ y) & 1; x <= last; x += 2)
         draw_pixel(t, x, y);
   else if (t->covered)
      for (; x <= last; x++)
         draw_pixel(t, x, y);
   else
   {
      UINT32 *row = &t->pixels[(size_t)y * t->pitch];

      for (; x <= last; x++)
         row[x]   = t->colour;
   }
}

/* Corners that are far off go around at 32 bits */
#define ADD(a, b)        ((INT32)((UINT32)(a) + (UINT32)(b)))
#define SUBTRACT(a, b)   ((INT32)((UINT32)(a) - (UINT32)(b)))
#define MULTIPLY(a, b)   ((INT32)((UINT32)(a) * (UINT32)(b)))

/* A side of a polygon, on its way down */
typedef struct edge
{
   INT32 x, slope;
} edge_t;

static INT32 slope_of(INT32 x, INT32 y, INT32 to_x, INT32 to_y)
{
   const INT32 width  = SUBTRACT(x, to_x);
   const INT32 height = SUBTRACT(y, to_y);

   return height == -1 ? SUBTRACT(0, width) : height ? width / height : 0;
}

/* The rows from one corner to the next, without that one's */
static void draw_rows(const target_t *t, edge_t *a, edge_t *b, INT32 y, INT32 end)
{
   edge_t *swap;

   if (y > t->bottom)
      return;
   if (end <= t->top)
   {
      a->x     = ADD(a->x, MULTIPLY(SUBTRACT(end, y), a->slope));
      b->x     = ADD(b->x, MULTIPLY(SUBTRACT(end, y), b->slope));
      return;
   }
   if (end > t->bottom)
      end      = t->bottom + 1;
   if (y < t->top)
   {
      a->x     = ADD(a->x, MULTIPLY(SUBTRACT(t->top, y), a->slope));
      b->x     = ADD(b->x, MULTIPLY(SUBTRACT(t->top, y), b->slope));
      y        = t->top;
   }
   if (a->x > b->x || (a->x == b->x && a->slope > b->slope))
   {
      swap     = a;
      a        = b;
      b        = swap;
   }
   for (; y < end; y++)
   {
      draw_row(t, y, a->x, b->x);
      a->x     = ADD(a->x, a->slope);
      b->x     = ADD(b->x, b->slope);
   }
}

static int rounded(double number)
{
   return (int)(number + 0.5);
}

/* The part of it that is in the viewport */
static void draw_line(const target_t *t, INT32 x1, INT32 y1, INT32 x2, INT32 y2)
{
   const double from_x = x1, from_y = y1;
   const double across = (double)x2 - from_x, down = (double)y2 - from_y;
   double first        = 0.0, last = 1.0;
   double steps[4], room[4];
   int dx, dy, step_x, step_y, error, i;

   steps[0] = -across;
   steps[1] = across;
   steps[2] = -down;
   steps[3] = down;
   room[0]  = from_x - t->left;
   room[1]  = t->right - from_x;
   room[2]  = from_y - t->top;
   room[3]  = t->bottom - from_y;
   for (i = 0; i < 4; i++)
      if (steps[i] == 0.0)
      {
         if (room[i] < 0.0)
            return;
      }
      else if (steps[i] < 0.0)
         first = MAX(first, room[i] / steps[i]);
      else
         last  = MIN(last, room[i] / steps[i]);
   if (first > last)
      return;
   if (last < 1.0)
   {
      x2 = rounded(from_x + last * across);
      y2 = rounded(from_y + last * down);
   }
   if (first > 0.0)
   {
      x1 = rounded(from_x + first * across);
      y1 = rounded(from_y + first * down);
   }
   dx     = abs(x2 - x1);
   dy     = abs(y2 - y1);
   step_x = x1 < x2 ? 1 : -1;
   step_y = y1 < y2 ? 1 : -1;
   error  = dx - dy;
   for (;;)
   {
      const int twice = 2 * error;

      if (x1 >= 0 && x1 < MODEL1_WIDTH && y1 >= 0 && y1 < MODEL1_HEIGHT && !(t->checkered && ((x1 ^ y1) & 1)))
         draw_pixel(t, x1, y1);
      if (x1 == x2 && y1 == y2)
         break;
      if (twice > -dy)
      {
         error -= dy;
         x1    += step_x;
      }
      if (twice < dx)
      {
         error += dx;
         y1    += step_y;
      }
   }
}

static void draw_polygon(const target_t *t, const polygon_t *polygon)
{
   INT32 x[8], y[8];
   edge_t left, right;
   int top = 0, bottom = 0;
   bool at_a, at_b;
   int a, b, i;
   INT32 row, end;

   for (i = 0; i < 4; i++)
   {
      x[i] = x[i + 4] = (INT32)((UINT32)to_pixel(polygon->x[i]) << 16);
      y[i] = y[i + 4] = to_pixel(polygon->y[i]);
      if (y[i] < y[top])
         top          = i;
      if (y[i] > y[bottom])
         bottom       = i;
   }
   if (polygon->line)
   {
      draw_line(t, to_pixel(polygon->x[0]), y[0], to_pixel(polygon->x[polygon->line]), y[polygon->line]);
      return;
   }
   row = y[top];
   end = y[bottom];
   if (row == end)
   {
      INT32 first = x[0], last = x[0];

      for (i = 1; i < 4; i++)
      {
         first    = MIN(first, x[i]);
         last     = MAX(last, x[i]);
      }
      draw_row(t, row, first, last);
      return;
   }
   if (row > t->bottom || end <= t->top)
      return;
   end = MIN(end, t->bottom);

   /* Down from the top on both sides. Where a side gets to a corner it goes on to the next that
    * is not in the same row. With corners that are out of order that may be one above it. */
   a      = top + 4;
   b      = top;
   at_a   = true;
   at_b   = true;
   for (;;)
   {
      INT32 next;

      if (at_a)
      {
         while (y[a - 1] == row)
            a--;
         left.x      = x[a];
         left.slope  = slope_of(x[a], row, x[a - 1], y[a - 1]);
      }
      if (at_b)
      {
         while (y[b + 1] == row)
            b++;
         right.x     = x[b];
         right.slope = slope_of(x[b], row, x[b + 1], y[b + 1]);
      }
      next           = MIN(y[a - 1], y[b + 1]);
      draw_rows(t, &left, &right, row, next);
      row            = next;
      if (row >= end)
         break;
      at_a           = y[a - 1] == row;
      at_b           = y[b + 1] == row;
      a             -= at_a;
      b             += at_b;
   }
   if (row == end)
      draw_row(t, row, left.x, right.x);
}

static void draw_layer(const model1_geometry_t *g, target_t *t, enum model1_layer which)
{
   const layer_t *layer = &g->layers[which];
   unsigned i, n;

   for (i = 0; i < layer->num_batches; i++)
   {
      const batch_t *batch = &layer->batches[i];

      t->left   = MAX(batch->left, 0);
      t->right  = MIN(batch->right, MODEL1_WIDTH - 1);
      t->top    = batch->top;
      t->bottom = batch->bottom;
      if (t->left > t->right || t->top > t->bottom)
         continue;
      for (n = 0; n < batch->count; n++)
      {
         const polygon_t *polygon = &g->polygons[layer->order[batch->first + n]];

         t->colour    = g->colours[polygon->colour];
         t->checkered = polygon->checkered != 0;
         draw_polygon(t, polygon);
      }
   }
}

void model1_geometry_draw(model1_geometry_t *g, enum model1_layer layer, UINT32 *picture, unsigned pitch)
{
   target_t target;

   if (!g->layers[layer].num_polygons)
      return;
   target.pixels     = picture;
   target.pitch      = pitch;
   target.holes      = false;
   target.covered    = NULL;
   if (layer == MODEL1_ABOVE)
   {
      memset(g->covered, 0, sizeof(g->covered));
      target.covered = g->covered;
   }
   draw_layer(g, &target, layer);
}

void model1_geometry_make_holes(model1_geometry_t *g, UINT32 *picture, unsigned pitch, int *first, int *last)
{
   const layer_t *layer = &g->layers[MODEL1_ABOVE];
   target_t target;
   unsigned i;

   *first = MODEL1_HEIGHT;
   *last  = -1;
   if (!layer->num_polygons)
      return;
   for (i = 0; i < layer->num_batches; i++)
   {
      *first       = MIN(*first, layer->batches[i].top);
      *last        = MAX(*last, layer->batches[i].bottom);
   }
   target.pixels   = picture;
   target.pitch    = pitch;
   target.holes    = true;
   memset(g->covered, 0, sizeof(g->covered));
   target.covered  = g->covered;
   draw_layer(g, &target, MODEL1_ABOVE);
}

unsigned model1_geometry_num_polygons(const model1_geometry_t *g, enum model1_layer layer)
{
   return g->layers[layer].num_polygons;
}

void model1_geometry_colours(UINT32 *colours)
{
   UINT32 i;

   for (i = 0; i < MODEL1_COLOURS; i++)
   {
      const UINT32 shift = i >> 15;
      const UINT32 red   = i & 31, green = (i >> 5) & 31, blue = (i >> 10) & 31;

      colours[i]         = 0xFF000000 | ((red << 3 | red >> 2) >> shift) | ((green << 3 | green >> 2) >> shift << 8)
         | ((blue << 3 | blue >> 2) >> shift << 16);
   }
}

/******************************************************************************
 The rest
******************************************************************************/

void model1_geometry_set_extension(model1_geometry_t *g, int pixels)
{
   if (g->extension == pixels)
      return;
   g->extension = pixels;
   find_sides(g);
}

void model1_geometry_reset(model1_geometry_t *g)
{
   int i;

   g->control[0]   = 0;
   g->control[1]   = 0;
   g->ran          = false;
   g->list         = g->memory.lists[0];
   g->num_polygons = 0;
   g->built        = false;
   for (i = 0; i < MODEL1_LAYERS; i++)
   {
      g->layers[i].num_polygons = 0;
      g->layers[i].num_batches  = 0;
      g->layers[i].first        = 0;
   }
}

model1_geometry_t *model1_geometry_new(const model1_memory_t *memory)
{
   model1_geometry_t *g = (model1_geometry_t*)calloc(1, sizeof(*g));

   if (!g)
      return NULL;
   g->memory            = *memory;
   model1_geometry_colours(g->colours);
   model1_geometry_reset(g);
   return g;
}

void model1_geometry_free(model1_geometry_t *g)
{
   free(g);
}

void model1_geometry_save_state(const model1_geometry_t *g, blockfile_t *file)
{
   blockfile_new_block(file, "Model 1 Geometry", "");
   blockfile_write(file, g->colour_ram, sizeof(g->colour_ram));
   blockfile_write(file, g->polygon_ram, SAVED_WORDS * sizeof(g->polygon_ram[0]));
   blockfile_write(file, &g->view, sizeof(g->view));
   blockfile_write(file, g->control, sizeof(g->control));
   blockfile_write(file, &g->ran, sizeof(g->ran));
}

void model1_geometry_load_state(model1_geometry_t *g, blockfile_t *file)
{
   if (!blockfile_find_block(file, "Model 1 Geometry"))
   {
      ErrorLog("Unable to load the Model 1 geometry. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, g->colour_ram, sizeof(g->colour_ram));
   blockfile_read(file, g->polygon_ram, SAVED_WORDS * sizeof(g->polygon_ram[0]));
   blockfile_read(file, &g->view, sizeof(g->view));
   blockfile_read(file, g->control, sizeof(g->control));
   blockfile_read(file, &g->ran, sizeof(g->ran));
   find_sides(g);
}
