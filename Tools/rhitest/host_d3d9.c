/*
 * rhitest: a Direct3D 9 frontend. It leaves the device's states as a frontend
 * that draws with it might. It has no shader compiler to give, unless
 * RHITEST_D3DCOMPILER names a library to take D3DCompile from.
 *
 * RHITEST_D3D9_SM2=2x makes the device one of shader model 2 with 512
 * instructions to a pixel, as a GeForce FX is, and RHITEST_D3D9_SM2=2 one with
 * the 64 + 32 that a Radeon 9700 has. Textures may be as large as theirs, 4096
 * and 2048. Both have one target, no texture of odd size that repeats, and draws
 * that end at vertex 65535.
 * What such a device does not have is a complaint: a shader of another model or
 * over its limits, floats to draw to, constants past the last...
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License, version 3 or later.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS
#define CINTERFACE
#include "host.h"
#include <libretro_d3d9.h>

#define SYNC 2

static struct
{
   HWND window;
   IDirect3D9 *d3d;
   IDirect3DDevice9 *device;
   IDirect3DTexture9 *handed;
   struct retro_hw_render_interface_d3d9 iface;
   unsigned index;
   unsigned locks;
   bool used;                   /* the frontend has had the device */
} dx;

/* --- the device as it is lent: what it is asked for is looked at --- */

#define SHADERS 1024

static IDirect3DDevice9Vtbl real, held;
static struct { const void *shader; unsigned version; } made[SHADERS];
static unsigned made_count, version_vs, version_ps;
static unsigned sm2;                    /* instructions to a pixel, 0: whatever the device has */
static unsigned sm2_size;               /* the largest texture */

static void d3d9_look(const DWORD *code, const void *shader, bool pixel)
{
   /* slots of the instructions that take more than one */
   static const unsigned char slots[][2] =
   {
      { D3DSIO_LRP, 2 }, { D3DSIO_DP2ADD, 2 }, { D3DSIO_CRS, 2 }, { D3DSIO_POW, 3 }, { D3DSIO_NRM, 3 },
      { D3DSIO_M4x4, 4 }, { D3DSIO_M4x3, 3 }, { D3DSIO_M3x4, 4 }, { D3DSIO_M3x3, 3 }, { D3DSIO_M3x2, 2 },
      { D3DSIO_SINCOS, 8 }
   };
   unsigned arithmetic = 0, texture = 0, version = (unsigned)(*code & 0xFFFFu), i;
   DWORD temps = 0;
   const DWORD *at;

   for (at = code + 1; (*at & D3DSI_OPCODE_MASK) != D3DSIO_END; at++)
   {
      DWORD op       = *at & D3DSI_OPCODE_MASK;
      unsigned words = (unsigned)((*at & D3DSI_INSTLENGTH_MASK) >> D3DSI_INSTLENGTH_SHIFT);

      if (op == D3DSIO_COMMENT)
      {
         at += (*at & D3DSI_COMMENTSIZE_MASK) >> D3DSI_COMMENTSIZE_SHIFT;
         continue;
      }
      if (op == D3DSIO_TEX || op == D3DSIO_TEXLDL)
         texture++;
      else if (op != D3DSIO_DCL && op != D3DSIO_DEF && op != D3DSIO_NOP)
      {
         arithmetic++;
         for (i = 0; i < sizeof(slots) / sizeof(slots[0]); i++)
         {
            if (slots[i][0] == op)
               arithmetic += slots[i][1] - 1u;
         }
      }
      if (op != D3DSIO_DCL && op != D3DSIO_DEF)
      {
         /* the first operand is what is written; type 0 is a temporary */
         if (words && !(at[1] & (D3DSP_REGTYPE_MASK | D3DSP_REGTYPE_MASK2)))
            temps |= 1u << (at[1] & 31u);
      }
      at += words;
   }
   for (i = 0; temps; temps &= temps - 1)
      i++;
   if (sm2 && (version > (pixel && sm2 == 512 ? 0x0201u : 0x0200u)
            || (pixel && (arithmetic > sm2 || texture > 32 || i > (sm2 == 512 ? 22u : 12u)))
            || (!pixel && (arithmetic > 256 || i > 12))))
   {
      fprintf(stderr, "version %x, %u + %u instructions, %u temporaries: ", version, arithmetic, texture, i);
      host_complain(pixel ? "a pixel shader the device does not have" : "a vertex shader the device does not have");
   }
   /* an address may have been another shader's before a reset */
   for (i = 0; i < made_count && made[i].shader != shader; i++) { }
   if (i == SHADERS)
   {
      host_complain("more shaders than this host keeps count of");
      return;
   }
   if (i == made_count)
      made_count++;
   made[i].shader  = shader;
   made[i].version = version;
}

static unsigned d3d9_version(const void *shader)
{
   unsigned i;

   for (i = 0; i < made_count; i++)
   {
      if (made[i].shader == shader)
         return made[i].version >> 8;
   }
   return 0;
}

static HRESULT WINAPI held_caps(IDirect3DDevice9 *device, D3DCAPS9 *caps)
{
   HRESULT hr = real.GetDeviceCaps(device, caps);

   if (!sm2)
      return hr;
   caps->VertexShaderVersion          = D3DVS_VERSION(2, 0);
   caps->PixelShaderVersion           = D3DPS_VERSION(2, 0);
   caps->MaxVertexShaderConst         = 256;
   caps->PS20Caps.Caps                = 0;
   caps->PS20Caps.DynamicFlowControlDepth = 0;
   caps->PS20Caps.StaticFlowControlDepth  = 0;
   caps->PS20Caps.NumTemps            = sm2 == 512 ? 22 : 12;
   caps->PS20Caps.NumInstructionSlots = sm2 == 512 ? 512 : 96;
   caps->MaxPShaderInstructionsExecuted = sm2 == 512 ? 512 : 96;
   caps->NumSimultaneousRTs           = 1;
   caps->MaxTextureWidth              = sm2_size;
   caps->MaxTextureHeight             = sm2_size;
   caps->TextureCaps                 |= D3DPTEXTURECAPS_POW2 | D3DPTEXTURECAPS_NONPOW2CONDITIONAL;
   caps->DeclTypes                    = 0;
   caps->DevCaps2                    |= D3DDEVCAPS2_STREAMOFFSET;
   caps->MaxVertexIndex               = 0xFFFF;
   if (getenv("RHITEST_D3D9_ALPHA"))
      caps->PrimitiveMiscCaps        &= ~(DWORD)D3DPMISCCAPS_SEPARATEALPHABLEND;
   return hr;
}

static HRESULT WINAPI held_create_vs(IDirect3DDevice9 *device, const DWORD *code, IDirect3DVertexShader9 **out)
{
   HRESULT hr = real.CreateVertexShader(device, code, out);

   if (SUCCEEDED(hr))
      d3d9_look(code, *out, false);
   else
      host_complain("a vertex shader was refused");
   return hr;
}

static HRESULT WINAPI held_create_ps(IDirect3DDevice9 *device, const DWORD *code, IDirect3DPixelShader9 **out)
{
   HRESULT hr = real.CreatePixelShader(device, code, out);

   if (SUCCEEDED(hr))
      d3d9_look(code, *out, true);
   else
      host_complain("a pixel shader was refused");
   return hr;
}

static HRESULT WINAPI held_set_vs(IDirect3DDevice9 *device, IDirect3DVertexShader9 *shader)
{
   version_vs = d3d9_version(shader);
   return real.SetVertexShader(device, shader);
}

static HRESULT WINAPI held_set_ps(IDirect3DDevice9 *device, IDirect3DPixelShader9 *shader)
{
   version_ps = d3d9_version(shader);
   return real.SetPixelShader(device, shader);
}

static HRESULT WINAPI held_texture(IDirect3DDevice9 *device, UINT width, UINT height, UINT levels, DWORD usage,
      D3DFORMAT format, D3DPOOL pool, IDirect3DTexture9 **out, HANDLE *shared)
{
   if (sm2 && (width > sm2_size || height > sm2_size || (format >= D3DFMT_R16F && format <= D3DFMT_A32B32G32R32F)))
   {
      fprintf(stderr, "%ux%u, format %u: ", width, height, (unsigned)format);
      host_complain("a texture the device does not have");
   }
   return real.CreateTexture(device, width, height, levels, usage, format, pool, out, shared);
}

static HRESULT WINAPI held_target(IDirect3DDevice9 *device, DWORD index, IDirect3DSurface9 *surface)
{
   if (sm2 && index)
      host_complain("a second target");
   return real.SetRenderTarget(device, index, surface);
}

static HRESULT WINAPI held_vs_constants(IDirect3DDevice9 *device, UINT first, const float *c, UINT count)
{
   if (sm2 && first + count > 256)
      host_complain("a vertex shader's constant past the last");
   return real.SetVertexShaderConstantF(device, first, c, count);
}

static HRESULT WINAPI held_ps_constants(IDirect3DDevice9 *device, UINT first, const float *c, UINT count)
{
   if (sm2 && first + count > 32)
      host_complain("a pixel shader's constant past the last");
   return real.SetPixelShaderConstantF(device, first, c, count);
}

static HRESULT WINAPI held_decl(IDirect3DDevice9 *device, const D3DVERTEXELEMENT9 *e, IDirect3DVertexDeclaration9 **out)
{
   const D3DVERTEXELEMENT9 *at;

   for (at = e; sm2 && at->Stream != 0xFF; at++)
   {
      if (at->Type > D3DDECLTYPE_SHORT4)
         host_complain("a vertex format the device may not have");
   }
   return real.CreateVertexDeclaration(device, e, out);
}

static void d3d9_look_draw(UINT last)
{
   DWORD stage;

   if (!version_vs || version_vs != version_ps)
      host_complain("a draw with shaders of two models, or without");
   if (sm2 && last > 0xFFFF)
      host_complain("a draw past the last vertex the device counts to");
   for (stage = 0; sm2 && stage < 3; stage++)
   {
      IDirect3DBaseTexture9 *texture = NULL;
      D3DSURFACE_DESC desc;
      DWORD u = 0, v = 0;

      if (FAILED(IDirect3DDevice9_GetTexture(dx.device, stage, &texture)) || !texture)
         continue;
      IDirect3DDevice9_GetSamplerState(dx.device, stage, D3DSAMP_ADDRESSU, &u);
      IDirect3DDevice9_GetSamplerState(dx.device, stage, D3DSAMP_ADDRESSV, &v);
      IDirect3DTexture9_GetLevelDesc((IDirect3DTexture9 *)texture, 0, &desc);
      if (((desc.Width & (desc.Width - 1)) || (desc.Height & (desc.Height - 1)))
            && (u != D3DTADDRESS_CLAMP || v != D3DTADDRESS_CLAMP || IDirect3DBaseTexture9_GetLevelCount(texture) > 1))
         host_complain("a texture of odd size repeats or has levels");
      IDirect3DBaseTexture9_Release(texture);
   }
}

static HRESULT WINAPI held_draw(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type, UINT first, UINT count)
{
   HRESULT hr;

   d3d9_look_draw(type == D3DPT_TRIANGLELIST ? first + count * 3 - 1 : first + count + 1);
   hr = real.DrawPrimitive(device, type, first, count);
   if (FAILED(hr))
      host_complain("a draw failed");
   return hr;
}

static HRESULT WINAPI held_draw_indexed(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type, INT base, UINT lowest,
      UINT vertices, UINT first, UINT count)
{
   HRESULT hr;

   d3d9_look_draw((UINT)base + lowest + vertices - 1);
   hr = real.DrawIndexedPrimitive(device, type, base, lowest, vertices, first, count);
   if (FAILED(hr))
      host_complain("a draw failed");
   return hr;
}

static HRESULT WINAPI held_stretch(IDirect3DDevice9 *device, IDirect3DSurface9 *from, const RECT *at,
      IDirect3DSurface9 *to, const RECT *there, D3DTEXTUREFILTERTYPE filter)
{
   HRESULT hr = real.StretchRect(device, from, at, to, there, filter);

   if (FAILED(hr))
      host_complain("a copy failed");
   return hr;
}

static void d3d9_hold(void)
{
   const char *model = getenv("RHITEST_D3D9_SM2");

   sm2      = !model ? 0 : !strcmp(model, "2x") ? 512 : 64;
   sm2_size = sm2 == 512 ? 4096 : 2048;
   real     = held = *dx.device->lpVtbl;
   held.GetDeviceCaps            = held_caps;
   held.CreateVertexShader       = held_create_vs;
   held.CreatePixelShader        = held_create_ps;
   held.SetVertexShader          = held_set_vs;
   held.SetPixelShader           = held_set_ps;
   held.CreateTexture            = held_texture;
   held.SetRenderTarget          = held_target;
   held.SetVertexShaderConstantF = held_vs_constants;
   held.SetPixelShaderConstantF  = held_ps_constants;
   held.CreateVertexDeclaration  = held_decl;
   held.DrawPrimitive            = held_draw;
   held.DrawIndexedPrimitive     = held_draw_indexed;
   held.StretchRect              = held_stretch;
   dx.device->lpVtbl = &held;
}

static bool d3d9_request(struct retro_hw_render_callback *cb)
{
   return cb->context_type == RETRO_HW_CONTEXT_D3D9;
}

static bool d3d9_lock(void *handle)
{
   bool used = dx.used;
   (void)handle;
   dx.locks++;
   dx.used = false;
   return used;
}

static void d3d9_unlock(void *handle)
{
   (void)handle;
   if (!dx.locks--)
      host_complain("the device was given back twice");
}

static void d3d9_set_texture(void *handle, LPDIRECT3DTEXTURE9 texture)
{
   (void)handle;
   if (!dx.locks)
      host_complain("set_texture without the device");
   dx.handed = texture;
}

static unsigned d3d9_get_sync_index(void *handle)
{
   (void)handle;
   return dx.index;
}

static unsigned d3d9_get_sync_index_mask(void *handle)
{
   (void)handle;
   return (1u << SYNC) - 1;
}

static void d3d9_wait_sync_index(void *handle)
{
   (void)handle;
   if (dx.locks)
      host_complain("wait_sync_index with the device held");
}

/* What a frontend might have been doing */
static void d3d9_disturb(void)
{
   unsigned i;
   dx.used = true;
   for (i = 0; i < 4; i++)
   {
      IDirect3DDevice9_SetTexture(dx.device, i, NULL);
      IDirect3DDevice9_SetSamplerState(dx.device, i, D3DSAMP_ADDRESSU, D3DTADDRESS_MIRROR);
      IDirect3DDevice9_SetSamplerState(dx.device, i, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
      IDirect3DDevice9_SetSamplerState(dx.device, i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
   }
   IDirect3DDevice9_SetRenderState(dx.device, D3DRS_CULLMODE, D3DCULL_CW);
   IDirect3DDevice9_SetRenderState(dx.device, D3DRS_ALPHABLENDENABLE, TRUE);
   IDirect3DDevice9_SetRenderState(dx.device, D3DRS_SRCBLEND, D3DBLEND_ZERO);
   IDirect3DDevice9_SetRenderState(dx.device, D3DRS_ALPHATESTENABLE, TRUE);
   IDirect3DDevice9_SetRenderState(dx.device, D3DRS_ALPHAFUNC, D3DCMP_GREATER);
   IDirect3DDevice9_SetRenderState(dx.device, D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED);
   IDirect3DDevice9_SetRenderState(dx.device, D3DRS_ZFUNC, D3DCMP_NEVER);
   IDirect3DDevice9_SetRenderState(dx.device, D3DRS_STENCILFUNC, D3DCMP_NEVER);
   IDirect3DDevice9_SetVertexShader(dx.device, NULL);
   IDirect3DDevice9_SetPixelShader(dx.device, NULL);
   IDirect3DDevice9_SetStreamSource(dx.device, 0, NULL, 0, 0);
   IDirect3DDevice9_SetIndices(dx.device, NULL);
}

static bool d3d9_open(unsigned max_width, unsigned max_height)
{
   const char *compiler = getenv("RHITEST_D3DCOMPILER");
   D3DPRESENT_PARAMETERS pp;
   union { void *p; retro_d3d9_compile_t f; } compile;
   void *library;
   (void)max_width;
   (void)max_height;
   dx.window = CreateWindowA("STATIC", "rhitest", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
   dx.d3d    = Direct3DCreate9(D3D_SDK_VERSION);
   if (!dx.window || !dx.d3d)
      return false;
   memset(&pp, 0, sizeof(pp));
   pp.Windowed         = TRUE;
   pp.SwapEffect       = D3DSWAPEFFECT_DISCARD;
   pp.BackBufferFormat = D3DFMT_X8R8G8B8;
   pp.BackBufferWidth  = 64;
   pp.BackBufferHeight = 64;
   pp.hDeviceWindow    = dx.window;
   if (FAILED(IDirect3D9_CreateDevice(dx.d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, dx.window,
               D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp, &dx.device)))
      return false;
   d3d9_hold();
   library   = compiler ? host_library(compiler) : NULL;
   compile.p = library ? host_symbol(library, "D3DCompile") : NULL;
   dx.iface.interface_type      = RETRO_HW_RENDER_INTERFACE_D3D9;
   dx.iface.interface_version   = RETRO_HW_RENDER_INTERFACE_D3D9_VERSION;
   dx.iface.device              = dx.device;
   dx.iface.D3DCompile          = compile.f;
   dx.iface.lock_context        = d3d9_lock;
   dx.iface.unlock_context      = d3d9_unlock;
   dx.iface.set_texture         = d3d9_set_texture;
   dx.iface.get_sync_index      = d3d9_get_sync_index;
   dx.iface.get_sync_index_mask = d3d9_get_sync_index_mask;
   dx.iface.wait_sync_index     = d3d9_wait_sync_index;
   d3d9_disturb();
   return true;
}

static const void *d3d9_render_interface(void)
{
   return &dx.iface;
}

static void d3d9_frame_begin(void)
{
}

static void d3d9_frame_end(unsigned width, unsigned height)
{
   IDirect3DSurface9 *surface = NULL, *staging = NULL;
   D3DSURFACE_DESC desc;
   D3DLOCKED_RECT map;

   if (dx.locks)
      host_complain("video_refresh with the device held");
   if (!dx.handed)
   {
      host_complain("a frame without a texture");
      return;
   }
   if (SUCCEEDED(IDirect3DDevice9_BeginScene(dx.device)))
      IDirect3DDevice9_EndScene(dx.device);
   else
      host_complain("video_refresh within a scene");
   IDirect3DTexture9_GetLevelDesc(dx.handed, 0, &desc);
   if (desc.Width != width || desc.Height != height)
      host_complain("the texture is not the size of the frame");
   if (SUCCEEDED(IDirect3DTexture9_GetSurfaceLevel(dx.handed, 0, &surface))
         && SUCCEEDED(IDirect3DDevice9_CreateOffscreenPlainSurface(dx.device, desc.Width, desc.Height, desc.Format,
               D3DPOOL_SYSTEMMEM, &staging, NULL))
         && SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(dx.device, surface, staging))
         && SUCCEEDED(IDirect3DSurface9_LockRect(staging, &map, NULL, D3DLOCK_READONLY)))
   {
      host_picture(map.pBits, width, height, (ptrdiff_t)map.Pitch, true);
      IDirect3DSurface9_UnlockRect(staging);
   }
   else
      host_complain("the texture cannot be read");
   if (staging)
      IDirect3DSurface9_Release(staging);
   if (surface)
      IDirect3DSurface9_Release(surface);
   d3d9_disturb();
   dx.index = (dx.index + 1) % SYNC;
}

static void d3d9_close(void)
{
   if (dx.handed)
      host_complain("a texture was left handed over");
   if (IDirect3DDevice9_Release(dx.device))
      host_complain("objects of the device were left");
   IDirect3D9_Release(dx.d3d);
   DestroyWindow(dx.window);
}

const host_api_t host_d3d9 =
{
   "d3d9", RETRO_HW_CONTEXT_D3D9, d3d9_request, NULL, NULL, d3d9_open,
   d3d9_render_interface, d3d9_frame_begin, d3d9_frame_end, d3d9_close
};
