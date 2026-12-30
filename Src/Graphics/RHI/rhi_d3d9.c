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
 * rhi_d3d9.c
 *
 * The renderer on Direct3D 9. The shaders are HLSL (shaders/hlsl) that
 * Tools/shaders/d3d9.py has made bytecode of; all of them are created when the
 * context comes. There are three sets, and a device gets one of them whole:
 *  - DEVICE_3 for shader model 3: shaders/d3dbc3.h. Everything below d3dbc2.h.
 *  - DEVICE_2X for shader model 2 with 512 instructions to a pixel (ps_2_a and
 *    ps_2_b: GeForce FX, Radeon X700 and later). It draws what shader model 3 draws.
 *  - DEVICE_2 for shader model 2 with the 64 that all of them have. What there is
 *    no room for comes in a second pass (d3d9_more), see d3d9_lite.hlsl. A texture
 *    that goes past the last row of its page should go on at the first one. It
 *    does in the left half of a page, which is there a second time below itself.
 *    Below the right half are the smaller levels: that part is wrong or, with an
 *    alpha test, may not be drawn.
 *
 * Shader model 2 devices may have no more than one target, no texture level of
 * the shader's choosing and no floats to draw to:
 *  - all levels of a page of the texture memory are in one texture, in formats
 *    that the sampler takes apart
 *  - which half of the checkerboard a pixel is on comes from a texture
 *  - the line of sight has what was drawn drawn once more, one pixel of it, where
 *    the depth is the same. The colour is the depth then.
 *
 * What Direct3D 9 does its own way:
 *  - pixel centres are whole numbers: to_viewport() in the vertex shaders moves
 *    everything half a pixel. A viewport may not reach outside of the target
 *    either, so the target's whole is always set, and to_viewport() and the
 *    scissor make up for it.
 *  - the depth buffer is a D24S8 one and holds a logarithm. It cannot be read.
 *    While the machine asks for the line of sight the scene also writes its
 *    depth to a target of floats, and the stencil bit is asked for by drawing
 *    one pixel that only passes where it is set.
 *  - there are no buffers for a vertex shader to read, so no true quads.
 *  - the polygons of the Model 2 have textures of their own, which its memory is
 *    taken apart for: see d3d9_model2.hlsl.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS
#define CINTERFACE
#include <retro_miscellaneous.h>

#include "rhi_float.h"
#include <libretro_d3d9.h>

#include "shaders/d3dbc3.h"
#include "shaders/d3dbc2.h"

#define MAX_OUTPUTS  8
#define DYNAMIC_SIZE (1u << 20)        /* overlay vertices, and as many bytes of indices */
#define LOS_FRAMES   60                /* depth is kept this long after the last request */

#define ATLAS_SIZE   2048               /* a page with its levels, for shader model 2 */
#define MAX_TEXTURES 4
#define SEEN_DRAWS   8192               /* what the line of sight is drawn of, at most */
#define SEEN_VIEWS   256

/* constant registers of the pixel shaders */
#define PS_VIEW       0                /* rhi_view_t's */
#define PS_DRAW       8                /* rhi_draw_t's */

/* and of the vertex shaders, shader model 2 only */
#define VS_COLUMNS    11
#define VS_SPOT       12
#define VS_DEPTH      15
#define VS_CHECKER    17
#define VS_LITE       9                /* d3d9_lite.hlsl's own, up to and with VS_LITE + LITE_VS - 1 */
#define LITE_VS       8
#define LITE_PS       19
#define LITE_PS_ROW   16
#define NAMCO_ROWS    256              /* are uploaded at once, at most */

#define RELEASE(type, object) \
   do { if (object) { type##_Release(object); (object) = NULL; } } while (0)

typedef struct d3d9_target
{
   IDirect3DTexture9 *texture;
   IDirect3DSurface9 *surface;
   uint32_t size;
} d3d9_target_t;

enum
{
   PS_SCENE = 0,                /* d3dbc3_scene or d3dbc2_scene */
   PS_FOG   = 9,                /* the order of d3dbc3_post and d3dbc2_post */
   PS_COMPOSITE,
   PS_LOS,                      /* shader model 2: writes nothing but zero */
   PS_UI,
   PS_LOS_SCENE,                /* shader model 2. 3: PS_COMPOSITE_EDGES. */
   PS_COMPOSITE_EDGES = PS_LOS_SCENE,
   PS_LOS_LITE,
   PS_TILE,                     /* by rhi_config_t.tile_filter */
   PS_RESOLVE  = PS_TILE + 4,   /* by samples; shader model 2: for each of three conversions */
   PS_LITE     = PS_RESOLVE + 24,       /* by kind, microtexture, light */
   PS_MORE     = PS_LITE + 56,
   PS_MODEL2   = PS_MORE + 7,
   PS_NAMCO,                    /* shader model 3: see rhi_float.h */
   PS_COUNT    = PS_NAMCO + RHI_FLOAT_NAMCO_SHADERS
};

enum
{
   VS_SCENE = 0,
   VS_POST,
   VS_UI,
   VS_RESOLVE,                  /* shader model 2 */
   VS_MODEL2,
   VS_NAMCO,                    /* shader model 3: of a System 21, and of the others */
   VS_COUNT = VS_NAMCO + 2
};

enum d3d9_class
{
   DEVICE_3 = 0,
   DEVICE_2X,
   DEVICE_2
};

/* What a page of the texture memory is stored as */
enum
{
   BANK_COLOURS = 0,            /* A1R5G5B5. A8L8 for shader model 3, and nothing else there */
   BANK_NIBBLES,                /* A4R4G4B4, the lowest nibble in A */
   BANK_CUT_OUT,                /* A1R5G5B5 and black where transparent, DEVICE_2 only */
   BANK_COUNT
};

/* What is taken from the memory of a Model 2 */
enum
{
   MODEL2_SHEETS = 0,           /* A8L8 */
   MODEL2_LUMAS,                /* L8 */
   MODEL2_COLOUR,               /* X8R8G8B8 */
   MODEL2_TEXTURES
};

/* The pages of a Namco System 21, 22 or 23: see float_namco22.hlsl */
enum
{
   NAMCO_FRAME = 0,             /* A8R8G8B8 */
   NAMCO_TILES,                 /* A8L8, */
   NAMCO_TEXELS,                /* and this */
   NAMCO_TEXTURES
};

/* d3d9_lite.hlsl's KIND */
enum
{
   LITE_PLAIN = 0,
   LITE_COLOURS,
   LITE_CUT_OUT,
   LITE_LUMINANCE,
   LITE_WHITE,
   LITE_COLOURS_ALPHA,
   LITE_LUMINANCE_ALPHA
};

/* PS_MORE */
enum
{
   MORE_FLAT = 0,
   MORE_SMOOTH,
   MORE_SPOT_FOG,
   MORE_SPOT                    /* by kind, up to LITE_LUMINANCE */
};

/* A draw as the line of sight needs it */
typedef struct d3d9_seen
{
   float model[12];
   float depth;                 /* VS_DEPTH's x */
   uint32_t first, count;
   uint16_t view;
   uint16_t ram;
} d3d9_seen_t;

typedef struct d3d9_seen_view
{
   float projection[4][4];
   float viewport[4];
} d3d9_seen_view_t;

enum
{
   BLEND_NONE = 0,
   BLEND_ALPHA,
   BLEND_PREMULTIPLIED,
   BLEND_ADD
};

static struct
{
   const struct retro_hw_render_interface_d3d9 *iface;
   retro_log_printf_t log;
   IDirect3DDevice9 *device;

   IDirect3DVertexShader9 *vs[VS_COUNT];
   IDirect3DPixelShader9 *ps[PS_COUNT];
   IDirect3DVertexDeclaration9 *layout[VS_COUNT];
   IDirect3DVertexBuffer9 *vertices[2];         /* rom, ram */
   IDirect3DVertexBuffer9 *corners;
   IDirect3DVertexBuffer9 *ui_vertices;
   IDirect3DIndexBuffer9 *ui_indices;
   IDirect3DTexture9 *bank[2][BANK_COUNT];      /* by page */
   IDirect3DTexture9 *bank_staging[2][BANK_COUNT];
   IDirect3DTexture9 *model2[MODEL2_TEXTURES];  /* once rhi_config_t.model2 was set */
   IDirect3DTexture9 *model2_staging[MODEL2_TEXTURES];
   IDirect3DTexture9 *namco[NAMCO_TEXTURES];    /* once rhi_config_t.namco22 was set */
   IDirect3DTexture9 *namco_staging[2];         /* of the first, and NAMCO_ROWS rows for the others */
   IDirect3DTexture9 *tiles[2];
   IDirect3DTexture9 *ui[RHI_UI_TEXTURES];
   IDirect3DTexture9 *checker;                  /* shader model 2 */

   d3d9_target_t colour;
   d3d9_target_t main;                          /* only with a resolve pass */
   d3d9_target_t outputs[MAX_OUTPUTS];
   d3d9_target_t distance;                      /* depth as floats */
   d3d9_target_t los;                           /* depth, stencil bit */
   d3d9_target_t los_layer;                     /* shader model 2: the depth as a colour */
   d3d9_seen_t *seen;                           /* shader model 2: SEEN_DRAWS of them */
   d3d9_seen_view_t *seen_views;
   IDirect3DSurface9 *los_staging[4];
   IDirect3DSurface9 *depth;

   rhi_config_t config;

   /* what is bound, forgotten when the frontend has had the device */
   IDirect3DVertexShader9 *bound_vs;
   IDirect3DPixelShader9 *bound_ps;
   IDirect3DVertexBuffer9 *bound_vertices;
   IDirect3DBaseTexture9 *bound_textures[MAX_TEXTURES];
   uint32_t bound_ds;
   uint32_t target_size;
   uint16_t model2_texel[16];                   /* MODEL2_SHEETS' of each of its values */
   float vs_view[9][4];                         /* projection, viewport, params' cota */
   float vs_spot[4];                            /* VS_SPOT */
   float ps_view[RHI_FLOAT_VIEW][4];
   float ps_draw[RHI_FLOAT_DRAW][4];
   rhi_rect_t view_rect;
   rhi_view_t view;
   float lite_vs[LITE_VS][4];
   float lite_ps[LITE_PS][4];

   enum d3d9_class level;
   unsigned max_targets;                        /* up to 4 */
   uint32_t max_vertex;                         /* the last index a draw may reach */
   uint32_t seen_draws, seen_view_count;
   unsigned output;                             /* index of this frame's */
   unsigned checker_layer;                      /* what VS_CHECKER is for. 2: none */
   unsigned los_frames;                         /* more than 0: the scene writes its depth */
   uint32_t ui_vertex_used, ui_index_used;
   bool los_pending[4];
   bool held;                                   /* the device is ours */
   bool state_set;                              /* the device has what these objects draw with */
   bool in_scene;
   bool in_frame;
   bool main_begun;
   bool output_begun;
   bool view_set;                               /* the view's constants are in their registers */
   bool draw_set;                               /* and so are the draw's */
   bool has_namco;
   bool los_target;                             /* the device draws to two targets */
   bool separate_alpha;                         /* it blends alpha its own way */
   bool los_drawn;                              /* the scene has written its depth */
   bool made;
} dx;

/* --- the device --- */

static void d3d9_state_reset(void)
{
   /* whatever a frontend may have left. Nothing here changes while drawing. */
   static const DWORD states[][2] =
   {
      { D3DRS_FILLMODE, D3DFILL_SOLID },
      { D3DRS_SHADEMODE, D3DSHADE_GOURAUD },
      { D3DRS_ALPHATESTENABLE, FALSE },
      { D3DRS_CULLMODE, D3DCULL_NONE },
      { D3DRS_DITHERENABLE, FALSE },
      { D3DRS_FOGENABLE, FALSE },
      { D3DRS_SPECULARENABLE, FALSE },
      { D3DRS_DEPTHBIAS, 0 },
      { D3DRS_SLOPESCALEDEPTHBIAS, 0 },
      { D3DRS_CLIPPING, TRUE },
      { D3DRS_CLIPPLANEENABLE, 0 },
      { D3DRS_LIGHTING, FALSE },
      { D3DRS_MULTISAMPLEANTIALIAS, FALSE },
      { D3DRS_ANTIALIASEDLINEENABLE, FALSE },
      { D3DRS_BLENDOP, D3DBLENDOP_ADD },
      { D3DRS_SEPARATEALPHABLENDENABLE, FALSE },
      { D3DRS_SCISSORTESTENABLE, TRUE },
      { D3DRS_SRGBWRITEENABLE, FALSE },
      { D3DRS_COLORWRITEENABLE, 0xF },
      { D3DRS_COLORWRITEENABLE1, 0xF },
      { D3DRS_COLORWRITEENABLE2, 0xF },
      { D3DRS_COLORWRITEENABLE3, 0xF },
      { D3DRS_TWOSIDEDSTENCILMODE, FALSE },
      { D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP },
      { D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP },
      { D3DRS_WRAP0, 0 },
      { D3DRS_WRAP1, 0 },
      { D3DRS_WRAP2, 0 },
      { D3DRS_WRAP3, 0 }
   };
   unsigned i;

   for (i = 0; i < sizeof(states) / sizeof(states[0]); i++)
      IDirect3DDevice9_SetRenderState(dx.device, (D3DRENDERSTATETYPE)states[i][0], states[i][1]);
   for (i = 0; i < MAX_TEXTURES; i++)
   {
      IDirect3DDevice9_SetSamplerState(dx.device, i, D3DSAMP_MIPFILTER, D3DTEXF_POINT);
      IDirect3DDevice9_SetSamplerState(dx.device, i, D3DSAMP_MIPMAPLODBIAS, 0);
      IDirect3DDevice9_SetSamplerState(dx.device, i, D3DSAMP_MAXMIPLEVEL, 0);
      IDirect3DDevice9_SetSamplerState(dx.device, i, D3DSAMP_MAXANISOTROPY, 1);
      IDirect3DDevice9_SetSamplerState(dx.device, i, D3DSAMP_SRGBTEXTURE, FALSE);
      IDirect3DDevice9_SetTexture(dx.device, i, NULL);
      dx.bound_textures[i] = NULL;
   }
   IDirect3DDevice9_SetStreamSourceFreq(dx.device, 0, 1);
   dx.bound_vs       = NULL;
   dx.bound_ps       = NULL;
   dx.bound_vertices = NULL;
   dx.bound_ds       = ~0u;
   dx.target_size    = 0;
   dx.view_set       = false;
   dx.draw_set       = false;
}

/* Takes the device, for the rest of the frame when there is one */
static void d3d9_enter(void)
{
   if (dx.held)
      return;
   dx.held = true;
   if (dx.iface->lock_context(dx.iface->handle) || !dx.state_set)
      d3d9_state_reset();
   dx.state_set = true;
}

static void d3d9_leave(void)
{
   if (!dx.held)
      return;
   if (dx.in_scene)
      IDirect3DDevice9_EndScene(dx.device);
   dx.in_scene = false;
   dx.held     = false;
   dx.iface->unlock_context(dx.iface->handle);
}

/* After an upload that came between frames */
static void d3d9_done(void)
{
   if (!dx.in_frame)
      d3d9_leave();
}

/* --- objects --- */

static bool d3d9_vs_make(unsigned slot, const uint32_t *code)
{
   if (SUCCEEDED(IDirect3DDevice9_CreateVertexShader(dx.device, (const DWORD *)code, &dx.vs[slot])))
      return true;
   dx.log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: the driver does not take vertex shader %u.\n", slot);
   return false;
}

/* @from: a table of d3dbc3.h or d3dbc2.h. NULL is a shader there is none of. */
static bool d3d9_ps_make(unsigned slot, const uint32_t *const *from, unsigned count)
{
   unsigned i;

   for (i = 0; i < count; i++)
   {
      if (from[i] && FAILED(IDirect3DDevice9_CreatePixelShader(dx.device, (const DWORD *)from[i], &dx.ps[slot + i])))
      {
         dx.log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: the driver does not take pixel shader %u.\n", slot + i);
         return false;
      }
   }
   return true;
}

#define PS_TABLE(slot, table) d3d9_ps_make(slot, table, sizeof(table) / sizeof((table)[0]))

static bool d3d9_shaders_make(void)
{
   if (dx.level == DEVICE_3)
      return d3d9_vs_make(VS_SCENE, d3dbc3_vs[0]) && d3d9_vs_make(VS_POST, d3dbc3_vs[1])
         && d3d9_vs_make(VS_UI, d3dbc3_vs[2]) && PS_TABLE(PS_SCENE, d3dbc3_scene) && PS_TABLE(PS_FOG, d3dbc3_post)
         && PS_TABLE(PS_TILE, d3dbc3_tile) && PS_TABLE(PS_RESOLVE, d3dbc3_resolve)
         && d3d9_vs_make(VS_MODEL2, d3dbc3_model2[0]) && d3d9_ps_make(PS_MODEL2, &d3dbc3_model2[1], 1)
         && d3d9_vs_make(VS_NAMCO, d3dbc3_namco_vs[0]) && d3d9_vs_make(VS_NAMCO + 1, d3dbc3_namco_vs[1])
         && PS_TABLE(PS_NAMCO, d3dbc3_namco);
   return d3d9_vs_make(VS_SCENE, d3dbc2_vs[dx.level == DEVICE_2X ? 0 : 4]) && d3d9_vs_make(VS_POST, d3dbc2_vs[1])
      && d3d9_vs_make(VS_UI, d3dbc2_vs[2]) && d3d9_vs_make(VS_RESOLVE, d3dbc2_vs[3]) && PS_TABLE(PS_FOG, d3dbc2_post)
      && PS_TABLE(PS_TILE, d3dbc2_tile) && PS_TABLE(PS_RESOLVE, d3dbc2_resolve)
      && d3d9_vs_make(VS_MODEL2, d3dbc2_model2[dx.level == DEVICE_2X ? 0 : 2])
      && d3d9_ps_make(PS_MODEL2, &d3dbc2_model2[dx.level == DEVICE_2X ? 1 : 3], 1)
      && (dx.level == DEVICE_2X ? PS_TABLE(PS_SCENE, d3dbc2_scene)
            : PS_TABLE(PS_LITE, d3dbc2_lite) && PS_TABLE(PS_MORE, d3dbc2_more));
}

static void d3d9_target_free(d3d9_target_t *t)
{
   RELEASE(IDirect3DSurface9, t->surface);
   RELEASE(IDirect3DTexture9, t->texture);
   t->size = 0;
}

static bool d3d9_target_make(d3d9_target_t *t, D3DFORMAT format, uint32_t size)
{
   d3d9_target_free(t);
   if (FAILED(IDirect3DDevice9_CreateTexture(dx.device, RHI_X(size), RHI_Y(size), 1, D3DUSAGE_RENDERTARGET, format,
               D3DPOOL_DEFAULT, &t->texture, NULL))
         || FAILED(IDirect3DTexture9_GetSurfaceLevel(t->texture, 0, &t->surface)))
      return false;
   t->size = size;
   return true;
}

static void d3d9_element(D3DVERTEXELEMENT9 *e, size_t offset, D3DDECLTYPE type, D3DDECLUSAGE usage, unsigned index)
{
   e->Stream     = 0;
   e->Offset     = (WORD)offset;
   e->Type       = (BYTE)type;
   e->Method     = D3DDECLMETHOD_DEFAULT;
   e->Usage      = (BYTE)usage;
   e->UsageIndex = (BYTE)index;
}

static bool d3d9_layouts_make(void)
{
   static const D3DVERTEXELEMENT9 end = D3DDECL_END();
   D3DVERTEXELEMENT9 e[8];
   unsigned i;

   /* a colour is read blue first, the shaders turn it round */
   d3d9_element(&e[0], offsetof(rhi_vertex_t, position), D3DDECLTYPE_FLOAT4, D3DDECLUSAGE_POSITION, 0);
   d3d9_element(&e[1], offsetof(rhi_vertex_t, normal), D3DDECLTYPE_FLOAT3, D3DDECLUSAGE_NORMAL, 0);
   d3d9_element(&e[2], offsetof(rhi_vertex_t, tex_coord), D3DDECLTYPE_FLOAT2, D3DDECLUSAGE_TEXCOORD, 0);
   d3d9_element(&e[3], offsetof(rhi_vertex_t, fixed_shade), D3DDECLTYPE_FLOAT1, D3DDECLUSAGE_TEXCOORD, 1);
   d3d9_element(&e[4], offsetof(rhi_vertex_t, face_normal), D3DDECLTYPE_FLOAT3, D3DDECLUSAGE_TEXCOORD, 2);
   d3d9_element(&e[5], offsetof(rhi_vertex_t, colour), D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_COLOR, 0);
   d3d9_element(&e[6], offsetof(rhi_vertex_t, texture_np), D3DDECLTYPE_FLOAT1, D3DDECLUSAGE_TEXCOORD, 3);
   e[7] = end;
   if (FAILED(IDirect3DDevice9_CreateVertexDeclaration(dx.device, e, &dx.layout[VS_SCENE])))
      return false;
   for (i = VS_MODEL2; i < VS_COUNT; i++)
   {
      dx.layout[i] = dx.layout[VS_SCENE];
      IDirect3DVertexDeclaration9_AddRef(dx.layout[i]);
   }
   d3d9_element(&e[0], 0, D3DDECLTYPE_FLOAT2, D3DDECLUSAGE_POSITION, 0);
   e[1] = end;
   if (FAILED(IDirect3DDevice9_CreateVertexDeclaration(dx.device, e, &dx.layout[VS_POST])))
      return false;
   dx.layout[VS_RESOLVE] = dx.layout[VS_POST];
   IDirect3DVertexDeclaration9_AddRef(dx.layout[VS_RESOLVE]);
   d3d9_element(&e[0], offsetof(rhi_ui_vertex_t, x), D3DDECLTYPE_FLOAT2, D3DDECLUSAGE_POSITION, 0);
   d3d9_element(&e[1], offsetof(rhi_ui_vertex_t, u), D3DDECLTYPE_FLOAT2, D3DDECLUSAGE_TEXCOORD, 0);
   d3d9_element(&e[2], offsetof(rhi_ui_vertex_t, colour), D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_COLOR, 0);
   e[3] = end;
   return SUCCEEDED(IDirect3DDevice9_CreateVertexDeclaration(dx.device, e, &dx.layout[VS_UI]));
}

static bool d3d9_vertices_make(IDirect3DVertexBuffer9 **out, unsigned size, bool dynamic)
{
   return SUCCEEDED(IDirect3DDevice9_CreateVertexBuffer(dx.device, size,
            D3DUSAGE_WRITEONLY | (dynamic ? D3DUSAGE_DYNAMIC : 0), 0, D3DPOOL_DEFAULT, out, NULL));
}

/* --- binding --- */

static void d3d9_state(D3DRENDERSTATETYPE state, DWORD value)
{
   IDirect3DDevice9_SetRenderState(dx.device, state, value);
}

static void d3d9_vertices(IDirect3DVertexBuffer9 *buffer, unsigned stride)
{
   if (dx.bound_vertices == buffer)
      return;
   dx.bound_vertices = buffer;
   IDirect3DDevice9_SetStreamSource(dx.device, 0, buffer, 0, stride);
}

static void d3d9_shaders(unsigned vs, unsigned ps)
{
   if (dx.bound_vs != dx.vs[vs])
   {
      dx.bound_vs = dx.vs[vs];
      IDirect3DDevice9_SetVertexShader(dx.device, dx.bound_vs);
      IDirect3DDevice9_SetVertexDeclaration(dx.device, dx.layout[vs]);
   }
   if (dx.bound_ps != dx.ps[ps])
   {
      dx.bound_ps = dx.ps[ps];
      IDirect3DDevice9_SetPixelShader(dx.device, dx.bound_ps);
   }
   if (!dx.in_scene)
      dx.in_scene = SUCCEEDED(IDirect3DDevice9_BeginScene(dx.device));
}

/* The top stencil bit is the line of sight's: whether the polygon drawn last is
 * to be ignored. The others count the decals on a pixel: only the first one is
 * drawn. */
static void d3d9_depth_state(bool enabled, bool layered, bool no_los)
{
   uint32_t key = (enabled ? 1u : 0) | (layered ? 2u : 0) | (no_los ? 4u : 0);
   uint32_t old = dx.bound_ds;

   if (key == old)
      return;
   dx.bound_ds = key;
   if (old == ~0u || ((key ^ old) & 1u))
   {
      d3d9_state(D3DRS_ZENABLE, enabled ? D3DZB_TRUE : D3DZB_FALSE);
      d3d9_state(D3DRS_ZWRITEENABLE, enabled);
      d3d9_state(D3DRS_STENCILENABLE, enabled);
   }
   if (!enabled)
   {
      dx.bound_ds = 0;
      return;
   }
   d3d9_state(D3DRS_ZFUNC, D3DCMP_GREATEREQUAL);
   d3d9_state(D3DRS_STENCILMASK, layered ? 0x7F : 0x80);
   d3d9_state(D3DRS_STENCILWRITEMASK, layered ? 0x7F : 0x80);
   d3d9_state(D3DRS_STENCILFUNC, layered ? D3DCMP_EQUAL : D3DCMP_ALWAYS);
   d3d9_state(D3DRS_STENCILPASS, layered ? D3DSTENCILOP_INCRSAT : D3DSTENCILOP_REPLACE);
   d3d9_state(D3DRS_STENCILREF, no_los && !layered ? 0x80 : 0);
}

static void d3d9_blend(unsigned mode)
{
   d3d9_state(D3DRS_ALPHABLENDENABLE, mode != BLEND_NONE);
   if (mode == BLEND_NONE)
      return;
   d3d9_state(D3DRS_SRCBLEND, mode == BLEND_ALPHA ? D3DBLEND_SRCALPHA : D3DBLEND_ONE);
   d3d9_state(D3DRS_DESTBLEND, mode == BLEND_ADD ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA);
}

static void d3d9_scissor(int x, int y, int width, int height)
{
   RECT r;

   r.left   = x > 0 ? x : 0;
   r.top    = y > 0 ? y : 0;
   r.right  = x + width;
   r.bottom = y + height;
   if (r.right > (LONG)RHI_X(dx.target_size))
      r.right = (LONG)RHI_X(dx.target_size);
   if (r.bottom > (LONG)RHI_Y(dx.target_size))
      r.bottom = (LONG)RHI_Y(dx.target_size);
   if (r.right <= r.left || r.bottom <= r.top)
      r.left = r.top = r.right = r.bottom = 0;
   IDirect3DDevice9_SetScissorRect(dx.device, &r);
}

/* to_viewport()'s constants: from clip space to where @rect is in the target,
 * and half a pixel to the left and up. @up: rows count from clip space's -1 on. */
static void d3d9_viewport(float *to, const rhi_rect_t *rect, bool up)
{
   float width  = (float)RHI_X(dx.target_size);
   float height = (float)RHI_Y(dx.target_size);

   to[0] = (float)rect->width / width;
   to[1] = (float)rect->height / height * (up ? -1.0f : 1.0f);
   to[2] = (float)(rect->width + 2 * rect->x - 1) / width - 1.0f;
   to[3] = 1.0f - (float)(rect->height + 2 * rect->y - 1) / height;
}

static void d3d9_texture(unsigned slot, IDirect3DTexture9 *texture, bool linear, bool wrap)
{
   DWORD filter  = linear ? D3DTEXF_LINEAR : D3DTEXF_POINT;
   DWORD address = wrap ? D3DTADDRESS_WRAP : D3DTADDRESS_CLAMP;

   if (dx.bound_textures[slot] != (IDirect3DBaseTexture9 *)texture)
   {
      dx.bound_textures[slot] = (IDirect3DBaseTexture9 *)texture;
      IDirect3DDevice9_SetTexture(dx.device, slot, (IDirect3DBaseTexture9 *)texture);
   }
   if (!texture)
      return;
   IDirect3DDevice9_SetSamplerState(dx.device, slot, D3DSAMP_MINFILTER, filter);
   IDirect3DDevice9_SetSamplerState(dx.device, slot, D3DSAMP_MAGFILTER, filter);
   IDirect3DDevice9_SetSamplerState(dx.device, slot, D3DSAMP_ADDRESSU, address);
   IDirect3DDevice9_SetSamplerState(dx.device, slot, D3DSAMP_ADDRESSV, address);
}

/* A target is not to be read while it is drawn to */
static void d3d9_textures_none(void)
{
   unsigned i;

   for (i = 0; i < MAX_TEXTURES; i++)
      d3d9_texture(i, NULL, false, false);
}

/* Binds the targets, all of one size, and sets the scissor to their whole */
static void d3d9_targets(d3d9_target_t **targets, unsigned count, IDirect3DSurface9 *depth)
{
   unsigned i;

   d3d9_textures_none();
   for (i = count; i < dx.max_targets; i++)
      IDirect3DDevice9_SetRenderTarget(dx.device, i, NULL);
   IDirect3DDevice9_SetDepthStencilSurface(dx.device, NULL);
   for (i = 0; i < count; i++)
      IDirect3DDevice9_SetRenderTarget(dx.device, i, targets[i]->surface);
   if (depth)
      IDirect3DDevice9_SetDepthStencilSurface(dx.device, depth);
   dx.target_size = targets[0]->size;
   dx.view_set    = false;
   d3d9_scissor(0, 0, (int)RHI_X(dx.target_size), (int)RHI_Y(dx.target_size));
}

static void d3d9_clear(const float *c)
{
   D3DCOLOR colour = D3DCOLOR_COLORVALUE(c[0], c[1], c[2], c[3]);

   IDirect3DDevice9_Clear(dx.device, 0, NULL, D3DCLEAR_TARGET, colour, 1.0f, 0);
}

static void d3d9_main_open(void)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   d3d9_target_t *t            = dx.config.resolve ? &dx.main : &dx.outputs[dx.output];

   d3d9_enter();
   d3d9_targets(&t, 1, NULL);
   if (!dx.main_begun)
      d3d9_clear(black);
   dx.main_begun = true;
   if (!dx.config.resolve)
      dx.output_begun = true;
}

static void d3d9_post_init(rhi_post_t *post)
{
   memset(post, 0, sizeof(*post));
   post->rect[0] = -1.0f;       /* clip space y is up: the first row is at 1 */
   post->rect[1] = 1.0f;
   post->rect[2] = 1.0f;
   post->rect[3] = -1.0f;
   post->uv[2]   = 1.0f;
   post->uv[3]   = 1.0f;
}

/* The pixels of a rectangle over all of @viewport. @uv: what the corners have as
 * coordinates. @columns: the resolve's, or NULL. */
static void d3d9_quad(unsigned ps, const float *rect, const float *uv, const float *columns, const rhi_rect_t *viewport)
{
   float vs[4][4];

   d3d9_shaders(columns ? VS_RESOLVE : VS_POST, ps);
   d3d9_viewport(vs[0], viewport, false);
   memcpy(vs[1], rect, sizeof(vs[1]));
   memcpy(vs[2], uv, sizeof(vs[2]));
   if (columns)
      memcpy(vs[3], columns, sizeof(vs[3]));
   IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 8, vs[0], columns ? 4 : 3);
   dx.view_set = false;
   d3d9_vertices(dx.corners, 2 * sizeof(float));
   IDirect3DDevice9_DrawPrimitive(dx.device, D3DPT_TRIANGLESTRIP, 0, 2);
}

/* @source: the size of what the shader reads by the pixel. @uv and @columns: see
 * d3d9_quad; without @uv it is post's. */
static void d3d9_post(unsigned ps, unsigned blend, const rhi_post_t *post, const float *uv, const float *columns,
      const rhi_rect_t *viewport, uint32_t source)
{
   float c[5][4];

   d3d9_depth_state(false, false, false);
   d3d9_blend(blend);
   memcpy(c[0], post->uv, sizeof(c[0]));
   memcpy(c[1], post->a, sizeof(c[1]));
   memcpy(c[2], post->b, sizeof(c[2]));
   memcpy(c[3], post->c, sizeof(c[3]));
   c[4][0] = source ? 1.0f / (float)RHI_X(source) : 1.0f;
   c[4][1] = source ? 1.0f / (float)RHI_Y(source) : 1.0f;
   c[4][2] = 0.0f;
   c[4][3] = 0.0f;
   IDirect3DDevice9_SetPixelShaderConstantF(dx.device, 1, c[0], 5);
   d3d9_quad(ps, post->rect, uv ? uv : post->uv, columns, viewport);
}

static void d3d9_whole(rhi_rect_t *rect, uint32_t size)
{
   rect->x      = 0;
   rect->y      = 0;
   rect->width  = (int)RHI_X(size);
   rect->height = (int)RHI_Y(size);
}

/* --- uploads --- */

/* Shader model 2's formats of the same sixteen bits */
static void d3d9_texels_convert(uint16_t *to, const uint16_t *from, unsigned count, unsigned format)
{
   unsigned i;

   if (format == BANK_NIBBLES)
   {
      for (i = 0; i < count; i++)
         to[i] = (uint16_t)((from[i] >> 4) | (from[i] << 12));
   }
   else if (format == BANK_COLOURS)
   {
      for (i = 0; i < count; i++)
         to[i] = from[i] ^ 0x8000;
   }
   else
   {
      for (i = 0; i < count; i++)
         to[i] = (from[i] & 0x8000) ? 0 : (from[i] | 0x8000);
   }
}

/* Hands @width x @height texels of a Model 2 texture on to the device */
static void d3d9_model2_update(unsigned which, unsigned x, unsigned y, unsigned width, unsigned height)
{
   IDirect3DSurface9 *from = NULL, *to = NULL;
   POINT point;
   RECT rect;

   rect.left   = point.x = (LONG)x;
   rect.top    = point.y = (LONG)y;
   rect.right  = (LONG)(x + width);
   rect.bottom = (LONG)(y + height);
   if (SUCCEEDED(IDirect3DTexture9_GetSurfaceLevel(dx.model2_staging[which], 0, &from))
         && SUCCEEDED(IDirect3DTexture9_GetSurfaceLevel(dx.model2[which], 0, &to)))
      IDirect3DDevice9_UpdateSurface(dx.device, from, &rect, to, &point);
   RELEASE(IDirect3DSurface9, from);
   RELEASE(IDirect3DSurface9, to);
}

/* A sheet of textures. A row of it has eight lines of 1024 texels: the left half of the
 * sheet, then the right one. No texture begins in the memory after these. */
static void d3d9_model2_sheet(unsigned sheet, unsigned y, unsigned height, const uint16_t *texels)
{
   while (height && y < 256)
   {
      const unsigned half = y >> 7;
      const unsigned rows = height < 128 - (y & 127) ? height : 128 - (y & 127);
      const unsigned line = sheet * 1024 + (y & 127) * 8;
      D3DLOCKED_RECT map;
      RECT rect;
      unsigned i, x;

      rect.left   = (LONG)(half * 1024);
      rect.top    = (LONG)line;
      rect.right  = rect.left + 1024;
      rect.bottom = (LONG)(line + rows * 8);
      if (FAILED(IDirect3DTexture9_LockRect(dx.model2_staging[MODEL2_SHEETS], 0, &map, &rect, 0)))
         return;
      for (i = 0; i < rows * 4; i++)
      {
         const uint16_t *from = texels + i * 512;
         uint16_t *even       = (uint16_t *)((uint8_t *)map.pBits + (size_t)(i * 2) * map.Pitch);
         uint16_t *odd        = (uint16_t *)((uint8_t *)map.pBits + (size_t)(i * 2 + 1) * map.Pitch);

         for (x = 0; x < 512; x++)
         {
            const uint16_t four = from[x];

            even[x * 2]     = dx.model2_texel[four >> 12];
            even[x * 2 + 1] = dx.model2_texel[(four >> 8) & 15];
            odd[x * 2]      = dx.model2_texel[(four >> 4) & 15];
            odd[x * 2 + 1]  = dx.model2_texel[four & 15];
         }
      }
      IDirect3DTexture9_UnlockRect(dx.model2_staging[MODEL2_SHEETS], 0);
      d3d9_model2_update(MODEL2_SHEETS, half * 1024, line, 1024, rows * 8);
      texels += (size_t)rows * RHI_BANK_WIDTH;
      y      += rows;
      height -= rows;
   }
}

/* A table with @width texels of @size bytes to a line */
static void d3d9_model2_table(unsigned which, unsigned width, unsigned size, unsigned first, unsigned lines, const void *from)
{
   D3DLOCKED_RECT map;
   RECT rect;
   unsigned i;

   rect.left   = 0;
   rect.top    = (LONG)first;
   rect.right  = (LONG)width;
   rect.bottom = (LONG)(first + lines);
   if (FAILED(IDirect3DTexture9_LockRect(dx.model2_staging[which], 0, &map, &rect, 0)))
      return;
   for (i = 0; i < lines; i++)
      memcpy((uint8_t *)map.pBits + (size_t)i * map.Pitch, (const uint8_t *)from + (size_t)i * width * size, width * size);
   IDirect3DTexture9_UnlockRect(dx.model2_staging[which], 0);
   d3d9_model2_update(which, 0, first, width, lines);
}

/* Whole rows, where shaders/glsl/model2_frag.inc has them. The logarithms are none of ours. */
static void d3d9_model2_upload(unsigned page, unsigned y, unsigned height, const uint16_t *texels)
{
   if (y < 512)
      d3d9_model2_sheet(page, y, height, texels);
   else if (y < 520)
      d3d9_model2_table(MODEL2_LUMAS, 128, 1, (y - 512) * 32, height * 32, texels);
   else if (y < 584)
      d3d9_model2_table(MODEL2_COLOUR, 64, 4, (y - 520) * 16, height * 16, texels);
}

/* Whole rows, as they are */
static void d3d9_namco_upload(unsigned page, unsigned y, unsigned height, const uint16_t *texels)
{
   const size_t size            = RHI_BANK_WIDTH * sizeof(*texels);
   IDirect3DTexture9 *staging   = dx.namco_staging[page ? 1 : 0];
   IDirect3DTexture9 *texture   = dx.namco[MIN(page, NAMCO_TEXELS)];
   IDirect3DSurface9 *from      = NULL;
   IDirect3DSurface9 *to        = NULL;
   D3DLOCKED_RECT map;
   POINT point;
   RECT rect;
   unsigned i;

   if (!staging || !texture || (page && height > NAMCO_ROWS))
      return;
   rect.left   = 0;
   rect.right  = page ? RHI_BANK_WIDTH : RHI_BANK_WIDTH / 2;
   rect.top    = page ? 0 : (LONG)y;
   rect.bottom = rect.top + (LONG)height;
   point.x     = page >= 2 ? (LONG)((page - 2) >> 2) * RHI_BANK_WIDTH : 0;
   point.y     = (LONG)(y + (page >= 2 ? ((page - 2) & 3) * RHI_BANK_HEIGHT : 0));
   if (FAILED(IDirect3DTexture9_LockRect(staging, 0, &map, &rect, 0)))
      return;
   for (i = 0; i < height; i++)
      memcpy((uint8_t *)map.pBits + (size_t)i * map.Pitch, (const uint8_t *)texels + i * size, size);
   IDirect3DTexture9_UnlockRect(staging, 0);
   if (SUCCEEDED(IDirect3DTexture9_GetSurfaceLevel(staging, 0, &from))
         && SUCCEEDED(IDirect3DTexture9_GetSurfaceLevel(texture, 0, &to)))
      IDirect3DDevice9_UpdateSurface(dx.device, from, &rect, to, &point);
   RELEASE(IDirect3DSurface9, from);
   RELEASE(IDirect3DSurface9, to);
}

static void d3d9_bank_upload(unsigned page, unsigned level, unsigned x, unsigned y,
      unsigned width, unsigned height, const uint16_t *texels)
{
   D3DLOCKED_RECT map;
   POINT point;
   RECT rect;
   unsigned row, format;

   if (dx.config.namco22)
   {
      d3d9_enter();
      d3d9_namco_upload(page, y, height, texels);
      d3d9_done();
      return;
   }
   if (dx.config.model2)
   {
      d3d9_enter();
      d3d9_model2_upload(page, y, height, texels);
      d3d9_done();
      return;
   }
   if (dx.level == DEVICE_2)
   {
      /* once more below the page, for what goes on there from its last row */
      const unsigned below = (unsigned)RHI_BANK_HEIGHT >> level;
      const unsigned half  = (unsigned)(RHI_BANK_WIDTH / 2) >> level;

      if (y < below && x < half)
         d3d9_bank_upload(page, level, x, y + below, x + width > half ? half - x : width, height, texels);
   }
   if (dx.level != DEVICE_3)
   {
      /* where the level is, see d3d9.hlsl */
      x    += ATLAS_SIZE - (ATLAS_SIZE >> level);
      y    += ATLAS_SIZE - (ATLAS_SIZE >> level);
      level = 0;
   }
   rect.left   = (LONG)x;
   rect.top    = (LONG)y;
   rect.right  = (LONG)(x + width);
   rect.bottom = (LONG)(y + height);
   point.x     = (LONG)x;
   point.y     = (LONG)y;
   d3d9_enter();
   for (format = 0; format < BANK_COUNT && dx.bank[page][format]; format++)
   {
      IDirect3DSurface9 *from = NULL, *to = NULL;

      if (SUCCEEDED(IDirect3DTexture9_GetSurfaceLevel(dx.bank_staging[page][format], level, &from))
            && SUCCEEDED(IDirect3DTexture9_GetSurfaceLevel(dx.bank[page][format], level, &to))
            && SUCCEEDED(IDirect3DSurface9_LockRect(from, &map, &rect, 0)))
      {
         for (row = 0; row < height; row++)
         {
            uint8_t *line        = (uint8_t *)map.pBits + (size_t)row * map.Pitch;
            const uint16_t *read = texels + (size_t)row * RHI_BANK_WIDTH;

            if (dx.level == DEVICE_3)
               memcpy(line, read, width * 2);
            else
               d3d9_texels_convert((uint16_t *)line, read, width, format);
         }
         IDirect3DSurface9_UnlockRect(from);
         IDirect3DDevice9_UpdateSurface(dx.device, from, &rect, to, &point);
      }
      RELEASE(IDirect3DSurface9, from);
      RELEASE(IDirect3DSurface9, to);
   }
   d3d9_done();
}

/* Red and blue change places: the shaders put them back */
static bool d3d9_texels(IDirect3DTexture9 *texture, unsigned width, unsigned height, const uint32_t *texels, unsigned pitch)
{
   D3DLOCKED_RECT map;
   unsigned row;

   if (FAILED(IDirect3DTexture9_LockRect(texture, 0, &map, NULL, D3DLOCK_DISCARD)))
      return false;
   for (row = 0; row < height; row++)
      memcpy((uint8_t *)map.pBits + (size_t)row * map.Pitch, texels + (size_t)row * pitch, width * 4);
   IDirect3DTexture9_UnlockRect(texture, 0);
   return true;
}

static bool d3d9_tile_upload(unsigned layer, const uint32_t *texels, unsigned first, unsigned count)
{
   bool done;

   /* All of them: a lock that keeps the others waits for the GPU */
   (void)first;
   (void)count;
   d3d9_enter();
   done = d3d9_texels(dx.tiles[layer], RHI_TILE_WIDTH, RHI_TILE_HEIGHT, texels, RHI_TILE_PITCH);
   d3d9_done();
   return done;
}

static bool d3d9_texture_make(IDirect3DTexture9 **out, unsigned width, unsigned height)
{
   return SUCCEEDED(IDirect3DDevice9_CreateTexture(dx.device, width, height, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8,
            D3DPOOL_DEFAULT, out, NULL));
}

static void d3d9_ui_texture(unsigned slot, unsigned width, unsigned height, const uint32_t *texels)
{
   if (!width || !height || width > 4096 || height > 4096)
      return;
   d3d9_enter();
   d3d9_textures_none();
   RELEASE(IDirect3DTexture9, dx.ui[slot]);
   if (d3d9_texture_make(&dx.ui[slot], width, height))
      d3d9_texels(dx.ui[slot], width, height, texels, width);
   d3d9_done();
}

static void d3d9_rom_upload(unsigned first, unsigned count, const void *vertices)
{
   void *to = NULL;

   if (!count)
      return;
   d3d9_enter();
   if (SUCCEEDED(IDirect3DVertexBuffer9_Lock(dx.vertices[0], first * (UINT)sizeof(rhi_vertex_t),
               count * (UINT)sizeof(rhi_vertex_t), &to, 0)))
   {
      memcpy(to, vertices, count * sizeof(rhi_vertex_t));
      IDirect3DVertexBuffer9_Unlock(dx.vertices[0]);
   }
   d3d9_done();
}

static void *d3d9_ram_map(void)
{
   void *to = NULL;

   d3d9_enter();
   if (FAILED(IDirect3DVertexBuffer9_Lock(dx.vertices[1], 0, RHI_RAM_VERTS * (UINT)sizeof(rhi_vertex_t), &to,
               D3DLOCK_DISCARD)))
      return NULL;
   return to;
}

static void d3d9_ram_unmap(unsigned count)
{
   (void)count;
   IDirect3DVertexBuffer9_Unlock(dx.vertices[1]);
}

/* --- the frame --- */

static bool d3d9_frame_begin(void)
{
   dx.iface->wait_sync_index(dx.iface->handle);
   dx.output = dx.iface->get_sync_index(dx.iface->handle);
   if (dx.output >= MAX_OUTPUTS)
      return false;
   if (dx.outputs[dx.output].size != dx.config.output_size)
   {
      bool ok;

      d3d9_enter();
      dx.target_size = 0;
      ok = d3d9_target_make(&dx.outputs[dx.output], D3DFMT_X8R8G8B8, dx.config.output_size);
      if (!ok)
      {
         d3d9_leave();
         return false;
      }
   }
   dx.in_frame       = true;
   dx.main_begun     = false;
   dx.output_begun   = false;
   dx.ui_vertex_used = 0;
   dx.ui_index_used  = 0;
   if (dx.los_frames)
      dx.los_frames--;
   return true;
}

static void d3d9_frame_end(void)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   d3d9_target_t *t            = &dx.outputs[dx.output];

   if (!dx.in_frame)
      return;
   d3d9_enter();
   if (!dx.output_begun)
   {
      d3d9_targets(&t, 1, NULL);
      d3d9_clear(black);
   }
   d3d9_textures_none();
   dx.iface->set_texture(dx.iface->handle, t->texture);
   dx.in_frame = false;
   d3d9_leave();
}

static void d3d9_main_clear(const float *colour)
{
   d3d9_main_open();
   d3d9_clear(colour);
}

static void d3d9_tile_draw(unsigned layer, const rhi_rect_t *viewport)
{
   rhi_post_t post;

   if (viewport->width <= 0 || viewport->height <= 0)
      return;
   d3d9_main_open();
   d3d9_post_init(&post);
   post.a[0] = RHI_TILE_WIDTH;
   post.a[1] = RHI_TILE_HEIGHT;
   post.a[2] = 1.0f / RHI_TILE_WIDTH;
   post.a[3] = 1.0f / RHI_TILE_HEIGHT;
   d3d9_texture(0, dx.tiles[layer], dx.config.tile_filter != 0, false);
   d3d9_post(PS_TILE + (unsigned)dx.config.tile_filter, BLEND_ALPHA, &post, NULL, NULL, viewport, 0);
}

static void d3d9_scene_begin(void)
{
   static const float none[4] = { 0.0f, 0.0f, 0.0f, 128.0f / 255.0f };   /* nothing there, and not translucent */
   d3d9_target_t *target      = &dx.colour;

   d3d9_enter();
   d3d9_targets(&target, 1, NULL);
   d3d9_clear(none);
}

static void d3d9_scene_fog(const rhi_post_t *fog, const rhi_rect_t *viewport)
{
   rhi_post_t p = *fog;
   unsigned i;

   if (viewport->width <= 0 || viewport->height <= 0)
      return;
   p.b[2] = p.b[2] != 0.0f ? 1.0f / p.b[2] : 1e9f;
   p.b[3] = p.b[3] != 0.0f ? 1.0f / p.b[3] : 1e9f;
   /* the rows of the scene are in the order the viewport counts them */
   d3d9_scissor(viewport->x, viewport->y, viewport->width, viewport->height);
   if (dx.level != DEVICE_3)
   {
      /* where the corners are in the spotlight's ellipse */
      float uv[4];

      for (i = 0; i < 2; i++)
      {
         float x = (float)viewport->x + (p.rect[i * 2] + 1.0f) * 0.5f * (float)viewport->width;
         float y = (float)viewport->y + (1.0f - p.rect[i * 2 + 1]) * 0.5f * (float)viewport->height;

         uv[i * 2]     = (x - p.b[0]) * p.b[2];
         uv[i * 2 + 1] = (y - p.b[1]) * p.b[3];
      }
      d3d9_post(PS_FOG, BLEND_NONE, &p, uv, NULL, viewport, 0);
      return;
   }
   d3d9_post(PS_FOG, BLEND_NONE, &p, NULL, NULL, viewport, 0);
}

static void d3d9_scene_pass(void)
{
   static const float none[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   d3d9_target_t *targets[2];
   unsigned count = 1;

   targets[0] = &dx.colour;
   if (dx.level != DEVICE_3)
   {
      dx.los_drawn       = dx.los_frames != 0;
      dx.seen_draws      = 0;
      dx.seen_view_count = 0;
   }
   else
   {
      dx.los_drawn = dx.los_frames && dx.distance.surface;
      if (dx.los_drawn)
      {
         targets[1] = &dx.distance;
         d3d9_targets(&targets[1], 1, NULL);
         d3d9_clear(none);
         count = 2;
      }
   }
   d3d9_targets(targets, count, dx.depth);
   IDirect3DDevice9_Clear(dx.device, 0, NULL, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 0.0f, 0);
   d3d9_blend(BLEND_NONE);
}

/* Where a vertex is in the spotlight's ellipse, from its place in the target's
 * clip space. That times clip space w is linear. */
static void d3d9_view_sm2(void)
{
   const float *ellipse = dx.ps_view[2];
   float width          = (float)RHI_X(dx.target_size);
   float height         = (float)RHI_Y(dx.target_size);

   dx.vs_spot[0] = width * 0.5f * ellipse[2];
   dx.vs_spot[1] = height * -0.5f * ellipse[3];
   dx.vs_spot[2] = (width * 0.5f + 0.5f - ellipse[0]) * ellipse[2];
   dx.vs_spot[3] = (height * 0.5f + 0.5f - ellipse[1]) * ellipse[3];
   if (dx.los_drawn && dx.seen_view_count < SEEN_VIEWS)
   {
      d3d9_seen_view_t *seen = &dx.seen_views[dx.seen_view_count++];

      memcpy(seen->projection, dx.vs_view, sizeof(seen->projection));
      memcpy(seen->viewport, dx.vs_view[8], sizeof(seen->viewport));
   }
}

static void d3d9_scene_view(const rhi_view_t *view, const rhi_rect_t *viewport)
{
   const float *p = view->projection;
   unsigned i;

   for (i = 0; i < 4; i++)
   {
      dx.vs_view[i][0] = p[i];
      dx.vs_view[i][1] = p[4 + i];
      dx.vs_view[i][2] = p[8 + i];
      dx.vs_view[i][3] = p[12 + i];
   }
   dx.vs_view[7][3] = -view->fog_params[3];
   if (viewport->width > 0 && viewport->height > 0)
   {
      dx.view_rect = *viewport;
      d3d9_viewport(dx.vs_view[8], viewport, true);
   }
   dx.view = *view;
   rhi_float_view(dx.ps_view, view);
   dx.view_set = false;
   if (dx.level != DEVICE_3)
      d3d9_view_sm2();
}

static void d3d9_draw_constants(const rhi_draw_t *draw)
{
   float c[RHI_FLOAT_DRAW][4];

   rhi_float_draw(c, draw, &dx.view);
   if (dx.level != DEVICE_3)
   {
      /* nibbles come as 0 to 1 */
      float *row = c[8];
      unsigned i;

      for (i = 0; i < 16; i++)
         row[i] *= 15.0f;
   }
   if (dx.draw_set && !memcmp(c, dx.ps_draw, sizeof(c)))
      return;
   memcpy(dx.ps_draw, c, sizeof(c));
   IDirect3DDevice9_SetPixelShaderConstantF(dx.device, PS_DRAW, c[0], RHI_FLOAT_DRAW);
   dx.draw_set = true;
}

/* The vertices a draw needs, bound. Returns where it starts. */
static unsigned d3d9_scene_vertices(unsigned ram, unsigned first, unsigned count)
{
   if (first + count - 1 > dx.max_vertex)
   {
      /* more than the device counts to: the buffer starts later instead */
      IDirect3DDevice9_SetStreamSource(dx.device, 0, dx.vertices[ram], first * (UINT)sizeof(rhi_vertex_t),
            sizeof(rhi_vertex_t));
      dx.bound_vertices = NULL;
      return 0;
   }
   d3d9_vertices(dx.vertices[ram], sizeof(rhi_vertex_t));
   return first;
}

static void d3d9_scene_banks(unsigned page, unsigned format)
{
   if (dx.bound_textures[0] == (IDirect3DBaseTexture9 *)dx.bank[page][format])
      return;
   d3d9_texture(0, dx.bank[page][format], dx.level == DEVICE_2, true);
   d3d9_texture(1, dx.bank[1 - page][format], dx.level == DEVICE_2, true);
}

/* d3d9_lite.hlsl's constants. @c is rhi_float_draw's. Returns the KIND. */
static unsigned d3d9_lite_constants(const rhi_draw_t *draw, float (*c)[4], float depth)
{
   float (*view)[4] = dx.ps_view;
   float (*vs)[4]   = dx.lite_vs;
   float (*ps)[4]   = dx.lite_ps;
   uint32_t bits    = draw->bits[0];
   unsigned format  = (bits >> RHI_FORMAT_SHIFT) & 15u;
   bool test        = (bits & (RHI_BIT_TEXTURED | RHI_BIT_ALPHA_TEST)) == (RHI_BIT_TEXTURED | RHI_BIT_ALPHA_TEST);
   bool alpha       = (bits & (RHI_BIT_TEXTURED | RHI_BIT_TEXTURE_ALPHA)) == (RHI_BIT_TEXTURED | RHI_BIT_TEXTURE_ALPHA);
   float specular   = c[0][1] * view[6][3];
   float invert     = c[3][2] > 0.0f ? -1.0f : 1.0f;
   unsigned kind    = LITE_PLAIN;
   unsigned i;

   memset(vs, 0, sizeof(dx.lite_vs));
   memset(ps, 0, sizeof(dx.lite_ps));
   memcpy(vs[1], view[6], 3 * sizeof(float));
   vs[1][3] = c[1][0];
   vs[2][0] = view[0][3];
   vs[2][1] = view[1][0];
   vs[2][2] = c[2][0];
   vs[2][3] = c[2][1];
   memcpy(vs[3], dx.vs_spot, sizeof(vs[3]));
   vs[4][0] = view[3][0] < 1e9f ? view[3][0] : 1e9f;
   vs[4][1] = view[3][2];
   vs[4][2] = (vs[4][0] + view[3][1]) * view[3][2] - 1.0f;
   vs[4][3] = 2.0f * specular;
   /* o_kill, and what of the alpha is added to it */
   vs[5][1] = 1.0f;
   vs[5][2] = -0.999f;          /* and 1 on a translucent pixel's half of the checkerboard */
   ps[5][2] = 1.0f;
   vs[5][3] = -1.0f / 32.0f;
   ps[5][3] = 1.0f;
   vs[6][0] = depth;
   vs[6][1] = depth * depth;

   for (i = 0; i < 3; i++)
   {
      ps[0][i] = view[0][i] * view[1][2];
      ps[1][i] = view[5][i] * view[0][i] * view[1][1];
      ps[3][i] = view[4][i] * view[3][3];
   }
   ps[0][3] = c[0][0];
   ps[2][0] = view[6][3];
   ps[2][1] = view[7][0];
   ps[2][2] = view[7][2];
   /* translucent polygons are always clamped */
   ps[2][3] = view[4][3] <= 0.0f && draw->params[1] >= 0.999f && !alpha ? -1.0f : 0.0f;
   ps[4][0] = -view[6][2] * specular;
   ps[4][1] = c[1][3];
   ps[4][2] = specular * c[2][2] > 0.0f ? (float)(log(specular * c[2][2]) / log(2.0)) : -1000.0f;
   ps[18][0] = invert;
   ps[18][1] = invert < 0.0f ? 1.0f : 0.0f;
   ps[18][2] = 1.0f;
   if (c[12][2] > 0.0f)
   {
      /* what passes the test is opaque */
      ps[18][2] = 4096.0f;
      ps[18][3] = 1.0f - 4096.0f * c[12][2];
   }
   if (!(bits & RHI_BIT_TEXTURED))
      return kind;

   for (i = 0; i < 2; i++)
   {
      /* a mirrored coordinate is a triangle wave */
      bool mirrored = c[5][2 + i] > 0.0f;
      float size    = c[4][2 + i] / ATLAS_SIZE;
      /* a node's texture offset may take the position round the page */
      float first   = (float)(i ? (draw->bits[1] >> 16) & (RHI_BANK_HEIGHT - 1) : draw->bits[1] & (RHI_BANK_WIDTH - 1));
      float centre  = (first + 0.5f * c[4][2 + i]) / ATLAS_SIZE - 1.0f;

      vs[0][i]     = mirrored ? 0.5f : 1.0f;
      vs[0][2 + i] = mirrored ? 0.5f : 0.0f;
      ps[7][i]     = mirrored ? 2.0f : 1.0f;
      ps[8][i]     = mirrored ? -1.0f : 0.0f;
      ps[9][i]     = 0.5f / c[4][2 + i];
      ps[10][i]    = size;
      ps[11][i]    = centre;
      ps[12][i]    = 0.5f * size;
      ps[13][i]    = 0.5f * centre;
      vs[7][i]     = c[6][2 + i];
      ps[15][i]    = (c[6][i] + 0.5f) / ATLAS_SIZE;
   }
   ps[14][0] = c[3][3];
   ps[14][1] = -c[7][0];
   if (format == 0 || format == 7)
      kind = !test && !alpha ? LITE_COLOURS : test && format == 0 ? LITE_CUT_OUT : LITE_COLOURS_ALPHA;
   else
   {
      kind = !test && !alpha ? LITE_LUMINANCE : c[12][0] > 0.0f ? LITE_WHITE : LITE_LUMINANCE_ALPHA;
      for (i = 0; i < 4; i++)
      {
         ps[LITE_PS_ROW][i]     = c[8][i] * 15.0f * (kind == LITE_WHITE ? 1.0f : invert);
         ps[LITE_PS_ROW + 1][i] = c[11][i] * 15.0f;
      }
   }
   return kind;
}

/* Adds to what the last draw has left visible: DEVICE_2 */
static void d3d9_more(unsigned more, bool alpha, unsigned first, unsigned count)
{
   d3d9_shaders(VS_SCENE, PS_MORE + more);
   d3d9_state(D3DRS_ZFUNC, D3DCMP_EQUAL);
   d3d9_state(D3DRS_ZWRITEENABLE, FALSE);
   d3d9_state(D3DRS_STENCILENABLE, FALSE);
   dx.bound_ds = ~0u;
   d3d9_blend(BLEND_ADD);
   if (alpha)
   {
      d3d9_state(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
      d3d9_state(D3DRS_BLENDOPALPHA, D3DBLENDOP_MAX);
      d3d9_state(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
      d3d9_state(D3DRS_DESTBLENDALPHA, D3DBLEND_ONE);
   }
   else
      d3d9_state(D3DRS_COLORWRITEENABLE, 0x7);
   IDirect3DDevice9_DrawPrimitive(dx.device, D3DPT_TRIANGLELIST, first, count / 3);
   if (alpha)
      d3d9_state(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
   else
      d3d9_state(D3DRS_COLORWRITEENABLE, 0xF);
   d3d9_blend(BLEND_NONE);
}

static bool d3d9_any(const float *c)
{
   return c[0] != 0.0f || c[1] != 0.0f || c[2] != 0.0f;
}

static void d3d9_draw_lite(const rhi_draw_t *draw, unsigned ram, unsigned first, unsigned count, float depth)
{
   static const uint8_t spot_kind[7] =
   {
      LITE_PLAIN, LITE_COLOURS, LITE_CUT_OUT, LITE_LUMINANCE, LITE_LUMINANCE, LITE_COLOURS, LITE_LUMINANCE
   };
   float c[RHI_FLOAT_DRAW][4], old[LITE_PS][4];
   float (*ps)[4] = dx.lite_ps;
   uint32_t bits  = draw->bits[0];
   unsigned light = 0, more = 0, kind, shader;

   memcpy(old, dx.lite_ps, sizeof(old));
   rhi_float_draw(c, draw, &dx.view);
   kind = d3d9_lite_constants(draw, c, depth);
   if (kind)
      d3d9_scene_banks((bits & RHI_BIT_PAGE) ? 1 : 0, kind == LITE_CUT_OUT ? BANK_CUT_OUT
            : kind == LITE_COLOURS || kind == LITE_COLOURS_ALPHA
            ? (((bits >> RHI_FORMAT_SHIFT) & 15u) ? BANK_NIBBLES : BANK_COLOURS) : BANK_NIBBLES);
   if (bits & RHI_BIT_LIGHTING)
      light = !(bits & RHI_BIT_SPECULAR) ? 1 : (bits & RHI_BIT_SMOOTH_SHADING) ? 3 : 2;
   shader = PS_LITE + kind * 8 + ((bits & RHI_BIT_MICROTEXTURE) && kind && kind != LITE_WHITE ? 4 : 0);
   if (!dx.ps[shader + light])
   {
      more  = light;
      light = 1;
   }
   d3d9_shaders(VS_SCENE, shader + light);
   IDirect3DDevice9_SetVertexShaderConstantF(dx.device, VS_LITE, dx.lite_vs[0], LITE_VS);
   if (!dx.draw_set || memcmp(old, dx.lite_ps, sizeof(old)))
      IDirect3DDevice9_SetPixelShaderConstantF(dx.device, 0, ps[0], LITE_PS);
   dx.draw_set = true;
   first       = d3d9_scene_vertices(ram, first, count);
   IDirect3DDevice9_DrawPrimitive(dx.device, D3DPT_TRIANGLELIST, first, count / 3);
   if (more)
      d3d9_more(more == 2 ? MORE_FLAT : MORE_SMOOTH, dx.separate_alpha, first, count);
   if ((bits & RHI_BIT_LIGHTING) && d3d9_any(ps[3]))
   {
      if (kind == LITE_WHITE && ps[18][0] < 0.0f)
      {
         float row[4];
         unsigned i;

         for (i = 0; i < 4; i++)
            row[i] = -ps[LITE_PS_ROW][i];
         IDirect3DDevice9_SetPixelShaderConstantF(dx.device, LITE_PS_ROW, row, 1);
         dx.draw_set = false;
      }
      d3d9_more(MORE_SPOT + spot_kind[kind], false, first, count);
   }
   else if (d3d9_any(ps[1]) && ps[0][3] > 0.0f)
      d3d9_more(MORE_SPOT_FOG, false, first, count);
}

/* The two halves of the checkerboard: two pixels to the texture on each axis, one
 * further for the second translucency pattern */
static void d3d9_checker(unsigned layer)
{
   float c[4];

   c[0] = (float)RHI_X(dx.target_size) * 0.25f;
   c[1] = (float)RHI_Y(dx.target_size) * -0.25f;
   c[2] = c[0] + 0.25f + 0.5f * (float)layer;
   c[3] = 0.25f - c[1];
   IDirect3DDevice9_SetVertexShaderConstantF(dx.device, VS_CHECKER, c, 1);
   d3d9_texture(2, dx.checker, false, true);
   dx.checker_layer = layer;
}

/* The polygons of a Model 2, all of them */
static void d3d9_model2_draw(unsigned ram, unsigned first, unsigned count)
{
   const bool linear = dx.level == DEVICE_2;

   d3d9_shaders(VS_MODEL2, PS_MODEL2);
   d3d9_depth_state(true, false, true);
   IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 0, dx.vs_view[0], 4);
   IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 8, dx.vs_view[8], 1);
   d3d9_scissor(dx.view_rect.x, dx.view_rect.y, dx.view_rect.width, dx.view_rect.height);
   d3d9_texture(0, dx.model2[MODEL2_SHEETS], linear, true);
   d3d9_texture(1, dx.model2[MODEL2_LUMAS], linear, false);
   if (dx.level != DEVICE_3)
      d3d9_checker(0);
   d3d9_texture(3, dx.model2[MODEL2_COLOUR], linear, false);
   first = d3d9_scene_vertices(ram, first, count);
   IDirect3DDevice9_DrawPrimitive(dx.device, D3DPT_TRIANGLELIST, first, count / 3);
}

/* All of a Namco system */
static void d3d9_namco_draw(uint32_t bits, unsigned ram, unsigned first, unsigned count)
{
   const unsigned system = RHI_FLOAT_NAMCO_SYSTEM(dx.config.namco22);
   unsigned i;

   d3d9_shaders(VS_NAMCO + (system ? 1 : 0), PS_NAMCO + system * 4 + rhi_float_namco_shader(bits));
   d3d9_depth_state(true, false, true);
   if (!dx.view_set)
   {
      float vs[RHI_FLOAT_NAMCO_VS][4], ps[RHI_FLOAT_NAMCO_PS][4];

      rhi_float_namco(vs, ps, &dx.view, dx.config.main_size, false);
      IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 0, vs[0], RHI_FLOAT_NAMCO_VS);
      IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 8, dx.vs_view[8], 1);
      IDirect3DDevice9_SetPixelShaderConstantF(dx.device, 0, ps[0], RHI_FLOAT_NAMCO_PS);
      d3d9_scissor(dx.view_rect.x, dx.view_rect.y, dx.view_rect.width, dx.view_rect.height);
      dx.view_set = true;
   }
   for (i = 0; i < NAMCO_TEXTURES; i++)
      d3d9_texture(i, dx.namco[i], false, false);
   if (bits & RHI_BIT_BLENDED)
   {
      d3d9_blend(BLEND_ALPHA);
      d3d9_state(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
   }
   else if (bits & RHI_BIT_ONLY_ALPHA)
      d3d9_state(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_ALPHA);
   first = d3d9_scene_vertices(ram, first, count);
   IDirect3DDevice9_DrawPrimitive(dx.device, D3DPT_TRIANGLELIST, first, count / 3);
   if (bits & (RHI_BIT_BLENDED | RHI_BIT_ONLY_ALPHA))
   {
      d3d9_blend(BLEND_NONE);
      d3d9_state(D3DRS_COLORWRITEENABLE, 15);
   }
}

static void d3d9_scene_draw(const rhi_draw_t *draw, unsigned first, unsigned count)
{
   unsigned ram    = first >= RHI_ROM_VERTS;
   uint32_t bits   = draw->bits[0];
   unsigned shader = PS_SCENE;
   float depth[4]  = { 0.0f, 0.0f, 0.0f, 0.0f };
   float params[4];

   if (count < 3)
      return;
   if (ram)
      first -= RHI_ROM_VERTS;
   if (dx.config.model2)
   {
      d3d9_model2_draw(ram, first, count);
      return;
   }
   if (dx.config.namco22)
   {
      d3d9_namco_draw(bits, ram, first, count);
      return;
   }
   if (dx.level != DEVICE_2)
   {
      if (bits & RHI_BIT_TEXTURED)
      {
         bool nibbles = ((bits >> RHI_FORMAT_SHIFT) & 15u) != 0;
         bool micro   = (bits & RHI_BIT_MICROTEXTURE) != 0;

         if (dx.level == DEVICE_3)
            shader = PS_SCENE + (nibbles ? 3 : 1) + (micro ? 1 : 0);
         else
            shader = PS_SCENE + (nibbles ? 5 : 1) + (micro ? 2 : 0) + ((bits & RHI_BIT_ALPHA_TEST) ? 1 : 0);
         d3d9_scene_banks((bits & RHI_BIT_PAGE) ? 1 : 0, dx.level != DEVICE_3 && nibbles ? BANK_NIBBLES : BANK_COLOURS);
      }
      d3d9_shaders(VS_SCENE, shader);
   }
   d3d9_depth_state(true, (bits & RHI_BIT_LAYERED) != 0, (bits & RHI_BIT_NO_LOS) != 0);
   if (!dx.view_set)
   {
      IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 0, dx.vs_view[0], 4);
      IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 8, dx.vs_view[8], 1);
      if (dx.level != DEVICE_2)
         IDirect3DDevice9_SetPixelShaderConstantF(dx.device, PS_VIEW, dx.ps_view[0], RHI_FLOAT_VIEW);
      if (dx.level == DEVICE_2X)
         IDirect3DDevice9_SetVertexShaderConstantF(dx.device, VS_SPOT, dx.vs_spot, 1);
      d3d9_scissor(dx.view_rect.x, dx.view_rect.y, dx.view_rect.width, dx.view_rect.height);
      dx.view_set      = true;
      dx.draw_set      = false;
      dx.checker_layer = 2;
   }
   memcpy(params, dx.vs_view[7], sizeof(params));
   params[0] = 1.0f / draw->params[0];
   params[1] = draw->params[1];
   params[2] = (bits & RHI_BIT_TRANSLATOR_MAP) ? 16.0f : 1.0f;
   IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 4, draw->model, 3);
   IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 7, params, 1);
   if (dx.level != DEVICE_3)
   {
      const unsigned layer = (bits & RHI_BIT_SECOND_LAYER) ? 1 : 0;
      /* the depth is depth[0] times clip space w, upside down */
      float factor = dx.view.projection[14] * ((bits & RHI_BIT_LAYERED) ? 1.0f + 1.0f / 512.0f : 1.0f);

      depth[0] = factor > 0.0f ? 1.0f / factor : 1e18f;
      if (dx.checker_layer != layer)
         d3d9_checker(layer);
      if (dx.los_drawn && dx.seen_draws < SEEN_DRAWS && dx.seen_view_count)
      {
         d3d9_seen_t *seen = &dx.seen[dx.seen_draws++];

         memcpy(seen->model, draw->model, sizeof(seen->model));
         seen->depth = depth[0];
         seen->first = first;
         seen->count = count;
         seen->view  = (uint16_t)(dx.seen_view_count - 1);
         seen->ram   = (uint16_t)ram;
      }
      if (dx.level == DEVICE_2)
      {
         d3d9_draw_lite(draw, ram, first, count, depth[0]);
         return;
      }
      IDirect3DDevice9_SetVertexShaderConstantF(dx.device, VS_DEPTH, depth, 1);
   }
   d3d9_draw_constants(draw);
   first = d3d9_scene_vertices(ram, first, count);
   IDirect3DDevice9_DrawPrimitive(dx.device, D3DPT_TRIANGLELIST, first, count / 3);
}

/* Shader model 2. What was drawn is drawn again, over one pixel and into a
 * layer of its own: where the depth is the same it leaves it as a colour. */
static void d3d9_los_request_sm2(unsigned slot, uint32_t position)
{
   static const float whole[4] = { -1.0f, 1.0f, 1.0f, -1.0f };
   d3d9_target_t *to           = &dx.los_layer;
   unsigned view               = ~0u;
   rhi_rect_t rect;
   D3DRECT pixel;
   RECT at, here;
   unsigned i;

   dx.los_frames = LOS_FRAMES;
   if (!to->surface && !d3d9_target_make(to, D3DFMT_A8R8G8B8, dx.config.main_size))
      return;
   if (!dx.los_drawn)
      return;                   /* this scene's draws were not kept: the next one's are */
   pixel.x1    = at.left   = (LONG)RHI_X(position);
   pixel.y1    = at.top    = (LONG)RHI_Y(position);
   pixel.x2    = at.right  = at.left + 1;
   pixel.y2    = at.bottom = at.top + 1;
   here.left   = 0;
   here.top    = 0;
   here.right  = 1;
   here.bottom = 1;
   d3d9_targets(&to, 1, dx.depth);
   IDirect3DDevice9_Clear(dx.device, 1, &pixel, D3DCLEAR_TARGET, 0xFF000000u, 1.0f, 0);
   d3d9_scissor((int)at.left, (int)at.top, 1, 1);
   d3d9_blend(BLEND_NONE);
   d3d9_state(D3DRS_ZENABLE, D3DZB_TRUE);
   d3d9_state(D3DRS_ZWRITEENABLE, FALSE);
   d3d9_state(D3DRS_STENCILENABLE, FALSE);
   d3d9_state(D3DRS_ZFUNC, D3DCMP_EQUAL);
   for (i = 0; i < dx.seen_draws; i++)
   {
      const d3d9_seen_t *seen = &dx.seen[i];
      float depth[4]          = { 0.0f, 0.0f, 0.0f, 0.0f };

      d3d9_shaders(VS_SCENE, dx.level == DEVICE_2 ? PS_LOS_LITE : PS_LOS_SCENE);
      if (view != seen->view)
      {
         view = seen->view;
         IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 0, dx.seen_views[view].projection[0], 4);
         IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 8, dx.seen_views[view].viewport, 1);
      }
      depth[0] = seen->depth;
      IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 4, seen->model, 3);
      IDirect3DDevice9_SetVertexShaderConstantF(dx.device, VS_DEPTH, depth, 1);
      IDirect3DDevice9_DrawPrimitive(dx.device, D3DPT_TRIANGLELIST,
            d3d9_scene_vertices(seen->ram, seen->first, seen->count), seen->count / 3);
   }
   /* the alpha goes where the stencil bit is set */
   d3d9_depth_state(true, false, true);
   d3d9_state(D3DRS_ZENABLE, D3DZB_FALSE);
   d3d9_state(D3DRS_STENCILENABLE, TRUE);
   d3d9_state(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
   d3d9_state(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
   d3d9_state(D3DRS_COLORWRITEENABLE, 0x8);
   d3d9_whole(&rect, dx.config.main_size);
   d3d9_quad(PS_LOS, whole, whole, NULL, &rect);
   d3d9_state(D3DRS_COLORWRITEENABLE, 0xF);
   dx.bound_ds = ~0u;
   IDirect3DDevice9_StretchRect(dx.device, to->surface, &at, dx.los.surface, &here, D3DTEXF_NONE);
   dx.los_pending[slot] = SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(dx.device, dx.los.surface, dx.los_staging[slot]));
}

static void d3d9_los_request(unsigned slot, uint32_t position)
{
   d3d9_target_t *from = &dx.distance;
   rhi_post_t post;
   rhi_rect_t rect;
   RECT at, here;

   if (dx.level != DEVICE_3)
   {
      d3d9_los_request_sm2(slot, position);
      return;
   }
   if (!dx.los_target)
      return;
   dx.los_frames = LOS_FRAMES;
   if (!from->surface && !d3d9_target_make(from, D3DFMT_R32F, dx.config.main_size))
      return;
   if (!dx.los_drawn)
      return;                   /* this scene was drawn without: the next one is not */
   at.left     = (LONG)RHI_X(position);
   at.top      = (LONG)RHI_Y(position);
   at.right    = at.left + 1;
   at.bottom   = at.top + 1;
   here.left   = 0;
   here.top    = 0;
   here.right  = 1;
   here.bottom = 1;
   d3d9_targets(&from, 1, dx.depth);
   IDirect3DDevice9_StretchRect(dx.device, from->surface, &at, dx.los.surface, &here, D3DTEXF_NONE);
   /* where the stencil bit is set the pixel turns negative, for as long as it
    * takes to copy it */
   d3d9_post_init(&post);
   d3d9_whole(&rect, dx.config.main_size);
   d3d9_scissor((int)at.left, (int)at.top, 1, 1);
   d3d9_depth_state(true, false, true);
   d3d9_state(D3DRS_ZENABLE, D3DZB_FALSE);
   d3d9_state(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
   d3d9_state(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
   d3d9_quad(PS_LOS, post.rect, post.uv, NULL, &rect);
   dx.bound_ds = ~0u;
   here.left   = 1;
   here.right  = 2;
   IDirect3DDevice9_StretchRect(dx.device, from->surface, &at, dx.los.surface, &here, D3DTEXF_NONE);
   here.left   = 0;
   here.right  = 1;
   IDirect3DDevice9_StretchRect(dx.device, dx.los.surface, &here, from->surface, &at, D3DTEXF_NONE);
   dx.los_pending[slot] = SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(dx.device, dx.los.surface, dx.los_staging[slot]));
}

static bool d3d9_los_result(unsigned slot, float *depth, unsigned *stencil)
{
   D3DLOCKED_RECT map;
   float value[2];

   if (!dx.los_pending[slot])
      return false;
   dx.los_pending[slot] = false;
   d3d9_enter();
   if (FAILED(IDirect3DSurface9_LockRect(dx.los_staging[slot], &map, NULL, D3DLOCK_READONLY)))
      return false;
   if (dx.level != DEVICE_3)
   {
      /* los_scene_ps: red has the most of it */
      const uint8_t *colour = (const uint8_t *)map.pBits;

      value[0] = (float)((colour[2] + (colour[1] + colour[0] / 255.0) / 255.0) / 255.0);
      value[0] = value[0] > 0.0f ? rhi_depth_from_log(value[0]) : 0.0f;
      value[1] = colour[3] < 0x80 ? -1.0f : 0.0f;
   }
   else
      memcpy(value, map.pBits, sizeof(value));
   IDirect3DSurface9_UnlockRect(dx.los_staging[slot]);
   *depth   = value[0];
   *stencil = value[1] < 0.0f ? 0x80 : 0;
   return true;
}

/* The text, and the scene of a Namco system */
static void d3d9_namco_mix(void)
{
   float vs[RHI_FLOAT_NAMCO_VS][4], ps[RHI_FLOAT_NAMCO_PS][4];
   rhi_post_t post;
   rhi_rect_t rect;

   d3d9_main_open();
   d3d9_whole(&rect, dx.config.main_size);
   d3d9_post_init(&post);
   d3d9_texture(0, dx.namco[NAMCO_FRAME], false, false);
   d3d9_texture(1, dx.colour.texture, false, false);
   d3d9_depth_state(false, false, false);
   d3d9_blend(BLEND_NONE);
   rhi_float_namco(vs, ps, &dx.view, dx.config.main_size, false);
   IDirect3DDevice9_SetPixelShaderConstantF(dx.device, 0, ps[0], RHI_FLOAT_NAMCO_PS);
   d3d9_quad(PS_NAMCO + RHI_FLOAT_NAMCO_SYSTEM(dx.config.namco22) * 4 + RHI_FLOAT_NAMCO_MIX, post.rect, post.uv, NULL, &rect);
}

static void d3d9_scene_end(void)
{
   /* the scene's first row is the last one */
   static const float uv[4] = { 0.0f, 1.0f, 1.0f, 0.0f };
   rhi_post_t post;
   rhi_rect_t rect;

   if (dx.config.namco22)
   {
      d3d9_namco_mix();
      return;
   }
   d3d9_main_open();
   d3d9_whole(&rect, dx.config.main_size);
   d3d9_post_init(&post);
   post.a[0] = (float)(rect.height - 1);
   post.a[2] = dx.config.edges ? 1.0f : 0.0f;
   post.b[0] = 1.5f / (float)rect.width;
   post.b[1] = 1.5f / (float)rect.height;
   post.b[2] = 0.5f / (float)rect.width;
   post.b[3] = 0.5f / (float)rect.height;
   post.c[0] = 1.0f - post.b[0];
   post.c[1] = 1.0f - post.b[1];
   post.c[2] = 1.0f - post.b[2];
   post.c[3] = 1.0f - post.b[3];
   d3d9_texture(0, dx.colour.texture, false, false);
   d3d9_post(dx.config.edges ? PS_COMPOSITE_EDGES : PS_COMPOSITE, BLEND_PREMULTIPLIED, &post, uv, NULL, &rect, dx.config.main_size);
}

static void d3d9_resolve(const rhi_post_t *post)
{
   d3d9_target_t *t = &dx.outputs[dx.output];
   rhi_post_t p     = *post;
   unsigned samples = dx.config.supersampling > 1 ? (unsigned)dx.config.supersampling : 1;
   rhi_rect_t rect;

   if (!dx.config.resolve)
      return;
   if (!dx.main_begun)
      d3d9_main_open();
   d3d9_targets(&t, 1, NULL);
   dx.output_begun = true;
   p.rect[0]       = -1.0f;
   p.rect[1]       = 1.0f;
   p.rect[2]       = 1.0f;
   p.rect[3]       = -1.0f;
   p.uv[1]         = p.uv[1] > 0.0f ? 1.0f : 0.0f;
   d3d9_whole(&rect, dx.config.output_size);
   d3d9_texture(0, dx.main.texture, dx.level != DEVICE_3, false);
   if (dx.level != DEVICE_3)
   {
      /* see resolve_ps: where it fetches, from the middle of a pixel */
      float width  = (float)RHI_X(dx.config.main_size);
      float height = (float)RHI_Y(dx.config.main_size);
      float edge   = 0.5f * (float)samples;
      float uv[4], columns[4];
      unsigned i;

      for (i = 0; i < 4; i++)
         columns[i] = ((float)(i * 2) + (i * 2 + 1 < samples ? 1.0f : 0.5f) - edge) / width;
      uv[0] = 0.0f;
      uv[1] = ((samples > 1 ? 1.0f : 0.5f) - edge) / height;
      uv[2] = (float)(samples * RHI_X(dx.config.output_size)) / width;
      uv[3] = (float)(samples * RHI_Y(dx.config.output_size)) / height + uv[1];
      d3d9_post(PS_RESOLVE + (p.uv[1] <= 0.0f ? 0 : p.uv[0] > 0.0f ? 16 : 8) + samples - 1, BLEND_NONE, &p, uv, columns,
            &rect, dx.config.main_size);
      return;
   }
   d3d9_post(PS_RESOLVE + samples - 1, BLEND_NONE, &p, NULL, NULL, &rect, dx.config.main_size);
}

static void d3d9_ui_draw(const rhi_ui_t *ui)
{
   uint32_t vertex_size = ui->vertex_count * (uint32_t)sizeof(rhi_ui_vertex_t);
   uint32_t index_size  = ui->index_count * (uint32_t)sizeof(uint16_t);
   d3d9_target_t *t     = &dx.outputs[dx.output];
   void *to             = NULL;
   float vs[2][4];

   if (!dx.ui[ui->texture] || vertex_size > DYNAMIC_SIZE - dx.ui_vertex_used
         || index_size + 4 > DYNAMIC_SIZE - dx.ui_index_used)
      return;
   d3d9_enter();
   if (!dx.output_begun && dx.config.resolve)
   {
      static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

      d3d9_targets(&t, 1, NULL);
      d3d9_clear(black);
      dx.output_begun = true;
   }
   else if (!dx.output_begun)
      d3d9_main_open();
   if (FAILED(IDirect3DVertexBuffer9_Lock(dx.ui_vertices, dx.ui_vertex_used, vertex_size, &to,
               dx.ui_vertex_used ? D3DLOCK_NOOVERWRITE : D3DLOCK_DISCARD)))
      return;
   memcpy(to, ui->vertices, vertex_size);
   IDirect3DVertexBuffer9_Unlock(dx.ui_vertices);
   if (index_size)
   {
      if (FAILED(IDirect3DIndexBuffer9_Lock(dx.ui_indices, dx.ui_index_used, index_size, &to,
                  dx.ui_index_used ? D3DLOCK_NOOVERWRITE : D3DLOCK_DISCARD)))
         return;
      memcpy(to, ui->indices, index_size);
      IDirect3DIndexBuffer9_Unlock(dx.ui_indices);
   }
   d3d9_texture(0, dx.ui[ui->texture], true, false);
   d3d9_shaders(VS_UI, PS_UI);
   d3d9_depth_state(false, false, false);
   d3d9_blend(ui->blend ? BLEND_ALPHA : BLEND_NONE);
   d3d9_viewport(vs[0], &ui->viewport, false);
   vs[1][0] = ui->scale[0] * 2.0f;
   vs[1][1] = ui->scale[1] * -2.0f;
   vs[1][2] = ui->offset[0] * 2.0f - 1.0f;
   vs[1][3] = 1.0f - ui->offset[1] * 2.0f;
   IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 8, vs[0], 2);
   dx.view_set = false;
   d3d9_scissor(ui->scissor.x, ui->scissor.y, ui->scissor.width, ui->scissor.height);
   d3d9_vertices(dx.ui_vertices, sizeof(rhi_ui_vertex_t));
   if (index_size)
   {
      IDirect3DDevice9_SetIndices(dx.device, dx.ui_indices);
      IDirect3DDevice9_DrawIndexedPrimitive(dx.device, D3DPT_TRIANGLELIST,
            (INT)(dx.ui_vertex_used / sizeof(rhi_ui_vertex_t)), 0, ui->vertex_count, dx.ui_index_used / 2,
            ui->index_count / 3);
   }
   else
      IDirect3DDevice9_DrawPrimitive(dx.device, D3DPT_TRIANGLELIST, dx.ui_vertex_used / (UINT)sizeof(rhi_ui_vertex_t),
            ui->vertex_count / 3);
   dx.ui_vertex_used += vertex_size;
   dx.ui_index_used  += index_size;
}

/* --- setting up --- */

static void d3d9_unbind(void)
{
   IDirect3DSurface9 *back = NULL;
   unsigned i;

   d3d9_textures_none();
   for (i = 1; i < dx.max_targets; i++)
      IDirect3DDevice9_SetRenderTarget(dx.device, i, NULL);
   IDirect3DDevice9_SetDepthStencilSurface(dx.device, NULL);
   /* there is always a first target: the frontend's own */
   if (SUCCEEDED(IDirect3DDevice9_GetBackBuffer(dx.device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && back)
   {
      IDirect3DDevice9_SetRenderTarget(dx.device, 0, back);
      IDirect3DSurface9_Release(back);
   }
}

static void d3d9_targets_free(void)
{
   d3d9_target_free(&dx.colour);
   d3d9_target_free(&dx.distance);
   RELEASE(IDirect3DSurface9, dx.depth);
   d3d9_target_free(&dx.main);
   d3d9_target_free(&dx.los_layer);
}

static bool d3d9_sized_make(void)
{
   uint32_t size = dx.config.main_size;

   if (!d3d9_target_make(&dx.colour, D3DFMT_A8R8G8B8, size)
         || FAILED(IDirect3DDevice9_CreateDepthStencilSurface(dx.device, RHI_X(size), RHI_Y(size), D3DFMT_D24S8,
               D3DMULTISAMPLE_NONE, 0, FALSE, &dx.depth, NULL)))
      return false;
   if (dx.config.tile_filter < 0 || dx.config.tile_filter > 3)
      dx.config.tile_filter = 0;
   return !dx.config.resolve || (dx.config.supersampling <= 8 && d3d9_target_make(&dx.main, D3DFMT_X8R8G8B8, size));
}

static void d3d9_model2_free(void)
{
   unsigned i;

   for (i = 0; i < MODEL2_TEXTURES; i++)
   {
      RELEASE(IDirect3DTexture9, dx.model2[i]);
      RELEASE(IDirect3DTexture9, dx.model2_staging[i]);
   }
}

static bool d3d9_model2_make(void)
{
   static const struct
   {
      unsigned width, height;
      D3DFORMAT format;
   } textures[MODEL2_TEXTURES] =
   {
      { 2048, 2048, D3DFMT_A8L8 },
      { 128, 256, D3DFMT_L8 },
      { 64, 1024, D3DFMT_X8R8G8B8 }
   };
   unsigned i;

   /* white is a hole for some polygons */
   for (i = 0; i < 16; i++)
      dx.model2_texel[i] = (uint16_t)(i * 17 + (i < 15 ? 0xFF00 : 0));
   for (i = 0; i < MODEL2_TEXTURES; i++)
   {
      if (dx.model2[i] && dx.model2_staging[i])
         continue;
      if (FAILED(IDirect3DDevice9_CreateTexture(dx.device, textures[i].width, textures[i].height, 1, 0,
                  textures[i].format, D3DPOOL_DEFAULT, &dx.model2[i], NULL))
            || FAILED(IDirect3DDevice9_CreateTexture(dx.device, textures[i].width, textures[i].height, 1, 0,
                  textures[i].format, D3DPOOL_SYSTEMMEM, &dx.model2_staging[i], NULL)))
      {
         d3d9_model2_free();
         dx.log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: no room for the Model 2's textures.\n");
         return false;
      }
   }
   return true;
}

static void d3d9_namco_free(void)
{
   unsigned i;

   for (i = 0; i < NAMCO_TEXTURES; i++)
      RELEASE(IDirect3DTexture9, dx.namco[i]);
   for (i = 0; i < 2; i++)
      RELEASE(IDirect3DTexture9, dx.namco_staging[i]);
}

/* The number of pages stays */
static bool d3d9_namco_make(unsigned pages)
{
   static const struct
   {
      IDirect3DTexture9 **texture;
      unsigned width, height;            /* of a System 23 the texels are twice as wide */
      D3DFORMAT format;
      D3DPOOL pool;
   } textures[] =
   {
      { &dx.namco[NAMCO_FRAME],  RHI_BANK_WIDTH / 2, RHI_BANK_HEIGHT, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT },
      { &dx.namco_staging[0],    RHI_BANK_WIDTH / 2, RHI_BANK_HEIGHT, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM },
      /* a System 21 has none of these */
      { &dx.namco[NAMCO_TILES],  RHI_BANK_WIDTH, RHI_BANK_HEIGHT, D3DFMT_A8L8, D3DPOOL_DEFAULT },
      { &dx.namco[NAMCO_TEXELS], RHI_BANK_WIDTH, 4 * RHI_BANK_HEIGHT, D3DFMT_A8L8, D3DPOOL_DEFAULT },
      { &dx.namco_staging[1],    RHI_BANK_WIDTH, NAMCO_ROWS, D3DFMT_A8L8, D3DPOOL_SYSTEMMEM }
   };
   const unsigned count = pages > 2 ? 5 : 2;
   unsigned i;

   if (dx.namco[NAMCO_FRAME])
      return true;
   for (i = 0; i < count; i++)
   {
      const bool is_wide = pages == RHI_NAMCO23_PAGES && textures[i].texture == &dx.namco[NAMCO_TEXELS];

      if (FAILED(IDirect3DDevice9_CreateTexture(dx.device, textures[i].width << is_wide, textures[i].height, 1, 0,
                  textures[i].format, textures[i].pool, textures[i].texture, NULL)))
      {
         d3d9_namco_free();
         dx.log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: no room for the textures of a Namco System.\n");
         return false;
      }
   }
   return true;
}

static bool d3d9_configure(const rhi_config_t *config)
{
   unsigned i;
   bool ok;

   d3d9_enter();
   d3d9_unbind();
   d3d9_targets_free();
   dx.config = *config;
   for (i = 0; i < 4; i++)
      dx.los_pending[i] = false;
   dx.los_frames = 0;
   dx.los_drawn  = false;
   ok            = d3d9_sized_make();
   if (!ok)
      dx.log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: the device does not make targets of %ux%u.\n",
            RHI_X(config->main_size), RHI_Y(config->main_size));
   ok = ok && (!config->model2 || d3d9_model2_make()) && (!config->namco22 || d3d9_namco_make(config->namco22));
   d3d9_done();
   return ok;
}

static unsigned d3d9_caps(void)
{
   return RHI_CAP_CLIP_Y_UP | RHI_CAP_MODEL2 | (dx.has_namco ? RHI_CAP_NAMCO22 : 0) | (dx.level == DEVICE_3 ? RHI_CAP_EDGES : 0);
}

static void d3d9_destroy(void)
{
   unsigned i;

   if (!dx.made)
      return;
   d3d9_enter();
   /* nothing of ours stays bound */
   d3d9_unbind();
   IDirect3DDevice9_SetVertexShader(dx.device, NULL);
   IDirect3DDevice9_SetPixelShader(dx.device, NULL);
   IDirect3DDevice9_SetStreamSource(dx.device, 0, NULL, 0, 0);
   IDirect3DDevice9_SetIndices(dx.device, NULL);
   dx.iface->set_texture(dx.iface->handle, NULL);
   d3d9_targets_free();
   for (i = 0; i < MAX_OUTPUTS; i++)
      d3d9_target_free(&dx.outputs[i]);
   d3d9_target_free(&dx.los);
   for (i = 0; i < 4; i++)
      RELEASE(IDirect3DSurface9, dx.los_staging[i]);
   for (i = 0; i < RHI_UI_TEXTURES; i++)
      RELEASE(IDirect3DTexture9, dx.ui[i]);
   RELEASE(IDirect3DTexture9, dx.checker);
   d3d9_model2_free();
   d3d9_namco_free();
   for (i = 0; i < 2; i++)
   {
      unsigned format;

      RELEASE(IDirect3DTexture9, dx.tiles[i]);
      for (format = 0; format < BANK_COUNT; format++)
      {
         RELEASE(IDirect3DTexture9, dx.bank[i][format]);
         RELEASE(IDirect3DTexture9, dx.bank_staging[i][format]);
      }
      RELEASE(IDirect3DVertexBuffer9, dx.vertices[i]);
   }
   RELEASE(IDirect3DVertexBuffer9, dx.corners);
   RELEASE(IDirect3DVertexBuffer9, dx.ui_vertices);
   RELEASE(IDirect3DIndexBuffer9, dx.ui_indices);
   for (i = 0; i < VS_COUNT; i++)
   {
      RELEASE(IDirect3DVertexShader9, dx.vs[i]);
      RELEASE(IDirect3DVertexDeclaration9, dx.layout[i]);
   }
   for (i = 0; i < PS_COUNT; i++)
      RELEASE(IDirect3DPixelShader9, dx.ps[i]);
   d3d9_leave();
   free(dx.seen);
   free(dx.seen_views);
   memset(&dx, 0, sizeof(dx));
}

static bool d3d9_banks_make(void)
{
   static const D3DFORMAT formats[BANK_COUNT] = { D3DFMT_A1R5G5B5, D3DFMT_A4R4G4B4, D3DFMT_A1R5G5B5 };
   static const D3DPOOL pools[2]              = { D3DPOOL_DEFAULT, D3DPOOL_SYSTEMMEM };
   bool atlas     = dx.level != DEVICE_3;
   unsigned count = dx.level == DEVICE_3 ? 1 : dx.level == DEVICE_2X ? BANK_CUT_OUT : BANK_COUNT;
   unsigned i;

   for (i = 0; i < 2 * 2 * count; i++)
   {
      IDirect3DTexture9 **out = (i & 2) ? &dx.bank_staging[i & 1][i >> 2] : &dx.bank[i & 1][i >> 2];

      if (FAILED(IDirect3DDevice9_CreateTexture(dx.device, atlas ? ATLAS_SIZE : RHI_BANK_WIDTH,
                  atlas ? ATLAS_SIZE : RHI_BANK_HEIGHT, atlas ? 1 : RHI_BANK_LEVELS, 0,
                  atlas ? formats[i >> 2] : D3DFMT_A8L8, pools[(i >> 1) & 1], out, NULL)))
      {
         dx.log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: no room for the texture memory.\n");
         return false;
      }
   }
   return true;
}

/* What does not depend on the size of the picture */
static bool d3d9_make(void)
{
   static const uint32_t white      = 0xFFFFFFFFu;
   static const uint32_t checker[4] = { 0xFFFFFFFFu, 0, 0, 0xFFFFFFFFu };
   static const float corners[4][2] = { { 0.0f, 0.0f }, { 0.0f, 1.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f } };
   void *to                         = NULL;
   unsigned i;

   if (!d3d9_shaders_make() || !d3d9_layouts_make() || !d3d9_banks_make())
      return false;
   if (dx.level != DEVICE_3)
   {
      dx.seen       = (d3d9_seen_t *)malloc(SEEN_DRAWS * sizeof(*dx.seen));
      dx.seen_views = (d3d9_seen_view_t *)malloc(SEEN_VIEWS * sizeof(*dx.seen_views));
      if (!dx.seen || !dx.seen_views || !d3d9_texture_make(&dx.checker, 2, 2)
            || !d3d9_texels(dx.checker, 2, 2, checker, 2))
         return false;
   }
   for (i = 0; i < 2; i++)
   {
      if (!d3d9_texture_make(&dx.tiles[i], RHI_TILE_WIDTH, RHI_TILE_HEIGHT))
         return false;
      if (!d3d9_vertices_make(&dx.vertices[i], (i ? RHI_RAM_VERTS : RHI_ROM_VERTS) * (unsigned)sizeof(rhi_vertex_t), i != 0))
      {
         dx.log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: no room for the models' %u MB.\n",
               (unsigned)((RHI_RAM_VERTS + RHI_ROM_VERTS) * sizeof(rhi_vertex_t) >> 20));
         return false;
      }
   }
   if (!d3d9_vertices_make(&dx.corners, sizeof(corners), false)
         || !d3d9_vertices_make(&dx.ui_vertices, DYNAMIC_SIZE, true)
         || FAILED(IDirect3DDevice9_CreateIndexBuffer(dx.device, DYNAMIC_SIZE, D3DUSAGE_WRITEONLY | D3DUSAGE_DYNAMIC,
               D3DFMT_INDEX16, D3DPOOL_DEFAULT, &dx.ui_indices, NULL))
         || FAILED(IDirect3DVertexBuffer9_Lock(dx.corners, 0, sizeof(corners), &to, 0)))
      return false;
   memcpy(to, corners, sizeof(corners));
   IDirect3DVertexBuffer9_Unlock(dx.corners);
   if (dx.los_target)
   {
      D3DFORMAT format = dx.level == DEVICE_3 ? D3DFMT_R32F : D3DFMT_A8R8G8B8;

      if (!d3d9_target_make(&dx.los, format, RHI_PACK(2, 1)))
         return false;
      for (i = 0; i < 4; i++)
      {
         if (FAILED(IDirect3DDevice9_CreateOffscreenPlainSurface(dx.device, 2, 1, format, D3DPOOL_SYSTEMMEM,
                     &dx.los_staging[i], NULL)))
            return false;
      }
   }
   d3d9_ui_texture(RHI_UI_WHITE, 1, 1, &white);
   return dx.ui[RHI_UI_WHITE] != NULL;
}

static void d3d9_setup(struct retro_hw_render_callback *cb, retro_environment_t env)
{
   (void)env;
   cb->context_type  = RETRO_HW_CONTEXT_D3D9;
   cb->version_major = 9;
   cb->version_minor = 0;
}

/* Which set of shaders the device draws with, and what else goes by it. False if
 * it cannot draw. */
static bool d3d9_choose(const D3DCAPS9 *caps)
{
   DWORD widths = caps->TextureCaps & (D3DPTEXTURECAPS_POW2 | D3DPTEXTURECAPS_NONPOW2CONDITIONAL);

   dx.max_targets    = caps->NumSimultaneousRTs > 4 ? 4 : caps->NumSimultaneousRTs < 1 ? 1 : caps->NumSimultaneousRTs;
   dx.max_vertex     = ~0u;
   dx.separate_alpha = (caps->PrimitiveMiscCaps & D3DPMISCCAPS_SEPARATEALPHABLEND) != 0;
   if (caps->PixelShaderVersion >= D3DPS_VERSION(3, 0) && caps->VertexShaderVersion >= D3DVS_VERSION(3, 0)
         && caps->MaxTextureWidth >= RHI_BANK_WIDTH)
   {
      dx.level      = DEVICE_3;
      dx.has_namco  = caps->MaxTextureWidth >= 4096 && caps->MaxTextureHeight >= 4096;
      dx.los_target = dx.max_targets >= 2;
      if (!dx.los_target)
         dx.log(RETRO_LOG_WARN, "[Supermodel] Direct3D 9: a single target, the line of sight is not read back.\n");
      return true;
   }
   if (caps->PixelShaderVersion < D3DPS_VERSION(2, 0) || caps->VertexShaderVersion < D3DVS_VERSION(2, 0))
   {
      dx.log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: the device has no shader model 2.0.\n");
      return false;
   }
   if (caps->MaxTextureWidth < ATLAS_SIZE || caps->MaxTextureHeight < ATLAS_SIZE || widths == D3DPTEXTURECAPS_POW2)
   {
      dx.log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: the device has no textures of %ux%u, or none of just any size.\n",
            ATLAS_SIZE, ATLAS_SIZE);
      return false;
   }
   dx.level      = caps->PS20Caps.NumInstructionSlots >= 512 && caps->PS20Caps.NumTemps >= 22 ? DEVICE_2X : DEVICE_2;
   dx.los_target = true;
   if (caps->DevCaps2 & D3DDEVCAPS2_STREAMOFFSET)
      dx.max_vertex = caps->MaxVertexIndex;
   dx.log(RETRO_LOG_INFO, "[Supermodel] Direct3D 9: shader model 2 with %u instructions to a pixel.\n",
         dx.level == DEVICE_2X ? 512 : 64);
   return true;
}

static bool d3d9_reset(const struct retro_hw_render_callback *cb, retro_environment_t env, retro_log_printf_t log)
{
   const struct retro_hw_render_interface_d3d9 *iface = NULL;
   D3DCAPS9 caps;
   bool ok;

   (void)cb;
   memset(&dx, 0, sizeof(dx));
   if (!env(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D9
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_D3D9_VERSION)
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: no usable render interface from the frontend.\n");
      return false;
   }
   dx.iface  = iface;
   dx.log    = log;
   dx.device = iface->device;
   dx.made   = true;
   d3d9_enter();
   memset(&caps, 0, sizeof(caps));
   ok = SUCCEEDED(IDirect3DDevice9_GetDeviceCaps(dx.device, &caps)) && d3d9_choose(&caps) && d3d9_make();
   d3d9_leave();
   if (!ok)
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: could not make the renderer's objects.\n");
      d3d9_destroy();
   }
   return ok;
}

const rhi_backend_t rhi_backend_d3d9 =
{
   "d3d9",
   "Direct3D 9",
   RETRO_HW_CONTEXT_D3D9,
   d3d9_setup,
   d3d9_reset,
   d3d9_destroy,
   d3d9_configure,
   d3d9_caps,
   d3d9_bank_upload,
   d3d9_tile_upload,
   d3d9_ui_texture,
   d3d9_rom_upload,
   d3d9_ram_map,
   d3d9_ram_unmap,
   d3d9_frame_begin,
   d3d9_frame_end,
   d3d9_main_clear,
   d3d9_tile_draw,
   d3d9_scene_begin,
   d3d9_scene_fog,
   d3d9_scene_pass,
   d3d9_scene_view,
   d3d9_scene_draw,
   d3d9_los_request,
   d3d9_los_result,
   d3d9_scene_end,
   d3d9_resolve,
   d3d9_ui_draw
};
