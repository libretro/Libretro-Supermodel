/*
 * rhitest: a Direct3D 11 frontend with version 2 of the render interface, or
 * version 1 with RHITEST_D3D11_V1=1. It clears the context's state whenever it
 * has had it, as a frontend that draws with it would leave it.
 *
 * RHITEST_VALIDATION=1 asks for the debug layer, its messages fail the run.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License, version 3 or later.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS
#define CINTERFACE
#define INITGUID
#include "host.h"
#include <libretro_d3d11.h>
#include <d3d11sdklayers.h>

#define SYNC 2

static struct
{
   ID3D11Device *device;
   ID3D11DeviceContext *context;
   ID3D11InfoQueue *info;
   ID3D11Texture2D *handed;
   struct retro_hw_render_interface_d3d11 iface;
   unsigned index;
   unsigned locks;
   unsigned max_version;
   bool used;                   /* the frontend has had the context */
} dx;

static bool d3d11_request(struct retro_hw_render_callback *cb)
{
   return cb->context_type == RETRO_HW_CONTEXT_D3D11;
}

static bool d3d11_negotiate(const void *data)
{
   dx.max_version = ((const struct retro_hw_render_context_negotiation_interface_d3d11 *)data)->max_render_interface_version;
   return true;
}

static unsigned d3d11_negotiation_version(void)
{
   return getenv("RHITEST_D3D11_V1") ? 0 : RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11_VERSION;
}

static bool d3d11_lock(void *handle)
{
   bool used = dx.used;
   (void)handle;
   dx.locks++;
   dx.used = false;
   return used;
}

static void d3d11_unlock(void *handle)
{
   (void)handle;
   if (!dx.locks--)
      host_complain("the context was given back twice");
}

static void d3d11_set_texture(void *handle, ID3D11Texture2D *texture)
{
   (void)handle;
   dx.handed = texture;
}

static unsigned d3d11_get_sync_index(void *handle)
{
   (void)handle;
   return dx.index;
}

static unsigned d3d11_get_sync_index_mask(void *handle)
{
   (void)handle;
   return (1u << SYNC) - 1;
}

static void d3d11_wait_sync_index(void *handle)
{
   (void)handle;
   if (dx.locks)
      host_complain("wait_sync_index with the context held");
}

static void d3d11_messages(void)
{
   UINT64 i, count;
   if (!dx.info)
      return;
   count = ID3D11InfoQueue_GetNumStoredMessages(dx.info);
   for (i = 0; i < count; i++)
   {
      SIZE_T size = 0;
      D3D11_MESSAGE *message;
      ID3D11InfoQueue_GetMessage(dx.info, i, NULL, &size);
      message = (D3D11_MESSAGE *)malloc(size);
      if (message && SUCCEEDED(ID3D11InfoQueue_GetMessage(dx.info, i, message, &size))
            && message->Severity <= D3D11_MESSAGE_SEVERITY_WARNING)
         host_complain(message->pDescription);
      free(message);
   }
   ID3D11InfoQueue_ClearStoredMessages(dx.info);
}

static bool d3d11_open(unsigned max_width, unsigned max_height)
{
   static const D3D_FEATURE_LEVEL levels[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
   D3D_FEATURE_LEVEL level;
   UINT flags = getenv("RHITEST_VALIDATION") ? D3D11_CREATE_DEVICE_DEBUG : 0;
   unsigned skip = getenv("RHITEST_D3D11_LEVEL10") ? 1 : 0;
   (void)max_width;
   (void)max_height;
   if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags, levels + skip, 2 - skip, D3D11_SDK_VERSION,
               &dx.device, &level, &dx.context)))
      return false;
   if (flags)
      ID3D11Device_QueryInterface(dx.device, &IID_ID3D11InfoQueue, (void **)&dx.info);
   dx.iface.interface_type      = RETRO_HW_RENDER_INTERFACE_D3D11;
   dx.iface.interface_version   = dx.max_version >= 2 ? RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2
      : RETRO_HW_RENDER_INTERFACE_D3D11_VERSION;
   dx.iface.device              = dx.device;
   dx.iface.context             = dx.context;
   dx.iface.featureLevel        = level;
   dx.iface.lock_context        = d3d11_lock;
   dx.iface.unlock_context      = d3d11_unlock;
   dx.iface.set_texture         = d3d11_set_texture;
   dx.iface.get_sync_index      = d3d11_get_sync_index;
   dx.iface.get_sync_index_mask = d3d11_get_sync_index_mask;
   dx.iface.wait_sync_index     = d3d11_wait_sync_index;
   dx.used                      = true;
   return true;
}

static const void *d3d11_render_interface(void)
{
   return &dx.iface;
}

static void d3d11_frame_begin(void)
{
}

static void d3d11_frame_end(unsigned width, unsigned height)
{
   ID3D11Texture2D *staging = NULL;
   ID3D11Resource *source   = (ID3D11Resource *)dx.handed;
   ID3D11ShaderResourceView *view = NULL;
   D3D11_TEXTURE2D_DESC desc;
   D3D11_MAPPED_SUBRESOURCE map;

   if (dx.locks)
      host_complain("video_refresh with the context held");
   if (dx.iface.interface_version == RETRO_HW_RENDER_INTERFACE_D3D11_VERSION)
   {
      ID3D11DeviceContext_PSGetShaderResources(dx.context, 0, 1, &view);
      if (view)
      {
         ID3D11ShaderResourceView_GetResource(view, &source);
         ID3D11Resource_Release(source);        /* the view has it */
      }
   }
   if (!source)
   {
      host_complain("a frame without a texture");
      return;
   }
   ID3D11Texture2D_GetDesc((ID3D11Texture2D *)source, &desc);
   if (desc.Width != width || desc.Height != height)
      host_complain("the texture is not the size of the frame");
   desc.Usage          = D3D11_USAGE_STAGING;
   desc.BindFlags      = 0;
   desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
   desc.MiscFlags      = 0;
   if (SUCCEEDED(ID3D11Device_CreateTexture2D(dx.device, &desc, NULL, &staging)))
   {
      ID3D11DeviceContext_CopyResource(dx.context, (ID3D11Resource *)staging, source);
      if (SUCCEEDED(ID3D11DeviceContext_Map(dx.context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &map)))
      {
         host_picture(map.pData, width, height, (ptrdiff_t)map.RowPitch, desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
         ID3D11DeviceContext_Unmap(dx.context, (ID3D11Resource *)staging, 0);
      }
      ID3D11Texture2D_Release(staging);
   }
   if (view)
      ID3D11ShaderResourceView_Release(view);
   ID3D11DeviceContext_ClearState(dx.context);
   d3d11_messages();
   dx.used  = true;
   dx.index = (dx.index + 1) % SYNC;
}

static void d3d11_close(void)
{
   d3d11_messages();
   if (dx.handed)
      host_complain("a texture was left handed over");
   if (dx.info)
      ID3D11InfoQueue_Release(dx.info);
   ID3D11DeviceContext_Flush(dx.context);
   ID3D11DeviceContext_Release(dx.context);
   if (ID3D11Device_Release(dx.device))
      host_complain("objects of the device were left");
}

const host_api_t host_d3d11 =
{
   "d3d11", RETRO_HW_CONTEXT_D3D11, d3d11_request, d3d11_negotiate, d3d11_negotiation_version, d3d11_open,
   d3d11_render_interface, d3d11_frame_begin, d3d11_frame_end, d3d11_close
};
