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
 * rhi_deko3d.c
 *
 * The renderer on deko3d (Nintendo Switch), through libretro's deko3d
 * interface: on the frontend's device, with a queue of the core's own. The
 * shaders are DKSH, kept in shaders/dksh.h, that uam made of shaders/glsl.
 *
 * What the frontend is handed belongs to its sync index. What a frame is
 * recorded with does not, as the index stays where it is over the frames a
 * frontend skips: that comes from a ring of frames that go by their own fences.
 *
 * The device's origin is the upper left, where clip space's y 1 is the first row
 * of an image. The viewport is turned over, so that it is y -1: that is what
 * the other backends' pictures, their top row first, are drawn with.
 */

#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#include "rhi.h"
#include <libretro_deko3d.h>

/* The Switch 2's GPU, drako3d's, runs other code. (RHI_DRAKO3D by hand is for
 * Tools/rhitest, where the rest of the core is not to take the machine for it) */
#if defined(__SWITCH2__) && !defined(RHI_DRAKO3D)
#define RHI_DRAKO3D
#endif
#ifdef RHI_DRAKO3D
#include "shaders/dksh2.h"
#else
#include "shaders/dksh.h"
#endif

/* deko3d is the frontend's, which may have been built without it: every
 * function of it that is called here */
#define DK_LIBRARY(F) \
   F(dkCmdBufAddMemory) F(dkCmdBufBarrier) F(dkCmdBufBindBlendStates) \
   F(dkCmdBufBindColorState) F(dkCmdBufBindColorWriteState) \
   F(dkCmdBufBindDepthStencilState) F(dkCmdBufBindIdxBuffer) \
   F(dkCmdBufBindImageDescriptorSet) F(dkCmdBufBindRasterizerState) \
   F(dkCmdBufBindRenderTargets) F(dkCmdBufBindSamplerDescriptorSet) \
   F(dkCmdBufBindShaders) F(dkCmdBufBindStorageBuffers) F(dkCmdBufBindTextures) \
   F(dkCmdBufBindUniformBuffers) F(dkCmdBufBindVtxAttribState) \
   F(dkCmdBufBindVtxBufferState) F(dkCmdBufBindVtxBuffers) F(dkCmdBufClear) \
   F(dkCmdBufClearColor) F(dkCmdBufClearDepthStencil) F(dkCmdBufCopyBuffer) \
   F(dkCmdBufCopyBufferToImage) F(dkCmdBufCopyImage) F(dkCmdBufCopyImageToBuffer) \
   F(dkCmdBufCreate) F(dkCmdBufDestroy) F(dkCmdBufDraw) F(dkCmdBufDrawIndexed) \
   F(dkCmdBufFinishList) F(dkCmdBufPushConstants) F(dkCmdBufSetScissors) \
   F(dkCmdBufSetStencil) F(dkCmdBufSetViewportSwizzles) F(dkCmdBufSetViewports) \
   F(dkFenceWait) F(dkImageDescriptorInitialize) F(dkImageInitialize) \
   F(dkImageLayoutGetSize) F(dkImageLayoutInitialize) F(dkMemBlockCreate) \
   F(dkMemBlockDestroy) F(dkMemBlockGetCpuAddr) F(dkMemBlockGetGpuAddr) F(dkQueueCreate) \
   F(dkQueueDestroy) F(dkQueueFlush) F(dkQueueIsInErrorState) F(dkQueueSignalFence) \
   F(dkQueueSubmitCommands) F(dkQueueWaitIdle) F(dkSamplerDescriptorInitialize) \
   F(dkShaderInitialize) F(dkShaderIsValid)

#pragma weak dkCmdBufAddMemory
#pragma weak dkCmdBufBarrier
#pragma weak dkCmdBufBindBlendStates
#pragma weak dkCmdBufBindColorState
#pragma weak dkCmdBufBindColorWriteState
#pragma weak dkCmdBufBindDepthStencilState
#pragma weak dkCmdBufBindIdxBuffer
#pragma weak dkCmdBufBindImageDescriptorSet
#pragma weak dkCmdBufBindRasterizerState
#pragma weak dkCmdBufBindRenderTargets
#pragma weak dkCmdBufBindSamplerDescriptorSet
#pragma weak dkCmdBufBindShaders
#pragma weak dkCmdBufBindStorageBuffers
#pragma weak dkCmdBufBindTextures
#pragma weak dkCmdBufBindUniformBuffers
#pragma weak dkCmdBufBindVtxAttribState
#pragma weak dkCmdBufBindVtxBufferState
#pragma weak dkCmdBufBindVtxBuffers
#pragma weak dkCmdBufClear
#pragma weak dkCmdBufClearColor
#pragma weak dkCmdBufClearDepthStencil
#pragma weak dkCmdBufCopyBuffer
#pragma weak dkCmdBufCopyBufferToImage
#pragma weak dkCmdBufCopyImage
#pragma weak dkCmdBufCopyImageToBuffer
#pragma weak dkCmdBufCreate
#pragma weak dkCmdBufDestroy
#pragma weak dkCmdBufDraw
#pragma weak dkCmdBufDrawIndexed
#pragma weak dkCmdBufFinishList
#pragma weak dkCmdBufPushConstants
#pragma weak dkCmdBufSetScissors
#pragma weak dkCmdBufSetStencil
#pragma weak dkCmdBufSetViewportSwizzles
#pragma weak dkCmdBufSetViewports
#pragma weak dkFenceWait
#pragma weak dkImageDescriptorInitialize
#pragma weak dkImageInitialize
#pragma weak dkImageLayoutGetSize
#pragma weak dkImageLayoutInitialize
#pragma weak dkMemBlockCreate
#pragma weak dkMemBlockDestroy
#pragma weak dkMemBlockGetCpuAddr
#pragma weak dkMemBlockGetGpuAddr
#pragma weak dkQueueCreate
#pragma weak dkQueueDestroy
#pragma weak dkQueueFlush
#pragma weak dkQueueIsInErrorState
#pragma weak dkQueueSignalFence
#pragma weak dkQueueSubmitCommands
#pragma weak dkQueueWaitIdle
#pragma weak dkSamplerDescriptorInitialize
#pragma weak dkShaderInitialize
#pragma weak dkShaderIsValid

#define FRAMES         3
#define MAX_OUTPUTS    8
#define COMMAND_CHUNK  (1u << 20)
#define COMMAND_CHUNKS 16
#define STAGING_CHUNK  (2u << 20)
#define DYNAMIC_SIZE   (1u << 20)      /* a frame's overlay vertices and indices */
#define WAIT_LIMIT     ((int64_t)5000 * 1000000)       /* ns: a GPU that takes longer is lost */

#define ALIGN(v, a) (((v) + ((a) - 1)) & ~((a) - 1))

/* The two constant blocks of the shaders, written by the commands */
#define VIEW_SIZE ALIGN((uint32_t)sizeof(rhi_view_t), (uint32_t)DK_UNIFORM_BUF_ALIGNMENT)
#define DRAW_SIZE ALIGN((uint32_t)sizeof(rhi_draw_t), (uint32_t)DK_UNIFORM_BUF_ALIGNMENT)

/* image descriptors */
enum
{
   IMAGE_BANK = 0,
   IMAGE_COLOUR,
   IMAGE_MAIN = IMAGE_COLOUR + 3,
   IMAGE_TILE,
   IMAGE_DEPTH = IMAGE_TILE + 2,        /* depth and stencil of each */
   IMAGE_UI = IMAGE_DEPTH + 4,
   IMAGE_COUNT = IMAGE_UI + RHI_UI_TEXTURES
};

enum
{
   SAMPLER_NEAREST = 0,
   SAMPLER_LINEAR,
   SAMPLER_COUNT
};

enum
{
   VS_SCENE = 0,
   VS_QUAD,
   VS_POST,
   VS_UI,
   PS_SCENE,
   PS_QUAD,
   PS_FOG,
   PS_COMPOSITE,
   PS_TILE,
   PS_TILE_BIQUINTIC,
   PS_TILE_BICUBIC,
   PS_RESOLVE,
   PS_LOS,
   PS_UI,
   SHADER_COUNT
};

enum
{
   BLEND_NONE = 0,
   BLEND_ALPHA,
   BLEND_PREMULTIPLIED
};

/* Memory the GPU sees. It is allocated here: deko3d ends the process where it
 * finds none itself. */
typedef struct deko3d_memory
{
   DkMemBlock block;
   void *storage;
   uint8_t *cpu;
   DkGpuAddr gpu;
} deko3d_memory_t;

typedef struct deko3d_picture
{
   DkImage image;
   deko3d_memory_t memory;
   uint32_t size;               /* RHI_PACK, 0 without an image */
} deko3d_picture_t;

typedef struct deko3d_staging
{
   struct deko3d_staging *next;
   deko3d_memory_t memory;
   uint32_t capacity, used;
} deko3d_staging_t;

/* What a frame is recorded with. Untouched until its fence has passed. */
typedef struct deko3d_frame
{
   DkFence fence;
   DkCmdBuf cmd;
   deko3d_memory_t commands[COMMAND_CHUNKS];
   deko3d_memory_t vertices;    /* RHI_RAM_VERTS */
   deko3d_memory_t dynamic;
   deko3d_memory_t los;         /* 16 bytes to a slot */
   deko3d_staging_t *staging;
   unsigned chunk;              /* the one being filled */
   unsigned serial;
   bool pending;
} deko3d_frame_t;

static struct
{
   deko3d_frame_t frames[FRAMES];
   deko3d_picture_t outputs[MAX_OUTPUTS];
   deko3d_picture_t colour[3];
   deko3d_picture_t depth[2];                   /* the second one is trans2's */
   deko3d_picture_t main;                       /* only with a resolve pass */
   deko3d_picture_t los;                        /* one pixel */
   deko3d_picture_t bank;
   deko3d_picture_t tiles[2];
   deko3d_picture_t ui[RHI_UI_TEXTURES];
   DkShader shaders[SHADER_COUNT];
   deko3d_memory_t code, uniforms, descriptors, rom;
   const struct retro_hw_render_interface_deko3d *iface;
   retro_log_printf_t log;
   DkQueue queue;
   rhi_config_t config;
   unsigned frame_next;
   unsigned serial;
   unsigned handed;                             /* 1 + the output the frontend was given last */

   /* the frame being recorded */
   deko3d_frame_t *frame;
   DkGpuAddr bound_vertices;
   DkResHandle bound_textures[3];
   uint32_t bound_ds;
   uint32_t dynamic_used;
   unsigned bound_vs, bound_ps;
   unsigned layout;                             /* VS_* whose attributes are set, + 1 */
   unsigned output;
   unsigned pass;                               /* rhi_pass */
   unsigned scene_depth;                        /* the depth buffer of the last pass */
   bool in_frame;
   bool main_begun;
   bool output_begun;
   bool copied;                                 /* since the last draw */
   bool drawn;                                  /* since the last copy */

   deko3d_frame_t *los_frame[4];
   unsigned los_serial[4];
   bool los_pending[4];
} dk;

/* --- memory --- */

static bool deko3d_memory_make(deko3d_memory_t *m, uint32_t size, uint32_t flags)
{
   DkMemBlockMaker maker;

   memset(m, 0, sizeof(*m));
   size       = ALIGN(size, (uint32_t)DK_MEMBLOCK_ALIGNMENT);
   m->storage = memalign(DK_MEMBLOCK_ALIGNMENT, size);
   if (!m->storage)
      return false;
   dkMemBlockMakerDefaults(&maker, dk.iface->device, size);
   maker.flags   = flags;
   maker.storage = m->storage;
   m->block      = dkMemBlockCreate(&maker);
   if (!m->block)
   {
      free(m->storage);
      m->storage = NULL;
      return false;
   }
   if (flags & DkMemBlockFlags_CpuAccessMask)
      m->cpu = (uint8_t *)dkMemBlockGetCpuAddr(m->block);
   m->gpu = dkMemBlockGetGpuAddr(m->block);
   return true;
}

/* Memory the CPU writes and the GPU reads in place, or the other way round */
static bool deko3d_buffer_make(deko3d_memory_t *m, uint32_t size)
{
   return deko3d_memory_make(m, size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
}

static void deko3d_memory_free(deko3d_memory_t *m)
{
   if (m->block)
      dkMemBlockDestroy(m->block);
   free(m->storage);
   memset(m, 0, sizeof(*m));
}

static void deko3d_picture_free(deko3d_picture_t *p)
{
   deko3d_memory_free(&p->memory);
   p->size = 0;
}

static bool deko3d_picture_make(deko3d_picture_t *p, DkImageFormat format, uint32_t size, unsigned levels,
      unsigned layers, uint32_t flags)
{
   DkImageLayoutMaker maker;
   DkImageLayout layout;

   deko3d_picture_free(p);
   dkImageLayoutMakerDefaults(&maker, dk.iface->device);
   maker.type          = layers > 1 ? DkImageType_2DArray : DkImageType_2D;
   maker.flags         = flags;
   maker.format        = format;
   maker.dimensions[0] = RHI_X(size);
   maker.dimensions[1] = RHI_Y(size);
   maker.dimensions[2] = layers > 1 ? layers : 0;
   maker.mipLevels     = levels;
   dkImageLayoutInitialize(&layout, &maker);
   if (!deko3d_memory_make(&p->memory, (uint32_t)dkImageLayoutGetSize(&layout),
            DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image))
      return false;
   dkImageInitialize(&p->image, &layout, p->memory.block, 0);
   p->size = size;
   return true;
}

/* Writes the descriptor of an image. The GPU must be idle. */
static void deko3d_descriptor(unsigned index, const deko3d_picture_t *p, DkDsSource source)
{
   DkImageDescriptor *set = (DkImageDescriptor *)(void *)(dk.descriptors.cpu + SAMPLER_COUNT * sizeof(DkSamplerDescriptor));
   DkImageView view;

   dkImageViewDefaults(&view, &p->image);
   view.dsSource = source;
   dkImageDescriptorInitialize(&set[index], &view, false, false);
}

/* --- the ring of frames --- */

/* deko3d asks for more command memory when a list fills what it has */
static void deko3d_commands_more(void *user, DkCmdBuf cmd, size_t least)
{
   deko3d_frame_t *f = (deko3d_frame_t *)user;

   if (least > COMMAND_CHUNK || f->chunk + 1 >= COMMAND_CHUNKS)
      return;
   if (!f->commands[f->chunk + 1].block && !deko3d_buffer_make(&f->commands[f->chunk + 1], COMMAND_CHUNK))
      return;
   f->chunk++;
   dkCmdBufAddMemory(cmd, f->commands[f->chunk].block, 0, COMMAND_CHUNK);
}

static deko3d_staging_t *deko3d_staging_make(deko3d_frame_t *f, uint32_t capacity)
{
   deko3d_staging_t *s = (deko3d_staging_t *)malloc(sizeof(*s));

   if (!s)
      return NULL;
   if (!deko3d_buffer_make(&s->memory, capacity))
   {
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
static void deko3d_staging_recycle(deko3d_frame_t *f, bool all)
{
   deko3d_staging_t **link = &f->staging;

   while (*link)
   {
      deko3d_staging_t *s = *link;

      if (all || !s->used || s->capacity > STAGING_CHUNK)
      {
         *link = s->next;
         deko3d_memory_free(&s->memory);
         free(s);
         continue;
      }
      s->used = 0;
      link    = &s->next;
   }
}

static bool deko3d_frame_make(deko3d_frame_t *f)
{
   DkCmdBufMaker maker;

   dkCmdBufMakerDefaults(&maker, dk.iface->device);
   maker.userData = f;
   maker.cbAddMem = deko3d_commands_more;
   f->cmd         = dkCmdBufCreate(&maker);
   return f->cmd && deko3d_buffer_make(&f->commands[0], COMMAND_CHUNK)
      && deko3d_buffer_make(&f->vertices, RHI_RAM_VERTS * (uint32_t)sizeof(rhi_vertex_t))
      && deko3d_buffer_make(&f->dynamic, DYNAMIC_SIZE) && deko3d_buffer_make(&f->los, 4 * 16);
}

static void deko3d_frame_free(deko3d_frame_t *f)
{
   unsigned i;

   deko3d_staging_recycle(f, true);
   if (f->cmd)
      dkCmdBufDestroy(f->cmd);
   deko3d_memory_free(&f->vertices);
   deko3d_memory_free(&f->dynamic);
   deko3d_memory_free(&f->los);
   for (i = 0; i < COMMAND_CHUNKS; i++)
      deko3d_memory_free(&f->commands[i]);
   memset(f, 0, sizeof(*f));
}

static bool deko3d_wait(deko3d_frame_t *f, int64_t limit)
{
   if (f->pending && dkFenceWait(&f->fence, limit) == DkResult_Success)
      f->pending = false;
   return !f->pending;
}

/* Makes sure that commands can be recorded: a frame the GPU is done with, or
 * the one that has been waited for the longest. */
static bool deko3d_record(void)
{
   deko3d_frame_t *f = NULL;
   DkRasterizerState raster;
   DkViewportSwizzle turned;
   DkCmdBuf cmd;
   unsigned i;

   if (dk.frame)
      return true;
   if (dkQueueIsInErrorState(dk.queue))
      return false;
   for (i = 0; i < FRAMES && !f; i++)
   {
      deko3d_frame_t *next = &dk.frames[(dk.frame_next + i) % FRAMES];

      if (deko3d_wait(next, 0))
         f = next;
   }
   if (!f)
      f = &dk.frames[dk.frame_next % FRAMES];
   if (!deko3d_wait(f, WAIT_LIMIT))
      return false;
   dk.frame_next = (unsigned)(f - dk.frames) + 1;
   deko3d_staging_recycle(f, false);
   cmd = f->cmd;
   /* cleared, it goes on in the last chunk it was given: the first again */
   dkCmdBufClear(cmd);
   dkCmdBufAddMemory(cmd, f->commands[0].block, 0, COMMAND_CHUNK);
   f->chunk = 0;
   dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 0, dk.uniforms.gpu, VIEW_SIZE);
   dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 0, dk.uniforms.gpu, VIEW_SIZE);
   dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 1, dk.uniforms.gpu + VIEW_SIZE, DRAW_SIZE);
   dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 1, dk.uniforms.gpu + VIEW_SIZE, DRAW_SIZE);
   dkCmdBufBindSamplerDescriptorSet(cmd, dk.descriptors.gpu, SAMPLER_COUNT);
   dkCmdBufBindImageDescriptorSet(cmd, dk.descriptors.gpu + SAMPLER_COUNT * sizeof(DkSamplerDescriptor), IMAGE_COUNT);
   /* The descriptors may have been written since, and what is drawn into is
    * what the frame before this one sampled */
   dkCmdBufBarrier(cmd, DkBarrier_Fragments, DkInvalidateFlags_Descriptors | DkInvalidateFlags_Image);
   dkRasterizerStateDefaults(&raster);
   raster.cullMode = DkFace_None;
   dkCmdBufBindRasterizerState(cmd, &raster);
   turned.x = DkSwizzle_PositiveX;
   turned.y = DkSwizzle_NegativeY;
   turned.z = DkSwizzle_PositiveZ;
   turned.w = DkSwizzle_PositiveW;
   dkCmdBufSetViewportSwizzles(cmd, 0, &turned, 1);
   dk.frame             = f;
   dk.bound_vertices    = DK_GPU_ADDR_INVALID;
   dk.bound_textures[0] = ~0u;
   dk.bound_ds          = ~0u;
   dk.bound_vs          = SHADER_COUNT;
   dk.bound_ps          = SHADER_COUNT;
   dk.layout            = 0;
   dk.dynamic_used      = 0;
   dk.copied            = false;
   dk.drawn             = true;         /* by the frames before this one */
   return true;
}

static void deko3d_submit(void)
{
   deko3d_frame_t *f = dk.frame;

   /* the fence is the 3D engine's to signal, and the next list draws with what
    * was copied in this one */
   if (dk.copied)
      dkCmdBufBarrier(f->cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Shader);
   dk.copied = false;
   dkQueueSubmitCommands(dk.queue, dkCmdBufFinishList(f->cmd));
   dkQueueSignalFence(dk.queue, &f->fence, true);
   dkQueueFlush(dk.queue);
   f->pending = true;
   f->serial  = ++dk.serial;
   dk.frame   = NULL;
}

/* What was recorded goes out and everything is waited for */
static void deko3d_idle(void)
{
   if (dk.frame)
      deko3d_submit();
   dkQueueWaitIdle(dk.queue);
}

/* --- uploads --- */

static uint8_t *deko3d_staging_take(uint32_t size, DkGpuAddr *address)
{
   deko3d_staging_t *s;
   uint32_t offset;

   size = ALIGN(size, 256u);
   for (s = dk.frame->staging; s && s->capacity - s->used < size; s = s->next)
      ;
   if (!s)
      s = deko3d_staging_make(dk.frame, size > STAGING_CHUNK ? size : STAGING_CHUNK);
   if (!s)
      return NULL;
   offset   = s->used;
   s->used += size;
   *address = s->memory.gpu + offset;
   return s->memory.cpu + offset;
}

/* Draws and copies are two engines' work: a copy waits for the draws before it
 * with a barrier for primitives, but that does not have the 3D engine wait for
 * the copy engine. A full one does. */
static void deko3d_copy_begin(void)
{
   if (dk.drawn)
      dkCmdBufBarrier(dk.frame->cmd, DkBarrier_Primitives, 0);
   dk.drawn  = false;
   dk.copied = true;
}

static void deko3d_draw_begin(void)
{
   if (dk.copied)
      dkCmdBufBarrier(dk.frame->cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Shader);
   dk.copied = false;
   dk.drawn  = true;
}

static bool deko3d_upload(deko3d_picture_t *p, unsigned layer, unsigned level, const rhi_rect_t *r, const void *texels,
      size_t pitch, unsigned texel_size)
{
   size_t row          = (size_t)r->width * texel_size;
   const uint8_t *from = (const uint8_t *)texels;
   DkCopyBuf source;
   DkImageRect rect;
   DkImageView view;
   uint8_t *to;
   int y;

   if (!deko3d_record() || !(to = deko3d_staging_take((uint32_t)(row * r->height), &source.addr)))
      return false;
   for (y = 0; y < r->height; y++, to += row, from += pitch)
      memcpy(to, from, row);
   source.rowLength   = 0;
   source.imageHeight = 0;
   dkImageViewDefaults(&view, &p->image);
   view.mipLevelOffset = (uint8_t)level;
   rect.x              = (uint32_t)r->x;
   rect.y              = (uint32_t)r->y;
   rect.z              = layer;
   rect.width          = (uint32_t)r->width;
   rect.height         = (uint32_t)r->height;
   rect.depth          = 1;
   deko3d_copy_begin();
   dkCmdBufCopyBufferToImage(dk.frame->cmd, &source, &view, &rect, 0);
   return true;
}

static void deko3d_bank_upload(unsigned page, unsigned level, unsigned x, unsigned y,
      unsigned width, unsigned height, const uint16_t *texels)
{
   rhi_rect_t rect;

   rect.x      = (int)x;
   rect.y      = (int)y;
   rect.width  = (int)width;
   rect.height = (int)height;
   deko3d_upload(&dk.bank, page, level, &rect, texels, RHI_BANK_WIDTH * 2, 2);
}

static bool deko3d_tile_upload(unsigned layer, const uint32_t *texels)
{
   rhi_rect_t rect;

   rect.x      = 0;
   rect.y      = 0;
   rect.width  = RHI_TILE_WIDTH;
   rect.height = RHI_TILE_HEIGHT;
   return deko3d_upload(&dk.tiles[layer], 0, 0, &rect, texels, RHI_TILE_PITCH * 4, 4);
}

static void deko3d_ui_texture(unsigned slot, unsigned width, unsigned height, const uint32_t *texels)
{
   rhi_rect_t rect;

   if (!width || !height || width > 8192 || height > 8192)
      return;
   /* these come while the renderer is set up */
   deko3d_idle();
   if (!deko3d_picture_make(&dk.ui[slot], DkImageFormat_RGBA8_Unorm, RHI_PACK(width, height), 1, 1, 0))
      return;
   deko3d_descriptor(IMAGE_UI + slot, &dk.ui[slot], DkDsSource_Depth);
   rect.x      = 0;
   rect.y      = 0;
   rect.width  = (int)width;
   rect.height = (int)height;
   deko3d_upload(&dk.ui[slot], 0, 0, &rect, texels, (size_t)width * 4, 4);
}

static void deko3d_rom_upload(unsigned first, unsigned count, const void *vertices)
{
   uint32_t size = count * (uint32_t)sizeof(rhi_vertex_t);
   DkGpuAddr from;
   uint8_t *to;

   if (!count || !deko3d_record() || !(to = deko3d_staging_take(size, &from)))
      return;
   memcpy(to, vertices, size);
   deko3d_copy_begin();
   dkCmdBufCopyBuffer(dk.frame->cmd, from, dk.rom.gpu + (DkGpuAddr)first * sizeof(rhi_vertex_t), size);
}

static void *deko3d_ram_map(void)
{
   return deko3d_record() ? dk.frame->vertices.cpu : NULL;
}

static void deko3d_ram_unmap(unsigned count)
{
   (void)count;                 /* it stays mapped */
}

/* --- drawing --- */

static void deko3d_shaders(unsigned vs, unsigned ps)
{
   DkShader const *shaders[2];

   if (dk.bound_vs == vs && dk.bound_ps == ps)
      return;
   dk.bound_vs = vs;
   dk.bound_ps = ps;
   shaders[0]  = &dk.shaders[vs];
   shaders[1]  = &dk.shaders[ps];
   dkCmdBufBindShaders(dk.frame->cmd, DkStageFlag_GraphicsMask, shaders, 2);
}

/* The attributes of a vertex shader, and where they are read */
static void deko3d_vertices(unsigned vs, DkGpuAddr address, uint32_t size)
{
#define FIELD(type, field, size, kind) { 0, 0, offsetof(type, field), DkVtxAttribSize_##size, DkVtxAttribType_##kind, 0 }
   static const DkVtxAttribState scene[7] =
   {
      FIELD(rhi_vertex_t, position, 4x32, Float),
      FIELD(rhi_vertex_t, normal, 3x32, Float),
      FIELD(rhi_vertex_t, tex_coord, 2x32, Float),
      FIELD(rhi_vertex_t, fixed_shade, 1x32, Float),
      FIELD(rhi_vertex_t, face_normal, 3x32, Float),
      FIELD(rhi_vertex_t, colour, 4x8, Unorm),
      FIELD(rhi_vertex_t, texture_np, 1x32, Float)
   };
   static const DkVtxAttribState ui[3] =
   {
      FIELD(rhi_ui_vertex_t, x, 2x32, Float),
      FIELD(rhi_ui_vertex_t, u, 2x32, Float),
      FIELD(rhi_ui_vertex_t, colour, 4x8, Unorm)
   };
#undef FIELD
   DkCmdBuf cmd = dk.frame->cmd;

   if (dk.layout != vs + 1)
   {
      DkVtxBufferState stride;

      stride.stride  = vs == VS_SCENE ? sizeof(rhi_vertex_t) : sizeof(rhi_ui_vertex_t);
      stride.divisor = 0;
      if (vs == VS_SCENE)
         dkCmdBufBindVtxAttribState(cmd, scene, 7);
      else if (vs == VS_UI)
         dkCmdBufBindVtxAttribState(cmd, ui, 3);
      else
         dkCmdBufBindVtxAttribState(cmd, NULL, 0);
      if (vs == VS_SCENE || vs == VS_UI)
         dkCmdBufBindVtxBufferState(cmd, &stride, 1);
      dk.layout         = vs + 1;
      dk.bound_vertices = DK_GPU_ADDR_INVALID;
   }
   if (address == dk.bound_vertices)
      return;
   dk.bound_vertices = address;
   if (vs == VS_QUAD)
      dkCmdBufBindStorageBuffer(cmd, DkStage_Vertex, 2, address, size);
   else if (vs != VS_POST)
      dkCmdBufBindVtxBuffer(cmd, 0, address, size);
}

/* The three textures of the fragment shader, by their descriptors */
static void deko3d_textures(unsigned a, unsigned b, unsigned c, unsigned sampler)
{
   DkResHandle handles[3];

   handles[0] = dkMakeTextureHandle(a, sampler);
   handles[1] = dkMakeTextureHandle(b, sampler);
   handles[2] = dkMakeTextureHandle(c, sampler);
   if (!memcmp(handles, dk.bound_textures, sizeof(handles)))
      return;
   memcpy(dk.bound_textures, handles, sizeof(handles));
   dkCmdBufBindTextures(dk.frame->cmd, DkStage_Fragment, 1, handles, 3);
}

/* The top stencil bit is the line of sight's: whether the polygon drawn last is
 * to be ignored. The others count the decals on a pixel: only the first one is
 * drawn. */
static void deko3d_depth_state(bool enabled, bool transparent, bool layered, bool no_los)
{
   uint32_t key = !enabled ? 1u : 2u | (transparent ? 4u : 0) | (layered ? 8u : 0) | (no_los && !layered ? 16u : 0);
   DkDepthStencilState ds;

   if (key == dk.bound_ds)
      return;
   dk.bound_ds = key;
   dkDepthStencilStateDefaults(&ds);
   ds.depthTestEnable         = enabled;
   ds.depthWriteEnable        = enabled;
   ds.stencilTestEnable       = enabled;
   ds.depthCompareOp          = transparent ? DkCompareOp_Greater : DkCompareOp_Gequal;
   ds.stencilFrontFailOp      = DkStencilOp_Keep;
   ds.stencilFrontDepthFailOp = DkStencilOp_Keep;
   ds.stencilFrontPassOp      = layered ? DkStencilOp_Incr : DkStencilOp_Replace;
   ds.stencilFrontCompareOp   = layered ? DkCompareOp_Equal : DkCompareOp_Always;
   ds.stencilBackFailOp       = ds.stencilFrontFailOp;
   ds.stencilBackDepthFailOp  = ds.stencilFrontDepthFailOp;
   ds.stencilBackPassOp       = ds.stencilFrontPassOp;
   ds.stencilBackCompareOp    = ds.stencilFrontCompareOp;
   dkCmdBufBindDepthStencilState(dk.frame->cmd, &ds);
   if (enabled)
      dkCmdBufSetStencil(dk.frame->cmd, DkFace_FrontAndBack, layered ? 0x7F : 0x80, no_los && !layered ? 0x80 : 0,
            layered ? 0x7F : 0x80);
}

static void deko3d_blend(unsigned mode)
{
   DkBlendFactor source = mode == BLEND_ALPHA ? DkBlendFactor_SrcAlpha : DkBlendFactor_One;
   DkColorState colour;
   DkBlendState blend;

   dkColorStateDefaults(&colour);
   dkColorStateSetBlendEnable(&colour, 0, mode != BLEND_NONE);
   dkCmdBufBindColorState(dk.frame->cmd, &colour);
   if (mode == BLEND_NONE)
      return;
   dkBlendStateDefaults(&blend);
   dkBlendStateSetFactors(&blend, source, DkBlendFactor_InvSrcAlpha, source, DkBlendFactor_InvSrcAlpha);
   dkCmdBufBindBlendState(dk.frame->cmd, 0, &blend);
}

static void deko3d_viewport(const rhi_rect_t *rect)
{
   DkViewport v;

   v.x      = (float)rect->x;
   v.y      = (float)rect->y;
   v.width  = (float)rect->width;
   v.height = (float)rect->height;
   v.near   = 0.0f;
   v.far    = 1.0f;
   dkCmdBufSetViewports(dk.frame->cmd, 0, &v, 1);
}

static void deko3d_scissor(int x, int y, int width, int height)
{
   DkScissor s;

   s.x      = (uint32_t)x;
   s.y      = (uint32_t)y;
   s.width  = (uint32_t)width;
   s.height = (uint32_t)height;
   dkCmdBufSetScissors(dk.frame->cmd, 0, &s, 1);
}

/* Binds targets of one size, all of their channels written, and sets the
 * scissor to their whole */
static void deko3d_targets(deko3d_picture_t *const *colours, unsigned count, deko3d_picture_t *depth)
{
   DkImageView views[4];
   DkImageView const *pointers[3];
   DkColorWriteState writes;
   unsigned i;

   for (i = 0; i < count; i++)
   {
      dkImageViewDefaults(&views[i], &colours[i]->image);
      pointers[i] = &views[i];
   }
   if (depth)
      dkImageViewDefaults(&views[3], &depth->image);
   dkCmdBufBindRenderTargets(dk.frame->cmd, pointers, count, depth ? &views[3] : NULL);
   dkColorWriteStateDefaults(&writes);
   dkCmdBufBindColorWriteState(dk.frame->cmd, &writes);
   deko3d_scissor(0, 0, (int)RHI_X(colours[0]->size), (int)RHI_Y(colours[0]->size));
}

static void deko3d_clear(const float *colour)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

   dkCmdBufClearColor(dk.frame->cmd, 0, DkColorMask_RGBA, colour ? colour : black);
}

static void deko3d_main_open(void)
{
   deko3d_picture_t *p = dk.config.resolve ? &dk.main : &dk.outputs[dk.output];

   deko3d_draw_begin();
   deko3d_targets(&p, 1, NULL);
   if (!dk.main_begun)
      deko3d_clear(NULL);
   dk.main_begun = true;
   if (!dk.config.resolve)
      dk.output_begun = true;
}

static void deko3d_output_open(void)
{
   deko3d_picture_t *p = &dk.outputs[dk.output];

   deko3d_draw_begin();
   deko3d_targets(&p, 1, NULL);
   if (!dk.output_begun)
      deko3d_clear(NULL);
   dk.output_begun = true;
}

static void deko3d_post_init(rhi_post_t *post)
{
   memset(post, 0, sizeof(*post));
   post->rect[0] = -1.0f;       /* the first row is at -1 */
   post->rect[1] = -1.0f;
   post->rect[2] = 1.0f;
   post->rect[3] = 1.0f;
   post->uv[2]   = 1.0f;
   post->uv[3]   = 1.0f;
}

static void deko3d_constants(uint32_t offset, uint32_t whole, const void *data, uint32_t size)
{
   dkCmdBufPushConstants(dk.frame->cmd, dk.uniforms.gpu + offset, whole, 0, size, data);
}

static void deko3d_post(unsigned ps, unsigned blend, const rhi_post_t *post, const rhi_rect_t *viewport)
{
   deko3d_draw_begin();
   deko3d_shaders(VS_POST, ps);
   deko3d_vertices(VS_POST, 0, 0);
   deko3d_depth_state(false, false, false, false);
   deko3d_blend(blend);
   deko3d_viewport(viewport);
   deko3d_constants(VIEW_SIZE, DRAW_SIZE, post, sizeof(*post));
   dkCmdBufDraw(dk.frame->cmd, DkPrimitive_TriangleStrip, 4, 1, 0, 0);
}

static void deko3d_whole(rhi_rect_t *rect, uint32_t size)
{
   rect->x      = 0;
   rect->y      = 0;
   rect->width  = (int)RHI_X(size);
   rect->height = (int)RHI_Y(size);
}

/* --- the frame --- */

static bool deko3d_frame_begin(void)
{
   deko3d_picture_t *p;

   dk.output = dk.iface->get_sync_index(dk.iface->handle);
   if (dk.output >= MAX_OUTPUTS)
      return false;
   p = &dk.outputs[dk.output];
   if (p->size != dk.config.output_size)
   {
      /* the frontend shows the last picture again until it is given another:
       * not once its memory has gone */
      if (dk.handed == dk.output + 1)
      {
         dk.iface->set_image(dk.iface->handle, NULL, NULL);
         dk.handed = 0;
      }
      dk.iface->wait_sync_index(dk.iface->handle);
      deko3d_idle();
      if (!deko3d_picture_make(p, DkImageFormat_RGBA8_Unorm, dk.config.output_size, 1, 1,
               DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine))
         return false;
   }
   if (!deko3d_record())
      return false;
   dk.in_frame     = true;
   dk.main_begun   = false;
   dk.output_begun = false;
   return true;
}

static void deko3d_frame_end(void)
{
   deko3d_picture_t *p = &dk.outputs[dk.output];
   struct retro_deko3d_image image;
   deko3d_frame_t *f = dk.frame;

   if (!dk.in_frame || !f)
      return;
   dk.in_frame = false;
   if (!dk.output_begun)
      deko3d_output_open();
   deko3d_submit();
   image.image        = &p->image;
   image.x            = 0;
   image.y            = 0;
   image.width        = RHI_X(p->size);
   image.height       = RHI_Y(p->size);
   image.image_width  = image.width;
   image.image_height = image.height;
   dk.iface->set_image(dk.iface->handle, &image, &f->fence);
   dk.handed = dk.output + 1;
}

static void deko3d_main_clear(const float *colour)
{
   if (!dk.in_frame || !dk.frame)
      return;
   deko3d_main_open();
   deko3d_clear(colour);
}

static void deko3d_tile_draw(unsigned layer, const rhi_rect_t *viewport)
{
   rhi_post_t post;
   unsigned ps = PS_TILE;

   if (!dk.in_frame || !dk.frame || viewport->width <= 0 || viewport->height <= 0)
      return;
   if (dk.config.tile_filter == 1)
      ps = PS_TILE_BIQUINTIC;
   else if (dk.config.tile_filter == 3)
      ps = PS_TILE_BICUBIC;
   deko3d_main_open();
   deko3d_post_init(&post);
   post.a[0] = RHI_TILE_WIDTH;
   post.a[1] = RHI_TILE_HEIGHT;
   post.a[2] = 1.0f / RHI_TILE_WIDTH;
   post.a[3] = 1.0f / RHI_TILE_HEIGHT;
   deko3d_textures(IMAGE_TILE + layer, IMAGE_TILE + layer, IMAGE_TILE + layer,
         dk.config.tile_filter ? SAMPLER_LINEAR : SAMPLER_NEAREST);
   deko3d_post(ps, BLEND_ALPHA, &post, viewport);
}

static void deko3d_scene_targets(deko3d_picture_t *depth)
{
   deko3d_picture_t *targets[3];
   unsigned i;

   for (i = 0; i < 3; i++)
      targets[i] = &dk.colour[i];
   deko3d_targets(targets, 3, depth);
}

static void deko3d_scene_begin(void)
{
   static const float none[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   unsigned i;

   if (!deko3d_record())
      return;
   deko3d_draw_begin();
   /* (a scene before it in the frame has been composited from them) */
   dkCmdBufBarrier(dk.frame->cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
   deko3d_scene_targets(NULL);
   for (i = 0; i < 3; i++)
      dkCmdBufClearColor(dk.frame->cmd, i, DkColorMask_RGBA, none);
}

static void deko3d_scene_fog(const rhi_post_t *fog, const rhi_rect_t *viewport)
{
   if (dk.frame && viewport->width > 0 && viewport->height > 0)
      deko3d_post(PS_FOG, BLEND_NONE, fog, viewport);
}

static void deko3d_scene_pass(enum rhi_pass pass, bool both)
{
   DkCmdBuf cmd;

   if (!dk.frame)
      return;
   cmd = dk.frame->cmd;
   if (pass == RHI_PASS_TRANS1 && both)
   {
      /* the last pass starts from what the opaque polygons left */
      DkImageView from, to;
      DkImageRect rect;

      dkImageViewDefaults(&from, &dk.depth[0].image);
      dkImageViewDefaults(&to, &dk.depth[1].image);
      rect.x      = 0;
      rect.y      = 0;
      rect.z      = 0;
      rect.width  = RHI_X(dk.depth[0].size);
      rect.height = RHI_Y(dk.depth[0].size);
      rect.depth  = 1;
      dkCmdBufBarrier(cmd, DkBarrier_Primitives, 0);
      dkCmdBufCopyImage(cmd, &from, &rect, &to, &rect, 0);
      dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Zcull);
   }
   dk.pass        = pass;
   dk.scene_depth = pass == RHI_PASS_TRANS2 && both;
   deko3d_draw_begin();
   deko3d_scene_targets(&dk.depth[dk.scene_depth]);
   if (pass == RHI_PASS_COLOUR)
      dkCmdBufClearDepthStencil(cmd, true, 0.0f, 0xFF, 0);
   else
   {
      /* a layer keeps its own output location */
      DkColorWriteState writes;
      unsigned i;

      dkColorWriteStateDefaults(&writes);
      for (i = 0; i < 3; i++)
      {
         if (i != (unsigned)pass)
            dkColorWriteStateSetMask(&writes, i, 0);
      }
      dkCmdBufBindColorWriteState(cmd, &writes);
   }
   deko3d_blend(BLEND_NONE);
}

static void deko3d_scene_view(const rhi_view_t *view, const rhi_rect_t *viewport)
{
   rhi_view_t v = *view;

   if (!dk.frame)
      return;
   v.misc[1] = 0.0f;
   v.misc[2] = 1.0f;            /* rows are stored from the bottom, which clip space's -1 is */
   v.misc[3] = dk.pass == RHI_PASS_COLOUR ? 1.0f : 0.0f;
   deko3d_constants(0, VIEW_SIZE, &v, sizeof(v));
   deko3d_textures(IMAGE_BANK, IMAGE_BANK, IMAGE_BANK, SAMPLER_NEAREST);
   if (viewport->width > 0 && viewport->height > 0)
      deko3d_viewport(viewport);
}

static void deko3d_scene_draw(const rhi_draw_t *draw, unsigned first, unsigned count)
{
   const bool ram = first >= RHI_ROM_VERTS;
   uint32_t bits  = draw->bits[0];
   rhi_draw_t d   = *draw;
   DkGpuAddr from;
   uint32_t size;

   if (!dk.frame || !count)
      return;
   from = ram ? dk.frame->vertices.gpu : dk.rom.gpu;
   size = (ram ? RHI_RAM_VERTS : RHI_ROM_VERTS) * (uint32_t)sizeof(rhi_vertex_t);
   if (ram)
      first -= RHI_ROM_VERTS;
   d.bits[3] = dk.pass;
   deko3d_draw_begin();
   deko3d_depth_state(true, dk.pass != RHI_PASS_COLOUR, (bits & RHI_BIT_LAYERED) != 0, (bits & RHI_BIT_NO_LOS) != 0);
   if (dk.config.quads)
   {
      d.bits[3] |= (first / 4) << 2;
      first      = 0;
      count      = count / 4 * 6;
      deko3d_shaders(VS_QUAD, PS_QUAD);
      deko3d_vertices(VS_QUAD, from, size);
   }
   else
   {
      deko3d_shaders(VS_SCENE, PS_SCENE);
      deko3d_vertices(VS_SCENE, from, size);
   }
   deko3d_constants(VIEW_SIZE, DRAW_SIZE, &d, sizeof(d));
   dkCmdBufDraw(dk.frame->cmd, DkPrimitive_Triangles, count, 1, first, 0);
}

static void deko3d_los_request(unsigned slot, uint32_t position)
{
   deko3d_picture_t *target = &dk.los;
   DkImageView view;
   DkImageRect rect;
   DkCopyBuf to;
   rhi_post_t post;
   rhi_rect_t pixel;

   if (!dk.frame)
      return;
   dkCmdBufBarrier(dk.frame->cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
   deko3d_targets(&target, 1, NULL);
   deko3d_post_init(&post);
   post.a[0]    = (float)RHI_X(position);
   post.a[1]    = (float)RHI_Y(position);
   pixel.x      = 0;
   pixel.y      = 0;
   pixel.width  = 1;
   pixel.height = 1;
   deko3d_textures(IMAGE_DEPTH + dk.scene_depth * 2, IMAGE_DEPTH + dk.scene_depth * 2 + 1, IMAGE_BANK, SAMPLER_NEAREST);
   deko3d_post(PS_LOS, BLEND_NONE, &post, &pixel);
   dkImageViewDefaults(&view, &dk.los.image);
   rect.x         = 0;
   rect.y         = 0;
   rect.z         = 0;
   rect.width     = 1;
   rect.height    = 1;
   rect.depth     = 1;
   to.addr        = dk.frame->los.gpu + slot * 16;
   to.rowLength   = 0;
   to.imageHeight = 0;
   deko3d_copy_begin();
   dkCmdBufCopyImageToBuffer(dk.frame->cmd, &view, &rect, &to, 0);
   dk.los_frame[slot]   = dk.frame;
   dk.los_serial[slot]  = dk.serial + 1;
   dk.los_pending[slot] = true;
}

static bool deko3d_los_result(unsigned slot, float *depth, unsigned *stencil)
{
   deko3d_frame_t *f = dk.los_frame[slot];
   uint32_t value[2];

   if (!dk.los_pending[slot])
      return false;
   dk.los_pending[slot] = false;
   /* a frame that is being recorded again, or has been, is another's */
   if (f == dk.frame || f->serial != dk.los_serial[slot] || !deko3d_wait(f, WAIT_LIMIT))
      return false;
   memcpy(value, f->los.cpu + slot * 16, sizeof(value));
   memcpy(depth, &value[0], sizeof(*depth));
   *stencil = value[1];
   return true;
}

static void deko3d_scene_end(void)
{
   rhi_post_t post;
   rhi_rect_t rect;

   if (!dk.in_frame || !dk.frame)
      return;
   dkCmdBufBarrier(dk.frame->cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
   deko3d_main_open();
   deko3d_whole(&rect, dk.config.main_size);
   deko3d_post_init(&post);
   post.a[0] = (float)(rect.height - 1);
   deko3d_textures(IMAGE_COLOUR, IMAGE_COLOUR + 1, IMAGE_COLOUR + 2, SAMPLER_NEAREST);
   deko3d_post(PS_COMPOSITE, BLEND_PREMULTIPLIED, &post, &rect);
}

static void deko3d_resolve(const rhi_post_t *post)
{
   rhi_post_t p = *post;
   rhi_rect_t rect;

   if (!dk.config.resolve || !dk.in_frame || !dk.frame)
      return;
   if (!dk.main_begun)
      deko3d_main_open();
   dkCmdBufBarrier(dk.frame->cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
   deko3d_output_open();
   p.rect[0] = -1.0f;
   p.rect[1] = -1.0f;
   p.rect[2] = 1.0f;
   p.rect[3] = 1.0f;
   deko3d_whole(&rect, dk.config.output_size);
   deko3d_textures(IMAGE_MAIN, IMAGE_MAIN, IMAGE_MAIN, SAMPLER_NEAREST);
   deko3d_post(PS_RESOLVE, BLEND_NONE, &p, &rect);
}

static void deko3d_ui_draw(const rhi_ui_t *ui)
{
   uint32_t vertex_size = ui->vertex_count * (uint32_t)sizeof(rhi_ui_vertex_t);
   uint32_t index_size  = ui->index_count * (uint32_t)sizeof(uint16_t);
   uint32_t at          = dk.dynamic_used;
   rhi_post_t post;
   DkCmdBuf cmd;

   if (!dk.in_frame || !dk.frame || !dk.ui[ui->texture].size || DYNAMIC_SIZE - at < vertex_size + index_size + 8)
      return;
   cmd = dk.frame->cmd;
   if (dk.config.resolve || dk.output_begun)
      deko3d_output_open();
   else
      deko3d_main_open();
   memcpy(dk.frame->dynamic.cpu + at, ui->vertices, vertex_size);
   if (index_size)
      memcpy(dk.frame->dynamic.cpu + at + vertex_size, ui->indices, index_size);
   dk.dynamic_used = ALIGN(at + vertex_size + index_size, 4u);
   deko3d_post_init(&post);
   post.rect[0] = ui->scale[0] * 2.0f;
   post.rect[1] = ui->scale[1] * 2.0f;
   post.rect[2] = ui->offset[0] * 2.0f - 1.0f;
   post.rect[3] = ui->offset[1] * 2.0f - 1.0f;
   deko3d_shaders(VS_UI, PS_UI);
   deko3d_vertices(VS_UI, dk.frame->dynamic.gpu + at, vertex_size);
   deko3d_depth_state(false, false, false, false);
   deko3d_blend(ui->blend ? BLEND_ALPHA : BLEND_NONE);
   deko3d_viewport(&ui->viewport);
   deko3d_scissor(ui->scissor.x, ui->scissor.y, ui->scissor.width, ui->scissor.height);
   deko3d_textures(IMAGE_UI + ui->texture, IMAGE_UI + ui->texture, IMAGE_UI + ui->texture, SAMPLER_LINEAR);
   deko3d_constants(VIEW_SIZE, DRAW_SIZE, &post, sizeof(post));
   if (index_size)
   {
      dkCmdBufBindIdxBuffer(cmd, DkIdxFormat_Uint16, dk.frame->dynamic.gpu + at + vertex_size);
      dkCmdBufDrawIndexed(cmd, DkPrimitive_Triangles, ui->index_count, 1, 0, 0, 0);
   }
   else
      dkCmdBufDraw(cmd, DkPrimitive_Triangles, ui->vertex_count, 1, 0, 0);
}

/* --- setting up --- */

static void deko3d_targets_free(void)
{
   unsigned i;

   for (i = 0; i < 3; i++)
      deko3d_picture_free(&dk.colour[i]);
   for (i = 0; i < 2; i++)
      deko3d_picture_free(&dk.depth[i]);
   deko3d_picture_free(&dk.main);
}

static bool deko3d_configure(const rhi_config_t *config)
{
   unsigned i;

   deko3d_idle();
   deko3d_targets_free();
   dk.config = *config;
   for (i = 0; i < 3; i++)
   {
      if (!deko3d_picture_make(&dk.colour[i], DkImageFormat_RGBA8_Unorm, config->main_size, 1, 1, DkImageFlags_UsageRender))
         return false;
      deko3d_descriptor(IMAGE_COLOUR + i, &dk.colour[i], DkDsSource_Depth);
   }
   for (i = 0; i < 2; i++)
   {
      if (!deko3d_picture_make(&dk.depth[i], DkImageFormat_ZF32_X24S8, config->main_size, 1, 1, DkImageFlags_UsageRender))
         return false;
      deko3d_descriptor(IMAGE_DEPTH + i * 2, &dk.depth[i], DkDsSource_Depth);
      deko3d_descriptor(IMAGE_DEPTH + i * 2 + 1, &dk.depth[i], DkDsSource_Stencil);
   }
   if (config->resolve)
   {
      if (!deko3d_picture_make(&dk.main, DkImageFormat_RGBA8_Unorm, config->main_size, 1, 1, DkImageFlags_UsageRender))
         return false;
      deko3d_descriptor(IMAGE_MAIN, &dk.main, DkDsSource_Depth);
   }
   for (i = 0; i < 4; i++)
      dk.los_pending[i] = false;
   return true;
}

static unsigned deko3d_caps(void)
{
   return RHI_CAP_QUADS;
}

static void deko3d_destroy(void)
{
   unsigned i;

   if (!dk.iface)
      return;
   /* the frontend shows the last picture again until it is told not to */
   dk.iface->set_image(dk.iface->handle, NULL, NULL);
   dk.iface->wait_sync_index(dk.iface->handle);
   if (dk.queue)
      deko3d_idle();
   deko3d_targets_free();
   for (i = 0; i < MAX_OUTPUTS; i++)
      deko3d_picture_free(&dk.outputs[i]);
   for (i = 0; i < RHI_UI_TEXTURES; i++)
      deko3d_picture_free(&dk.ui[i]);
   for (i = 0; i < 2; i++)
      deko3d_picture_free(&dk.tiles[i]);
   deko3d_picture_free(&dk.los);
   deko3d_picture_free(&dk.bank);
   for (i = 0; i < FRAMES; i++)
      deko3d_frame_free(&dk.frames[i]);
   if (dk.queue)
      dkQueueDestroy(dk.queue);
   deko3d_memory_free(&dk.rom);
   deko3d_memory_free(&dk.descriptors);
   deko3d_memory_free(&dk.uniforms);
   deko3d_memory_free(&dk.code);
   memset(&dk, 0, sizeof(dk));
}

#define CODE(name) { dksh_##name, sizeof(dksh_##name) }
static const struct
{
   const uint32_t *code;
   size_t size;
} sources[SHADER_COUNT] =
{
   CODE(scene_vert), CODE(quad_vert), CODE(post_vert), CODE(ui_vert), CODE(scene_frag), CODE(quad_frag),
   CODE(fog_frag), CODE(composite_frag), CODE(tile_frag), CODE(tile_biquintic_frag), CODE(tile_bicubic_frag),
   CODE(resolve_frag), CODE(los_frag), CODE(ui_frag)
};
#undef CODE

/* The scratch memory the hungriest of them needs for a warp. In a DKSH's words
 * the fifth is where its program's header is, whose sixth says that. Asked for
 * in steps of 2 KB: drako3d rounds what is between down. */
static uint32_t deko3d_shaders_scratch(void)
{
   uint32_t most = 0;
   unsigned i;

   for (i = 0; i < SHADER_COUNT; i++)
   {
      uint32_t bytes = sources[i].code[sources[i].code[4] / 4 + 5];

      if (bytes > most)
         most = bytes;
   }
   return ALIGN(most, 2048u);
}

static bool deko3d_shaders_make(void)
{
   uint32_t offset = 0;
   unsigned i;

   for (i = 0; i < SHADER_COUNT; i++)
      offset += ALIGN((uint32_t)sources[i].size, (uint32_t)DK_SHADER_CODE_ALIGNMENT);
   if (!deko3d_memory_make(&dk.code, offset + DK_SHADER_CODE_UNUSABLE_SIZE,
            DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code))
      return false;
   for (i = 0, offset = 0; i < SHADER_COUNT; i++)
   {
      DkShaderMaker maker;

      memcpy(dk.code.cpu + offset, sources[i].code, sources[i].size);
      dkShaderMakerDefaults(&maker, dk.code.block, offset);
      dkShaderInitialize(&dk.shaders[i], &maker);
      if (!dkShaderIsValid(&dk.shaders[i]))
         return false;
      offset += ALIGN((uint32_t)sources[i].size, (uint32_t)DK_SHADER_CODE_ALIGNMENT);
   }
   return true;
}

/* What does not depend on the size of the picture */
static bool deko3d_make(void)
{
   static const uint32_t white = 0xFFFFFFFFu;
   DkSamplerDescriptor *samplers;
   DkQueueMaker queue;
   unsigned i;

   dkQueueMakerDefaults(&queue, dk.iface->device);
   queue.flags = DkQueueFlags_Graphics;
   if (queue.perWarpScratchMemorySize < deko3d_shaders_scratch())
      queue.perWarpScratchMemorySize = deko3d_shaders_scratch();
   dk.queue    = dkQueueCreate(&queue);
   if (!dk.queue || !deko3d_shaders_make() || !deko3d_buffer_make(&dk.uniforms, VIEW_SIZE + DRAW_SIZE)
         || !deko3d_buffer_make(&dk.descriptors,
            (uint32_t)(SAMPLER_COUNT * sizeof(DkSamplerDescriptor) + IMAGE_COUNT * sizeof(DkImageDescriptor)))
         || !deko3d_memory_make(&dk.rom, RHI_ROM_VERTS * (uint32_t)sizeof(rhi_vertex_t), DkMemBlockFlags_GpuCached))
      return false;
   samplers = (DkSamplerDescriptor *)(void *)dk.descriptors.cpu;
   for (i = 0; i < SAMPLER_COUNT; i++)
   {
      DkSampler s;

      dkSamplerDefaults(&s);
      s.minFilter   = i == SAMPLER_LINEAR ? DkFilter_Linear : DkFilter_Nearest;
      s.magFilter   = s.minFilter;
      s.wrapMode[0] = DkWrapMode_ClampToEdge;
      s.wrapMode[1] = DkWrapMode_ClampToEdge;
      s.wrapMode[2] = DkWrapMode_ClampToEdge;
      dkSamplerDescriptorInitialize(&samplers[i], &s);
   }
   for (i = 0; i < FRAMES; i++)
   {
      if (!deko3d_frame_make(&dk.frames[i]))
         return false;
   }
   if (!deko3d_picture_make(&dk.bank, DkImageFormat_R16_Uint, RHI_PACK(RHI_BANK_WIDTH, RHI_BANK_HEIGHT), RHI_BANK_LEVELS, 2, 0)
         || !deko3d_picture_make(&dk.los, DkImageFormat_RGBA32_Uint, RHI_PACK(1, 1), 1, 1, DkImageFlags_UsageRender))
      return false;
   deko3d_descriptor(IMAGE_BANK, &dk.bank, DkDsSource_Depth);
   for (i = 0; i < 2; i++)
   {
      if (!deko3d_picture_make(&dk.tiles[i], DkImageFormat_RGBA8_Unorm, RHI_PACK(RHI_TILE_WIDTH, RHI_TILE_HEIGHT), 1, 1, 0))
         return false;
      deko3d_descriptor(IMAGE_TILE + i, &dk.tiles[i], DkDsSource_Depth);
   }
   deko3d_ui_texture(RHI_UI_WHITE, 1, 1, &white);
   return dk.ui[RHI_UI_WHITE].size != 0;
}

bool rhi_deko3d_library(void)
{
#define THERE(name) && name
   return true DK_LIBRARY(THERE);
#undef THERE
}

static void deko3d_setup(struct retro_hw_render_callback *cb, retro_environment_t env)
{
   (void)env;
   cb->context_type  = RETRO_HW_CONTEXT_DEKO3D;
   cb->version_major = 0;
   cb->version_minor = 0;
}

static bool deko3d_reset(const struct retro_hw_render_callback *cb, retro_environment_t env, retro_log_printf_t log)
{
   const struct retro_hw_render_interface_deko3d *iface = NULL;

   (void)cb;
   memset(&dk, 0, sizeof(dk));
   if (!env(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_DEKO3D
         || iface->interface_version != RETRO_HW_RENDER_INTERFACE_DEKO3D_VERSION)
   {
      log(RETRO_LOG_ERROR, "[Supermodel] deko3d: no usable render interface from the frontend.\n");
      return false;
   }
   dk.iface = iface;
   dk.log   = log;
   if (!deko3d_make())
   {
      log(RETRO_LOG_ERROR, "[Supermodel] deko3d: could not make the renderer's objects.\n");
      deko3d_destroy();
      return false;
   }
   return true;
}

const rhi_backend_t rhi_backend_deko3d =
{
   "deko3d",
   "deko3d",
   RETRO_HW_CONTEXT_DEKO3D,
   deko3d_setup,
   deko3d_reset,
   deko3d_destroy,
   deko3d_configure,
   deko3d_caps,
   deko3d_bank_upload,
   deko3d_tile_upload,
   deko3d_ui_texture,
   deko3d_rom_upload,
   deko3d_ram_map,
   deko3d_ram_unmap,
   deko3d_frame_begin,
   deko3d_frame_end,
   deko3d_main_clear,
   deko3d_tile_draw,
   deko3d_scene_begin,
   deko3d_scene_fog,
   deko3d_scene_pass,
   deko3d_scene_view,
   deko3d_scene_draw,
   deko3d_los_request,
   deko3d_los_result,
   deko3d_scene_end,
   deko3d_resolve,
   deko3d_ui_draw
};
