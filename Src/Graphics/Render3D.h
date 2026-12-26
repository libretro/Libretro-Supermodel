/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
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
 * Render3D.h
 *
 * The renderer of the Real3D's scenes, New3D, for those that set it up.
 */

#ifndef INCLUDED_RENDER3D_H
#define INCLUDED_RENDER3D_H

#include <boolean.h>

#include "Model3/Real3D.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct render3d
{
   real3d_renderer_t real3d;     /* what the Real3D calls. Its object is the renderer. */

   /* The display: the game's area (@x_res by @y_res at the offsets) within the
    * whole of it, and the framebuffer to draw to. Comes before any drawing. */
   bool (*configure)(void *object, unsigned x_offset, unsigned y_offset, unsigned x_res, unsigned y_res,
         unsigned total_x_res, unsigned total_y_res, unsigned target);
   /* That framebuffer may change every frame */
   void (*set_render_target)(void *object, unsigned target);
   /* With OpenGL its context has to be current */
   void (*free)(void *object);
} render3d_t;

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_RENDER3D_H */
