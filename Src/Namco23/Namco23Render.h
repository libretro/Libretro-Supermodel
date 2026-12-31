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
 * Namco23Render.h
 *
 * The picture of the Namco System 23 on a GPU, at any resolution: the polygons, sprites and text that
 * Namco23Geometry.c and Namco23Picture.c have for a frame. At the resolution of the board it is the picture that
 * the latter draws itself, but for what is on the edge between two pixels or texels, and one step of a colour where
 * others are seen through it.
 */

#ifndef INCLUDED_NAMCO23RENDER_H
#define INCLUDED_NAMCO23RENDER_H

#include <boolean.h>

#include "Graphics/RHI/rhi.h"
#include "Graphics/Render3D.h"
#include "Namco23Geometry.h"
#include "Namco23Picture.h"

/* What there is to draw */
typedef struct namco23_scene
{
   const namco23_picture_t *picture;
   namco23_frame_t *frame;
} namco23_scene_t;

/* @rhi: NULL for OpenGL, whose context has to be current. Only the callbacks of @render that have to do with the
 * display and its object are set. False if the GPU can't do it. */
bool namco23_render_create(render3d_t *render, const rhi_backend_t *rhi, bool wide_screen);

/* From now on it draws this. It has to stay. */
void namco23_render_attach(void *object, const namco23_scene_t *scene);

/* How many pixels are seen at each side of the board's screen: for namco23_geometry_finish() */
int namco23_render_extension(const void *object);

/* A frame, after that and namco23_picture_prepare() */
void namco23_render_draw(void *object);

#endif  /* INCLUDED_NAMCO23RENDER_H */
