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
 * rhi_d3d12.c
 *
 * The renderer on Direct3D 12. The shaders are DXIL of shader model 6.0, kept
 * in shaders/dxil.h; nothing is compiled at run time.
 *
 * With version 2 of the frontend's interface there is a texture per sync index,
 * handed over with the fence value that completes it; with version 1 there is
 * one, which the frontend copies. What a frame is recorded with comes from a
 * ring of its own, gone round by the fence, as the frontend may ask for the
 * same index twice with the first frame still on the GPU. One queue runs the
 * frames in order, so everything else exists once.
 */

#include <stdlib.h>
#include <string.h>
#include <retro_miscellaneous.h>

#define COBJMACROS
#define CINTERFACE
#include "rhi.h"
#include <libretro_d3d12.h>

#include "shaders/dxil.h"

#define MAX_FRAMES    8
#define VIEW_STRIDE   256              /* what a constant buffer has to be aligned to */
#define MAX_VIEWS     4096
#define DYNAMIC_SIZE  (1u << 20)       /* a frame's overlay vertices and indices */
#define STAGING_CHUNK (2u << 20)
#define WAIT_LIMIT    5000             /* milliseconds: a GPU that takes longer is lost */
#define COLOUR_FORMAT DXGI_FORMAT_R8G8B8A8_UNORM
#define DEPTH_FORMAT  DXGI_FORMAT_D32_FLOAT_S8X24_UINT
#define VERTEX_STATES (D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)

#define RELEASE(type, object) \
   do { if (object) { type##_Release(object); (object) = NULL; } } while (0)

/* root parameters */
enum
{
   ROOT_VIEW = 0,               /* b0 */
   ROOT_CONSTANTS,              /* b1 */
   ROOT_TEXTURES,               /* t1 to t3, pixel shader */
   ROOT_VERTICES                /* t2, vertex shader */
};

/* tables of three descriptors in the shader visible heap */
enum
{
   TABLE_BANK = 0,
   TABLE_COMPOSITE,
   TABLE_TILE,
   TABLE_MAIN = TABLE_TILE + 2,
   TABLE_DEPTH,
   TABLE_UI = TABLE_DEPTH + 2,
   TABLE_COUNT = TABLE_UI + RHI_UI_TEXTURES
};

/* render target views */
enum
{
   RTV_COLOUR = 0,
   RTV_MAIN,
   RTV_LOS,
   RTV_OUTPUT,
   RTV_COUNT = RTV_OUTPUT + MAX_FRAMES
};

enum
{
   PIPE_SCENE = 0,              /* + layered */
   PIPE_QUAD = PIPE_SCENE + 2,  /* the same for quads */
   PIPE_MODEL2 = PIPE_QUAD + 2,
   PIPE_FOG,
   PIPE_COMPOSITE,
   PIPE_TILE,
   PIPE_RESOLVE,
   PIPE_LOS,
   PIPE_UI,
   PIPE_UI_BLEND,
   PIPE_NAMCO22,                /* these once rhi_config_t.namco22 was set */
   PIPE_NAMCO22_BLENDED,
   PIPE_NAMCO22_ALPHA,
   PIPE_NAMCO22_MIX,
   PIPE_COUNT
};

typedef HRESULT (WINAPI *d3d12_serialize_t)(const D3D12_ROOT_SIGNATURE_DESC *, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob **, ID3DBlob **);

typedef struct d3d12_buffer
{
   ID3D12Resource *resource;
   uint8_t *mapped;
   D3D12_GPU_VIRTUAL_ADDRESS address;
} d3d12_buffer_t;

typedef struct d3d12_staging
{
   struct d3d12_staging *next;
   d3d12_buffer_t buffer;
   uint32_t capacity, used;
} d3d12_staging_t;

/* What a frame is recorded with. Untouched until the fence has passed it. */
typedef struct d3d12_frame
{
   ID3D12CommandAllocator *allocator;
   ID3D12GraphicsCommandList *cmd;
   d3d12_buffer_t vertices;     /* RHI_RAM_VERTS */
   d3d12_buffer_t views;
   d3d12_buffer_t dynamic;
   d3d12_buffer_t los;          /* 256 bytes to a slot */
   d3d12_staging_t *staging;
   UINT64 fence;                /* what the fence reaches when the GPU is done */
} d3d12_frame_t;

typedef struct d3d12_output
{
   ID3D12Resource *resource;
   uint32_t size;
} d3d12_output_t;

typedef struct d3d12_state
{
   const uint32_t *vs, *ps;
   size_t vs_size, ps_size;
   ID3D12RootSignature *root;
   D3D12_COMPARISON_FUNC depth;
   D3D12_BLEND src, dst;
   UINT8 writes;
   DXGI_FORMAT format;
   uint8_t vertices;            /* 0: none, 1: rhi_vertex_t, 2: rhi_ui_vertex_t */
   bool depth_test;
   bool layered;
   bool blend;
} d3d12_state_t;

static struct
{
   d3d12_frame_t frames[MAX_FRAMES];
   d3d12_output_t outputs[MAX_FRAMES];
   const struct retro_hw_render_interface_d3d12 *iface;
   retro_log_printf_t log;
   ID3D12Device *device;
   ID3D12CommandQueue *queue;
   ID3D12Fence *fence;
   HANDLE event;
   ID3D12RootSignature *root[2];        /* point and linear sampling */
   ID3D12PipelineState *pipelines[PIPE_COUNT];
   ID3D12DescriptorHeap *srv_heap, *rtv_heap, *dsv_heap;
   ID3D12Resource *bank;
   ID3D12Resource *pages;               /* or with rhi_config_t.namco22 these */
   ID3D12Resource *tiles[2];
   ID3D12Resource *ui[RHI_UI_TEXTURES];
   ID3D12Resource *colour;
   ID3D12Resource *depth;
   ID3D12Resource *main;                /* only with a resolve pass */
   ID3D12Resource *los;                 /* one pixel */
   d3d12_buffer_t rom;
   d3d12_buffer_t quad_indices;
   D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu, rtv_cpu, dsv_cpu;
   D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu;
   UINT64 fence_value;                  /* the last one signalled */
   rhi_config_t config;
   unsigned srv_step, rtv_step, dsv_step;
   unsigned frame_count, frame_next;

   /* the frame being recorded */
   d3d12_frame_t *frame;
   ID3D12PipelineState *bound_pipeline;
   ID3D12RootSignature *bound_root;
   D3D12_GPU_VIRTUAL_ADDRESS bound_vertices;
   D3D12_GPU_VIRTUAL_ADDRESS view;
   uint32_t dynamic_used;
   unsigned stencil_reference;
   unsigned view_count;
   unsigned output;
   bool in_frame;
   bool main_begun;
   bool output_begun;
   bool bank_writing;                   /* the bank is a copy's destination */
   bool rom_writing;

   UINT64 los_fence[4];
   d3d12_frame_t *los_frame[4];
   bool los_pending[4];
} dx;

#define BANK (dx.config.namco22 ? dx.pages : dx.bank)

/* --- descriptors --- */

static D3D12_CPU_DESCRIPTOR_HANDLE d3d12_handle(D3D12_CPU_DESCRIPTOR_HANDLE start, unsigned step, unsigned index)
{
   start.ptr += (SIZE_T)step * index;
   return start;
}

static D3D12_GPU_DESCRIPTOR_HANDLE d3d12_table(unsigned table)
{
   D3D12_GPU_DESCRIPTOR_HANDLE h = dx.srv_gpu;

   h.ptr += (UINT64)dx.srv_step * table * 3;
   return h;
}

/* Fills one of a table's three slots. The GPU must be idle. */
static void d3d12_srv(unsigned table, unsigned slot, ID3D12Resource *resource, DXGI_FORMAT format, unsigned plane)
{
   D3D12_SHADER_RESOURCE_VIEW_DESC desc;

   desc.Format                        = format;
   desc.ViewDimension                 = D3D12_SRV_DIMENSION_TEXTURE2D;
   desc.Shader4ComponentMapping       = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
   desc.Texture2D.MostDetailedMip     = 0;
   desc.Texture2D.MipLevels           = 1;
   desc.Texture2D.PlaneSlice          = plane;
   desc.Texture2D.ResourceMinLODClamp = 0.0f;
   ID3D12Device_CreateShaderResourceView(dx.device, resource, &desc,
         d3d12_handle(dx.srv_cpu, dx.srv_step, table * 3 + slot));
}

static bool d3d12_heap_make(ID3D12DescriptorHeap **out, D3D12_DESCRIPTOR_HEAP_TYPE type, unsigned count, bool visible,
      D3D12_CPU_DESCRIPTOR_HANDLE *cpu, unsigned *step)
{
   D3D12_DESCRIPTOR_HEAP_DESC desc;

   desc.Type           = type;
   desc.NumDescriptors = count;
   desc.Flags          = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
   desc.NodeMask       = 0;
   if (FAILED(ID3D12Device_CreateDescriptorHeap(dx.device, &desc, &IID_ID3D12DescriptorHeap, (void **)out)))
      return false;
   /* in C the structure comes back through a pointer */
   (*out)->lpVtbl->GetCPUDescriptorHandleForHeapStart(*out, cpu);
   if (visible)
      (*out)->lpVtbl->GetGPUDescriptorHandleForHeapStart(*out, &dx.srv_gpu);
   *step = ID3D12Device_GetDescriptorHandleIncrementSize(dx.device, type);
   return true;
}

/* --- resources --- */

static void d3d12_heap_properties(D3D12_HEAP_PROPERTIES *p, D3D12_HEAP_TYPE type)
{
   p->Type                 = type;
   p->CPUPageProperty      = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
   p->MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
   p->CreationNodeMask     = 0;
   p->VisibleNodeMask      = 0;
}

static void d3d12_buffer_free(d3d12_buffer_t *b)
{
   RELEASE(ID3D12Resource, b->resource);
   b->mapped  = NULL;
   b->address = 0;
}

static bool d3d12_buffer_make(d3d12_buffer_t *b, UINT64 size, D3D12_HEAP_TYPE type)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   void *mapped = NULL;

   b->resource = NULL;
   b->mapped   = NULL;
   b->address  = 0;
   d3d12_heap_properties(&heap, type);
   desc.Dimension          = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Alignment          = 0;
   desc.Width              = size;
   desc.Height             = 1;
   desc.DepthOrArraySize   = 1;
   desc.MipLevels          = 1;
   desc.Format             = DXGI_FORMAT_UNKNOWN;
   desc.SampleDesc.Count   = 1;
   desc.SampleDesc.Quality = 0;
   desc.Layout             = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   desc.Flags              = D3D12_RESOURCE_FLAG_NONE;
   if (FAILED(ID3D12Device_CreateCommittedResource(dx.device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
               type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ
               : type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON,
               NULL, &IID_ID3D12Resource, (void **)&b->resource)))
      return false;
   if (type != D3D12_HEAP_TYPE_DEFAULT && FAILED(ID3D12Resource_Map(b->resource, 0, NULL, &mapped)))
      return false;
   b->mapped  = (uint8_t *)mapped;
   b->address = ID3D12Resource_GetGPUVirtualAddress(b->resource);
   return true;
}

/* @alpha: what the alpha of a target is cleared to */
static bool d3d12_texture_make(ID3D12Resource **out, DXGI_FORMAT format, uint32_t size, unsigned levels, unsigned layers,
      D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state, float alpha)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   D3D12_CLEAR_VALUE clear;

   d3d12_heap_properties(&heap, D3D12_HEAP_TYPE_DEFAULT);
   desc.Dimension          = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Alignment          = 0;
   desc.Width              = RHI_X(size);
   desc.Height             = RHI_Y(size);
   desc.DepthOrArraySize   = (UINT16)layers;
   desc.MipLevels          = (UINT16)levels;
   desc.Format             = format;
   desc.SampleDesc.Count   = 1;
   desc.SampleDesc.Quality = 0;
   desc.Layout             = D3D12_TEXTURE_LAYOUT_UNKNOWN;
   desc.Flags              = flags;
   if (flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)
   {
      clear.Format               = DEPTH_FORMAT;
      clear.DepthStencil.Depth   = 0.0f;
      clear.DepthStencil.Stencil = 0;
   }
   else
   {
      clear.Format   = format;
      clear.Color[0] = 0.0f;
      clear.Color[1] = 0.0f;
      clear.Color[2] = 0.0f;
      clear.Color[3] = alpha;
   }
   return SUCCEEDED(ID3D12Device_CreateCommittedResource(dx.device, &heap, D3D12_HEAP_FLAG_NONE, &desc, state,
            flags ? &clear : NULL, &IID_ID3D12Resource, (void **)out));
}

static void d3d12_barrier(ID3D12Resource *resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
   D3D12_RESOURCE_BARRIER b;

   if (from == to)
      return;
   b.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
   b.Flags                  = D3D12_RESOURCE_BARRIER_FLAG_NONE;
   b.Transition.pResource   = resource;
   b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
   b.Transition.StateBefore = from;
   b.Transition.StateAfter  = to;
   ID3D12GraphicsCommandList_ResourceBarrier(dx.frame->cmd, 1, &b);
}

/* --- the ring of frames --- */

static bool d3d12_wait(UINT64 value)
{
   if (ID3D12Fence_GetCompletedValue(dx.fence) >= value)
      return true;
   if (FAILED(ID3D12Fence_SetEventOnCompletion(dx.fence, value, dx.event)))
      return false;
   return WaitForSingleObject(dx.event, WAIT_LIMIT) == WAIT_OBJECT_0;
}

static d3d12_staging_t *d3d12_staging_make(d3d12_frame_t *f, uint32_t capacity)
{
   d3d12_staging_t *s = (d3d12_staging_t *)malloc(sizeof(*s));

   if (!s)
      return NULL;
   if (!d3d12_buffer_make(&s->buffer, capacity, D3D12_HEAP_TYPE_UPLOAD))
   {
      d3d12_buffer_free(&s->buffer);
      free(s);
      return NULL;
   }
   s->capacity = capacity;
   s->used     = 0;
   s->next     = f->staging;
   f->staging  = s;
   return s;
}

/* The chunks the last frame filled are kept, but for the outsized ones: whole
 * texture sheets come once. */
static void d3d12_staging_recycle(d3d12_frame_t *f, bool all)
{
   d3d12_staging_t **link = &f->staging;

   while (*link)
   {
      d3d12_staging_t *s = *link;

      if (all || !s->used || s->capacity > STAGING_CHUNK)
      {
         *link = s->next;
         d3d12_buffer_free(&s->buffer);
         free(s);
         continue;
      }
      s->used = 0;
      link    = &s->next;
   }
}

static bool d3d12_frame_make(d3d12_frame_t *f)
{
   if (FAILED(ID3D12Device_CreateCommandAllocator(dx.device, D3D12_COMMAND_LIST_TYPE_DIRECT,
               &IID_ID3D12CommandAllocator, (void **)&f->allocator))
         || FAILED(ID3D12Device_CreateCommandList(dx.device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, f->allocator, NULL,
               &IID_ID3D12GraphicsCommandList, (void **)&f->cmd)))
      return false;
   ID3D12GraphicsCommandList_Close(f->cmd);
   return d3d12_buffer_make(&f->vertices, (UINT64)RHI_RAM_VERTS * sizeof(rhi_vertex_t), D3D12_HEAP_TYPE_UPLOAD)
      && d3d12_buffer_make(&f->views, MAX_VIEWS * VIEW_STRIDE, D3D12_HEAP_TYPE_UPLOAD)
      && d3d12_buffer_make(&f->dynamic, DYNAMIC_SIZE, D3D12_HEAP_TYPE_UPLOAD)
      && d3d12_buffer_make(&f->los, 4 * D3D12_TEXTURE_DATA_PITCH_ALIGNMENT, D3D12_HEAP_TYPE_READBACK);
}

static void d3d12_frame_free(d3d12_frame_t *f)
{
   d3d12_staging_recycle(f, true);
   d3d12_buffer_free(&f->vertices);
   d3d12_buffer_free(&f->views);
   d3d12_buffer_free(&f->dynamic);
   d3d12_buffer_free(&f->los);
   RELEASE(ID3D12GraphicsCommandList, f->cmd);
   RELEASE(ID3D12CommandAllocator, f->allocator);
}

/* Makes sure that commands can be recorded: a frame the GPU is done with, or
 * the one that has been waited for the longest. */
static bool d3d12_record(void)
{
   UINT64 done;
   d3d12_frame_t *f = NULL;
   unsigned i;

   if (dx.frame)
      return true;
   done = ID3D12Fence_GetCompletedValue(dx.fence);
   for (i = 0; i < dx.frame_count && !f; i++)
   {
      d3d12_frame_t *next = &dx.frames[(dx.frame_next + i) % dx.frame_count];

      if (next->fence <= done)
         f = next;
   }
   if (!f)
      f = &dx.frames[dx.frame_next % dx.frame_count];
   if (!d3d12_wait(f->fence))
      return false;
   dx.frame_next = (unsigned)(f - dx.frames) + 1;
   d3d12_staging_recycle(f, false);
   if (FAILED(ID3D12CommandAllocator_Reset(f->allocator))
         || FAILED(ID3D12GraphicsCommandList_Reset(f->cmd, f->allocator, NULL)))
      return false;
   ID3D12GraphicsCommandList_SetDescriptorHeaps(f->cmd, 1, &dx.srv_heap);
   dx.frame          = f;
   dx.bound_pipeline = NULL;
   dx.bound_root     = NULL;
   dx.bound_vertices = 0;
   dx.view_count     = 0;
   dx.dynamic_used   = 0;
   dx.bank_writing   = false;
   dx.rom_writing    = false;
   return true;
}

static void d3d12_uploads_end(void)
{
   if (dx.bank_writing)
      d3d12_barrier(BANK, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
   if (dx.rom_writing)
      d3d12_barrier(dx.rom.resource, D3D12_RESOURCE_STATE_COPY_DEST, VERTEX_STATES);
   dx.bank_writing = false;
   dx.rom_writing  = false;
}

static void d3d12_submit(void)
{
   ID3D12CommandList *list;

   d3d12_uploads_end();
   ID3D12GraphicsCommandList_Close(dx.frame->cmd);
   list = (ID3D12CommandList *)dx.frame->cmd;
   ID3D12CommandQueue_ExecuteCommandLists(dx.queue, 1, &list);
   ID3D12CommandQueue_Signal(dx.queue, dx.fence, ++dx.fence_value);
   dx.frame->fence = dx.fence_value;
   dx.frame        = NULL;
}

/* What was recorded goes out and everything on the queue is waited for, what
 * the frontend still does with a picture of ours included */
static void d3d12_idle(void)
{
   if (dx.frame)
      d3d12_submit();
   ID3D12CommandQueue_Signal(dx.queue, dx.fence, ++dx.fence_value);
   d3d12_wait(dx.fence_value);
}

static void *d3d12_staging_take(uint32_t size, ID3D12Resource **buffer, UINT64 *offset)
{
   d3d12_staging_t *s;

   size = (size + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1) & ~(uint32_t)(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1);
   for (s = dx.frame->staging; s && s->capacity - s->used < size; s = s->next)
      ;
   if (!s)
      s = d3d12_staging_make(dx.frame, size > STAGING_CHUNK ? size : STAGING_CHUNK);
   if (!s)
      return NULL;
   *buffer  = s->buffer.resource;
   *offset  = s->used;
   s->used += size;
   return s->buffer.mapped + *offset;
}

/* --- uploads --- */

static bool d3d12_copy(ID3D12Resource *texture, unsigned subresource, const rhi_rect_t *rect, DXGI_FORMAT format,
      const void *texels, size_t pitch, unsigned texel_size)
{
   D3D12_TEXTURE_COPY_LOCATION dst, src;
   ID3D12Resource *buffer;
   UINT64 offset;
   const uint8_t *from = (const uint8_t *)texels;
   size_t row          = (size_t)rect->width * texel_size;
   size_t out_pitch    = (row + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(size_t)(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
   uint8_t *to         = (uint8_t *)d3d12_staging_take((uint32_t)(out_pitch * rect->height), &buffer, &offset);
   int y;

   if (!to)
      return false;
   for (y = 0; y < rect->height; y++, to += out_pitch, from += pitch)
      memcpy(to, from, row);
   src.pResource                          = buffer;
   src.Type                               = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   src.PlacedFootprint.Offset             = offset;
   src.PlacedFootprint.Footprint.Format   = format;
   src.PlacedFootprint.Footprint.Width    = (UINT)rect->width;
   src.PlacedFootprint.Footprint.Height   = (UINT)rect->height;
   src.PlacedFootprint.Footprint.Depth    = 1;
   src.PlacedFootprint.Footprint.RowPitch = (UINT)out_pitch;
   dst.pResource                          = texture;
   dst.Type                               = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   dst.SubresourceIndex                   = subresource;
   ID3D12GraphicsCommandList_CopyTextureRegion(dx.frame->cmd, &dst, (UINT)rect->x, (UINT)rect->y, 0, &src, NULL);
   return true;
}

static void d3d12_bank_upload(unsigned page, unsigned level, unsigned x, unsigned y,
      unsigned width, unsigned height, const uint16_t *texels)
{
   rhi_rect_t rect;

   if (!d3d12_record())
      return;
   if (!dx.bank_writing)
      d3d12_barrier(BANK, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
   dx.bank_writing = true;
   rect.x          = (int)x;
   rect.y          = (int)y;
   rect.width      = (int)width;
   rect.height     = (int)height;
   d3d12_copy(BANK, dx.config.namco22 ? page : page * RHI_BANK_LEVELS + level, &rect, DXGI_FORMAT_R16_UINT, texels, RHI_BANK_WIDTH * 2, 2);
}

static bool d3d12_tile_upload(unsigned layer, const uint32_t *texels, unsigned first, unsigned count)
{
   rhi_rect_t rect;
   bool done;

   if (!d3d12_record())
      return false;
   rect.x      = 0;
   rect.y      = (int)first;
   rect.width  = RHI_TILE_WIDTH;
   rect.height = (int)count;
   d3d12_barrier(dx.tiles[layer], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
   done = d3d12_copy(dx.tiles[layer], 0, &rect, COLOUR_FORMAT, texels + first * RHI_TILE_PITCH, RHI_TILE_PITCH * 4, 4);
   d3d12_barrier(dx.tiles[layer], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
   return done;
}

static void d3d12_ui_texture(unsigned slot, unsigned width, unsigned height, const uint32_t *texels)
{
   rhi_rect_t rect;

   if (!width || !height || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)
      return;
   /* these come while the renderer is set up */
   d3d12_idle();
   RELEASE(ID3D12Resource, dx.ui[slot]);
   if (!d3d12_texture_make(&dx.ui[slot], COLOUR_FORMAT, RHI_PACK(width, height), 1, 1, D3D12_RESOURCE_FLAG_NONE,
            D3D12_RESOURCE_STATE_COPY_DEST, 0.0f) || !d3d12_record())
      return;
   d3d12_srv(TABLE_UI + slot, 0, dx.ui[slot], COLOUR_FORMAT, 0);
   rect.x      = 0;
   rect.y      = 0;
   rect.width  = (int)width;
   rect.height = (int)height;
   d3d12_copy(dx.ui[slot], 0, &rect, COLOUR_FORMAT, texels, (size_t)width * 4, 4);
   d3d12_barrier(dx.ui[slot], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

static void d3d12_rom_upload(unsigned first, unsigned count, const void *vertices)
{
   ID3D12Resource *buffer;
   UINT64 offset;
   uint32_t size = count * (uint32_t)sizeof(rhi_vertex_t);
   void *to;

   if (!d3d12_record() || !(to = d3d12_staging_take(size, &buffer, &offset)))
      return;
   memcpy(to, vertices, size);
   /* between two command lists a buffer has no state */
   ID3D12GraphicsCommandList_CopyBufferRegion(dx.frame->cmd, dx.rom.resource, (UINT64)first * sizeof(rhi_vertex_t),
         buffer, offset, size);
   dx.rom_writing = true;
}

static void *d3d12_ram_map(void)
{
   return d3d12_record() ? dx.frame->vertices.mapped : NULL;
}

static void d3d12_ram_unmap(unsigned count)
{
   (void)count;                 /* it stays mapped */
}

/* --- drawing --- */

static void d3d12_bind(unsigned pipeline, bool linear, bool strip)
{
   ID3D12RootSignature *root = dx.root[linear ? 1 : 0];

   if (dx.bound_root != root)
   {
      dx.bound_root = root;
      dx.view       = 0;
      ID3D12GraphicsCommandList_SetGraphicsRootSignature(dx.frame->cmd, root);
   }
   if (dx.bound_pipeline != dx.pipelines[pipeline])
   {
      dx.bound_pipeline = dx.pipelines[pipeline];
      ID3D12GraphicsCommandList_SetPipelineState(dx.frame->cmd, dx.bound_pipeline);
      ID3D12GraphicsCommandList_IASetPrimitiveTopology(dx.frame->cmd,
            strip ? D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   }
}

static void d3d12_viewport(const rhi_rect_t *rect)
{
   D3D12_VIEWPORT v;

   v.TopLeftX = (float)rect->x;
   v.TopLeftY = (float)rect->y;
   v.Width    = (float)rect->width;
   v.Height   = (float)rect->height;
   v.MinDepth = 0.0f;
   v.MaxDepth = 1.0f;
   ID3D12GraphicsCommandList_RSSetViewports(dx.frame->cmd, 1, &v);
}

static void d3d12_scissor(int x, int y, int width, int height)
{
   D3D12_RECT r;

   r.left   = x;
   r.top    = y;
   r.right  = x + width;
   r.bottom = y + height;
   ID3D12GraphicsCommandList_RSSetScissorRects(dx.frame->cmd, 1, &r);
}

static void d3d12_target_bind(unsigned rtv, uint32_t size)
{
   D3D12_CPU_DESCRIPTOR_HANDLE h = d3d12_handle(dx.rtv_cpu, dx.rtv_step, rtv);

   ID3D12GraphicsCommandList_OMSetRenderTargets(dx.frame->cmd, 1, &h, FALSE, NULL);
   d3d12_scissor(0, 0, (int)RHI_X(size), (int)RHI_Y(size));
}

static void d3d12_clear(unsigned rtv, const float *colour)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

   ID3D12GraphicsCommandList_ClearRenderTargetView(dx.frame->cmd, d3d12_handle(dx.rtv_cpu, dx.rtv_step, rtv),
         colour ? colour : black, 0, NULL);
}

static void d3d12_main_open(void)
{
   unsigned rtv = dx.config.resolve ? RTV_MAIN : RTV_OUTPUT + dx.output;

   if (!dx.main_begun)
   {
      if (dx.config.resolve)
         d3d12_barrier(dx.main, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
      else
      {
         d3d12_barrier(dx.outputs[dx.output].resource, dx.iface->required_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
         dx.output_begun = true;
      }
      d3d12_clear(rtv, NULL);
      dx.main_begun = true;
   }
   d3d12_target_bind(rtv, dx.config.main_size);
}

static void d3d12_output_open(void)
{
   if (!dx.output_begun)
   {
      d3d12_barrier(dx.outputs[dx.output].resource, dx.iface->required_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      d3d12_clear(RTV_OUTPUT + dx.output, NULL);
      dx.output_begun = true;
   }
   d3d12_target_bind(RTV_OUTPUT + dx.output, dx.config.output_size);
}

static void d3d12_post_init(rhi_post_t *post)
{
   memset(post, 0, sizeof(*post));
   post->rect[0] = -1.0f;       /* clip space y is up: the first row is at 1 */
   post->rect[1] = 1.0f;
   post->rect[2] = 1.0f;
   post->rect[3] = -1.0f;
   post->uv[2]   = 1.0f;
   post->uv[3]   = 1.0f;
}

static void d3d12_post(unsigned pipeline, bool linear, unsigned table, const rhi_post_t *post, const rhi_rect_t *viewport)
{
   d3d12_bind(pipeline, linear, true);
   d3d12_viewport(viewport);
   if (table < TABLE_COUNT)
      ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(dx.frame->cmd, ROOT_TEXTURES, d3d12_table(table));
   ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(dx.frame->cmd, ROOT_CONSTANTS, sizeof(*post) / 4, post, 0);
   ID3D12GraphicsCommandList_DrawInstanced(dx.frame->cmd, 4, 1, 0, 0);
}

static void d3d12_whole(rhi_rect_t *rect, uint32_t size)
{
   rect->x      = 0;
   rect->y      = 0;
   rect->width  = (int)RHI_X(size);
   rect->height = (int)RHI_Y(size);
}

/* --- the frame --- */

static bool d3d12_output_make(unsigned index)
{
   d3d12_output_t *o = &dx.outputs[index];

   if (o->size == dx.config.output_size)
      return true;
   d3d12_idle();
   RELEASE(ID3D12Resource, o->resource);
   o->size = 0;
   if (!d3d12_texture_make(&o->resource, COLOUR_FORMAT, dx.config.output_size, 1, 1,
            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, dx.iface->required_state, 0.0f))
      return false;
   ID3D12Device_CreateRenderTargetView(dx.device, o->resource, NULL,
         d3d12_handle(dx.rtv_cpu, dx.rtv_step, RTV_OUTPUT + index));
   o->size = dx.config.output_size;
   return true;
}

static bool d3d12_frame_begin(void)
{
   dx.output = 0;
   if (dx.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D12_VERSION_2)
   {
      dx.iface->wait_sync_index(dx.iface->handle);
      dx.output = dx.iface->get_sync_index(dx.iface->handle);
   }
   if (dx.output >= MAX_FRAMES || !d3d12_output_make(dx.output) || !d3d12_record())
      return false;
   dx.in_frame     = true;
   dx.main_begun   = false;
   dx.output_begun = false;
   return true;
}

static void d3d12_frame_end(void)
{
   ID3D12Resource *texture = dx.outputs[dx.output].resource;

   if (!dx.in_frame || !dx.frame)
      return;
   if (dx.main_begun && dx.config.resolve)
      d3d12_barrier(dx.main, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
   if (!dx.output_begun)
      d3d12_output_open();
   d3d12_barrier(texture, D3D12_RESOURCE_STATE_RENDER_TARGET, dx.iface->required_state);
   dx.in_frame = false;
   d3d12_submit();
   if (dx.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D12_VERSION_2)
      dx.iface->set_texture_fenced(dx.iface->handle, texture, COLOUR_FORMAT, dx.fence, dx.fence_value);
   else
      dx.iface->set_texture(dx.iface->handle, texture, COLOUR_FORMAT);
}

static void d3d12_main_clear(const float *colour)
{
   if (!dx.in_frame || !d3d12_record())
      return;
   d3d12_main_open();
   d3d12_clear(dx.config.resolve ? RTV_MAIN : RTV_OUTPUT + dx.output, colour);
}

static void d3d12_tile_draw(unsigned layer, const rhi_rect_t *viewport)
{
   rhi_post_t post;

   if (!dx.in_frame || !dx.frame || viewport->width <= 0 || viewport->height <= 0)
      return;
   d3d12_main_open();
   d3d12_post_init(&post);
   post.a[0] = RHI_TILE_WIDTH;
   post.a[1] = RHI_TILE_HEIGHT;
   post.a[2] = 1.0f / RHI_TILE_WIDTH;
   post.a[3] = 1.0f / RHI_TILE_HEIGHT;
   d3d12_post(PIPE_TILE, dx.config.tile_filter != 0, TABLE_TILE + layer, &post, viewport);
}

/* Nothing there, and not translucent: composite.frag */
#define SCENE_CLEAR_ALPHA (128.0f / 255.0f)

static void d3d12_scene_target(const D3D12_CPU_DESCRIPTOR_HANDLE *dsv)
{
   D3D12_CPU_DESCRIPTOR_HANDLE rtv = d3d12_handle(dx.rtv_cpu, dx.rtv_step, RTV_COLOUR);

   ID3D12GraphicsCommandList_OMSetRenderTargets(dx.frame->cmd, 1, &rtv, FALSE, dsv);
   d3d12_scissor(0, 0, (int)RHI_X(dx.config.main_size), (int)RHI_Y(dx.config.main_size));
}

static void d3d12_scene_begin(void)
{
   static const float none[4] = { 0.0f, 0.0f, 0.0f, SCENE_CLEAR_ALPHA };

   if (!d3d12_record())
      return;
   d3d12_uploads_end();
   d3d12_barrier(dx.colour, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
   d3d12_clear(RTV_COLOUR, none);
   d3d12_scene_target(NULL);
}

static void d3d12_scene_fog(const rhi_post_t *fog, const rhi_rect_t *viewport)
{
   if (dx.frame && viewport->width > 0 && viewport->height > 0)
      d3d12_post(PIPE_FOG, false, TABLE_COUNT, fog, viewport);
}

static void d3d12_scene_pass(void)
{
   D3D12_CPU_DESCRIPTOR_HANDLE dsv;

   if (!dx.frame)
      return;
   dsv = d3d12_handle(dx.dsv_cpu, dx.dsv_step, 0);
   ID3D12GraphicsCommandList_ClearDepthStencilView(dx.frame->cmd, dsv,
         D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 0.0f, 0, 0, NULL);
   d3d12_scene_target(&dsv);
   dx.stencil_reference = ~0u;
}

static void d3d12_scene_view(const rhi_view_t *view, const rhi_rect_t *viewport)
{
   rhi_view_t *to;
   uint32_t offset;

   if (!dx.frame)
      return;
   if (dx.view_count == MAX_VIEWS)
      dx.view_count--;          /* far beyond what the culling memory can hold */
   offset = dx.view_count++ * VIEW_STRIDE;
   to     = (rhi_view_t *)(dx.frame->views.mapped + offset);
   memcpy(to, view, sizeof(*view));
   to->misc[2] = -1.0f;         /* rows are stored from the bottom, and clip space y is up */
   d3d12_bind(dx.config.namco22 ? PIPE_NAMCO22 : dx.config.quads ? PIPE_QUAD : PIPE_SCENE, false, false);
   dx.view = dx.frame->views.address + offset;
   ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(dx.frame->cmd, ROOT_VIEW, dx.view);
   ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(dx.frame->cmd, ROOT_TEXTURES, d3d12_table(TABLE_BANK));
   dx.bound_vertices = 0;
   if (dx.config.quads)
   {
      D3D12_INDEX_BUFFER_VIEW x;

      x.BufferLocation = dx.quad_indices.address;
      x.SizeInBytes    = RHI_QUAD_INDICES * (UINT)sizeof(uint16_t);
      x.Format         = DXGI_FORMAT_R16_UINT;
      ID3D12GraphicsCommandList_IASetIndexBuffer(dx.frame->cmd, &x);
   }
   if (viewport->width > 0 && viewport->height > 0)
      d3d12_viewport(viewport);
}

static void d3d12_scene_draw(const rhi_draw_t *draw, unsigned first, unsigned count)
{
   const bool ram             = first >= RHI_ROM_VERTS;
   const d3d12_buffer_t *from = ram ? &dx.frame->vertices : &dx.rom;
   const unsigned layered     = (draw->bits[0] & RHI_BIT_LAYERED) ? 1 : 0;
   const unsigned reference   = !layered && (draw->bits[0] & RHI_BIT_NO_LOS) ? 0x80 : 0;
   rhi_draw_t d               = *draw;
   unsigned part;

   if (!dx.frame || !count)
      return;
   if (ram)
      first -= RHI_ROM_VERTS;
   d3d12_bind(dx.config.namco22 ? (draw->bits[0] & RHI_BIT_BLENDED ? PIPE_NAMCO22_BLENDED
            : draw->bits[0] & RHI_BIT_ONLY_ALPHA ? PIPE_NAMCO22_ALPHA : PIPE_NAMCO22)
         : dx.config.model2 ? PIPE_MODEL2 : (dx.config.quads ? PIPE_QUAD : PIPE_SCENE) + layered, false, false);
   if (reference != dx.stencil_reference)
   {
      ID3D12GraphicsCommandList_OMSetStencilRef(dx.frame->cmd, reference);
      dx.stencil_reference = reference;
   }
   if (dx.config.quads)
   {
      d.bits[3] = first / 4;
      if (dx.bound_vertices != from->address)
         ID3D12GraphicsCommandList_SetGraphicsRootShaderResourceView(dx.frame->cmd, ROOT_VERTICES, from->address);
   }
   else if (dx.bound_vertices != from->address)
   {
      D3D12_VERTEX_BUFFER_VIEW v;

      v.BufferLocation = from->address;
      v.SizeInBytes    = (ram ? RHI_RAM_VERTS : RHI_ROM_VERTS) * (UINT)sizeof(rhi_vertex_t);
      v.StrideInBytes  = sizeof(rhi_vertex_t);
      ID3D12GraphicsCommandList_IASetVertexBuffers(dx.frame->cmd, 0, 1, &v);
   }
   dx.bound_vertices = from->address;
   ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(dx.frame->cmd, ROOT_CONSTANTS, sizeof(d) / 4, &d, 0);
   if (!dx.config.quads)
   {
      ID3D12GraphicsCommandList_DrawInstanced(dx.frame->cmd, count, 1, first, 0);
      return;
   }
   for (count /= 4; count; count -= part)
   {
      part = MIN(count, RHI_QUADS_PER_DRAW);
      ID3D12GraphicsCommandList_DrawIndexedInstanced(dx.frame->cmd, part * 6, 1, 0, 0, 0);
      d.bits[3] += part;
      if (count > part)
         ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(dx.frame->cmd, ROOT_CONSTANTS, sizeof(d) / 4, &d, 0);
   }
}

static void d3d12_los_request(unsigned slot, uint32_t position)
{
   D3D12_TEXTURE_COPY_LOCATION dst, src;
   rhi_post_t post;
   rhi_rect_t rect;

   if (!dx.frame)
      return;
   d3d12_barrier(dx.depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
   d3d12_target_bind(RTV_LOS, RHI_PACK(1, 1));
   d3d12_post_init(&post);
   post.a[0]   = (float)RHI_X(position);
   post.a[1]   = (float)RHI_Y(position);
   rect.x      = 0;
   rect.y      = 0;
   rect.width  = 1;
   rect.height = 1;
   d3d12_post(PIPE_LOS, false, TABLE_DEPTH, &post, &rect);
   d3d12_barrier(dx.depth, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
   d3d12_barrier(dx.los, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
   src.pResource                          = dx.los;
   src.Type                               = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   src.SubresourceIndex                   = 0;
   dst.pResource                          = dx.frame->los.resource;
   dst.Type                               = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   dst.PlacedFootprint.Offset             = 0;
   dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R32G32B32A32_UINT;
   dst.PlacedFootprint.Footprint.Width    = 16;         /* a texel to a slot */
   dst.PlacedFootprint.Footprint.Height   = 1;
   dst.PlacedFootprint.Footprint.Depth    = 1;
   dst.PlacedFootprint.Footprint.RowPitch = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
   ID3D12GraphicsCommandList_CopyTextureRegion(dx.frame->cmd, &dst, slot, 0, 0, &src, NULL);
   d3d12_barrier(dx.los, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
   dx.los_frame[slot]   = dx.frame;
   dx.los_fence[slot]   = dx.fence_value + 1;
   dx.los_pending[slot] = true;
}

static bool d3d12_los_result(unsigned slot, float *depth, unsigned *stencil)
{
   uint32_t value[2];

   if (!dx.los_pending[slot])
      return false;
   dx.los_pending[slot] = false;
   if (!d3d12_wait(dx.los_fence[slot]))
      return false;
   memcpy(value, dx.los_frame[slot]->los.mapped + slot * 16, sizeof(value));
   memcpy(depth, &value[0], sizeof(*depth));
   *stencil = value[1];
   return true;
}

static void d3d12_scene_end(void)
{
   rhi_post_t post;
   rhi_rect_t rect;

   if (!dx.in_frame || !dx.frame)
      return;
   d3d12_barrier(dx.colour, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
   d3d12_main_open();
   d3d12_whole(&rect, dx.config.main_size);
   d3d12_post_init(&post);
   post.a[0] = (float)(rect.height - 1);
   post.a[2] = dx.config.edges ? 1.0f : 0.0f;
   post.a[1] = (float)(rect.width - 1);
   d3d12_post(dx.config.namco22 ? PIPE_NAMCO22_MIX : PIPE_COMPOSITE, false, TABLE_COMPOSITE, &post, &rect);
}

static void d3d12_resolve(const rhi_post_t *post)
{
   rhi_post_t p = *post;
   rhi_rect_t rect;

   if (!dx.config.resolve || !dx.in_frame || !dx.frame)
      return;
   if (!dx.main_begun)
      d3d12_main_open();
   d3d12_barrier(dx.main, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
   dx.main_begun = false;       /* frame_end has no state to put back */
   d3d12_output_open();
   p.rect[1] = 1.0f;
   p.rect[3] = -1.0f;
   d3d12_whole(&rect, dx.config.output_size);
   d3d12_post(PIPE_RESOLVE, false, TABLE_MAIN, &p, &rect);
}

static void d3d12_ui_draw(const rhi_ui_t *ui)
{
   uint32_t vertex_size = ui->vertex_count * (uint32_t)sizeof(rhi_ui_vertex_t);
   uint32_t index_size  = ui->index_count * (uint32_t)sizeof(uint16_t);
   D3D12_VERTEX_BUFFER_VIEW v;
   D3D12_INDEX_BUFFER_VIEW x;
   rhi_post_t post;

   if (!dx.in_frame || !dx.frame || !dx.ui[ui->texture] || DYNAMIC_SIZE - dx.dynamic_used < vertex_size + index_size + 8)
      return;
   if (dx.config.resolve || dx.output_begun)
      d3d12_output_open();
   else
      d3d12_main_open();
   memcpy(dx.frame->dynamic.mapped + dx.dynamic_used, ui->vertices, vertex_size);
   v.BufferLocation = dx.frame->dynamic.address + dx.dynamic_used;
   v.SizeInBytes    = vertex_size;
   v.StrideInBytes  = sizeof(rhi_ui_vertex_t);
   dx.dynamic_used += vertex_size;
   dx.bound_vertices = 0;
   ID3D12GraphicsCommandList_IASetVertexBuffers(dx.frame->cmd, 0, 1, &v);
   if (ui->index_count)
   {
      memcpy(dx.frame->dynamic.mapped + dx.dynamic_used, ui->indices, index_size);
      x.BufferLocation = dx.frame->dynamic.address + dx.dynamic_used;
      x.SizeInBytes    = index_size;
      x.Format         = DXGI_FORMAT_R16_UINT;
      dx.dynamic_used  = (dx.dynamic_used + index_size + 3u) & ~3u;
      ID3D12GraphicsCommandList_IASetIndexBuffer(dx.frame->cmd, &x);
   }
   d3d12_post_init(&post);
   post.rect[0] = ui->scale[0] * 2.0f;
   post.rect[1] = ui->scale[1] * -2.0f;
   post.rect[2] = ui->offset[0] * 2.0f - 1.0f;
   post.rect[3] = 1.0f - ui->offset[1] * 2.0f;
   d3d12_bind(ui->blend ? PIPE_UI_BLEND : PIPE_UI, true, false);
   d3d12_viewport(&ui->viewport);
   d3d12_scissor(ui->scissor.x, ui->scissor.y, ui->scissor.width, ui->scissor.height);
   ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(dx.frame->cmd, ROOT_TEXTURES, d3d12_table(TABLE_UI + ui->texture));
   ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(dx.frame->cmd, ROOT_CONSTANTS, sizeof(post) / 4, &post, 0);
   if (ui->index_count)
      ID3D12GraphicsCommandList_DrawIndexedInstanced(dx.frame->cmd, ui->index_count, 1, 0, 0, 0);
   else
      ID3D12GraphicsCommandList_DrawInstanced(dx.frame->cmd, ui->vertex_count, 1, 0, 0);
}

/* --- pipelines --- */

static bool d3d12_root_make(bool linear, ID3D12RootSignature **out)
{
   D3D12_ROOT_PARAMETER p[4];
   D3D12_DESCRIPTOR_RANGE range;
   D3D12_STATIC_SAMPLER_DESC samplers[3];
   D3D12_ROOT_SIGNATURE_DESC desc;
   ID3DBlob *blob  = NULL;
   HMODULE library = GetModuleHandleA("d3d12.dll");
   union { FARPROC found; d3d12_serialize_t call; } serialize;
   unsigned i;
   bool ok;

   serialize.found = library ? GetProcAddress(library, "D3D12SerializeRootSignature") : NULL;
   if (!serialize.found)
      return false;
   p[ROOT_VIEW].ParameterType                                = D3D12_ROOT_PARAMETER_TYPE_CBV;
   p[ROOT_VIEW].Descriptor.ShaderRegister                    = 0;
   p[ROOT_VIEW].Descriptor.RegisterSpace                     = 0;
   p[ROOT_VIEW].ShaderVisibility                             = D3D12_SHADER_VISIBILITY_ALL;
   p[ROOT_CONSTANTS].ParameterType                           = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
   p[ROOT_CONSTANTS].Constants.ShaderRegister                = 1;
   p[ROOT_CONSTANTS].Constants.RegisterSpace                 = 0;
   p[ROOT_CONSTANTS].Constants.Num32BitValues                = sizeof(rhi_draw_t) / 4;  /* as many as in rhi_post_t */
   p[ROOT_CONSTANTS].ShaderVisibility                        = D3D12_SHADER_VISIBILITY_ALL;
   range.RangeType                                           = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
   range.NumDescriptors                                      = 3;
   range.BaseShaderRegister                                  = 1;
   range.RegisterSpace                                       = 0;
   range.OffsetInDescriptorsFromTableStart                   = 0;
   p[ROOT_TEXTURES].ParameterType                            = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
   p[ROOT_TEXTURES].DescriptorTable.NumDescriptorRanges      = 1;
   p[ROOT_TEXTURES].DescriptorTable.pDescriptorRanges        = &range;
   p[ROOT_TEXTURES].ShaderVisibility                         = D3D12_SHADER_VISIBILITY_PIXEL;
   p[ROOT_VERTICES].ParameterType                            = D3D12_ROOT_PARAMETER_TYPE_SRV;
   p[ROOT_VERTICES].Descriptor.ShaderRegister                = 2;
   p[ROOT_VERTICES].Descriptor.RegisterSpace                 = 0;
   p[ROOT_VERTICES].ShaderVisibility                         = D3D12_SHADER_VISIBILITY_VERTEX;
   for (i = 0; i < 3; i++)
   {
      samplers[i].Filter           = linear ? D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_POINT;
      samplers[i].AddressU         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      samplers[i].AddressV         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      samplers[i].AddressW         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      samplers[i].MipLODBias       = 0.0f;
      samplers[i].MaxAnisotropy    = 1;
      samplers[i].ComparisonFunc   = D3D12_COMPARISON_FUNC_NEVER;
      samplers[i].BorderColor      = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
      samplers[i].MinLOD           = 0.0f;
      samplers[i].MaxLOD           = D3D12_FLOAT32_MAX;
      samplers[i].ShaderRegister   = i + 1;
      samplers[i].RegisterSpace    = 0;
      samplers[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
   }
   desc.NumParameters     = 4;
   desc.pParameters       = p;
   desc.NumStaticSamplers = 3;
   desc.pStaticSamplers   = samplers;
   desc.Flags             = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
   if (FAILED(serialize.call(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, NULL)) || !blob)
      return false;
   ok = SUCCEEDED(ID3D12Device_CreateRootSignature(dx.device, 0, blob->lpVtbl->GetBufferPointer(blob),
            blob->lpVtbl->GetBufferSize(blob), &IID_ID3D12RootSignature, (void **)out));
   blob->lpVtbl->Release(blob);
   return ok;
}

static void d3d12_element(D3D12_INPUT_ELEMENT_DESC *e, unsigned location, DXGI_FORMAT format, size_t offset)
{
   e->SemanticName         = "TEXCOORD";
   e->SemanticIndex        = location;
   e->Format               = format;
   e->InputSlot            = 0;
   e->AlignedByteOffset    = (UINT)offset;
   e->InputSlotClass       = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
   e->InstanceDataStepRate = 0;
}

static bool d3d12_pipeline_make(const d3d12_state_t *s, ID3D12PipelineState **out)
{
   D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
   D3D12_INPUT_ELEMENT_DESC e[7];
   unsigned i;

   if (s->vertices == 1)
   {
      d3d12_element(&e[0], 0, DXGI_FORMAT_R32G32B32A32_FLOAT, offsetof(rhi_vertex_t, position));
      d3d12_element(&e[1], 1, DXGI_FORMAT_R32G32B32_FLOAT, offsetof(rhi_vertex_t, normal));
      d3d12_element(&e[2], 2, DXGI_FORMAT_R32G32_FLOAT, offsetof(rhi_vertex_t, tex_coord));
      d3d12_element(&e[3], 3, DXGI_FORMAT_R32_FLOAT, offsetof(rhi_vertex_t, fixed_shade));
      d3d12_element(&e[4], 4, DXGI_FORMAT_R32G32B32_FLOAT, offsetof(rhi_vertex_t, face_normal));
      d3d12_element(&e[5], 5, DXGI_FORMAT_R8G8B8A8_UNORM, offsetof(rhi_vertex_t, colour));
      d3d12_element(&e[6], 6, DXGI_FORMAT_R32_FLOAT, offsetof(rhi_vertex_t, texture_np));
   }
   else
   {
      d3d12_element(&e[0], 0, DXGI_FORMAT_R32G32_FLOAT, offsetof(rhi_ui_vertex_t, x));
      d3d12_element(&e[1], 1, DXGI_FORMAT_R32G32_FLOAT, offsetof(rhi_ui_vertex_t, u));
      d3d12_element(&e[2], 2, DXGI_FORMAT_R8G8B8A8_UNORM, offsetof(rhi_ui_vertex_t, colour));
   }
   desc.pRootSignature                    = s->root;
   desc.VS.pShaderBytecode                = s->vs;
   desc.VS.BytecodeLength                 = s->vs_size;
   desc.PS.pShaderBytecode                = s->ps;
   desc.PS.BytecodeLength                 = s->ps_size;
   desc.DS.pShaderBytecode                = NULL;
   desc.DS.BytecodeLength                 = 0;
   desc.HS                                = desc.DS;
   desc.GS                                = desc.DS;
   desc.StreamOutput.pSODeclaration       = NULL;
   desc.StreamOutput.NumEntries           = 0;
   desc.StreamOutput.pBufferStrides       = NULL;
   desc.StreamOutput.NumStrides           = 0;
   desc.StreamOutput.RasterizedStream     = 0;
   desc.BlendState.AlphaToCoverageEnable  = FALSE;
   desc.BlendState.IndependentBlendEnable = FALSE;
   for (i = 0; i < 8; i++)
   {
      desc.BlendState.RenderTarget[i].BlendEnable           = s->blend && !i;
      desc.BlendState.RenderTarget[i].LogicOpEnable         = FALSE;
      desc.BlendState.RenderTarget[i].SrcBlend              = s->src;
      desc.BlendState.RenderTarget[i].DestBlend             = s->dst;
      desc.BlendState.RenderTarget[i].BlendOp               = D3D12_BLEND_OP_ADD;
      desc.BlendState.RenderTarget[i].SrcBlendAlpha         = s->src;
      desc.BlendState.RenderTarget[i].DestBlendAlpha        = s->dst;
      desc.BlendState.RenderTarget[i].BlendOpAlpha          = D3D12_BLEND_OP_ADD;
      desc.BlendState.RenderTarget[i].LogicOp               = D3D12_LOGIC_OP_NOOP;
      desc.BlendState.RenderTarget[i].RenderTargetWriteMask = s->writes;
      desc.RTVFormats[i]                                    = i ? DXGI_FORMAT_UNKNOWN : s->format;
   }
   desc.SampleMask                            = 0xFFFFFFFFu;
   desc.RasterizerState.FillMode              = D3D12_FILL_MODE_SOLID;
   desc.RasterizerState.CullMode              = D3D12_CULL_MODE_NONE;
   desc.RasterizerState.FrontCounterClockwise = TRUE;
   desc.RasterizerState.DepthBias             = 0;
   desc.RasterizerState.DepthBiasClamp        = 0.0f;
   desc.RasterizerState.SlopeScaledDepthBias  = 0.0f;
   desc.RasterizerState.DepthClipEnable       = TRUE;
   desc.RasterizerState.MultisampleEnable     = FALSE;
   desc.RasterizerState.AntialiasedLineEnable = FALSE;
   desc.RasterizerState.ForcedSampleCount     = 0;
   desc.RasterizerState.ConservativeRaster    = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
   /* The top stencil bit is the line of sight's: whether the polygon drawn
    * last is to be ignored. The others count the decals on a pixel: only the
    * first one is drawn. */
   desc.DepthStencilState.DepthEnable                  = s->depth_test;
   desc.DepthStencilState.DepthWriteMask               = s->depth_test ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
   desc.DepthStencilState.DepthFunc                    = s->depth;
   desc.DepthStencilState.StencilEnable                = s->depth_test;
   desc.DepthStencilState.StencilReadMask              = s->layered ? 0x7F : 0x80;
   desc.DepthStencilState.StencilWriteMask             = s->layered ? 0x7F : 0x80;
   desc.DepthStencilState.FrontFace.StencilFailOp      = D3D12_STENCIL_OP_KEEP;
   desc.DepthStencilState.FrontFace.StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
   desc.DepthStencilState.FrontFace.StencilPassOp      = s->layered ? D3D12_STENCIL_OP_INCR_SAT : D3D12_STENCIL_OP_REPLACE;
   desc.DepthStencilState.FrontFace.StencilFunc        = s->layered ? D3D12_COMPARISON_FUNC_EQUAL : D3D12_COMPARISON_FUNC_ALWAYS;
   desc.DepthStencilState.BackFace                     = desc.DepthStencilState.FrontFace;
   desc.InputLayout.pInputElementDescs = s->vertices ? e : NULL;
   desc.InputLayout.NumElements        = s->vertices == 1 ? 7 : s->vertices ? 3 : 0;
   desc.IBStripCutValue                = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
   desc.PrimitiveTopologyType          = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
   desc.NumRenderTargets               = 1;
   desc.DSVFormat                      = s->depth_test ? DEPTH_FORMAT : DXGI_FORMAT_UNKNOWN;
   desc.SampleDesc.Count               = 1;
   desc.SampleDesc.Quality             = 0;
   desc.NodeMask                       = 0;
   desc.CachedPSO.pCachedBlob          = NULL;
   desc.CachedPSO.CachedBlobSizeInBytes = 0;
   desc.Flags                          = D3D12_PIPELINE_STATE_FLAG_NONE;
   return SUCCEEDED(ID3D12Device_CreateGraphicsPipelineState(dx.device, &desc, &IID_ID3D12PipelineState, (void **)out));
}

/* The length of a container is its seventh word: the array is longer by what
 * it takes to end on a whole word. */
#define STATE_SHADERS(s, v, p) \
   (s).vs = v; (s).vs_size = (v)[6]; (s).ps = p; (s).ps_size = (p)[6]

/* Everything but the tile layers' filter, which is the configuration's */
static bool d3d12_pipelines_make(void)
{
   d3d12_state_t s;
   unsigned i;

   s.root       = dx.root[0];
   s.writes     = D3D12_COLOR_WRITE_ENABLE_ALL;
   s.src        = D3D12_BLEND_ONE;
   s.dst        = D3D12_BLEND_ZERO;
   s.format     = COLOUR_FORMAT;
   s.depth      = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
   s.depth_test = true;
   s.blend      = false;
   for (i = 0; i < 4; i++)
   {
      s.layered  = (i & 1) != 0;
      s.vertices = i < 2 ? 1 : 0;
      if (i < 2)
      {
         STATE_SHADERS(s, dxil_scene_vert, dxil_scene_frag);
      }
      else
      {
         STATE_SHADERS(s, dxil_quad_vert, dxil_quad_frag);
      }
      if (!d3d12_pipeline_make(&s, &dx.pipelines[PIPE_SCENE + i]))
         return false;
   }
   s.layered    = false;
   s.vertices   = 1;
   STATE_SHADERS(s, dxil_model2_vert, dxil_model2_frag);
   if (!d3d12_pipeline_make(&s, &dx.pipelines[PIPE_MODEL2]))
      return false;
   s.depth      = D3D12_COMPARISON_FUNC_ALWAYS;
   s.vertices   = 0;
   s.depth_test = false;
   s.layered    = false;
   STATE_SHADERS(s, dxil_post_vert, dxil_fog_frag);
   if (!d3d12_pipeline_make(&s, &dx.pipelines[PIPE_FOG]))
      return false;
   STATE_SHADERS(s, dxil_post_vert, dxil_resolve_frag);
   if (!d3d12_pipeline_make(&s, &dx.pipelines[PIPE_RESOLVE]))
      return false;
   s.format = DXGI_FORMAT_R32G32B32A32_UINT;
   STATE_SHADERS(s, dxil_post_vert, dxil_los_frag);
   if (!d3d12_pipeline_make(&s, &dx.pipelines[PIPE_LOS]))
      return false;
   s.format = COLOUR_FORMAT;
   s.blend  = true;
   s.dst    = D3D12_BLEND_INV_SRC_ALPHA;
   STATE_SHADERS(s, dxil_post_vert, dxil_composite_frag);
   if (!d3d12_pipeline_make(&s, &dx.pipelines[PIPE_COMPOSITE]))
      return false;
   s.root     = dx.root[1];
   s.src      = D3D12_BLEND_SRC_ALPHA;
   s.vertices = 2;
   STATE_SHADERS(s, dxil_ui_vert, dxil_ui_frag);
   if (!d3d12_pipeline_make(&s, &dx.pipelines[PIPE_UI_BLEND]))
      return false;
   s.blend = false;
   return d3d12_pipeline_make(&s, &dx.pipelines[PIPE_UI]);
}

static bool d3d12_tile_pipeline_make(void)
{
   d3d12_state_t s;

   RELEASE(ID3D12PipelineState, dx.pipelines[PIPE_TILE]);
   if (dx.config.tile_filter == 1)
   {
      STATE_SHADERS(s, dxil_post_vert, dxil_tile_biquintic_frag);
   }
   else if (dx.config.tile_filter == 3)
   {
      STATE_SHADERS(s, dxil_post_vert, dxil_tile_bicubic_frag);
   }
   else
   {
      STATE_SHADERS(s, dxil_post_vert, dxil_tile_frag);
   }
   s.root       = dx.root[dx.config.tile_filter ? 1 : 0];
   s.writes     = D3D12_COLOR_WRITE_ENABLE_ALL;
   s.depth      = D3D12_COMPARISON_FUNC_ALWAYS;
   s.src        = D3D12_BLEND_SRC_ALPHA;
   s.dst        = D3D12_BLEND_INV_SRC_ALPHA;
   s.format     = COLOUR_FORMAT;
   s.vertices   = 0;
   s.depth_test = false;
   s.layered    = false;
   s.blend      = true;
   return d3d12_pipeline_make(&s, &dx.pipelines[PIPE_TILE]);
}

/* --- setting up --- */

static void d3d12_targets_free(void)
{
   RELEASE(ID3D12Resource, dx.colour);
   RELEASE(ID3D12Resource, dx.depth);
   RELEASE(ID3D12Resource, dx.main);
}

static void d3d12_bank_view(ID3D12Resource *resource, unsigned pages, unsigned levels, unsigned table, unsigned slot)
{
   D3D12_SHADER_RESOURCE_VIEW_DESC desc;

   desc.Format                             = DXGI_FORMAT_R16_UINT;
   desc.ViewDimension                      = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
   desc.Shader4ComponentMapping            = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
   desc.Texture2DArray.MostDetailedMip     = 0;
   desc.Texture2DArray.MipLevels           = levels;
   desc.Texture2DArray.FirstArraySlice     = 0;
   desc.Texture2DArray.ArraySize           = pages;
   desc.Texture2DArray.PlaneSlice          = 0;
   desc.Texture2DArray.ResourceMinLODClamp = 0.0f;
   ID3D12Device_CreateShaderResourceView(dx.device, resource, &desc, d3d12_handle(dx.srv_cpu, dx.srv_step, table * 3 + slot));
}

/* What only the Namco System 22 has */
static bool d3d12_namco22_make(void)
{
   d3d12_state_t s;
   unsigned i;

   if (dx.pages)
      return true;
   if (!d3d12_texture_make(&dx.pages, DXGI_FORMAT_R16_UINT, RHI_PACK(RHI_BANK_WIDTH, RHI_BANK_HEIGHT), 1, RHI_NAMCO22_PAGES,
            D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, 0.0f))
      return false;
   d3d12_bank_view(dx.pages, RHI_NAMCO22_PAGES, 1, TABLE_BANK, 0);
   d3d12_bank_view(dx.pages, RHI_NAMCO22_PAGES, 1, TABLE_COMPOSITE, 1);

   s.root       = dx.root[0];
   s.src        = D3D12_BLEND_SRC_ALPHA;
   s.dst        = D3D12_BLEND_INV_SRC_ALPHA;
   s.format     = COLOUR_FORMAT;
   s.depth      = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
   s.depth_test = true;
   s.layered    = false;
   s.vertices   = 1;
   STATE_SHADERS(s, dxil_namco22_vert, dxil_namco22_frag);
   for (i = 0; i < 3; i++)
   {
      s.blend  = i == 1;
      s.writes = i == 0 ? D3D12_COLOR_WRITE_ENABLE_ALL
         : i == 1 ? D3D12_COLOR_WRITE_ENABLE_ALL & ~D3D12_COLOR_WRITE_ENABLE_ALPHA : D3D12_COLOR_WRITE_ENABLE_ALPHA;
      if (!d3d12_pipeline_make(&s, &dx.pipelines[PIPE_NAMCO22 + i]))
         return false;
   }
   s.depth      = D3D12_COMPARISON_FUNC_ALWAYS;
   s.depth_test = false;
   s.vertices   = 0;
   s.writes     = D3D12_COLOR_WRITE_ENABLE_ALL;
   STATE_SHADERS(s, dxil_post_vert, dxil_namco22_mix_frag);
   return d3d12_pipeline_make(&s, &dx.pipelines[PIPE_NAMCO22_MIX]);
}

static bool d3d12_configure(const rhi_config_t *config)
{
   D3D12_DEPTH_STENCIL_VIEW_DESC dsv;
   unsigned i;

   d3d12_idle();
   d3d12_targets_free();
   dx.config = *config;
   if (config->namco22 && !d3d12_namco22_make())
      return false;
   if (!d3d12_texture_make(&dx.colour, COLOUR_FORMAT, config->main_size, 1, 1,
            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, SCENE_CLEAR_ALPHA)
         || !d3d12_texture_make(&dx.depth, DXGI_FORMAT_R32G8X24_TYPELESS, config->main_size, 1, 1,
            D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE, 0.0f))
      return false;
   ID3D12Device_CreateRenderTargetView(dx.device, dx.colour, NULL, d3d12_handle(dx.rtv_cpu, dx.rtv_step, RTV_COLOUR));
   d3d12_srv(TABLE_COMPOSITE, 0, dx.colour, COLOUR_FORMAT, 0);
   dsv.Format             = DEPTH_FORMAT;
   dsv.ViewDimension      = D3D12_DSV_DIMENSION_TEXTURE2D;
   dsv.Flags              = D3D12_DSV_FLAG_NONE;
   dsv.Texture2D.MipSlice = 0;
   ID3D12Device_CreateDepthStencilView(dx.device, dx.depth, &dsv, d3d12_handle(dx.dsv_cpu, dx.dsv_step, 0));
   d3d12_srv(TABLE_DEPTH, 0, dx.depth, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, 0);
   d3d12_srv(TABLE_DEPTH, 1, dx.depth, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT, 1);
   if (config->resolve)
   {
      if (!d3d12_texture_make(&dx.main, COLOUR_FORMAT, config->main_size, 1, 1,
               D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, 0.0f))
         return false;
      ID3D12Device_CreateRenderTargetView(dx.device, dx.main, NULL, d3d12_handle(dx.rtv_cpu, dx.rtv_step, RTV_MAIN));
      d3d12_srv(TABLE_MAIN, 0, dx.main, COLOUR_FORMAT, 0);
   }
   for (i = 0; i < 4; i++)
      dx.los_pending[i] = false;
   return d3d12_tile_pipeline_make();
}

static unsigned d3d12_caps(void)
{
   return RHI_CAP_CLIP_Y_UP | RHI_CAP_EDGES | RHI_CAP_QUADS | RHI_CAP_MODEL2 | RHI_CAP_NAMCO22;
}

static void d3d12_destroy(void)
{
   unsigned i;

   if (dx.fence && dx.event)
      d3d12_idle();
   d3d12_targets_free();
   for (i = 0; i < MAX_FRAMES; i++)
   {
      RELEASE(ID3D12Resource, dx.outputs[i].resource);
      d3d12_frame_free(&dx.frames[i]);
   }
   for (i = 0; i < PIPE_COUNT; i++)
      RELEASE(ID3D12PipelineState, dx.pipelines[i]);
   for (i = 0; i < RHI_UI_TEXTURES; i++)
      RELEASE(ID3D12Resource, dx.ui[i]);
   for (i = 0; i < 2; i++)
   {
      RELEASE(ID3D12Resource, dx.tiles[i]);
      RELEASE(ID3D12RootSignature, dx.root[i]);
   }
   RELEASE(ID3D12Resource, dx.bank);
   RELEASE(ID3D12Resource, dx.pages);
   RELEASE(ID3D12Resource, dx.los);
   d3d12_buffer_free(&dx.rom);
   d3d12_buffer_free(&dx.quad_indices);
   RELEASE(ID3D12DescriptorHeap, dx.srv_heap);
   RELEASE(ID3D12DescriptorHeap, dx.rtv_heap);
   RELEASE(ID3D12DescriptorHeap, dx.dsv_heap);
   RELEASE(ID3D12Fence, dx.fence);
   if (dx.event)
      CloseHandle(dx.event);
   memset(&dx, 0, sizeof(dx));
}

/* What does not depend on the size of the picture */
static bool d3d12_make(void)
{
   static const uint32_t white = 0xFFFFFFFFu;
   unsigned i, j, mask = 1;

   dx.event = CreateEventA(NULL, FALSE, FALSE, NULL);
   if (!dx.event || FAILED(ID3D12Device_CreateFence(dx.device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&dx.fence))
         || !d3d12_heap_make(&dx.srv_heap, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, TABLE_COUNT * 3, true, &dx.srv_cpu, &dx.srv_step)
         || !d3d12_heap_make(&dx.rtv_heap, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, RTV_COUNT, false, &dx.rtv_cpu, &dx.rtv_step)
         || !d3d12_heap_make(&dx.dsv_heap, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, false, &dx.dsv_cpu, &dx.dsv_step)
         || !d3d12_root_make(false, &dx.root[0]) || !d3d12_root_make(true, &dx.root[1])
         || !d3d12_pipelines_make())
      return false;
   for (i = 0; i < TABLE_COUNT; i++)
      for (j = 0; j < 3; j++)
         d3d12_srv(i, j, NULL, COLOUR_FORMAT, 0);
   if (!d3d12_buffer_make(&dx.rom, (UINT64)RHI_ROM_VERTS * sizeof(rhi_vertex_t), D3D12_HEAP_TYPE_DEFAULT)
         || !d3d12_texture_make(&dx.bank, DXGI_FORMAT_R16_UINT, RHI_PACK(RHI_BANK_WIDTH, RHI_BANK_HEIGHT), RHI_BANK_LEVELS, 2,
            D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, 0.0f)
         || !d3d12_texture_make(&dx.los, DXGI_FORMAT_R32G32B32A32_UINT, RHI_PACK(1, 1), 1, 1,
            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, 0.0f))
      return false;
   ID3D12Device_CreateRenderTargetView(dx.device, dx.los, NULL, d3d12_handle(dx.rtv_cpu, dx.rtv_step, RTV_LOS));
   d3d12_bank_view(dx.bank, 2, RHI_BANK_LEVELS, TABLE_BANK, 0);
   if (!d3d12_buffer_make(&dx.quad_indices, RHI_QUAD_INDICES * sizeof(uint16_t), D3D12_HEAP_TYPE_UPLOAD))
      return false;
   rhi_quad_indices((uint16_t *)dx.quad_indices.mapped);
   for (i = 0; i < 2; i++)
   {
      if (!d3d12_texture_make(&dx.tiles[i], COLOUR_FORMAT, RHI_PACK(RHI_TILE_WIDTH, RHI_TILE_HEIGHT), 1, 1,
               D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, 0.0f))
         return false;
      d3d12_srv(TABLE_TILE + i, 0, dx.tiles[i], COLOUR_FORMAT, 0);
   }

   /* a frame for each of the frontend's, and one for what is recorded before
    * the last of those is back */
   if (dx.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D12_VERSION_2)
      mask = dx.iface->get_sync_index_mask(dx.iface->handle);
   dx.frame_count = 1;
   for (i = 0; i < MAX_FRAMES - 1; i++)
      dx.frame_count += (mask >> i) & 1;
   for (i = 0; i < dx.frame_count; i++)
      if (!d3d12_frame_make(&dx.frames[i]))
         return false;
   d3d12_ui_texture(RHI_UI_WHITE, 1, 1, &white);
   return dx.ui[RHI_UI_WHITE] != NULL;
}

static void d3d12_setup(struct retro_hw_render_callback *cb, retro_environment_t env)
{
   /* the frontend keeps a pointer to it */
   static struct retro_hw_render_context_negotiation_interface_d3d12 negotiation;
   struct retro_hw_render_context_negotiation_interface probe;

   probe.interface_type    = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D12;
   probe.interface_version = 0;
   if (env(RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT, &probe) && probe.interface_version >= 1)
   {
      negotiation.interface_type               = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D12;
      negotiation.interface_version            = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D12_VERSION;
      negotiation.max_render_interface_version = RETRO_HW_RENDER_INTERFACE_D3D12_VERSION_2;
      env(RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE, (void *)&negotiation);
   }
   cb->context_type  = RETRO_HW_CONTEXT_D3D12;
   cb->version_major = 12;
   cb->version_minor = 0;
}

static bool d3d12_reset(const struct retro_hw_render_callback *cb, retro_environment_t env, retro_log_printf_t log)
{
   const struct retro_hw_render_interface_d3d12 *iface = NULL;
   D3D12_FEATURE_DATA_SHADER_MODEL model;

   (void)cb;
   memset(&dx, 0, sizeof(dx));
   if (!env(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D12
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_D3D12_VERSION
         || iface->interface_version > RETRO_HW_RENDER_INTERFACE_D3D12_VERSION_2)
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 12: no usable render interface from the frontend.\n");
      return false;
   }
   model.HighestShaderModel = (D3D_SHADER_MODEL)0x60;
   if (FAILED(ID3D12Device_CheckFeatureSupport(iface->device, D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model)))
         || (unsigned)model.HighestShaderModel < 0x60)
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 12: the driver has no shader model 6.0.\n");
      return false;
   }
   dx.iface  = iface;
   dx.log    = log;
   dx.device = iface->device;
   dx.queue  = iface->queue;
   if (!d3d12_make())
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Direct3D 12: could not make the renderer's objects.\n");
      d3d12_destroy();
      return false;
   }
   log(RETRO_LOG_INFO, "[Supermodel] Direct3D 12: interface version %u, %u frames.\n", iface->interface_version, dx.frame_count);
   return true;
}

const rhi_backend_t rhi_backend_d3d12 =
{
   "d3d12",
   "Direct3D 12",
   RETRO_HW_CONTEXT_D3D12,
   d3d12_setup,
   d3d12_reset,
   d3d12_destroy,
   d3d12_configure,
   d3d12_caps,
   d3d12_bank_upload,
   d3d12_tile_upload,
   d3d12_ui_texture,
   d3d12_rom_upload,
   d3d12_ram_map,
   d3d12_ram_unmap,
   d3d12_frame_begin,
   d3d12_frame_end,
   d3d12_main_clear,
   d3d12_tile_draw,
   d3d12_scene_begin,
   d3d12_scene_fog,
   d3d12_scene_pass,
   d3d12_scene_view,
   d3d12_scene_draw,
   d3d12_los_request,
   d3d12_los_result,
   d3d12_scene_end,
   d3d12_resolve,
   d3d12_ui_draw
};
