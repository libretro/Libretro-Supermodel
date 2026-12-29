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
 * Namco22Polygons.c
 *
 * The 3D and the sprites: see Namco22Polygons.h.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, R. Belmont), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Phil Stroffolino, hap, R.
 * Belmont, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>
#include <compat/intrinsics.h>
#include <retro_miscellaneous.h>

#include "Namco22Polygons.h"
#include "OSD/Logger.h"

#define MAX_QUADS   16384           /* of a frame, */
#define MAX_SPRITES 0x400           /* sprites */
#define MAX_CORNERS (4 + 5)         /* one more for each plane that a quad is cut at */
#define MAX_LIGHTS  0x80

#define DEPTH_MASK  0x1FFFFF        /* 21 bits, with 3 of priority above them */

/* A corner in the space of the camera, while it is cut */
typedef struct cut_corner
{
   double x, y, z;
   double u, v, light;
} cut_corner_t;

/* On the screen: 1/z, and u, v and brightness over z. From those the first corner's are
 * taken off before. */
typedef struct corner
{
   float x, y;
   float values[4];
} corner_t;

typedef struct polygon
{
   UINT32 depth;
   INT32 cz;                        /* the depth for the fog */
   UINT32 cz_adjust;
   float base[3];                   /* u, v and brightness of the first corner */
   INT16 left, top, right, bottom;  /* of the window, all within the screen */
   UINT8 mode;                      /* how many bits a texel has, */
   UINT8 bank;                      /* where in the textures it is */
   UINT8 colour;
   UINT8 cz_type;
   UINT8 flags;                     /* of the object */
   UINT8 corners;
   corner_t corner[MAX_CORNERS];
} polygon_t;

typedef struct sprite
{
   UINT32 depth;
   int x, y, width, height;         /* of a tile. The size is negative for one that is turned. */
   int left, top, right, bottom;    /* of the window */
   int tile;
   UINT8 columns, rows;
   UINT8 link;                      /* the list of its tiles, FF for one after the other */
   UINT8 flip_x, flip_y;
   UINT8 alpha, colour, fog;
   UINT8 fades;
   UINT8 over_text;
} sprite_t;

/* What the slave DSP keeps between two display lists */
typedef struct slave
{
   float view[4][4];
   float zoom;
   float light[3];
   INT32 centre_x, centre_y;        /* from that of the screen */
   INT32 up, down, left, right;     /* the window, from there */
   INT32 ambient, power;
   INT32 priority, reflection;
   INT32 cz_adjust, shift, flags;   /* of the objects to come */
   UINT32 light_count, light_index;
   INT32 light_width, light_gouraud, light_triangles, light_strength;
   UINT8 lights[MAX_LIGHTS];
} slave_t;

/* The mixer's part in it, on a Super System 22 */
typedef struct mix
{
   UINT32 polygon_fade, fog, fade;
   UINT32 fade_factor, flags;
   UINT32 alpha_colour, alpha_pen, alpha;
} mix_t;

/* What a run of pixels has. This is done in steps, each of which is a loop that can be done for
 * several of them at a time. */
typedef struct run
{
   INT32 u[NAMCO22_WIDTH], v[NAMCO22_WIDTH];           /* then u is the texel */
   INT32 light[NAMCO22_WIDTH];                         /* 100 for a colour as it is */
   UINT32 rgb[NAMCO22_WIDTH];
} run_t;

struct namco22_polygons
{
   namco22_polygons_memory_t memory;
   namco22_video_t *video;
   slave_t slave;
   UINT8 fog[NAMCO22_CZ_BANKS][NAMCO22_CZ_DEPTHS];     /* by the depth, made of the tables */
   UINT8 fog_changed[NAMCO22_CZ_BANKS];
   bool skip_commands;
   bool full;

   unsigned count, sprite_count;
   polygon_t *quads;
   UINT32 *order, *spare;           /* the quads, those to be drawn first before others */
   sprite_t sprites[MAX_SPRITES];

   /* Of a Super System 22: the depth of the polygon at each pixel, and the layer that the
    * sprites are drawn to before both are mixed */
   UINT32 *depths, *sprite_depths, *sprite_rgb;
   UINT32 *owners;                  /* and its number */
   UINT8 *sprite_alpha;             /* FF for none */
   UINT8 *sprite_there;

   UINT32 open[NAMCO22_HEIGHT][NAMCO22_WIDTH / 32];    /* a bit for each pixel that has no polygon yet, */
   UINT16 open_count[NAMCO22_HEIGHT];                  /* and how many a row has */
   run_t run;
   UINT8 texel[16][256];            /* where one of a tile is, by how that is turned */
};

/******************************************************************************
 Numbers
******************************************************************************/

#define SIGNED12(v) ((INT32)((UINT32)(v) << 20) >> 20)
#define SIGNED18(v) ((INT32)((UINT32)(v) << 14) >> 14)
#define SIGNED24(v) ((INT32)((UINT32)(v) << 8) >> 8)

/* Fixed point of the DSPs, */
static INLINE float fixed(INT32 value)
{
   return (float)(INT16)value / (float)0x7FFF;
}

/* and floating point: 16 bits, and 6 of an exponent */
static float floating(UINT32 value)
{
   float result = (float)(INT16)value;
   unsigned exponent;

   for (exponent = value >> 16 & 0x3F; exponent < 0x2E; exponent++)
      result /= 2.0f;
   return result;
}

static void set_identity(float m[4][4])
{
   int r, c;
   for (r = 0; r < 4; r++)
      for (c = 0; c < 4; c++)
         m[r][c] = r == c ? 1.0f : 0.0f;
}

static void multiply(float a[4][4], float b[4][4])
{
   float result[4][4];
   int r, c, i;

   for (r = 0; r < 4; r++)
      for (c = 0; c < 4; c++)
      {
         float sum = 0.0f;
         for (i = 0; i < 4; i++)
            sum += a[r][i] * b[i][c];
         result[r][c] = sum;
      }
   memcpy(a, result, sizeof(result));
}

static void turn(float *normal, float m[4][4])
{
   const float x = normal[0];
   const float y = normal[1];
   const float z = normal[2];
   int i;
   for (i = 0; i < 3; i++)
      normal[i] = m[0][i] * x + m[1][i] * y + m[2][i] * z;
}

/* The nearest, and of a middle the one below */
static int round_down(double value)
{
   double whole;
   if (value >= 2147483647.0)
      return 2147483647;
   whole = floor(value);
   if (whole < -2147483648.0)
      return (int)(-2147483647 - 1);
   return (int)whole + (value - whole > 0.5 ? 1 : 0);
}

/******************************************************************************
 Points
******************************************************************************/

static INLINE INT32 read_point(const namco22_polygons_t *p, UINT32 addr)
{
   addr &= 0xFFFFFF;
   if (addr < p->memory.point_rom_words)
      return p->memory.point_rom[addr];
   addr -= p->memory.point_ram_start;
   return addr < NAMCO22_POINT_RAM ? SIGNED24(p->memory.point_ram[addr]) : -1;
}

/* Several of them: where they are if they are in the ROM, or else a copy */
static const INT32 *read_points(const namco22_polygons_t *p, UINT32 addr, unsigned count, INT32 *copy)
{
   unsigned i;

   addr &= 0xFFFFFF;
   if (addr + count <= p->memory.point_rom_words)
      return &p->memory.point_rom[addr];
   for (i = 0; i < count; i++)
      copy[i] = read_point(p, addr + i);
   return copy;
}

/******************************************************************************
 Quads
******************************************************************************/

static polygon_t *new_quad(namco22_polygons_t *p)
{
   if (p->count < MAX_QUADS)
      return &p->quads[p->count++];
   if (!p->full)
      ErrorLog("Namco System 22: more than %d polygons in a frame.", MAX_QUADS);
   p->full = true;
   return NULL;
}

/* False if there is nothing of it on the screen */
static bool set_window(polygon_t *q, int centre_x, int centre_y, int left, int top, int right, int bottom)
{
   left     = MAX(0, centre_x + left);
   top      = MAX(0, centre_y + top);
   right    = MIN(NAMCO22_WIDTH - 1, centre_x - right - 1);
   bottom   = MIN(NAMCO22_HEIGHT - 1, centre_y - bottom - 1);
   if (left > right || top > bottom)
      return false;
   q->left   = (INT16)left;
   q->top    = (INT16)top;
   q->right  = (INT16)right;
   q->bottom = (INT16)bottom;
   return true;
}

/*
 * The words are: depth (12 bits, and 12 more), palette and texture, fog, and for each corner u, v,
 * x, y, brightness with the exponent of 1/z, and that. The texture's mode and bank are above
 * the first u and v on a System 22.
 */
void namco22_polygons_add(namco22_polygons_t *p, const UINT16 *words)
{
   polygon_t *q;
   int i, k;

   if (p->memory.super && !(p->memory.mixer[0x1F] & NAMCO22_LAYER_POLYGONS))
      return;
   if (!(q = new_quad(p)))
      return;
   q->depth     = (words[1] & 0xFFFu) << 12 | (words[0] & 0xFFF);
   q->colour    = (UINT8)(words[2] >> 8);
   q->cz        = words[3] >> 2 & 0x1FFF;
   q->cz_type   = words[3] & 3;
   q->cz_adjust = 0;
   q->flags     = 0;
   q->corners   = 4;
   if (p->memory.super)
   {
      q->mode = words[2] >> 4 & 15;
      q->bank = words[2] & 15;
   }
   else
   {
      q->mode = (UINT8)(words[4] >> 12);
      q->bank = (UINT8)(words[5] >> 12);
   }
   q->left   = 0;
   q->top    = 0;
   q->right  = NAMCO22_WIDTH - 1;
   q->bottom = NAMCO22_HEIGHT - 1;

   for (i = 0, words += 4; i < 4; i++, words += 6)
   {
      corner_t *corner = &q->corner[i];
      float inverse    = 65536.0f;
      float values[3];

      if (words[5])
      {
         unsigned exponent = words[4] & 0x3F;
         for (inverse = (float)words[5]; exponent < 0x2E; exponent++)
            inverse /= 2.0f;
      }
      values[0] = (float)(p->memory.super ? words[0] >> 4 : words[0] & 0xFFF) + 0.5f;
      values[1] = (float)(p->memory.super ? words[1] >> 4 : words[1] & 0xFFF) + 0.5f;
      values[2] = (float)(words[4] >> 8) + 0.5f;
      if (!i)
         memcpy(q->base, values, sizeof(values));
      corner->x         = 320.0f + (float)(INT16)words[2];
      corner->y         = 240.0f - (float)-(int)(INT16)words[3];
      corner->values[0] = inverse;
      for (k = 0; k < 3; k++)
         corner->values[k + 1] = (values[k] - q->base[k]) * inverse;
   }
}

/******************************************************************************
 The Slave DSP: a Quad
******************************************************************************/

typedef struct vertex
{
   float x, y, z;
   int u, v, light;
} vertex_t;

/* Cuts a quad at the near plane, which only keeps it off the eye, and the sides of the
 * window. Returns how many corners it has then: 0 or 3 and more. */
static int cut_quad(const slave_t *s, const vertex_t *v, cut_corner_t *out)
{
   cut_corner_t corners[2][MAX_CORNERS + 1];
   double planes[5][4];
   int count   = 4;
   int current = 0;
   int i, k;

   memset(planes, 0, sizeof(planes));
   planes[0][2] = 1.0;
   planes[0][3] = 0.00001;
   planes[1][0] = s->zoom;
   planes[1][2] = -s->left;
   planes[2][0] = -(double)s->zoom;
   planes[2][2] = -s->right;
   planes[3][1] = -(double)s->zoom;
   planes[3][2] = -s->up;
   planes[4][1] = s->zoom;
   planes[4][2] = -s->down;

   for (i = 0; i < 4; i++)
   {
      cut_corner_t *corner = &corners[0][i];
      corner->x     = v[i].x;
      corner->y     = v[i].y;
      corner->z     = v[i].z;
      corner->u     = (double)(v[i].u & 0xFFF) + 0.5;
      corner->v     = (double)(v[i].v & 0xFFF) + 0.5;
      corner->light = (double)v[i].light + 0.5;
   }

#define DISTANCE(c) (plane[0] * (c)->x + plane[1] * (c)->y + plane[2] * (c)->z - plane[3])
   for (k = 0; k < 5; k++)
   {
      const double *plane      = planes[k];
      const cut_corner_t *from = corners[current];
      cut_corner_t *to         = corners[current ^ 1];
      const cut_corner_t *a    = from;
      double distance          = DISTANCE(a);
      const double first       = distance;
      int kept                 = 0;

      for (i = 0; i < count && kept < MAX_CORNERS; i++)
      {
         const cut_corner_t *b = &from[i + 1 == count ? 0 : i + 1];
         const double next     = i + 1 == count ? first : DISTANCE(b);

         if (distance >= 0.0)
            to[kept++] = *a;
         if ((distance >= 0.0) != (next >= 0.0))
         {
            const double t      = distance / (distance - next);
            cut_corner_t *corner = &to[kept++];
            corner->x     = a->x + t * (b->x - a->x);
            corner->y     = a->y + t * (b->y - a->y);
            corner->z     = a->z + t * (b->z - a->z);
            corner->u     = a->u + t * (b->u - a->u);
            corner->v     = a->v + t * (b->v - a->v);
            corner->light = a->light + t * (b->light - a->light);
         }
         a        = b;
         distance = next;
      }
      count    = MIN(kept, MAX_CORNERS);
      current ^= 1;
      if (count < 3)
         return 0;
   }
#undef DISTANCE
   memcpy(out, corners[current], (size_t)count * sizeof(*out));
   return count;
}

/* Which way three corners go around the eye */
static float facing(const vertex_t *a, const vertex_t *b, const vertex_t *c)
{
   return (c->x * ((a->z * b->y) - (a->y * b->z)))
      + (c->y * ((a->x * b->z) - (a->z * b->x)))
      + (c->z * ((a->y * b->x) - (a->x * b->y)));
}

static int read_light(const slave_t *s, int index)
{
   return index >= 0 && index < MAX_LIGHTS ? s->lights[index] : 0;
}

/* The brightness of the corners: from normals, from the corners, or of the quad */
static void light_quad(const slave_t *s, vertex_t *v, const INT32 *points, UINT32 colour, UINT32 format)
{
   int i;

   if (s->light_count && s->light_gouraud)
   {
      const int width = s->light_width;
      int index       = (int)(s->light_triangles ? s->light_index >> 1 : s->light_index);

      if (width > 1)
         index += index / (width - 1);
      v[0].light = read_light(s, index);
      v[1].light = read_light(s, index + width);
      v[2].light = read_light(s, index + width + 1);
      v[3].light = read_light(s, index + 1);
      if (s->light_triangles)
      {
         if (s->light_index & 1)
            v[0].light = v[1].light;
         else
            v[2].light = v[3].light;
      }
      return;
   }
   for (i = 0; i < 4; i++)
   {
      if (s->light_count)
         v[i].light = read_light(s, (int)MIN(s->light_index, MAX_LIGHTS));
      else if (format & 0x40)
         v[i].light = points[i] >> 16 & 0xFF;
      else
         v[i].light = colour >> 16 & 0xFF;
   }
}

/* Adds to a depth, or is one */
static int shift_depth(int depth, UINT32 shift, unsigned *priority)
{
   if (shift & 0x200000)
      return shift & DEPTH_MASK;
   *priority += shift >> 18 & 7;
   return depth + SIGNED18(shift);
}

/*
 * @points: u and v of the corners, of which the first two have the texture's mode and bank above
 * them, then x, y and z
 * @flags: bit 5 for one that has a back, bits 8 and 9 what depth it is sorted by, 10 and 11 the
 * table of its fog
 * @colour: bits 16 to 23 brightness, 15 no fog, 8 to 14 palette
 */
static void add_quad(namco22_polygons_t *p, UINT32 colour, const INT32 *points, float m[4][4],
      UINT32 shift, UINT32 flags, UINT32 format)
{
   const slave_t *s = &p->slave;
   cut_corner_t visible[MAX_CORNERS];
   vertex_t v[4];
   polygon_t *q;
   float near_z, far_z, farthest;
   float depth;
   unsigned priority = (unsigned)s->priority & 7;
   const bool half   = (s->priority & 0x10) != 0;
   int corners;
   int sorted;
   int i;

   for (i = 0; i < 4; i++)
   {
      const float x = (float)points[8 + i * 3];
      const float y = (float)points[9 + i * 3];
      const float z = (float)points[10 + i * 3];
      v[i].x = m[0][0] * x + m[1][0] * y + m[2][0] * z + m[3][0];
      v[i].y = m[0][1] * x + m[1][1] * y + m[2][1] * z + m[3][1];
      v[i].z = m[0][2] * x + m[1][2] * y + m[2][2] * z + m[3][2];
      v[i].u = points[i * 2];
      v[i].v = points[i * 2 + 1];
   }
   farthest = v[0].z;
   for (i = 1; i < 4; i++)
      if (v[i].z > farthest)
         farthest = v[i].z;
   if (farthest < 0.0f)
      return;

   if (flags & 0x20)
   {
      const float c1     = facing(&v[0], &v[1], &v[2]);
      const float c2     = facing(&v[2], &v[3], &v[0]);
      const bool flipped = s->reflection == 0x10 || s->reflection == 0x20;
      if (flipped ? c1 <= 0.0f && c2 <= 0.0f : c1 >= 0.0f && c2 >= 0.0f)
         return;
   }
   light_quad(s, v, points, colour, format);
   if (!(corners = cut_quad(s, v, visible)))
      return;

   /* By the nearest or the farthest of what is in the window, or the middle as it is seen:
    * where 1/z is */
   near_z = (float)visible[0].z;
   far_z  = near_z;
   for (i = 1; i < corners; i++)
   {
      const float z = (float)visible[i].z;
      near_z = MIN(near_z, z);
      far_z  = MAX(far_z, z);
   }
   switch (flags & 0x300)
   {
      case 0x000:
         depth = near_z;
         break;
      case 0x100:
         depth = far_z;
         break;
      default:
         depth = half ? (near_z + far_z) / 2.0f : 2.0f * near_z * far_z / (near_z + far_z);
         break;
   }
   if (half)
   {
      depth    /= 2.0f;
      farthest /= 2.0f;
   }
   sorted = (int)(MIN(depth, (float)DEPTH_MASK) + 0.5f);
   sorted = shift_depth(sorted, shift, &priority);
   sorted = shift_depth(sorted, (UINT32)s->shift, &priority);
   sorted = MAX(0, MIN(DEPTH_MASK, sorted));

   if (!(q = new_quad(p)))
      return;
   if (!set_window(q, 320 + s->centre_x, 240 + s->centre_y, s->left, s->up, s->right, s->down))
   {
      p->count--;
      return;
   }
   q->depth     = (UINT32)sorted | (priority & 7) << 21;
   q->mode      = v[0].u >> 12 & 15;
   q->bank      = v[0].v >> 12 & 15;
   q->colour    = (UINT8)(colour >> 8);
   q->cz        = (int)(MAX(0.0f, MIN((float)DEPTH_MASK, farthest)) + 0.5f) >> 8;
   q->cz_type   = flags >> 10 & 3;
   q->cz_adjust = (UINT32)s->cz_adjust;
   q->flags     = (UINT8)s->flags;
   q->corners   = (UINT8)corners;
   q->base[0]   = (float)(v[0].u & 0xFFF) + 0.5f;
   q->base[1]   = (float)(v[0].v & 0xFFF) + 0.5f;
   q->base[2]   = (float)v[0].light + 0.5f;
   for (i = 0; i < corners; i++)
   {
      const cut_corner_t *from = &visible[i];
      const double inverse     = 1.0 / from->z;
      corner_t *corner         = &q->corner[i];
      corner->x         = (float)(320 + s->centre_x + from->x * s->zoom * inverse);
      corner->y         = (float)(240 + s->centre_y - from->y * s->zoom * inverse);
      corner->values[0] = (float)inverse;
      corner->values[1] = (float)((from->u - q->base[0]) * inverse);
      corner->values[2] = (float)((from->v - q->base[1]) * inverse);
      corner->values[3] = (float)((from->light - q->base[2]) * inverse);
   }
}

/******************************************************************************
 The Slave DSP: Models
******************************************************************************/

static void add_normals(namco22_polygons_t *p, UINT32 addr, float m[4][4])
{
   slave_t *s = &p->slave;
   INT32 copy[12];
   const INT32 *points = read_points(p, addr, 12, copy);
   int i, k;

   for (i = 0; i < 4; i++)
   {
      float normal[3];
      float light[3];
      float dot;

      for (k = 0; k < 3; k++)
         normal[k] = fixed(points[i * 3 + k]);
      memcpy(light, s->light, sizeof(light));
      turn(normal, m);
      turn(light, s->view);
      dot = normal[0] * light[0] + normal[1] * light[1] + normal[2] * light[2];
      if (dot < 0.0f)
         dot = 0.0f;
      if (s->light_count < MAX_LIGHTS)
         s->lights[s->light_count] = (UINT8)(int)((float)s->ambient + (float)s->light_strength * dot);
      s->light_count++;
   }
}

/* Packets, that have their length first: 17 and 18 are quads, the second with something to add to the
 * depth, 10 lights up a mesh, and D has more normals of that */
static void draw_packets(namco22_polygons_t *p, UINT32 addr, unsigned length, float m[4][4])
{
   slave_t *s       = &p->slave;
   const UINT32 end = addr + length;

   while (addr < end)
   {
      const INT32 packet = read_point(p, addr++);
      INT32 copy[0x18];
      const INT32 *words;
      UINT32 format;

      switch (packet)
      {
         case 0x17:
         case 0x18:
            words  = read_points(p, addr, (unsigned)packet, copy);
            format = (UINT32)words[0];
            add_quad(p, (UINT32)words[2], &words[packet - 0x14], m, packet == 0x18 ? (UINT32)words[3] : 0,
                  (UINT32)words[1], format);
            s->light_index++;
            break;
         case 0x10:
            words  = read_points(p, addr, 4, copy);
            format = (UINT32)words[0];
            s->light_count     = 0;
            s->light_index     = 0;
            s->light_gouraud   = (words[1] & 3) != 0;
            s->light_width     = (words[1] >> 16 & 15) + 1;
            s->light_triangles = words[1] >> 20 & 1;
            s->light_strength  = (INT32)((UINT32)(words[3] & 0xFFFF) * (UINT32)s->power) >> 15;
            add_normals(p, addr + 4, m);
            break;
         case 0x0D:
            format = (UINT32)read_point(p, addr);
            add_normals(p, addr + 1, m);
            break;
         default:
            DebugLog("Namco System 22: packet of unknown length %X at %06X\n", packet, addr - 1);
            return;
      }
      addr += (UINT32)packet;
      if (format & 0x800000)        /* the last */
         return;
   }
}

/* A list of addresses, of each of which there are packets */
static void draw_model(namco22_polygons_t *p, unsigned number, float m[4][4])
{
   UINT32 list  = (UINT32)read_point(p, number);
   unsigned end = 0x10000;          /* there is one in the list */

   p->slave.light_count = 0;
   p->slave.light_index = 0;
   while (end--)
   {
      const INT32 part = read_point(p, list++);
      UINT32 length;

      if (part == -1)
         break;
      length = (UINT32)read_point(p, (UINT32)part);
      if (length > 0x100)
      {
         DebugLog("Namco System 22: part of unknown length %X at %06X\n", length, part & 0xFFFFFF);
         break;
      }
      draw_packets(p, ((UINT32)part & 0xFFFFFF) + 1, length, m);
   }
   p->slave.flags &= ~2;            /* only of one */
}

/******************************************************************************
 The Slave DSP: the Display List
******************************************************************************/

static void read_rotation(float m[4][4], const INT32 *words)
{
   int r, c;
   for (c = 0; c < 3; c++)
      for (r = 0; r < 3; r++)
         m[r][c] = fixed(*words++);
}

static void reflect_view(slave_t *s)
{
   float m[4][4];

   if (!s->reflection)
      return;
   set_identity(m);
   if (s->reflection & 0x10)
      m[0][0] = -1.0f;
   if (s->reflection & 0x20)
      m[1][1] = -1.0f;
   multiply(s->view, m);
}

static void set_camera(slave_t *s, const INT32 *words)
{
   INT32 *const sides[4] = { &s->right, &s->left, &s->up, &s->down };
   int i;

   s->ambient    = words[1] >> 16 & 0xFFFF;
   s->power      = words[1] & 0xFFFF;
   s->light[0]   = fixed(words[2]);
   s->light[1]   = fixed(words[3]);
   s->light[2]   = fixed(words[4]);
   s->reflection = words[2] >> 16 & 0x30;
   s->priority   = words[3] >> 16 & 0xFFFF;
   s->centre_x   = SIGNED12(words[5] >> 16);
   s->centre_y   = SIGNED12(words[5] & 0xFFFF);
   s->zoom       = floating((UINT32)words[6]);
   for (i = 0; i < 4; i++)
      *sides[i] = (INT32)(floating((UINT32)words[7 + i]) * s->zoom - 0.5f);
   if (s->reflection & 0x10)
   {
      const INT32 left = s->left;
      s->left          = s->right;
      s->right         = left;
   }
   if (s->reflection & 0x20)
   {
      const INT32 up = s->up;
      s->up          = s->down;
      s->down        = up;
   }
   read_rotation(s->view, &words[0x0C]);
   reflect_view(s);
   s->cz_adjust = 0;
   s->shift     = 0;
   s->flags     = 0;
}

/* Model 5 is in RAM, those from 45 on are in the ROM */
static void draw_object(namco22_polygons_t *p, const INT32 *words, unsigned number)
{
   float m[4][4];

   if (number != 5 && number < 0x45)
      return;
   set_identity(m);
   read_rotation(m, &words[1]);
   m[3][0] = (float)SIGNED24(words[10]);
   m[3][1] = (float)SIGNED24(words[11]);
   m[3][2] = (float)SIGNED24(words[12]);
   multiply(m, p->slave.view);
   draw_model(p, number, m);
}

/* An entry has its code, the length that tells what it is, that many words, and FFFF with where the
 * next is. The last one's goes to itself. */
void namco22_polygons_run_list(namco22_polygons_t *p)
{
   const INT32 *ram = (const INT32 *)p->memory.polygon_ram;
   slave_t *s       = &p->slave;
   unsigned index   = p->memory.super ? 0x304 : 0x2FF;

   for (;;)
   {
      const unsigned code   = ram[index & 0x7FFF] & 0xFFFF;
      const unsigned length = ram[(index + 1) & 0x7FFF] & 0xFFFF;
      const INT32 *words;
      unsigned next;

      index += 2;
      if (p->skip_commands && code == 0xFFF8)
      {
         index += 0x56;
         if (index >= 0x7FFF)
            return;
         continue;
      }
      if (index + length >= 0x7FFF)
         return;
      words = &ram[index];
      switch (length)
      {
         case 0x15:
            set_camera(s, words);
            break;
         case 0x10:
            s->cz_adjust = words[1] & 0xFFFFFF;
            s->shift     = words[2] & 0xFFFFFF;
            s->flags     = words[3] >> 21 & 7;
            break;
         case 0x0A:
            read_rotation(s->view, &words[1]);
            reflect_view(s);
            break;
         case 0x0D:
            draw_object(p, words, code);
            break;
         default:
            DebugLog("Namco System 22: unknown entry of the display list (length %X, code %X at %X)\n",
                  length, code, index);
            return;
      }
      next = ram[(index + length + 1) & 0x7FFF] & 0x7FFF;
      if (next != index + length + 2 || next == 0x7FFF)
         return;
      index = next;
   }
}

/******************************************************************************
 Rows of a Polygon
******************************************************************************/

/* What is drawn, a row at a time */
typedef struct span
{
   int y;
   int start, end;
   double values[4];                /* at the middle of the first pixel, */
   double steps[4];                 /* and what is added for the next */
} span_t;

/* The rows that the middle of is in the polygon, */
static bool find_rows(const corner_t *corners, int count, int top, int bottom, int *first, int *end)
{
   float low  = corners[0].y;
   float high = low;
   int i;

   for (i = 1; i < count; i++)
   {
      low  = MIN(low, corners[i].y);
      high = MAX(high, corners[i].y);
   }
   *first = MAX(round_down(low), top);
   *end   = MIN(round_down(high), bottom + 1);
   return *first < *end;
}

/* and what of them is, from the leftmost edge to the rightmost: a quad that is bent can cross itself */
static bool find_span(const corner_t *corners, int count, int clip_left, int clip_right, span_t *span)
{
   const double middle = (double)span->y + 0.5;
   double left         = 1e30;
   double right        = -1e30;
   double left_values[4]  = { 0.0, 0.0, 0.0, 0.0 };
   double right_values[4] = { 0.0, 0.0, 0.0, 0.0 };
   int i, k;

   for (i = 0; i < count; i++)
   {
      const corner_t *a = &corners[i];
      const corner_t *b = &corners[i + 1 == count ? 0 : i + 1];
      double t, x;

      if ((a->y <= middle) == (b->y <= middle))
         continue;
      t = (middle - a->y) / ((double)b->y - a->y);
      x = a->x + t * ((double)b->x - a->x);
      if (x < left)
      {
         left = x;
         for (k = 0; k < 4; k++)
            left_values[k] = a->values[k] + t * ((double)b->values[k] - a->values[k]);
      }
      if (x > right)
      {
         right = x;
         for (k = 0; k < 4; k++)
            right_values[k] = a->values[k] + t * ((double)b->values[k] - a->values[k]);
      }
   }
   if (!(right > left))
      return false;
   span->start = MAX(round_down(left), clip_left);
   span->end   = MIN(round_down(right), clip_right + 1);
   if (span->start >= span->end)
      return false;
   for (k = 0; k < 4; k++)
   {
      span->steps[k]  = (right_values[k] - left_values[k]) / (right - left);
      span->values[k] = left_values[k] + ((double)span->start + 0.5 - left) * span->steps[k];
   }
   return true;
}

/******************************************************************************
 Drawing a Polygon
******************************************************************************/

/* How the pixels of a quad get their colour */
typedef struct look
{
   UINT32 pen, pen_shift, pen_mask; /* of a texel */
   UINT32 bank;
   bool texture, shade;
   bool shade_first;                /* before the fog */
   UINT32 fog;                      /* FF for none */
   UINT32 fog_rgb;
   /* A Super System 22 */
   UINT32 fade, fade_rgb;           /* FF for none */
   UINT32 polygon_fade;             /* FFFFFF for none */
   UINT32 alpha;                    /* FF for none, */
   bool all_translucent;            /* or all but this pen has none */
   UINT32 alpha_pen;
   bool spot_light;
   UINT8 priority;
} look_t;

static void read_mix(const namco22_polygons_t *p, mix_t *mix)
{
   const UINT8 *mixer = p->memory.mixer;

   mix->polygon_fade = (UINT32)mixer[0x00] << 16 | (UINT32)mixer[0x01] << 8 | mixer[0x02];
   mix->fog          = (UINT32)mixer[0x05] << 16 | (UINT32)mixer[0x06] << 8 | mixer[0x07];
   mix->alpha_colour = mixer[0x0F];
   mix->alpha_pen    = mixer[0x10];
   mix->alpha        = 0xFFu - mixer[0x11];
   mix->fade         = (UINT32)mixer[0x16] << 16 | (UINT32)mixer[0x17] << 8 | mixer[0x18];
   mix->fade_factor  = 0xFFu - mixer[0x19];
   mix->flags        = mixer[0x1A];
}

static UINT32 fog_of_super(const namco22_polygons_t *p, const polygon_t *q)
{
   const UINT16 *attributes = p->memory.cz_attributes;
   const unsigned bank      = attributes[6] >> (q->cz_type * 2) & 3;
   int delta;
   int factor;

   if (!(attributes[4] >> (bank * 4) & 4))
      return 0;
   /* 9 bits, the sign being bit 15 */
   delta  = attributes[bank] & 0xFF;
   if (attributes[bank] & 0x8000)
      delta -= 0x100;
   factor = p->fog[bank][q->cz & (NAMCO22_CZ_DEPTHS - 1)] + delta;
   return (UINT32)MAX(0, MIN(0xFF, factor));
}

static void get_look(const namco22_polygons_t *p, const polygon_t *q, const mix_t *mix, look_t *look)
{
   unsigned mode = q->mode;
   UINT32 fog    = 0;

   look->pen      = (q->colour & 0x7Fu) << 8;
   look->bank     = (UINT32)q->bank << 12;
   look->shade    = true;
   look->texture  = true;
   look->fog_rgb  = 0;
   look->alpha    = 0xFF;
   look->shade_first = mix != NULL;
   look->priority = (mode & 7) == 1 ? NAMCO22_OVER_TEXT : 0;
   if (mix)
   {
      look->priority       |= NAMCO22_SCENE;
      look->fade            = mix->flags & 1 ? mix->fade_factor : 0xFF;
      look->fade_rgb        = mix->fade;
      look->polygon_fade    = mix->polygon_fade;
      look->alpha           = mix->alpha;
      look->all_translucent = (q->colour & 0x7Fu) != mix->alpha_colour;
      look->alpha_pen       = mix->alpha_pen;
      look->fog_rgb         = mix->fog;
      if (!(q->colour & 0x80))
         fog = fog_of_super(p, q);
   }
   else if (!(q->colour & 0x80))
   {
      const UINT8 *mixer = p->memory.mixer;
      const unsigned at  = q->cz_type & mixer[0x84 + q->cz_type];
      look->fog_rgb      = (UINT32)mixer[0x100 + at] << 16 | (UINT32)mixer[0x180 + at] << 8 | mixer[0x200 + at];
      fog                = p->memory.fog[((UINT32)q->cz_type << 13 | (UINT32)q->cz) & 0x7FFF];
   }

   /* An object can have no texture, and then a colour of its own */
   if (q->flags)
   {
      look->texture = false;
      mode          = 0;
      if (q->flags & 6)
      {
         look->pen   = q->cz_adjust & 0x7FFF;
         look->shade = false;
      }
      else
         look->pen  += (q->cz_adjust >> 16 & 0x7F) & (q->colour | 0x1Fu);
   }
   if (q->cz_adjust & 0x800000)
      fog = 0;
   look->spot_light = mix && !(q->cz_adjust & 0x800000) && namco22_video_spot_light(p->video) >= 0;

   /* 2 and 4 bits are the last colours of the palette, or of a half of it */
   look->pen_mask  = 0xFF;
   look->pen_shift = 0;
   if (mode & 4)
   {
      look->pen      += 0xEC + ((mode & 8) << 1);
      look->pen_mask  = 3;
      look->pen_shift = 2 * (~mode & 3);
   }
   else if (mode & 2)
   {
      look->pen      += 0xE0 + ((mode & 8) << 1);
      look->pen_mask  = 15;
      look->pen_shift = 4 * (~mode & 1);
   }
   look->fog = 0xFF - fog;
}

/* The pixels from @from on that no polygon in front has, up to @end. Finds the first run of them, which ends
 * at the one returned, or returns 0 if there is none. */
static int find_run(const UINT32 *open, int *from, int end)
{
   int x    = *from;
   int word = x >> 5;
   UINT32 bits;

   if (x >= end)
      return 0;
   bits = open[word] & 0xFFFFFFFF << (x & 31);
   while (!bits)
   {
      if (++word * 32 >= end)
         return 0;
      bits = open[word];
   }
   x     = word * 32 + compat_ctz(bits);
   *from = x;
   if (x >= end)
      return 0;
   bits  = ~open[word] & 0xFFFFFFFF << (x & 31);
   while (!bits)
   {
      if (++word * 32 >= end)
         return end;
      bits = ~open[word];
   }
   return MIN(word * 32 + compat_ctz(bits), end);
}

/* These get one */
static void close_run(UINT32 *open, int from, int end)
{
   const int last      = (end - 1) >> 5;
   const UINT32 bits   = 0xFFFFFFFF << (from & 31);
   const UINT32 others = 0xFFFFFFFF >> (31 - ((end - 1) & 31));
   int word            = from >> 5;

   if (word == last)
   {
      open[word] &= ~(bits & others);
      return;
   }
   open[word++] &= ~bits;
   while (word < last)
      open[word++] = 0;
   open[last] &= ~others;
}

static void project_run(const polygon_t *q, const span_t *span, int from, int count, run_t *run)
{
   const int first     = from - span->start;
   const float u_base  = q->base[0];
   const float v_base  = q->base[1];
   const float l_base  = q->base[2];
   const double *start = span->values;
   const double *steps = span->steps;
   const double inverse = start[0], inverse_step = steps[0];
   const double u = start[1], u_step = steps[1];
   const double v = start[2], v_step = steps[2];
   const double l = start[3], l_step = steps[3];
   int i;

   for (i = 0; i < count; i++)
   {
      const double at = (double)(first + i);
      const float z   = 1.0f / (float)(inverse + at * inverse_step);
      run->u[i]       = (INT32)(u_base + (u + at * u_step) * z);
      run->v[i]       = (INT32)(v_base + (v + at * v_step) * z);
      run->light[i]   = (INT32)(l_base + (l + at * l_step) * z);
   }
   for (i = 0; i < count; i++)
      run->light[i]   = MAX(run->light[i], 0) << 2;
}

/* Several of them in a row are mostly in one tile */
static void read_texels(const namco22_polygons_t *p, UINT32 bank, int count, run_t *run)
{
   const UINT8 *texels = p->memory.texels;
   const UINT8 *turned = p->texel[0];
   UINT32 tile         = 0xFFFFFFFF;
   UINT32 start        = 0;
   int i;

   for (i = 0; i < count; i++)
   {
      const UINT32 x  = (UINT32)run->u[i] & 0xFFF;
      const UINT32 y  = ((UINT32)run->v[i] & 0xFFF) | bank;
      const UINT32 at = (y << 4 & 0xFFF00) | x >> 4;
      if (at != tile)
      {
         tile   = at;
         turned = p->texel[p->memory.tile_attributes[at >> 1] >> (at & 1 ? 0 : 4) & 15];
         start  = (UINT32)p->memory.tiles[at] << 8;
      }
      run->u[i] = texels[start | turned[(y & 15) << 4 | (x & 15)]];
   }
}

static void blend_run(UINT32 *rgb, UINT32 other, UINT32 factor, int count)
{
   int i;
   for (i = 0; i < count; i++)
      rgb[i] = NAMCO22_BLEND(rgb[i], other, factor);
}

static void shade_run(run_t *run, int count)
{
   int i;
   for (i = 0; i < count; i++)
      run->rgb[i] = namco22_scale(run->rgb[i], (UINT32)run->light[i]);
}

/* The colours, up to the fog */
static void colour_run(namco22_polygons_t *p, const polygon_t *q, const look_t *look, const span_t *span,
      int from, int count, run_t *run)
{
   const UINT32 *pens = p->video->pens;
   int i;

   if (look->texture || look->shade)
      project_run(q, span, from, count, run);
   if (look->texture)
   {
      read_texels(p, look->bank, count, run);
      for (i = 0; i < count; i++)
         run->rgb[i] = pens[(look->pen + ((UINT32)run->u[i] >> look->pen_shift & look->pen_mask)) & (NAMCO22_PENS - 1)];
   }
   else
   {
      const UINT32 rgb = pens[look->pen & (NAMCO22_PENS - 1)];
      for (i = 0; i < count; i++)
      {
         run->rgb[i] = rgb;
         run->u[i]   = 0;
      }
   }
   if (look->shade && look->shade_first)
      shade_run(run, count);
   if (look->fog != 0xFF)
      blend_run(run->rgb, look->fog_rgb, look->fog, count);
   if (look->shade && !look->shade_first)
      shade_run(run, count);
}

/* A Super System 22 has more after it */
static void mix_run(const namco22_polygons_t *p, const look_t *look, int row, int from, int count, UINT32 *rgb)
{
   int i;

   if (look->spot_light)
   {
      const UINT8 *spots = &p->video->spot_light[row + from];
      for (i = 0; i < count; i++)
         rgb[i] = namco22_scale(rgb[i], 0x100u - spots[i]);
   }
   if (look->polygon_fade != 0xFFFFFF)
   {
      const UINT32 r = look->polygon_fade >> 16;
      const UINT32 g = look->polygon_fade >> 8 & 0xFF;
      const UINT32 b = look->polygon_fade & 0xFF;
      for (i = 0; i < count; i++)
         rgb[i] = ((rgb[i] >> 16) * r << 8 & 0xFF0000) | ((rgb[i] >> 8 & 0xFF) * g & 0xFF00) | (rgb[i] & 0xFF) * b >> 8;
   }
   if (look->fade != 0xFF)
      blend_run(rgb, look->fade_rgb, look->fade, count);
}

static void draw_run(namco22_polygons_t *p, const polygon_t *q, const look_t *look, const span_t *span,
      int from, int end)
{
   const int row      = span->y * NAMCO22_WIDTH;
   const int count    = end - from;
   UINT8 *priority    = &p->video->priority[row + from];
   run_t *run         = &p->run;
   int i;

   colour_run(p, q, look, span, from, count, run);
   if (p->memory.super)
   {
      UINT32 *depths = &p->depths[row + from];
      mix_run(p, look, row, from, count, run->rgb);
      for (i = 0; i < count; i++)
         depths[i] = q->depth;
      for (i = 0; i < count; i++)
         priority[i] = (UINT8)((priority[i] & ~NAMCO22_OVER_TEXT) | look->priority);
   }
   else
      memset(priority, look->priority, (size_t)count);
   memcpy(&p->video->image[row + from], run->rgb, (size_t)count * sizeof(*run->rgb));
}

/* One that others are seen through. All that are not have been drawn, and the number of the one at a
 * pixel is in owners. */
static void draw_translucent(namco22_polygons_t *p, const polygon_t *q, const look_t *look, const span_t *span, UINT32 number)
{
   const int row        = span->y * NAMCO22_WIDTH + span->start;
   const int count      = span->end - span->start;
   UINT32 *image        = &p->video->image[row];
   UINT8 *priority      = &p->video->priority[row];
   UINT32 *depths       = &p->depths[row];
   const UINT32 *owners = &p->owners[row];
   run_t *run           = &p->run;
   int i;

   colour_run(p, q, look, span, span->start, count, run);
   mix_run(p, look, span->y * NAMCO22_WIDTH, span->start, count, run->rgb);
   for (i = 0; i < count; i++)
   {
      if (owners[i] > number)
         continue;
      image[i]    = look->all_translucent || (UINT32)run->u[i] == look->alpha_pen
         ? NAMCO22_BLEND(run->rgb[i], image[i], look->alpha) : run->rgb[i];
      depths[i]   = q->depth;
      priority[i] = (UINT8)((priority[i] & ~NAMCO22_OVER_TEXT) | look->priority);
   }
}

/* @number: from 1 on, the farthest first. Returns whether it is one that others are seen through, which
 * is drawn only if @translucent, and the others only if not. */
static bool draw_quad(namco22_polygons_t *p, const polygon_t *q, const mix_t *mix, UINT32 number, bool translucent)
{
   look_t look;
   span_t span;
   int first, end;

   if (!find_rows(q->corner, q->corners, q->top, q->bottom, &first, &end))
      return false;
   get_look(p, q, mix, &look);
   if ((look.alpha != 0xFF) != translucent)
      return !translucent;
   for (span.y = first; span.y < end; span.y++)
   {
      UINT32 *open = p->open[span.y];
      int from, to;

      if ((!translucent && !p->open_count[span.y]) || !find_span(q->corner, q->corners, q->left, q->right, &span))
         continue;
      if (translucent)
      {
         draw_translucent(p, q, &look, &span, number);
         continue;
      }
      for (from = span.start; (to = find_run(open, &from, span.end)) != 0; from = to)
      {
         draw_run(p, q, &look, &span, from, to);
         close_run(open, from, to);
         p->open_count[span.y] = (UINT16)(p->open_count[span.y] - (to - from));
         if (p->owners)
         {
            UINT32 *owners = &p->owners[span.y * NAMCO22_WIDTH];
            int i;
            for (i = from; i < to; i++)
               owners[i] = number;
         }
      }
   }
   return false;
}

/*
 * All quads, of a Super System 22 those that are over the text or the others. The nearest is drawn first, and
 * what is behind another is not. Then those that are not opaque come, the farthest first.
 */
static void draw_quads(namco22_polygons_t *p, const mix_t *mix, bool over_text)
{
   bool translucent = false;
   unsigned i;

   memset(p->open, 0xFF, sizeof(p->open));
   for (i = 0; i < NAMCO22_HEIGHT; i++)
      p->open_count[i] = NAMCO22_WIDTH;
   if (p->owners)
      memset(p->owners, 0, NAMCO22_PIXELS * sizeof(*p->owners));
   for (i = p->count; i-- > 0; )
   {
      const polygon_t *q = &p->quads[p->order[i]];
      if (!mix || ((q->mode & 7) == 1) == over_text)
         translucent |= draw_quad(p, q, mix, i + 1, false);
   }
   if (translucent)
      for (i = 0; i < p->count; i++)
      {
         const polygon_t *q = &p->quads[p->order[i]];
         if (((q->mode & 7) == 1) == over_text)
            draw_quad(p, q, mix, i + 1, true);
      }
}

/******************************************************************************
 Sprites
******************************************************************************/

static INLINE unsigned get_word(const UINT8 *ram, unsigned index)
{
   return (unsigned)ram[index * 2] << 8 | ram[index * 2 + 1];
}

/*
 * Their RAM has at 0 bit 0 for none, and bit 2 for a high resolution, at 2 the first and at 4 the last
 * of them, at 6 and A what is taken off x, and at C off y. The windows are at 200, the lists
 * of tiles at 800, and from 4000 on there are 8 words of each sprite.
 */
void namco22_polygons_add_sprites(namco22_polygons_t *p)
{
   const UINT8 *ram   = p->memory.sprite_ram;
   const bool doubled = !(get_word(ram, 0) & 4);
   const int off_x    = (int)(get_word(ram, 3) + get_word(ram, 5) + 0x2D);
   const int off_y    = (int)(get_word(ram, 6) + (0x2A >> (doubled ? 1 : 0)));
   const unsigned first = get_word(ram, 1);
   const int count    = (int)get_word(ram, 2) - (int)first + 1;
   int i;

   if ((get_word(ram, 0) & 1) || count <= 0 || count >= MAX_SPRITES)
      return;
   for (i = 0; i < count && p->sprite_count < MAX_SPRITES; i++)
   {
      const unsigned words      = 0x2000 + (first + (unsigned)i) * 8;
      const unsigned attributes = (first + (unsigned)i) * 4;
      sprite_t *s               = &p->sprites[p->sprite_count];
      unsigned size, options, window, last;

      if (words + 7 >= 0x4000 || attributes + 3 >= 0x500)
         break;
      s->x      = (int)get_word(ram, words) - off_x;
      s->y      = (int)get_word(ram, words + 1) - off_y;
      s->width  = (int)get_word(ram, words + 2);
      s->height = (int)get_word(ram, words + 3);
      window    = get_word(ram, words + 4);
      size      = get_word(ram, words + 5);
      s->tile   = (int)get_word(ram, words + 6);
      s->alpha  = (UINT8)(get_word(ram, words + 7) >> 8);
      if (!s->width || !s->height)
         continue;
      s->link      = (UINT8)window;
      s->columns   = (UINT8)(size >> 4 & 7 ? size >> 4 & 7 : 8);
      s->rows      = (UINT8)(size & 7 ? size & 7 : 8);
      s->flip_x    = size >> 7 & 1;
      s->flip_y    = size >> 3 & 1;
      options      = get_word(p->memory.sprite_attributes, attributes + 2);
      last         = get_word(p->memory.sprite_attributes, attributes + 3);
      s->depth     = (get_word(p->memory.sprite_attributes, attributes) & 0xFF) << 16
         | get_word(p->memory.sprite_attributes, attributes + 1);
      s->colour    = (UINT8)options;
      s->fog       = (UINT8)last;
      s->fades     = (UINT8)(last >> 15);
      s->over_text = s->fog == 0xFE;

      window       = 0x100 | (window >> 6 & 0x1C);
      s->left      = MAX(0, (int)(INT16)get_word(ram, window) - off_x);
      s->right     = MIN(NAMCO22_WIDTH - 1, (int)(INT16)get_word(ram, window + 1) - off_x);
      s->top       = MAX(0, (int)(INT16)get_word(ram, window + 2) - off_y);
      s->bottom    = MIN(NAMCO22_HEIGHT - 1, (int)(INT16)get_word(ram, window + 3) - off_y);

      if (size & 0x200)             /* from its right, */
         s->x -= s->width * s->columns - 1;
      if (size & 0x100)             /* or the bottom */
         s->y -= s->height * s->rows - 1;
      if (s->flip_y)
      {
         s->y      += s->height * s->rows - 1;
         s->height  = -s->height;
      }
      if (s->flip_x)
      {
         s->x      += s->width * s->columns - 1;
         s->width   = -s->width;
      }
      if (doubled)
      {
         s->height *= 2;
         s->y      *= 2;
      }
      p->sprite_count++;
   }
}

static void draw_sprite(namco22_polygons_t *p, const sprite_t *s, const mix_t *mix)
{
   const UINT32 *pens    = &p->video->pens[(s->colour & 0x7F) << 8];
   /* of a tile: rounded from 16 bits below */
   const int width       = ((INT32)((UINT32)s->width << 16) / 32 * 32 + 0x8000) >> 16;
   const int height      = ((INT32)((UINT32)s->height << 16) / 32 * 32 + 0x8000) >> 16;
   const UINT32 fog      = !(s->colour & 0x80) && s->fog ? 0xFFu - s->fog : 0xFF;
   const UINT32 fade     = (mix->flags & 2) || s->fades ? mix->fade_factor : 0xFF;
   const UINT8 alpha     = (UINT8)(0xFF - s->alpha);
   const bool all        = (s->colour & 0x7Fu) != mix->alpha_colour;
   const UINT8 there     = (UINT8)(NAMCO22_SCENE | (s->over_text ? NAMCO22_OVER_TEXT : 0));
   unsigned offset       = 0;
   int row, column;

   if (s->left > s->right || s->top > s->bottom || !width || !height)
      return;
   for (row = 0; row < s->rows; row++)
      for (column = 0; column < s->columns; column++, offset++)
      {
         const unsigned link = s->link == 0xFF ? offset
            : get_word(p->memory.sprite_ram, (0x400 + offset + s->link * 4u) & 0x3FFF);
         const UINT8 *tile   = &p->memory.sprite_texels[(((unsigned)s->tile + link) & 0x3FFF) * 32 * 32];
         corner_t corners[4];
         span_t span;
         int first, end;

         memset(corners, 0, sizeof(corners));
         corners[0].x = (float)(s->x + column * s->width);
         corners[0].y = (float)(s->y + row * s->height);
         corners[1].x = corners[0].x + (float)width;
         corners[1].y = corners[0].y;
         corners[2].x = corners[1].x;
         corners[2].y = corners[0].y + (float)height;
         corners[3].x = corners[0].x;
         corners[3].y = corners[2].y;
         corners[1].values[0] = 32.0f;
         corners[2].values[0] = 32.0f;
         corners[2].values[1] = 32.0f;
         corners[3].values[1] = 32.0f;
         if (!find_rows(corners, 4, s->top, s->bottom, &first, &end))
            continue;
         for (span.y = first; span.y < end; span.y++)
         {
            const int out = span.y * NAMCO22_WIDTH;
            const UINT8 *line;
            float at, step;
            int v, x;

            if (!find_span(corners, 4, s->left, s->right, &span))
               continue;
            v    = (int)(span.values[1] - s->flip_y);
            line = &tile[MAX(0, MIN(31, v)) * 32];
            at   = (float)(span.values[0] - s->flip_x);
            step = (float)span.steps[0];
            for (x = span.start; x < span.end; x++, at += step)
            {
               const int u        = (int)at;
               const unsigned pen = line[MAX(0, MIN(31, u))];
               UINT32 rgb;

               if (pen == 0xFF)
                  continue;
               rgb = pens[pen];
               if (fog != 0xFF)
                  rgb = NAMCO22_BLEND(rgb, mix->fog, fog);
               if (fade != 0xFF)
                  rgb = NAMCO22_BLEND(rgb, mix->fade, fade);
               p->sprite_rgb[out + x]    = rgb;
               p->sprite_alpha[out + x]  = all || pen == mix->alpha_pen ? alpha : 0xFF;
               p->sprite_depths[out + x] = s->depth;
               p->sprite_there[out + x]  = there;
            }
         }
      }
}

/* Those over the text, or the others, where they are nearer than the polygons */
static void mix_sprites(namco22_polygons_t *p, unsigned over_text)
{
   UINT32 *image   = p->video->image;
   UINT8 *priority = p->video->priority;
   int i;

   for (i = 0; i < NAMCO22_PIXELS; i++)
   {
      const unsigned there = p->sprite_there[i];
      if (!there || (there & NAMCO22_OVER_TEXT) != over_text || p->sprite_depths[i] >= p->depths[i])
         continue;
      image[i]    = p->sprite_alpha[i] == 0xFF ? p->sprite_rgb[i]
         : NAMCO22_BLEND(p->sprite_rgb[i], image[i], p->sprite_alpha[i]);
      priority[i] = (UINT8)((priority[i] & ~NAMCO22_OVER_TEXT) | there);
   }
}

/******************************************************************************
 A Frame
******************************************************************************/

void namco22_polygons_change_fog(namco22_polygons_t *p, unsigned bank)
{
   p->fog_changed[bank] = 1;
}

/*
 * A table has the depth up to which there is each of 256 factors of the fog. Here it is the
 * factor for each depth. A depth that is not after the one before is not looked at.
 */
static void make_fog(namco22_polygons_t *p, unsigned bank)
{
   const UINT16 *table    = &p->memory.cz_banks[bank * NAMCO22_CZ_WORDS];
   UINT8 *fog             = p->fog[bank];
   const unsigned reverse = p->memory.cz_attributes[4] >> (bank * 4) & 2 ? 0xFF : 0;
   unsigned nearest       = NAMCO22_CZ_DEPTHS;
   unsigned near_factor   = reverse;
   unsigned farthest      = 0;
   unsigned far_factor    = reverse ^ 0xFF;
   unsigned previous      = 0;
   unsigned i;

   for (i = 0; i < NAMCO22_CZ_WORDS; i++)
   {
      const unsigned factor = i ^ reverse;
      const unsigned depth  = MIN(table[factor], NAMCO22_CZ_DEPTHS);

      if (i)
      {
         if (previous >= depth)
            continue;
         memset(&fog[previous], (int)factor, depth - previous);
      }
      if (depth < nearest)
      {
         nearest     = depth;
         near_factor = factor;
      }
      if (depth > farthest)
      {
         farthest   = depth;
         far_factor = factor;
      }
      previous = depth;
   }
   memset(fog, (int)near_factor, nearest);
   memset(&fog[farthest], (int)far_factor, NAMCO22_CZ_DEPTHS - farthest);
}

/* The farthest first, and of those at one depth the one that came last: three passes, a byte of the
 * depth each */
static void sort_quads(namco22_polygons_t *p)
{
   UINT32 *from = p->order;
   UINT32 *to   = p->spare;
   unsigned i, shift;

   for (i = 0; i < p->count; i++)
      from[i] = p->count - 1 - i;
   for (shift = 0; shift < 24; shift += 8)
   {
      UINT32 starts[256];
      UINT32 sum    = 0;
      UINT32 *other = from;

      memset(starts, 0, sizeof(starts));
      for (i = 0; i < p->count; i++)
         starts[p->quads[i].depth >> shift & 0xFF]++;
      for (i = 256; i-- > 0; )
      {
         const UINT32 count = starts[i];
         starts[i]          = sum;
         sum               += count;
      }
      for (i = 0; i < p->count; i++)
         to[starts[p->quads[from[i]].depth >> shift & 0xFF]++] = from[i];
      from = to;
      to   = other;
   }
   p->order = from;
   p->spare = to;
}

/*
 * First all that is behind the text, then the rest. In each the polygons come first, then the
 * sprites where they are nearer. Of those the first of the list is on top, and what is under it is
 * not seen through it.
 */
static void draw_super(namco22_polygons_t *p)
{
   mix_t mix;
   unsigned i, over;

   read_mix(p, &mix);
   if (p->sprite_count)
   {
      memset(p->sprite_there, 0, NAMCO22_PIXELS);
      for (i = p->sprite_count; i-- > 0; )
         draw_sprite(p, &p->sprites[i], &mix);
   }
   for (over = 0; over < 2; over++)
   {
      memset(p->depths, 0xFF, NAMCO22_PIXELS * sizeof(*p->depths));
      draw_quads(p, &mix, over != 0);
      if (p->sprite_count)
         mix_sprites(p, over);
   }
}

void namco22_polygons_draw(namco22_polygons_t *p, bool skip)
{
   unsigned i;

   if (p->memory.super)
      for (i = 0; i < NAMCO22_CZ_BANKS; i++)
         if (p->fog_changed[i])
         {
            make_fog(p, i);
            p->fog_changed[i] = 0;
         }
   if (!skip)
   {
      sort_quads(p);
      if (p->memory.super)
         draw_super(p);
      else
         draw_quads(p, NULL, false);
   }
   p->count        = 0;
   p->sprite_count = 0;
}

/******************************************************************************
 Setup, States
******************************************************************************/

void namco22_polygons_skip_commands(namco22_polygons_t *p, bool skip)
{
   p->skip_commands = skip;
}

void namco22_polygons_reset(namco22_polygons_t *p)
{
   memset(&p->slave, 0, sizeof(p->slave));
   set_identity(p->slave.view);
   memset(p->fog, 0, sizeof(p->fog));
   memset(p->fog_changed, 1, sizeof(p->fog_changed));
   p->count        = 0;
   p->sprite_count = 0;
}

namco22_polygons_t *namco22_polygons_create(const namco22_polygons_memory_t *memory, namco22_video_t *video)
{
   namco22_polygons_t *p = (namco22_polygons_t *)calloc(1, sizeof(*p));
   unsigned turns, y, x;

   if (!p)
      return NULL;
   p->memory = *memory;
   p->video  = video;
   p->quads  = (polygon_t *)malloc(MAX_QUADS * sizeof(*p->quads));
   p->order  = (UINT32 *)malloc(2 * MAX_QUADS * sizeof(*p->order));
   if (memory->super)
      p->depths = (UINT32 *)malloc(NAMCO22_PIXELS * (4 * sizeof(*p->depths) + 2));
   if (!p->quads || !p->order || (memory->super && !p->depths))
   {
      namco22_polygons_free(p);
      return NULL;
   }
   p->spare = p->order + MAX_QUADS;
   if (memory->super)
   {
      p->sprite_depths = p->depths + NAMCO22_PIXELS;
      p->sprite_rgb    = p->sprite_depths + NAMCO22_PIXELS;
      p->owners        = p->sprite_rgb + NAMCO22_PIXELS;
      p->sprite_alpha  = (UINT8 *)(p->owners + NAMCO22_PIXELS);
      p->sprite_there  = p->sprite_alpha + NAMCO22_PIXELS;
   }

   /* Bit 2 mirrors a tile, bit 1 has it upside down, and then bit 3 swaps x and y */
   for (turns = 0; turns < 16; turns++)
      for (y = 0; y < 16; y++)
         for (x = 0; x < 16; x++)
         {
            const unsigned to_x = turns & 4 ? 15 - x : x;
            const unsigned to_y = turns & 2 ? 15 - y : y;
            p->texel[turns][y << 4 | x] = (UINT8)(turns & 8 ? to_x << 4 | to_y : to_y << 4 | to_x);
         }
   namco22_polygons_reset(p);
   return p;
}

void namco22_polygons_free(namco22_polygons_t *p)
{
   if (!p)
      return;
   free(p->quads);
   free(MIN(p->order, p->spare ? p->spare : p->order));
   free(p->depths);
   free(p);
}

void namco22_polygons_save_state(const namco22_polygons_t *p, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 22 Polygons", "");
   blockfile_write(file, &p->slave, sizeof(p->slave));
   if (p->memory.super)
   {
      blockfile_write(file, p->fog, sizeof(p->fog));
      blockfile_write(file, p->fog_changed, sizeof(p->fog_changed));
   }
}

void namco22_polygons_load_state(namco22_polygons_t *p, blockfile_t *file)
{
   if (!blockfile_find_block(file, "Namco System 22 Polygons"))
      return;
   blockfile_read(file, &p->slave, sizeof(p->slave));
   if (p->memory.super)
   {
      blockfile_read(file, p->fog, sizeof(p->fog));
      blockfile_read(file, p->fog_changed, sizeof(p->fog_changed));
   }
   p->count        = 0;
   p->sprite_count = 0;
}
