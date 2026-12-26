/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011-2012 Bart Trzynadlowski, Nik Henson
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
 * Render2D.h
 *
 * The renderer of the tile generator's two surfaces, and the pass that
 * brings a supersampled or colour-corrected frame to the screen.
 */

#ifndef INCLUDED_RENDER2D_H
#define INCLUDED_RENDER2D_H

#include <boolean.h>

#include "OSD/libretro/gl_api.h"
#include "Model3/TileGen.h"
#include "RHI/rhi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A function of the frontend's context, or NULL */
typedef void (*gl_function_t)(void);
gl_function_t gl_proc_address(const char *name);

/* The program of two shaders, each given as an array of @count strings.
 * What OpenGL has to say about them is printed. */
GLuint gl_program_load(const char *const *vertex, unsigned vertex_count, const char *const *fragment,
      unsigned fragment_count);

/*
 * The 2D layers. They are drawn below and above the 3D graphics: the bottom
 * surface first, which also clears the frame, and the top one last.
 */
typedef struct render2d
{
   const rhi_backend_t *rhi;        /* what to draw with, NULL for OpenGL */
   const tilegen_buffer_t *draw[2]; /* bottom and top */
   unsigned x_pixels, y_pixels;     /* display surface resolution */
   unsigned x_offset, y_offset;
   unsigned total_x_pixels;         /* total display surface resolution */
   unsigned wide_x_pixels;       /* of the lower layer over all of a wide display */
   unsigned total_y_pixels;
   unsigned correction;
   int upscale_mode;                /* 0 nearest, 1 biquintic, 2 bilinear, 3 bicubic */
   GLuint aa_target;                /* framebuffer to draw to */
   GLuint vao;
   GLuint textures[2];
   UINT32 uploaded[2];              /* the versions that the textures have, 0 for none */
   GLuint program;
   bool wide_background;            /* the bottom surface fills the whole display */
} render2d_t;

/* With OpenGL its context has to be current, from here to render2d_free() */
void render2d_init(render2d_t *render, const rhi_backend_t *rhi);
void render2d_free(render2d_t *render);

/* The display: the game's area (@x_res by @y_res at the offsets) within the
 * whole of it, the framebuffer to draw to and the filter for upscaling */
void render2d_configure(render2d_t *render, unsigned x_offset, unsigned y_offset, unsigned x_res, unsigned y_res,
      unsigned total_x_res, unsigned total_y_res, unsigned aa_target, int upscale_mode);

/* Uploads the surfaces that have anything in them, if the textures do not have it yet */
void render2d_pre_render_frame(render2d_t *render);
void render2d_render_frame_bottom(render2d_t *render);
void render2d_render_frame_top(render2d_t *render);

#define render2d_attach_draw_buffers(render, bottom, top) \
   ((render)->draw[0] = (bottom), (render)->draw[1] = (top))
#define render2d_set_render_target(render, fbo)      ((render)->aa_target = (fbo))
#define render2d_set_wide_background(render, wide)   ((render)->wide_background = (wide))

/*
 * Supersampling and CRT colours: the renderers draw into a framebuffer of
 * @aa times the size, which is averaged and colour-corrected into the output.
 * With 1 and no colours there is no such pass, and the target is 0.
 */
typedef struct super_aa
{
   const rhi_backend_t *rhi;
   int aa;
   int crt_colors;                  /* 0 none; 1 ARI, 2 PVM, 3 BT.601 JP, 4 US, 5 EUR */
   int width, height;               /* of the output */
   GLuint program;
   GLuint vao;
   GLuint fbo, fbo_texture;
   GLuint output_target;            /* 0 is the window's back buffer */
} super_aa_t;

void super_aa_init(super_aa_t *aa, int aa_value, int crt_colors, const rhi_backend_t *rhi);
void super_aa_free(super_aa_t *aa);
void super_aa_resize(super_aa_t *aa, int width, int height);   /* the real size of the output */
void super_aa_draw(super_aa_t *aa);

#define super_aa_set_output_target(sa, target)  ((sa)->output_target = (target))
/* The framebuffer to render to: 0 if there is no pass */
#define super_aa_target(sa)                     ((sa)->fbo)

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_RENDER2D_H */
