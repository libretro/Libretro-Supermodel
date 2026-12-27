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
 * Model2Quad.h
 *
 * Polygons of the Sega Model 2 with four corners that no plane goes through.
 *
 * 1 / distance and the texture coordinates over the distance change evenly over the screen
 * if a polygon is flat and so is its texture on it. Three corners are enough then. Many
 * have a texture that is wider at one end, though: markings on a road that bends. Drawn as
 * two triangles, these have a crease from corner to corner. Here all four corners weigh in
 * at every pixel, by mean value coordinates, as with the quads of the Model 3. Along the
 * edges it is the same as with triangles.
 *
 * The weights of the corners add up to 1 and give a plane where there is one, so that all
 * of it is the plane through the first three corners, and how far the fourth is from
 * it, by its weight.
 */

#ifndef INCLUDED_MODEL2QUAD_H
#define INCLUDED_MODEL2QUAD_H

#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MODEL2_EDGES   2048
#define MODEL2_NEAREST (1.0f / 16384.0f) /* w: as close to the eye as anything is drawn */

/* A place on the screen, how far it is, and texels */
typedef struct model2_point
{
   double x, y;
   double w;
   double u, v;
} model2_point_t;

/* An edge between two triangles that is divided */
typedef struct model2_edge
{
   model2_point_t middle;
   double off;                        /* how far it was from right there, in tolerances */
   struct model2_edge *halves[2];     /* the left one first, or the upper. NULL if they are whole */
   bool is_known;                     /* what the halves are */
} model2_edge_t;

typedef struct model2_quad
{
   double x[4], y[4];                 /* the corners on the screen, */
   double sign[4];                    /* -1 if behind the eye */
   /* 1 / w, u / w and v / w: at the first corner, by the column and line, and how far the
    * fourth corner is from that */
   double at[3], across[3], down[3], apart[3];
   const float *view;                 /* left, top, right, bottom: what is seen */
   model2_edge_t diagonal;            /* from the first corner to the third, */
   bool has_diagonal;                 /* unless a part of the quad is closer than what is drawn */
   unsigned used;                     /* of the edges that model2_quad_divide() gets */
} model2_quad_t;

/* @corners: x, y and w of each, pixels once divided by w, and texels. @view stays where it
 * is. False if two triangles are as good, or all there is: it is as good as flat, or it does
 * not turn to the same side at all of its corners. */
bool model2_quad_init(model2_quad_t *quad, const float *const corners[4], const float *view);

/* 1 / w, u / w and v / w at a place on the screen */
void model2_quad_at(const model2_quad_t *quad, double x, double y, double *values);

/* Gets a triangle. Corners that model2_quad_divide() was called with are these themselves. */
typedef void (*model2_quad_put_t)(void *object, const model2_point_t *a, const model2_point_t *b, const model2_point_t *c);

/*
 * Divides a triangle that is part of the quad until its pieces are right to a quarter of a
 * texel or pixel. An edge is divided by what is known of the edge alone, so that there is no
 * gap between triangles that share it, and those along the outline of the quad are not. All
 * of it is before the eye.
 *
 * @inside: the edges that are not on the outline. 1: from the first to the second corner, 2: to
 * the third, 4: back to the first. @edges: room for MODEL2_EDGES, the same for all of a quad.
 * @most: triangles that there may be.
 */
void model2_quad_divide(model2_quad_t *quad, const model2_point_t *corners, unsigned inside, model2_edge_t *edges, unsigned most,
      model2_quad_put_t put, void *object);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL2QUAD_H */
