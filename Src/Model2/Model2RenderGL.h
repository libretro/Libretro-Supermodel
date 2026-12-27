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
 * Model2RenderGL.h
 *
 * What the renderer of the Model 2 does with OpenGL or ES 3.
 */

#ifndef INCLUDED_MODEL2RENDERGL_H
#define INCLUDED_MODEL2RENDERGL_H

#include <boolean.h>

#include "Graphics/RHI/rhi.h"
#include "OSD/libretro/gl_api.h"

typedef struct model2_gl
{
   GLuint program;
   GLuint bank;                       /* two pages as those of rhi_backend_t.bank_upload */
   GLuint vertices, vao;
   GLuint view;
} model2_gl_t;

/* The context has to be current. False if the driver does not take the shaders. */
bool model2_gl_init(model2_gl_t *gl, unsigned rows);
void model2_gl_free(model2_gl_t *gl);
void model2_gl_upload(model2_gl_t *gl, unsigned page, unsigned row, unsigned count, const uint16_t *data);
/* Room for vertices, to be written and never read. NULL if there is none. */
rhi_vertex_t *model2_gl_map(model2_gl_t *gl, unsigned count);
/* Draws the first of them, triangles from back to front. @viewport: y up. */
void model2_gl_draw(model2_gl_t *gl, unsigned count, const rhi_view_t *view, const rhi_rect_t *viewport, GLuint target);

#endif  /* INCLUDED_MODEL2RENDERGL_H */
