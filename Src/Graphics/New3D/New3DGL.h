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
 * New3DGL.h
 *
 * What New3D draws, and the OpenGL (or ES 3) objects it does that with where
 * there is no other renderer in Graphics/RHI for the frontend's context.
 */

#ifndef INCLUDED_NEW3DGL_H
#define INCLUDED_NEW3DGL_H

#include <boolean.h>

#include "Types.h"
#include "OSD/libretro/gl_api.h"
#include "Graphics/RHI/rhi.h"

enum new3d_wrap
{
   NEW3D_WRAP_REPEAT = 0,
   NEW3D_WRAP_REPEAT_CLAMP,
   NEW3D_WRAP_MIRROR,
   NEW3D_WRAP_MIRROR_CLAMP
};

/* The polygons of a model that have one material */
typedef struct new3d_mesh
{
   float shininess;
   float specular_value;
   float fog_intensity;
   float micro_min_lod;

   int format;                /* texture */
   int x, y;
   int width, height;
   int page;
   int wrap_u, wrap_v;        /* enum new3d_wrap */
   int micro_id;

   unsigned rhi_bits;         /* the above and the below as RHI_BIT_* */
   int first_vertex;
   int num_vertices;          /* three for each triangle, four for each quad */

   bool textured;
   bool micro_texture;
   bool inverted;
   bool texture_alpha;        /* use the alpha of the texture */
   bool alpha_test;           /* discard fragments by their alpha */
   bool trans_edge;           /* or keep the alpha at the edge of the texture's contour */
   bool layered;              /* a decal */
   bool high_priority;        /* rendered over the top */
   bool second_layer;         /* its translucent pixels are on the other half of the checkerboard */
   bool translator_map;       /* colours are multiplied by 16 */
   bool no_los_return;        /* line of sight test */
   bool fixed_shading;
   bool smooth_shading;
   bool lighting;
   bool specular;
} new3d_mesh_t;

typedef struct new3d_model
{
   const new3d_mesh_t *meshes;   /* several models may have the same */
   unsigned num_meshes;
   int texture_x, texture_y;     /* added to those of the meshes */
   int page;
   float scale;                  /* step 1.5+ */
   float alpha;                  /* node transparency */
   float matrix[16];
} new3d_model_t;

typedef struct new3d_viewport
{
   float projection[16];
   float sun_vector[3];
   float sun_intensity;
   float ambient_intensity;
   float spot_ellipse[4];
   float spot_range[2];
   float spot_colour[3];
   float spot_fog_colour[3];     /* spotlight colour on fog */
   float fog_colour[3];
   float fog_start;
   float fog_density;
   float fog_attenuation;
   float fog_ambient;
   float scroll_fog;             /* a transparency that determines if fog is blended over the bottom 2D layer */
   float scroll_attenuation;
   float cota;
   rhi_rect_t rect;              /* in pixels of the display, y up */
   int los_x, los_y;             /* line of sight position */
   int priority;
   int step;                     /* of the hardware */
   bool sun_clamp;               /* unknown how this is set */
   bool intensity_clamp;         /* unknown how this is set */
} new3d_viewport_t;

typedef struct new3d_gl
{
   GLuint vertices;              /* RHI_ROM_VERTS, then RHI_RAM_VERTS twice */
   GLuint vertices_vao;
   GLuint empty_vao;             /* for shaders that make up their own vertices */
   GLuint banks[2];
   GLuint los_buffers[4];

   GLuint fbo;
   GLuint colour;
   GLuint depth_buffer;
   int width, height;

   GLuint composite_program;
   GLint  composite_loc[2];
   GLuint fog_program;
   GLint  fog_loc[5];
   bool   edges;                 /* anti-aliased */
   GLuint mesh_program;
   GLint  mesh_loc[48];
   GLenum primitive;

   /* What the uniforms of the mesh program are set to */
   new3d_mesh_t mesh;
   int  texture_page;
   int  model_x, model_y, model_page;
   bool mesh_dirty;              /* they are not known */
   bool model_dirty;             /* the texture offsets are new */

   bool los_pending[4];
   bool line_of_sight;           /* the pass writes what one needs */
#if defined(ANDROID) || defined(CORE_GLES)
   void (*clip_control)(GLenum origin, GLenum depth);            /* NULL */
#else
   void (APIENTRY *clip_control)(GLenum origin, GLenum depth);   /* NULL if there is none */
#endif
} new3d_gl_t;

bool new3d_gl_init(new3d_gl_t *gl, bool *quads, bool edges);
void new3d_gl_free(new3d_gl_t *gl);
bool new3d_gl_resize(new3d_gl_t *gl, int width, int height);
/* Draws nothing with every program and state there is, before any vertices are
 * uploaded. Drivers only finish compiling a program when it is first drawn
 * with, which would hold up a frame of the game for up to half a second. */
void new3d_gl_warm_up(new3d_gl_t *gl);

/* @texels: the first of the rectangle, in rows of RHI_BANK_WIDTH texels */
void new3d_gl_bank_upload(new3d_gl_t *gl, int bank, int level, const rhi_rect_t *rect, const UINT16 *texels);

/* The vertices from @first on, to be written and never read. The GPU must be
 * done with them. May be NULL. */
rhi_vertex_t *new3d_gl_map_vertices(new3d_gl_t *gl, int first, int count);
void new3d_gl_unmap_vertices(new3d_gl_t *gl, int written);
/* @unused: the GPU is done with the ones that are there */
void new3d_gl_upload_vertices(new3d_gl_t *gl, int first, int count, const rhi_vertex_t *vertices, bool unused);

/* A frame: scene_begin, fog, the passes of each priority with their
 * viewports, models and meshes, scene_end */
void new3d_gl_white(GLuint target);
void new3d_gl_scene_begin(new3d_gl_t *gl);
void new3d_gl_fog(new3d_gl_t *gl, const rhi_rect_t *rect, const float *rgba, float alpha, float attenuation, float ambient,
      const float *spot_rgb, const float *spot_ellipse);
/* @line_of_sight: new3d_gl_los_request() comes after it. Only then is the stencil
 * bit for it written, as drivers may not test depth early with a stencil write. */
void new3d_gl_pass(new3d_gl_t *gl, bool line_of_sight);
void new3d_gl_viewport(new3d_gl_t *gl, const new3d_viewport_t *vp);
void new3d_gl_model(new3d_gl_t *gl, const new3d_model_t *model);
void new3d_gl_draw(new3d_gl_t *gl, const new3d_mesh_t *mesh);
void new3d_gl_scene_end(new3d_gl_t *gl, GLuint target);

/* Reads depth and stencil of the last pass at a pixel, y up, for the frame
 * after to have. False if nothing was asked for. */
void new3d_gl_los_request(new3d_gl_t *gl, int slot, int x, int y);
bool new3d_gl_los_result(new3d_gl_t *gl, int slot, float *depth, unsigned *stencil);

#endif  /* INCLUDED_NEW3DGL_H */
