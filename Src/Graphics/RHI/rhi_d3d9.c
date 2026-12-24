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
 * The renderer on Direct3D 9 with shader model 3. The shaders are HLSL, kept in
 * shaders/hlsl.h and compiled with the frontend's compiler when the context
 * comes; nothing is compiled while a frame is drawn, but for a change of the
 * picture's settings.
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
 */

#include <stdlib.h>
#include <string.h>

#define COBJMACROS
#define CINTERFACE
#include "rhi.h"
#include <libretro_d3d9.h>

#include "shaders/hlsl.h"

#define MAX_OUTPUTS  8
#define DYNAMIC_SIZE (1u << 20)        /* overlay vertices, and as many bytes of indices */
#define LOS_FRAMES   60                /* depth is kept this long after the last request */

#define COMPILE_OPTIMIZE_MOST (1u << 15)        /* D3DCOMPILE_OPTIMIZATION_LEVEL3 */

/* constant registers of the pixel shaders */
#define PS_VIEW       0                /* rhi_view_t's */
#define PS_VIEW_COUNT 8
#define PS_DRAW       8                /* rhi_draw_t's */
#define PS_DRAW_COUNT 13

#define RELEASE(type, object) \
   do { if (object) { type##_Release(object); (object) = NULL; } } while (0)

/* ID3DBlob as far as it is used: <d3dcompiler.h> is not everywhere */
typedef struct d3d9_blob d3d9_blob_t;
typedef struct d3d9_blob_vtbl
{
   HRESULT (WINAPI *QueryInterface)(d3d9_blob_t *blob, REFIID iid, void **out);
   ULONG (WINAPI *AddRef)(d3d9_blob_t *blob);
   ULONG (WINAPI *Release)(d3d9_blob_t *blob);
   void *(WINAPI *GetBufferPointer)(d3d9_blob_t *blob);
   SIZE_T (WINAPI *GetBufferSize)(d3d9_blob_t *blob);
} d3d9_blob_vtbl_t;
struct d3d9_blob
{
   const d3d9_blob_vtbl_t *lpVtbl;
};

/* D3D_SHADER_MACRO */
typedef struct d3d9_macro
{
   const char *name;
   const char *value;
} d3d9_macro_t;

typedef struct d3d9_target
{
   IDirect3DTexture9 *texture;
   IDirect3DSurface9 *surface;
   uint32_t size;
} d3d9_target_t;

enum
{
   PS_SCENE = 0,                /* by format: none, RGB5, RGB5 and micro, nibbles, nibbles and micro */
   PS_FOG   = 5,
   PS_COMPOSITE,
   PS_TILE,
   PS_RESOLVE,
   PS_LOS,
   PS_UI,
   PS_COUNT
};

enum
{
   VS_SCENE = 0,
   VS_POST,
   VS_UI,
   VS_COUNT
};

enum
{
   BLEND_NONE = 0,
   BLEND_ALPHA,
   BLEND_PREMULTIPLIED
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
   IDirect3DTexture9 *bank[2];                  /* a page each */
   IDirect3DTexture9 *bank_staging[2];
   IDirect3DTexture9 *tiles[2];
   IDirect3DTexture9 *ui[RHI_UI_TEXTURES];

   d3d9_target_t colour[3];
   d3d9_target_t main;                          /* only with a resolve pass */
   d3d9_target_t outputs[MAX_OUTPUTS];
   d3d9_target_t distance[2];                   /* depth as floats, the second one is trans2's */
   d3d9_target_t los;                           /* depth, stencil bit */
   IDirect3DSurface9 *los_staging[4];
   IDirect3DSurface9 *depth[2];                 /* the second one is trans2's */

   rhi_config_t config;

   /* what is bound, forgotten when the frontend has had the device */
   IDirect3DVertexShader9 *bound_vs;
   IDirect3DPixelShader9 *bound_ps;
   IDirect3DVertexBuffer9 *bound_vertices;
   IDirect3DBaseTexture9 *bound_textures[3];
   uint32_t bound_ds;
   uint32_t target_size;
   float vs_view[9][4];                         /* projection, viewport; params: cota, and z: step 1.5 */
   float ps_view[PS_VIEW_COUNT][4];
   float ps_draw[PS_DRAW_COUNT][4];
   rhi_rect_t view_rect;

   unsigned output;                             /* index of this frame's */
   unsigned pass;                               /* rhi_pass */
   unsigned scene_depth;                        /* the depth buffer of the last pass */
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
   bool los_target;                             /* the device draws to four targets */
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
   for (i = 0; i < 3; i++)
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

static void *d3d9_compile(const char *entry, const char *target, const d3d9_macro_t *macros, d3d9_blob_t **code)
{
   d3d9_blob_t *errors = NULL;
   HRESULT hr;

   *code = NULL;
   hr    = dx.iface->D3DCompile(hlsl_d3d9, sizeof(hlsl_d3d9) - 1, "d3d9.hlsl", macros, NULL, entry, target,
         COMPILE_OPTIMIZE_MOST, 0, (void **)code, (void **)&errors);
   if (FAILED(hr) || !*code)
      dx.log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: %s does not compile: %s\n", entry,
            errors ? (const char *)errors->lpVtbl->GetBufferPointer(errors) : "no message");
   if (errors)
      errors->lpVtbl->Release(errors);
   if (FAILED(hr) || !*code)
   {
      if (*code)
         (*code)->lpVtbl->Release(*code);
      return NULL;
   }
   return (*code)->lpVtbl->GetBufferPointer(*code);
}

/* The number is one digit: that is all the macros take */
static void d3d9_macros(d3d9_macro_t *macros, char (*digits)[2], unsigned format, unsigned micro, unsigned filter,
      unsigned samples)
{
   unsigned value[4], i;

   value[0]       = format;
   value[1]       = micro;
   value[2]       = filter;
   value[3]       = samples;
   macros[0].name = "FORMAT";
   macros[1].name = "MICRO";
   macros[2].name = "FILTER";
   macros[3].name = "SAMPLES";
   macros[4].name = NULL;
   for (i = 0; i < 4; i++)
   {
      digits[i][0]    = (char)('0' + value[i]);
      digits[i][1]    = '\0';
      macros[i].value = digits[i];
   }
   macros[4].value = NULL;
}

static bool d3d9_vs_make(unsigned slot, const char *entry)
{
   d3d9_macro_t macros[5];
   char digits[4][2];
   d3d9_blob_t *blob;
   void *code;
   bool ok;

   d3d9_macros(macros, digits, 0, 0, 0, 1);
   code = d3d9_compile(entry, "vs_3_0", macros, &blob);
   if (!code)
      return false;
   ok = SUCCEEDED(IDirect3DDevice9_CreateVertexShader(dx.device, (const DWORD *)code, &dx.vs[slot]));
   blob->lpVtbl->Release(blob);
   return ok;
}

static bool d3d9_ps_make(unsigned slot, const char *entry, unsigned format, unsigned micro, unsigned filter,
      unsigned samples)
{
   d3d9_macro_t macros[5];
   char digits[4][2];
   d3d9_blob_t *blob;
   void *code;
   bool ok;

   RELEASE(IDirect3DPixelShader9, dx.ps[slot]);
   d3d9_macros(macros, digits, format, micro, filter, samples);
   code = d3d9_compile(entry, "ps_3_0", macros, &blob);
   if (!code)
      return false;
   ok = SUCCEEDED(IDirect3DDevice9_CreatePixelShader(dx.device, (const DWORD *)code, &dx.ps[slot]));
   blob->lpVtbl->Release(blob);
   if (!ok)
      dx.log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: the driver does not take %s.\n", entry);
   return ok;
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
   d3d9_element(&e[0], 0, D3DDECLTYPE_FLOAT2, D3DDECLUSAGE_POSITION, 0);
   e[1] = end;
   if (FAILED(IDirect3DDevice9_CreateVertexDeclaration(dx.device, e, &dx.layout[VS_POST])))
      return false;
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
static void d3d9_depth_state(bool enabled, bool transparent, bool layered, bool no_los)
{
   uint32_t key = (enabled ? 1u : 0) | (transparent ? 2u : 0) | (layered ? 4u : 0) | (no_los ? 8u : 0);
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
   d3d9_state(D3DRS_ZFUNC, transparent ? D3DCMP_GREATER : D3DCMP_GREATEREQUAL);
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
   d3d9_state(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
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
   d3d9_texture(0, NULL, false, false);
   d3d9_texture(1, NULL, false, false);
   d3d9_texture(2, NULL, false, false);
}

/* Binds the targets, all of one size, and sets the scissor to their whole */
static void d3d9_targets(d3d9_target_t **targets, unsigned count, IDirect3DSurface9 *depth)
{
   unsigned i;

   d3d9_textures_none();
   for (i = count; i < 4; i++)
   {
      if (i < 3 || dx.los_target)
         IDirect3DDevice9_SetRenderTarget(dx.device, i, NULL);
   }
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

/* @source: the size of what the shader reads by the pixel */
static void d3d9_post(unsigned ps, unsigned blend, const rhi_post_t *post, const rhi_rect_t *viewport, uint32_t source)
{
   float vs[3][4], c[5][4];

   d3d9_shaders(VS_POST, ps);
   d3d9_depth_state(false, false, false, false);
   d3d9_blend(blend);
   d3d9_viewport(vs[0], viewport, false);
   memcpy(vs[1], post->rect, sizeof(vs[1]));
   memcpy(vs[2], post->uv, sizeof(vs[2]));
   IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 8, vs[0], 3);
   memcpy(c[0], post->uv, sizeof(c[0]));
   memcpy(c[1], post->a, sizeof(c[1]));
   memcpy(c[2], post->b, sizeof(c[2]));
   memcpy(c[3], post->c, sizeof(c[3]));
   c[4][0] = source ? 1.0f / (float)RHI_X(source) : 1.0f;
   c[4][1] = source ? 1.0f / (float)RHI_Y(source) : 1.0f;
   c[4][2] = 0.0f;
   c[4][3] = 0.0f;
   IDirect3DDevice9_SetPixelShaderConstantF(dx.device, 1, c[0], 5);
   dx.view_set = false;
   d3d9_vertices(dx.corners, 2 * sizeof(float));
   IDirect3DDevice9_DrawPrimitive(dx.device, D3DPT_TRIANGLESTRIP, 0, 2);
}

static void d3d9_whole(rhi_rect_t *rect, uint32_t size)
{
   rect->x      = 0;
   rect->y      = 0;
   rect->width  = (int)RHI_X(size);
   rect->height = (int)RHI_Y(size);
}

/* --- uploads --- */

static void d3d9_bank_upload(unsigned page, unsigned level, unsigned x, unsigned y,
      unsigned width, unsigned height, const uint16_t *texels)
{
   IDirect3DSurface9 *from = NULL, *to = NULL;
   D3DLOCKED_RECT map;
   POINT point;
   RECT rect;
   unsigned row;

   rect.left   = (LONG)x;
   rect.top    = (LONG)y;
   rect.right  = (LONG)(x + width);
   rect.bottom = (LONG)(y + height);
   point.x     = (LONG)x;
   point.y     = (LONG)y;
   d3d9_enter();
   if (SUCCEEDED(IDirect3DTexture9_GetSurfaceLevel(dx.bank_staging[page], level, &from))
         && SUCCEEDED(IDirect3DTexture9_GetSurfaceLevel(dx.bank[page], level, &to))
         && SUCCEEDED(IDirect3DSurface9_LockRect(from, &map, &rect, 0)))
   {
      for (row = 0; row < height; row++)
         memcpy((uint8_t *)map.pBits + (size_t)row * map.Pitch, texels + (size_t)row * RHI_BANK_WIDTH, width * 2);
      IDirect3DSurface9_UnlockRect(from);
      IDirect3DDevice9_UpdateSurface(dx.device, from, &rect, to, &point);
   }
   RELEASE(IDirect3DSurface9, from);
   RELEASE(IDirect3DSurface9, to);
   d3d9_done();
}

/* Red and blue change places: the shaders put them back */
static void d3d9_texels(IDirect3DTexture9 *texture, unsigned width, unsigned height, const uint32_t *texels, unsigned pitch)
{
   D3DLOCKED_RECT map;
   unsigned row;

   if (FAILED(IDirect3DTexture9_LockRect(texture, 0, &map, NULL, D3DLOCK_DISCARD)))
      return;
   for (row = 0; row < height; row++)
      memcpy((uint8_t *)map.pBits + (size_t)row * map.Pitch, texels + (size_t)row * pitch, width * 4);
   IDirect3DTexture9_UnlockRect(texture, 0);
}

static void d3d9_tile_upload(unsigned layer, const uint32_t *texels)
{
   d3d9_enter();
   d3d9_texels(dx.tiles[layer], RHI_TILE_WIDTH, RHI_TILE_HEIGHT, texels, RHI_TILE_PITCH);
   d3d9_done();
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
   d3d9_post(PS_TILE, BLEND_ALPHA, &post, viewport, 0);
}

static void d3d9_scene_begin(void)
{
   static const float none[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   d3d9_target_t *targets[3];
   unsigned i;

   d3d9_enter();
   for (i = 0; i < 3; i++)
      targets[i] = &dx.colour[i];
   d3d9_targets(targets, 3, NULL);
   d3d9_clear(none);
}

static void d3d9_scene_fog(const rhi_post_t *fog, const rhi_rect_t *viewport)
{
   rhi_post_t p = *fog;

   if (viewport->width <= 0 || viewport->height <= 0)
      return;
   p.b[2] = p.b[2] != 0.0f ? 1.0f / p.b[2] : 1e9f;
   p.b[3] = p.b[3] != 0.0f ? 1.0f / p.b[3] : 1e9f;
   /* the rows of the scene are in the order the viewport counts them */
   d3d9_scissor(viewport->x, viewport->y, viewport->width, viewport->height);
   d3d9_post(PS_FOG, BLEND_NONE, &p, viewport, 0);
}

/* Between two targets of the same size. Depth cannot be copied in a scene. */
static void d3d9_copy(IDirect3DSurface9 *from, IDirect3DSurface9 *to)
{
   if (dx.in_scene)
      IDirect3DDevice9_EndScene(dx.device);
   dx.in_scene = false;
   IDirect3DDevice9_StretchRect(dx.device, from, NULL, to, NULL, D3DTEXF_NONE);
}

static void d3d9_scene_pass(enum rhi_pass pass)
{
   d3d9_target_t *targets[4];
   unsigned count = 0;
   bool los;

   if (pass == RHI_PASS_COLOUR)
      dx.los_drawn = dx.los_frames && dx.distance[1].surface;
   los = dx.los_drawn;
   /* the last pass starts from what the opaque polygons left */
   if (pass == RHI_PASS_TRANS1)
   {
      d3d9_textures_none();
      IDirect3DDevice9_SetDepthStencilSurface(dx.device, NULL);
      d3d9_copy(dx.depth[0], dx.depth[1]);
      if (los)
         d3d9_copy(dx.distance[0].surface, dx.distance[1].surface);
   }
   dx.pass        = pass;
   dx.scene_depth = pass == RHI_PASS_TRANS2;
   if (pass == RHI_PASS_COLOUR)
   {
      static const float none[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

      if (los)
      {
         targets[0] = &dx.distance[0];
         d3d9_targets(targets, 1, NULL);
         d3d9_clear(none);
      }
      targets[count++] = &dx.colour[0];
      targets[count++] = &dx.colour[1];
      targets[count++] = &dx.colour[2];
   }
   else
      targets[count++] = &dx.colour[pass];
   d3d9_targets(targets, count, dx.depth[dx.scene_depth]);
   if (los)
      IDirect3DDevice9_SetRenderTarget(dx.device, 3, dx.distance[dx.scene_depth].surface);
   if (pass == RHI_PASS_COLOUR)
      IDirect3DDevice9_Clear(dx.device, 0, NULL, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 0.0f, 0);
   d3d9_blend(BLEND_NONE);
}

static void d3d9_scene_view(const rhi_view_t *view, const rhi_rect_t *viewport)
{
   const float *p = view->projection;
   float (*c)[4]  = dx.ps_view;
   unsigned i;

   for (i = 0; i < 4; i++)
   {
      dx.vs_view[i][0] = p[i];
      dx.vs_view[i][1] = p[4 + i];
      dx.vs_view[i][2] = p[8 + i];
      dx.vs_view[i][3] = p[12 + i];
   }
   dx.vs_view[7][2] = view->spot_range[2];
   dx.vs_view[7][3] = -view->fog_params[3];
   if (viewport->width > 0 && viewport->height > 0)
   {
      dx.view_rect = *viewport;
      d3d9_viewport(dx.vs_view[8], viewport, true);
   }
   memcpy(c[0], view->fog_colour, sizeof(c[0]));
   memcpy(c[1], view->fog_params, sizeof(c[1]));
   c[2][0] = view->spot_ellipse[0];
   c[2][1] = view->spot_ellipse[1];
   c[2][2] = view->spot_ellipse[2] != 0.0f ? 1.0f / view->spot_ellipse[2] : 1e9f;
   c[2][3] = view->spot_ellipse[3] != 0.0f ? 1.0f / view->spot_ellipse[3] : 1e9f;
   c[3][0] = view->spot_range[0];
   c[3][1] = view->spot_range[1] < 0.0f ? -view->spot_range[1] : view->spot_range[1];
   c[3][2] = 1.0f / (1.0f + c[3][1]);
   c[3][3] = view->spot_range[1] != 0.0f ? 1.0f : 0.0f;
   memcpy(c[4], view->spot_colour, sizeof(c[4]));
   c[4][3] = view->spot_colour[3] > 0.0f ? 1.0f : 0.0f;
   memcpy(c[5], view->spot_fog_colour, sizeof(c[5]));
   memcpy(c[6], view->sun_vector, sizeof(c[6]));
   c[7][0] = view->misc[0];
   c[7][1] = p[14];
   c[7][2] = view->spot_range[3] > 0.0f ? 1.0f : 1e9f;
   c[7][3] = dx.pass == RHI_PASS_COLOUR ? 1.0f : 0.0f;
   dx.view_set = false;
}

/* The rows that make a component from a texel's nibbles, highest first */
static void d3d9_decode(float (*rows)[4], unsigned format)
{
   unsigned i;

   memset(rows, 0, 5 * sizeof(*rows));
   rows[4][1] = 1.0f;
   if (format == 7)             /* RGBA4 */
   {
      for (i = 0; i < 4; i++)
         rows[i][i] = 1.0f / 15.0f;
   }
   else if (format && format <= 4)      /* L4A4 and A4L4, low or high byte */
   {
      unsigned byte = format >= 3 ? 0 : 2;

      for (i = 0; i < 3; i++)
         rows[i][byte + (format & 1)] = 1.0f / 15.0f;
      rows[3][byte + 1 - (format & 1)] = 1.0f / 15.0f;
   }
   else if (format == 5 || format == 6) /* L8, low or high byte */
   {
      unsigned byte = format == 6 ? 0 : 2;

      for (i = 0; i < 4; i++)
      {
         rows[i][byte]     = 16.0f / 255.0f;
         rows[i][byte + 1] = 1.0f / 255.0f;
      }
      rows[4][0] = 1.0f;
   }
   else if (format >= 8)                /* L4, one of four nibbles; there is nothing past those */
   {
      for (i = 0; i < 4 && format < 12; i++)
         rows[i][11 - format] = 1.0f / 15.0f;
      rows[4][0] = 1.0f;
   }
}

static void d3d9_draw_constants(const rhi_draw_t *draw)
{
   static const float exponent[4] = { 8.0f, 16.0f, 32.0f, 64.0f };
   static const float factor[4]   = { 1.6f, 1.6f, 2.4f, 3.2f };
   static const float micro[4]    = { 2.0f, 4.0f, 16.0f, 256.0f };
   float c[PS_DRAW_COUNT][4];
   uint32_t bits  = draw->bits[0];
   float width    = (float)(draw->bits[2] & 0xFFFFu);
   float height   = (float)(draw->bits[2] >> 16);
   float ambient  = dx.ps_view[7][0];
   unsigned shine = (bits >> RHI_SHININESS_SHIFT) & 3u;
   unsigned id    = (bits >> RHI_MICRO_ID_SHIFT) & 7u;
   unsigned lod   = (bits >> RHI_MICRO_LOD_SHIFT) & 3u;
   unsigned wrap_u = (bits >> RHI_WRAP_U_SHIFT) & 3u;
   unsigned wrap_v = (bits >> RHI_WRAP_V_SHIFT) & 3u;
   unsigned smallest = (draw->bits[2] & 0xFFFFu) < (draw->bits[2] >> 16) ? (draw->bits[2] & 0xFFFFu) : (draw->bits[2] >> 16);
   int levels;

   memset(c, 0, sizeof(c));
   c[0][0] = draw->params[2];
   c[0][1] = draw->params[3];
   c[0][2] = dx.pass == RHI_PASS_COLOUR ? 1.0f : 0.0f;
   c[0][3] = (bits & RHI_BIT_LIGHTING) ? 1.0f : 0.0f;
   c[1][0] = (bits & RHI_BIT_FIXED_SHADING) ? 1.0f : 0.0f;
   c[1][1] = (bits & RHI_BIT_SPECULAR) && (bits & RHI_BIT_LIGHTING) ? 1.0f : 0.0f;
   c[1][2] = (bits & RHI_BIT_SMOOTH_SHADING) ? 1.0f : 0.0f;
   c[1][3] = exponent[shine];
   c[2][0] = 1.0f;
   c[2][2] = factor[shine];
   if (dx.vs_view[7][2] > 0.0f && !(bits & RHI_BIT_LIGHTING))
   {
      /* luminous polygons on step 1.5 */
      c[2][0] = (bits & RHI_BIT_FIXED_SHADING) ? 1.0f + ambient : 1.5f;
      c[2][1] = (bits & RHI_BIT_FIXED_SHADING) ? 1.0f : 0.0f;
   }
   if (bits & RHI_BIT_TEXTURED)
   {
      c[3][0] = (bits & RHI_BIT_ALPHA_TEST) ? 1.0f : 0.0f;
      c[3][1] = (bits & RHI_BIT_TEXTURE_ALPHA) ? 1.0f : 0.0f;
      c[3][2] = (bits & RHI_BIT_INVERTED) ? 1.0f : 0.0f;
      /* the Real3D generates levels down to 2 texels */
      for (levels = -2; smallest; smallest >>= 1)
         levels++;
      c[3][3] = levels > 0 ? (float)levels : 0.0f;
      c[4][0] = (float)(draw->bits[1] & 0xFFFFu);
      c[4][1] = (float)(draw->bits[1] >> 16);
      c[4][2] = width;
      c[4][3] = height;
      c[5][0] = wrap_u == 0 ? 1.0f : 0.0f;
      c[5][1] = wrap_v == 0 ? 1.0f : 0.0f;
      c[5][2] = wrap_u > 1 ? 1.0f : 0.0f;
      c[5][3] = wrap_v > 1 ? 1.0f : 0.0f;
      c[6][0] = (float)((id & 2) * 64);
      c[6][1] = (float)((id & 1) * 128 + (id >= 4 ? 256 : 0));
      c[6][2] = width / 128.0f * micro[lod];
      c[6][3] = height / 128.0f * micro[lod];
      c[7][0] = 0.5f / (float)(1u << lod);
   }
   d3d9_decode(&c[8], (bits >> RHI_FORMAT_SHIFT) & 15u);
   if (bits & RHI_BIT_LAYERED)
      c[12][1] = 1.0f + 1.0f / 512.0f;
   if (dx.draw_set && !memcmp(c, dx.ps_draw, sizeof(c)))
      return;
   memcpy(dx.ps_draw, c, sizeof(c));
   IDirect3DDevice9_SetPixelShaderConstantF(dx.device, PS_DRAW, c[0], PS_DRAW_COUNT);
   dx.draw_set = true;
}

static void d3d9_scene_draw(const rhi_draw_t *draw, unsigned first, unsigned count)
{
   unsigned ram    = first >= RHI_ROM_VERTS;
   uint32_t bits   = draw->bits[0];
   unsigned shader = PS_SCENE;
   float params[4];

   if (count < 3)
      return;
   if (ram)
      first -= RHI_ROM_VERTS;
   if (bits & RHI_BIT_TEXTURED)
   {
      unsigned page = (bits & RHI_BIT_PAGE) ? 1 : 0;

      shader = PS_SCENE + (((bits >> RHI_FORMAT_SHIFT) & 15u) ? 3 : 1) + ((bits & RHI_BIT_MICROTEXTURE) ? 1 : 0);
      if (dx.bound_textures[0] != (IDirect3DBaseTexture9 *)dx.bank[page])
      {
         d3d9_texture(0, dx.bank[page], false, true);
         d3d9_texture(1, dx.bank[1 - page], false, true);
      }
   }
   d3d9_shaders(VS_SCENE, shader);
   d3d9_depth_state(true, dx.pass != RHI_PASS_COLOUR, (bits & RHI_BIT_LAYERED) != 0, (bits & RHI_BIT_NO_LOS) != 0);
   if (!dx.view_set)
   {
      IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 0, dx.vs_view[0], 4);
      IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 8, dx.vs_view[8], 1);
      IDirect3DDevice9_SetPixelShaderConstantF(dx.device, PS_VIEW, dx.ps_view[0], PS_VIEW_COUNT);
      d3d9_scissor(dx.view_rect.x, dx.view_rect.y, dx.view_rect.width, dx.view_rect.height);
      dx.view_set = true;
      dx.draw_set = false;
   }
   memcpy(params, dx.vs_view[7], sizeof(params));
   params[0] = 1.0f / draw->params[0];
   params[1] = draw->params[1];
   params[2] = (bits & RHI_BIT_TRANSLATOR_MAP) ? 16.0f : 1.0f;
   IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 4, draw->model, 3);
   IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 7, params, 1);
   d3d9_draw_constants(draw);
   d3d9_vertices(dx.vertices[ram], sizeof(rhi_vertex_t));
   IDirect3DDevice9_DrawPrimitive(dx.device, D3DPT_TRIANGLELIST, first, count / 3);
}

static void d3d9_los_request(unsigned slot, uint32_t position)
{
   d3d9_target_t *from = &dx.distance[dx.scene_depth];
   rhi_post_t post;
   rhi_rect_t rect;
   RECT at, here;

   if (!dx.los_target)
      return;
   dx.los_frames = LOS_FRAMES;
   if (!from->surface && (!d3d9_target_make(&dx.distance[0], D3DFMT_R32F, dx.config.main_size)
            || !d3d9_target_make(&dx.distance[1], D3DFMT_R32F, dx.config.main_size)))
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
   d3d9_targets(&from, 1, dx.depth[dx.scene_depth]);
   IDirect3DDevice9_StretchRect(dx.device, from->surface, &at, dx.los.surface, &here, D3DTEXF_NONE);
   /* where the stencil bit is set the pixel turns negative, for as long as it
    * takes to copy it */
   d3d9_post_init(&post);
   d3d9_whole(&rect, dx.config.main_size);
   d3d9_scissor((int)at.left, (int)at.top, 1, 1);
   d3d9_depth_state(true, true, false, true);
   d3d9_state(D3DRS_ZENABLE, D3DZB_FALSE);
   d3d9_state(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
   d3d9_state(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
   {
      float vs[3][4];

      d3d9_shaders(VS_POST, PS_LOS);
      d3d9_viewport(vs[0], &rect, false);
      memcpy(vs[1], post.rect, sizeof(vs[1]));
      memcpy(vs[2], post.uv, sizeof(vs[2]));
      IDirect3DDevice9_SetVertexShaderConstantF(dx.device, 8, vs[0], 3);
      d3d9_vertices(dx.corners, 2 * sizeof(float));
      IDirect3DDevice9_DrawPrimitive(dx.device, D3DPT_TRIANGLESTRIP, 0, 2);
   }
   dx.bound_ds = ~0u;
   dx.view_set = false;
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
   memcpy(value, map.pBits, sizeof(value));
   IDirect3DSurface9_UnlockRect(dx.los_staging[slot]);
   *depth   = value[0];
   *stencil = value[1] < 0.0f ? 0x80 : 0;
   return true;
}

static void d3d9_scene_end(void)
{
   rhi_post_t post;
   rhi_rect_t rect;
   unsigned i;

   d3d9_main_open();
   d3d9_whole(&rect, dx.config.main_size);
   d3d9_post_init(&post);
   post.a[0] = (float)(rect.height - 1);
   for (i = 0; i < 3; i++)
      d3d9_texture(i, dx.colour[i].texture, false, false);
   d3d9_post(PS_COMPOSITE, BLEND_PREMULTIPLIED, &post, &rect, dx.config.main_size);
}

static void d3d9_resolve(const rhi_post_t *post)
{
   d3d9_target_t *t = &dx.outputs[dx.output];
   rhi_post_t p     = *post;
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
   d3d9_texture(0, dx.main.texture, false, false);
   d3d9_post(PS_RESOLVE, BLEND_NONE, &p, &rect, dx.config.main_size);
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
   d3d9_depth_state(false, false, false, false);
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
   for (i = 1; i < 4; i++)
   {
      if (i < 3 || dx.los_target)
         IDirect3DDevice9_SetRenderTarget(dx.device, i, NULL);
   }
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
   unsigned i;

   for (i = 0; i < 3; i++)
      d3d9_target_free(&dx.colour[i]);
   for (i = 0; i < 2; i++)
   {
      d3d9_target_free(&dx.distance[i]);
      RELEASE(IDirect3DSurface9, dx.depth[i]);
   }
   d3d9_target_free(&dx.main);
}

static bool d3d9_sized_make(void)
{
   unsigned samples = (unsigned)dx.config.supersampling;
   uint32_t size    = dx.config.main_size;
   unsigned i;

   for (i = 0; i < 3; i++)
   {
      if (!d3d9_target_make(&dx.colour[i], D3DFMT_A8R8G8B8, size))
         return false;
   }
   for (i = 0; i < 2; i++)
   {
      if (FAILED(IDirect3DDevice9_CreateDepthStencilSurface(dx.device, RHI_X(size), RHI_Y(size), D3DFMT_D24S8,
                  D3DMULTISAMPLE_NONE, 0, FALSE, &dx.depth[i], NULL)))
         return false;
   }
   if (dx.config.resolve)
   {
      if (samples < 1)
         samples = 1;
      if (samples > 8 || !d3d9_target_make(&dx.main, D3DFMT_X8R8G8B8, size)
            || !d3d9_ps_make(PS_RESOLVE, "resolve_ps", 0, 0, 0, samples))
         return false;
   }
   return d3d9_ps_make(PS_TILE, "tile_ps", 0, 0, dx.config.tile_filter == 2 ? 0 : (unsigned)dx.config.tile_filter, 1);
}

static bool d3d9_configure(const rhi_config_t *config)
{
   unsigned i;
   bool ok;

   d3d9_enter();
   d3d9_unbind();
   d3d9_targets_free();
   dx.config   = *config;
   dx.bound_ps = NULL;
   for (i = 0; i < 4; i++)
      dx.los_pending[i] = false;
   dx.los_frames = 0;
   dx.los_drawn  = false;
   ok            = d3d9_sized_make();
   d3d9_done();
   return ok;
}

static unsigned d3d9_caps(void)
{
   return RHI_CAP_CLIP_Y_UP;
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
   for (i = 0; i < 2; i++)
   {
      RELEASE(IDirect3DTexture9, dx.tiles[i]);
      RELEASE(IDirect3DTexture9, dx.bank[i]);
      RELEASE(IDirect3DTexture9, dx.bank_staging[i]);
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
   memset(&dx, 0, sizeof(dx));
}

/* What does not depend on the size of the picture */
static bool d3d9_make(void)
{
   static const uint32_t white      = 0xFFFFFFFFu;
   static const float corners[4][2] = { { 0.0f, 0.0f }, { 0.0f, 1.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f } };
   void *to                         = NULL;
   unsigned i;

   if (!d3d9_vs_make(VS_SCENE, "scene_vs") || !d3d9_vs_make(VS_POST, "post_vs") || !d3d9_vs_make(VS_UI, "ui_vs")
         || !d3d9_ps_make(PS_SCENE, "scene_ps", 0, 0, 0, 1) || !d3d9_ps_make(PS_SCENE + 1, "scene_ps", 1, 0, 0, 1)
         || !d3d9_ps_make(PS_SCENE + 2, "scene_ps", 1, 1, 0, 1) || !d3d9_ps_make(PS_SCENE + 3, "scene_ps", 2, 0, 0, 1)
         || !d3d9_ps_make(PS_SCENE + 4, "scene_ps", 2, 1, 0, 1) || !d3d9_ps_make(PS_FOG, "fog_ps", 0, 0, 0, 1)
         || !d3d9_ps_make(PS_COMPOSITE, "composite_ps", 0, 0, 0, 1) || !d3d9_ps_make(PS_LOS, "los_ps", 0, 0, 0, 1)
         || !d3d9_ps_make(PS_UI, "ui_ps", 0, 0, 0, 1) || !d3d9_layouts_make())
      return false;
   for (i = 0; i < 2; i++)
   {
      if (!d3d9_vertices_make(&dx.vertices[i], (i ? RHI_RAM_VERTS : RHI_ROM_VERTS) * (unsigned)sizeof(rhi_vertex_t), i != 0)
            || !d3d9_texture_make(&dx.tiles[i], RHI_TILE_WIDTH, RHI_TILE_HEIGHT)
            || FAILED(IDirect3DDevice9_CreateTexture(dx.device, RHI_BANK_WIDTH, RHI_BANK_HEIGHT, RHI_BANK_LEVELS, 0,
                  D3DFMT_A8L8, D3DPOOL_DEFAULT, &dx.bank[i], NULL))
            || FAILED(IDirect3DDevice9_CreateTexture(dx.device, RHI_BANK_WIDTH, RHI_BANK_HEIGHT, RHI_BANK_LEVELS, 0,
                  D3DFMT_A8L8, D3DPOOL_SYSTEMMEM, &dx.bank_staging[i], NULL)))
         return false;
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
      if (!d3d9_target_make(&dx.los, D3DFMT_R32F, RHI_PACK(2, 1)))
         return false;
      for (i = 0; i < 4; i++)
      {
         if (FAILED(IDirect3DDevice9_CreateOffscreenPlainSurface(dx.device, 2, 1, D3DFMT_R32F, D3DPOOL_SYSTEMMEM,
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
   if (!iface->D3DCompile)
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: the frontend has found no shader compiler (d3dcompiler_47.dll).\n");
      return false;
   }
   dx.iface  = iface;
   dx.log    = log;
   dx.device = iface->device;
   dx.made   = true;
   d3d9_enter();
   memset(&caps, 0, sizeof(caps));
   ok = SUCCEEDED(IDirect3DDevice9_GetDeviceCaps(dx.device, &caps))
      && caps.PixelShaderVersion >= D3DPS_VERSION(3, 0) && caps.VertexShaderVersion >= D3DVS_VERSION(3, 0)
      && caps.NumSimultaneousRTs >= 3 && caps.MaxTextureWidth >= RHI_BANK_WIDTH;
   if (!ok)
      log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 9: the device has no shader model 3.0 with three targets.\n");
   dx.los_target = caps.NumSimultaneousRTs >= 4;
   if (ok && !dx.los_target)
      log(RETRO_LOG_WARN, "[Supermodel] Direct3D 9: fewer than four targets, the line of sight is not read back.\n");
   ok = ok && d3d9_make();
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
