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
 * rhi_arb2.c
 *
 * The renderer on an OpenGL compatibility context, with assembly programs. The
 * supermodel_arb2_tier option chooses which:
 *   arb  ARB_vertex_program and ARB_fragment_program, every vendor's. What has
 *        changed of a draw's parameters goes out in one call for each program
 *        (EXT_gpu_program_parameters).
 *   nv4  NV_gpu_program4: a draw's parameters are one parameter buffer update.
 *        Texels are integers from an array of both pages, so that the page is
 *        one more parameter. A level or a microtexture that is not seen is not
 *        read, back faces are clipped away before there are pixels of them, and
 *        the edges of polygons are anti-aliased. With a float depth buffer and a
 *        clip space from 0 to 1, or a depth range that undoes the one from -1,
 *        the depth is the rasterizer's: what is hidden is dropped before it is
 *        shaded.
 *   nv5  NV_gpu_program5: draws that share their state go out as one
 *        multi-draw-indirect batch, and the GPU reads their parameters from
 *        parameter buffers that stay mapped.
 * A tier the driver lacks, or whose programs it does not take, falls back to
 * the next one down. Light, fog and the filter are one text for all of them.
 *
 * What these programs do their own way:
 *  - ARB_fragment_program has no integers: a texel comes as two bytes
 *    (LUMINANCE8_ALPHA8) and is taken apart with FLR. In every tier
 *    rhi_float.c turns bits into factors.
 *  - ARB_fragment_program has no way to name a mip level. A page's levels lie
 *    in one texture, level 0 above and the others in a row below it.
 *  - rows count from the bottom everywhere: the frontend is told so.
 *  - the memory of a Model 2 is taken apart when it changes: see MODEL2_SHEETS. GPUs
 *    without room for its program have a short one, which filters.
 *  - the pages of a Namco System 21, 22 or 23 are three textures, and its programs are made
 *    of Direct3D 9's: see shaders/hlsl/float_namco22.hlsl. They need a GPU that runs
 *    them itself, or the picture stays the CPU's.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "OSD/libretro/gl_api.h"
#include "rhi_float.h"
#include "shaders/arb_namco22.h"

#ifndef APIENTRY
#define APIENTRY
#endif
#ifndef GL_VERTEX_PROGRAM_PARAMETER_BUFFER_NV
#define GL_VERTEX_PROGRAM_PARAMETER_BUFFER_NV   0x8DA2
#define GL_FRAGMENT_PROGRAM_PARAMETER_BUFFER_NV 0x8DA4
#endif
#ifndef GL_MAX_PROGRAM_PARAMETER_BUFFER_SIZE_NV
#define GL_MAX_PROGRAM_PARAMETER_BUFFER_SIZE_NV 0x8DA1
#endif
#ifndef GL_ZERO_TO_ONE
#define GL_NEGATIVE_ONE_TO_ONE                  0x935E
#define GL_ZERO_TO_ONE                          0x935F
#endif
#ifndef GL_CLIP_DISTANCE0
#define GL_CLIP_DISTANCE0                       0x3000
#endif
#ifndef GL_TEXTURE_2D_ARRAY
#define GL_TEXTURE_2D_ARRAY                     0x8C1A
#endif
#ifndef GL_R16UI
#define GL_R16UI                                0x8234
#define GL_RED_INTEGER                          0x8D94
#endif

#define FRAMES       3                 /* of the rings */
#define BANK_ROWS    (RHI_BANK_HEIGHT + RHI_BANK_HEIGHT / 2)
#define UI_SIZE      (1u << 20)        /* overlay vertices, and as many bytes of indices */
#define WAIT_LIMIT   5000000000u       /* ns, for the GPU to be done with a frame */
#define TEXT_SIZE    32768             /* of a program */

#define BATCH_DRAWS  240               /* in one multi-draw, at most: the records a parameter buffer has room for */
#define RING_BUFFERS 68                /* of them in a frame */
#define RING_DRAWS   (RING_BUFFERS * BATCH_DRAWS)
#define BANK_UNIT    3                 /* the texture unit of the integer texels */

#define VP_VIEW      0                 /* vertex env: projection, the overlay's or a quad's rectangle */
#define VP_DRAW      4                 /* model matrix, params */
#define VP_DRAW_ROWS 4
#define VP_LAYER     8                 /* how much nearer layered polygons are */
#define FP_VIEW      0                 /* fragment env: rhi_float.h's, or rhi_post_t */
#define FP_DRAW      RHI_FLOAT_VIEW
#define RECORD_ROWS  (VP_DRAW_ROWS + RHI_FLOAT_DRAW)
#define RECORD_SIZE  (RECORD_ROWS * 16)

#define GL_FUNCS \
   X(PFNGLACTIVETEXTUREPROC, ActiveTexture) \
   X(PFNGLBINDBUFFERPROC, BindBuffer) \
   X(PFNGLBUFFERDATAPROC, BufferData) \
   X(PFNGLBUFFERSUBDATAPROC, BufferSubData) \
   X(PFNGLDELETEBUFFERSPROC, DeleteBuffers) \
   X(PFNGLGENBUFFERSPROC, GenBuffers) \
   X(PFNGLMAPBUFFERPROC, MapBuffer) \
   X(PFNGLUNMAPBUFFERPROC, UnmapBuffer) \
   X(PFNGLENABLEVERTEXATTRIBARRAYARBPROC, EnableVertexAttribArrayARB) \
   X(PFNGLDISABLEVERTEXATTRIBARRAYARBPROC, DisableVertexAttribArrayARB) \
   X(PFNGLVERTEXATTRIBPOINTERARBPROC, VertexAttribPointerARB) \
   X(PFNGLGENPROGRAMSARBPROC, GenProgramsARB) \
   X(PFNGLBINDPROGRAMARBPROC, BindProgramARB) \
   X(PFNGLDELETEPROGRAMSARBPROC, DeleteProgramsARB) \
   X(PFNGLPROGRAMSTRINGARBPROC, ProgramStringARB) \
   X(PFNGLGETPROGRAMIVARBPROC, GetProgramivARB) \
   X(PFNGLPROGRAMENVPARAMETER4FVARBPROC, ProgramEnvParameter4fvARB) \
   X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) \
   X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) \
   X(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers) \
   X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) \
   X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus) \
   X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers) \
   X(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer) \
   X(PFNGLDELETERENDERBUFFERSPROC, DeleteRenderbuffers) \
   X(PFNGLRENDERBUFFERSTORAGEPROC, RenderbufferStorage) \
   X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer)

typedef const GLubyte *(APIENTRY *arb2_get_string_t)(GLenum name);
typedef void (APIENTRY *arb2_env_parameters_t)(GLenum target, GLuint index, GLsizei count, const GLfloat *params);
typedef void (APIENTRY *arb2_bind_base_t)(GLenum target, GLuint index, GLuint buffer);
typedef void (APIENTRY *arb2_buffer_parameters_t)(GLenum target, GLuint buffer, GLuint index, GLsizei count,
      const GLfloat *params);
typedef void (APIENTRY *arb2_clip_control_t)(GLenum origin, GLenum depth);
typedef void (APIENTRY *arb2_depth_range_t)(double from, double to);
typedef void (APIENTRY *arb2_image_3d_t)(GLenum target, GLint level, GLint internal, GLsizei width, GLsizei height,
      GLsizei depth, GLint border, GLenum format, GLenum type, const void *texels);
typedef void (APIENTRY *arb2_sub_image_3d_t)(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width,
      GLsizei height, GLsizei depth, GLenum format, GLenum type, const void *texels);
typedef void (APIENTRY *arb2_multi_draw_t)(GLenum mode, const void *indirect, GLsizei count, GLsizei stride);

/* DrawArraysIndirectCommand */
typedef struct arb2_command
{
   uint32_t count;
   uint32_t instances;
   uint32_t first;
   uint32_t base_instance;
} arb2_command_t;

typedef enum
{
   TIER_ARB = 0,
   TIER_NV4,
   TIER_NV5,
   TIER_COUNT
} arb2_tier_t;

enum
{
   FP_SCENE = 0,                /* by format: none, RGB5, RGB5 and micro, nibbles, nibbles and micro */
   FP_FOG   = 5,
   FP_COMPOSITE,
   FP_TILE,
   FP_RESOLVE,
   FP_UI,
   FP_MODEL2,
   FP_NAMCO,                    /* see rhi_float.h */
   FP_COUNT = FP_NAMCO + RHI_FLOAT_NAMCO_SHADERS
};

enum
{
   VP_SCENE = 0,
   VP_POST,
   VP_UI,
   VP_MODEL2,
   VP_NAMCO,                    /* of a System 21, and of the others */
   VP_COUNT = VP_NAMCO + 2
};

enum
{
   FBO_SCENE = 0,
   FBO_MAIN,
   FBO_COUNT
};

/* The machine's memory, taken apart. Its programs read them from the units of these numbers. */
enum
{
   MODEL2_SHEETS = 0,           /* 2048 x 2048, both, one below the other. The alpha is 0 where a texel may be a hole. */
   MODEL2_LUMAS,                /* 128 x 256: by the brightness of a texel, for each material */
   MODEL2_COLOUR,               /* 64 x 1024: by the brightness of a pixel, for each colour */
   MODEL2_TEXTURES
};

/* The pages of a Namco System 21, 22 or 23 */
enum
{
   NAMCO_FRAME = 0,             /* 1024 x 1024, two values to a texel */
   NAMCO_TILES,                 /* 2048 x 1024, */
   NAMCO_TEXELS,                /* 2048 or 4096 x 4096, one */
   NAMCO_TEXTURES
};

static const char *const tier_names[TIER_COUNT] = { "ARB assembly", "NV_gpu_program4", "NV_gpu_program5" };

static struct
{
#define X(type, name) type name;
   GL_FUNCS
#undef X
   arb2_get_string_t GetString;
   /* those that may be missing */
   arb2_env_parameters_t ProgramEnvParameters4fvEXT;
   arb2_clip_control_t ClipControl;
   arb2_depth_range_t DepthRangedNV;
   arb2_image_3d_t TexImage3D;
   arb2_sub_image_3d_t TexSubImage3D;
   arb2_bind_base_t BindBufferBaseNV;
   arb2_buffer_parameters_t ProgramBufferParametersfvNV;
   arb2_multi_draw_t MultiDrawArraysIndirect;
   PFNGLVERTEXATTRIBDIVISORPROC VertexAttribDivisor;
   PFNGLBUFFERSTORAGEPROC BufferStorage;
   PFNGLMAPBUFFERRANGEPROC MapBufferRange;
   PFNGLFENCESYNCPROC FenceSync;
   PFNGLCLIENTWAITSYNCPROC ClientWaitSync;
   PFNGLDELETESYNCPROC DeleteSync;

   retro_log_printf_t log;
   retro_hw_get_current_framebuffer_t framebuffer;
   rhi_vertex_t *ram;                           /* the vertex ring, where it stays mapped */
   uint8_t *records[FRAMES * RING_BUFFERS];     /* the draws' records, for each frame */
   arb2_command_t *commands;                    /* and their commands */
   GLsync fence[FRAMES];

   GLuint vp[TIER_COUNT][VP_COUNT];             /* the higher tiers only have a scene's */
   GLuint fp[TIER_COUNT][FP_COUNT];
   GLuint vertices[2];                          /* rom, ram */
   GLuint corners;
   GLuint ui_buffers[2];                        /* vertices, indices */
   GLuint record_buffers[FRAMES * RING_BUFFERS];
   GLuint command_buffer, offset_buffer, parameter_buffer;
   GLuint bank[2];                              /* a page each, of the ARB tier */
   GLuint bank_array;                           /* both, with their levels, of the others */
   GLuint tiles[2];
   GLuint ui[RHI_UI_TEXTURES];
   GLuint colour;
   GLuint main;                                 /* only with a resolve pass */
   GLuint depth;
   GLuint fbo[FBO_COUNT];
   GLuint los[4];
   GLuint model2[MODEL2_TEXTURES];              /* once rhi_config_t.model2 was set */
   GLuint model2_buffer;
   GLuint namco[NAMCO_TEXTURES];                /* once rhi_config_t.namco22 was set */

   rhi_config_t config;
   rhi_view_t view;

   /* what is bound, forgotten between frames */
   GLuint bound_vp, bound_fp;
   GLuint bound_vertices;
   GLuint bound_textures[3];
   uint32_t bound_ds;
   unsigned layout;                             /* VP_* whose attributes are set, + 1 */
   float fp_draw[RHI_FLOAT_DRAW][4];            /* what the parameters hold */
   float buffer_draw[RHI_FLOAT_DRAW][4];        /* and what the parameter buffer does */

   /* the batch being made */
   unsigned batch_count, batch_first;
   unsigned batch_draws;                        /* the most it takes */
   unsigned batch_shader, batch_ram;
   uint32_t batch_bits;
   unsigned ring_used;
   unsigned bound_records;                      /* the ring's buffer that is bound, + 1 */

   arb2_tier_t tier;
   arb2_tier_t model2_tier;                     /* its programs' */
   unsigned frame;
   uint32_t target_size;
   uint32_t ui_vertex_used, ui_index_used;
   uint16_t model2_texel[16];                   /* MODEL2_SHEETS' of each of its values */
   bool los_pending[4];
   bool float_depth;
   bool raster_depth;                           /* the depth is the rasterizer's, but in the ARB tier */
   bool scene_state;                            /* what only the polygons of a Model 3 have is on */
   bool draw_set;
   bool buffer_set;
   bool in_frame;
   bool main_begun;
   bool output_begun;
   bool warned;
   bool has_model2;
   bool model2_lite;                            /* with the short program */
   bool has_namco;
   bool made;
} gl;

/* --- the programs --- */

/* Rows of parameters are called v0 on for the view's, d0 on for the draw's. In
 * the vertex programs those are p0 to p3 and m0 to m3. */

static const char vp_scene_env[] =
   "PARAM p0 = program.env[0];\n"
   "PARAM p1 = program.env[1];\n"
   "PARAM p2 = program.env[2];\n"
   "PARAM p3 = program.env[3];\n";

static const char vp_scene_arb[] =
   "PARAM m0 = program.env[4];\n"
   "PARAM m1 = program.env[5];\n"
   "PARAM m2 = program.env[6];\n"
   "PARAM m3 = program.env[7];\n";

/* m3: 1 / model scale, node alpha, colour factor, -cota */
static const char vp_scene_body[] =
   "PARAM one = { 1, 1, 1, 1 };\n"
   "TEMP view, face, turned, clip, colour;\n"
   "DPH view.x, vertex.attrib[0], m0;\n"       /* w is RHI_VERTEX_CORNER */
   "DPH view.y, vertex.attrib[0], m1;\n"
   "DPH view.z, vertex.attrib[0], m2;\n"
   "MOV view.w, one.w;\n"
   "DP3 face.x, m0, vertex.attrib[4];\n"
   "DP3 face.y, m1, vertex.attrib[4];\n"
   "DP3 face.z, m2, vertex.attrib[4];\n"
   "DP3 face.w, view, face;\n"
   "MOV result.texcoord[0].xyz, view;\n"
   "MOV result.texcoord[0].w, face.w;\n"
   "DP3 turned.x, m0, vertex.attrib[1];\n"
   "DP3 turned.y, m1, vertex.attrib[1];\n"
   "DP3 turned.z, m2, vertex.attrib[1];\n"
   "MUL turned.xyz, turned, m3.x;\n"
   "MOV result.texcoord[1].xyz, turned;\n"
   "MOV result.texcoord[1].w, vertex.attrib[3].x;\n"
   "MUL colour, vertex.attrib[5], m3.zzzy;\n"
   "MOV result.texcoord[2], colour;\n"
   "DP4 clip.x, p0, view;\n"
   "DP4 clip.y, p1, view;\n"
   "DP4 clip.z, p2, view;\n"
   "DP4 clip.w, p3, view;\n"
   "MUL face.x, face.w, m3.w;\n"
   "MUL face.x, face.x, vertex.attrib[6].x;\n"
   "MOV result.texcoord[3].xy, vertex.attrib[2];\n"
   "MOV result.texcoord[3].z, face.x;\n"
   "MOV result.texcoord[3].w, clip.w;\n";

/* Of the higher tiers: a back face is clipped away before there are pixels of it, and
 * the distances to the polygon's edges are as in shaders/glsl/scene.vert */
static const char vp_scene_nv[] =
   "TEMP corner;\n"
   "MOV result.clip[0].x, -face.w;\n"
   "MUL corner.x, vertex.attrib[0].w, 0.25;\n"
   "FRC corner.x, corner.x;\n"
   "MUL corner.x, corner.x, 4.0;\n"
   "SEQ corner.xyz, corner.x, { 0.0, 1.0, 2.0, 0.0 };\n"
   "SGE turned.x, vertex.attrib[0].w, 8.0;\n"
   "SGE turned.y, vertex.attrib[0].w, 4.0;\n"
   "SUB turned.y, turned.y, turned.x;\n"
   "MUL turned.xy, turned, 4.0;\n"
   "MAX corner.yz, corner, turned.xyxx;\n"
   "MUL result.texcoord[4].xyz, corner, clip.w;\n";

/* The depth of the higher tiers is the rasterizer's: the projection puts the near plane's
 * distance in z and nothing else, so that z / w is the reverse z of the ARB tier */
static const char vp_scene_depth[] =
   "PARAM layer = program.env[8];\n"
   "MUL clip.z, clip.z, layer.x;\n";

static const char vp_scene_tail[] =
   "MOV result.position, clip;\n"
   "END\n";

/* env 0: a quad in clip space, env 1: its texture coordinates */
#define VP_POST_TEXT \
   "PARAM rect = program.env[0];\n" \
   "PARAM uv = program.env[1];\n" \
   "PARAM one = { 0, 0, 0, 1 };\n" \
   "ATTRIB corner = vertex.attrib[0];\n" \
   "TEMP p;\n" \
   "SUB p.xy, rect.zwzw, rect;\n" \
   "MAD p.xy, corner, p, rect;\n" \
   "MOV p.zw, one;\n" \
   "MOV result.position, p;\n" \
   "SUB p.xy, uv.zwzw, uv;\n" \
   "MAD result.texcoord[0].xy, corner, p, uv;\n" \
   "END\n"

static const char vp_post_arb[] = "!!ARBvp1.0\n" VP_POST_TEXT;
static const char vp_post_nv[] = "!!NVvp4.0\n" VP_POST_TEXT;

/* env 0: scale and offset to clip space */
static const char vp_ui[] =
   "!!ARBvp1.0\n"
   "PARAM place = program.env[0];\n"
   "PARAM one = { 0, 0, 0, 1 };\n"
   "TEMP p;\n"
   "MAD p.xy, vertex.attrib[0], place, place.zwzw;\n"
   "MOV p.zw, one;\n"
   "MOV result.position, p;\n"
   "MOV result.texcoord[0], vertex.attrib[1];\n"
   "MOV result.texcoord[1], vertex.attrib[2];\n"
   "END\n";

static const char fp_scene_view[] =
   "PARAM v0 = program.env[0];\n"
   "PARAM v1 = program.env[1];\n"
   "PARAM v2 = program.env[2];\n"
   "PARAM v3 = program.env[3];\n"
   "PARAM v4 = program.env[4];\n"
   "PARAM v5 = program.env[5];\n"
   "PARAM v6 = program.env[6];\n"
   "PARAM v7 = program.env[7];\n"
   "ATTRIB view = fragment.texcoord[0];\n"        /* w: > 0 is a back face */
   "ATTRIB normal = fragment.texcoord[1];\n"      /* w: fixed shade */
   "ATTRIB colour = fragment.texcoord[2];\n"
   "ATTRIB tex = fragment.texcoord[3];\n"         /* z: LOD base, w: clip space w */
   "PARAM k = { 0, 1, -1, 0.5 };\n"
   "PARAM small = { 0.0001, 0.999, 0.03125, 2 };\n"
   "PARAM code = { 0.49803921569, 0, 0, 0 };\n"  /* 127 / 255, see shaders/glsl/scene_light.inc */
   "TEMP c, t, keep, w, a, b, f, light;\n";

/* c: the vertex colour, by what a luminous polygon gets. keep: what is below
 * zero in it is not drawn. */
static const char fp_scene_head[] =
   "RCP w.x, tex.w;\n"
   "CMP keep.x, -view.w, k.z, k.y;\n"
   "MOV keep.y, k.y;\n"
   /* selected, not blended: a value that is not used may be infinite */
   "CMP a.x, -d2.y, normal.w, k.x;\n"
   "ADD a.x, a.x, d2.x;\n"
   "MUL c.xyz, colour, a.x;\n"
   "MOV c.w, colour.w;\n"
   /* a translucent pixel is only drawn on its half of the checkerboard, where this
    * is 1 and not 0 */
   "FLR a.xy, fragment.position;\n"
   "ADD a.x, a.x, a.y;\n"
   "ADD a.x, a.x, d0.z;\n"
   "MUL a.x, a.x, k.w;\n"
   "FRC a.x, a.x;\n"
   "MAD keep.w, -a.x, small.w, k.y;\n";

/* What is known not to be drawn before the texture is: back faces, and the other half of
 * a translucent polygon that no highlight can make opaque */
static const char fp_scene_early[] =
   "ADD a.y, keep.w, colour.w;\n"
   "ADD a.y, a.y, d1.y;\n"
   "SUB a.y, a.y, small.y;\n"
   "MOV a.x, keep.x;\n"
   "KIL a.xyyy;\n";

/* close: the nearest edge of the polygon, NearEdge() of shaders/glsl/scene_light.inc. x:
 * how far it is, y: 1 is along x */
static const char fp_edges[] =
   "ATTRIB edge = fragment.texcoord[4];\n"
   "PARAM tiny = { 1.0e-20, 0, 0, 0 };\n"
   "TEMP close, ex, ey, steep;\n"
   "MOV close, k.yxxx;\n"
   "SGT.CC a.x, v7.w, k.x;\n"
   "IF NE.x;\n"
   "MUL a.xyz, edge, w.x;\n"
   "DDX ex.xyz, a;\n"
   "DDY ey.xyz, a;\n"
   "SGE steep.xyz, |ex|, |ey|;\n"
   "CMP b.xyz, -steep, ex, ey;\n"
   "RCP ex.x, b.x;\n"
   "RCP ex.y, b.y;\n"
   "RCP ex.z, b.z;\n"
   "MUL ex.xyz, -a, ex;\n"
   "SGT ey.xyz, |b|, tiny.x;\n"
   "CMP ex.xyz, -ey, ex, k.y;\n"
#define EDGE(n) \
   "SLT a.x, |ex." n "|, |close.x|;\n" \
   "CMP close.x, -a.x, ex." n ", close.x;\n" \
   "CMP close.y, -a.x, steep." n ", close.y;\n"
   EDGE("x") EDGE("y") EDGE("z")
   "ENDIF;\n";

/* The alpha of an opaque pixel next to an edge */
static const char fp_edge_alpha[] =
   "SGE a.x, c.w, small.y;\n"
   "SLT a.y, |close.x|, k.y;\n"
   "MUL.CC a.x, a.x, a.y;\n"
   "MUL c.w, c.w, code.x;\n"
   "IF NE.x;\n"
   "SGT a.y, close.x, k.x;\n"
   "MUL b.x, |close.x|, 16.0;\n"
   "FLR b.x, b.x;\n"
   "MAD b.x, close.y, 32.0, b.x;\n"
   "MAD b.x, a.y, 16.0, b.x;\n"
   "ADD b.x, b.x, 192.0;\n"
   "MUL c.w, b.x, 0.00392156863;\n"
   "ENDIF;\n";

static const char fp_texture_head[] =
   "PARAM low5 = { 0.03125, 0.0078125, 32, 0.0322580645 };\n"
   "PARAM low4 = { 0.0625, 16, 0.9999, 255 };\n"
   "PARAM bank = { 2048, 1024, 128, 0.00390625 };\n"
   "PARAM place = { 0.00048828125, 0.00065104166667, 0.000244140625, 4096 };\n"
   "PARAM from0 = { 1, 0, 0, 0 };\n"
   "PARAM from1 = { 0, 1, 0, 0 };\n"
   "PARAM from2 = { 0, 0, 1, 0 };\n"
   "PARAM from3 = { 0, 0, 0, 1 };\n"
   "TEMP lod, uv, size, base, origin, dim, wrap, inv, weight, at, c0, c1, r0, r1;\n"
   "TEMP low, high, mid, top, alpha, share, across, down, w0, w1, w2, w3, first;\n";

/* The same with integers: the texture memory is one of layers there, with its levels */
static const char fp_texture_head_nv[] =
   "PARAM low5 = { 0, 0, 0, 0.0322580645 };\n"
   "PARAM low4 = { 0, 0, 0.9999, 0 };\n"
   "PARAM from0 = { 1, 0, 0, 0 };\n"
   "PARAM from1 = { 0, 1, 0, 0 };\n"
   "PARAM from2 = { 0, 0, 1, 0 };\n"
   "PARAM from3 = { 0, 0, 0, 1 };\n"
   "TEMP lod, uv, size, wrap, weight, c0, r0, r1;\n"
   "TEMP low, high, mid, top, alpha, share, across, down, w0, w1, w2, w3, first;\n"
   "INT TEMP at, past, base, room, bank, pick, spot;\n"
   "UINT TEMP texel, bits;\n";

static const char fp_lod[] =
   /* x: LOD, y: level, z: the next one's weight, w: > 0 is the microtexture */
   "MUL lod.x, w.x, w.x;\n"
   "MUL lod.x, lod.x, tex.z;\n"
   "LG2 lod.x, lod.x;\n"
   "MOV lod.x, -lod.x;\n"
   "MAX lod.y, lod.x, k.x;\n"
   "MIN lod.y, lod.y, d3.w;\n"
   "FRC lod.z, lod.y;\n"
   "SUB lod.y, lod.y, lod.z;\n"
   "MOV lod.w, k.x;\n";

/* Where the level lod.y is, and how large the texture is in it */
static const char fp_level[] =
   "EX2 a.x, -lod.y;\n"
   "MAD size.xy, d4.zwzw, a.x, place.z;\n"
   "FLR size.xy, size;\n"
   "MAD base.xy, d4, a.x, place.z;\n"
   "FLR base.xy, base;\n"
   "MUL dim.xy, bank, a.x;\n"
   "SGE a.y, lod.y, k.w;\n"
   "MAD a.z, -place.w, a.x, bank.x;\n"
   "MUL origin.x, a.z, a.y;\n"
   "MUL origin.y, bank.y, a.y;\n"
   "MOV uv.xy, tex;\n"
   "MOV wrap, d5;\n";

/* The microtexture instead, where lod.w is above zero: always 128x128, in the
 * other page */
static const char fp_micro[] =
   "MUL a.xy, tex, d6.zwzw;\n"
   "CMP uv.xy, -lod.w, a, uv;\n"
   "CMP size.xy, -lod.w, bank.z, size;\n"
   "CMP base.xy, -lod.w, d6, base;\n"
   "CMP origin.xy, -lod.w, k.x, origin;\n"
   "CMP dim.xy, -lod.w, bank, dim;\n"
   "CMP wrap, -lod.w, k.yyxx, wrap;\n";

/* The two texels a coordinate falls between, on both axes: at.xy and at.zw */
static const char fp_locate[] =
   "RCP inv.x, size.x;\n"
   "RCP inv.y, size.y;\n"
   "FRC r0.xy, uv;\n"
   "MUL a.xy, uv, k.w;\n"
   "FRC a.xy, a;\n"
   "SGE a.xy, a, k.w;\n"
   "MUL a.xy, a, wrap.zwzw;\n"
   "SUB r1.xy, k.y, r0;\n"
   "LRP c0.xy, a, r1, r0;\n"
   "LRP c0.xy, wrap, uv, c0;\n"
   "MAD c0.xy, c0, size, -k.w;\n"
   "FRC weight.xy, c0;\n"
   "FLR c0.xy, c0;\n"
   "ADD c0.xy, c0, k.w;\n"
   "MUL c0.xy, c0, inv;\n"
   "FRC r0.xy, c0;\n"
   "ADD r1.xy, r0, inv;\n"
   "FRC r1.xy, r1;\n"
   "ADD c1.xy, c0, inv;\n"
   "MAD a.xy, -k.w, inv, k.y;\n"
   "MIN c1.xy, c1, a;\n"
   "MAX c0.xy, c0, k.x;\n"
   "LRP at.xy, wrap, r0, c0;\n"
   "LRP a.xy, wrap, r1, c1;\n"
   "MOV at.zw, a.xyxy;\n"
   "MAD at, at, size.xyxy, bank.w;\n"
   "FLR at, at;\n"
   "ADD at, at, base.xyxy;\n"
   "ADD at, at, k.w;\n"
   /* the level repeats past its edges */
   "RCP a.x, dim.x;\n"
   "RCP a.y, dim.y;\n"
   "MUL at, at, a.xyxy;\n"
   "FRC at, at;\n"
   "MAD at, at, dim.xyxy, origin.xyxy;\n"
   "MUL at, at, place.xyxy;\n";

#define FETCH(n, from) \
   "TEX t, at." from ", texture[0], 2D;\n" \
   "MOV low." n ", t.x;\n" \
   "MOV high." n ", t.w;\n"

#define FETCH_BOTH(n, from) \
   "TEX t, at." from ", texture[0], 2D;\n" \
   "TEX a, at." from ", texture[1], 2D;\n" \
   "CMP t, -lod.w, a, t;\n" \
   "MOV low." n ", t.x;\n" \
   "MOV high." n ", t.w;\n"

/* A component is a row of all four texels: top left, top right, bottom left,
 * bottom right */
static const char fp_fetch[] = FETCH("x", "xyxy") FETCH("y", "zyzy") FETCH("z", "xwxw") FETCH("w", "zwzw");
static const char fp_fetch_both[] = FETCH_BOTH("x", "xyxy") FETCH_BOTH("y", "zyzy") FETCH_BOTH("z", "xwxw")
   FETCH_BOTH("w", "zwzw");

/* T1RGB5. high: red, mid: green, low: blue */
static const char fp_decode5[] =
   "MAD low, low, low4.w, k.w;\n"
   "FLR low, low;\n"
   "MAD high, high, low4.w, k.w;\n"
   "FLR high, high;\n"
   "MUL low, low, low5.x;\n"
   "MUL high, high, low5.y;\n"
   "FLR alpha, high;\n"
   "SUB t, high, alpha;\n"
   "MUL t, t, low5.z;\n"
   "FLR high, t;\n"
   "SUB t, t, high;\n"
   "FLR mid, low;\n"
   "SUB low, low, mid;\n"
   "MUL low, low, low5.z;\n"
   "MAD mid, t, low5.z, mid;\n"
   "SUB alpha, k.y, alpha;\n";

/* The formats made of nibbles, highest first: top, high, mid, low */
static const char fp_decode4[] =
   "MAD low, low, low4.w, k.w;\n"
   "FLR low, low;\n"
   "MAD high, high, low4.w, k.w;\n"
   "FLR high, high;\n"
   "MUL low, low, low4.x;\n"
   "MUL high, high, low4.x;\n"
   "FLR mid, low;\n"
   "FLR top, high;\n"
   "SUB low, low, mid;\n"
   "MUL low, low, low4.y;\n"
   "SUB high, high, top;\n"
   "MUL high, high, low4.y;\n";

static const char fp_alpha4[] =
   "MUL alpha, top, d11.x;\n"
   "MAD alpha, high, d11.y, alpha;\n"
   "MAD alpha, mid, d11.z, alpha;\n"
   "MAD alpha, low, d11.w, alpha;\n"
   /* white is transparent */
   "SGE t, alpha, low4.z;\n"
   "SUB t, k.y, t;\n"
   "CMP alpha, -d12.x, t, alpha;\n";

/* The level lod.y with integers. bank: the page and the level. */
static const char fp_level_nv[] =
   "ROUND.S bank.w, lod.y;\n"
   "ROUND.S bank.z, d7.y;\n"
   "ROUND.S room.xy, d4.zwzw;\n"
   "SHR.S room.xy, room, bank.w;\n"
   "ROUND.S base.xy, d4;\n"
   "SHR.S base.xy, base, bank.w;\n"
   "MOV uv.xy, tex;\n"
   "MOV wrap, d5;\n";

static const char fp_micro_nv[] =
   "SGT.CC a.x, lod.w, k.x;\n"
   "IF NE.x;\n"
   "MUL uv.xy, tex, d6.zwzw;\n"
   "MOV.S room.xy, 128;\n"
   "ROUND.S base.xy, d6;\n"
   "SUB.S bank.z, 1, bank.z;\n"
   "MOV.S bank.w, 0;\n"
   "MOV wrap, k.yyxx;\n"
   "ENDIF;\n";

static const char fp_locate_nv[] =
   "I2F.S size.xy, room;\n"
   "FRC r0.xy, uv;\n"
   "MUL a.xy, uv, k.w;\n"
   "FRC a.xy, a;\n"
   "SGE a.xy, a, k.w;\n"
   "MUL a.xy, a, wrap.zwzw;\n"
   "SUB r1.xy, k.y, r0;\n"
   "LRP c0.xy, a, r1, r0;\n"
   "LRP c0.xy, wrap, uv, c0;\n"
   "MAD c0.xy, c0, size, -k.w;\n"
   "FRC weight.xy, c0;\n"
   "FLR.S at.xy, c0;\n"
   "ADD.S past.xy, at, 1;\n"
   "SUB.S spot.xy, room, 1;\n"
   "ROUND.S pick.xy, -wrap;\n"                /* below zero where it repeats */
   "AND.S at.zw, at.xyxy, spot.xyxy;\n"
   "MAX.S at.xy, at, 0;\n"
   "CMP.S at.xy, pick, at.zwzw, at;\n"
   "AND.S past.zw, past.xyxy, spot.xyxy;\n"
   "MIN.S past.xy, past, spot;\n"
   "CMP.S past.xy, pick, past.zwzw, past;\n"
   "MOV.S at.zw, past.xyxy;\n"
   "ADD.S at, at, base.xyxy;\n"
   /* the level repeats past its edges */
   "SHR.S spot, { 2047, 1023, 2047, 1023 }, bank.w;\n"
   "AND.S at, at, spot;\n"
   "MOV.S spot, bank;\n";

#define FETCH_NV(n, from) \
   "MOV.S spot.xy, at." from ";\n" \
   "TXF.U bits, spot, texture[3], ARRAY2D;\n" \
   "MOV.U texel." n ", bits.x;\n"

static const char fp_fetch_nv[] = FETCH_NV("x", "xyxy") FETCH_NV("y", "zyzy") FETCH_NV("z", "xwxw") FETCH_NV("w", "zwzw");

#define DECODE_NV(to, shift, mask) \
   "SHR.U bits, texel, " shift ";\n" \
   "AND.U bits, bits, " mask ";\n" \
   "I2F.U " to ", bits;\n"

static const char fp_decode5_nv[] =
   DECODE_NV("high", "10", "31") DECODE_NV("mid", "5", "31") DECODE_NV("low", "0", "31") DECODE_NV("alpha", "15", "1")
   "SUB alpha, k.y, alpha;\n";

static const char fp_decode4_nv[] =
   DECODE_NV("top", "12", "15") DECODE_NV("high", "8", "15") DECODE_NV("mid", "4", "15") DECODE_NV("low", "0", "15");

/* Transparent texels take their neighbours' colour, one after the other. A row
 * w0 to w3 says whose colour a texel has. */
static const char fp_mix[] =
   "SUB a.xy, k.y, weight;\n"
   "MOV share.xz, a.x;\n"
   "MOV share.yw, weight.x;\n"
   "MUL share.xy, share, a.y;\n"
   "MUL share.zw, share, weight.y;\n"
   "SUB across, alpha.xzyw, alpha.ywxz;\n"
   "MUL across, across, d3.x;\n"
   "SUB down, alpha, alpha.zwxy;\n"
   "MUL down, down, d3.x;\n"
   "CMP w1, -across.x, from0, from1;\n"
   "CMP w2, -down.x, from0, from2;\n"
   "CMP w0, -across.z, w1, from0;\n"
   "CMP w3, -down.y, w1, from3;\n"
   "CMP w0, -down.z, w2, w0;\n"
   "CMP w3, -across.y, w2, w3;\n"
   "CMP w2, -across.w, w3, w2;\n"
   "CMP w1, -down.w, w3, w1;\n"
   "MUL a, w0, share.x;\n"
   "MAD a, w1, share.y, a;\n"
   "MAD a, w2, share.z, a;\n"
   "MAD a, w3, share.w, a;\n"
   "DP4 t.w, alpha, share;\n";

static const char fp_colour5[] =
   "DP4 t.x, high, a;\n"
   "DP4 t.y, mid, a;\n"
   "DP4 t.z, low, a;\n"
   "MUL t.xyz, t, low5.w;\n";

static const char fp_colour4[] =
   "DP4 b.x, top, a;\n"
   "DP4 b.y, high, a;\n"
   "DP4 b.z, mid, a;\n"
   "DP4 b.w, low, a;\n"
   "DP4 t.x, b, d8;\n"
   "DP4 t.y, b, d9;\n"
   "DP4 t.z, b, d10;\n";

static const char fp_next[] =
   "MOV first, t;\n"
   "ADD lod.y, lod.y, k.y;\n";

static const char fp_next_micro[] =
   "MAX a.x, -lod.x, k.x;\n"
   "MUL a.y, a.x, d7.x;\n"
   "MIN a.y, a.y, k.w;\n"
   "CMP lod.z, -a.x, a.y, lod.z;\n"
   "MOV lod.w, a.x;\n";

static const char fp_levels[] =
   "LRP t, lod.z, t, first;\n";

/* Without the second one where nothing of it is seen */
static const char fp_levels_if[] =
   "SGT.CC a.x, lod.z, k.x;\n"
   "IF NE.x;\n";
static const char fp_levels_end[] =
   "ENDIF;\n";

static const char fp_texture_tail[] =
   "SUB a.xyz, k.y, t;\n"
   "CMP t.xyz, -d3.z, a, t;\n"
   "SUB keep.y, t.w, d12.z;\n"
   "MAX t.w, t.w, d3.y;\n"
   "MUL c, c, t;\n";

static const char fp_scene_tail[] =
   "SUB keep.z, c.w, small.z;\n"
   /* f: fog, enable, the spotlight's ellipse, its range */
   "MAD_SAT f.x, -view.z, v1.x, v0.w;\n"
   "MUL f.x, f.x, d0.x;\n"
   "SGE f.y, -view.z, v3.x;\n"
   "SUB a.xy, fragment.position, v2;\n"
   "MUL a.xy, a, v2.zwzw;\n"
   "MUL a.xy, a, a;\n"
   "SUB f.z, k.y, a.x;\n"
   "SUB f.z, f.z, a.y;\n"
   "MAX f.z, f.z, k.x;\n"
   "ADD a.x, v3.x, v3.y;\n"
   "ADD a.x, a.x, view.z;\n"
   "MIN a.x, a.x, k.x;\n"
   "MAD a.x, a.x, v3.z, k.z;\n"
   "MUL a.x, a.x, a.x;\n"
   "RCP a.x, a.x;\n"
   "MUL a.x, a.x, v3.w;\n"
   "MUL f.w, a.x, f.y;\n"
   /* b.x: the sun. Translucent polygons are always clamped. */
   "DP3 b.y, v6, normal;\n"
   "CMP b.x, -d1.x, normal.w, b.y;\n"
   "MIN b.x, b.x, k.y;\n"
   "MAX b.x, b.x, k.z;\n"
   "SGE a.x, c.w, small.y;\n"
   "SUB a.y, k.y, v4.w;\n"
   "MUL a.x, -a.x, a.y;\n"
   "MAX b.x, b.x, a.x;\n"
   "MAD light.xyz, b.x, v6.w, v7.x;\n"
   "MUL a.x, f.w, f.z;\n"
   "MAD light.xyz, v4, a.x, light;\n"
   "MIN light.xyz, light, v7.z;\n"
   "CMP light.xyz, -d0.w, light, k.y;\n"
   "MUL c.xyz, c, light;\n"
   /* the z of the sun's reflection, or a power of its cosine */
   "MUL b.y, b.y, normal.z;\n"
   "MAD b.y, small.w, b.y, -v6.z;\n"
   "MAX b.y, b.y, k.x;\n"
   "MAX b.z, b.x, small.x;\n"
   "POW b.z, b.z, d1.w;\n"
   "MUL b.z, b.z, d2.z;\n"
   "CMP b.y, -d1.z, b.z, b.y;\n"
   "MUL b.y, b.y, d0.y;\n"
   "MUL b.y, b.y, v6.w;\n"
   "CMP b.y, -d1.y, b.y, k.x;\n"
   "MAX_SAT a.x, c.w, b.y;\n"
   "SUB a.y, colour.w, k.y;\n"
   "CMP c.w, a.y, a.x, c.w;\n"
   "ADD c.xyz, c, b.y;\n"
   "MIN c.xyz, c, k.y;\n"
   "MUL a.w, v1.y, f.y;\n"
   "MUL a.w, a.w, f.z;\n"
   "MUL a.xyz, v5, v0;\n"
   "MUL a.xyz, a, a.w;\n"
   "MAD a.xyz, v0, v1.z, a;\n"
   "LRP c.xyz, f.x, a, c;\n"
   "ADD a.x, keep.w, c.w;\n"
   "SUB keep.w, a.x, small.y;\n"
   "KIL keep;\n";

static const char fp_alpha[] =
   "MUL c.w, c.w, code.x;\n";

static const char fp_result[] =
   "MOV result.color, c;\n";

static const char fp_depth[] =
   "MUL a.x, v7.y, d12.y;\n"
   "MUL a.x, a.x, w.x;\n";

/* reverse z, as it is where the depth buffer holds floats or as a logarithm */
static const char fp_depth_float[] =
   "MOV_SAT result.depth.z, a.x;\n";
static const char fp_depth_log[] =
   "PARAM scale = { 0.025, 1, 0, 0 };\n"
   "LG2 a.y, a.x;\n"
   "MAD a.y, a.y, scale.x, scale.y;\n"
   "CMP a.y, -a.x, a.y, k.x;\n"
   "MOV_SAT result.depth.z, a.y;\n";

/* rhi_post_t's uv, a, b, c and 1 / size of what is read */
#define FP_POST \
   "!!ARBfp1.0\n" \
   "PARAM uv = program.env[0];\n" \
   "PARAM pa = program.env[1];\n" \
   "PARAM pb = program.env[2];\n" \
   "PARAM pc = program.env[3];\n" \
   "PARAM size = program.env[4];\n" \
   "PARAM k = { 0, 1, -1, 0.5 };\n"

static const char fp_fog[] =
   "!!ARBfp1.0\n"
   "PARAM uv = program.env[0];\n"
   "PARAM pa = program.env[1];\n"
   "PARAM pb = program.env[2];\n"
   "PARAM pc = program.env[3];\n"
   "PARAM k = { 0, 1, -1, 0.5 };\n"
   "TEMP a, c;\n"
   "SUB a.xy, fragment.position, pb;\n"
   "MUL a.xy, a, pb.zwzw;\n"
   "MUL a.xy, a, a;\n"
   "SUB a.x, k.y, a.x;\n"
   "SUB a.x, a.x, a.y;\n"
   "MAX a.x, a.x, k.x;\n"
   "MUL a.x, a.x, pc.w;\n"
   "MUL c, pc, uv;\n"
   "MAD c.xyz, c, a.x, pa;\n"
   "MOV c.w, pa.w;\n"
   "MOV result.color, c;\n"
   "END\n";

/* shaders/glsl/composite.frag. b: 1.5 and 0.5 of a pixel, c: 1 less those */
static const char fp_composite[] =
   FP_POST
   "PARAM code = { 0.496, 2.0078740157, 1.0078740157, 0.25 };\n"
   "TEMP at, before, after, mid, n0, n1, n2, n3, alpha, marked, other, there, behind, front, a, b;\n"
   "MUL at.xy, fragment.position, size;\n"
   /* at the borders there is the one opposite */
   "SUB before.xy, at, pb;\n"
   "ABS before.xy, before;\n"
   "ADD before.xy, before, pb.zwzw;\n"
   "SUB after.xy, pc, at;\n"
   "ABS after.xy, after;\n"
   "SUB after.xy, pc.zwzw, after;\n"
   "TEX mid, at, texture[0], 2D;\n"
   "MOV a.x, before.x;\n"
   "MOV a.y, at.y;\n"
   "TEX n0, a, texture[0], 2D;\n"
   "MOV a.x, after.x;\n"
   "TEX n1, a, texture[0], 2D;\n"
   "MOV a.x, at.x;\n"
   "MOV a.y, before.y;\n"
   "TEX n2, a, texture[0], 2D;\n"
   "MOV a.y, after.y;\n"
   "TEX n3, a, texture[0], 2D;\n"
   "MOV alpha.x, n0.w;\n"
   "MOV alpha.y, n1.w;\n"
   "MOV alpha.z, n2.w;\n"
   "MOV alpha.w, n3.w;\n"
   "SLT marked, alpha, code.x;\n"
   /* the others' alphas: 1, or what is above a half */
   "MAD other, alpha, code.y, -code.z;\n"
   "SUB a, alpha, k.w;\n"
   "SUB b, k.y, marked;\n"
   "CMP other, a, b, other;\n"
   /* the average of the translucent ones, b.x: how many */
   "MUL there, n0, marked.x;\n"
   "MAD there, n1, marked.y, there;\n"
   "MAD there, n2, marked.z, there;\n"
   "MAD there, n3, marked.w, there;\n"
   "DP4 b.x, marked, k.y;\n"
   "MAX a.x, b.x, k.y;\n"
   "RCP a.x, a.x;\n"
   "MUL there, there, a.x;\n"
   "MUL there.w, there.w, code.y;\n"
   /* and of the others, premultiplied */
   "MUL behind.xyz, n0, other.x;\n"
   "MAD behind.xyz, n1, other.y, behind;\n"
   "MAD behind.xyz, n2, other.z, behind;\n"
   "MAD behind.xyz, n3, other.w, behind;\n"
   "DP4 behind.w, other, k.y;\n"
   "MUL behind, behind, code.w;\n"
   /* a translucent one, mixed with those of the other pattern */
   "MUL b.y, mid.w, code.y;\n"
   "ADD a.x, b.y, k.y;\n"
   "SUB a.x, a.x, there.w;\n"
   "MUL a.x, a.x, k.w;\n"
   "LRP front.xyz, a.x, mid, there;\n"
   "MOV front.w, k.y;\n"
   "SUB a.x, k.w, b.x;\n"
   "CMP front.xyz, a.x, front, mid;\n"
   "CMP front.w, a.x, k.y, b.y;\n"
   /* one that is not, behind them */
   "SUB a.x, b.x, k.y;\n"
   "CMP there, -a.x, there, k.x;\n"
   "SUB a.x, mid.w, code.x;\n"
   "CMP front, a.x, front, there;\n"
   "SUB b.y, b.y, code.z;\n"
   "SUB a.y, mid.w, k.w;\n"
   "CMP b.y, a.y, k.y, b.y;\n"
   "MUL n0.xyz, mid, b.y;\n"
   "MOV n0.w, b.y;\n"
   "CMP behind, a.x, behind, n0;\n"
   /* premultiplied */
   "SUB a.x, k.y, front.w;\n"
   "MUL n0.xyz, front, front.w;\n"
   "MOV n0.w, front.w;\n"
   "MAD result.color, behind, a.x, n0;\n"
   "END\n";

/* The same with anti-aliased edges. a: the last column and row. The bits of an alpha from 192
 * on: which neighbour an edge is towards, and how far that is. */
static const char fp_composite_edges[] =
   "!!NVfp4.0\n"
   "PARAM last = program.env[1];\n"
   "PARAM k = { 0, 1, 2.0078740157, 0.5 };\n"
   "PARAM code = { 0.496, 255, -128, 0.0158730159 };\n"
   "TEMP mid, n0, n1, n2, n3, alpha, marked, solid, own, there, behind, front, a, b;\n"
   "INT TEMP at, before, after, to, border, bits, away, hit;\n"
   "TRUNC.S at.xy, fragment.position;\n"
   "MOV.S at.zw, 0;\n"
   "ROUND.S border.xy, last;\n"
   /* at the borders there is the one opposite */
   "SUB.S before.xy, at, 1;\n"
   "CMP.S before.xy, before, 1, before;\n"
   "ADD.S after.xy, at, 1;\n"
   "SUB.S to.xy, border, after;\n"
   "SUB.S to.zw, border.xyxy, 1;\n"
   "CMP.S after.xy, to, to.zwzw, after;\n"
   "TXF mid, at, texture[0], 2D;\n"
   "MOV.S to, at;\n"
   "MOV.S to.x, before.x;\n"
   "TXF n0, to, texture[0], 2D;\n"
   "MOV.S to.x, after.x;\n"
   "TXF n1, to, texture[0], 2D;\n"
   "MOV.S to.x, at.x;\n"
   "MOV.S to.y, before.y;\n"
   "TXF n2, to, texture[0], 2D;\n"
   "MOV.S to.y, after.y;\n"
   "TXF n3, to, texture[0], 2D;\n"
   "MOV alpha.x, n0.w;\n"
   "MOV alpha.y, n1.w;\n"
   "MOV alpha.z, n2.w;\n"
   "MOV alpha.w, n3.w;\n"
   "SLT marked, alpha, code.x;\n"
   /* the average of the translucent ones, b.x: how many */
   "MUL there, n0, marked.x;\n"
   "MAD there, n1, marked.y, there;\n"
   "MAD there, n2, marked.z, there;\n"
   "MAD there, n3, marked.w, there;\n"
   "MUL there.w, there.w, k.z;\n"
   "DP4 b.x, marked, k.y;\n"
   "MAX a.x, b.x, k.y;\n"
   "RCP a.x, a.x;\n"
   "MUL front, there, a.x;\n"
   /* the alphas of what is not translucent, in front of what is there without any 3D */
#define SOLID(to, from) \
   "MAD a, " from ", code.y, code.z;\n" \
   "SGT " to ", a, 63.5;\n" \
   "MUL a, a, code.w;\n" \
   "CMP " to ", -" to ", k.y, a;\n" \
   "SUB a, " from ", k.w;\n" \
   "CMP " to ", a, k.y, " to ";\n"
   SOLID("solid", "alpha") SOLID("own", "mid.w")
   "MOV n0.w, k.y;\n"
   "MOV n1.w, k.y;\n"
   "MOV n2.w, k.y;\n"
   "MOV n3.w, k.y;\n"
   "MUL n0, n0, solid.x;\n"
   "MUL n1, n1, solid.y;\n"
   "MUL n2, n2, solid.z;\n"
   "MUL n3, n3, solid.w;\n"
   "SLT.CC a.x, mid.w, code.x;\n"
   "IF NE.x;\n"
   /* a translucent one, mixed with those of the other pattern */
   "MUL mid.w, mid.w, k.z;\n"
   "SGT.CC a.x, b.x, k.x;\n"
   "IF NE.x;\n"
   "ADD a.x, mid.w, k.y;\n"
   "SUB a.x, a.x, front.w;\n"
   "MUL a.x, a.x, k.w;\n"
   "LRP front.xyz, a.x, mid, front;\n"
   "MOV front.w, k.y;\n"
   "MOV behind, k.x;\n"
   "ELSE;\n"
   "MOV front, mid;\n"
   "ADD behind, n0, n1;\n"
   "ADD behind, behind, n2;\n"
   "ADD behind, behind, n3;\n"
   "MUL behind, behind, 0.25;\n"
   "ENDIF;\n"
   "ELSE;\n"
   "MOV mid.w, k.y;\n"
   "MUL behind, mid, own.x;\n"
   "SLT.CC a.x, b.x, 1.5;\n"
   "IF NE.x;\n"
   "MOV front, k.x;\n"
   "ENDIF;\n"
   /* none of them translucent, and none on the diagonals, away from the borders */
   "SUB.S to.xy, border, at;\n"
   "MIN.S to.xy, to, at;\n"
   "MIN.S to.x, to.x, to.y;\n"
   "I2F.S a.x, to.x;\n"
   "SGT a.x, a.x, k.x;\n"
   "SLT a.y, b.x, k.w;\n"
   "MUL.CC a.x, a.x, a.y;\n"
   "IF NE.x;\n"
   "MOV.S to, at;\n"
   "MOV.S to.xy, before;\n"
   "TXF a, to, texture[0], 2D;\n"
   "MOV b.x, a.w;\n"
   "MOV.S to.x, after.x;\n"
   "TXF a, to, texture[0], 2D;\n"
   "MOV b.y, a.w;\n"
   "MOV.S to.y, after.y;\n"
   "TXF a, to, texture[0], 2D;\n"
   "MOV b.z, a.w;\n"
   "MOV.S to.x, before.x;\n"
   "TXF a, to, texture[0], 2D;\n"
   "MOV b.w, a.w;\n"
   "MIN b.xy, b, b.zwzw;\n"
   "MIN b.x, b.x, b.y;\n"
   "SGT.CC b.x, b.x, code.x;\n"
   "IF NE.x;\n"
   "TXF a, at, texture[0], 2D;\n"
#define EDGES(from, sides, reach) \
   "MAD b, " from ", code.y, k.w;\n" \
   "FLR.S bits, b;\n" \
   "SUB.S bits, bits, 192;\n" \
   "AND.S away, bits, 15;\n" \
   "SGE.S hit, bits, 0;\n" \
   "SHR.S bits, bits, 4;\n" \
   "AND.S bits, bits, 3;\n" \
   "SEQ.S bits, bits, " sides ";\n" \
   "AND.S hit, hit, bits;\n" \
   "I2F.S a, away;\n" \
   "MAD a, a, 0.0625, 0.03125;\n" \
   reach \
   "MAX a, a, k.x;\n" \
   "CMP.S hit, hit, 1, 0;\n" \
   "I2F.S b, hit;\n" \
   "MUL a, a, b;\n" \
   "LRP behind, a.x, n0, behind;\n" \
   "LRP behind, a.y, n1, behind;\n" \
   "LRP behind, a.z, n2, behind;\n" \
   "LRP behind, a.w, n3, behind;\n"
   /* how far its own edges let the neighbours through, and then those reach into it */
   EDGES("a.w", "{ 2, 3, 0, 1 }", "SUB a, k.w, a;\n")
   EDGES("alpha", "{ 3, 2, 1, 0 }", "SUB a, a, k.w;\n")
   "ENDIF;\n"
   "ENDIF;\n"
   "ENDIF;\n"
   /* premultiplied */
   "SUB a.x, k.y, front.w;\n"
   "MUL n0.xyz, front, front.w;\n"
   "MOV n0.w, front.w;\n"
   "MAD result.color, behind, a.x, n0;\n"
   "END\n";

static const char fp_ui[] =
   "!!ARBfp1.0\n"
   "TEMP t;\n"
   "TEX t, fragment.texcoord[0], texture[0], 2D;\n"
   "MUL result.color, t, fragment.texcoord[1];\n"
   "END\n";

/* A 2D layer. a: size, 1 / size */
static const char fp_tile[] =
   "!!ARBfp1.0\n"
   "TEX result.color, fragment.texcoord[0], texture[0], 2D;\n"
   "END\n";

static const char fp_tile_biquintic[] =
   FP_POST
   "PARAM n = { 6, -15, 10, 0 };\n"
   "ATTRIB tc = fragment.texcoord[0];\n"
   "TEMP p, i, f, g, c;\n"
   "MAD p.xy, tc, pa, k.w;\n"
   "FLR i.xy, p;\n"
   "SUB f.xy, p, i;\n"
   "MAD g.xy, f, n.x, n.y;\n"
   "MAD g.xy, g, f, n.z;\n"
   "MUL g.xy, g, f;\n"
   "MUL g.xy, g, f;\n"
   "MAD g.xy, g, f, -k.w;\n"
   "ADD p.xy, i, g;\n"
   "MUL p.xy, p, pa.zwzw;\n"
   "TEX c, p, texture[0], 2D;\n"
   "TEX p, tc, texture[0], 2D;\n"
   "MOV c.w, p.w;\n"
   "MOV result.color, c;\n"
   "END\n";

/* The four weights of a cubic at @f */
#define CUBIC(out, f) \
   "SUB n, one234, " f ";\n" \
   "MUL s, n, n;\n" \
   "MUL s, s, n;\n" \
   "MOV " out ".x, s.x;\n" \
   "MAD " out ".y, s.x, m.x, s.y;\n" \
   "MAD " out ".z, s.y, m.x, s.z;\n" \
   "MAD " out ".z, s.x, m.y, " out ".z;\n" \
   "SUB " out ".w, m.y, " out ".x;\n" \
   "SUB " out ".w, " out ".w, " out ".y;\n" \
   "SUB " out ".w, " out ".w, " out ".z;\n" \
   "MUL " out ", " out ", m.z;\n"

static const char fp_tile_bicubic[] =
   FP_POST
   "PARAM one234 = { 1, 2, 3, 4 };\n"
   "PARAM m = { -4, 6, 0.16666666667, 0 };\n"
   "PARAM around = { -0.5, 1.5, -0.5, 1.5 };\n"
   "ATTRIB tc = fragment.texcoord[0];\n"
   "TEMP p, i, f, n, s, xc, yc, g, o, t0, t1, t2, t3;\n"
   "MAD p.xy, tc, pa, -k.w;\n"
   "FLR i.xy, p;\n"
   "SUB f.xy, p, i;\n"
   CUBIC("xc", "f.x")
   CUBIC("yc", "f.y")
   "ADD g.x, xc.x, xc.y;\n"
   "ADD g.y, xc.z, xc.w;\n"
   "ADD g.z, yc.x, yc.y;\n"
   "ADD g.w, yc.z, yc.w;\n"
   "MOV o.x, xc.y;\n"
   "MOV o.y, xc.w;\n"
   "MOV o.z, yc.y;\n"
   "MOV o.w, yc.w;\n"
   "RCP n.x, g.x;\n"
   "RCP n.y, g.y;\n"
   "RCP n.z, g.z;\n"
   "RCP n.w, g.w;\n"
   "MAD o, o, n, around;\n"
   "ADD o, o, i.xxyy;\n"
   "MUL o, o, pa.zzww;\n"
   "TEX t0, o.ywyw, texture[0], 2D;\n"
   "TEX t1, o.xwxw, texture[0], 2D;\n"
   "TEX t2, o.yzyz, texture[0], 2D;\n"
   "TEX t3, o.xzxz, texture[0], 2D;\n"
   /* the two pairs of weights add up to one */
   "LRP t0, g.x, t1, t0;\n"
   "LRP t2, g.x, t3, t2;\n"
   "LRP result.color, g.z, t2, t0;\n"
   "END\n";

/* The supersampled picture's average is in c */
static const char fp_resolve_tail[] =
   "PARAM from = { 0.94786729858, 0.0521327014218, 2.4, 0.0773993808 };\n"
   "PARAM to = { 12.92, 1.055, -0.055, 0.41666666667 };\n"
   "PARAM edge = { 0.04045, 0.0031308, 0.0001, 0.000001 };\n"
   "TEMP l, p, q;\n"
   /* sRGB's curve, or a power */
   "MAD p.xyz, c, from.x, from.y;\n"
   "POW q.x, p.x, from.z;\n"
   "POW q.y, p.y, from.z;\n"
   "POW q.z, p.z, from.z;\n"
   "MUL p.xyz, c, from.w;\n"
   "SUB l.xyz, edge.x, c;\n"
   "CMP l.xyz, l, q, p;\n"
   "MAX p.xyz, c, edge.w;\n"
   "MAX p.w, uv.x, edge.z;\n"
   "POW q.x, p.x, p.w;\n"
   "POW q.y, p.y, p.w;\n"
   "POW q.z, p.z, p.w;\n"
   "CMP l.xyz, -uv.x, q, l;\n"
   "DP3 p.x, l, pa;\n"
   "DP3 p.y, l, pb;\n"
   "DP3 p.z, l, pc;\n"
   "MAX l.xyz, p, edge.w;\n"
   "POW q.x, l.x, to.w;\n"
   "POW q.y, l.y, to.w;\n"
   "POW q.z, l.z, to.w;\n"
   "MAD q.xyz, q, to.y, to.z;\n"
   "MUL l.xyz, p, to.x;\n"
   "SUB p.xyz, edge.y, p;\n"
   "CMP l.xyz, p, q, l;\n"
   "CMP c.xyz, -uv.y, l, c;\n"
   "MOV c.w, k.y;\n"
   "MOV result.color, c;\n"
   "END\n";

/*
 * The polygons of the Model 2: what model2.vert and model2_frag.inc of shaders/glsl draw,
 * without integers, as d3d9_model2.hlsl of shaders/hlsl does it. Its comments are what the
 * registers here are about: tex, sides, rect, wrap, look, mode and micro.
 */
static const char vp_model2[] =
   "PARAM p0 = program.env[0];\n"
   "PARAM p1 = program.env[1];\n"
   "PARAM p2 = program.env[2];\n"
   "PARAM p3 = program.env[3];\n"
   "PARAM k = { 0, 1, -1, 0.5 };\n"
   "PARAM bits0 = { 0.0001220703125, 0.00006103515625, 0.00390625, 0.001953125 };\n"
   "PARAM bits1 = { 0.015625, 0.0078125, 0.000244140625, 0.000030517578125 };\n"
   "PARAM two = { 2, 0, 0, 0 };\n"
   "PARAM light = { 0.01556396484375, 0, 0, 0 };\n"
   "PARAM eights = { 0.125, 8, 4, 32 };\n"
   "PARAM size = { 2048, 255, 128, 0.0009765625 };\n"
   "ATTRIB at = vertex.attrib[0];\n"
   "ATTRIB clip = vertex.attrib[1];\n"
   "ATTRIB header = vertex.attrib[4];\n"
   "ATTRIB colour = vertex.attrib[5];\n"
   "TEMP h, l, m, n, t, q;\n"
   "MUL h, header.x, bits0;\n"
   "FLR h, h;\n"
   "MUL h, h, k.w;\n"
   "FRC h, h;\n"
   "SGE h, h, k.w;\n"
   "MUL l, header.x, bits1;\n"
   "FLR l, l;\n"
   "MUL l, l, k.w;\n"
   "FRC l, l;\n"
   "SGE l, l, k.w;\n"
   "MUL m.x, header.y, bits0.x;\n"
   "MUL m.y, header.y, bits1.z;\n"
   "FLR m.xy, m;\n"
   "MUL m.xy, m, k.w;\n"
   "FRC m.xy, m;\n"
   "SGE m.xy, m, k.w;\n"
   "MUL t.x, header.x, eights.x;\n"
   "FLR t.y, t.x;\n"
   "MUL t.y, t.y, eights.x;\n"
   "FRC n.xy, t;\n"
   "MUL n.xy, n, eights.y;\n"
   "MUL t.x, at.x, p0.x;\n"
   "MAD t.x, at.z, p2.x, t.x;\n"
   "MUL t.y, at.y, p1.x;\n"
   "MAD t.y, at.z, p3.x, t.y;\n"
   "MAD t.z, at.w, two.x, -k.y;\n"
   "MUL t.z, t.z, at.z;\n"
   "MOV t.w, at.z;\n"
   "MOV result.position, t;\n";

/* t: free. q: rect, n: the size's logarithms, m: the sheet and the microtexture's column */
static const char vp_model2_place[] =
   "MAD q.x, -clip.x, at.z, at.x;\n"
   "ADD t.x, clip.z, k.y;\n"
   "MAD q.y, t.x, at.z, -at.x;\n"
   "MAD q.z, -clip.y, at.z, at.y;\n"
   "ADD t.x, vertex.attrib[3].x, k.y;\n"
   "MAD q.w, t.x, at.z, -at.y;\n"
   "SLT t.x, h.y, h.x;\n"
   "SUB t.y, k.y, t.x;\n"
   "MUL q, q, t.y;\n"
   "SUB q, q, t.x;\n"
   "MOV result.texcoord[1], q;\n"
   "MUL t.x, header.y, bits1.x;\n"
   "MUL t.y, header.y, size.w;\n"
   "MUL t.y, t.y, k.w;\n"
   "FRC t.xy, t;\n"
   "MUL q.x, t.x, size.x;\n"
   "MUL q.y, t.y, eights.w;\n"
   "FLR q.y, q.y;\n"
   "MUL q.y, q.y, eights.w;\n"
   "ADD n.xy, n, k.w;\n"
   "FLR n.xy, n;\n"
   "EX2 q.z, n.x;\n"
   "EX2 q.w, n.y;\n"
   "MUL q.zw, q, eights.w;\n";

static const char vp_model2_full[] =
   "MOV result.texcoord[2], q;\n"
   "MOV result.texcoord[0].xy, vertex.attrib[2];\n"
   "MOV result.texcoord[0].z, at.z;\n"
   "MOV result.texcoord[0].w, vertex.attrib[6].x;\n"
   "SUB t.xy, k.y, h.zwzw;\n"
   "MUL t.xy, t, l;\n"
   "MOV result.texcoord[3].xy, h.zwzw;\n"
   "MOV result.texcoord[3].zw, t.xyxy;\n"
   "MUL t.x, colour.x, size.y;\n"
   "MOV t.y, h.y;\n"
   "MAD t.z, colour.y, size.y, k.w;\n"
   "MUL t.z, t.z, bits0.z;\n"
   "MUL t.w, header.z, bits1.x;\n"
   "FLR t.w, t.w;\n"
   "ADD t.w, t.w, k.w;\n"
   "MUL t.w, t.w, size.w;\n"
   "MOV result.texcoord[4], t;\n"
   "MIN t.y, n.x, n.y;\n"
   "ADD t.y, t.y, eights.z;\n"
   "MOV t.x, h.x;\n"
   "MOV t.z, m.y;\n"
   "MOV t.w, l.z;\n"
   "MOV result.texcoord[5], t;\n"
   "MUL t.x, header.x, bits1.z;\n"
   "FRC t.x, t.x;\n"
   "MUL t.x, t.x, eights.z;\n"
   "FLR t.w, t.x;\n"
   "EX2 q.x, t.w;\n"
   "ADD q.x, q.x, k.w;\n"
   "FLR q.x, q.x;\n"
   "EX2 t.z, q.x;\n"
   "EX2 t.w, -t.w;\n"
   "MUL t.x, m.x, size.z;\n"
   "MUL t.y, header.y, bits0.y;\n"
   "FLR t.y, t.y;\n"
   "MUL t.y, t.y, size.z;\n"
   "MOV result.texcoord[6], t;\n"
   "MOV result.texcoord[7], l.w;\n"
   "END\n";

/* Where the texels are to be filtered by the sampler */
static const char vp_model2_lite[] =
   "RCP t.x, q.z;\n"
   "RCP t.y, q.w;\n"
   "MUL m.zw, t.xyxy, k.w;\n"
   "MOV result.texcoord[6], m.zwzw;\n"
   "ADD t.zw, h, k.y;\n"
   "MOV result.texcoord[3].xy, t.zwzw;\n"
   "MOV result.texcoord[3].zw, -h;\n"
   "RCP n.z, t.z;\n"
   "RCP n.w, t.w;\n"
   "MUL t.xy, t, n.zwzw;\n"
   "MUL t.xy, t, vertex.attrib[2];\n"
   "MUL t.zw, h, k.w;\n"
   "ADD result.texcoord[0].xy, t, t.zwzw;\n"
   "MOV result.texcoord[0].z, at.z;\n"
   "MUL result.texcoord[0].w, vertex.attrib[6].x, bits1.y;\n"
   "SUB q.x, size.x, q.x;\n"
   "MUL t.x, size.x, k.w;\n"
   "SUB q.y, t.x, q.y;\n"
   "MUL t.x, size.w, k.w;\n"
   "MUL result.texcoord[2], q, t.x;\n"
   "MUL t.x, colour.x, size.y;\n"
   "MUL t.y, t.x, h.y;\n"
   "MUL t.z, t.x, k.w;\n"
   "MUL t.z, t.z, k.w;\n"
   "FLR t.z, t.z;\n"
   "ADD t.z, t.z, k.w;\n"
   "SUB t.w, k.y, h.y;\n"
   "MUL t.z, t.z, t.w;\n"
   "MAD t.z, h.y, k.w, t.z;\n"
   "MUL result.texcoord[4].x, t.y, light.x;\n"
   "MUL result.texcoord[4].y, t.z, bits1.x;\n"
   "MAD t.z, colour.y, size.y, k.w;\n"
   "MUL result.texcoord[4].z, t.z, bits0.z;\n"
   "MUL t.w, header.z, bits1.x;\n"
   "FLR t.w, t.w;\n"
   "ADD t.w, t.w, k.w;\n"
   "MUL result.texcoord[4].w, t.w, size.w;\n"
   "MIN t.y, n.x, n.y;\n"
   "ADD t.y, t.y, eights.z;\n"
   "MOV t.x, h.x;\n"
   "MOV t.z, m.y;\n"
   "MOV t.w, l.w;\n"
   "MOV result.texcoord[5], t;\n"
   "END\n";

/* lod: LOD, level, the highest one, 1 where white is a texel. more: how much of the next
 * level, 1 if that is the microtexture. d: 1 where it is mirrored, 1 where the texels at
 * its sides are not mixed with those of the opposite. */
static const char fp_model2_head[] =
   "ATTRIB tex = fragment.texcoord[0];\n"
   "ATTRIB rect = fragment.texcoord[2];\n"
   "ATTRIB wrap = fragment.texcoord[3];\n"
   "ATTRIB look = fragment.texcoord[4];\n"
   "ATTRIB mode = fragment.texcoord[5];\n"
   "ATTRIB micro = fragment.texcoord[6];\n"
   "PARAM k = { 0, 1, -1, 0.5 };\n"
   "PARAM n = { 0.25, 256, 0.00390625, 128 };\n"
   "PARAM e = { 0.000244140625, 2048, 1024, 0.00048828125 };\n"
   "PARAM g = { 15, 16, 1023.5, 127.5 };\n"
   "PARAM s = { 0.0000152587890625, 0.0009765625, 0.0078125, 63.5 };\n"
   "PARAM r = { 63, 0.015625, 255, 127 };\n"
   "TEMP at, lod, more, scale, size, from, sheet, uv, inv, first, second, part, edge;\n"
   "TEMP x, y, row, t, l, a, b, c, d, mixed, there, value;\n"
   "KIL fragment.texcoord[1];\n"
   "FLR a.zw, fragment.position.xyxy;\n"
   "ADD a.z, a.z, a.w;\n"
   "MUL a.z, a.z, k.w;\n"
   "FRC a.z, a.z;\n"
   "SGE a.w, fragment.texcoord[7].x, k.w;\n"
   "MAD a.y, -a.w, a.z, k.w;\n"
   "SUB a.y, a.y, n.x;\n"
   "KIL a.y;\n"
   "LG2 a.x, tex.z;\n"
   "ADD a.x, a.x, s.x;\n"
   "FLR a.x, a.x;\n"
   "EX2 a.y, -a.x;\n"
   "MUL a.y, a.y, tex.z;\n"
   "SUB a.y, a.y, k.y;\n"
   "MAD a.y, a.y, n.w, s.y;\n"
   "FLR a.y, a.y;\n"
   "MAD a.y, a.y, s.z, k.y;\n"
   "LG2 a.y, a.y;\n"
   "MAD a.y, a.y, n.y, n.z;\n"
   "FLR a.y, a.y;\n"
   "MAD lod.x, a.x, n.y, a.y;\n"
   "ADD a.z, tex.w, k.w;\n"
   "FLR a.z, a.z;\n"
   "SUB lod.x, lod.x, a.z;\n"
   "ADD a.x, mode.y, k.w;\n"
   "FLR lod.z, a.x;\n"
   "MUL a.y, lod.x, s.z;\n"
   "FLR a.z, a.y;\n"
   "MAX a.z, a.z, k.x;\n"
   "MIN lod.y, a.z, lod.z;\n"
   "FRC a.y, a.y;\n"
   "MAD a.y, a.y, n.w, k.w;\n"
   "FLR a.y, a.y;\n"
   "ADD a.y, a.y, a.y;\n"
   "SUB a.z, lod.y, lod.z;\n"
   "CMP a.y, a.z, a.y, k.x;\n"
   "CMP more.x, -lod.x, a.y, k.x;\n"
   "SGE a.x, mode.w, k.w;\n"
   "CMP more.y, lod.x, a.x, k.x;\n"
   "MAD a.x, -lod.x, micro.w, n.z;\n"
   "FLR a.x, a.x;\n"
   "MIN a.x, a.x, r.w;\n"
   "CMP more.x, -more.y, a.x, more.x;\n"
   "MUL at.xy, tex, n.y;\n"
   "ABS a.xy, at;\n"
   "FLR a.xy, a;\n"
   "CMP at.xy, at, -a, a;\n"
   "ADD sheet.y, mode.z, k.w;\n"
   "FLR sheet.y, sheet.y;\n"
   "SGE d.xy, wrap, k.w;\n"
   "SGE d.zw, k.w, wrap;\n"
   "SGE lod.w, k.w, mode.x;\n";

/* The level lod.y */
static const char fp_model2_level[] =
   "EX2 scale.x, -lod.y;\n"
   "ADD size.xy, rect.zwzw, k.w;\n"
   "FLR size.xy, size;\n"
   "MAD size.xy, size, scale.x, k.w;\n"
   "FLR size.xy, size;\n"
   "ADD from.xy, rect, k.w;\n"
   "FLR from.xy, from;\n"
   "SUB from.xy, from, e.yzyz;\n"
   "MAD from.xy, from, scale.x, e.x;\n"
   "FLR from.xy, from;\n"
   "ADD from.xy, from, e.yzyz;\n"
   "MUL a.x, lod.y, k.w;\n"
   "FRC a.x, a.x;\n"
   "SGE a.x, a.x, n.x;\n"
   "SUB sheet.x, sheet.y, a.x;\n"
   "ABS sheet.x, sheet.x;\n"
   "MAD uv.xy, at, scale.x, e.x;\n"
   "FLR uv.xy, uv;\n";

static const char fp_model2_micro[] =
   "CMP size.xy, -more.y, n.w, size;\n"
   "ADD b.xyz, micro, k.w;\n"
   "FLR b.xyz, b;\n"
   "CMP from.xy, -more.y, b, from;\n"
   "SUB a.x, k.y, sheet.y;\n"
   "CMP sheet.x, -more.y, a.x, sheet.x;\n"
   "MUL b.xy, at, b.z;\n"
   "CMP uv.xy, -more.y, b, uv;\n";

/* t: the brightness, 0 to 255, and how much of it is there */
static const char fp_model2_texels[] =
   "RCP inv.x, size.x;\n"
   "RCP inv.y, size.y;\n"
   "MUL a.xy, uv, n.z;\n"
   "MUL a.xy, a, inv;\n"
   "FLR a.xy, a;\n"
   "MUL a.xy, a, k.w;\n"
   "FRC a.xy, a;\n"
   "SGE a.xy, a, n.x;\n"
   "MUL a.xy, a, d;\n"
   "SUB b.xy, -uv, k.y;\n"
   "CMP uv.xy, -a, b, uv;\n"
   "SUB uv.xy, uv, n.w;\n"
   "MUL first.xy, uv, n.z;\n"
   "FLR first.xy, first;\n"
   "MAD part.xy, first, -n.y, uv;\n"
   "MUL a.xy, first, inv;\n"
   "FLR a.xy, a;\n"
   "MAD first.xy, a, -size, first;\n"
   "ADD second.xy, first, k.y;\n"
   "SUB a.xy, second, size;\n"
   "ADD a.xy, a, k.w;\n"
   "CMP second.xy, a, second, k.x;\n"
   "SUB a.xy, second, k.w;\n"
   "CMP edge.xy, a, d.zwzw, k.x;\n"
   "SGE b.xy, part, g.w;\n"
   "CMP a.xy, -b, k.y, first;\n"
   "CMP second.xy, -edge, a, second;\n"
   "SUB c.xy, first, k.y;\n"
   "CMP c.xy, -b, k.x, c;\n"
   "CMP first.xy, -edge, c, first;\n"
   "CMP c.xy, -b, k.x, n.y;\n"
   "CMP part.xy, -edge, c, part;\n"
   "MOV x.xz, first.x;\n"
   "MOV x.yw, second.x;\n"
   "ADD x, x, from.x;\n"
   "MOV y.xy, first.y;\n"
   "MOV y.zw, second.y;\n"
   "ADD y, y, from.y;\n"
   "SGE row, y, g.z;\n"
   "MUL row, row, e.z;\n"
   "ADD x, x, row;\n"
   "ADD x, x, k.w;\n"
   "MUL x, x, e.w;\n"
   "SUB y, y, row;\n"
   "MAD b.x, sheet.x, e.z, k.w;\n"
   "ADD y, y, b.x;\n"
   "MUL y, y, e.w;\n"
   "MOV b.x, x.x;\n"
   "MOV b.y, y.x;\n"
   "MOV b.z, x.y;\n"
   "MOV b.w, y.y;\n"
   "MOV c.x, x.z;\n"
   "MOV c.y, y.z;\n"
   "MOV c.z, x.w;\n"
   "MOV c.w, y.w;\n"
   "TEX t, b, texture[0], 2D;\n"
   "MOV l.x, t.x;\n"
   "MOV a.x, t.w;\n"
   "TEX t, b.zwzw, texture[0], 2D;\n"
   "MOV l.y, t.x;\n"
   "MOV a.y, t.w;\n"
   "TEX t, c, texture[0], 2D;\n"
   "MOV l.z, t.x;\n"
   "MOV a.z, t.w;\n"
   "TEX t, c.zwzw, texture[0], 2D;\n"
   "MOV l.w, t.x;\n"
   "MOV a.w, t.w;\n"
   "MAX a, a, lod.w;\n"
   "MAD l, l, g.x, k.w;\n"
   "FLR l, l;\n"
   "MUL l, l, g.y;\n"
   "SUB b, a, k.w;\n"
   "CMP l.x, b.x, l.y, l.x;\n"
   "CMP l.y, b.y, l.x, l.y;\n"
   "CMP l.z, b.z, l.w, l.z;\n"
   "CMP l.w, b.w, l.z, l.w;\n"
   "SUB c.xy, l.ywyw, l.xzxz;\n"
   "MUL c.xy, c, part.x;\n"
   "MUL c.xy, c, n.z;\n"
   "FLR c.xy, c;\n"
   "ADD mixed.xy, c, l.xzxz;\n"
   "SUB c.xy, a.ywyw, a.xzxz;\n"
   "MUL c.xy, c, part.x;\n"
   "MAD c.xy, c, n.z, a.xzxz;\n"
   "MAD c.xy, c, n.w, n.z;\n"
   "FLR there.xy, c;\n"
   "ADD b.xy, a.xzxz, a.ywyw;\n"
   "SUB b.xy, b, k.w;\n"
   "CMP mixed.x, b.x, mixed.y, mixed.x;\n"
   "CMP mixed.y, b.y, mixed.x, mixed.y;\n"
   "MOV c.x, mixed.x;\n"
   "MOV c.y, there.x;\n"
   "MOV c.z, mixed.y;\n"
   "MOV c.w, there.y;\n"
   "SUB t.xy, c.zwzw, c;\n"
   "MUL t.xy, t, part.y;\n"
   "MUL t.x, t.x, n.z;\n"
   "FLR t.x, t.x;\n"
   "ADD t.x, t.x, c.x;\n"
   "MAD t.y, t.y, n.z, c.y;\n"
   "ADD t.y, t.y, n.z;\n"
   "FLR t.y, t.y;\n";

static const char fp_model2_next[] =
   "MOV value.xy, t;\n"
   "ADD lod.y, lod.y, k.y;\n";

/* Without the second level where nothing of it is seen */
static const char fp_model2_if[] =
   "SGT.CC a.x, more.x, k.x;\n"
   "IF NE.x;\n";

static const char fp_model2_mix[] =
   "SUB a.xy, t, value;\n"
   "MUL a.xy, a, more.x;\n"
   "MAD a.xy, a, n.z, s.y;\n"
   "FLR a.xy, a;\n"
   "ADD value.xy, value, a;\n";

static const char fp_model2_tail[] =
   "SUB b.x, k.w, look.y;\n"
   "SUB a.x, value.y, s.w;\n"
   "CMP a.x, b.x, a.x, k.y;\n"
   "KIL a.x;\n"
   "ADD c.x, look.x, k.w;\n"
   "FLR c.x, c.x;\n"
   "MUL a.x, value.x, k.w;\n"
   "FLR a.x, a.x;\n"
   "ADD a.x, a.x, k.w;\n"
   "MUL a.x, a.x, s.z;\n"
   "MOV a.y, look.z;\n"
   "TEX t, a, texture[1], 2D;\n"
   "MAD t.x, t.x, r.z, k.w;\n"
   "FLR t.x, t.x;\n"
   "MUL t.x, t.x, c.x;\n"
   "MAD t.x, t.x, n.z, s.y;\n"
   "FLR t.x, t.x;\n"
   "MIN t.x, t.x, r.x;\n"
   "MUL t.y, c.x, n.x;\n"
   "FLR t.y, t.y;\n"
   "CMP a.x, b.x, t.x, t.y;\n"
   "ADD a.x, a.x, k.w;\n"
   "MUL a.x, a.x, r.y;\n"
   "MOV a.y, look.w;\n"
   "TEX t, a, texture[2], 2D;\n"
   "MOV t.w, k.y;\n"
   "MOV result.color, t;\n"
   "END\n";

/* For GPUs that have few instructions: the sampler filters, and there is nothing of the
 * microtextures */
static const char fp_model2_lite[] =
   "!!ARBfp1.0\n"
   "ATTRIB tex = fragment.texcoord[0];\n"
   "ATTRIB sides = fragment.texcoord[1];\n"
   "ATTRIB rect = fragment.texcoord[2];\n"
   "ATTRIB wrap = fragment.texcoord[3];\n"
   "ATTRIB look = fragment.texcoord[4];\n"
   "ATTRIB mode = fragment.texcoord[5];\n"
   "ATTRIB middle = fragment.texcoord[6];\n"
   "PARAM k = { 0, 1, 2, 0.5 };\n"
   "PARAM m = { 0.25, 1.001, 0.9375, 0.00390625 };\n"
   "TEMP a, b, v, limit, at, uv, t, u;\n"
   "LG2 a.x, tex.z;\n"
   "MAD a.x, a.x, k.z, -tex.w;\n"
   "MAX a.x, a.x, k.x;\n"
   "MIN a.x, a.x, mode.y;\n"
   "FRC at.x, a.x;\n"
   "SUB at.y, a.x, at.x;\n"
   "EX2 at.z, -at.y;\n"
   "MUL a.x, at.y, k.w;\n"
   "FRC a.x, a.x;\n"
   "SGE a.x, a.x, m.x;\n"
   "SUB a.x, mode.z, a.x;\n"
   "ABS a.x, a.x;\n"
   "MUL at.w, a.x, k.w;\n"
   "FRC v.xy, tex;\n"
   "MAD v.xy, v, wrap, wrap.zwzw;\n"
   "ABS v.xy, v;\n"
   "EX2 a.y, at.y;\n"
   "MUL limit.xy, middle, a.y;\n"
   "MAX b.xy, v, limit;\n"
   "SUB a.zw, k.y, limit.xyxy;\n"
   "MIN b.xy, b, a.zwzw;\n"
   "MAD b.xy, -b, rect.zwzw, rect;\n"
   "MUL b.xy, b, at.z;\n"
   "SUB uv.x, k.y, b.x;\n"
   "ADD uv.y, at.w, k.w;\n"
   "SUB uv.y, uv.y, b.y;\n"
   "ADD limit.xy, limit, limit;\n"
   "MAX b.xy, v, limit;\n"
   "SUB a.zw, k.y, limit.xyxy;\n"
   "MIN b.xy, b, a.zwzw;\n"
   "MAD b.xy, -b, rect.zwzw, rect;\n"
   "MUL at.z, at.z, k.w;\n"
   "MUL b.xy, b, at.z;\n"
   "SUB uv.z, k.y, b.x;\n"
   "SUB uv.w, k.y, at.w;\n"
   "SUB uv.w, uv.w, b.y;\n"
   "TEX t, uv, texture[0], 2D;\n"
   "TEX u, uv.zwzw, texture[0], 2D;\n"
   "LRP t, at.x, u, t;\n"
   "SUB a.x, k.y, t.w;\n"
   "MUL a.x, a.x, mode.x;\n"
   "SUB a.y, m.y, a.x;\n"
   "RCP a.y, a.y;\n"
   "SUB b.x, t.x, a.x;\n"
   "MUL b.x, b.x, a.y;\n"
   "MAD b.x, b.x, m.z, m.w;\n"
   "MOV b.y, look.z;\n"
   "FLR v.xy, fragment.position;\n"
   "ADD v.x, v.x, v.y;\n"
   "MUL v.x, v.x, k.w;\n"
   "FRC v.x, v.x;\n"
   "MAD v.y, -mode.w, v.x, m.x;\n"
   "SUB a.x, k.w, a.x;\n"
   "MIN v.x, sides.x, sides.y;\n"
   "MIN v.z, sides.z, sides.w;\n"
   "MOV v.w, a.x;\n"
   "KIL v;\n"
   "TEX t, b, texture[1], 2D;\n"
   "MAD a.x, t.x, look.x, look.y;\n"
   "MOV a.y, look.w;\n"
   "TEX t, a, texture[2], 2D;\n"
   "MOV t.w, k.y;\n"
   "MOV result.color, t;\n"
   "END\n";

typedef struct arb2_text
{
   char *data;
   size_t length;
} arb2_text_t;

static void arb2_append(arb2_text_t *t, const char *piece)
{
   size_t length = strlen(piece);

   if (t->length + length >= TEXT_SIZE)
      return;                   /* the driver then refuses it */
   memcpy(t->data + t->length, piece, length + 1);
   t->length += length;
}

/* Declares the rows @name 0 on, @count of them, which come from @tier's place
 * for them. In a record they start at @skip. */
static void arb2_append_draw(arb2_text_t *t, arb2_tier_t tier, char name, unsigned count, unsigned skip)
{
   char line[64];
   unsigned i;

   if (tier == TIER_NV5)        /* offset.x: the row of the buffer that the draw's record starts at */
      arb2_append(t, "BUFFER4 parm[] = { program.buffer[1] };\nINT TEMP record;\nROUND.S record.x, offset.x;\n");
   else if (tier == TIER_NV4)
      arb2_append(t, "BUFFER4 parm[] = { program.buffer[0] };\n");
   for (i = 0; i < count; i++)
   {
      if (tier == TIER_NV5)
         sprintf(line, "TEMP %c%u;\nMOV %c%u, parm[record.x + %u];\n", name, i, name, i, skip + i);
      else if (tier == TIER_NV4)
         sprintf(line, "TEMP %c%u;\nMOV %c%u, parm[%u];\n", name, i, name, i, i);
      else
         sprintf(line, "PARAM %c%u = program.env[%u];\n", name, i, FP_DRAW + i);
      arb2_append(t, line);
   }
}

static bool arb2_program_make(GLuint *name, GLenum target, const char *text, size_t length, bool quiet)
{
   GLint position = -1, native = 1;

   while (glGetError() != GL_NO_ERROR)
      ;
   if (*name)
      gl.DeleteProgramsARB(1, name);
   gl.GenProgramsARB(1, name);
   gl.BindProgramARB(target, *name);
   gl.ProgramStringARB(target, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)length, text);
   glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &position);
   if (glGetError() != GL_NO_ERROR || position >= 0)
   {
      gl.log(quiet ? RETRO_LOG_WARN : RETRO_LOG_ERROR,
            "[Supermodel] ARB2: the driver does not take a program, at %d (%.40s): %s\n", (int)position,
            position >= 0 && (size_t)position < length ? text + position : "",
            (const char *)gl.GetString(GL_PROGRAM_ERROR_STRING_ARB));
      return false;
   }
   gl.GetProgramivARB(target, GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB, &native);
   if (!native && !gl.warned)
   {
      gl.log(RETRO_LOG_WARN, "[Supermodel] ARB2: a program is past what the GPU runs itself, this may be slow.\n");
      gl.warned = true;
   }
   return true;
}

static bool arb2_program(GLuint *name, GLenum target, const char *text)
{
   return arb2_program_make(name, target, text, strlen(text), false);
}

/* The programs of the 3D scene for a tier */
static bool arb2_scene_make(arb2_tier_t tier)
{
   static const char *const vp_header[TIER_COUNT] = { "!!ARBvp1.0\n", "!!NVvp4.0\n", "!!NVvp5.0\n" };
   static const char *const fp_header[TIER_COUNT] = { "!!ARBfp1.0\n", "!!NVfp4.0\n", "!!NVfp5.0\n" };
   const bool raster_depth = gl.raster_depth && tier != TIER_ARB;
   arb2_text_t t;
   unsigned i;
   bool ok;

   t.data = (char *)malloc(TEXT_SIZE);
   if (!t.data)
      return false;
   t.length = 0;
   arb2_append(&t, vp_header[tier]);
   arb2_append(&t, vp_scene_env);
   if (tier == TIER_NV5)
   {
      arb2_append(&t, "ATTRIB offset = vertex.attrib[7];\n");
      arb2_append_draw(&t, tier, 'm', VP_DRAW_ROWS, 0);
      arb2_append(&t, "MOV result.attrib[0], offset.x;\n");
   }
   else
      arb2_append(&t, vp_scene_arb);
   arb2_append(&t, vp_scene_body);
   if (tier != TIER_ARB)
      arb2_append(&t, vp_scene_nv);
   if (raster_depth)
      arb2_append(&t, vp_scene_depth);
   arb2_append(&t, vp_scene_tail);
   ok = arb2_program_make(&gl.vp[tier][VP_SCENE], GL_VERTEX_PROGRAM_ARB, t.data, t.length, tier != TIER_ARB);
   for (i = 0; i < 5 && ok; i++)
   {
      bool micro = i == 2 || i == 4;
      unsigned sample;

      t.length = 0;
      arb2_append(&t, fp_header[tier]);
      arb2_append(&t, fp_scene_view);
      if (tier == TIER_NV5)
         arb2_append(&t, "FLAT ATTRIB offset = fragment.attrib[0];\n");
      arb2_append_draw(&t, tier, 'd', RHI_FLOAT_DRAW, VP_DRAW_ROWS);
      arb2_append(&t, fp_scene_head);
      if (tier != TIER_ARB)
         arb2_append(&t, fp_edges);
      if (i)
      {
         arb2_append(&t, fp_scene_early);
         arb2_append(&t, tier == TIER_ARB ? fp_texture_head : fp_texture_head_nv);
         arb2_append(&t, fp_lod);
         for (sample = 0; sample < 2; sample++)
         {
            if (tier == TIER_ARB)
            {
               arb2_append(&t, fp_level);
               if (sample && micro)
                  arb2_append(&t, fp_micro);
               arb2_append(&t, fp_locate);
               arb2_append(&t, sample && micro ? fp_fetch_both : fp_fetch);
               arb2_append(&t, i < 3 ? fp_decode5 : fp_decode4);
            }
            else
            {
               arb2_append(&t, fp_level_nv);
               if (sample && micro)
                  arb2_append(&t, fp_micro_nv);
               arb2_append(&t, fp_locate_nv);
               arb2_append(&t, fp_fetch_nv);
               arb2_append(&t, i < 3 ? fp_decode5_nv : fp_decode4_nv);
            }
            if (i >= 3)
               arb2_append(&t, fp_alpha4);
            arb2_append(&t, fp_mix);
            arb2_append(&t, i < 3 ? fp_colour5 : fp_colour4);
            if (sample)
               break;
            arb2_append(&t, fp_next);
            if (micro)
               arb2_append(&t, fp_next_micro);
            if (tier != TIER_ARB)
               arb2_append(&t, fp_levels_if);
         }
         arb2_append(&t, fp_levels);
         if (tier != TIER_ARB)
            arb2_append(&t, fp_levels_end);
         arb2_append(&t, fp_texture_tail);
      }
      arb2_append(&t, fp_scene_tail);
      arb2_append(&t, tier == TIER_ARB ? fp_alpha : fp_edge_alpha);
      arb2_append(&t, fp_result);
      if (!raster_depth)
      {
         arb2_append(&t, fp_depth);
         arb2_append(&t, gl.float_depth ? fp_depth_float : fp_depth_log);
      }
      arb2_append(&t, "END\n");
      ok = arb2_program_make(&gl.fp[tier][FP_SCENE + i], GL_FRAGMENT_PROGRAM_ARB, t.data, t.length, tier != TIER_ARB);
   }
   free(t.data);
   return ok;
}

/* What the edges of polygons are composited with */
static bool arb2_edges_make(void)
{
   return arb2_program_make(&gl.vp[TIER_NV4][VP_POST], GL_VERTEX_PROGRAM_ARB, vp_post_nv, strlen(vp_post_nv), true)
      && arb2_program_make(&gl.fp[TIER_NV4][FP_COMPOSITE], GL_FRAGMENT_PROGRAM_ARB, fp_composite_edges,
            strlen(fp_composite_edges), true);
}

/* Whether the GPU runs a program itself */
static bool arb2_is_native(GLenum target)
{
   GLint native = 0;

   gl.GetProgramivARB(target, GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB, &native);
   return native != 0;
}

/* The programs of the Model 2, which the tiers past ARB assembly have as NV_gpu_program4's */
static bool arb2_model2_make_tier(arb2_tier_t tier, bool lite)
{
   arb2_text_t t;
   bool ok;

   t.data = (char *)malloc(TEXT_SIZE);
   if (!t.data)
      return false;
   t.length = 0;
   arb2_append(&t, tier == TIER_ARB ? "!!ARBvp1.0\n" : "!!NVvp4.0\n");
   arb2_append(&t, vp_model2);
   arb2_append(&t, vp_model2_place);
   arb2_append(&t, lite ? vp_model2_lite : vp_model2_full);
   ok = arb2_program_make(&gl.vp[tier][VP_MODEL2], GL_VERTEX_PROGRAM_ARB, t.data, t.length, true)
      && arb2_is_native(GL_VERTEX_PROGRAM_ARB);
   t.length = 0;
   if (lite)
      arb2_append(&t, fp_model2_lite);
   else
   {
      arb2_append(&t, tier == TIER_ARB ? "!!ARBfp1.0\n" : "!!NVfp4.0\n");
      arb2_append(&t, fp_model2_head);
      arb2_append(&t, fp_model2_level);
      arb2_append(&t, fp_model2_texels);
      arb2_append(&t, fp_model2_next);
      if (tier != TIER_ARB)
         arb2_append(&t, fp_model2_if);
      arb2_append(&t, fp_model2_level);
      arb2_append(&t, fp_model2_micro);
      arb2_append(&t, fp_model2_texels);
      arb2_append(&t, fp_model2_mix);
      if (tier != TIER_ARB)
         arb2_append(&t, fp_levels_end);
      arb2_append(&t, fp_model2_tail);
   }
   ok = ok && arb2_program_make(&gl.fp[tier][FP_MODEL2], GL_FRAGMENT_PROGRAM_ARB, t.data, t.length, true)
      && arb2_is_native(GL_FRAGMENT_PROGRAM_ARB);
   free(t.data);
   return ok;
}

/* The short ones where the GPU would not run the others itself. Without any, its 3D is drawn
 * without the GPU. */
static bool arb2_model2_make(void)
{
   const bool warned = gl.warned;
   bool ok;

   gl.warned      = true;           /* what is past the GPU is not used then */
   gl.model2_tier = gl.tier == TIER_ARB ? TIER_ARB : TIER_NV4;
   ok             = arb2_model2_make_tier(gl.model2_tier, false);
   if (!ok && gl.model2_tier != TIER_ARB)
   {
      gl.model2_tier = TIER_ARB;
      ok             = arb2_model2_make_tier(TIER_ARB, false);
   }
   gl.model2_lite = !ok;
   if (!ok)
      ok          = arb2_model2_make_tier(TIER_ARB, true);
   gl.warned      = warned;
   return ok;
}

/* The programs of the Namco systems, all with the instructions that every tier has */
static bool arb2_namco_make(void)
{
   const bool warned = gl.warned;
   GLint most        = 0;
   bool ok;
   unsigned i;

   glGetIntegerv(GL_MAX_TEXTURE_SIZE, &most);
   ok        = most >= 4096;
   gl.warned = true;
   for (i = 0; i < 2 && ok; i++)
      ok = arb2_program_make(&gl.vp[TIER_ARB][VP_NAMCO + i], GL_VERTEX_PROGRAM_ARB, arb_namco_vs[i], strlen(arb_namco_vs[i]), true)
         && arb2_is_native(GL_VERTEX_PROGRAM_ARB);
   for (i = 0; i < RHI_FLOAT_NAMCO_SHADERS && ok; i++)
      if (arb_namco[i])
         ok = arb2_program_make(&gl.fp[TIER_ARB][FP_NAMCO + i], GL_FRAGMENT_PROGRAM_ARB, arb_namco[i], strlen(arb_namco[i]), true)
            && arb2_is_native(GL_FRAGMENT_PROGRAM_ARB);
   gl.warned = warned;
   return ok;
}

static bool arb2_resolve_make(unsigned samples)
{
   char line[96];
   arb2_text_t t;
   unsigned x, y;
   bool ok;

   t.data = (char *)malloc(TEXT_SIZE);
   if (!t.data)
      return false;
   t.length = 0;
   arb2_append(&t, FP_POST "TEMP c, first, at, s;\nMOV c, k.x;\n");
   /* the middle of the first sample's pixel: fragment.position is at its own one's middle */
   sprintf(line, "SUB first.xy, fragment.position, k.w;\nMAD first.xy, first, %u.0, k.w;\nMOV at, k.x;\n", samples);
   arb2_append(&t, line);
   for (y = 0; y < samples; y++)
   {
      for (x = 0; x < samples; x++)
      {
         sprintf(line, "ADD at.xy, first, { %u, %u, 0, 0 };\nMUL at.xy, at, size;\n", x, y);
         arb2_append(&t, line);
         arb2_append(&t, "TEX s, at, texture[0], 2D;\nADD c.xyz, c, s;\n");
      }
   }
   sprintf(line, "MUL c.xyz, c, %.9f;\n", 1.0 / (double)(samples * samples));
   arb2_append(&t, line);
   arb2_append(&t, fp_resolve_tail);
   ok = arb2_program_make(&gl.fp[TIER_ARB][FP_RESOLVE], GL_FRAGMENT_PROGRAM_ARB, t.data, t.length, false);
   free(t.data);
   return ok;
}

/* --- binding --- */

static void arb2_programs(arb2_tier_t tier, unsigned vp, unsigned fp)
{
   GLuint v = gl.vp[tier][vp], f = gl.fp[tier][fp];

   if (gl.bound_vp != v)
      gl.BindProgramARB(GL_VERTEX_PROGRAM_ARB, v);
   if (gl.bound_fp != f)
      gl.BindProgramARB(GL_FRAGMENT_PROGRAM_ARB, f);
   gl.bound_vp = v;
   gl.bound_fp = f;
}

/* @count rows of environment parameters */
static void arb2_env(GLenum target, unsigned first, const float (*rows)[4], unsigned count)
{
   unsigned i;

   if (gl.ProgramEnvParameters4fvEXT)
   {
      gl.ProgramEnvParameters4fvEXT(target, first, (GLsizei)count, rows[0]);
      return;
   }
   for (i = 0; i < count; i++)
      gl.ProgramEnvParameter4fvARB(target, first + i, rows[i]);
}

static void arb2_texture(unsigned unit, GLuint texture)
{
   if (gl.bound_textures[unit] == texture)
      return;
   gl.bound_textures[unit] = texture;
   gl.ActiveTexture(GL_TEXTURE0 + unit);
   glBindTexture(GL_TEXTURE_2D, texture);
}

static void arb2_attribute(unsigned index, GLint size, GLenum type, GLboolean normalized, size_t stride, size_t offset)
{
   gl.VertexAttribPointerARB(index, size, type, normalized, (GLsizei)stride, (const char *)NULL + offset);
}

/* Sets the attributes up for a vertex program and a buffer */
static void arb2_vertices(unsigned vp, GLuint buffer)
{
   static const unsigned counts[VP_COUNT] = { 7, 1, 3, 7, 7, 7 };
   unsigned have = gl.layout ? counts[gl.layout - 1] : 0;
   unsigned want = counts[vp];

   if (vp >= VP_MODEL2)
      vp = VP_SCENE;             /* have the same */
   if (gl.bound_vertices == buffer && gl.layout == vp + 1)
      return;
   for (; have < want; have++)
      gl.EnableVertexAttribArrayARB(have);
   for (; have > want; have--)
      gl.DisableVertexAttribArrayARB(have - 1);
   gl.layout         = vp + 1;
   gl.bound_vertices = buffer;
   gl.BindBuffer(GL_ARRAY_BUFFER, buffer);
   if (vp == VP_SCENE)
   {
      const size_t stride = sizeof(rhi_vertex_t);

      arb2_attribute(0, 4, GL_FLOAT, GL_FALSE, stride, offsetof(rhi_vertex_t, position));
      arb2_attribute(1, 3, GL_FLOAT, GL_FALSE, stride, offsetof(rhi_vertex_t, normal));
      arb2_attribute(2, 2, GL_FLOAT, GL_FALSE, stride, offsetof(rhi_vertex_t, tex_coord));
      arb2_attribute(3, 1, GL_FLOAT, GL_FALSE, stride, offsetof(rhi_vertex_t, fixed_shade));
      arb2_attribute(4, 3, GL_FLOAT, GL_FALSE, stride, offsetof(rhi_vertex_t, face_normal));
      arb2_attribute(5, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, offsetof(rhi_vertex_t, colour));
      arb2_attribute(6, 1, GL_FLOAT, GL_FALSE, stride, offsetof(rhi_vertex_t, texture_np));
   }
   else if (vp == VP_POST)
      arb2_attribute(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), 0);
   else
   {
      const size_t stride = sizeof(rhi_ui_vertex_t);

      arb2_attribute(0, 2, GL_FLOAT, GL_FALSE, stride, offsetof(rhi_ui_vertex_t, x));
      arb2_attribute(1, 2, GL_FLOAT, GL_FALSE, stride, offsetof(rhi_ui_vertex_t, u));
      arb2_attribute(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, offsetof(rhi_ui_vertex_t, colour));
   }
}

/* What only the polygons of a Model 3 are drawn with in the higher tiers: the depth range their
 * depth is right for, and the clip distance of their vertex programs */
static void arb2_scene_state(bool on)
{
   if (on == gl.scene_state || gl.tier == TIER_ARB)
      return;
   gl.scene_state = on;
   if (gl.raster_depth && gl.ClipControl)
      gl.ClipControl(GL_LOWER_LEFT, on ? GL_ZERO_TO_ONE : GL_NEGATIVE_ONE_TO_ONE);
   else if (gl.raster_depth)
      gl.DepthRangedNV(on ? -1.0 : 0.0, 1.0);
   if (on)
      glEnable(GL_CLIP_DISTANCE0);
   else
      glDisable(GL_CLIP_DISTANCE0);
}

/* The top stencil bit is the line of sight's: whether the polygon drawn last is
 * to be ignored. The others count the decals on a pixel: only the first one is
 * drawn. */
static void arb2_depth_state(bool enabled, bool layered, bool no_los)
{
   uint32_t key = !enabled ? 1u : 2u | (layered ? 4u : 0) | (no_los && !layered ? 8u : 0);

   if (key == gl.bound_ds)
      return;
   gl.bound_ds = key;
   arb2_scene_state(enabled && !gl.config.model2 && !gl.config.namco22);
   if (gl.scene_state && gl.raster_depth)
   {
      float layer[1][4];

      layer[0][0] = layered ? 1.0f + 1.0f / 512.0f : 1.0f;
      layer[0][1] = layer[0][2] = layer[0][3] = 0.0f;
      arb2_env(GL_VERTEX_PROGRAM_ARB, VP_LAYER, (const float (*)[4])layer, 1);
   }
   if (!enabled)
   {
      glDisable(GL_DEPTH_TEST);
      glDisable(GL_STENCIL_TEST);
      return;
   }
   glEnable(GL_DEPTH_TEST);
   glEnable(GL_STENCIL_TEST);
   glDepthFunc(GL_GEQUAL);
   glStencilMask(layered ? 0x7F : 0x80);
   glStencilFunc(layered ? GL_EQUAL : GL_ALWAYS, no_los && !layered ? 0x80 : 0, layered ? 0x7F : 0x80);
   glStencilOp(GL_KEEP, GL_KEEP, layered ? GL_INCR : GL_REPLACE);
}

static void arb2_blend(bool enabled, GLenum source)
{
   if (enabled)
   {
      glEnable(GL_BLEND);
      glBlendFunc(source, GL_ONE_MINUS_SRC_ALPHA);
   }
   else
      glDisable(GL_BLEND);
}

static void arb2_target(GLuint fbo, uint32_t size)
{
   gl.BindFramebuffer(GL_FRAMEBUFFER, fbo);
   gl.target_size = size;
   glScissor(0, 0, (GLsizei)RHI_X(size), (GLsizei)RHI_Y(size));
}

/* The state everything here is drawn with, and the state it is left in */
static void arb2_state(bool ours)
{
   unsigned i;

   arb2_scene_state(false);
   if (gl.bank_array)
   {
      gl.ActiveTexture(GL_TEXTURE0 + BANK_UNIT);
      glBindTexture(GL_TEXTURE_2D_ARRAY, ours ? gl.bank_array : 0);
   }
   for (i = 0; i < 3; i++)
   {
      gl.ActiveTexture(GL_TEXTURE2 - i);
      glBindTexture(GL_TEXTURE_2D, 0);
      gl.bound_textures[2 - i] = 0;
   }
   for (i = 0; i < 8; i++)
      gl.DisableVertexAttribArrayARB(i);
   gl.BindBuffer(GL_ARRAY_BUFFER, 0);
   gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
   gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
   gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
   glPixelStorei(GL_UNPACK_ALIGNMENT, ours ? 1 : 4);
   glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
   glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
   glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
   glDisable(GL_CULL_FACE);
   glDisable(GL_ALPHA_TEST);
   glDisable(GL_BLEND);
   glDisable(GL_DEPTH_TEST);
   glDisable(GL_STENCIL_TEST);
   glDepthMask(GL_TRUE);
   glStencilMask(0xFF);
   glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
   if (ours)
   {
      glEnable(GL_SCISSOR_TEST);
      glEnable(GL_VERTEX_PROGRAM_ARB);
      glEnable(GL_FRAGMENT_PROGRAM_ARB);
      glDepthRange(0.0, 1.0);
      if (gl.parameter_buffer)
         gl.BindBufferBaseNV(GL_FRAGMENT_PROGRAM_PARAMETER_BUFFER_NV, 0, gl.parameter_buffer);
   }
   else
   {
      glDisable(GL_SCISSOR_TEST);
      glDisable(GL_VERTEX_PROGRAM_ARB);
      glDisable(GL_FRAGMENT_PROGRAM_ARB);
      gl.BindProgramARB(GL_VERTEX_PROGRAM_ARB, 0);
      gl.BindProgramARB(GL_FRAGMENT_PROGRAM_ARB, 0);
   }
   gl.bound_vp       = 0;
   gl.bound_fp       = 0;
   gl.bound_vertices = 0;
   gl.bound_ds       = 0;
   gl.layout         = 0;
   gl.bound_records  = 0;
   gl.draw_set       = false;
}

/* --- the batches of the NV5 tier --- */

static void arb2_flush(void)
{
   unsigned records = gl.frame * RING_BUFFERS + gl.batch_first / gl.batch_draws;

   if (!gl.batch_count)
      return;
   arb2_programs(TIER_NV5, VP_SCENE, gl.batch_shader);
   arb2_depth_state(true, (gl.batch_bits & RHI_BIT_LAYERED) != 0, (gl.batch_bits & RHI_BIT_NO_LOS) != 0);
   arb2_vertices(VP_SCENE, gl.vertices[gl.batch_ram]);
   if (gl.bound_records != records + 1)
   {
      gl.BindBufferBaseNV(GL_VERTEX_PROGRAM_PARAMETER_BUFFER_NV, 1, gl.record_buffers[records]);
      gl.BindBufferBaseNV(GL_FRAGMENT_PROGRAM_PARAMETER_BUFFER_NV, 1, gl.record_buffers[records]);
      gl.bound_records = records + 1;
   }
   /* the record's first row, one for an instance */
   gl.BindBuffer(GL_ARRAY_BUFFER, gl.offset_buffer);
   gl.EnableVertexAttribArrayARB(7);
   arb2_attribute(7, 1, GL_FLOAT, GL_FALSE, sizeof(float), 0);
   gl.VertexAttribDivisor(7, 1);
   gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER, gl.command_buffer);
   gl.MultiDrawArraysIndirect(GL_TRIANGLES,
         (const char *)NULL + (gl.frame * RING_DRAWS + gl.batch_first) * sizeof(arb2_command_t), (GLsizei)gl.batch_count, 0);
   gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
   gl.VertexAttribDivisor(7, 0);
   gl.DisableVertexAttribArrayARB(7);
   gl.batch_count = 0;
}

/* Adds a draw to the batch. False where the ring is full. */
static bool arb2_batch(const float (*vp)[4], const float (*fp)[4], unsigned shader, uint32_t bits,
      unsigned ram, unsigned first, unsigned count)
{
   unsigned slot = gl.ring_used % gl.batch_draws;
   arb2_command_t command;
   uint8_t *record;

   bits &= RHI_BIT_LAYERED | RHI_BIT_NO_LOS;
   /* a batch's records are in one buffer */
   if (gl.batch_count && (!slot || gl.batch_shader != shader || gl.batch_bits != bits || gl.batch_ram != ram))
      arb2_flush();
   if (gl.ring_used == RING_BUFFERS * gl.batch_draws)
      return false;
   if (!gl.batch_count)
   {
      gl.batch_first  = gl.ring_used;
      gl.batch_shader = shader;
      gl.batch_bits   = bits;
      gl.batch_ram    = ram;
   }
   record = gl.records[gl.frame * RING_BUFFERS + gl.ring_used / gl.batch_draws] + slot * RECORD_SIZE;
   memcpy(record, vp, VP_DRAW_ROWS * 16);
   memcpy(record + VP_DRAW_ROWS * 16, fp, RHI_FLOAT_DRAW * 16);
   command.count         = count;
   command.instances     = 1;
   command.first         = first;
   command.base_instance = slot;
   gl.commands[gl.frame * RING_DRAWS + gl.ring_used] = command;
   gl.ring_used++;
   gl.batch_count++;
   return true;
}

/* --- passes over a whole target --- */

static void arb2_post_init(rhi_post_t *post)
{
   memset(post, 0, sizeof(*post));
   post->rect[0] = -1.0f;
   post->rect[1] = -1.0f;
   post->rect[2] = 1.0f;
   post->rect[3] = 1.0f;
   post->uv[2]   = 1.0f;
   post->uv[3]   = 1.0f;
}

/* @source: the size of what the program reads by the pixel */
static void arb2_post(unsigned fp, const rhi_post_t *post, const rhi_rect_t *viewport, uint32_t source)
{
   float rows[5][4];

   arb2_programs(fp == FP_COMPOSITE && gl.config.edges ? TIER_NV4 : TIER_ARB, VP_POST, fp);
   arb2_depth_state(false, false, false);
   glViewport(viewport->x, viewport->y, viewport->width, viewport->height);
   memcpy(rows[0], post->rect, sizeof(rows[0]));
   memcpy(rows[1], post->uv, sizeof(rows[1]));
   arb2_env(GL_VERTEX_PROGRAM_ARB, 0, (const float (*)[4])rows, 2);
   memcpy(rows[0], post->uv, sizeof(rows[0]));
   memcpy(rows[1], post->a, sizeof(rows[1]));
   memcpy(rows[2], post->b, sizeof(rows[2]));
   memcpy(rows[3], post->c, sizeof(rows[3]));
   rows[4][0] = source ? 1.0f / (float)RHI_X(source) : 1.0f;
   rows[4][1] = source ? 1.0f / (float)RHI_Y(source) : 1.0f;
   rows[4][2] = 0.0f;
   rows[4][3] = 0.0f;
   arb2_env(GL_FRAGMENT_PROGRAM_ARB, 0, (const float (*)[4])rows, 5);
   arb2_vertices(VP_POST, gl.corners);
   glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void arb2_whole(rhi_rect_t *rect, uint32_t size)
{
   rect->x      = 0;
   rect->y      = 0;
   rect->width  = (int)RHI_X(size);
   rect->height = (int)RHI_Y(size);
}

static GLuint arb2_output(void)
{
   return (GLuint)gl.framebuffer();
}

static void arb2_clear(const float *colour)
{
   glClearColor(colour[0], colour[1], colour[2], colour[3]);
   glClear(GL_COLOR_BUFFER_BIT);
}

static void arb2_main_open(void)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

   arb2_target(gl.config.resolve ? gl.fbo[FBO_MAIN] : arb2_output(), gl.config.main_size);
   if (!gl.main_begun)
      arb2_clear(black);
   gl.main_begun = true;
   if (!gl.config.resolve)
      gl.output_begun = true;
}

/* --- uploads --- */

static void arb2_upload(GLuint texture, GLint x, GLint y, unsigned width, unsigned height, GLenum format, unsigned pitch,
      const void *texels)
{
   arb2_texture(0, texture);
   gl.ActiveTexture(GL_TEXTURE0);
   glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
   glPixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)pitch);
   glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, (GLsizei)width, (GLsizei)height, format, GL_UNSIGNED_BYTE, texels);
   glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
   if (!gl.in_frame)
   {
      arb2_texture(0, 0);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
   }
}

/* A sheet of textures. A row of it has eight lines of 1024 texels: the left half of the
 * sheet, then the right one. No texture begins in the memory after these. The texels are
 * taken apart straight to where the GPU gets them from. */
static void arb2_model2_sheet(unsigned sheet, unsigned y, unsigned height, const uint16_t *texels)
{
   while (height && y < 256)
   {
      const unsigned half = y >> 7;
      const unsigned rows = height < 128 - (y & 127) ? height : 128 - (y & 127);
      uint16_t *to;
      unsigned i, x;

      gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, gl.model2_buffer);
      gl.BufferData(GL_PIXEL_UNPACK_BUFFER, (GLsizeiptr)(rows * 8 * 1024 * sizeof(*to)), NULL, GL_STREAM_DRAW);
      to = (uint16_t *)gl.MapBuffer(GL_PIXEL_UNPACK_BUFFER, GL_WRITE_ONLY);
      if (to)
      {
         for (i = 0; i < rows * 4; i++)
         {
            const uint16_t *from = texels + i * 512;

            /* a line, then the other */
            for (x = 0; x < 512; x++)
            {
               *to++ = gl.model2_texel[from[x] >> 12];
               *to++ = gl.model2_texel[(from[x] >> 8) & 15];
            }
            for (x = 0; x < 512; x++)
            {
               *to++ = gl.model2_texel[(from[x] >> 4) & 15];
               *to++ = gl.model2_texel[from[x] & 15];
            }
         }
         if (gl.UnmapBuffer(GL_PIXEL_UNPACK_BUFFER))
            arb2_upload(gl.model2[MODEL2_SHEETS], (GLint)(half * 1024), (GLint)(sheet * 1024 + (y & 127) * 8), 1024, rows * 8,
                  GL_LUMINANCE_ALPHA, 1024, NULL);
      }
      gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
      texels += (size_t)rows * RHI_BANK_WIDTH;
      y      += rows;
      height -= rows;
   }
}

/* Whole rows, where shaders/glsl/model2_frag.inc has them. The logarithms are none of ours. */
static void arb2_model2_upload(unsigned page, unsigned y, unsigned height, const uint16_t *texels)
{
   if (y < 512)
      arb2_model2_sheet(page, y, height, texels);
   else if (y < 520)
      arb2_upload(gl.model2[MODEL2_LUMAS], 0, (GLint)(y - 512) * 32, 128, height * 32, GL_LUMINANCE, 128, texels);
   else if (y < 584)
      arb2_upload(gl.model2[MODEL2_COLOUR], 0, (GLint)(y - 520) * 16, 64, height * 16, GL_RGBA, 64, texels);
}

/* Whole rows, as they are */
static void arb2_namco_upload(unsigned page, unsigned y, unsigned height, const uint16_t *texels)
{
   if (!page)
      arb2_upload(gl.namco[NAMCO_FRAME], 0, (GLint)y, RHI_BANK_WIDTH / 2, height, GL_BGRA, RHI_BANK_WIDTH / 2, texels);
   else if (page == 1)
      arb2_upload(gl.namco[NAMCO_TILES], 0, (GLint)y, RHI_BANK_WIDTH, height, GL_LUMINANCE_ALPHA, RHI_BANK_WIDTH, texels);
   else
      arb2_upload(gl.namco[NAMCO_TEXELS], (GLint)((page - 2) >> 2) * RHI_BANK_WIDTH, (GLint)(((page - 2) & 3) * RHI_BANK_HEIGHT + y),
            RHI_BANK_WIDTH, height, GL_LUMINANCE_ALPHA, RHI_BANK_WIDTH, texels);
}

static void arb2_bank_upload(unsigned page, unsigned level, unsigned x, unsigned y,
      unsigned width, unsigned height, const uint16_t *texels)
{
   if (gl.config.namco22)
   {
      arb2_namco_upload(page, y, height, texels);
      return;
   }
   if (gl.config.model2)
   {
      arb2_model2_upload(page, y, height, texels);
      return;
   }
   if (gl.bank_array)
   {
      gl.ActiveTexture(GL_TEXTURE0 + BANK_UNIT);
      glBindTexture(GL_TEXTURE_2D_ARRAY, gl.bank_array);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      glPixelStorei(GL_UNPACK_ROW_LENGTH, RHI_BANK_WIDTH);
      gl.TexSubImage3D(GL_TEXTURE_2D_ARRAY, (GLint)level, (GLint)x, (GLint)y, (GLint)page, (GLsizei)width, (GLsizei)height,
            1, GL_RED_INTEGER, GL_UNSIGNED_SHORT, texels);
      glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
      if (!gl.in_frame)
      {
         glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
         gl.ActiveTexture(GL_TEXTURE0);
         glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
      }
      return;
   }
   /* the levels past the first are side by side */
   if (level)
   {
      x += RHI_BANK_WIDTH - (RHI_BANK_WIDTH * 2 >> level);
      y += RHI_BANK_HEIGHT;
   }
   arb2_upload(gl.bank[page], (GLint)x, (GLint)y, width, height, GL_LUMINANCE_ALPHA, RHI_BANK_WIDTH, texels);
}

static bool arb2_tile_upload(unsigned layer, const uint32_t *texels, unsigned first, unsigned count)
{
   arb2_upload(gl.tiles[layer], 0, (GLint)first, RHI_TILE_WIDTH, count, GL_RGBA, RHI_TILE_PITCH,
         texels + first * RHI_TILE_PITCH);
   return true;
}

static void arb2_texture_make(GLuint *texture, GLenum internal, GLenum format, unsigned width, unsigned height,
      GLint filter, const void *texels)
{
   if (!*texture)
      glGenTextures(1, texture);
   arb2_texture(0, *texture);
   gl.ActiveTexture(GL_TEXTURE0);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
   glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
   glTexImage2D(GL_TEXTURE_2D, 0, (GLint)internal, (GLsizei)width, (GLsizei)height, 0, format, GL_UNSIGNED_BYTE, texels);
   glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
   arb2_texture(0, 0);
}

/* What only the Model 2 has */
static bool arb2_model2_textures(void)
{
   static const struct
   {
      GLenum internal, format;
      unsigned width, height;
   } textures[MODEL2_TEXTURES] =
   {
      { GL_LUMINANCE8_ALPHA8, GL_LUMINANCE_ALPHA, 2048, 2048 },
      { GL_LUMINANCE8,        GL_LUMINANCE,       128,  256 },
      { GL_RGBA8,             GL_RGBA,            64,   1024 }
   };
   unsigned i;

   if (gl.model2_buffer)
      return true;
   while (glGetError() != GL_NO_ERROR)
      ;
   for (i = 0; i < 16; i++)
   {
      uint8_t texel[2];

      texel[0] = (uint8_t)(i * 17);
      texel[1] = i < 15 ? 0xFF : 0;
      memcpy(&gl.model2_texel[i], texel, sizeof(texel));
   }
   for (i = 0; i < MODEL2_TEXTURES; i++)
      arb2_texture_make(&gl.model2[i], textures[i].internal, textures[i].format, textures[i].width, textures[i].height,
            gl.model2_lite ? GL_LINEAR : GL_NEAREST, NULL);
   /* textures go on at the opposite edge */
   arb2_texture(0, gl.model2[MODEL2_SHEETS]);
   gl.ActiveTexture(GL_TEXTURE0);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
   arb2_texture(0, 0);
   gl.GenBuffers(1, &gl.model2_buffer);
   return glGetError() == GL_NO_ERROR;
}

/* and the Namco systems. Their number of pages stays. */
static bool arb2_namco_textures(unsigned pages)
{
   if (gl.namco[NAMCO_FRAME])
      return true;
   while (glGetError() != GL_NO_ERROR)
      ;
   arb2_texture_make(&gl.namco[NAMCO_FRAME], GL_RGBA8, GL_RGBA, RHI_BANK_WIDTH / 2, RHI_BANK_HEIGHT, GL_NEAREST, NULL);
   if (pages > 2)
   {
      arb2_texture_make(&gl.namco[NAMCO_TILES], GL_LUMINANCE8_ALPHA8, GL_LUMINANCE_ALPHA, RHI_BANK_WIDTH, RHI_BANK_HEIGHT,
            GL_NEAREST, NULL);
      arb2_texture_make(&gl.namco[NAMCO_TEXELS], GL_LUMINANCE8_ALPHA8, GL_LUMINANCE_ALPHA, (pages + 1) / 4 * RHI_BANK_WIDTH,
            4 * RHI_BANK_HEIGHT, GL_NEAREST, NULL);
   }
   return glGetError() == GL_NO_ERROR;
}

static void arb2_ui_texture(unsigned slot, unsigned width, unsigned height, const uint32_t *texels)
{
   if (width && height && width <= 8192 && height <= 8192)
      arb2_texture_make(&gl.ui[slot], GL_RGBA8, GL_RGBA, width, height, GL_LINEAR, texels);
}

static void arb2_rom_upload(unsigned first, unsigned count, const void *vertices)
{
   gl.BindBuffer(GL_ARRAY_BUFFER, gl.vertices[0]);
   gl.BufferSubData(GL_ARRAY_BUFFER, (GLintptr)(first * sizeof(rhi_vertex_t)), (GLsizeiptr)(count * sizeof(rhi_vertex_t)),
         vertices);
   gl.BindBuffer(GL_ARRAY_BUFFER, 0);
   gl.bound_vertices = 0;
}

static void *arb2_ram_map(void)
{
   void *to;

   if (gl.ram)
      return gl.ram + gl.frame * RHI_RAM_VERTS;
   gl.BindBuffer(GL_ARRAY_BUFFER, gl.vertices[1]);
   gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(RHI_RAM_VERTS * sizeof(rhi_vertex_t)), NULL, GL_STREAM_DRAW);
   to = gl.MapBuffer(GL_ARRAY_BUFFER, GL_WRITE_ONLY);
   gl.BindBuffer(GL_ARRAY_BUFFER, 0);
   gl.bound_vertices = 0;
   return to;
}

static void arb2_ram_unmap(unsigned count)
{
   (void)count;
   if (gl.ram)
      return;
   gl.BindBuffer(GL_ARRAY_BUFFER, gl.vertices[1]);
   gl.UnmapBuffer(GL_ARRAY_BUFFER);
   gl.BindBuffer(GL_ARRAY_BUFFER, 0);
   gl.bound_vertices = 0;
}

/* --- the frame --- */

static bool arb2_frame_begin(void)
{
   gl.frame = (gl.frame + 1) % FRAMES;
   if (gl.fence[gl.frame])
   {
      gl.ClientWaitSync(gl.fence[gl.frame], GL_SYNC_FLUSH_COMMANDS_BIT, WAIT_LIMIT);
      gl.DeleteSync(gl.fence[gl.frame]);
      gl.fence[gl.frame] = NULL;
   }
   arb2_state(true);
   gl.in_frame       = true;
   gl.main_begun     = false;
   gl.output_begun   = false;
   gl.batch_count    = 0;
   gl.ring_used      = 0;
   gl.ui_vertex_used = 0;
   gl.ui_index_used  = 0;
   return true;
}

static void arb2_frame_end(void)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

   if (!gl.in_frame)
      return;
   if (!gl.output_begun)
   {
      arb2_target(arb2_output(), gl.config.output_size);
      arb2_clear(black);
   }
   if (gl.ram)
      gl.fence[gl.frame] = gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
   arb2_state(false);
   gl.BindFramebuffer(GL_FRAMEBUFFER, arb2_output());
   gl.in_frame = false;
}

static void arb2_main_clear(const float *colour)
{
   arb2_main_open();
   arb2_clear(colour);
}

static void arb2_tile_draw(unsigned layer, const rhi_rect_t *viewport)
{
   rhi_rect_t rect = *viewport;
   rhi_post_t post;

   if (viewport->width <= 0 || viewport->height <= 0)
      return;
   arb2_main_open();
   rect.y = (int)RHI_Y(gl.config.main_size) - viewport->y - viewport->height;
   arb2_post_init(&post);
   post.uv[1] = 1.0f;           /* the layer's first row is the top one */
   post.uv[3] = 0.0f;
   post.a[0]  = RHI_TILE_WIDTH;
   post.a[1]  = RHI_TILE_HEIGHT;
   post.a[2]  = 1.0f / RHI_TILE_WIDTH;
   post.a[3]  = 1.0f / RHI_TILE_HEIGHT;
   arb2_texture(0, gl.tiles[layer]);
   arb2_blend(true, GL_SRC_ALPHA);
   arb2_post(FP_TILE, &post, &rect, 0);
}

static void arb2_scene_begin(void)
{
   static const float none[4] = { 0.0f, 0.0f, 0.0f, 128.0f / 255.0f };   /* nothing there, and not translucent */

   arb2_target(gl.fbo[FBO_SCENE], gl.config.main_size);
   arb2_clear(none);
}

static void arb2_scene_fog(const rhi_post_t *fog, const rhi_rect_t *viewport)
{
   rhi_post_t p = *fog;

   if (viewport->width <= 0 || viewport->height <= 0)
      return;
   p.b[2] = p.b[2] != 0.0f ? 1.0f / p.b[2] : 1e9f;
   p.b[3] = p.b[3] != 0.0f ? 1.0f / p.b[3] : 1e9f;
   arb2_blend(false, GL_ONE);
   arb2_post(FP_FOG, &p, viewport, 0);
}

static void arb2_scene_pass(void)
{
   arb2_flush();
   arb2_target(gl.fbo[FBO_SCENE], gl.config.main_size);
   glClearDepth(0.0);
   glClearStencil(0);
   glStencilMask(0xFF);
   glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
   gl.bound_ds = 0;
   arb2_blend(false, GL_ONE);
}

static void arb2_scene_view(const rhi_view_t *view, const rhi_rect_t *viewport)
{
   const float *p = view->projection;
   float rows[RHI_FLOAT_VIEW][4];
   unsigned i;

   arb2_flush();
   gl.view = *view;
   if (viewport->width > 0 && viewport->height > 0)
      glViewport(viewport->x, viewport->y, viewport->width, viewport->height);
   if (gl.config.namco22)
   {
      static const float same[1][4] = { { 1.0f, 1.0f, 0.0f, 0.0f } };

      rhi_float_namco(rows, &rows[RHI_FLOAT_NAMCO_VS], view, gl.config.main_size, true);
      arb2_env(GL_VERTEX_PROGRAM_ARB, 0, (const float (*)[4])rows, RHI_FLOAT_NAMCO_VS);
      arb2_env(GL_VERTEX_PROGRAM_ARB, 8, same, 1);
      arb2_env(GL_FRAGMENT_PROGRAM_ARB, 0, (const float (*)[4])rows + RHI_FLOAT_NAMCO_VS, RHI_FLOAT_NAMCO_PS);
      return;
   }
   for (i = 0; i < 4; i++)
   {
      rows[i][0] = p[i];
      rows[i][1] = p[4 + i];
      rows[i][2] = p[8 + i];
      rows[i][3] = p[12 + i];
   }
   arb2_env(GL_VERTEX_PROGRAM_ARB, VP_VIEW, (const float (*)[4])rows, 4);
   rhi_float_view(rows, view);
   arb2_env(GL_FRAGMENT_PROGRAM_ARB, FP_VIEW, (const float (*)[4])rows, RHI_FLOAT_VIEW);
}

/* The rows from the first to the last one that has changed */
static bool arb2_changed(float (*have)[4], const float (*want)[4], bool set, unsigned *first, unsigned *count)
{
   unsigned a = 0, b = RHI_FLOAT_DRAW;

   if (set)
   {
      while (a < b && !memcmp(have[a], want[a], 16))
         a++;
      while (b > a && !memcmp(have[b - 1], want[b - 1], 16))
         b--;
   }
   if (a == b)
      return false;
   memcpy(have[a], want[a], (b - a) * 16);
   *first = a;
   *count = b - a;
   return true;
}

/* The polygons of a Model 2, all of them */
static void arb2_model2_draw(unsigned first, unsigned count)
{
   unsigned i;

   arb2_programs(gl.model2_tier, VP_MODEL2, FP_MODEL2);
   for (i = 0; i < MODEL2_TEXTURES; i++)
      arb2_texture(i, gl.model2[i]);
   arb2_depth_state(true, false, true);
   arb2_vertices(VP_MODEL2, gl.vertices[1]);
   glDrawArrays(GL_TRIANGLES, (GLint)(first - RHI_ROM_VERTS + (gl.ram ? gl.frame * RHI_RAM_VERTS : 0)), (GLsizei)count);
}

/* All of a Namco system */
static void arb2_namco_draw(uint32_t bits, unsigned first, unsigned count)
{
   const unsigned system = RHI_FLOAT_NAMCO_SYSTEM(gl.config.namco22);
   unsigned i;

   arb2_programs(TIER_ARB, VP_NAMCO + (system ? 1 : 0), FP_NAMCO + system * 4 + rhi_float_namco_shader(bits));
   for (i = 0; i < NAMCO_TEXTURES; i++)
      arb2_texture(i, gl.namco[i]);
   arb2_depth_state(true, false, true);
   if (bits & RHI_BIT_BLENDED)
   {
      arb2_blend(true, GL_SRC_ALPHA);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
   }
   else if (bits & RHI_BIT_ONLY_ALPHA)
      glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
   arb2_vertices(VP_NAMCO, gl.vertices[1]);
   glDrawArrays(GL_TRIANGLES, (GLint)(first - RHI_ROM_VERTS + (gl.ram ? gl.frame * RHI_RAM_VERTS : 0)), (GLsizei)count);
   if (bits & (RHI_BIT_BLENDED | RHI_BIT_ONLY_ALPHA))
   {
      arb2_blend(false, GL_ONE);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
   }
}

static void arb2_scene_draw(const rhi_draw_t *draw, unsigned first, unsigned count)
{
   unsigned ram    = first >= RHI_ROM_VERTS;
   uint32_t bits   = draw->bits[0];
   unsigned page   = (bits & RHI_BIT_PAGE) ? 1 : 0;
   unsigned shader = FP_SCENE;
   arb2_tier_t tier = gl.tier == TIER_NV5 ? TIER_NV4 : gl.tier;
   float vp[VP_DRAW_ROWS][4], fp[RHI_FLOAT_DRAW][4];
   unsigned from, rows;

   if (count < 3)
      return;
   if (gl.config.model2)
   {
      arb2_model2_draw(first, count);
      return;
   }
   if (gl.config.namco22)
   {
      arb2_namco_draw(bits, first, count);
      return;
   }
   if (ram)
      first += gl.ram ? gl.frame * RHI_RAM_VERTS : 0;
   if (ram)
      first -= RHI_ROM_VERTS;
   if (bits & RHI_BIT_TEXTURED)
      shader = FP_SCENE + (((bits >> RHI_FORMAT_SHIFT) & 15u) ? 3 : 1) + ((bits & RHI_BIT_MICROTEXTURE) ? 1 : 0);
   memcpy(vp, draw->model, 3 * 16);
   vp[3][0] = 1.0f / draw->params[0];
   vp[3][1] = draw->params[1];
   vp[3][2] = (bits & RHI_BIT_TRANSLATOR_MAP) ? 16.0f : 1.0f;
   vp[3][3] = -gl.view.fog_params[3];
   rhi_float_draw(fp, draw, &gl.view);
   if (tier != TIER_ARB)
      fp[7][1] = (float)page;
   if (gl.tier == TIER_NV5 && arb2_batch((const float (*)[4])vp, (const float (*)[4])fp, shader, bits, ram, first, count))
      return;
   arb2_programs(tier, VP_SCENE, shader);
   if (shader != FP_SCENE && tier == TIER_ARB)
   {
      arb2_texture(0, gl.bank[page]);
      arb2_texture(1, gl.bank[1 - page]);
   }
   arb2_depth_state(true, (bits & RHI_BIT_LAYERED) != 0, (bits & RHI_BIT_NO_LOS) != 0);
   arb2_env(GL_VERTEX_PROGRAM_ARB, VP_DRAW, (const float (*)[4])vp, VP_DRAW_ROWS);
   if (tier == TIER_NV4)
   {
      if (arb2_changed(gl.buffer_draw, (const float (*)[4])fp, gl.buffer_set, &from, &rows))
         gl.ProgramBufferParametersfvNV(GL_FRAGMENT_PROGRAM_PARAMETER_BUFFER_NV, 0, from * 4, (GLsizei)rows * 4, fp[from]);
      gl.buffer_set = true;
   }
   else
   {
      if (arb2_changed(gl.fp_draw, (const float (*)[4])fp, gl.draw_set, &from, &rows))
         arb2_env(GL_FRAGMENT_PROGRAM_ARB, FP_DRAW + from, (const float (*)[4])fp + from, rows);
      gl.draw_set = true;
   }
   arb2_vertices(VP_SCENE, gl.vertices[ram]);
   glDrawArrays(GL_TRIANGLES, (GLint)first, (GLsizei)count);
}

static void arb2_los_request(unsigned slot, uint32_t position)
{
   arb2_flush();
   gl.BindBuffer(GL_PIXEL_PACK_BUFFER, gl.los[slot]);
   glReadPixels((GLint)RHI_X(position), (GLint)RHI_Y(position), 1, 1, GL_DEPTH_STENCIL,
         gl.float_depth ? GL_FLOAT_32_UNSIGNED_INT_24_8_REV : GL_UNSIGNED_INT_24_8, NULL);
   gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
   gl.los_pending[slot] = true;
}

static bool arb2_los_result(unsigned slot, float *depth, unsigned *stencil)
{
   const void *map;
   uint32_t value[2];

   if (!gl.los_pending[slot])
      return false;
   gl.los_pending[slot] = false;
   gl.BindBuffer(GL_PIXEL_PACK_BUFFER, gl.los[slot]);
   map = gl.MapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);
   if (map)
   {
      memcpy(value, map, sizeof(value));
      gl.UnmapBuffer(GL_PIXEL_PACK_BUFFER);
   }
   gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
   if (!map)
      return false;
   if (gl.float_depth)
      memcpy(depth, &value[0], sizeof(*depth));
   else
   {
      uint32_t fixed = value[0] >> 8;

      *depth = fixed ? rhi_depth_from_log((float)((double)fixed / 16777215.0)) : 0.0f;
   }
   *stencil = value[gl.float_depth ? 1 : 0] & 0xFFu;
   return true;
}

/* The text, and the scene of a Namco system */
static void arb2_namco_mix(void)
{
   float rows[RHI_FLOAT_NAMCO_VS + RHI_FLOAT_NAMCO_PS][4];
   rhi_post_t post;

   arb2_main_open();
   arb2_texture(0, gl.namco[NAMCO_FRAME]);
   arb2_texture(1, gl.colour);
   arb2_programs(TIER_ARB, VP_POST, FP_NAMCO + RHI_FLOAT_NAMCO_SYSTEM(gl.config.namco22) * 4 + RHI_FLOAT_NAMCO_MIX);
   arb2_depth_state(false, false, false);
   arb2_blend(false, GL_ONE);
   glViewport(0, 0, (GLsizei)RHI_X(gl.config.main_size), (GLsizei)RHI_Y(gl.config.main_size));
   rhi_float_namco(rows, &rows[RHI_FLOAT_NAMCO_VS], &gl.view, gl.config.main_size, true);
   arb2_env(GL_FRAGMENT_PROGRAM_ARB, 0, (const float (*)[4])rows + RHI_FLOAT_NAMCO_VS, RHI_FLOAT_NAMCO_PS);
   arb2_post_init(&post);
   memcpy(rows[0], post.rect, sizeof(rows[0]));
   memcpy(rows[1], post.uv, sizeof(rows[1]));
   arb2_env(GL_VERTEX_PROGRAM_ARB, 0, (const float (*)[4])rows, 2);
   arb2_vertices(VP_POST, gl.corners);
   glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void arb2_scene_end(void)
{
   rhi_post_t post;
   rhi_rect_t rect;

   if (gl.config.namco22)
   {
      arb2_namco_mix();
      return;
   }
   arb2_flush();
   arb2_main_open();
   arb2_whole(&rect, gl.config.main_size);
   arb2_post_init(&post);
   post.b[0] = 1.5f / (float)rect.width;
   post.b[1] = 1.5f / (float)rect.height;
   post.b[2] = 0.5f / (float)rect.width;
   post.b[3] = 0.5f / (float)rect.height;
   post.c[0] = 1.0f - post.b[0];
   post.c[1] = 1.0f - post.b[1];
   post.c[2] = 1.0f - post.b[2];
   post.c[3] = 1.0f - post.b[3];
   post.a[0] = (float)(rect.width - 1);
   post.a[1] = (float)(rect.height - 1);
   arb2_texture(0, gl.colour);
   arb2_blend(true, GL_ONE);
   arb2_post(FP_COMPOSITE, &post, &rect, gl.config.main_size);
}

static void arb2_resolve(const rhi_post_t *post)
{
   rhi_post_t p = *post;
   rhi_rect_t rect;

   if (!gl.config.resolve)
      return;
   if (!gl.main_begun)
      arb2_main_open();
   arb2_target(arb2_output(), gl.config.output_size);
   gl.output_begun = true;
   p.rect[0]       = -1.0f;
   p.rect[1]       = -1.0f;
   p.rect[2]       = 1.0f;
   p.rect[3]       = 1.0f;
   arb2_whole(&rect, gl.config.output_size);
   arb2_texture(0, gl.main);
   arb2_blend(false, GL_ONE);
   arb2_post(FP_RESOLVE, &p, &rect, gl.config.main_size);
}

static void arb2_ui_draw(const rhi_ui_t *ui)
{
   uint32_t vertex_size = ui->vertex_count * (uint32_t)sizeof(rhi_ui_vertex_t);
   uint32_t index_size  = ui->index_count * (uint32_t)sizeof(uint16_t);
   int height           = (int)RHI_Y(gl.config.output_size);
   uint32_t vertices    = gl.ui_vertex_used, indices = gl.ui_index_used;
   float place[1][4];

   if (!gl.ui[ui->texture] || vertex_size > UI_SIZE - vertices || index_size + 4 > UI_SIZE - indices)
      return;
   if (!gl.output_begun && gl.config.resolve)
   {
      static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

      arb2_target(arb2_output(), gl.config.output_size);
      arb2_clear(black);
      gl.output_begun = true;
   }
   else if (!gl.output_begun)
      arb2_main_open();
   gl.BindBuffer(GL_ARRAY_BUFFER, gl.ui_buffers[0]);
   if (!vertices)
      gl.BufferData(GL_ARRAY_BUFFER, UI_SIZE, NULL, GL_STREAM_DRAW);
   gl.BufferSubData(GL_ARRAY_BUFFER, (GLintptr)vertices, (GLsizeiptr)vertex_size, ui->vertices);
   gl.bound_vertices = 0;
   if (index_size)
   {
      gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl.ui_buffers[1]);
      if (!indices)
         gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, UI_SIZE, NULL, GL_STREAM_DRAW);
      gl.BufferSubData(GL_ELEMENT_ARRAY_BUFFER, (GLintptr)indices, (GLsizeiptr)index_size, ui->indices);
   }
   arb2_texture(0, gl.ui[ui->texture]);
   arb2_programs(TIER_ARB, VP_UI, FP_UI);
   arb2_depth_state(false, false, false);
   arb2_blend(ui->blend, GL_SRC_ALPHA);
   glViewport(ui->viewport.x, height - ui->viewport.y - ui->viewport.height, ui->viewport.width, ui->viewport.height);
   glScissor(ui->scissor.x, height - ui->scissor.y - ui->scissor.height, ui->scissor.width, ui->scissor.height);
   place[0][0] = ui->scale[0] * 2.0f;
   place[0][1] = ui->scale[1] * -2.0f;
   place[0][2] = ui->offset[0] * 2.0f - 1.0f;
   place[0][3] = 1.0f - ui->offset[1] * 2.0f;
   arb2_env(GL_VERTEX_PROGRAM_ARB, 0, (const float (*)[4])place, 1);
   arb2_vertices(VP_UI, gl.ui_buffers[0]);
   if (index_size)
   {
      /* the attributes start at this piece's vertices */
      const size_t stride = sizeof(rhi_ui_vertex_t);

      arb2_attribute(0, 2, GL_FLOAT, GL_FALSE, stride, vertices + offsetof(rhi_ui_vertex_t, x));
      arb2_attribute(1, 2, GL_FLOAT, GL_FALSE, stride, vertices + offsetof(rhi_ui_vertex_t, u));
      arb2_attribute(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, vertices + offsetof(rhi_ui_vertex_t, colour));
      glDrawElements(GL_TRIANGLES, (GLsizei)ui->index_count, GL_UNSIGNED_SHORT, (const char *)NULL + indices);
      gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
      gl.bound_vertices = 0;
      gl.layout         = VP_UI + 1;
   }
   else
      glDrawArrays(GL_TRIANGLES, (GLint)(vertices / sizeof(rhi_ui_vertex_t)), (GLsizei)ui->vertex_count);
   gl.ui_vertex_used += vertex_size;
   gl.ui_index_used  += (index_size + 3u) & ~3u;
}

/* --- setting up --- */

static void arb2_targets_free(void)
{
   gl.DeleteFramebuffers(FBO_COUNT, gl.fbo);
   gl.DeleteRenderbuffers(1, &gl.depth);
   glDeleteTextures(1, &gl.colour);
   glDeleteTextures(1, &gl.main);
   memset(gl.fbo, 0, sizeof(gl.fbo));
   gl.depth  = 0;
   gl.colour = 0;
   gl.main   = 0;
}

static bool arb2_configure(const rhi_config_t *config)
{
   unsigned width   = RHI_X(config->main_size);
   unsigned height  = RHI_Y(config->main_size);
   unsigned samples = config->supersampling > 0 ? (unsigned)config->supersampling : 1;
   const char *tile = fp_tile;
   unsigned i;
   bool ok;

   arb2_targets_free();
   gl.config = *config;
   arb2_texture_make(&gl.colour, GL_RGBA8, GL_RGBA, width, height, GL_NEAREST, NULL);
   gl.GenRenderbuffers(1, &gl.depth);
   gl.BindRenderbuffer(GL_RENDERBUFFER, gl.depth);
   gl.RenderbufferStorage(GL_RENDERBUFFER, gl.float_depth ? GL_DEPTH32F_STENCIL8 : GL_DEPTH24_STENCIL8,
         (GLsizei)width, (GLsizei)height);
   gl.BindRenderbuffer(GL_RENDERBUFFER, 0);
   gl.GenFramebuffers(FBO_COUNT, gl.fbo);
   gl.BindFramebuffer(GL_FRAMEBUFFER, gl.fbo[FBO_SCENE]);
   gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl.colour, 0);
   gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gl.depth);
   gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, gl.depth);
   ok = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
   if (config->resolve)
   {
      arb2_texture_make(&gl.main, GL_RGBA8, GL_RGBA, width, height, GL_NEAREST, NULL);
      gl.BindFramebuffer(GL_FRAMEBUFFER, gl.fbo[FBO_MAIN]);
      gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl.main, 0);
      ok = ok && gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && samples <= 8
         && arb2_resolve_make(samples);
   }
   gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
   if (config->tile_filter == 1)
      tile = fp_tile_biquintic;
   else if (config->tile_filter == 3)
      tile = fp_tile_bicubic;
   ok = ok && arb2_program(&gl.fp[TIER_ARB][FP_TILE], GL_FRAGMENT_PROGRAM_ARB, tile);
   for (i = 0; i < 2; i++)
   {
      GLint filter = config->tile_filter ? GL_LINEAR : GL_NEAREST;

      arb2_texture(0, gl.tiles[i]);
      gl.ActiveTexture(GL_TEXTURE0);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
   }
   arb2_texture(0, 0);
   ok = ok && (!config->model2 || arb2_model2_textures()) && (!config->namco22 || arb2_namco_textures(config->namco22));
   for (i = 0; i < 4; i++)
      gl.los_pending[i] = false;
   gl.BindProgramARB(GL_FRAGMENT_PROGRAM_ARB, 0);
   return ok;
}

static unsigned arb2_caps(void)
{
   return (gl.has_model2 ? RHI_CAP_MODEL2 : 0) | (gl.has_namco ? RHI_CAP_NAMCO22 : 0) | (gl.tier != TIER_ARB ? RHI_CAP_EDGES : 0);
}

static void arb2_destroy(void)
{
   unsigned i;

   if (!gl.made)
      return;
   arb2_targets_free();
   for (i = 0; i < FRAMES; i++)
   {
      if (gl.fence[i])
         gl.DeleteSync(gl.fence[i]);
   }
   for (i = 0; i < TIER_COUNT; i++)
   {
      gl.DeleteProgramsARB(VP_COUNT, gl.vp[i]);
      gl.DeleteProgramsARB(FP_COUNT, gl.fp[i]);
   }
   gl.DeleteBuffers(2, gl.vertices);
   gl.DeleteBuffers(2, gl.ui_buffers);
   gl.DeleteBuffers(4, gl.los);
   gl.DeleteBuffers(1, &gl.corners);
   gl.DeleteBuffers(FRAMES * RING_BUFFERS, gl.record_buffers);
   gl.DeleteBuffers(1, &gl.command_buffer);
   gl.DeleteBuffers(1, &gl.offset_buffer);
   gl.DeleteBuffers(1, &gl.parameter_buffer);
   gl.DeleteBuffers(1, &gl.model2_buffer);
   glDeleteTextures(MODEL2_TEXTURES, gl.model2);
   glDeleteTextures(NAMCO_TEXTURES, gl.namco);
   glDeleteTextures(2, gl.bank);
   glDeleteTextures(1, &gl.bank_array);
   glDeleteTextures(2, gl.tiles);
   glDeleteTextures(RHI_UI_TEXTURES, gl.ui);
   memset(&gl, 0, sizeof(gl));
}

/* Whether the context's extension string has @name as a word */
static bool arb2_has(const char *name)
{
   const char *all = (const char *)gl.GetString(GL_EXTENSIONS);
   size_t length   = strlen(name);

   while (all && (all = strstr(all, name)) != NULL)
   {
      if (all[length] == ' ' || !all[length])
         return true;
      all += length;
   }
   return false;
}

static void arb2_load(void *function, retro_hw_get_proc_address_t find, const char *name)
{
   retro_proc_address_t address = find(name);

   memcpy(function, &address, sizeof(address));
}

static bool arb2_functions(retro_hw_get_proc_address_t find)
{
#define X(type, name) arb2_load(&gl.name, find, "gl" #name); if (!gl.name) return false;
   GL_FUNCS
#undef X
   if (arb2_has("GL_EXT_gpu_program_parameters"))
      arb2_load(&gl.ProgramEnvParameters4fvEXT, find, "glProgramEnvParameters4fvEXT");
   if (arb2_has("GL_ARB_buffer_storage") && arb2_has("GL_ARB_sync"))
   {
      arb2_load(&gl.BufferStorage, find, "glBufferStorage");
      arb2_load(&gl.MapBufferRange, find, "glMapBufferRange");
      arb2_load(&gl.FenceSync, find, "glFenceSync");
      arb2_load(&gl.ClientWaitSync, find, "glClientWaitSync");
      arb2_load(&gl.DeleteSync, find, "glDeleteSync");
      if (!gl.MapBufferRange || !gl.FenceSync || !gl.ClientWaitSync || !gl.DeleteSync)
         gl.BufferStorage = NULL;
   }
   if (arb2_has("GL_ARB_clip_control"))
      arb2_load(&gl.ClipControl, find, "glClipControl");
   if (arb2_has("GL_NV_depth_buffer_float"))
      arb2_load(&gl.DepthRangedNV, find, "glDepthRangedNV");
   if (arb2_has("GL_NV_gpu_program4") && arb2_has("GL_NV_parameter_buffer_object"))
   {
      arb2_load(&gl.TexImage3D, find, "glTexImage3D");
      arb2_load(&gl.TexSubImage3D, find, "glTexSubImage3D");
      arb2_load(&gl.BindBufferBaseNV, find, "glBindBufferBaseNV");
      arb2_load(&gl.ProgramBufferParametersfvNV, find, "glProgramBufferParametersfvNV");
   }
   if (arb2_has("GL_NV_gpu_program5") && arb2_has("GL_ARB_multi_draw_indirect") && arb2_has("GL_ARB_base_instance"))
   {
      arb2_load(&gl.MultiDrawArraysIndirect, find, "glMultiDrawArraysIndirect");
      arb2_load(&gl.VertexAttribDivisor, find, "glVertexAttribDivisor");
   }
   return true;
}

/* A buffer that stays mapped */
static void *arb2_ring_make(GLuint buffer, size_t size)
{
   const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
   void *map;

   gl.BindBuffer(GL_ARRAY_BUFFER, buffer);
   gl.BufferStorage(GL_ARRAY_BUFFER, (GLsizeiptr)size, NULL, flags);
   map = gl.MapBufferRange(GL_ARRAY_BUFFER, 0, (GLsizeiptr)size, flags);
   gl.BindBuffer(GL_ARRAY_BUFFER, 0);
   return map;
}

/* The texture memory as integers */
static void arb2_bank_array_make(void)
{
   unsigned level;

   glGenTextures(1, &gl.bank_array);
   gl.ActiveTexture(GL_TEXTURE0 + BANK_UNIT);
   glBindTexture(GL_TEXTURE_2D_ARRAY, gl.bank_array);
   glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
   glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, RHI_BANK_LEVELS - 1);
   for (level = 0; level < RHI_BANK_LEVELS; level++)
      gl.TexImage3D(GL_TEXTURE_2D_ARRAY, (GLint)level, GL_R16UI, RHI_BANK_WIDTH >> level,
            RHI_BANK_HEIGHT >> level ? RHI_BANK_HEIGHT >> level : 1, 2, 0, GL_RED_INTEGER, GL_UNSIGNED_SHORT, NULL);
   glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   gl.ActiveTexture(GL_TEXTURE0);
}

/* What the tiers past ARB assembly need. False where the context refuses it. */
static bool arb2_tier_make(arb2_tier_t tier)
{
   while (glGetError() != GL_NO_ERROR)
      ;
   if (tier == TIER_NV4)
   {
      if (!gl.BindBufferBaseNV || !gl.ProgramBufferParametersfvNV || !gl.TexImage3D || !gl.TexSubImage3D)
         return false;
      gl.GenBuffers(1, &gl.parameter_buffer);
      gl.BindBuffer(GL_ARRAY_BUFFER, gl.parameter_buffer);
      gl.BufferData(GL_ARRAY_BUFFER, sizeof(gl.buffer_draw), NULL, GL_DYNAMIC_DRAW);
      gl.BindBuffer(GL_ARRAY_BUFFER, 0);
      arb2_bank_array_make();
      if (glGetError() == GL_NO_ERROR && arb2_scene_make(tier) && arb2_edges_make())
      {
         glDeleteTextures(2, gl.bank);
         gl.bank[0] = gl.bank[1] = 0;
         return true;
      }
      gl.DeleteBuffers(1, &gl.parameter_buffer);
      glDeleteTextures(1, &gl.bank_array);
      gl.parameter_buffer = 0;
      gl.bank_array       = 0;
      return false;
   }
   else
   {
      float offsets[BATCH_DRAWS];
      GLint words = 0;
      unsigned i;

      if (!gl.ram || !gl.MultiDrawArraysIndirect || !gl.VertexAttribDivisor)
         return false;
      gl.GetProgramivARB(GL_FRAGMENT_PROGRAM_ARB, GL_MAX_PROGRAM_PARAMETER_BUFFER_SIZE_NV, &words);
      while (glGetError() != GL_NO_ERROR)
         words = 0;
      if (words < 4096)
         words = 4096;          /* the least there is */
      gl.batch_draws = (unsigned)words / (RECORD_ROWS * 4);
      if (gl.batch_draws > BATCH_DRAWS)
         gl.batch_draws = BATCH_DRAWS;
      for (i = 0; i < BATCH_DRAWS; i++)
         offsets[i] = (float)(i * RECORD_ROWS);
      gl.GenBuffers(1, &gl.offset_buffer);
      gl.BindBuffer(GL_ARRAY_BUFFER, gl.offset_buffer);
      gl.BufferData(GL_ARRAY_BUFFER, sizeof(offsets), offsets, GL_STATIC_DRAW);
      gl.GenBuffers(1, &gl.command_buffer);
      gl.commands = (arb2_command_t *)arb2_ring_make(gl.command_buffer, (size_t)FRAMES * RING_DRAWS * sizeof(arb2_command_t));
      if (!gl.commands)
         return false;
      gl.GenBuffers(FRAMES * RING_BUFFERS, gl.record_buffers);
      for (i = 0; i < FRAMES * RING_BUFFERS; i++)
      {
         gl.records[i] = (uint8_t *)arb2_ring_make(gl.record_buffers[i], BATCH_DRAWS * RECORD_SIZE);
         if (!gl.records[i])
            return false;
      }
      return glGetError() == GL_NO_ERROR && arb2_scene_make(tier);
   }
}

static void arb2_tier_select(retro_environment_t env)
{
   struct retro_variable var;
   arb2_tier_t wanted = TIER_NV5;
   unsigned tier;

   var.key   = "supermodel_arb2_tier";
   var.value = NULL;
   if (env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "arb"))
         wanted = TIER_ARB;
      else if (!strcmp(var.value, "nv4"))
         wanted = TIER_NV4;
   }
   gl.tier = TIER_ARB;
   for (tier = TIER_NV4; tier <= (unsigned)wanted; tier++)
   {
      if (!arb2_tier_make((arb2_tier_t)tier))
         break;
      gl.tier = (arb2_tier_t)tier;
   }
   if (gl.tier != wanted && var.value && strcmp(var.value, "auto"))
      gl.log(RETRO_LOG_WARN, "[Supermodel] ARB2: the context has no %s.\n", tier_names[wanted]);
   gl.log(RETRO_LOG_INFO, "[Supermodel] ARB2: %s, %s depth, %s.\n", tier_names[gl.tier],
         gl.float_depth ? "float" : "logarithmic", gl.ram ? "a mapped vertex ring" : "vertices mapped every frame");
}

/* What does not depend on the size of the picture */
static bool arb2_make(void)
{
   static const uint32_t white      = 0xFFFFFFFFu;
   static const float corners[4][2] = { { 0.0f, 0.0f }, { 0.0f, 1.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f } };
   unsigned i;

   if (!arb2_scene_make(TIER_ARB)
         || !arb2_program(&gl.vp[TIER_ARB][VP_POST], GL_VERTEX_PROGRAM_ARB, vp_post_arb)
         || !arb2_program(&gl.vp[TIER_ARB][VP_UI], GL_VERTEX_PROGRAM_ARB, vp_ui)
         || !arb2_program(&gl.fp[TIER_ARB][FP_FOG], GL_FRAGMENT_PROGRAM_ARB, fp_fog)
         || !arb2_program(&gl.fp[TIER_ARB][FP_COMPOSITE], GL_FRAGMENT_PROGRAM_ARB, fp_composite)
         || !arb2_program(&gl.fp[TIER_ARB][FP_UI], GL_FRAGMENT_PROGRAM_ARB, fp_ui))
      return false;
   for (i = 0; i < 2; i++)
   {
      arb2_texture_make(&gl.bank[i], GL_LUMINANCE8_ALPHA8, GL_LUMINANCE_ALPHA, RHI_BANK_WIDTH, BANK_ROWS, GL_NEAREST, NULL);
      arb2_texture_make(&gl.tiles[i], GL_RGBA8, GL_RGBA, RHI_TILE_WIDTH, RHI_TILE_HEIGHT, GL_NEAREST, NULL);
   }
   gl.GenBuffers(2, gl.vertices);
   gl.GenBuffers(2, gl.ui_buffers);
   gl.GenBuffers(4, gl.los);
   gl.GenBuffers(1, &gl.corners);
   gl.BindBuffer(GL_ARRAY_BUFFER, gl.corners);
   gl.BufferData(GL_ARRAY_BUFFER, sizeof(corners), corners, GL_STATIC_DRAW);
   gl.BindBuffer(GL_ARRAY_BUFFER, gl.vertices[0]);
   gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(RHI_ROM_VERTS * sizeof(rhi_vertex_t)), NULL, GL_STATIC_DRAW);
   gl.BindBuffer(GL_ARRAY_BUFFER, 0);
   for (i = 0; i < 4; i++)
   {
      gl.BindBuffer(GL_PIXEL_PACK_BUFFER, gl.los[i]);
      gl.BufferData(GL_PIXEL_PACK_BUFFER, 8, NULL, GL_STREAM_READ);
   }
   gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
   if (gl.BufferStorage)
      gl.ram = (rhi_vertex_t *)arb2_ring_make(gl.vertices[1], (size_t)FRAMES * RHI_RAM_VERTS * sizeof(rhi_vertex_t));
   if (gl.BufferStorage && !gl.ram)
   {
      /* its storage cannot be replaced */
      gl.DeleteBuffers(1, &gl.vertices[1]);
      gl.GenBuffers(1, &gl.vertices[1]);
   }
   while (glGetError() != GL_NO_ERROR)
      ;
   arb2_ui_texture(RHI_UI_WHITE, 1, 1, &white);
   return gl.ui[RHI_UI_WHITE] != 0;
}

static void arb2_setup(struct retro_hw_render_callback *cb, retro_environment_t env)
{
   (void)env;
   /* the frontend's default context, which has every extension the driver has */
   cb->context_type       = RETRO_HW_CONTEXT_OPENGL;
   cb->version_major      = 0;
   cb->version_minor      = 0;
   cb->bottom_left_origin = true;
}

static bool arb2_reset(const struct retro_hw_render_callback *cb, retro_environment_t env, retro_log_printf_t log)
{
   memset(&gl, 0, sizeof(gl));
   gl.log         = log;
   gl.framebuffer = cb->get_current_framebuffer;
   arb2_load(&gl.GetString, cb->get_proc_address, "glGetString");
   if (!gl.GetString)
      gl.GetString = glGetString;        /* some only hand out what is newer than 1.1 */
   if (!gl.GetString(GL_EXTENSIONS) || !arb2_has("GL_ARB_vertex_program") || !arb2_has("GL_ARB_fragment_program")
         || !arb2_functions(cb->get_proc_address))
   {
      log(RETRO_LOG_ERROR, "[Supermodel] ARB2: the context has no ARB assembly programs, or no framebuffer objects.\n");
      return false;
   }
   gl.made        = true;
   gl.float_depth = arb2_has("GL_ARB_depth_buffer_float");
   gl.raster_depth = gl.float_depth && (gl.ClipControl || gl.DepthRangedNV);
   if (!arb2_make())
   {
      log(RETRO_LOG_ERROR, "[Supermodel] ARB2: could not make the renderer's objects.\n");
      arb2_destroy();
      return false;
   }
   arb2_tier_select(env);
   gl.has_model2 = arb2_model2_make();
   gl.has_namco  = arb2_namco_make();
   gl.BindProgramARB(GL_VERTEX_PROGRAM_ARB, 0);
   gl.BindProgramARB(GL_FRAGMENT_PROGRAM_ARB, 0);
   return true;
}

const rhi_backend_t rhi_backend_arb2 =
{
   "arb2",
   "OpenGL (ARB2)",
   RETRO_HW_CONTEXT_OPENGL,
   arb2_setup,
   arb2_reset,
   arb2_destroy,
   arb2_configure,
   arb2_caps,
   arb2_bank_upload,
   arb2_tile_upload,
   arb2_ui_texture,
   arb2_rom_upload,
   arb2_ram_map,
   arb2_ram_unmap,
   arb2_frame_begin,
   arb2_frame_end,
   arb2_main_clear,
   arb2_tile_draw,
   arb2_scene_begin,
   arb2_scene_fog,
   arb2_scene_pass,
   arb2_scene_view,
   arb2_scene_draw,
   arb2_los_request,
   arb2_los_result,
   arb2_scene_end,
   arb2_resolve,
   arb2_ui_draw
};
