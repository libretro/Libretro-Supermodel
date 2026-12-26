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
 * New3D.h
 *
 * The accurate renderer of the Real3D's scenes.
 */

#ifndef INCLUDED_NEW3D_H
#define INCLUDED_NEW3D_H

#include <boolean.h>

#include "Graphics/Render3D.h"
#include "Graphics/RHI/rhi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct new3d_config
{
   const rhi_backend_t *rhi;     /* what to draw with, NULL for OpenGL */
   bool quads;                   /* draw quads as such, where that is possible */
   bool edges;                   /* anti-alias the edges of polygons, where that is possible */
   bool wide_screen;             /* widen viewports that cover the screen */
   bool no_white_flash;          /* keep drawing when the game turns the 3D off */
} new3d_config_t;

/* Fills in @render. With OpenGL its context has to be current. False, with
 * nothing to free, if there is no memory. */
bool new3d_create(render3d_t *render, const new3d_config_t *config);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NEW3D_H */
