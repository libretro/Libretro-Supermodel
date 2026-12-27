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

/* A place on the screen, with 1 / w, u / w and v / w there */
typedef struct model2_point
{
   double x, y;
   double p[3];
} model2_point_t;

typedef struct model2_quad
{
   double x[4], y[4];                 /* the corners on the screen, */
   double sign[4];                    /* -1 if behind the eye */
   double at[3], across[3], down[3];  /* the plane: at the first corner, by the column and line */
   double apart[3];                   /* of the fourth corner from it */
   float view[4];                     /* left, top, right, bottom: what is seen */
} model2_quad_t;

/* @corners: x, y and w of each, pixels once divided by w, and texels. False if triangles
 * are as good, or all there is: it is flat, or it does not turn to the same side at all of
 * its corners. */
bool model2_quad_init(model2_quad_t *quad, const float (*corners)[5], const float *view);

/* Fills in the rest of a place that has x and y */
void model2_quad_at(const model2_quad_t *quad, model2_point_t *point);

/*
 * Divides a triangle that is part of the quad until its pieces are right to a quarter of a
 * texel or pixel. An edge is divided by what is known of the edge alone, so that there is no
 * gap between triangles that share it, and those along the outline of the quad are not. All
 * of it is before the eye.
 *
 * Gives the number of triangles that @to has then, of @room at most.
 */
unsigned model2_quad_divide(const model2_quad_t *quad, const model2_point_t *corners, model2_point_t (*to)[3], unsigned room);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL2QUAD_H */
