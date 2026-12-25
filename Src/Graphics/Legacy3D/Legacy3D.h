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
 * Legacy3D.h
 *
 * The older renderer of the Real3D's scenes, for OpenGL.
 */

#ifndef INCLUDED_LEGACY3D_H
#define INCLUDED_LEGACY3D_H

#include <boolean.h>

#include "Graphics/Render3D.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LEGACY3D_MAX_TEXTURE_MAPS 9

typedef struct legacy3d_config
{
   const char *vertex_shader;    /* files to use instead of the shaders here, NULL or "" for none */
   const char *fragment_shader;
   int max_texture_maps;         /* up to LEGACY3D_MAX_TEXTURE_MAPS */
   int max_texture_map_extent;   /* each is up to this many times 2048 texels wide and high */
   bool multi_texture;           /* a texture map for each texture format */
   bool wide_screen;             /* widen viewports that cover the screen */
   bool no_white_flash;          /* keep drawing when the game turns the 3D off */
#ifdef DEBUG
   /* Polygons and culling nodes to paint green: those with any of the bits of
    * the mask in this word of their header, -1 for none */
   int highlight_poly_word;
   UINT32 highlight_poly_mask;
   int highlight_node_word;
   UINT32 highlight_node_mask;
   bool flush_models;            /* decode all models every frame */
#endif
} legacy3d_config_t;

/* Fills in @render. The OpenGL context has to be current. False, with nothing
 * to free, if there is no memory. render3d_t.configure tells if anything else
 * went wrong. */
bool legacy3d_create(render3d_t *render, const legacy3d_config_t *config);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_LEGACY3D_H */
