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
 * rhi_d3d11.c
 *
 * The renderer on Direct3D 11, feature level 10.0 and up. The shaders are DXBC,
 * kept in shaders/dxbc.h; nothing is compiled at run time.
 *
 * The device's one immediate context belongs to the frontend, which lends it
 * by turns (version 2 of the interface). It is taken when a frame first needs
 * it, not while the machine is emulated, and given back before the frame is
 * handed over. With version 1 there are no turns, and the frame is what is
 * left bound to the pixel shader's slot 0.
 */

#include <stdlib.h>
#include <string.h>
#include <retro_miscellaneous.h>

#define COBJMACROS
#define CINTERFACE
#include "rhi.h"
#include <libretro_d3d11.h>

#include "shaders/dxbc.h"

#define MAX_OUTPUTS  8
#define DYNAMIC_SIZE (1u << 20)        /* overlay vertices, and as many bytes of indices */

#define RELEASE(type, object) \
   do { if (object) { type##_Release(object); (object) = NULL; } } while (0)

typedef struct d3d11_target
{
   ID3D11Texture2D *texture;
   ID3D11RenderTargetView *rtv;
   ID3D11ShaderResourceView *srv;
   uint32_t size;
} d3d11_target_t;

enum
{
   PS_SCENE = 0,
   PS_QUAD,
   PS_MODEL2,
   PS_NAMCO22,                  /* these once rhi_config_t.namco22 was set */
   PS_NAMCO22_MIX,
   PS_FOG,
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
   VS_QUAD,
   VS_MODEL2,
   VS_NAMCO22,
   VS_POST,
   VS_UI,
   VS_COUNT
};

enum
{
   BLEND_NONE = 0,
   BLEND_ALPHA,
   BLEND_PREMULTIPLIED,
   BLEND_COLOUR,                /* as BLEND_ALPHA, with no alpha written */
   BLEND_ONLY_ALPHA,            /* and nothing but that, as it is */
   BLEND_COUNT
};

/* depth and stencil: 0 and 1 the scene's, for what is layered, and none */
#define DS_NONE  2
#define DS_COUNT 3

static struct
{
   const struct retro_hw_render_interface_d3d11 *iface;
   retro_log_printf_t log;
   ID3D11Device *device;
   ID3D11DeviceContext *context;

   ID3D11VertexShader *vs[VS_COUNT];
   ID3D11PixelShader *ps[PS_COUNT];
   ID3D11InputLayout *layout[2];                /* rhi_vertex_t, rhi_ui_vertex_t */
   ID3D11DepthStencilState *ds[DS_COUNT];
   ID3D11BlendState *blend[BLEND_COUNT];
   ID3D11RasterizerState *raster;
   ID3D11SamplerState *nearest, *linear;

   ID3D11Buffer *view_cb, *draw_cb;
   ID3D11Buffer *vertices[2];                   /* rom, ram */
   ID3D11ShaderResourceView *vertices_srv[2];   /* for quads */
   ID3D11Buffer *ui_vertices, *ui_indices;
   ID3D11Buffer *quad_indices;
   ID3D11Texture2D *bank;
   ID3D11ShaderResourceView *bank_srv;
   unsigned namco_pages;                        /* of a bank for those boards, whose shaders are there then. Else 0. */
   ID3D11Texture2D *tiles[2];
   ID3D11ShaderResourceView *tiles_srv[2];
   ID3D11ShaderResourceView *ui_srv[RHI_UI_TEXTURES];

   d3d11_target_t colour;
   d3d11_target_t main;                         /* only with a resolve pass */
   d3d11_target_t outputs[MAX_OUTPUTS];
   d3d11_target_t los;                          /* one pixel for each slot */
   ID3D11Texture2D *los_staging[4];
   ID3D11Texture2D *depth;
   ID3D11DepthStencilView *dsv;
   ID3D11ShaderResourceView *depth_srv, *stencil_srv;

   rhi_config_t config;

   /* what is bound, forgotten when the frontend has had the context */
   ID3D11VertexShader *bound_vs;
   ID3D11PixelShader *bound_ps;
   ID3D11Buffer *bound_vertices;
   ID3D11ShaderResourceView *bound_quads;
   uint32_t bound_ds;

   unsigned output;                             /* index of this frame's */
   uint32_t ui_vertex_used, ui_index_used;
   bool los_pending[4];
   bool held;                                   /* the context is ours */
   bool state_set;                              /* the context has what these objects draw with */
   bool in_frame;
   bool main_begun;
   bool output_begun;
   bool quads;
   bool made;
} dx;

/* --- the context --- */

static void d3d11_state_reset(void)
{
   ID3D11Buffer *cb[2];

   cb[0]             = dx.view_cb;
   cb[1]             = dx.draw_cb;
   dx.bound_vs       = NULL;
   dx.bound_ps       = NULL;
   dx.bound_vertices = NULL;
   dx.bound_quads    = NULL;
   dx.bound_ds       = ~0u;
   ID3D11DeviceContext_ClearState(dx.context);
   ID3D11DeviceContext_VSSetConstantBuffers(dx.context, 0, 2, cb);
   ID3D11DeviceContext_PSSetConstantBuffers(dx.context, 0, 2, cb);
   ID3D11DeviceContext_RSSetState(dx.context, dx.raster);
}

/* Takes the context, for the rest of the frame when there is one */
static void d3d11_enter(void)
{
   if (dx.held)
      return;
   dx.held = true;
   if (dx.iface->interface_version < RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2
         || dx.iface->lock_context(dx.iface->handle) || !dx.state_set)
      d3d11_state_reset();
   dx.state_set = true;
}

static void d3d11_leave(void)
{
   if (!dx.held)
      return;
   dx.held = false;
   if (dx.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2)
      dx.iface->unlock_context(dx.iface->handle);
}

/* After an upload that came between frames */
static void d3d11_done(void)
{
   if (!dx.in_frame)
      d3d11_leave();
}

/* --- objects --- */

static bool d3d11_texture_make(ID3D11Texture2D **out, DXGI_FORMAT format, uint32_t size, unsigned levels,
      unsigned layers, D3D11_USAGE usage, unsigned bind, unsigned cpu, const void *texels, unsigned pitch)
{
   D3D11_TEXTURE2D_DESC desc;
   D3D11_SUBRESOURCE_DATA data;

   desc.Width              = RHI_X(size);
   desc.Height             = RHI_Y(size);
   desc.MipLevels          = levels;
   desc.ArraySize          = layers;
   desc.Format             = format;
   desc.SampleDesc.Count   = 1;
   desc.SampleDesc.Quality = 0;
   desc.Usage              = usage;
   desc.BindFlags          = bind;
   desc.CPUAccessFlags     = cpu;
   desc.MiscFlags          = 0;
   data.pSysMem            = texels;
   data.SysMemPitch        = pitch;
   data.SysMemSlicePitch   = 0;
   return SUCCEEDED(ID3D11Device_CreateTexture2D(dx.device, &desc, texels ? &data : NULL, out));
}

static bool d3d11_srv_make(ID3D11ShaderResourceView **out, ID3D11Texture2D *texture, DXGI_FORMAT format)
{
   D3D11_SHADER_RESOURCE_VIEW_DESC desc;

   desc.Format                    = format;
   desc.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
   desc.Texture2D.MostDetailedMip = 0;
   desc.Texture2D.MipLevels       = 1;
   return SUCCEEDED(ID3D11Device_CreateShaderResourceView(dx.device, (ID3D11Resource *)texture, &desc, out));
}

static void d3d11_target_free(d3d11_target_t *t)
{
   RELEASE(ID3D11RenderTargetView, t->rtv);
   RELEASE(ID3D11ShaderResourceView, t->srv);
   RELEASE(ID3D11Texture2D, t->texture);
   t->size = 0;
}

static bool d3d11_target_make(d3d11_target_t *t, DXGI_FORMAT format, uint32_t size)
{
   d3d11_target_free(t);
   if (!d3d11_texture_make(&t->texture, format, size, 1, 1, D3D11_USAGE_DEFAULT,
            D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, NULL, 0)
         || FAILED(ID3D11Device_CreateRenderTargetView(dx.device, (ID3D11Resource *)t->texture, NULL, &t->rtv))
         || !d3d11_srv_make(&t->srv, t->texture, format))
      return false;
   t->size = size;
   return true;
}

static bool d3d11_buffer_make(ID3D11Buffer **out, unsigned size, unsigned bind, bool dynamic, bool raw)
{
   D3D11_BUFFER_DESC desc;

   desc.ByteWidth           = size;
   desc.Usage               = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
   desc.BindFlags           = bind | (raw ? D3D11_BIND_SHADER_RESOURCE : 0);
   desc.CPUAccessFlags      = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
   desc.MiscFlags           = raw ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : 0;
   desc.StructureByteStride = 0;
   return SUCCEEDED(ID3D11Device_CreateBuffer(dx.device, &desc, NULL, out));
}

static bool d3d11_raw_view_make(ID3D11ShaderResourceView **out, ID3D11Buffer *buffer, unsigned size)
{
   D3D11_SHADER_RESOURCE_VIEW_DESC desc;

   desc.Format                = DXGI_FORMAT_R32_TYPELESS;
   desc.ViewDimension         = D3D11_SRV_DIMENSION_BUFFEREX;
   desc.BufferEx.FirstElement = 0;
   desc.BufferEx.NumElements  = size / 4;
   desc.BufferEx.Flags        = D3D11_BUFFEREX_SRV_FLAG_RAW;
   return SUCCEEDED(ID3D11Device_CreateShaderResourceView(dx.device, (ID3D11Resource *)buffer, &desc, out));
}

static void d3d11_element(D3D11_INPUT_ELEMENT_DESC *e, unsigned location, DXGI_FORMAT format, size_t offset)
{
   e->SemanticName         = "TEXCOORD";
   e->SemanticIndex        = location;
   e->Format               = format;
   e->InputSlot            = 0;
   e->AlignedByteOffset    = (UINT)offset;
   e->InputSlotClass       = D3D11_INPUT_PER_VERTEX_DATA;
   e->InstanceDataStepRate = 0;
}

static bool d3d11_layouts_make(void)
{
   D3D11_INPUT_ELEMENT_DESC e[7];

   d3d11_element(&e[0], 0, DXGI_FORMAT_R32G32B32A32_FLOAT, offsetof(rhi_vertex_t, position));
   d3d11_element(&e[1], 1, DXGI_FORMAT_R32G32B32_FLOAT, offsetof(rhi_vertex_t, normal));
   d3d11_element(&e[2], 2, DXGI_FORMAT_R32G32_FLOAT, offsetof(rhi_vertex_t, tex_coord));
   d3d11_element(&e[3], 3, DXGI_FORMAT_R32_FLOAT, offsetof(rhi_vertex_t, fixed_shade));
   d3d11_element(&e[4], 4, DXGI_FORMAT_R32G32B32_FLOAT, offsetof(rhi_vertex_t, face_normal));
   d3d11_element(&e[5], 5, DXGI_FORMAT_R8G8B8A8_UNORM, offsetof(rhi_vertex_t, colour));
   d3d11_element(&e[6], 6, DXGI_FORMAT_R32_FLOAT, offsetof(rhi_vertex_t, texture_np));
   if (FAILED(ID3D11Device_CreateInputLayout(dx.device, e, 7, dxbc_scene_vert, sizeof(dxbc_scene_vert), &dx.layout[0])))
      return false;
   d3d11_element(&e[0], 0, DXGI_FORMAT_R32G32_FLOAT, offsetof(rhi_ui_vertex_t, x));
   d3d11_element(&e[1], 1, DXGI_FORMAT_R32G32_FLOAT, offsetof(rhi_ui_vertex_t, u));
   d3d11_element(&e[2], 2, DXGI_FORMAT_R8G8B8A8_UNORM, offsetof(rhi_ui_vertex_t, colour));
   return SUCCEEDED(ID3D11Device_CreateInputLayout(dx.device, e, 3, dxbc_ui_vert, sizeof(dxbc_ui_vert), &dx.layout[1]));
}

static bool d3d11_vs_make(unsigned slot, const uint32_t *code, size_t size)
{
   return SUCCEEDED(ID3D11Device_CreateVertexShader(dx.device, code, size, NULL, &dx.vs[slot]));
}

static bool d3d11_ps_make(unsigned slot, const uint32_t *code, size_t size)
{
   RELEASE(ID3D11PixelShader, dx.ps[slot]);
   return SUCCEEDED(ID3D11Device_CreatePixelShader(dx.device, code, size, NULL, &dx.ps[slot]));
}

#define CODE(name) name, sizeof(name)

static bool d3d11_states_make(void)
{
   D3D11_DEPTH_STENCIL_DESC ds;
   D3D11_BLEND_DESC blend;
   D3D11_RASTERIZER_DESC raster;
   D3D11_SAMPLER_DESC sampler;
   unsigned i;

   /* The top stencil bit is the line of sight's: whether the polygon drawn
    * last is to be ignored. The others count the decals on a pixel: only the
    * first one is drawn. */
   for (i = 0; i < DS_COUNT; i++)
   {
      bool layered = i == 1;

      ds.DepthEnable                  = i != DS_NONE;
      ds.DepthWriteMask               = i != DS_NONE ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
      ds.DepthFunc                    = D3D11_COMPARISON_GREATER_EQUAL;
      ds.StencilEnable                = i != DS_NONE;
      ds.StencilReadMask              = layered ? 0x7F : 0x80;
      ds.StencilWriteMask             = layered ? 0x7F : 0x80;
      ds.FrontFace.StencilFailOp      = D3D11_STENCIL_OP_KEEP;
      ds.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
      ds.FrontFace.StencilPassOp      = layered ? D3D11_STENCIL_OP_INCR_SAT : D3D11_STENCIL_OP_REPLACE;
      ds.FrontFace.StencilFunc        = layered ? D3D11_COMPARISON_EQUAL : D3D11_COMPARISON_ALWAYS;
      ds.BackFace                     = ds.FrontFace;
      if (FAILED(ID3D11Device_CreateDepthStencilState(dx.device, &ds, &dx.ds[i])))
         return false;
   }
   blend.AlphaToCoverageEnable  = FALSE;
   blend.IndependentBlendEnable = FALSE;
   for (i = 0; i < 8; i++)
   {
      blend.RenderTarget[i].BlendEnable           = FALSE;
      blend.RenderTarget[i].SrcBlend              = D3D11_BLEND_ONE;
      blend.RenderTarget[i].DestBlend             = D3D11_BLEND_ZERO;
      blend.RenderTarget[i].BlendOp               = D3D11_BLEND_OP_ADD;
      blend.RenderTarget[i].SrcBlendAlpha         = D3D11_BLEND_ONE;
      blend.RenderTarget[i].DestBlendAlpha        = D3D11_BLEND_ZERO;
      blend.RenderTarget[i].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
      blend.RenderTarget[i].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
   }
   if (FAILED(ID3D11Device_CreateBlendState(dx.device, &blend, &dx.blend[BLEND_NONE])))
      return false;
   blend.RenderTarget[0].BlendEnable    = TRUE;
   blend.RenderTarget[0].DestBlend      = D3D11_BLEND_INV_SRC_ALPHA;
   blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
   if (FAILED(ID3D11Device_CreateBlendState(dx.device, &blend, &dx.blend[BLEND_PREMULTIPLIED])))
      return false;
   blend.RenderTarget[0].SrcBlend      = D3D11_BLEND_SRC_ALPHA;
   blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
   if (FAILED(ID3D11Device_CreateBlendState(dx.device, &blend, &dx.blend[BLEND_ALPHA])))
      return false;
   blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL & ~D3D11_COLOR_WRITE_ENABLE_ALPHA;
   if (FAILED(ID3D11Device_CreateBlendState(dx.device, &blend, &dx.blend[BLEND_COLOUR])))
      return false;
   blend.RenderTarget[0].BlendEnable           = FALSE;
   blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
   if (FAILED(ID3D11Device_CreateBlendState(dx.device, &blend, &dx.blend[BLEND_ONLY_ALPHA])))
      return false;

   raster.FillMode              = D3D11_FILL_SOLID;
   raster.CullMode              = D3D11_CULL_NONE;
   raster.FrontCounterClockwise = TRUE;
   raster.DepthBias             = 0;
   raster.DepthBiasClamp        = 0.0f;
   raster.SlopeScaledDepthBias  = 0.0f;
   raster.DepthClipEnable       = TRUE;
   raster.ScissorEnable         = TRUE;
   raster.MultisampleEnable     = FALSE;
   raster.AntialiasedLineEnable = FALSE;
   if (FAILED(ID3D11Device_CreateRasterizerState(dx.device, &raster, &dx.raster)))
      return false;

   sampler.Filter         = D3D11_FILTER_MIN_MAG_MIP_POINT;
   sampler.AddressU       = D3D11_TEXTURE_ADDRESS_CLAMP;
   sampler.AddressV       = D3D11_TEXTURE_ADDRESS_CLAMP;
   sampler.AddressW       = D3D11_TEXTURE_ADDRESS_CLAMP;
   sampler.MipLODBias     = 0.0f;
   sampler.MaxAnisotropy  = 1;
   sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
   sampler.BorderColor[0] = 0.0f;
   sampler.BorderColor[1] = 0.0f;
   sampler.BorderColor[2] = 0.0f;
   sampler.BorderColor[3] = 0.0f;
   sampler.MinLOD         = 0.0f;
   sampler.MaxLOD         = D3D11_FLOAT32_MAX;
   if (FAILED(ID3D11Device_CreateSamplerState(dx.device, &sampler, &dx.nearest)))
      return false;
   sampler.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
   return SUCCEEDED(ID3D11Device_CreateSamplerState(dx.device, &sampler, &dx.linear));
}

/* --- binding --- */

static void d3d11_shaders(unsigned vs, unsigned ps)
{
   if (dx.bound_vs != dx.vs[vs])
   {
      dx.bound_vs = dx.vs[vs];
      ID3D11DeviceContext_VSSetShader(dx.context, dx.bound_vs, NULL, 0);
      if (vs == VS_SCENE || vs == VS_MODEL2 || vs == VS_NAMCO22 || vs == VS_UI)
         ID3D11DeviceContext_IASetInputLayout(dx.context, dx.layout[vs == VS_UI]);
      else
         ID3D11DeviceContext_IASetInputLayout(dx.context, NULL);
      ID3D11DeviceContext_IASetPrimitiveTopology(dx.context, vs == VS_POST
            ? D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   }
   if (dx.bound_ps != dx.ps[ps])
   {
      dx.bound_ps = dx.ps[ps];
      ID3D11DeviceContext_PSSetShader(dx.context, dx.bound_ps, NULL, 0);
   }
}

static void d3d11_depth_state(unsigned state, unsigned reference)
{
   uint32_t key = state << 8 | reference;

   if (key == dx.bound_ds)
      return;
   dx.bound_ds = key;
   ID3D11DeviceContext_OMSetDepthStencilState(dx.context, dx.ds[state], reference);
}

static void d3d11_blend(unsigned state)
{
   static const float factor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

   ID3D11DeviceContext_OMSetBlendState(dx.context, dx.blend[state], factor, 0xFFFFFFFFu);
}

static void d3d11_viewport(const rhi_rect_t *rect)
{
   D3D11_VIEWPORT v;

   v.TopLeftX = (float)rect->x;
   v.TopLeftY = (float)rect->y;
   v.Width    = (float)rect->width;
   v.Height   = (float)rect->height;
   v.MinDepth = 0.0f;
   v.MaxDepth = 1.0f;
   ID3D11DeviceContext_RSSetViewports(dx.context, 1, &v);
}

static void d3d11_scissor(int x, int y, int width, int height)
{
   D3D11_RECT r;

   r.left   = x;
   r.top    = y;
   r.right  = x + width;
   r.bottom = y + height;
   ID3D11DeviceContext_RSSetScissorRects(dx.context, 1, &r);
}

static void d3d11_constants(ID3D11Buffer *buffer, const void *data, size_t size)
{
   D3D11_MAPPED_SUBRESOURCE map;

   if (FAILED(ID3D11DeviceContext_Map(dx.context, (ID3D11Resource *)buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map)))
      return;
   memcpy(map.pData, data, size);
   ID3D11DeviceContext_Unmap(dx.context, (ID3D11Resource *)buffer, 0);
}

/* The textures from t1 on. A target cannot be bound to be read and written:
 * three slots are always set, so what was read before is let go of. */
static void d3d11_textures(ID3D11ShaderResourceView *a, ID3D11ShaderResourceView *b, ID3D11ShaderResourceView *c,
      ID3D11SamplerState *sampler)
{
   ID3D11ShaderResourceView *views[3];
   ID3D11SamplerState *samplers[3];

   views[0]    = a;
   views[1]    = b;
   views[2]    = c;
   samplers[0] = sampler;
   samplers[1] = sampler;
   samplers[2] = sampler;
   ID3D11DeviceContext_PSSetShaderResources(dx.context, 1, 3, views);
   if (sampler)
      ID3D11DeviceContext_PSSetSamplers(dx.context, 1, 3, samplers);
}

static void d3d11_target_bind(d3d11_target_t *t)
{
   d3d11_textures(NULL, NULL, NULL, NULL);
   ID3D11DeviceContext_OMSetRenderTargets(dx.context, 1, &t->rtv, NULL);
   d3d11_scissor(0, 0, (int)RHI_X(t->size), (int)RHI_Y(t->size));
}

static void d3d11_main_open(void)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   d3d11_target_t *t           = dx.config.resolve ? &dx.main : &dx.outputs[dx.output];

   d3d11_enter();
   d3d11_target_bind(t);
   if (!dx.main_begun)
      ID3D11DeviceContext_ClearRenderTargetView(dx.context, t->rtv, black);
   dx.main_begun = true;
   if (!dx.config.resolve)
      dx.output_begun = true;
}

static void d3d11_post_init(rhi_post_t *post)
{
   memset(post, 0, sizeof(*post));
   post->rect[0] = -1.0f;       /* clip space y is up: the first row is at 1 */
   post->rect[1] = 1.0f;
   post->rect[2] = 1.0f;
   post->rect[3] = -1.0f;
   post->uv[2]   = 1.0f;
   post->uv[3]   = 1.0f;
}

static void d3d11_post(unsigned ps, unsigned blend, const rhi_post_t *post, const rhi_rect_t *viewport)
{
   d3d11_shaders(VS_POST, ps);
   d3d11_depth_state(DS_NONE, 0);
   d3d11_blend(blend);
   d3d11_viewport(viewport);
   d3d11_constants(dx.draw_cb, post, sizeof(*post));
   ID3D11DeviceContext_Draw(dx.context, 4, 0);
}

static void d3d11_whole(rhi_rect_t *rect, uint32_t size)
{
   rect->x      = 0;
   rect->y      = 0;
   rect->width  = (int)RHI_X(size);
   rect->height = (int)RHI_Y(size);
}

/* --- uploads --- */

static void d3d11_bank_upload(unsigned page, unsigned level, unsigned x, unsigned y,
      unsigned width, unsigned height, const uint16_t *texels)
{
   D3D11_BOX box;

   box.left   = x;
   box.top    = y;
   box.front  = 0;
   box.right  = x + width;
   box.bottom = y + height;
   box.back   = 1;
   d3d11_enter();
   ID3D11DeviceContext_UpdateSubresource(dx.context, (ID3D11Resource *)dx.bank, dx.config.namco22 ? page : page * RHI_BANK_LEVELS + level, &box,
         texels, RHI_BANK_WIDTH * 2, 0);
   d3d11_done();
}

static bool d3d11_tile_upload(unsigned layer, const uint32_t *texels, unsigned first, unsigned count)
{
   D3D11_BOX box;

   box.left   = 0;
   box.top    = first;
   box.front  = 0;
   box.right  = RHI_TILE_WIDTH;
   box.bottom = first + count;
   box.back   = 1;
   d3d11_enter();
   ID3D11DeviceContext_UpdateSubresource(dx.context, (ID3D11Resource *)dx.tiles[layer], 0, &box, texels + first * RHI_TILE_PITCH,
         RHI_TILE_PITCH * 4, 0);
   d3d11_done();
   return true;
}

static void d3d11_ui_texture(unsigned slot, unsigned width, unsigned height, const uint32_t *texels)
{
   ID3D11Texture2D *texture = NULL;

   if (!width || !height || width > 8192 || height > 8192)
      return;
   RELEASE(ID3D11ShaderResourceView, dx.ui_srv[slot]);
   if (d3d11_texture_make(&texture, DXGI_FORMAT_R8G8B8A8_UNORM, RHI_PACK(width, height), 1, 1, D3D11_USAGE_IMMUTABLE,
            D3D11_BIND_SHADER_RESOURCE, 0, texels, width * 4))
      d3d11_srv_make(&dx.ui_srv[slot], texture, DXGI_FORMAT_R8G8B8A8_UNORM);
   RELEASE(ID3D11Texture2D, texture);           /* the view keeps it */
}

static void d3d11_rom_upload(unsigned first, unsigned count, const void *vertices)
{
   D3D11_BOX box;

   box.left   = first * (UINT)sizeof(rhi_vertex_t);
   box.top    = 0;
   box.front  = 0;
   box.right  = (first + count) * (UINT)sizeof(rhi_vertex_t);
   box.bottom = 1;
   box.back   = 1;
   d3d11_enter();
   ID3D11DeviceContext_UpdateSubresource(dx.context, (ID3D11Resource *)dx.vertices[0], 0, &box, vertices, 0, 0);
   d3d11_done();
}

static void *d3d11_ram_map(void)
{
   D3D11_MAPPED_SUBRESOURCE map;

   d3d11_enter();
   if (FAILED(ID3D11DeviceContext_Map(dx.context, (ID3D11Resource *)dx.vertices[1], 0, D3D11_MAP_WRITE_DISCARD, 0, &map)))
      return NULL;
   return map.pData;
}

static void d3d11_ram_unmap(unsigned count)
{
   (void)count;
   ID3D11DeviceContext_Unmap(dx.context, (ID3D11Resource *)dx.vertices[1], 0);
}

/* --- the frame --- */

static bool d3d11_frame_begin(void)
{
   dx.output = 0;
   if (dx.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2)
   {
      dx.iface->wait_sync_index(dx.iface->handle);
      dx.output = dx.iface->get_sync_index(dx.iface->handle);
   }
   if (dx.output >= MAX_OUTPUTS)
      return false;
   if (dx.outputs[dx.output].size != dx.config.output_size
         && !d3d11_target_make(&dx.outputs[dx.output], DXGI_FORMAT_R8G8B8A8_UNORM, dx.config.output_size))
      return false;
   dx.in_frame       = true;
   dx.main_begun     = false;
   dx.output_begun   = false;
   dx.ui_vertex_used = 0;
   dx.ui_index_used  = 0;
   return true;
}

static void d3d11_frame_end(void)
{
   d3d11_target_t *t           = &dx.outputs[dx.output];
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

   if (!dx.in_frame)
      return;
   d3d11_enter();
   if (!dx.output_begun)
      ID3D11DeviceContext_ClearRenderTargetView(dx.context, t->rtv, black);
   d3d11_textures(NULL, NULL, NULL, NULL);
   ID3D11DeviceContext_OMSetRenderTargets(dx.context, 0, NULL, NULL);
   if (dx.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2)
      dx.iface->set_texture(dx.iface->handle, t->texture);
   else
      ID3D11DeviceContext_PSSetShaderResources(dx.context, 0, 1, &t->srv);
   dx.in_frame = false;
   d3d11_leave();
}

static void d3d11_main_clear(const float *colour)
{
   d3d11_main_open();
   ID3D11DeviceContext_ClearRenderTargetView(dx.context,
         dx.config.resolve ? dx.main.rtv : dx.outputs[dx.output].rtv, colour);
}

static void d3d11_tile_draw(unsigned layer, const rhi_rect_t *viewport)
{
   rhi_post_t post;

   if (viewport->width <= 0 || viewport->height <= 0)
      return;
   d3d11_main_open();
   d3d11_post_init(&post);
   post.a[0] = RHI_TILE_WIDTH;
   post.a[1] = RHI_TILE_HEIGHT;
   post.a[2] = 1.0f / RHI_TILE_WIDTH;
   post.a[3] = 1.0f / RHI_TILE_HEIGHT;
   d3d11_textures(dx.tiles_srv[layer], NULL, NULL, dx.config.tile_filter ? dx.linear : dx.nearest);
   d3d11_post(PS_TILE, BLEND_ALPHA, &post, viewport);
}

static void d3d11_scene_begin(void)
{
   static const float none[4] = { 0.0f, 0.0f, 0.0f, 128.0f / 255.0f };   /* nothing there, and not translucent */

   d3d11_enter();
   d3d11_textures(NULL, NULL, NULL, NULL);
   ID3D11DeviceContext_ClearRenderTargetView(dx.context, dx.colour.rtv, none);
   ID3D11DeviceContext_OMSetRenderTargets(dx.context, 1, &dx.colour.rtv, NULL);
   d3d11_scissor(0, 0, (int)RHI_X(dx.config.main_size), (int)RHI_Y(dx.config.main_size));
}

static void d3d11_scene_fog(const rhi_post_t *fog, const rhi_rect_t *viewport)
{
   if (viewport->width > 0 && viewport->height > 0)
      d3d11_post(PS_FOG, BLEND_NONE, fog, viewport);
}

static void d3d11_scene_pass(void)
{
   ID3D11DeviceContext_ClearDepthStencilView(dx.context, dx.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0);
   d3d11_textures(NULL, NULL, NULL, NULL);
   ID3D11DeviceContext_OMSetRenderTargets(dx.context, 1, &dx.colour.rtv, dx.dsv);
   d3d11_scissor(0, 0, (int)RHI_X(dx.config.main_size), (int)RHI_Y(dx.config.main_size));
   d3d11_blend(BLEND_NONE);
   d3d11_textures(dx.bank_srv, NULL, NULL, dx.nearest);
}

static void d3d11_scene_view(const rhi_view_t *view, const rhi_rect_t *viewport)
{
   rhi_view_t v = *view;

   v.misc[2] = -1.0f;           /* rows are stored from the bottom, and clip space y is up */
   d3d11_constants(dx.view_cb, &v, sizeof(v));
   if (dx.config.quads)
      ID3D11DeviceContext_IASetIndexBuffer(dx.context, dx.quad_indices, DXGI_FORMAT_R16_UINT, 0);
   if (viewport->width > 0 && viewport->height > 0)
      d3d11_viewport(viewport);
}

static void d3d11_scene_draw(const rhi_draw_t *draw, unsigned first, unsigned count)
{
   unsigned ram     = first >= RHI_ROM_VERTS;
   unsigned layered = (draw->bits[0] & RHI_BIT_LAYERED) ? 1 : 0;
   rhi_draw_t d     = *draw;
   unsigned part;

   if (!count)
      return;
   if (ram)
      first -= RHI_ROM_VERTS;
   d3d11_depth_state(layered, !layered && (draw->bits[0] & RHI_BIT_NO_LOS) ? 0x80 : 0);
   if (dx.config.quads)
   {
      d3d11_shaders(VS_QUAD, PS_QUAD);
      if (dx.bound_quads != dx.vertices_srv[ram])
      {
         dx.bound_quads = dx.vertices_srv[ram];
         ID3D11DeviceContext_VSSetShaderResources(dx.context, 2, 1, &dx.bound_quads);
      }
      d.bits[3] = first / 4;
      for (count /= 4; count; count -= part)
      {
         part = MIN(count, RHI_QUADS_PER_DRAW);
         d3d11_constants(dx.draw_cb, &d, sizeof(d));
         ID3D11DeviceContext_DrawIndexed(dx.context, part * 6, 0, 0);
         d.bits[3] += part;
      }
   }
   else
   {
      if (dx.config.namco22)
      {
         d3d11_shaders(VS_NAMCO22, PS_NAMCO22);
         d3d11_blend(draw->bits[0] & RHI_BIT_BLENDED ? BLEND_COLOUR : draw->bits[0] & RHI_BIT_ONLY_ALPHA ? BLEND_ONLY_ALPHA : BLEND_NONE);
      }
      else
         d3d11_shaders(dx.config.model2 ? VS_MODEL2 : VS_SCENE, dx.config.model2 ? PS_MODEL2 : PS_SCENE);
      if (dx.bound_vertices != dx.vertices[ram])
      {
         UINT stride = sizeof(rhi_vertex_t), offset = 0;

         dx.bound_vertices = dx.vertices[ram];
         ID3D11DeviceContext_IASetVertexBuffers(dx.context, 0, 1, &dx.bound_vertices, &stride, &offset);
      }
      d3d11_constants(dx.draw_cb, &d, sizeof(d));
      ID3D11DeviceContext_Draw(dx.context, count, first);
   }
}

static void d3d11_los_request(unsigned slot, uint32_t position)
{
   rhi_post_t post;
   rhi_rect_t rect;

   d3d11_target_bind(&dx.los);
   d3d11_post_init(&post);
   post.a[0]   = (float)RHI_X(position);
   post.a[1]   = (float)RHI_Y(position);
   rect.x      = 0;
   rect.y      = 0;
   rect.width  = 1;
   rect.height = 1;
   d3d11_textures(dx.depth_srv, dx.stencil_srv, NULL, dx.nearest);
   d3d11_post(PS_LOS, BLEND_NONE, &post, &rect);
   ID3D11DeviceContext_CopyResource(dx.context, (ID3D11Resource *)dx.los_staging[slot], (ID3D11Resource *)dx.los.texture);
   dx.los_pending[slot] = true;
}

static bool d3d11_los_result(unsigned slot, float *depth, unsigned *stencil)
{
   D3D11_MAPPED_SUBRESOURCE map;
   uint32_t value[2];

   if (!dx.los_pending[slot])
      return false;
   dx.los_pending[slot] = false;
   d3d11_enter();
   if (FAILED(ID3D11DeviceContext_Map(dx.context, (ID3D11Resource *)dx.los_staging[slot], 0, D3D11_MAP_READ, 0, &map)))
      return false;
   memcpy(value, map.pData, sizeof(value));
   ID3D11DeviceContext_Unmap(dx.context, (ID3D11Resource *)dx.los_staging[slot], 0);
   memcpy(depth, &value[0], sizeof(*depth));
   *stencil = value[1];
   return true;
}

static void d3d11_scene_end(void)
{
   rhi_post_t post;
   rhi_rect_t rect;

   d3d11_main_open();
   d3d11_whole(&rect, dx.config.main_size);
   d3d11_post_init(&post);
   post.a[0] = (float)(rect.height - 1);
   post.a[2] = dx.config.edges ? 1.0f : 0.0f;
   post.a[1] = (float)(rect.width - 1);
   d3d11_textures(dx.colour.srv, dx.config.namco22 ? dx.bank_srv : NULL, NULL, dx.nearest);
   d3d11_post(dx.config.namco22 ? PS_NAMCO22_MIX : PS_COMPOSITE, BLEND_PREMULTIPLIED, &post, &rect);
}

static void d3d11_resolve(const rhi_post_t *post)
{
   rhi_post_t p = *post;
   rhi_rect_t rect;

   if (!dx.config.resolve)
      return;
   if (!dx.main_begun)
      d3d11_main_open();
   d3d11_target_bind(&dx.outputs[dx.output]);
   dx.output_begun = true;
   p.rect[1]       = 1.0f;
   p.rect[3]       = -1.0f;
   d3d11_whole(&rect, dx.config.output_size);
   d3d11_textures(dx.main.srv, NULL, NULL, dx.nearest);
   d3d11_post(PS_RESOLVE, BLEND_NONE, &p, &rect);
}

/* Appends to one of the overlay's buffers. Returns the offset. */
static bool d3d11_append(ID3D11Buffer *buffer, uint32_t *used, const void *data, uint32_t size, UINT *offset)
{
   D3D11_MAPPED_SUBRESOURCE map;

   if (DYNAMIC_SIZE - *used < size + 4
         || FAILED(ID3D11DeviceContext_Map(dx.context, (ID3D11Resource *)buffer, 0,
               *used ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &map)))
      return false;
   memcpy((uint8_t *)map.pData + *used, data, size);
   ID3D11DeviceContext_Unmap(dx.context, (ID3D11Resource *)buffer, 0);
   *offset = *used;
   *used   = (*used + size + 3u) & ~3u;
   return true;
}

static void d3d11_ui_draw(const rhi_ui_t *ui)
{
   UINT stride = sizeof(rhi_ui_vertex_t), vertices = 0, indices = 0;
   rhi_post_t post;

   if (!dx.ui_srv[ui->texture])
      return;
   if (!dx.output_begun)
   {
      if (dx.config.resolve)
      {
         static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

         d3d11_enter();
         d3d11_target_bind(&dx.outputs[dx.output]);
         ID3D11DeviceContext_ClearRenderTargetView(dx.context, dx.outputs[dx.output].rtv, black);
         dx.output_begun = true;
      }
      else
         d3d11_main_open();
   }
   if (!d3d11_append(dx.ui_vertices, &dx.ui_vertex_used, ui->vertices, ui->vertex_count * stride, &vertices)
         || (ui->index_count && !d3d11_append(dx.ui_indices, &dx.ui_index_used, ui->indices,
               ui->index_count * (uint32_t)sizeof(uint16_t), &indices)))
      return;
   d3d11_post_init(&post);
   post.rect[0] = ui->scale[0] * 2.0f;
   post.rect[1] = ui->scale[1] * -2.0f;
   post.rect[2] = ui->offset[0] * 2.0f - 1.0f;
   post.rect[3] = 1.0f - ui->offset[1] * 2.0f;
   d3d11_shaders(VS_UI, PS_UI);
   d3d11_depth_state(DS_NONE, 0);
   d3d11_blend(ui->blend ? BLEND_ALPHA : BLEND_NONE);
   d3d11_viewport(&ui->viewport);
   d3d11_scissor(ui->scissor.x, ui->scissor.y, ui->scissor.width, ui->scissor.height);
   d3d11_constants(dx.draw_cb, &post, sizeof(post));
   d3d11_textures(dx.ui_srv[ui->texture], NULL, NULL, dx.linear);
   dx.bound_vertices = NULL;
   ID3D11DeviceContext_IASetVertexBuffers(dx.context, 0, 1, &dx.ui_vertices, &stride, &vertices);
   if (ui->index_count)
   {
      ID3D11DeviceContext_IASetIndexBuffer(dx.context, dx.ui_indices, DXGI_FORMAT_R16_UINT, indices);
      ID3D11DeviceContext_DrawIndexed(dx.context, ui->index_count, 0, 0);
   }
   else
      ID3D11DeviceContext_Draw(dx.context, ui->vertex_count, 0);
}

/* --- setting up --- */

static void d3d11_targets_free(void)
{
   d3d11_target_free(&dx.colour);
   d3d11_target_free(&dx.main);
   RELEASE(ID3D11ShaderResourceView, dx.depth_srv);
   RELEASE(ID3D11ShaderResourceView, dx.stencil_srv);
   RELEASE(ID3D11DepthStencilView, dx.dsv);
   RELEASE(ID3D11Texture2D, dx.depth);
}

static bool d3d11_bank_make(unsigned pages, unsigned levels)
{
   D3D11_SHADER_RESOURCE_VIEW_DESC desc;

   RELEASE(ID3D11ShaderResourceView, dx.bank_srv);
   RELEASE(ID3D11Texture2D, dx.bank);
   if (!d3d11_texture_make(&dx.bank, DXGI_FORMAT_R16_UINT, RHI_PACK(RHI_BANK_WIDTH, RHI_BANK_HEIGHT), levels, pages,
            D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, NULL, 0))
      return false;
   desc.Format                         = DXGI_FORMAT_R16_UINT;
   desc.ViewDimension                  = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
   desc.Texture2DArray.MostDetailedMip = 0;
   desc.Texture2DArray.MipLevels       = levels;
   desc.Texture2DArray.FirstArraySlice = 0;
   desc.Texture2DArray.ArraySize       = pages;
   return SUCCEEDED(ID3D11Device_CreateShaderResourceView(dx.device, (ID3D11Resource *)dx.bank, &desc, &dx.bank_srv));
}

static bool d3d11_configure(const rhi_config_t *config)
{
   D3D11_DEPTH_STENCIL_VIEW_DESC dsv;
   unsigned i;
   bool ok;

   d3d11_targets_free();
   dx.config              = *config;
   if (config->namco22 && dx.namco_pages != config->namco22
         && (!d3d11_bank_make(config->namco22, 1) || !d3d11_vs_make(VS_NAMCO22, CODE(dxbc_namco22_vert))
            || !d3d11_ps_make(PS_NAMCO22, CODE(dxbc_namco22_frag)) || !d3d11_ps_make(PS_NAMCO22_MIX, CODE(dxbc_namco22_mix_frag))))
      return false;
   dx.namco_pages         = config->namco22;
   dsv.Format             = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
   dsv.ViewDimension      = D3D11_DSV_DIMENSION_TEXTURE2D;
   dsv.Flags              = 0;
   dsv.Texture2D.MipSlice = 0;
   if (!d3d11_target_make(&dx.colour, DXGI_FORMAT_R8G8B8A8_UNORM, config->main_size)
         || !d3d11_texture_make(&dx.depth, DXGI_FORMAT_R32G8X24_TYPELESS, config->main_size, 1, 1, D3D11_USAGE_DEFAULT,
            D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, NULL, 0)
         || FAILED(ID3D11Device_CreateDepthStencilView(dx.device, (ID3D11Resource *)dx.depth, &dsv, &dx.dsv))
         || !d3d11_srv_make(&dx.depth_srv, dx.depth, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS)
         || !d3d11_srv_make(&dx.stencil_srv, dx.depth, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT))
      return false;
   if (config->resolve && !d3d11_target_make(&dx.main, DXGI_FORMAT_R8G8B8A8_UNORM, config->main_size))
      return false;
   if (config->tile_filter == 1)
      ok = d3d11_ps_make(PS_TILE, CODE(dxbc_tile_biquintic_frag));
   else if (config->tile_filter == 3)
      ok = d3d11_ps_make(PS_TILE, CODE(dxbc_tile_bicubic_frag));
   else
      ok = d3d11_ps_make(PS_TILE, CODE(dxbc_tile_frag));
   dx.bound_ps = NULL;
   for (i = 0; i < 4; i++)
      dx.los_pending[i] = false;
   return ok;
}

static unsigned d3d11_caps(void)
{
   return RHI_CAP_CLIP_Y_UP | RHI_CAP_EDGES | RHI_CAP_MODEL2 | RHI_CAP_NAMCO22 | (dx.quads ? RHI_CAP_QUADS : 0);
}

static void d3d11_destroy(void)
{
   unsigned i;

   if (!dx.made)
      return;
   d3d11_enter();
   /* nothing of ours stays bound */
   ID3D11DeviceContext_ClearState(dx.context);
   if (dx.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2)
      dx.iface->set_texture(dx.iface->handle, NULL);
   d3d11_targets_free();
   for (i = 0; i < MAX_OUTPUTS; i++)
      d3d11_target_free(&dx.outputs[i]);
   d3d11_target_free(&dx.los);
   for (i = 0; i < 4; i++)
      RELEASE(ID3D11Texture2D, dx.los_staging[i]);
   for (i = 0; i < RHI_UI_TEXTURES; i++)
      RELEASE(ID3D11ShaderResourceView, dx.ui_srv[i]);
   for (i = 0; i < 2; i++)
   {
      RELEASE(ID3D11ShaderResourceView, dx.tiles_srv[i]);
      RELEASE(ID3D11Texture2D, dx.tiles[i]);
      RELEASE(ID3D11ShaderResourceView, dx.vertices_srv[i]);
      RELEASE(ID3D11Buffer, dx.vertices[i]);
      RELEASE(ID3D11InputLayout, dx.layout[i]);
   }
   RELEASE(ID3D11ShaderResourceView, dx.bank_srv);
   RELEASE(ID3D11Texture2D, dx.bank);
   RELEASE(ID3D11Buffer, dx.ui_vertices);
   RELEASE(ID3D11Buffer, dx.ui_indices);
   RELEASE(ID3D11Buffer, dx.quad_indices);
   RELEASE(ID3D11Buffer, dx.view_cb);
   RELEASE(ID3D11Buffer, dx.draw_cb);
   for (i = 0; i < VS_COUNT; i++)
      RELEASE(ID3D11VertexShader, dx.vs[i]);
   for (i = 0; i < PS_COUNT; i++)
      RELEASE(ID3D11PixelShader, dx.ps[i]);
   for (i = 0; i < DS_COUNT; i++)
      RELEASE(ID3D11DepthStencilState, dx.ds[i]);
   for (i = 0; i < BLEND_COUNT; i++)
      RELEASE(ID3D11BlendState, dx.blend[i]);
   RELEASE(ID3D11RasterizerState, dx.raster);
   RELEASE(ID3D11SamplerState, dx.nearest);
   RELEASE(ID3D11SamplerState, dx.linear);
   d3d11_leave();
   memset(&dx, 0, sizeof(dx));
}

/* What does not depend on the size of the picture */
static bool d3d11_make(void)
{
   static const uint32_t white = 0xFFFFFFFFu;
   unsigned i;

   dx.quads = dx.iface->featureLevel >= D3D_FEATURE_LEVEL_11_0;
   if (!d3d11_vs_make(VS_SCENE, CODE(dxbc_scene_vert)) || !d3d11_vs_make(VS_POST, CODE(dxbc_post_vert))
         || !d3d11_vs_make(VS_UI, CODE(dxbc_ui_vert)) || !d3d11_ps_make(PS_SCENE, CODE(dxbc_scene_frag))
         || !d3d11_ps_make(PS_FOG, CODE(dxbc_fog_frag)) || !d3d11_ps_make(PS_COMPOSITE, CODE(dxbc_composite_frag))
         || !d3d11_ps_make(PS_RESOLVE, CODE(dxbc_resolve_frag)) || !d3d11_ps_make(PS_LOS, CODE(dxbc_los_frag))
         || !d3d11_ps_make(PS_UI, CODE(dxbc_ui_frag))
         || !d3d11_vs_make(VS_MODEL2, CODE(dxbc_model2_vert)) || !d3d11_ps_make(PS_MODEL2, CODE(dxbc_model2_frag)))
      return false;
   if (dx.quads && (!d3d11_vs_make(VS_QUAD, CODE(dxbc_quad_vert)) || !d3d11_ps_make(PS_QUAD, CODE(dxbc_quad_frag))))
      return false;
   if (!d3d11_layouts_make() || !d3d11_states_make())
      return false;

   for (i = 0; i < 2; i++)
   {
      unsigned size = (i ? RHI_RAM_VERTS : RHI_ROM_VERTS) * (unsigned)sizeof(rhi_vertex_t);

      if (!d3d11_buffer_make(&dx.vertices[i], size, D3D11_BIND_VERTEX_BUFFER, i != 0, dx.quads)
            || (dx.quads && !d3d11_raw_view_make(&dx.vertices_srv[i], dx.vertices[i], size)))
         return false;
      if (!d3d11_texture_make(&dx.tiles[i], DXGI_FORMAT_R8G8B8A8_UNORM, RHI_PACK(RHI_TILE_WIDTH, RHI_TILE_HEIGHT), 1, 1,
               D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, NULL, 0)
            || !d3d11_srv_make(&dx.tiles_srv[i], dx.tiles[i], DXGI_FORMAT_R8G8B8A8_UNORM))
         return false;
   }
   if (dx.quads)
   {
      D3D11_MAPPED_SUBRESOURCE map;

      if (!d3d11_buffer_make(&dx.quad_indices, RHI_QUAD_INDICES * sizeof(uint16_t), D3D11_BIND_INDEX_BUFFER, true, false)
            || FAILED(ID3D11DeviceContext_Map(dx.context, (ID3D11Resource *)dx.quad_indices, 0, D3D11_MAP_WRITE_DISCARD, 0, &map)))
         return false;
      rhi_quad_indices((uint16_t *)map.pData);
      ID3D11DeviceContext_Unmap(dx.context, (ID3D11Resource *)dx.quad_indices, 0);
   }
   if (!d3d11_buffer_make(&dx.view_cb, sizeof(rhi_view_t), D3D11_BIND_CONSTANT_BUFFER, true, false)
         || !d3d11_buffer_make(&dx.draw_cb, sizeof(rhi_draw_t), D3D11_BIND_CONSTANT_BUFFER, true, false)
         || !d3d11_buffer_make(&dx.ui_vertices, DYNAMIC_SIZE, D3D11_BIND_VERTEX_BUFFER, true, false)
         || !d3d11_buffer_make(&dx.ui_indices, DYNAMIC_SIZE, D3D11_BIND_INDEX_BUFFER, true, false))
      return false;

   if (!d3d11_bank_make(2, RHI_BANK_LEVELS))
      return false;

   if (!d3d11_target_make(&dx.los, DXGI_FORMAT_R32G32B32A32_UINT, RHI_PACK(1, 1)))
      return false;
   for (i = 0; i < 4; i++)
   {
      if (!d3d11_texture_make(&dx.los_staging[i], DXGI_FORMAT_R32G32B32A32_UINT, RHI_PACK(1, 1), 1, 1,
               D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, NULL, 0))
         return false;
   }
   d3d11_ui_texture(RHI_UI_WHITE, 1, 1, &white);
   return dx.ui_srv[RHI_UI_WHITE] != NULL;
}

static void d3d11_setup(struct retro_hw_render_callback *cb, retro_environment_t env)
{
   /* the frontend keeps a pointer to it */
   static struct retro_hw_render_context_negotiation_interface_d3d11 negotiation;
   struct retro_hw_render_context_negotiation_interface probe;

   probe.interface_type    = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11;
   probe.interface_version = 0;
   if (env(RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT, &probe) && probe.interface_version >= 1)
   {
      negotiation.interface_type               = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11;
      negotiation.interface_version            = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11_VERSION;
      negotiation.max_render_interface_version = RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2;
      env(RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE, (void *)&negotiation);
   }
   cb->context_type  = RETRO_HW_CONTEXT_D3D11;
   cb->version_major = 11;
   cb->version_minor = 0;
}

static bool d3d11_reset(const struct retro_hw_render_callback *cb, retro_environment_t env, retro_log_printf_t log)
{
   const struct retro_hw_render_interface_d3d11 *iface = NULL;

   (void)cb;
   memset(&dx, 0, sizeof(dx));
   if (!env(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D11
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_D3D11_VERSION
         || iface->interface_version > RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2)
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 11: no usable render interface from the frontend.\n");
      return false;
   }
   if (iface->featureLevel < D3D_FEATURE_LEVEL_10_0)
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 11: feature level 10.0 is needed.\n");
      return false;
   }
   dx.iface    = iface;
   dx.log      = log;
   dx.device   = iface->device;
   dx.context  = iface->context;
   dx.bound_ds = ~0u;
   dx.made     = true;
   if (!d3d11_make())
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 11: could not make the renderer's objects.\n");
      d3d11_destroy();
      return false;
   }
   log(RETRO_LOG_INFO, "[Supermodel] Direct3D 11: feature level %x, interface version %u.\n",
         (unsigned)iface->featureLevel, iface->interface_version);
   return true;
}

const rhi_backend_t rhi_backend_d3d11 =
{
   "d3d11",
   "Direct3D 11",
   RETRO_HW_CONTEXT_D3D11,
   d3d11_setup,
   d3d11_reset,
   d3d11_destroy,
   d3d11_configure,
   d3d11_caps,
   d3d11_bank_upload,
   d3d11_tile_upload,
   d3d11_ui_texture,
   d3d11_rom_upload,
   d3d11_ram_map,
   d3d11_ram_unmap,
   d3d11_frame_begin,
   d3d11_frame_end,
   d3d11_main_clear,
   d3d11_tile_draw,
   d3d11_scene_begin,
   d3d11_scene_fog,
   d3d11_scene_pass,
   d3d11_scene_view,
   d3d11_scene_draw,
   d3d11_los_request,
   d3d11_los_result,
   d3d11_scene_end,
   d3d11_resolve,
   d3d11_ui_draw
};
