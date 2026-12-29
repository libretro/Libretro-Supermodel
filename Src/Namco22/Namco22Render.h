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
 * Namco22Render.h
 *
 * The picture of the Namco System 22 on a GPU, at any resolution: the polygons, sprites and text that
 * Namco22Polygons.c and Namco22Video.c have for a frame. At the resolution of the board it is the picture that they
 * draw themselves, but for what is on the edge between two pixels or texels, and one step of a colour where
 * others are seen through it.
 */

#ifndef INCLUDED_NAMCO22RENDER_H
#define INCLUDED_NAMCO22RENDER_H

#include <boolean.h>

#include "Graphics/RHI/rhi.h"
#include "Graphics/Render3D.h"
#include "Namco22Polygons.h"
#include "Namco22Video.h"

/* What there is to draw. It stays with the machine. */
typedef struct namco22_scene
{
   namco22_polygons_t *polygons;
   namco22_video_t *video;
} namco22_scene_t;

/* @rhi: NULL for OpenGL, whose context has to be current. Only the callbacks of @render that have to do with the
 * display and its object are set. False if the GPU can't do it. */
bool namco22_render_create(render3d_t *render, const rhi_backend_t *rhi, bool wide_screen);

/* From now on it draws these */
void namco22_render_attach(void *object, const namco22_scene_t *scene, bool super);

/* A frame, after namco22_video_prepare() and namco22_polygons_draw() */
void namco22_render_draw(void *object);

#endif  /* INCLUDED_NAMCO22RENDER_H */
