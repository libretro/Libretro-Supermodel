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
 * Model2Render.h
 *
 * Draws the polygons of the Sega Model 2 with a GPU, through one of the renderers of
 * Graphics/RHI or OpenGL.
 *
 * Its shaders calculate as the rasterizer of the machine does, from its textures and
 * tables as they are: at 496 by 384 pixels the picture is that of
 * model2_video_draw().
 */

#ifndef INCLUDED_MODEL2RENDER_H
#define INCLUDED_MODEL2RENDER_H

#include <boolean.h>

#include "Graphics/RHI/rhi.h"
#include "Graphics/Render3D.h"
#include "Model2Video.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* It is all in rows of 4 KB, as the textures of the GPU have it */
#define MODEL2_ROW          4096
#define MODEL2_SHEET_ROWS   512
#define MODEL2_COLOURS      1024
#define MODEL2_COLOUR_ROWS  64

/* What the shaders look up. Whoever writes to it says so, and the renderer clears
 * that once it has the row. */
typedef struct model2_tables
{
   const UINT32 *sheets[2];           /* and the lumas may be NULL if no polygon has a texture */
   const UINT8 *lumas;                /* 32 KB */
   UINT32 colours[MODEL2_COLOURS][64];    /* by the brightness, as model2_video_colours() has them */
   UINT8 sheet_changed[2][MODEL2_SHEET_ROWS];
   UINT8 colour_changed[MODEL2_COLOUR_ROWS];
   bool lumas_changed;
} model2_tables_t;

/*
 * Fills in what the frontend's side calls. False if this can't be drawn: the renderer
 * does not have RHI_CAP_MODEL2, or there is no memory.
 *
 * @wide_screen: the 3D is drawn over all of the display.
 * @quads: see Model2Quad.h. Without them, all is of triangles.
 */
bool model2_render_create(render3d_t *render, const rhi_backend_t *rhi, bool wide_screen, bool quads);

/* Where the polygons are from: see model2_video_build() and model2_video_set_extension() */
typedef struct model2_polygons
{
   void *object;
   unsigned (*build)(void *object, const model2_vertex_t **vertices, bool *changed);
   void (*set_extension)(void *object, int pixels);
} model2_polygons_t;

/* Once, before a frame. All of the tables count as changed then. */
void model2_render_attach(void *object, const model2_polygons_t *polygons, model2_tables_t *tables);

/* A frame: gives the GPU what has changed before anything is drawn, */
void model2_render_begin(void *object);
/* and the 3D over what there is */
void model2_render_draw(void *object);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL2RENDER_H */
