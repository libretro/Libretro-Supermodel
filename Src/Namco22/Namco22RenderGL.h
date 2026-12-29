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
 * Namco22RenderGL.h
 *
 * What Namco22Render.c does with OpenGL where the others have a rhi_backend_t.
 */

#ifndef INCLUDED_NAMCO22RENDERGL_H
#define INCLUDED_NAMCO22RENDERGL_H

#include <boolean.h>

#include "Graphics/RHI/rhi.h"
#include "OSD/libretro/gl_api.h"

typedef struct namco22_gl
{
   GLuint programs[2];                /* the scene's, and what mixes that with the text */
   GLuint bank;                       /* pages as those of rhi_backend_t.bank_upload */
   GLuint vertices, vao, empty_vao;
   GLuint view;
   GLuint framebuffer, colour, depth; /* of the scene */
   unsigned width, height;
} namco22_gl_t;

/* The context has to be current. False if the driver does not take the shaders. */
bool namco22_gl_init(namco22_gl_t *gl, unsigned pages);
void namco22_gl_free(namco22_gl_t *gl);
/* The size of the whole picture */
bool namco22_gl_resize(namco22_gl_t *gl, unsigned width, unsigned height);
void namco22_gl_upload(namco22_gl_t *gl, unsigned page, unsigned row, unsigned count, const uint16_t *data);
/* Room for vertices, to be written and never read. NULL if there is none. */
rhi_vertex_t *namco22_gl_map(namco22_gl_t *gl, unsigned count);
/* False if they are lost */
bool namco22_gl_unmap(namco22_gl_t *gl);

/* These are what those of rhi_backend_t do */
void namco22_gl_begin(namco22_gl_t *gl);
void namco22_gl_pass(void);
void namco22_gl_view(namco22_gl_t *gl, const rhi_view_t *view, const rhi_rect_t *viewport);
void namco22_gl_draw(uint32_t bits, unsigned first, unsigned count);
void namco22_gl_end(namco22_gl_t *gl, GLuint target);

#endif  /* INCLUDED_NAMCO22RENDERGL_H */
