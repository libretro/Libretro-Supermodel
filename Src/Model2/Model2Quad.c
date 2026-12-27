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
 * Model2Quad.c
 *
 * Quads of the Sega Model 2 that are not flat: see Model2Quad.h.
 */

#include <math.h>
#include <stddef.h>

#include <retro_inline.h>

#include "Model2Quad.h"

#define TOLERANCE    0.25    /* texels or pixels */
#define MOST_DIVIDED 8       /* times */
#define ENOUGH       2.5     /* tolerances. Both halves of an edge have about a quarter of its error. */
#define SHORT_EDGE   4.0     /* pixels. It is not divided. */
#define BEHIND       1e-7    /* corners that are closer to the plane of the eye have no place on the screen */

/* A normal to the plane through the eye and two corners */
static INLINE void normal_of(const float *a, const float *b, double *normal)
{
   normal[0] = (double)a[1] * b[2] - (double)a[2] * b[1];
   normal[1] = (double)a[2] * b[0] - (double)a[0] * b[2];
   normal[2] = (double)a[0] * b[1] - (double)a[1] * b[0];
}

#define TURN(normal, c) ((normal)[0] * (c)[0] + (normal)[1] * (c)[1] + (normal)[2] * (c)[2])

/* How much of the fourth corner there is in a place */
static double weight_of(const model2_quad_t *quad, double at_x, double at_y)
{
   double x[4], y[4], far_off[4];
   double over[4], under[4];          /* the tangents of half the angles between corners */
   double under01, under23, far01, far23, half0, half1, half2, half3, weight, others;
   int i;

   for (i = 0; i < 4; i++)
   {
      x[i]              = quad->x[i] - at_x;
      y[i]              = quad->y[i] - at_y;
      far_off[i]        = sqrt(x[i] * x[i] + y[i] * y[i]) * quad->sign[i];
      if (far_off[i] == 0.0)          /* at a corner */
         return i == 3 ? 1.0 : 0.0;
   }
   for (i = 0; i < 4; i++)
   {
      const int next     = (i + 1) & 3;
      const double area  = x[i] * y[next] - y[i] * x[next];
      const double along = x[i] * x[next] + y[i] * y[next];
      const double both  = far_off[i] * far_off[next];

      /* One of the two is exact if the other is a small difference */
      if (both * along > 0.0)
      {
         over[i]         = area;
         under[i]        = both + along;
      }
      else if (area != 0.0)
      {
         over[i]         = both - along;
         under[i]        = area;
      }
      else                            /* on an edge */
         return i == 2 ? far_off[2] / (far_off[2] + far_off[3]) : i == 3 ? far_off[0] / (far_off[3] + far_off[0]) : 0.0;
   }

   /* The weight of a corner is the sum of the two at it, by the distance. All are times the
    * same here, so that there is one division. */
   under01 = under[0] * under[1];
   under23 = under[2] * under[3];
   far01   = far_off[0] * far_off[1];
   far23   = far_off[2] * far_off[3];
   half0   = over[0] * under[1] * under23;
   half1   = over[1] * under[0] * under23;
   half2   = over[2] * under[3] * under01;
   half3   = over[3] * under[2] * under01;
   weight  = (half2 + half3) * far_off[2] * far01;
   others  = (half3 + half0) * far_off[1] * far23 + (half0 + half1) * far_off[0] * far23 + (half1 + half2) * far_off[3] * far01;
   return weight / (weight + others);
}

void model2_quad_at(const model2_quad_t *quad, double x, double y, double *values)
{
   const double across = x - quad->x[0];
   const double down   = y - quad->y[0];
   const double weight = weight_of(quad, x, y);
   int k;

   for (k = 0; k < 3; k++)
      values[k]        = quad->at[k] + quad->across[k] * across + quad->down[k] * down + quad->apart[k] * weight;
}

/* Edges are always seen from the same end, so that all triangles have the same result */
static INLINE bool is_from_right(const model2_point_t *a, const model2_point_t *b)
{
   return a->x > b->x || (a->x == b->x && a->y > b->y);
}

/* The middle of an edge, if it has to be divided there: it is half way in space, not on the
 * screen */
static bool find_middle(const model2_quad_t *quad, const model2_point_t *a, const model2_point_t *b, model2_edge_t *edge)
{
   const float *view      = quad->view;
   model2_point_t *middle = &edge->middle;
   double values[3];
   double across, down, pixels, part, off, texels, u, v;

   if (is_from_right(a, b))
   {
      const model2_point_t *other = a;

      a              = b;
      b              = other;
   }
   if (b->x < view[0] || a->x > view[2] || (a->y < view[1] && b->y < view[1]) || (a->y > view[3] && b->y > view[3]))
      return false;
   across            = b->x - a->x;
   down              = b->y - a->y;
   pixels            = across * across + down * down;
   if (pixels < SHORT_EDGE * SHORT_EDGE)
      return false;

   part              = b->w / (a->w + b->w);
   middle->x         = a->x + across * part;
   middle->y         = a->y + down * part;
   model2_quad_at(quad, middle->x, middle->y, values);
   middle->w         = 1.0 / values[0];
   middle->u         = values[1] * middle->w;
   middle->v         = values[2] * middle->w;
   u                 = fabs((a->u + b->u) * 0.5 - middle->u);
   v                 = fabs((a->v + b->v) * 0.5 - middle->v);
   off               = (u > v ? u : v) * (1.0 / TOLERANCE);
   if (!(off > 1.0))
      return false;
   /* Where there is more than a texel in a pixel, pixels count */
   u                 = fabs(b->u - a->u);
   v                 = fabs(b->v - a->v);
   texels            = u > v ? u : v;
   if (texels * texels > pixels)
      off           *= sqrt(pixels) / texels;
   edge->off         = off;
   edge->is_known    = false;
   return off > 1.0;
}

bool model2_quad_init(model2_quad_t *quad, const float *const corners[4], const float *view)
{
   double normal01[3], normal23[3];
   double turns0, turns1, turns2, turns3;
   double last         = corners[3][2];
   double apart[3];
   double most         = 0.0;
   double x1, y1, x2, y2, area;
   bool is_seen        = true;
   int i, k;

   /* The determinants of three corners, all but the fourth, the first, the second and the
    * third: twice the area on the screen, times all of their w. It has to turn to the same
    * side at each corner. */
   normal_of(corners[0], corners[1], normal01);
   normal_of(corners[2], corners[3], normal23);
   turns0              = TURN(normal01, corners[2]);
   turns1              = TURN(normal23, corners[1]);
   turns2              = TURN(normal23, corners[0]);
   turns3              = TURN(normal01, corners[3]);
   if (!(turns0 > 0.0 && turns1 > 0.0 && turns2 > 0.0 && turns3 > 0.0)
         && !(turns0 < 0.0 && turns1 < 0.0 && turns2 < 0.0 && turns3 < 0.0))
      return false;

   /* The fourth corner is a sum of the others, with 1 and the texels as well if it is flat.
    * What it is apart, times the first determinant: */
   apart[0]            = turns0 - turns1 + turns2 - turns3;
   for (k = 1; k < 3; k++)
      apart[k]         = corners[3][2 + k] * turns0 - corners[0][2 + k] * turns1 + corners[1][2 + k] * turns2
         - corners[2][2 + k] * turns3;
   /* In texels, where it is the most. The creases of triangles have less than half of that. */
   for (i = 0; i < 4; i++)
      for (k = 1; k < 3; k++)
      {
         const double texels = fabs((apart[k] - corners[i][2 + k] * apart[0]) * corners[i][2]);

         if (texels > most)
            most       = texels;
      }
   if (!(most > 2.0 * TOLERANCE * fabs(turns0 * last)))
      return false;

   /* Most are small, or far away. There, that is less than what a pixel has. */
   if (corners[0][2] >= MODEL2_NEAREST && corners[2][2] >= MODEL2_NEAREST)
   {
      const double over  = 1.0 / ((double)corners[0][2] * corners[2][2]);
      const double u     = fabs((double)corners[2][3] - corners[0][3]);
      const double v     = fabs((double)corners[2][4] - corners[0][4]);
      const double limit = TOLERANCE * (u > v ? u : v) * turns0 * last;

      x1               = ((double)corners[2][0] * corners[0][2] - (double)corners[0][0] * corners[2][2]) * over;
      y1               = ((double)corners[2][1] * corners[0][2] - (double)corners[0][1] * corners[2][2]) * over;
      area             = x1 * x1 + y1 * y1;
      if (corners[1][2] >= MODEL2_NEAREST && corners[3][2] >= MODEL2_NEAREST
            && (area < SHORT_EDGE * SHORT_EDGE || most * most * area < limit * limit))
         return false;
   }

   for (i = 0; i < 4; i++)
   {
      const double w   = corners[i][2];

      if (!(fabs(w) > BEHIND))
         return false;
      quad->x[i]       = corners[i][0] / w;
      quad->y[i]       = corners[i][1] / w;
      quad->sign[i]    = w < 0.0 ? -1.0 : 1.0;
      if (w < MODEL2_NEAREST)
         is_seen       = false;
   }
   quad->view          = view;
   x1                  = quad->x[1] - quad->x[0];
   y1                  = quad->y[1] - quad->y[0];
   x2                  = quad->x[2] - quad->x[0];
   y2                  = quad->y[2] - quad->y[0];
   area                = 1.0 / (x1 * y2 - x2 * y1);
   last                = 1.0 / (turns0 * last);
   for (k = 0; k < 3; k++)
   {
      const double p0  = (k ? corners[0][2 + k] : 1.0) / corners[0][2];
      const double p1  = (k ? corners[1][2 + k] : 1.0) / corners[1][2] - p0;
      const double p2  = (k ? corners[2][2 + k] : 1.0) / corners[2][2] - p0;

      quad->at[k]      = p0;
      quad->across[k]  = (p1 * y2 - p2 * y1) * area;
      quad->down[k]    = (p2 * x1 - p1 * x2) * area;
      quad->apart[k]   = apart[k] * last;
   }

   quad->used          = 0;
   quad->has_diagonal  = is_seen;
   if (is_seen)
   {
      model2_point_t ends[2];

      for (i = 0; i < 2; i++)
      {
         ends[i].x     = quad->x[2 * i];
         ends[i].y     = quad->y[2 * i];
         ends[i].w     = corners[2 * i][2];
         ends[i].u     = corners[2 * i][3];
         ends[i].v     = corners[2 * i][4];
      }
      return find_middle(quad, &ends[0], &ends[1], &quad->diagonal);
   }
   return true;
}

typedef struct division
{
   model2_quad_t *quad;
   model2_edge_t *edges;
   model2_quad_put_t put;
   void *object;
   unsigned count, most;
} division_t;

/* NULL if it stays whole */
static model2_edge_t *new_edge(division_t *d, const model2_point_t *a, const model2_point_t *b)
{
   model2_quad_t *quad = d->quad;

   if (quad->used == MODEL2_EDGES || !find_middle(quad, a, b, &d->edges[quad->used]))
      return NULL;
   return &d->edges[quad->used++];
}

/* The halves of an edge from @a to @b, in that order */
static void get_halves(division_t *d, const model2_point_t *a, const model2_point_t *b, model2_edge_t *edge, model2_edge_t **halves)
{
   const int first       = is_from_right(a, b);

   if (!edge->is_known)
   {
      edge->is_known     = true;
      edge->halves[0]    = NULL;
      edge->halves[1]    = NULL;
      /* Close to the plane of the eye, a half may be as bad as all of it */
      if (edge->off > ENOUGH || !d->quad->has_diagonal)
      {
         edge->halves[first]     = new_edge(d, a, &edge->middle);
         edge->halves[1 - first] = new_edge(d, &edge->middle, b);
      }
   }
   halves[0]             = edge->halves[first];
   halves[1]             = edge->halves[1 - first];
}

/* @ab, @bc, @ca: the edges, if they are divided. @left: how often it can still be. @others:
 * triangles that wait for their turn. Each needs a place, too. */
static void divide(division_t *d, const model2_point_t *a, const model2_point_t *b, const model2_point_t *c, model2_edge_t *ab,
      model2_edge_t *bc, model2_edge_t *ca, int left, unsigned others)
{
   model2_edge_t *halves[6];          /* from a on, all the way round */
   model2_edge_t *across[3];          /* the lines between the middles: ab to bc, bc to ca, ca to ab */

   if (!(ab || bc || ca) || !left || d->count + others + 4 > d->most)
   {
      d->count++;
      d->put(d->object, a, b, c);
      return;
   }
   /* The first edge is divided, and the last only if all are */
   if (!ab || (ca && !bc))
   {
      if (ab || !bc)
         divide(d, c, a, b, ca, ab, bc, left, others);
      else
         divide(d, b, c, a, bc, ca, ab, left, others);
      return;
   }
   left--;
   get_halves(d, a, b, ab, &halves[0]);
   if (!bc)
   {
      across[0] = new_edge(d, &ab->middle, c);
      divide(d, a, &ab->middle, c, halves[0], across[0], NULL, left, others + 1);
      divide(d, &ab->middle, b, c, halves[1], NULL, across[0], left, others);
      return;
   }
   get_halves(d, b, c, bc, &halves[2]);
   across[0]    = new_edge(d, &ab->middle, &bc->middle);
   if (!ca)
   {
      across[1] = new_edge(d, a, &bc->middle);
      divide(d, &ab->middle, b, &bc->middle, halves[1], halves[2], across[0], left, others + 2);
      divide(d, a, &ab->middle, &bc->middle, halves[0], across[0], across[1], left, others + 1);
      divide(d, a, &bc->middle, c, across[1], halves[3], NULL, left, others);
      return;
   }
   get_halves(d, c, a, ca, &halves[4]);
   across[1]    = new_edge(d, &bc->middle, &ca->middle);
   across[2]    = new_edge(d, &ca->middle, &ab->middle);
   divide(d, a, &ab->middle, &ca->middle, halves[0], across[2], halves[5], left, others + 3);
   divide(d, &ab->middle, b, &bc->middle, halves[1], halves[2], across[0], left, others + 2);
   divide(d, &ca->middle, &bc->middle, c, across[1], halves[3], halves[4], left, others + 1);
   divide(d, &ab->middle, &bc->middle, &ca->middle, across[0], across[1], across[2], left, others);
}

void model2_quad_divide(model2_quad_t *quad, const model2_point_t *corners, unsigned inside, model2_edge_t *edges, unsigned most,
      model2_quad_put_t put, void *object)
{
   model2_edge_t *known[3];
   division_t d;
   int i;

   d.quad   = quad;
   d.edges  = edges;
   d.put    = put;
   d.object = object;
   d.count  = 0;
   d.most   = most;
   for (i = 0; i < 3; i++)
      known[i] = !(inside & (1u << i)) ? NULL : quad->has_diagonal ? &quad->diagonal
         : new_edge(&d, &corners[i], &corners[i < 2 ? i + 1 : 0]);
   divide(&d, &corners[0], &corners[1], &corners[2], known[0], known[1], known[2], MOST_DIVIDED, 0);
}
