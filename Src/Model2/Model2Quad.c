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

#include "Model2Quad.h"

#define TOLERANCE    0.25    /* texels or pixels */
#define MOST_DIVIDED 8       /* times */
#define SHORT_EDGE   4.0     /* pixels. It is not divided. */
#define BEHIND       1e-7    /* corners that are closer to the plane of the eye have no place on the screen */

/* Twice the area of a triangle */
static double area_of(const double *x, const double *y, int a, int b, int c)
{
   return (x[b] - x[a]) * (y[c] - y[a]) - (x[c] - x[a]) * (y[b] - y[a]);
}

bool model2_quad_init(model2_quad_t *quad, const float (*corners)[5], const float *view)
{
   const double *x = quad->x;
   const double *y = quad->y;
   double p[4][3];
   double areas[4];
   double area, most = 0.0, x1, y1, x2, y2;
   int i, k;

   for (i = 0; i < 4; i++)
   {
      const double w = corners[i][2];

      if (!(fabs(w) > BEHIND))
         return false;
      quad->x[i]     = corners[i][0] / w;
      quad->y[i]     = corners[i][1] / w;
      quad->sign[i]  = w < 0.0 ? -1.0 : 1.0;
      p[i][0]        = 1.0 / w;
      p[i][1]        = corners[i][3] / w;
      p[i][2]        = corners[i][4] / w;
   }

   for (i = 0; i < 4; i++)
      quad->view[i]  = view[i];

   /* It has to turn to the same side at each corner. Those behind the eye are seen the other way round. */
   for (i = 0; i < 4; i++)
   {
      const int b   = (i + 1) & 3;
      const int c   = (i + 2) & 3;

      areas[i]      = area_of(x, y, i, b, c) * quad->sign[i] * quad->sign[b] * quad->sign[c];
   }
   if (!(areas[0] > 0.0 && areas[1] > 0.0 && areas[2] > 0.0 && areas[3] > 0.0)
         && !(areas[0] < 0.0 && areas[1] < 0.0 && areas[2] < 0.0 && areas[3] < 0.0))
      return false;

   area             = area_of(x, y, 0, 1, 2);
   x1               = x[1] - x[0];
   y1               = y[1] - y[0];
   x2               = x[2] - x[0];
   y2               = y[2] - y[0];
   for (k = 0; k < 3; k++)
   {
      const double p1 = p[1][k] - p[0][k];
      const double p2 = p[2][k] - p[0][k];

      quad->at[k]     = p[0][k];
      quad->across[k] = (p1 * y2 - p2 * y1) / area;
      quad->down[k]   = (p2 * x1 - p1 * x2) / area;
      quad->apart[k]  = p[3][k] - (p[0][k] + quad->across[k] * (x[3] - x[0]) + quad->down[k] * (y[3] - y[0]));
   }

   /* What that is in texels, where it is the most. A quarter of it is what a crease has. */
   for (i = 0; i < 4; i++)
      for (k = 1; k < 3; k++)
      {
         const double texels = fabs((quad->apart[k] - p[i][k] / p[i][0] * quad->apart[0]) / p[i][0]);

         if (texels > most)
            most    = texels;
      }
   return most > 4.0 * TOLERANCE && most < 1e9;
}

void model2_quad_at(const model2_quad_t *quad, model2_point_t *point)
{
   const double across = point->x - quad->x[0];
   const double down   = point->y - quad->y[0];
   double x[4], y[4], far_off[4], half[4];     /* the tangents of half the angles between corners */
   double sum          = 0.0;
   double weight       = 0.0;
   int i, k;

   for (i = 0; i < 4; i++)
   {
      x[i]             = quad->x[i] - point->x;
      y[i]             = quad->y[i] - point->y;
      far_off[i]       = sqrt(x[i] * x[i] + y[i] * y[i]) * quad->sign[i];
   }
   for (i = 0; i < 4; i++)
   {
      const double area  = x[i] * y[(i + 1) & 3] - y[i] * x[(i + 1) & 3];
      const double along = x[i] * x[(i + 1) & 3] + y[i] * y[(i + 1) & 3];
      const double both  = far_off[i] * far_off[(i + 1) & 3];

      if (far_off[i] == 0.0)             /* at a corner */
      {
         weight          = i == 3 ? 1.0 : 0.0;
         break;
      }
      if (area == 0.0 && both * along < 0.0)   /* on an edge */
      {
         weight          = i == 2 ? far_off[2] / (far_off[2] + far_off[3]) : i == 3 ? far_off[0] / (far_off[3] + far_off[0]) : 0.0;
         break;
      }
      /* One of the two is exact if the other is a small difference */
      half[i]            = both * along > 0.0 ? area / (both + along) : area != 0.0 ? (both - along) / area : 0.0;
   }
   if (i == 4)
   {
      for (i = 0; i < 4; i++)
      {
         weight        = (half[(i + 3) & 3] + half[i]) / far_off[i];
         sum          += weight;
      }
      /* That of the fourth is the last */
      weight          /= sum;
   }
   for (k = 0; k < 3; k++)
      point->p[k]      = quad->at[k] + quad->across[k] * across + quad->down[k] * down + quad->apart[k] * weight;
}

/* The middle of an edge, if it has to be divided there: it is half way in space, not on the
 * screen. Edges are always seen from the same end, so that all triangles have the same
 * result. */
static bool find_middle(const model2_quad_t *quad, const model2_point_t *a, const model2_point_t *b, model2_point_t *middle)
{
   const float *view   = quad->view;
   double off          = 0.0;
   double texels       = 0.0;
   double across, down, pixels, part, detail;
   int k;

   if (a->x > b->x || (a->x == b->x && a->y > b->y))
   {
      const model2_point_t *other = a;

      a                = b;
      b                = other;
   }
   if (b->x < view[0] || a->x > view[2] || (a->y < view[1] && b->y < view[1]) || (a->y > view[3] && b->y > view[3]))
      return false;
   across              = b->x - a->x;
   down                = b->y - a->y;
   pixels              = sqrt(across * across + down * down);
   if (pixels < SHORT_EDGE)
      return false;

   part                = a->p[0] / (a->p[0] + b->p[0]);
   middle->x           = a->x + across * part;
   middle->y           = a->y + down * part;
   model2_quad_at(quad, middle);
   for (k = 1; k < 3; k++)
   {
      const double from  = a->p[k] / a->p[0];
      const double to    = b->p[k] / b->p[0];
      const double error = fabs((from + to) * 0.5 - middle->p[k] / middle->p[0]);

      if (error > off)
         off           = error;
      if (fabs(to - from) > texels)
         texels        = fabs(to - from);
   }
   detail              = texels / pixels;
   return off > TOLERANCE * (detail > 1.0 ? detail : 1.0);
}

typedef struct division
{
   const model2_quad_t *quad;
   model2_point_t (*to)[3];
   unsigned count, room;
} division_t;

static void divide(division_t *d, const model2_point_t *a, const model2_point_t *b, const model2_point_t *c, int times, unsigned others)
{
   const model2_point_t *corners[4];
   model2_point_t middle[3];
   const model2_point_t *ab = &middle[0];
   const model2_point_t *bc = &middle[1];
   const model2_point_t *ca = &middle[2];
   int split = 0;
   int i;

   corners[0] = a;
   corners[1] = b;
   corners[2] = c;
   corners[3] = a;
   /* Each of the others that wait for their turn needs a place, too */
   if (times < MOST_DIVIDED && d->count + others + 4 <= d->room)
      for (i = 0; i < 3; i++)
         split |= (find_middle(d->quad, corners[i], corners[i + 1], &middle[i]) ? 1 : 0) << i;
   times++;
   switch (split)
   {
      case 0:
         d->to[d->count][0]   = *a;
         d->to[d->count][1]   = *b;
         d->to[d->count++][2] = *c;
         break;
      case 1:
         divide(d, a, ab, c, times, others + 1);
         divide(d, ab, b, c, times, others);
         break;
      case 2:
         divide(d, b, bc, a, times, others + 1);
         divide(d, bc, c, a, times, others);
         break;
      case 4:
         divide(d, c, ca, b, times, others + 1);
         divide(d, ca, a, b, times, others);
         break;
      case 3:
         divide(d, ab, b, bc, times, others + 2);
         divide(d, a, ab, bc, times, others + 1);
         divide(d, a, bc, c, times, others);
         break;
      case 6:
         divide(d, bc, c, ca, times, others + 2);
         divide(d, b, bc, ca, times, others + 1);
         divide(d, b, ca, a, times, others);
         break;
      case 5:
         divide(d, ca, a, ab, times, others + 2);
         divide(d, c, ca, ab, times, others + 1);
         divide(d, c, ab, b, times, others);
         break;
      default:
         divide(d, a, ab, ca, times, others + 3);
         divide(d, ab, b, bc, times, others + 2);
         divide(d, ca, bc, c, times, others + 1);
         divide(d, ab, bc, ca, times, others);
         break;
   }
}

unsigned model2_quad_divide(const model2_quad_t *quad, const model2_point_t *corners, model2_point_t (*to)[3], unsigned room)
{
   division_t d;

   d.quad  = quad;
   d.to    = to;
   d.count = 0;
   d.room  = room;
   if (room)
      divide(&d, &corners[0], &corners[1], &corners[2], 0, 0);
   return d.count;
}
