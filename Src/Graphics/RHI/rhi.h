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
 * rhi.h
 *
 * What New3D, Render2D, SuperAA, the crosshairs and the timing overlay draw
 * through when the frontend's context is not the OpenGL core (or ES 3) one.
 *
 * Three pictures are involved:
 *   scene  a colour and a depth/stencil buffer the 3D is drawn in, stored
 *          bottom row first, so that viewports, gl_FragCoord and the
 *          line of sight positions mean what they mean to OpenGL.
 *   main   the tile layers with the scene composited in between, top row
 *          first. It is the output itself unless there is a resolve pass.
 *   output the frontend's picture, top row first.
 *
 * The order of a frame: frame_begin, tile_upload, tile_draw (bottom), the
 * scene, tile_draw (top), resolve, ui_draw, frame_end. Texture uploads may
 * also come between frames. A context has one renderer: backends keep their
 * state in statics.
 */

#ifndef INCLUDED_RHI_H
#define INCLUDED_RHI_H

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>
#include <libretro.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Vertex indices: static models first, then this frame's dynamic ones */
#define RHI_ROM_VERTS   1500000
#define RHI_RAM_VERTS   300000

/* The Real3D's texture memory: two pages with their mip levels */
#define RHI_BANK_WIDTH  2048
#define RHI_BANK_HEIGHT 1024
#define RHI_BANK_LEVELS 12
/* or with rhi_config_t.namco22 so many, of one level: see shaders/glsl/namco22_bank.inc. The
 * System 21 only needs one, but a texture of one layer is no array for some of the APIs. */
#define RHI_NAMCO21_PAGES 2
#define RHI_NAMCO22_PAGES 6
#define RHI_NAMCO23_PAGES 10

/* One draw with quad.vert, which has an index buffer of 16 bits */
#define RHI_QUADS_PER_DRAW 16383    /* 0xFFFF is not an index everywhere */
#define RHI_QUAD_INDICES   (RHI_QUADS_PER_DRAW * 6)

/* The tile generator's layers */
#define RHI_TILE_WIDTH  498
#define RHI_TILE_HEIGHT 386
#define RHI_TILE_PITCH  512     /* texels */

/* ui_texture slots */
#define RHI_UI_WHITE      0
#define RHI_UI_FONT       1
#define RHI_UI_CROSSHAIR1 2
#define RHI_UI_CROSSHAIR2 3
#define RHI_UI_PICTURE    4     /* what the CPU has drawn, where the GPU can't: see libretroSession.c */
#define RHI_UI_TEXTURES   5

/* rhi_draw_t.bits[0], as in shaders/glsl/scene.inc */
#define RHI_BIT_TEXTURED       (1u << 0)
#define RHI_BIT_MICROTEXTURE   (1u << 1)
#define RHI_BIT_INVERTED       (1u << 2)
#define RHI_BIT_TEXTURE_ALPHA  (1u << 3)
#define RHI_BIT_ALPHA_TEST     (1u << 4)
#define RHI_BIT_LIGHTING       (1u << 5)
#define RHI_BIT_SPECULAR       (1u << 6)
#define RHI_BIT_FIXED_SHADING  (1u << 7)
#define RHI_BIT_SMOOTH_SHADING (1u << 8)
#define RHI_BIT_TRANSLATOR_MAP (1u << 9)
#define RHI_BIT_LAYERED        (1u << 10)
#define RHI_BIT_PAGE           (1u << 11)
#define RHI_FORMAT_SHIFT       12
#define RHI_WRAP_U_SHIFT       16
#define RHI_WRAP_V_SHIFT       18
#define RHI_MICRO_ID_SHIFT     20
#define RHI_MICRO_LOD_SHIFT    23
#define RHI_SHININESS_SHIFT    25
#define RHI_BIT_NO_LOS         (1u << 27)
#define RHI_BIT_SECOND_LAYER   (1u << 28)       /* translucent pixels on the other half of the checkerboard */
#define RHI_BIT_TRANS_EDGE     (1u << 29)       /* no test of the alpha that the alpha test bit is for */

/* With rhi_config_t.namco22 only these. Without any all is drawn. */
#define RHI_BIT_BLENDED        (1u << 12)       /* the colours by the source's alpha, with none written */
#define RHI_BIT_ONLY_ALPHA     (1u << 13)       /* nothing but that */
#define RHI_BIT_SPRITES        (1u << 14)       /* what it is, where it is no polygons */
#define RHI_BIT_BACKGROUND     (1u << 15)

/* A target pixel of our own: x (or width) low, y (or height) high */
#define RHI_PACK(x, y) (((uint32_t)(x) & 0xFFFFu) | ((uint32_t)(y) << 16))
#define RHI_X(p)       ((unsigned)((p) & 0xFFFFu))
#define RHI_Y(p)       ((unsigned)((p) >> 16))

/* The vertex New3D builds (New3D::FVertex) */
typedef struct rhi_vertex
{
   float position[4];           /* the last one is no coordinate: see RHI_VERTEX_CORNER */
   float normal[3];
   float tex_coord[2];
   float fixed_shade;
   float face_normal[3];
   uint8_t colour[4];
   float texture_np;
} rhi_vertex_t;

/* RHI_VERTEX_CORNER: the last component of the position is which corner of its
 * triangle the vertex is, 0 to 2, and 4 or 8 more where the side opposite corner
 * 1 or 2 is none of the polygon's edges. Of quads it is 1. */

/* A vertex of the timing overlay or a crosshair. Positions are 0 to 1 over the
 * output's viewport after rhi_ui_t's scale and offset, y down. */
typedef struct rhi_ui_vertex
{
   float x, y;
   float u, v;
   uint8_t colour[4];
} rhi_ui_vertex_t;

/* What rhi_view_t.projection has with rhi_config_t.namco22: a column and a line of the board in clip
 * space and the first of each, and then what the shaders without integers have no other way to know */
enum rhi_namco_view
{
   RHI_NAMCO_COLUMN = 0,
   RHI_NAMCO_LINE,
   RHI_NAMCO_FIRST_COLUMN,
   RHI_NAMCO_FIRST_LINE,
   RHI_NAMCO_WIDTH,             /* of the board's screen in the picture, */
   RHI_NAMCO_HEIGHT,
   RHI_NAMCO_LEFT,              /* and where it is, rows counted from the top */
   RHI_NAMCO_TOP,
   RHI_NAMCO_EXTENSION,         /* columns of the board seen at each side */
   RHI_NAMCO_COLUMNS,           /* that the board has */
   RHI_NAMCO_TILE_ROWS,         /* of a System 23 */
   RHI_NAMCO_LOOK,              /* values that a look has */
   RHI_NAMCO_MIX                /* bits of a System 21: MIX_... of Namco22/Namco22RenderCore.h */
};

/* Constant blocks, laid out as the shaders read them */
typedef struct rhi_view
{
   float projection[16];
   float fog_colour[4];         /* w: fog start */
   float fog_params[4];         /* density, attenuation, ambient, cota */
   float spot_ellipse[4];
   float spot_range[4];         /* start, extent, step 1.5, intensity clamp */
   float spot_colour[4];        /* w: sun clamp */
   float spot_fog_colour[4];
   float sun_vector[4];         /* w: sun intensity */
   float misc[4];               /* x: ambient intensity. The rest is the backend's:
                                   y: logarithmic depth, z: clip space y sign, w: > 0 writes edges */
} rhi_view_t;

typedef struct rhi_draw
{
   float model[12];             /* rows of the modelview matrix */
   float params[4];             /* model scale, node alpha, fog intensity, specular value */
   uint32_t bits[4];            /* RHI_BIT_*, texture position, texture size.
                                   The last one is the backend's */
} rhi_draw_t;

typedef struct rhi_post
{
   float rect[4];
   float uv[4];
   float a[4];
   float b[4];
   float c[4];
} rhi_post_t;

/* A viewport in pixels. It may reach outside of the target. */
typedef struct rhi_rect
{
   int x, y;
   int width, height;
} rhi_rect_t;

typedef struct rhi_config
{
   uint32_t main_size;          /* scene and main, RHI_PACK */
   uint32_t output_size;        /* RHI_PACK */
   int supersampling;           /* main is this many times the output */
   int tile_filter;             /* UpscaleMode: nearest, biquintic, bilinear, bicubic */
   bool resolve;                /* main is not the output */
   bool quads;                  /* geometry comes as quads */
   bool edges;                  /* the scene has the edges of polygons in its alpha */
   bool model2;                 /* the scene is of the Model 2: see Model2/Model2Render.c. No quads. */
   unsigned namco22;            /* and here of the Namco System 21 to 23, whose text is part of it: how many pages the
                                   texture memory has for it, 0 for none. See Namco22/Namco22RenderCore.c. */
} rhi_config_t;

typedef struct rhi_ui
{
   const rhi_ui_vertex_t *vertices;
   const uint16_t *indices;
   float scale[2], offset[2];   /* vertex position to 0..1 over @viewport, y down */
   rhi_rect_t viewport;         /* output pixels, y down */
   rhi_rect_t scissor;          /* the same. Lies within the output. */
   unsigned vertex_count;
   unsigned index_count;
   unsigned texture;            /* RHI_UI_* */
   bool blend;                  /* source alpha */
} rhi_ui_t;

/* rhi_backend_t.caps */
#define RHI_CAP_CLIP_Y_UP (1u << 0)     /* clip space +1 is the top row */
#define RHI_CAP_QUADS     (1u << 1)     /* draws quads by their true surface */
#define RHI_CAP_EDGES     (1u << 2)     /* can write the edges of polygons */
#define RHI_CAP_MODEL2    (1u << 3)     /* has rhi_config_t.model2 */
#define RHI_CAP_NAMCO22   (1u << 4)     /* has rhi_config_t.namco22 */

typedef struct rhi_backend
{
   const char *name;            /* the core option's value */
   const char *label;
   enum retro_hw_context_type context_type;

   /* Fills in version and flags before SET_HW_RENDER, and sets the
    * negotiation interface if there is one. */
   void (*setup)(struct retro_hw_render_callback *cb, retro_environment_t env);

   /* The frontend's context came. False if it cannot be drawn with. */
   bool (*reset)(const struct retro_hw_render_callback *cb, retro_environment_t env, retro_log_printf_t log);

   /* ...and is about to go */
   void (*destroy)(void);

   /* The sizes of the pictures. The texture memory keeps its contents, but for the first time with
    * rhi_config_t.namco22, whose pages stay as many as they are then. */
   bool (*configure)(const rhi_config_t *config);

   /* capabilities of the context */
   unsigned (*caps)(void);

   /* --- resources --- */

   /* @texels: the first of the rectangle, in rows of RHI_BANK_WIDTH texels */
   void (*bank_upload)(unsigned page, unsigned level, unsigned x, unsigned y,
         unsigned width, unsigned height, const uint16_t *texels);
   /* @texels: a whole layer, RGBA8 in rows RHI_TILE_PITCH apart. Only @count of them, from @first on,
    * are others than those of the last call for it, which stay until the next or configure(). False if
    * they did not get there. */
   bool (*tile_upload)(unsigned layer, const uint32_t *texels, unsigned first, unsigned count);
   void (*ui_texture)(unsigned slot, unsigned width, unsigned height, const uint32_t *texels);
   /* Copies static vertices in */
   void (*rom_upload)(unsigned first, unsigned count, const void *vertices);
   /* Room for RHI_RAM_VERTS vertices, written and never read. They are drawn
    * as RHI_ROM_VERTS onwards. NULL on failure. */
   void *(*ram_map)(void);
   void (*ram_unmap)(unsigned count);

   /* --- a frame --- */

   bool (*frame_begin)(void);
   /* Submits it and hands the output over; retro_video_refresh_t follows */
   void (*frame_end)(void);

   /* Fills main and nothing else */
   void (*main_clear)(const float *colour);
   /* @viewport: main pixels, y down */
   void (*tile_draw)(unsigned layer, const rhi_rect_t *viewport);

   /* Clears the scene and starts on it */
   void (*scene_begin)(void);
   /* @viewport: scene pixels, y up */
   void (*scene_fog)(const rhi_post_t *fog, const rhi_rect_t *viewport);
   /* Clears depth and stencil, and goes on with what comes over the polygons so far */
   void (*scene_pass)(void);
   void (*scene_view)(const rhi_view_t *view, const rhi_rect_t *viewport);
   void (*scene_draw)(const rhi_draw_t *draw, unsigned first, unsigned count);
   /* Reads depth and stencil of the last pass at a scene pixel, y up */
   void (*los_request)(unsigned slot, uint32_t position);
   /* What a request of the frame before gave, waiting for it if it has to.
    * False when there was none. */
   bool (*los_result)(unsigned slot, float *depth, unsigned *stencil);
   /* Composites the scene over main */
   void (*scene_end)(void);

   /* Resolves main into the output, with rhi_config_t.resolve */
   void (*resolve)(const rhi_post_t *post);
   void (*ui_draw)(const rhi_ui_t *ui);
} rhi_backend_t;

#ifdef HAVE_VULKAN
extern const rhi_backend_t rhi_backend_vulkan;
#endif
#ifdef HAVE_D3D9
extern const rhi_backend_t rhi_backend_d3d9;
#endif
#ifdef HAVE_D3D11
extern const rhi_backend_t rhi_backend_d3d11;
#endif
#ifdef HAVE_D3D12
extern const rhi_backend_t rhi_backend_d3d12;
#endif
#ifdef HAVE_ARB2
extern const rhi_backend_t rhi_backend_arb2;
#endif
#ifdef HAVE_METAL
extern const rhi_backend_t rhi_backend_metal;
#endif
#ifdef HAVE_DEKO3D
extern const rhi_backend_t rhi_backend_deko3d;
/* Whether the frontend has all of deko3d that the backend calls */
bool rhi_deko3d_library(void);
#endif

/* The renderer a core option's value names: a backend, or NULL for the OpenGL
 * renderer, which is also what "auto" means where the frontend's video driver
 * has nothing more fitting. */
const rhi_backend_t *rhi_select(const char *option, retro_environment_t env, retro_log_printf_t log);

/* Fills in the index buffer of quad.vert: RHI_QUAD_INDICES, for two triangles
 * a quad that share two of its four corners */
void rhi_quad_indices(uint16_t *indices);

/* The reverse z that shaders/glsl/scene_light.inc stored as a logarithm */
float rhi_depth_from_log(float stored);

/* The backend in use, NULL with the OpenGL renderer */
extern const rhi_backend_t *g_rhi;

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_RHI_H */
