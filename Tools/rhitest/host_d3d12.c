/*
 * rhitest: a Direct3D 12 frontend with version 2 of the render interface, or
 * version 1 with RHITEST_D3D12_V1=1. With version 2 pictures are written out when
 * their sync index comes round, so the core's frames overlap on the GPU.
 *
 * RHITEST_VALIDATION=1 turns the debug layer on, its messages fail the run.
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
#include <libretro_d3d12.h>
#include <d3d12sdklayers.h>

#define SYNC 2

typedef HRESULT (WINAPI *create_device_t)(IUnknown *, D3D_FEATURE_LEVEL, REFIID, void **);
typedef HRESULT (WINAPI *get_debug_t)(REFIID, void **);

static struct
{
   ID3D12Device *device;
   ID3D12CommandQueue *queue;
   ID3D12InfoQueue *info;
   ID3D12Fence *fence;
   HANDLE event;
   UINT64 value;
   struct
   {
      ID3D12CommandAllocator *allocator;
      ID3D12GraphicsCommandList *cmd;
      ID3D12Resource *buffer;
      unsigned width, height, pitch;
      UINT64 value;
      bool pending;
   } sync[SYNC];
   ID3D12Resource *handed;
   ID3D12Fence *handed_fence;
   UINT64 handed_value;
   struct retro_hw_render_interface_d3d12 iface;
   unsigned index;
   unsigned max_version;
} dx;

static bool d3d12_request(struct retro_hw_render_callback *cb)
{
   return cb->context_type == RETRO_HW_CONTEXT_D3D12;
}

static bool d3d12_negotiate(const void *data)
{
   dx.max_version = ((const struct retro_hw_render_context_negotiation_interface_d3d12 *)data)->max_render_interface_version;
   return true;
}

static unsigned d3d12_negotiation_version(void)
{
   return getenv("RHITEST_D3D12_V1") ? 0 : RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D12_VERSION;
}

static void d3d12_reach(UINT64 value)
{
   if (ID3D12Fence_GetCompletedValue(dx.fence) >= value)
      return;
   ID3D12Fence_SetEventOnCompletion(dx.fence, value, dx.event);
   if (WaitForSingleObject(dx.event, 30000) != WAIT_OBJECT_0)
      host_complain("the GPU did not finish");
}

static void d3d12_write_out(unsigned i)
{
   void *data;
   if (!dx.sync[i].pending)
      return;
   dx.sync[i].pending = false;
   d3d12_reach(dx.sync[i].value);
   if (SUCCEEDED(ID3D12Resource_Map(dx.sync[i].buffer, 0, NULL, &data)))
   {
      host_picture(data, dx.sync[i].width, dx.sync[i].height, (ptrdiff_t)dx.sync[i].pitch, false);
      ID3D12Resource_Unmap(dx.sync[i].buffer, 0, NULL);
   }
}

static void d3d12_set_texture(void *handle, ID3D12Resource *texture, DXGI_FORMAT format)
{
   (void)handle;
   if (format != DXGI_FORMAT_R8G8B8A8_UNORM)
      host_complain("a format this host does not read");
   dx.handed       = texture;
   dx.handed_fence = NULL;
}

static void d3d12_set_texture_fenced(void *handle, ID3D12Resource *texture, DXGI_FORMAT format, ID3D12Fence *fence, UINT64 value)
{
   d3d12_set_texture(handle, texture, format);
   dx.handed_fence = fence;
   dx.handed_value = value;
}

static unsigned d3d12_get_sync_index(void *handle)
{
   (void)handle;
   return dx.index;
}

static unsigned d3d12_get_sync_index_mask(void *handle)
{
   (void)handle;
   return (1u << SYNC) - 1;
}

static void d3d12_wait_sync_index(void *handle)
{
   (void)handle;
   d3d12_write_out(dx.index);
}

static void d3d12_messages(void)
{
   UINT64 i, count;
   if (!dx.info)
      return;
   count = ID3D12InfoQueue_GetNumStoredMessages(dx.info);
   for (i = 0; i < count; i++)
   {
      SIZE_T size = 0;
      D3D12_MESSAGE *message;
      ID3D12InfoQueue_GetMessage(dx.info, i, NULL, &size);
      message = (D3D12_MESSAGE *)malloc(size);
      if (message && SUCCEEDED(ID3D12InfoQueue_GetMessage(dx.info, i, message, &size))
            && message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING)
         host_complain(message->pDescription);
      free(message);
   }
   ID3D12InfoQueue_ClearStoredMessages(dx.info);
}

static bool d3d12_open(unsigned max_width, unsigned max_height)
{
   void *library = host_library("d3d12.dll");
   union { void *p; create_device_t f; } create;
   union { void *p; get_debug_t f; } debug;
   D3D12_COMMAND_QUEUE_DESC queue;
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   unsigned i;
   if (!library)
      return false;
   create.p = host_symbol(library, "D3D12CreateDevice");
   debug.p  = host_symbol(library, "D3D12GetDebugInterface");
   if (getenv("RHITEST_VALIDATION") && debug.p)
   {
      ID3D12Debug *layer = NULL;
      if (SUCCEEDED(debug.f(&IID_ID3D12Debug, (void **)&layer)))
      {
         ID3D12Debug_EnableDebugLayer(layer);
         ID3D12Debug_Release(layer);
      }
   }
   if (!create.p || FAILED(create.f(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dx.device)))
      return false;
   if (getenv("RHITEST_VALIDATION"))
      ID3D12Device_QueryInterface(dx.device, &IID_ID3D12InfoQueue, (void **)&dx.info);
   memset(&queue, 0, sizeof(queue));
   queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
   dx.event   = CreateEventA(NULL, FALSE, FALSE, NULL);
   if (FAILED(ID3D12Device_CreateCommandQueue(dx.device, &queue, &IID_ID3D12CommandQueue, (void **)&dx.queue))
         || FAILED(ID3D12Device_CreateFence(dx.device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&dx.fence)))
      return false;
   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_READBACK;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = (UINT64)((max_width * 4 + 255) & ~255u) * max_height;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   for (i = 0; i < SYNC; i++)
   {
      if (FAILED(ID3D12Device_CreateCommandAllocator(dx.device, D3D12_COMMAND_LIST_TYPE_DIRECT,
                  &IID_ID3D12CommandAllocator, (void **)&dx.sync[i].allocator))
            || FAILED(ID3D12Device_CreateCommandList(dx.device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, dx.sync[i].allocator, NULL,
                  &IID_ID3D12GraphicsCommandList, (void **)&dx.sync[i].cmd))
            || FAILED(ID3D12Device_CreateCommittedResource(dx.device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
                  D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&dx.sync[i].buffer)))
         return false;
      ID3D12GraphicsCommandList_Close(dx.sync[i].cmd);
   }
   dx.iface.interface_type      = RETRO_HW_RENDER_INTERFACE_D3D12;
   dx.iface.interface_version   = dx.max_version >= 2 ? RETRO_HW_RENDER_INTERFACE_D3D12_VERSION_2
      : RETRO_HW_RENDER_INTERFACE_D3D12_VERSION;
   dx.iface.device              = dx.device;
   dx.iface.queue               = dx.queue;
   dx.iface.required_state      = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
   dx.iface.set_texture         = d3d12_set_texture;
   dx.iface.get_sync_index      = d3d12_get_sync_index;
   dx.iface.get_sync_index_mask = d3d12_get_sync_index_mask;
   dx.iface.wait_sync_index     = d3d12_wait_sync_index;
   dx.iface.set_texture_fenced  = d3d12_set_texture_fenced;
   return true;
}

static const void *d3d12_render_interface(void)
{
   return &dx.iface;
}

static void d3d12_frame_begin(void)
{
}

static void d3d12_transition(ID3D12GraphicsCommandList *cmd, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
   D3D12_RESOURCE_BARRIER b;
   memset(&b, 0, sizeof(b));
   b.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
   b.Transition.pResource   = dx.handed;
   b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
   b.Transition.StateBefore = from;
   b.Transition.StateAfter  = to;
   ID3D12GraphicsCommandList_ResourceBarrier(cmd, 1, &b);
}

static void d3d12_frame_end(unsigned width, unsigned height)
{
   D3D12_TEXTURE_COPY_LOCATION dst, src;
   D3D12_BOX box;
   ID3D12GraphicsCommandList *cmd = dx.sync[dx.index].cmd;
   ID3D12CommandList *list;
   if (!dx.handed)
   {
      host_complain("a frame without a texture");
      return;
   }
   d3d12_write_out(dx.index);
   if (dx.handed_fence)
      ID3D12CommandQueue_Wait(dx.queue, dx.handed_fence, dx.handed_value);
   ID3D12CommandAllocator_Reset(dx.sync[dx.index].allocator);
   ID3D12GraphicsCommandList_Reset(cmd, dx.sync[dx.index].allocator, NULL);
   d3d12_transition(cmd, dx.iface.required_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
   memset(&dst, 0, sizeof(dst));
   memset(&src, 0, sizeof(src));
   dx.sync[dx.index].width  = width;
   dx.sync[dx.index].height = height;
   dx.sync[dx.index].pitch  = (width * 4 + 255) & ~255u;
   src.pResource                          = dx.handed;
   src.Type                               = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   dst.pResource                          = dx.sync[dx.index].buffer;
   dst.Type                               = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8G8B8A8_UNORM;
   dst.PlacedFootprint.Footprint.Width    = width;
   dst.PlacedFootprint.Footprint.Height   = height;
   dst.PlacedFootprint.Footprint.Depth    = 1;
   dst.PlacedFootprint.Footprint.RowPitch = dx.sync[dx.index].pitch;
   memset(&box, 0, sizeof(box));
   box.right  = width;
   box.bottom = height;
   box.back   = 1;
   ID3D12GraphicsCommandList_CopyTextureRegion(cmd, &dst, 0, 0, 0, &src, &box);
   d3d12_transition(cmd, D3D12_RESOURCE_STATE_COPY_SOURCE, dx.iface.required_state);
   ID3D12GraphicsCommandList_Close(cmd);
   list = (ID3D12CommandList *)cmd;
   ID3D12CommandQueue_ExecuteCommandLists(dx.queue, 1, &list);
   ID3D12CommandQueue_Signal(dx.queue, dx.fence, ++dx.value);
   dx.sync[dx.index].value   = dx.value;
   dx.sync[dx.index].pending = true;
   dx.handed                 = NULL;
   d3d12_messages();
   dx.index = (dx.index + 1) % SYNC;
}

static void d3d12_close(void)
{
   unsigned i;
   for (i = 0; i < SYNC; i++)
   {
      d3d12_write_out(dx.index);
      dx.index = (dx.index + 1) % SYNC;
   }
   d3d12_reach(dx.value);
   d3d12_messages();
   for (i = 0; i < SYNC; i++)
   {
      ID3D12Resource_Release(dx.sync[i].buffer);
      ID3D12GraphicsCommandList_Release(dx.sync[i].cmd);
      ID3D12CommandAllocator_Release(dx.sync[i].allocator);
   }
   if (dx.info)
      ID3D12InfoQueue_Release(dx.info);
   ID3D12Fence_Release(dx.fence);
   ID3D12CommandQueue_Release(dx.queue);
   if (ID3D12Device_Release(dx.device))
      host_complain("objects of the device were left");
   CloseHandle(dx.event);
}

const host_api_t host_d3d12 =
{
   "d3d12", RETRO_HW_CONTEXT_D3D12, d3d12_request, d3d12_negotiate, d3d12_negotiation_version, d3d12_open,
   d3d12_render_interface, d3d12_frame_begin, d3d12_frame_end, d3d12_close
};
