/*
 * rhitest: a Direct3D 9 frontend. It leaves the device's states as a frontend
 * that draws with it might. RHITEST_D3DCOMPILER names the library D3DCompile is
 * taken from, "none" is a frontend without one.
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
   library   = host_library(compiler ? compiler : "d3dcompiler_47.dll");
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
