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
 * rhi_vulkan.c
 *
 * The renderer on Vulkan 1.0, through libretro's Vulkan interface. No device
 * feature is needed. The shaders are SPIR-V, kept in shaders/spirv.h.
 *
 * The frontend gets one image per sync index, drawn into directly unless there
 * is a resolve pass. What a frame is recorded with comes from a ring of its
 * own, gone round by fences, as the frontend may ask for the same index twice
 * with the first frame still on the GPU. A frame is submitted here and not left
 * to set_command_buffers: the frontend drops those of a frame it does not show,
 * and the texture and vertex uploads recorded in it would go with them. The
 * queue lock is the frontend's, taken for that one submission. The scene's layers, the texture
 * memory and the static vertices exist once: one queue runs the frames in
 * order, and barriers keep them apart.
 */

#include <stdlib.h>
#include <string.h>

#define VK_NO_PROTOTYPES
#include <libretro_vulkan.h>

#include "rhi.h"
#include "shaders/spirv.h"

#define MAX_FRAMES     8
#define VIEW_STRIDE    256
#define MAX_VIEWS      4096
#define DYNAMIC_SIZE   (1u << 20)      /* a frame's overlay vertices and indices */
#define STAGING_CHUNK  (2u << 20)
#define MAX_COPIES     64
#define WAIT_LIMIT     ((uint64_t)5000000000u)   /* nanoseconds: a GPU that takes longer is lost */
#define COLOUR_FORMAT  VK_FORMAT_R8G8B8A8_UNORM

#define DEVICE_FUNCS(X) \
   X(AllocateCommandBuffers) X(AllocateDescriptorSets) X(AllocateMemory) X(BeginCommandBuffer) \
   X(BindBufferMemory) X(BindImageMemory) X(CmdBeginRenderPass) X(CmdBindDescriptorSets) \
   X(CmdBindIndexBuffer) X(CmdBindPipeline) X(CmdBindVertexBuffers) X(CmdClearAttachments) \
   X(CmdCopyBuffer) X(CmdCopyBufferToImage) X(CmdCopyImage) X(CmdCopyImageToBuffer) X(CmdDraw) \
   X(CmdDrawIndexed) X(CmdEndRenderPass) X(CmdPipelineBarrier) X(CmdPushConstants) X(CmdSetScissor) \
   X(CmdSetStencilReference) X(CmdSetViewport) X(CreateBuffer) X(CreateCommandPool) \
   X(CreateDescriptorPool) X(CreateDescriptorSetLayout) X(CreateFence) X(CreateFramebuffer) \
   X(CreateGraphicsPipelines) X(CreateImage) X(CreateImageView) X(CreatePipelineCache) \
   X(CreatePipelineLayout) X(CreateRenderPass) X(CreateSampler) X(CreateShaderModule) \
   X(DestroyBuffer) X(DestroyCommandPool) X(DestroyDescriptorPool) X(DestroyDescriptorSetLayout) \
   X(DestroyFence) X(DestroyFramebuffer) X(DestroyImage) X(DestroyImageView) X(DestroyPipeline) \
   X(DestroyPipelineCache) X(DestroyPipelineLayout) X(DestroyRenderPass) X(DestroySampler) \
   X(DestroyShaderModule) X(DeviceWaitIdle) X(EndCommandBuffer) X(FreeMemory) \
   X(GetBufferMemoryRequirements) X(GetFenceStatus) X(GetImageMemoryRequirements) X(MapMemory) \
   X(QueueSubmit) X(ResetCommandPool) X(ResetFences) X(UpdateDescriptorSets) X(WaitForFences)

typedef struct vk_funcs
{
#define X(name) PFN_vk##name name;
   DEVICE_FUNCS(X)
#undef X
   PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties;
   PFN_vkGetPhysicalDeviceFormatProperties GetPhysicalDeviceFormatProperties;
   PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties;
} vk_funcs_t;

typedef struct vk_buffer
{
   VkBuffer buffer;
   VkDeviceMemory memory;
   uint8_t *mapped;
} vk_buffer_t;

typedef struct vk_image
{
   VkImage image;
   VkDeviceMemory memory;
   VkImageView view;
} vk_image_t;

typedef struct vk_staging
{
   struct vk_staging *next;
   vk_buffer_t buffer;
   uint32_t capacity, used;
} vk_staging_t;

/* What a frame is recorded with. Untouched until its fence has signalled. */
typedef struct vk_frame
{
   VkFence fence;
   VkCommandPool pool;
   VkCommandBuffer cmd;
   VkDescriptorSet scene_set[2];        /* the quads' vertices: rom, or this frame's */
   vk_buffer_t vertices;        /* RHI_RAM_VERTS */
   vk_buffer_t views;
   vk_buffer_t dynamic;
   vk_buffer_t los;             /* depth and stencil for each slot, eight bytes */
   vk_staging_t *staging;
   uint32_t serial;
   bool pending;                /* submitted, and the fence not seen yet */
} vk_frame_t;

/* What the frontend is handed for a sync index */
typedef struct vk_output
{
   vk_image_t image;
   VkFramebuffer framebuffer;
   struct retro_vulkan_image handoff;
   uint32_t size;
} vk_output_t;

enum
{
   PASS_SCENE_FIRST = 0,        /* clears the colours */
   PASS_SCENE,
   PASS_TRANS1,
   PASS_TRANS2,
   PASS_MAIN,
   PASS_COUNT
};

enum
{
   PIPE_SCENE = 0,              /* rhi_pass * 2 + layered */
   PIPE_QUAD = PIPE_SCENE + 6,  /* the same for quads */
   PIPE_FOG = PIPE_QUAD + 6,
   PIPE_COMPOSITE,
   PIPE_TILE,
   PIPE_RESOLVE,
   PIPE_UI,
   PIPE_UI_BLEND,
   PIPE_COUNT
};

/* post descriptor sets */
enum
{
   SET_COMPOSITE = 0,
   SET_TILE,
   SET_RESOLVE = SET_TILE + 2,
   SET_UI,
   SET_COUNT = SET_UI + RHI_UI_TEXTURES
};

/* a pipeline's fixed function state */
typedef struct vk_state
{
   const uint32_t *vs, *fs;
   size_t vs_size, fs_size;
   VkPipelineLayout layout;
   unsigned pass;
   VkCompareOp depth;
   VkBlendFactor src, dst;
   uint8_t vertices;            /* 0: none, 1: rhi_vertex_t, 2: rhi_ui_vertex_t */
   bool strip;
   bool depth_test;
   bool layered;
   bool blend;
} vk_state_t;

static struct
{
   vk_funcs_t f;
   VkPhysicalDeviceMemoryProperties memory;
   vk_frame_t frames[MAX_FRAMES];
   vk_output_t outputs[MAX_FRAMES];
   const struct retro_hw_render_interface_vulkan *iface;
   retro_log_printf_t log;
   VkDevice device;
   VkRenderPass passes[PASS_COUNT];
   VkPipeline pipelines[PIPE_COUNT];
   VkDescriptorSet sets[SET_COUNT];
   VkDescriptorSetLayout scene_set_layout, post_set_layout;
   VkPipelineLayout scene_layout, post_layout;
   VkDescriptorPool descriptors;
   VkPipelineCache cache;
   VkSampler nearest, linear;

   vk_buffer_t rom;             /* RHI_ROM_VERTS */
   vk_image_t bank;             /* two layers: the pages */
   vk_image_t tiles[2];
   vk_image_t ui[RHI_UI_TEXTURES];
   vk_image_t colour[3];
   vk_image_t depth[2];         /* the second one is trans2's */
   vk_image_t main;             /* only with a resolve pass */
   VkFramebuffer scene_framebuffer;
   VkFramebuffer trans_framebuffer[3];  /* the last one is of trans2 with the first depth */
   VkFramebuffer main_framebuffer;

   rhi_config_t config;
   VkFormat depth_format;
   unsigned frame_count;
   unsigned frame_next;
   uint32_t serial;

   /* the frame being recorded */
   vk_frame_t *frame;
   vk_output_t *output;
   VkPipeline bound_pipeline;
   VkBuffer bound_vertices;
   VkDescriptorSet bound_set;
   rhi_rect_t bottom;           /* the lower tile layer waits for main to be opened */
   rhi_rect_t copies[MAX_COPIES];       /* to the bank since the last barrier. y includes page and level. */
   float clear[4];
   unsigned copy_count;
   unsigned view_count;
   uint32_t view_offset;
   uint32_t dynamic_used;
   uint32_t stencil_reference;
   int open_pass;               /* -1: none */
   unsigned scene_depth;        /* the depth image of the last scene pass */
   bool bottom_pending;
   bool main_begun;
   bool output_begun;
   bool scene_begun;            /* the colours are cleared */
   bool depth_clean;            /* depth was cleared and nothing drawn with it */
   bool colour_ready;           /* the layers are attachments */
   bool rom_writing;            /* rom was copied into since the last barrier */
   bool opaque;
   bool quads;                  /* the device can */

   /* line of sight: the frame each request went out with */
   vk_frame_t *los_frame[4];
   uint32_t los_serial[4];
   bool los_pending[4];
} vk;

/* --- memory --- */

static bool vk_allocate(const VkMemoryRequirements *req, VkMemoryPropertyFlags want, VkDeviceMemory *out)
{
   VkMemoryAllocateInfo info;
   uint32_t i;

   info.sType          = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
   info.pNext          = NULL;
   info.allocationSize = req->size;
   for (i = 0; i < vk.memory.memoryTypeCount; i++)
   {
      if ((req->memoryTypeBits & (1u << i)) && (vk.memory.memoryTypes[i].propertyFlags & want) == want)
      {
         info.memoryTypeIndex = i;
         return vk.f.AllocateMemory(vk.device, &info, NULL, out) == VK_SUCCESS;
      }
   }
   return false;
}

static void vk_buffer_free(vk_buffer_t *b)
{
   if (b->buffer)
      vk.f.DestroyBuffer(vk.device, b->buffer, NULL);
   if (b->memory)
      vk.f.FreeMemory(vk.device, b->memory, NULL);
   b->buffer = VK_NULL_HANDLE;
   b->memory = VK_NULL_HANDLE;
   b->mapped = NULL;
}

static bool vk_buffer_make(vk_buffer_t *b, VkDeviceSize size, VkBufferUsageFlags usage, bool host)
{
   VkBufferCreateInfo info;
   VkMemoryRequirements req;
   void *mapped = NULL;

   b->buffer                  = VK_NULL_HANDLE;
   b->memory                  = VK_NULL_HANDLE;
   b->mapped                  = NULL;
   info.sType                 = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
   info.pNext                 = NULL;
   info.flags                 = 0;
   info.size                  = size;
   info.usage                 = usage;
   info.sharingMode           = VK_SHARING_MODE_EXCLUSIVE;
   info.queueFamilyIndexCount = 0;
   info.pQueueFamilyIndices   = NULL;
   if (vk.f.CreateBuffer(vk.device, &info, NULL, &b->buffer) != VK_SUCCESS)
      return false;
   vk.f.GetBufferMemoryRequirements(vk.device, b->buffer, &req);
   if (host)
   {
      if (!vk_allocate(&req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &b->memory))
         return false;
   }
   else if (!vk_allocate(&req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &b->memory)
         && !vk_allocate(&req, 0, &b->memory))
      return false;
   if (vk.f.BindBufferMemory(vk.device, b->buffer, b->memory, 0) != VK_SUCCESS)
      return false;
   if (host && vk.f.MapMemory(vk.device, b->memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
      return false;
   b->mapped = (uint8_t *)mapped;
   return true;
}

static void vk_image_free(vk_image_t *im)
{
   if (im->view)
      vk.f.DestroyImageView(vk.device, im->view, NULL);
   if (im->image)
      vk.f.DestroyImage(vk.device, im->image, NULL);
   if (im->memory)
      vk.f.FreeMemory(vk.device, im->memory, NULL);
   im->view   = VK_NULL_HANDLE;
   im->image  = VK_NULL_HANDLE;
   im->memory = VK_NULL_HANDLE;
}

/* Waits for everything on the device. No queue may be submitted to in the
 * meantime. */
static void vk_idle(void)
{
   vk.iface->lock_queue(vk.iface->handle);
   vk.f.DeviceWaitIdle(vk.device);
   vk.iface->unlock_queue(vk.iface->handle);
}

static bool vk_image_make(vk_image_t *im, VkFormat format, uint32_t size, unsigned levels, unsigned layers,
      VkImageCreateFlags flags, VkImageUsageFlags usage, VkImageAspectFlags aspect)
{
   VkImageCreateInfo info;
   VkImageViewCreateInfo view;
   VkMemoryRequirements req;

   im->image                  = VK_NULL_HANDLE;
   im->memory                 = VK_NULL_HANDLE;
   im->view                   = VK_NULL_HANDLE;
   info.sType                 = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
   info.pNext                 = NULL;
   info.flags                 = flags;
   info.imageType             = VK_IMAGE_TYPE_2D;
   info.format                = format;
   info.extent.width          = RHI_X(size);
   info.extent.height         = RHI_Y(size);
   info.extent.depth          = 1;
   info.mipLevels             = levels;
   info.arrayLayers           = layers;
   info.samples               = VK_SAMPLE_COUNT_1_BIT;
   info.tiling                = VK_IMAGE_TILING_OPTIMAL;
   info.usage                 = usage;
   info.sharingMode           = VK_SHARING_MODE_EXCLUSIVE;
   info.queueFamilyIndexCount = 0;
   info.pQueueFamilyIndices   = NULL;
   info.initialLayout         = VK_IMAGE_LAYOUT_UNDEFINED;
   if (vk.f.CreateImage(vk.device, &info, NULL, &im->image) != VK_SUCCESS)
      return false;
   vk.f.GetImageMemoryRequirements(vk.device, im->image, &req);
   if (!vk_allocate(&req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &im->memory) && !vk_allocate(&req, 0, &im->memory))
      return false;
   if (vk.f.BindImageMemory(vk.device, im->image, im->memory, 0) != VK_SUCCESS)
      return false;
   view.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
   view.pNext                           = NULL;
   view.flags                           = 0;
   view.image                           = im->image;
   view.viewType                        = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
   view.format                          = format;
   view.components.r                    = VK_COMPONENT_SWIZZLE_IDENTITY;
   view.components.g                    = VK_COMPONENT_SWIZZLE_IDENTITY;
   view.components.b                    = VK_COMPONENT_SWIZZLE_IDENTITY;
   view.components.a                    = VK_COMPONENT_SWIZZLE_IDENTITY;
   view.subresourceRange.aspectMask     = aspect;
   view.subresourceRange.baseMipLevel   = 0;
   view.subresourceRange.levelCount     = levels;
   view.subresourceRange.baseArrayLayer = 0;
   view.subresourceRange.layerCount     = layers;
   return vk.f.CreateImageView(vk.device, &view, NULL, &im->view) == VK_SUCCESS;
}

/* --- barriers --- */

static void vk_image_barrier(VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
      VkPipelineStageFlags src_stage, VkAccessFlags src, VkPipelineStageFlags dst_stage, VkAccessFlags dst)
{
   VkImageMemoryBarrier b;

   b.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
   b.pNext                           = NULL;
   b.srcAccessMask                   = src;
   b.dstAccessMask                   = dst;
   b.oldLayout                       = from;
   b.newLayout                       = to;
   b.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
   b.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
   b.image                           = image;
   b.subresourceRange.aspectMask     = aspect;
   b.subresourceRange.baseMipLevel   = 0;
   b.subresourceRange.levelCount     = VK_REMAINING_MIP_LEVELS;
   b.subresourceRange.baseArrayLayer = 0;
   b.subresourceRange.layerCount     = VK_REMAINING_ARRAY_LAYERS;
   vk.f.CmdPipelineBarrier(vk.frame->cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &b);
}

/* A sampled image between the shaders and a copy */
static void vk_texture_barrier(VkImage image, VkImageLayout from, bool write)
{
   if (write)
      vk_image_barrier(image, VK_IMAGE_ASPECT_COLOR_BIT, from, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
   else
      vk_image_barrier(image, VK_IMAGE_ASPECT_COLOR_BIT, from, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
}

#define DEPTH_ASPECTS (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)
#define DEPTH_STAGES  (VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT)
#define DEPTH_ACCESS  (VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT)

static void vk_depth_barrier(VkImage image, VkImageLayout from, VkImageLayout to)
{
   bool in  = from == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL || from == VK_IMAGE_LAYOUT_UNDEFINED;
   bool out = to == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

   vk_image_barrier(image, DEPTH_ASPECTS, from, to,
         in ? DEPTH_STAGES : VK_PIPELINE_STAGE_TRANSFER_BIT,
         in ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
            : from == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ? VK_ACCESS_TRANSFER_WRITE_BIT : 0,
         out ? DEPTH_STAGES : VK_PIPELINE_STAGE_TRANSFER_BIT,
         out ? DEPTH_ACCESS
            : to == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT);
}

/* --- the ring of frames --- */

static vk_staging_t *vk_staging_make(vk_frame_t *f, uint32_t capacity)
{
   vk_staging_t *s = (vk_staging_t *)malloc(sizeof(*s));

   if (!s)
      return NULL;
   if (!vk_buffer_make(&s->buffer, capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true))
   {
      vk_buffer_free(&s->buffer);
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
static void vk_staging_recycle(vk_frame_t *f, bool all)
{
   vk_staging_t **link = &f->staging;

   while (*link)
   {
      vk_staging_t *s = *link;

      if (all || !s->used || s->capacity > STAGING_CHUNK)
      {
         *link = s->next;
         vk_buffer_free(&s->buffer);
         free(s);
         continue;
      }
      s->used = 0;
      link    = &s->next;
   }
}

static bool vk_frame_make(vk_frame_t *f)
{
   VkFenceCreateInfo fence;
   VkCommandPoolCreateInfo pool;
   VkCommandBufferAllocateInfo cmd;
   VkDescriptorSetAllocateInfo set;
   VkDescriptorBufferInfo range, vertices;
   VkDescriptorImageInfo image;
   VkWriteDescriptorSet write[3];
   unsigned i;

   fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
   fence.pNext = NULL;
   fence.flags = 0;
   if (vk.f.CreateFence(vk.device, &fence, NULL, &f->fence) != VK_SUCCESS)
      return false;
   pool.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
   pool.pNext            = NULL;
   pool.flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
   pool.queueFamilyIndex = vk.iface->queue_index;
   if (vk.f.CreateCommandPool(vk.device, &pool, NULL, &f->pool) != VK_SUCCESS)
      return false;
   cmd.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
   cmd.pNext              = NULL;
   cmd.commandPool        = f->pool;
   cmd.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
   cmd.commandBufferCount = 1;
   if (vk.f.AllocateCommandBuffers(vk.device, &cmd, &f->cmd) != VK_SUCCESS)
      return false;
   if (!vk_buffer_make(&f->vertices, (VkDeviceSize)RHI_RAM_VERTS * sizeof(rhi_vertex_t),
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true)
         || !vk_buffer_make(&f->views, MAX_VIEWS * VIEW_STRIDE, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true)
         || !vk_buffer_make(&f->dynamic, DYNAMIC_SIZE, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, true)
         || !vk_buffer_make(&f->los, 4 * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true))
      return false;

   set.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
   set.pNext              = NULL;
   set.descriptorPool     = vk.descriptors;
   set.descriptorSetCount = 1;
   set.pSetLayouts        = &vk.scene_set_layout;
   if (vk.f.AllocateDescriptorSets(vk.device, &set, &f->scene_set[0]) != VK_SUCCESS
         || vk.f.AllocateDescriptorSets(vk.device, &set, &f->scene_set[1]) != VK_SUCCESS)
      return false;
   range.buffer              = f->views.buffer;
   range.offset              = 0;
   range.range               = sizeof(rhi_view_t);
   image.sampler             = vk.nearest;
   image.imageView           = vk.bank.view;
   image.imageLayout         = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
   write[0].sType            = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
   write[0].pNext            = NULL;
   write[0].dstBinding       = 0;
   write[0].dstArrayElement  = 0;
   write[0].descriptorCount  = 1;
   write[0].descriptorType   = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
   write[0].pImageInfo       = NULL;
   write[0].pBufferInfo      = &range;
   write[0].pTexelBufferView = NULL;
   write[1]                  = write[0];
   write[1].dstBinding       = 1;
   write[1].descriptorType   = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
   write[1].pImageInfo       = &image;
   write[1].pBufferInfo      = NULL;
   write[2]                  = write[0];
   write[2].dstBinding       = 2;
   write[2].descriptorType   = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
   write[2].pBufferInfo      = &vertices;
   vertices.offset           = 0;
   vertices.range            = VK_WHOLE_SIZE;
   for (i = 0; i < 2; i++)
   {
      vertices.buffer = i ? f->vertices.buffer : vk.rom.buffer;
      write[0].dstSet = f->scene_set[i];
      write[1].dstSet = f->scene_set[i];
      write[2].dstSet = f->scene_set[i];
      vk.f.UpdateDescriptorSets(vk.device, vk.quads ? 3 : 2, write, 0, NULL);
   }
   return true;
}

static void vk_frame_free(vk_frame_t *f)
{
   vk_staging_recycle(f, true);
   vk_buffer_free(&f->vertices);
   vk_buffer_free(&f->views);
   vk_buffer_free(&f->dynamic);
   vk_buffer_free(&f->los);
   if (f->pool)
      vk.f.DestroyCommandPool(vk.device, f->pool, NULL);
   if (f->fence)
      vk.f.DestroyFence(vk.device, f->fence, NULL);
   memset(f, 0, sizeof(*f));
}

/* Waits for a frame to leave the GPU */
static bool vk_frame_wait(vk_frame_t *f)
{
   if (!f->pending)
      return true;
   if (vk.f.WaitForFences(vk.device, 1, &f->fence, VK_TRUE, WAIT_LIMIT) != VK_SUCCESS)
      return false;
   vk.f.ResetFences(vk.device, 1, &f->fence);
   f->pending = false;
   return true;
}

/* Makes sure that commands can be recorded: a frame the GPU is done with, or
 * the one that has been waited for the longest. */
static bool vk_record(void)
{
   VkCommandBufferBeginInfo begin;
   vk_frame_t *f = NULL;
   unsigned i;

   if (vk.frame)
      return true;
   for (i = 0; i < vk.frame_count && !f; i++)
   {
      vk_frame_t *next = &vk.frames[(vk.frame_next + i) % vk.frame_count];

      if (!next->pending || vk.f.GetFenceStatus(vk.device, next->fence) == VK_SUCCESS)
         f = next;
   }
   if (!f)
      f = &vk.frames[vk.frame_next % vk.frame_count];
   if (!vk_frame_wait(f))
      return false;
   vk.frame_next = (unsigned)(f - vk.frames) + 1;
   vk_staging_recycle(f, false);
   vk.f.ResetCommandPool(vk.device, f->pool, 0);
   begin.sType            = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
   begin.pNext            = NULL;
   begin.flags            = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
   begin.pInheritanceInfo = NULL;
   if (vk.f.BeginCommandBuffer(f->cmd, &begin) != VK_SUCCESS)
      return false;
   vk.frame          = f;
   vk.view_count     = 0;
   vk.dynamic_used   = 0;
   vk.copy_count     = 0;
   vk.rom_writing    = false;
   vk.open_pass      = -1;
   vk.bound_pipeline = VK_NULL_HANDLE;
   vk.bound_vertices = VK_NULL_HANDLE;
   vk.bound_set      = VK_NULL_HANDLE;
   return true;
}

static void *vk_staging_take(uint32_t size, VkBuffer *buffer, VkDeviceSize *offset)
{
   vk_staging_t *s;

   size = (size + 15u) & ~15u;
   for (s = vk.frame->staging; s && s->capacity - s->used < size; s = s->next)
      ;
   if (!s)
      s = vk_staging_make(vk.frame, size > STAGING_CHUNK ? size : STAGING_CHUNK);
   if (!s)
      return NULL;
   *buffer  = s->buffer.buffer;
   *offset  = s->used;
   s->used += size;
   return s->buffer.mapped + *offset;
}

/* --- render passes --- */

static void vk_pass_end(void)
{
   if (vk.open_pass >= 0)
      vk.f.CmdEndRenderPass(vk.frame->cmd);
   vk.open_pass = -1;
}

/* What was uploaded becomes readable */
static void vk_uploads_end(void)
{
   if (vk.copy_count)
   {
      vk_texture_barrier(vk.bank.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, false);
      vk.copy_count = 0;
   }
   if (vk.rom_writing)
   {
      VkMemoryBarrier b;

      b.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
      b.pNext         = NULL;
      b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      b.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
      vk.f.CmdPipelineBarrier(vk.frame->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
            0, 1, &b, 0, NULL, 0, NULL);
      vk.rom_writing = false;
   }
}

static void vk_pass_begin(int pass, VkFramebuffer framebuffer, uint32_t size)
{
   VkRenderPassBeginInfo info;
   VkClearValue clear[4];
   VkRect2D scissor;
   unsigned i;

   vk_pass_end();
   for (i = 0; i < 4; i++)
   {
      clear[i].color.float32[0] = 0.0f;
      clear[i].color.float32[1] = 0.0f;
      clear[i].color.float32[2] = 0.0f;
      clear[i].color.float32[3] = 0.0f;
   }
   if (pass == PASS_MAIN)
      memcpy(clear[0].color.float32, vk.clear, sizeof(vk.clear));
   clear[3].depthStencil.depth   = 0.0f;
   clear[3].depthStencil.stencil = 0;
   info.sType                    = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
   info.pNext                    = NULL;
   info.renderPass               = vk.passes[pass];
   info.framebuffer              = framebuffer;
   info.renderArea.offset.x      = 0;
   info.renderArea.offset.y      = 0;
   info.renderArea.extent.width  = RHI_X(size);
   info.renderArea.extent.height = RHI_Y(size);
   info.clearValueCount          = pass <= PASS_SCENE ? 4 : pass == PASS_MAIN ? 1 : 0;
   info.pClearValues             = info.clearValueCount ? clear : NULL;
   vk.f.CmdBeginRenderPass(vk.frame->cmd, &info, VK_SUBPASS_CONTENTS_INLINE);
   scissor = info.renderArea;
   vk.f.CmdSetScissor(vk.frame->cmd, 0, 1, &scissor);
   vk.open_pass = pass;
}

static void vk_viewport(const rhi_rect_t *rect)
{
   VkViewport v;

   v.x        = (float)rect->x;
   v.y        = (float)rect->y;
   v.width    = (float)rect->width;
   v.height   = (float)rect->height;
   v.minDepth = 0.0f;
   v.maxDepth = 1.0f;
   vk.f.CmdSetViewport(vk.frame->cmd, 0, 1, &v);
}

static void vk_bind(unsigned pipeline)
{
   if (vk.bound_pipeline == vk.pipelines[pipeline])
      return;
   vk.bound_pipeline = vk.pipelines[pipeline];
   vk.f.CmdBindPipeline(vk.frame->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk.bound_pipeline);
}

/* A rectangle over the viewport with one of the post descriptor sets */
static void vk_post(unsigned pipeline, unsigned set, const rhi_post_t *post)
{
   vk_bind(pipeline);
   if (set < SET_COUNT)
      vk.f.CmdBindDescriptorSets(vk.frame->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk.post_layout, 0, 1,
            &vk.sets[set], 0, NULL);
   vk.f.CmdPushConstants(vk.frame->cmd, vk.post_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
         0, sizeof(*post), post);
   vk.f.CmdDraw(vk.frame->cmd, 4, 1, 0, 0);
}

static void vk_post_init(rhi_post_t *post)
{
   memset(post, 0, sizeof(*post));
   post->rect[0] = -1.0f;
   post->rect[1] = -1.0f;
   post->rect[2] = 1.0f;
   post->rect[3] = 1.0f;
   post->uv[2]   = 1.0f;
   post->uv[3]   = 1.0f;
}

static void vk_tile(unsigned layer, const rhi_rect_t *viewport)
{
   rhi_post_t post;

   if (viewport->width <= 0 || viewport->height <= 0)
      return;
   vk_post_init(&post);
   post.a[0] = RHI_TILE_WIDTH;
   post.a[1] = RHI_TILE_HEIGHT;
   post.a[2] = 1.0f / RHI_TILE_WIDTH;
   post.a[3] = 1.0f / RHI_TILE_HEIGHT;
   vk_viewport(viewport);
   vk_post(PIPE_TILE, SET_TILE + layer, &post);
}

/* Main is opened as late as possible, so that everything on it is one pass */
static void vk_main_open(void)
{
   if (vk.open_pass == PASS_MAIN)
      return;
   if (vk.config.resolve)
      vk_pass_begin(PASS_MAIN, vk.main_framebuffer, vk.config.main_size);
   else
   {
      vk_pass_begin(PASS_MAIN, vk.output->framebuffer, vk.config.output_size);
      vk.output_begun = true;
   }
   vk.main_begun = true;
   if (vk.bottom_pending)
   {
      vk.bottom_pending = false;
      vk_tile(0, &vk.bottom);
   }
}

/* --- objects --- */

static bool vk_render_pass_make(int kind, VkRenderPass *out)
{
   VkAttachmentDescription att[4];
   VkAttachmentReference colour[3], depth;
   VkSubpassDescription sub;
   VkSubpassDependency dep[2];
   VkRenderPassCreateInfo info;
   unsigned i;

   for (i = 0; i < 4; i++)
   {
      att[i].flags          = 0;
      att[i].format         = COLOUR_FORMAT;
      att[i].samples        = VK_SAMPLE_COUNT_1_BIT;
      att[i].loadOp         = (kind == PASS_SCENE_FIRST || kind == PASS_MAIN) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
      att[i].storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
      att[i].stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      att[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
      att[i].initialLayout  = kind == PASS_MAIN ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      att[i].finalLayout    = kind == PASS_MAIN ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
   }
   for (i = 0; i < 3; i++)
   {
      colour[i].attachment = VK_ATTACHMENT_UNUSED;
      colour[i].layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
   }
   depth.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
   switch (kind)
   {
      case PASS_MAIN:
         colour[0].attachment = 0;
         info.attachmentCount = 1;
         depth.attachment     = VK_ATTACHMENT_UNUSED;
         break;
      case PASS_TRANS1:
      case PASS_TRANS2:
         /* the layer's own output location, the others go nowhere */
         colour[kind - PASS_TRANS1 + 1].attachment = 0;
         info.attachmentCount = 2;
         depth.attachment     = 1;
         break;
      default:
         for (i = 0; i < 3; i++)
            colour[i].attachment = i;
         info.attachmentCount = 4;
         depth.attachment     = 3;
         break;
   }
   if (kind != PASS_MAIN)
   {
      VkAttachmentDescription *d = &att[depth.attachment];

      d->format         = vk.depth_format;
      d->loadOp         = kind <= PASS_SCENE ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
      d->stencilLoadOp  = d->loadOp;
      d->stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
      d->initialLayout  = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
      d->finalLayout    = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
   }
   sub.flags                   = 0;
   sub.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
   sub.inputAttachmentCount    = 0;
   sub.pInputAttachments       = NULL;
   sub.colorAttachmentCount    = kind == PASS_MAIN ? 1 : 3;
   sub.pColorAttachments       = colour;
   sub.pResolveAttachments     = NULL;
   sub.pDepthStencilAttachment = kind == PASS_MAIN ? NULL : &depth;
   sub.preserveAttachmentCount = 0;
   sub.pPreserveAttachments    = NULL;

   /* A picture is read where it is composited, resolved or shown; the scene's
    * passes follow one another on the same attachments. */
   dep[0].srcSubpass      = VK_SUBPASS_EXTERNAL;
   dep[0].dstSubpass      = 0;
   dep[0].srcStageMask    = kind == PASS_MAIN
      ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
      : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | DEPTH_STAGES;
   dep[0].dstStageMask    = kind == PASS_MAIN ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
      : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | DEPTH_STAGES;
   dep[0].srcAccessMask   = kind == PASS_MAIN ? 0
      : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
   dep[0].dstAccessMask   = kind == PASS_MAIN ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
      : VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | DEPTH_ACCESS;
   dep[0].dependencyFlags = 0;
   dep[1].srcSubpass      = 0;
   dep[1].dstSubpass      = VK_SUBPASS_EXTERNAL;
   dep[1].srcStageMask    = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
   dep[1].dstStageMask    = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
   dep[1].srcAccessMask   = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
   dep[1].dstAccessMask   = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
   dep[1].dependencyFlags = 0;

   info.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
   info.pNext           = NULL;
   info.flags           = 0;
   info.pAttachments    = att;
   info.subpassCount    = 1;
   info.pSubpasses      = &sub;
   info.dependencyCount = kind == PASS_MAIN ? 2 : 1;
   info.pDependencies   = dep;
   return vk.f.CreateRenderPass(vk.device, &info, NULL, out) == VK_SUCCESS;
}

static bool vk_framebuffer_make(int pass, const VkImageView *views, unsigned count, uint32_t size, VkFramebuffer *out)
{
   VkFramebufferCreateInfo info;

   info.sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
   info.pNext           = NULL;
   info.flags           = 0;
   info.renderPass      = vk.passes[pass];
   info.attachmentCount = count;
   info.pAttachments    = views;
   info.width           = RHI_X(size);
   info.height          = RHI_Y(size);
   info.layers          = 1;
   return vk.f.CreateFramebuffer(vk.device, &info, NULL, out) == VK_SUCCESS;
}

static bool vk_module_make(const uint32_t *code, size_t size, VkShaderModule *out)
{
   VkShaderModuleCreateInfo info;

   info.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
   info.pNext    = NULL;
   info.flags    = 0;
   info.codeSize = size;
   info.pCode    = code;
   return vk.f.CreateShaderModule(vk.device, &info, NULL, out) == VK_SUCCESS;
}

static void vk_attribute(VkVertexInputAttributeDescription *a, uint32_t location, VkFormat format, size_t offset)
{
   a->location = location;
   a->binding  = 0;
   a->format   = format;
   a->offset   = (uint32_t)offset;
}

static bool vk_pipeline_make(const vk_state_t *s, VkPipeline *out)
{
   static const VkDynamicState dynamics[3] =
   {
      VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_STENCIL_REFERENCE
   };
   VkGraphicsPipelineCreateInfo info;
   VkPipelineShaderStageCreateInfo stages[2];
   VkVertexInputBindingDescription binding;
   VkVertexInputAttributeDescription attr[7];
   VkPipelineVertexInputStateCreateInfo input;
   VkPipelineInputAssemblyStateCreateInfo assembly;
   VkPipelineViewportStateCreateInfo viewport;
   VkPipelineRasterizationStateCreateInfo raster;
   VkPipelineMultisampleStateCreateInfo multisample;
   VkPipelineDepthStencilStateCreateInfo ds;
   VkPipelineColorBlendAttachmentState blend[3];
   VkPipelineColorBlendStateCreateInfo blending;
   VkPipelineDynamicStateCreateInfo dynamic;
   VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
   unsigned i;
   bool ok;

   if (!vk_module_make(s->vs, s->vs_size, &vs) || !vk_module_make(s->fs, s->fs_size, &fs))
   {
      if (vs)
         vk.f.DestroyShaderModule(vk.device, vs, NULL);
      return false;
   }
   for (i = 0; i < 2; i++)
   {
      stages[i].sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      stages[i].pNext               = NULL;
      stages[i].flags               = 0;
      stages[i].stage               = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
      stages[i].module              = i ? fs : vs;
      stages[i].pName               = "main";
      stages[i].pSpecializationInfo = NULL;
   }

   binding.binding   = 0;
   binding.stride    = s->vertices == 1 ? sizeof(rhi_vertex_t) : sizeof(rhi_ui_vertex_t);
   binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
   if (s->vertices == 1)
   {
      vk_attribute(&attr[0], 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(rhi_vertex_t, position));
      vk_attribute(&attr[1], 1, VK_FORMAT_R32G32B32_SFLOAT, offsetof(rhi_vertex_t, normal));
      vk_attribute(&attr[2], 2, VK_FORMAT_R32G32_SFLOAT, offsetof(rhi_vertex_t, tex_coord));
      vk_attribute(&attr[3], 3, VK_FORMAT_R32_SFLOAT, offsetof(rhi_vertex_t, fixed_shade));
      vk_attribute(&attr[4], 4, VK_FORMAT_R32G32B32_SFLOAT, offsetof(rhi_vertex_t, face_normal));
      vk_attribute(&attr[5], 5, VK_FORMAT_R8G8B8A8_UNORM, offsetof(rhi_vertex_t, colour));
      vk_attribute(&attr[6], 6, VK_FORMAT_R32_SFLOAT, offsetof(rhi_vertex_t, texture_np));
   }
   else
   {
      vk_attribute(&attr[0], 0, VK_FORMAT_R32G32_SFLOAT, offsetof(rhi_ui_vertex_t, x));
      vk_attribute(&attr[1], 1, VK_FORMAT_R32G32_SFLOAT, offsetof(rhi_ui_vertex_t, u));
      vk_attribute(&attr[2], 2, VK_FORMAT_R8G8B8A8_UNORM, offsetof(rhi_ui_vertex_t, colour));
   }
   input.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
   input.pNext                           = NULL;
   input.flags                           = 0;
   input.vertexBindingDescriptionCount   = s->vertices ? 1 : 0;
   input.pVertexBindingDescriptions      = &binding;
   input.vertexAttributeDescriptionCount = s->vertices == 1 ? 7 : s->vertices ? 3 : 0;
   input.pVertexAttributeDescriptions    = attr;

   assembly.sType                  = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
   assembly.pNext                  = NULL;
   assembly.flags                  = 0;
   assembly.topology               = s->strip ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
   assembly.primitiveRestartEnable = VK_FALSE;

   viewport.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
   viewport.pNext         = NULL;
   viewport.flags         = 0;
   viewport.viewportCount = 1;
   viewport.pViewports    = NULL;
   viewport.scissorCount  = 1;
   viewport.pScissors     = NULL;

   raster.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
   raster.pNext                   = NULL;
   raster.flags                   = 0;
   raster.depthClampEnable        = VK_FALSE;
   raster.rasterizerDiscardEnable = VK_FALSE;
   raster.polygonMode             = VK_POLYGON_MODE_FILL;
   raster.cullMode                = VK_CULL_MODE_NONE;
   raster.frontFace               = VK_FRONT_FACE_COUNTER_CLOCKWISE;
   raster.depthBiasEnable         = VK_FALSE;
   raster.depthBiasConstantFactor = 0.0f;
   raster.depthBiasClamp          = 0.0f;
   raster.depthBiasSlopeFactor    = 0.0f;
   raster.lineWidth               = 1.0f;

   multisample.sType                 = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
   multisample.pNext                 = NULL;
   multisample.flags                 = 0;
   multisample.rasterizationSamples  = VK_SAMPLE_COUNT_1_BIT;
   multisample.sampleShadingEnable   = VK_FALSE;
   multisample.minSampleShading      = 0.0f;
   multisample.pSampleMask           = NULL;
   multisample.alphaToCoverageEnable = VK_FALSE;
   multisample.alphaToOneEnable      = VK_FALSE;

   /* The top stencil bit is the line of sight's: whether the polygon drawn
    * last is to be ignored. The others count the decals on a pixel: only the
    * first one is drawn. */
   ds.sType                 = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
   ds.pNext                 = NULL;
   ds.flags                 = 0;
   ds.depthTestEnable       = s->depth_test;
   ds.depthWriteEnable      = s->depth_test;
   ds.depthCompareOp        = s->depth;
   ds.depthBoundsTestEnable = VK_FALSE;
   ds.stencilTestEnable     = s->depth_test;
   ds.front.failOp          = VK_STENCIL_OP_KEEP;
   ds.front.passOp          = s->layered ? VK_STENCIL_OP_INCREMENT_AND_CLAMP : VK_STENCIL_OP_REPLACE;
   ds.front.depthFailOp     = VK_STENCIL_OP_KEEP;
   ds.front.compareOp       = s->layered ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_ALWAYS;
   ds.front.compareMask     = s->layered ? 0x7F : 0x80;
   ds.front.writeMask       = s->layered ? 0x7F : 0x80;
   ds.front.reference       = 0;
   ds.back                  = ds.front;
   ds.minDepthBounds        = 0.0f;
   ds.maxDepthBounds        = 1.0f;

   for (i = 0; i < 3; i++)
   {
      blend[i].blendEnable         = s->blend;
      blend[i].srcColorBlendFactor = s->src;
      blend[i].dstColorBlendFactor = s->dst;
      blend[i].colorBlendOp        = VK_BLEND_OP_ADD;
      blend[i].srcAlphaBlendFactor = s->src;
      blend[i].dstAlphaBlendFactor = s->dst;
      blend[i].alphaBlendOp        = VK_BLEND_OP_ADD;
      blend[i].colorWriteMask      = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
   }
   blending.sType             = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
   blending.pNext             = NULL;
   blending.flags             = 0;
   blending.logicOpEnable     = VK_FALSE;
   blending.logicOp           = VK_LOGIC_OP_COPY;
   blending.attachmentCount   = s->pass == PASS_MAIN ? 1 : 3;
   blending.pAttachments      = blend;
   blending.blendConstants[0] = 0.0f;
   blending.blendConstants[1] = 0.0f;
   blending.blendConstants[2] = 0.0f;
   blending.blendConstants[3] = 0.0f;

   dynamic.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
   dynamic.pNext             = NULL;
   dynamic.flags             = 0;
   dynamic.dynamicStateCount = s->depth_test ? 3 : 2;
   dynamic.pDynamicStates    = dynamics;

   info.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
   info.pNext               = NULL;
   info.flags               = 0;
   info.stageCount          = 2;
   info.pStages             = stages;
   info.pVertexInputState   = &input;
   info.pInputAssemblyState = &assembly;
   info.pTessellationState  = NULL;
   info.pViewportState      = &viewport;
   info.pRasterizationState = &raster;
   info.pMultisampleState   = &multisample;
   info.pDepthStencilState  = &ds;
   info.pColorBlendState    = &blending;
   info.pDynamicState       = &dynamic;
   info.layout              = s->layout;
   info.renderPass          = vk.passes[s->pass];
   info.subpass             = 0;
   info.basePipelineHandle  = VK_NULL_HANDLE;
   info.basePipelineIndex   = -1;
   ok = vk.f.CreateGraphicsPipelines(vk.device, vk.cache, 1, &info, NULL, out) == VK_SUCCESS;
   vk.f.DestroyShaderModule(vk.device, vs, NULL);
   vk.f.DestroyShaderModule(vk.device, fs, NULL);
   return ok;
}

#define STATE_SHADERS(s, v, p) \
   (s).vs = v; (s).vs_size = sizeof(v); (s).fs = p; (s).fs_size = sizeof(p)

/* Everything but the tile layers' filter, which is the configuration's */
static bool vk_pipelines_make(void)
{
   vk_state_t s;
   unsigned i;

   s.layout     = vk.scene_layout;
   s.src        = VK_BLEND_FACTOR_ONE;
   s.dst        = VK_BLEND_FACTOR_ZERO;
   s.strip      = false;
   s.depth_test = true;
   s.blend      = false;
   for (i = 0; i < (vk.quads ? 12u : 6u); i++)
   {
      s.pass     = (i % 6) < 2 ? PASS_SCENE : (i % 6) < 4 ? PASS_TRANS1 : PASS_TRANS2;
      s.depth    = (i % 6) < 2 ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_GREATER;
      s.layered  = (i & 1) != 0;
      s.vertices = i < 6 ? 1 : 0;
      if (i < 6)
      {
         STATE_SHADERS(s, spv_scene_vert, spv_scene_frag);
      }
      else
      {
         STATE_SHADERS(s, spv_quad_vert, spv_quad_frag);
      }
      if (!vk_pipeline_make(&s, &vk.pipelines[PIPE_SCENE + i]))
         return false;
   }
   STATE_SHADERS(s, spv_post_vert, spv_fog_frag);
   s.layout     = vk.post_layout;
   s.pass       = PASS_SCENE;
   s.depth      = VK_COMPARE_OP_ALWAYS;
   s.vertices   = 0;
   s.strip      = true;
   s.depth_test = false;
   s.layered    = false;
   if (!vk_pipeline_make(&s, &vk.pipelines[PIPE_FOG]))
      return false;
   STATE_SHADERS(s, spv_post_vert, spv_resolve_frag);
   s.pass = PASS_MAIN;
   if (!vk_pipeline_make(&s, &vk.pipelines[PIPE_RESOLVE]))
      return false;
   STATE_SHADERS(s, spv_post_vert, spv_composite_frag);
   s.blend = true;
   s.dst   = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
   if (!vk_pipeline_make(&s, &vk.pipelines[PIPE_COMPOSITE]))
      return false;
   STATE_SHADERS(s, spv_ui_vert, spv_ui_frag);
   s.src      = VK_BLEND_FACTOR_SRC_ALPHA;
   s.vertices = 2;
   s.strip    = false;
   if (!vk_pipeline_make(&s, &vk.pipelines[PIPE_UI_BLEND]))
      return false;
   s.blend = false;
   return vk_pipeline_make(&s, &vk.pipelines[PIPE_UI]);
}

static bool vk_tile_pipeline_make(void)
{
   vk_state_t s;

   if (vk.pipelines[PIPE_TILE])
      vk.f.DestroyPipeline(vk.device, vk.pipelines[PIPE_TILE], NULL);
   vk.pipelines[PIPE_TILE] = VK_NULL_HANDLE;
   if (vk.config.tile_filter == 1)
   {
      STATE_SHADERS(s, spv_post_vert, spv_tile_biquintic_frag);
   }
   else if (vk.config.tile_filter == 3)
   {
      STATE_SHADERS(s, spv_post_vert, spv_tile_bicubic_frag);
   }
   else
   {
      STATE_SHADERS(s, spv_post_vert, spv_tile_frag);
   }
   s.layout     = vk.post_layout;
   s.pass       = PASS_MAIN;
   s.depth      = VK_COMPARE_OP_ALWAYS;
   s.src        = VK_BLEND_FACTOR_SRC_ALPHA;
   s.dst        = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
   s.vertices   = 0;
   s.strip      = true;
   s.depth_test = false;
   s.layered    = false;
   s.blend      = true;
   return vk_pipeline_make(&s, &vk.pipelines[PIPE_TILE]);
}

static bool vk_set_layout_make(bool scene, VkDescriptorSetLayout *out)
{
   VkDescriptorSetLayoutBinding binding[3];
   VkDescriptorSetLayoutCreateInfo info;
   unsigned i;

   for (i = 0; i < 3; i++)
   {
      binding[i].binding            = scene ? i : i + 1;
      binding[i].descriptorType     = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      binding[i].descriptorCount    = 1;
      binding[i].stageFlags         = VK_SHADER_STAGE_FRAGMENT_BIT;
      binding[i].pImmutableSamplers = NULL;
   }
   if (scene)
   {
      binding[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
      binding[0].stageFlags     = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
      binding[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      binding[2].stageFlags     = VK_SHADER_STAGE_VERTEX_BIT;
   }
   info.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
   info.pNext        = NULL;
   info.flags        = 0;
   info.bindingCount = scene && !vk.quads ? 2 : 3;
   info.pBindings    = binding;
   return vk.f.CreateDescriptorSetLayout(vk.device, &info, NULL, out) == VK_SUCCESS;
}

static bool vk_layout_make(VkDescriptorSetLayout set, VkPipelineLayout *out)
{
   VkPushConstantRange range;
   VkPipelineLayoutCreateInfo info;

   range.stageFlags            = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
   range.offset                = 0;
   range.size                  = sizeof(rhi_draw_t);     /* as large as rhi_post_t */
   info.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
   info.pNext                  = NULL;
   info.flags                  = 0;
   info.setLayoutCount         = 1;
   info.pSetLayouts            = &set;
   info.pushConstantRangeCount = 1;
   info.pPushConstantRanges    = &range;
   return vk.f.CreatePipelineLayout(vk.device, &info, NULL, out) == VK_SUCCESS;
}

static bool vk_sampler_make(VkFilter filter, VkSampler *out)
{
   VkSamplerCreateInfo info;

   info.sType                   = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
   info.pNext                   = NULL;
   info.flags                   = 0;
   info.magFilter               = filter;
   info.minFilter               = filter;
   info.mipmapMode              = VK_SAMPLER_MIPMAP_MODE_NEAREST;
   info.addressModeU            = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
   info.addressModeV            = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
   info.addressModeW            = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
   info.mipLodBias              = 0.0f;
   info.anisotropyEnable        = VK_FALSE;
   info.maxAnisotropy           = 1.0f;
   info.compareEnable           = VK_FALSE;
   info.compareOp               = VK_COMPARE_OP_ALWAYS;
   info.minLod                  = 0.0f;
   info.maxLod                  = (float)RHI_BANK_LEVELS;
   info.borderColor             = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
   info.unnormalizedCoordinates = VK_FALSE;
   return vk.f.CreateSampler(vk.device, &info, NULL, out) == VK_SUCCESS;
}

/* Points a binding of a post set at an image. The GPU must be idle. */
static void vk_set_write(unsigned set, unsigned binding, VkImageView view, VkSampler sampler)
{
   VkDescriptorImageInfo image;
   VkWriteDescriptorSet write;

   image.sampler          = sampler;
   image.imageView        = view;
   image.imageLayout      = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
   write.sType            = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
   write.pNext            = NULL;
   write.dstSet           = vk.sets[set];
   write.dstBinding       = binding;
   write.dstArrayElement  = 0;
   write.descriptorCount  = 1;
   write.descriptorType   = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
   write.pImageInfo       = &image;
   write.pBufferInfo      = NULL;
   write.pTexelBufferView = NULL;
   vk.f.UpdateDescriptorSets(vk.device, 1, &write, 0, NULL);
}

/* --- uploads --- */

static bool vk_copy_to_image(VkImage image, unsigned layer, unsigned level, const rhi_rect_t *rect,
      const void *texels, size_t pitch, unsigned texel_size)
{
   VkBufferImageCopy region;
   VkBuffer buffer;
   const uint8_t *src = (const uint8_t *)texels;
   size_t row         = (size_t)rect->width * texel_size;
   uint8_t *dst       = (uint8_t *)vk_staging_take((uint32_t)(row * rect->height), &buffer, &region.bufferOffset);
   int y;

   if (!dst)
      return false;
   if (row == pitch)
      memcpy(dst, src, row * rect->height);
   else
   {
      for (y = 0; y < rect->height; y++, dst += row, src += pitch)
         memcpy(dst, src, row);
   }
   region.bufferRowLength                 = 0;
   region.bufferImageHeight               = 0;
   region.imageSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
   region.imageSubresource.mipLevel       = level;
   region.imageSubresource.baseArrayLayer = layer;
   region.imageSubresource.layerCount     = 1;
   region.imageOffset.x                   = rect->x;
   region.imageOffset.y                   = rect->y;
   region.imageOffset.z                   = 0;
   region.imageExtent.width               = (uint32_t)rect->width;
   region.imageExtent.height              = (uint32_t)rect->height;
   region.imageExtent.depth               = 1;
   vk.f.CmdCopyBufferToImage(vk.frame->cmd, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
   return true;
}

static void vulkan_bank_upload(unsigned page, unsigned level, unsigned x, unsigned y,
      unsigned width, unsigned height, const uint16_t *texels)
{
   rhi_rect_t rect, key;
   unsigned i;

   if (!vk_record())
      return;
   vk_pass_end();
   rect.x      = (int)x;
   rect.y      = (int)y;
   rect.width  = (int)width;
   rect.height = (int)height;
   key         = rect;
   key.y      += (int)((page * RHI_BANK_LEVELS + level) * RHI_BANK_HEIGHT);
   if (!vk.copy_count)
      vk_texture_barrier(vk.bank.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true);
   else
   {
      /* copies are not ordered among themselves: one over another waits for it */
      for (i = 0; i < vk.copy_count; i++)
      {
         const rhi_rect_t *c = &vk.copies[i];

         if (key.x < c->x + c->width && c->x < key.x + key.width
               && key.y < c->y + c->height && c->y < key.y + key.height)
            break;
      }
      if (i < vk.copy_count || vk.copy_count == MAX_COPIES)
      {
         vk_image_barrier(vk.bank.image, VK_IMAGE_ASPECT_COLOR_BIT,
               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
               VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
               VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
         vk.copy_count = 0;
      }
   }
   vk.copies[vk.copy_count++] = key;
   vk_copy_to_image(vk.bank.image, page, level, &rect, texels, RHI_BANK_WIDTH * 2, 2);
}

static bool vulkan_tile_upload(unsigned layer, const uint32_t *texels)
{
   rhi_rect_t rect;
   bool done;

   if (!vk_record())
      return false;
   vk_pass_end();
   rect.x      = 0;
   rect.y      = 0;
   rect.width  = RHI_TILE_WIDTH;
   rect.height = RHI_TILE_HEIGHT;
   vk_texture_barrier(vk.tiles[layer].image, VK_IMAGE_LAYOUT_UNDEFINED, true);
   done = vk_copy_to_image(vk.tiles[layer].image, 0, 0, &rect, texels, RHI_TILE_PITCH * 4, 4);
   vk_texture_barrier(vk.tiles[layer].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, false);
   return done;
}

static void vulkan_ui_texture(unsigned slot, unsigned width, unsigned height, const uint32_t *texels)
{
   vk_image_t image;
   rhi_rect_t rect;

   if (!width || !height || width > 0x7FFF || height > 0x7FFF || !vk_record())
      return;
   if (!vk_image_make(&image, COLOUR_FORMAT, RHI_PACK(width, height), 1, 1, 0,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT))
   {
      vk_image_free(&image);
      return;
   }
   /* these come while the renderer is set up */
   vk_idle();
   vk_image_free(&vk.ui[slot]);
   vk.ui[slot] = image;
   vk_set_write(SET_UI + slot, 1, image.view, vk.linear);
   vk_pass_end();
   rect.x      = 0;
   rect.y      = 0;
   rect.width  = (int)width;
   rect.height = (int)height;
   vk_texture_barrier(image.image, VK_IMAGE_LAYOUT_UNDEFINED, true);
   vk_copy_to_image(image.image, 0, 0, &rect, texels, (size_t)width * 4, 4);
   vk_texture_barrier(image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, false);
}

static void vulkan_rom_upload(unsigned first, unsigned count, const void *vertices)
{
   VkBufferCopy region;
   VkBuffer buffer;
   uint32_t size = count * (uint32_t)sizeof(rhi_vertex_t);
   void *dst;

   if (!vk_record() || !(dst = vk_staging_take(size, &buffer, &region.srcOffset)))
      return;
   memcpy(dst, vertices, size);
   vk_pass_end();
   region.dstOffset = (VkDeviceSize)first * sizeof(rhi_vertex_t);
   region.size      = size;
   if (!first && !vk.rom_writing)
   {
      /* started over: frames under way may still read these */
      vk.f.CmdPipelineBarrier(vk.frame->cmd, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, NULL, 0, NULL, 0, NULL);
   }
   vk.f.CmdCopyBuffer(vk.frame->cmd, buffer, vk.rom.buffer, 1, &region);
   vk.rom_writing = true;
}

static void *vulkan_ram_map(void)
{
   return vk_record() ? vk.frame->vertices.mapped : NULL;
}

static void vulkan_ram_unmap(unsigned count)
{
   (void)count;                 /* coherent memory */
}

/* --- the frame --- */

static bool vk_output_make(vk_output_t *o)
{
   VkImageSubresourceRange range;

   if (o->size == vk.config.output_size)
      return true;
   /* what was handed over before may still be shown or drawn into */
   vk_idle();
   if (o->framebuffer)
      vk.f.DestroyFramebuffer(vk.device, o->framebuffer, NULL);
   o->framebuffer = VK_NULL_HANDLE;
   o->size        = 0;
   vk_image_free(&o->image);
   if (!vk_image_make(&o->image, COLOUR_FORMAT, vk.config.output_size, 1, 1, VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT)
         || !vk_framebuffer_make(PASS_MAIN, &o->image.view, 1, vk.config.output_size, &o->framebuffer))
      return false;
   range.aspectMask                       = VK_IMAGE_ASPECT_COLOR_BIT;
   range.baseMipLevel                     = 0;
   range.levelCount                       = 1;
   range.baseArrayLayer                   = 0;
   range.layerCount                       = 1;
   o->handoff.image_view                  = o->image.view;
   o->handoff.image_layout                = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
   o->handoff.create_info.sType           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
   o->handoff.create_info.pNext           = NULL;
   o->handoff.create_info.flags           = 0;
   o->handoff.create_info.image           = o->image.image;
   o->handoff.create_info.viewType        = VK_IMAGE_VIEW_TYPE_2D;
   o->handoff.create_info.format          = COLOUR_FORMAT;
   o->handoff.create_info.components.r    = VK_COMPONENT_SWIZZLE_R;
   o->handoff.create_info.components.g    = VK_COMPONENT_SWIZZLE_G;
   o->handoff.create_info.components.b    = VK_COMPONENT_SWIZZLE_B;
   o->handoff.create_info.components.a    = VK_COMPONENT_SWIZZLE_A;
   o->handoff.create_info.subresourceRange = range;
   o->size                                = vk.config.output_size;
   return true;
}

static bool vulkan_frame_begin(void)
{
   uint32_t index;

   /* the frontend is done with what this index was handed */
   vk.iface->wait_sync_index(vk.iface->handle);
   index = vk.iface->get_sync_index(vk.iface->handle);
   if (index >= MAX_FRAMES || !vk_output_make(&vk.outputs[index]) || !vk_record())
      return false;
   vk.output         = &vk.outputs[index];
   vk.bottom_pending = false;
   vk.main_begun     = false;
   vk.output_begun   = false;
   vk.clear[0]       = 0.0f;
   vk.clear[1]       = 0.0f;
   vk.clear[2]       = 0.0f;
   vk.clear[3]       = 0.0f;
   return true;
}

static void vk_submit(void)
{
   VkSubmitInfo submit;

   submit.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
   submit.pNext                = NULL;
   submit.waitSemaphoreCount   = 0;
   submit.pWaitSemaphores      = NULL;
   submit.pWaitDstStageMask    = NULL;
   submit.commandBufferCount   = 1;
   submit.pCommandBuffers      = &vk.frame->cmd;
   submit.signalSemaphoreCount = 0;
   submit.pSignalSemaphores    = NULL;
   vk.f.EndCommandBuffer(vk.frame->cmd);
   vk.iface->lock_queue(vk.iface->handle);
   vk.frame->pending = vk.f.QueueSubmit(vk.iface->queue, 1, &submit, vk.frame->fence) == VK_SUCCESS;
   vk.iface->unlock_queue(vk.iface->handle);
   vk.frame->serial = ++vk.serial;
   vk.frame         = NULL;
}

static void vulkan_frame_end(void)
{
   if (!vk.output || !vk.frame)
      return;
   if (!vk.main_begun && !vk.config.resolve)
      vk_main_open();
   if (!vk.output_begun)
   {
      vk.clear[0] = vk.clear[1] = vk.clear[2] = vk.clear[3] = 0.0f;
      vk_pass_begin(PASS_MAIN, vk.output->framebuffer, vk.config.output_size);
   }
   vk_pass_end();
   vk_uploads_end();
   vk_submit();
   vk.iface->set_image(vk.iface->handle, &vk.output->handoff, 0, NULL, VK_QUEUE_FAMILY_IGNORED);
   vk.output = NULL;
}

static void vulkan_main_clear(const float *colour)
{
   VkClearAttachment att;
   VkClearRect area;

   if (!vk.output || !vk_record())
      return;
   if (!vk.main_begun)
   {
      vk.bottom_pending = false;
      memcpy(vk.clear, colour, sizeof(vk.clear));
      vk_main_open();
      return;
   }
   att.aspectMask          = VK_IMAGE_ASPECT_COLOR_BIT;
   att.colorAttachment     = 0;
   memcpy(att.clearValue.color.float32, colour, 4 * sizeof(float));
   area.rect.offset.x      = 0;
   area.rect.offset.y      = 0;
   area.rect.extent.width  = RHI_X(vk.config.main_size);
   area.rect.extent.height = RHI_Y(vk.config.main_size);
   area.baseArrayLayer     = 0;
   area.layerCount         = 1;
   vk.f.CmdClearAttachments(vk.frame->cmd, 1, &att, 1, &area);
}

static void vulkan_tile_draw(unsigned layer, const rhi_rect_t *viewport)
{
   if (!vk.output || !vk_record())
      return;
   if (layer == 0 && !vk.main_begun)
   {
      vk.bottom         = *viewport;
      vk.bottom_pending = true;
      return;
   }
   vk_main_open();
   vk_tile(layer, viewport);
}

static void vk_scene_open(void)
{
   if (vk.open_pass == PASS_SCENE)
      return;
   vk_pass_begin(vk.scene_begun ? PASS_SCENE : PASS_SCENE_FIRST, vk.scene_framebuffer, vk.config.main_size);
   vk.open_pass   = PASS_SCENE;
   vk.scene_begun = true;
   vk.depth_clean = true;
}

static void vulkan_scene_begin(void)
{
   unsigned i;

   if (!vk_record())
      return;
   vk_pass_end();
   vk_uploads_end();
   /* nothing of the frame before is kept */
   for (i = 0; i < 3; i++)
      vk_image_barrier(vk.colour[i].image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
   vk_depth_barrier(vk.depth[0].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
   vk.scene_begun = false;
   vk_scene_open();
}

static void vulkan_scene_fog(const rhi_post_t *fog, const rhi_rect_t *viewport)
{
   if (!vk.frame || viewport->width <= 0 || viewport->height <= 0)
      return;
   vk_scene_open();
   vk_viewport(viewport);
   vk_post(PIPE_FOG, SET_COUNT, fog);
}

static void vulkan_scene_pass(enum rhi_pass pass, bool both)
{
   if (!vk.frame)
      return;
   vk.opaque = pass == RHI_PASS_COLOUR;
   switch (pass)
   {
      case RHI_PASS_COLOUR:
         vk.scene_depth = 0;
         if (vk.open_pass == PASS_SCENE && !vk.depth_clean)
         {
            VkClearAttachment att;
            VkClearRect area;

            att.aspectMask                      = DEPTH_ASPECTS;
            att.colorAttachment                 = 0;
            att.clearValue.depthStencil.depth   = 0.0f;
            att.clearValue.depthStencil.stencil = 0;
            area.rect.offset.x                  = 0;
            area.rect.offset.y                  = 0;
            area.rect.extent.width              = RHI_X(vk.config.main_size);
            area.rect.extent.height             = RHI_Y(vk.config.main_size);
            area.baseArrayLayer                 = 0;
            area.layerCount                     = 1;
            vk.f.CmdClearAttachments(vk.frame->cmd, 1, &att, 1, &area);
         }
         vk_scene_open();
         vk.depth_clean = false;
         break;
      case RHI_PASS_TRANS1:
      {
         VkImageCopy region;

         vk.scene_depth = 0;
         if (!both)
         {
            vk_pass_begin(PASS_TRANS1, vk.trans_framebuffer[0], vk.config.main_size);
            break;
         }
         /* trans2 starts from what the opaque polygons left as well */
         vk_pass_end();
         vk_depth_barrier(vk.depth[0].image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
         vk_depth_barrier(vk.depth[1].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
         region.srcSubresource.aspectMask     = DEPTH_ASPECTS;
         region.srcSubresource.mipLevel       = 0;
         region.srcSubresource.baseArrayLayer = 0;
         region.srcSubresource.layerCount     = 1;
         region.srcOffset.x                   = 0;
         region.srcOffset.y                   = 0;
         region.srcOffset.z                   = 0;
         region.dstSubresource                = region.srcSubresource;
         region.dstOffset                     = region.srcOffset;
         region.extent.width                  = RHI_X(vk.config.main_size);
         region.extent.height                 = RHI_Y(vk.config.main_size);
         region.extent.depth                  = 1;
         vk.f.CmdCopyImage(vk.frame->cmd, vk.depth[0].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
               vk.depth[1].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
         vk_depth_barrier(vk.depth[0].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
         vk_depth_barrier(vk.depth[1].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
         vk_pass_begin(PASS_TRANS1, vk.trans_framebuffer[0], vk.config.main_size);
         break;
      }
      default:
         vk_pass_begin(PASS_TRANS2, vk.trans_framebuffer[both ? 1 : 2], vk.config.main_size);
         vk.scene_depth = both;
         break;
   }
   vk.stencil_reference = ~0u;
}

static void vulkan_scene_view(const rhi_view_t *view, const rhi_rect_t *viewport)
{
   rhi_view_t *dst;
   uint32_t offset;

   if (!vk.frame || vk.open_pass < 0)
      return;
   if (vk.view_count == MAX_VIEWS)
      vk.view_count--;          /* far beyond what the culling memory can hold */
   offset         = vk.view_count++ * VIEW_STRIDE;
   vk.view_offset = offset;
   vk.bound_set   = vk.config.quads ? VK_NULL_HANDLE : vk.frame->scene_set[0];
   dst    = (rhi_view_t *)(vk.frame->views.mapped + offset);
   memcpy(dst, view, sizeof(*view));
   dst->misc[1] = vk.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT ? 0.0f : 1.0f;
   dst->misc[2] = 1.0f;
   dst->misc[3] = vk.opaque ? 1.0f : 0.0f;
   if (vk.bound_set)
      vk.f.CmdBindDescriptorSets(vk.frame->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk.scene_layout, 0, 1,
            &vk.bound_set, 1, &offset);
   if (viewport->width > 0 && viewport->height > 0)
      vk_viewport(viewport);
}

static void vulkan_scene_draw(const rhi_draw_t *draw, unsigned first, unsigned count)
{
   VkBuffer vertices  = vk.rom.buffer;
   unsigned layer     = vk.open_pass == PASS_TRANS1 ? 1 : vk.open_pass == PASS_TRANS2 ? 2 : 0;
   uint32_t last      = layer;  /* rhi_draw_t.bits[3] */
   uint32_t reference = (draw->bits[0] & (RHI_BIT_NO_LOS | RHI_BIT_LAYERED)) == RHI_BIT_NO_LOS ? 0x80 : 0;

   if (!vk.frame || vk.open_pass < 0 || !count)
      return;
   vk_bind((vk.config.quads ? PIPE_QUAD : PIPE_SCENE) + layer * 2 + ((draw->bits[0] & RHI_BIT_LAYERED) ? 1 : 0));
   if (reference != vk.stencil_reference)
   {
      vk.f.CmdSetStencilReference(vk.frame->cmd, VK_STENCIL_FRONT_AND_BACK, reference);
      vk.stencil_reference = reference;
   }
   if (vk.config.quads)
   {
      VkDescriptorSet set = vk.frame->scene_set[first >= RHI_ROM_VERTS ? 1 : 0];

      if (set != vk.bound_set)
      {
         vk.f.CmdBindDescriptorSets(vk.frame->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk.scene_layout, 0, 1,
               &set, 1, &vk.view_offset);
         vk.bound_set = set;
      }
      if (first >= RHI_ROM_VERTS)
         first -= RHI_ROM_VERTS;
      last |= (first / 4) << 2;
      first = 0;
      count = count / 4 * 6;
   }
   else if (first >= RHI_ROM_VERTS)
   {
      first   -= RHI_ROM_VERTS;
      vertices = vk.frame->vertices.buffer;
   }
   if (!vk.config.quads && vertices != vk.bound_vertices)
   {
      VkDeviceSize zero = 0;

      vk.f.CmdBindVertexBuffers(vk.frame->cmd, 0, 1, &vertices, &zero);
      vk.bound_vertices = vertices;
   }
   vk.f.CmdPushConstants(vk.frame->cmd, vk.scene_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
         0, offsetof(rhi_draw_t, bits) + 3 * sizeof(uint32_t), draw);
   vk.f.CmdPushConstants(vk.frame->cmd, vk.scene_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
         offsetof(rhi_draw_t, bits) + 3 * sizeof(uint32_t), sizeof(uint32_t), &last);
   vk.f.CmdDraw(vk.frame->cmd, count, 1, first, 0);
}

static void vulkan_los_request(unsigned slot, uint32_t position)
{
   VkBufferImageCopy region[2];
   VkImage image = vk.depth[vk.scene_depth].image;
   VkMemoryBarrier b;

   if (!vk.frame)
      return;
   vk_pass_end();
   vk_depth_barrier(image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
   region[0].bufferOffset                    = slot * 8;
   region[0].bufferRowLength                 = 0;
   region[0].bufferImageHeight               = 0;
   region[0].imageSubresource.aspectMask     = VK_IMAGE_ASPECT_DEPTH_BIT;
   region[0].imageSubresource.mipLevel       = 0;
   region[0].imageSubresource.baseArrayLayer = 0;
   region[0].imageSubresource.layerCount     = 1;
   region[0].imageOffset.x                   = (int32_t)RHI_X(position);
   region[0].imageOffset.y                   = (int32_t)RHI_Y(position);
   region[0].imageOffset.z                   = 0;
   region[0].imageExtent.width               = 1;
   region[0].imageExtent.height              = 1;
   region[0].imageExtent.depth               = 1;
   region[1]                                 = region[0];
   region[1].bufferOffset                    = slot * 8 + 4;
   region[1].imageSubresource.aspectMask     = VK_IMAGE_ASPECT_STENCIL_BIT;
   vk.f.CmdCopyImageToBuffer(vk.frame->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, vk.frame->los.buffer, 2, region);
   b.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
   b.pNext         = NULL;
   b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
   b.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
   vk.f.CmdPipelineBarrier(vk.frame->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
         0, 1, &b, 0, NULL, 0, NULL);
   vk_depth_barrier(image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
   vk.los_frame[slot]   = vk.frame;
   vk.los_serial[slot]  = vk.serial + 1;
   vk.los_pending[slot] = true;
}

static bool vulkan_los_result(unsigned slot, float *depth, unsigned *stencil)
{
   vk_frame_t *f = vk.los_frame[slot];
   const uint8_t *data;

   if (!vk.los_pending[slot])
      return false;
   vk.los_pending[slot] = false;
   /* a frame that is being recorded again has been waited for already */
   if (f->serial == vk.los_serial[slot] && !vk_frame_wait(f))
      return false;
   data = f->los.mapped + slot * 8;
   if (vk.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT)
      memcpy(depth, data, sizeof(*depth));
   else
   {
      uint32_t bits;
      float d;

      memcpy(&bits, data, sizeof(bits));
      d      = (float)(bits & 0xFFFFFFu) / 16777215.0f;
      *depth = d > 0.0f ? rhi_depth_from_log(d) : 0.0f;
   }
   *stencil = data[4];
   return true;
}

static void vulkan_scene_end(void)
{
   rhi_post_t post;
   rhi_rect_t rect;
   unsigned i;

   if (!vk.frame || !vk.output)
      return;
   vk_pass_end();
   for (i = 0; i < 3; i++)
      vk_image_barrier(vk.colour[i].image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
   vk_main_open();
   rect.x      = 0;
   rect.y      = 0;
   rect.width  = (int)RHI_X(vk.config.main_size);
   rect.height = (int)RHI_Y(vk.config.main_size);
   vk_viewport(&rect);
   vk_post_init(&post);
   post.a[0] = (float)(rect.height - 1);
   vk_post(PIPE_COMPOSITE, SET_COMPOSITE, &post);
}

static void vulkan_resolve(const rhi_post_t *post)
{
   rhi_rect_t rect;

   if (!vk.frame || !vk.output || !vk.config.resolve)
      return;
   if (!vk.main_begun)
      vk_main_open();
   vk_pass_begin(PASS_MAIN, vk.output->framebuffer, vk.config.output_size);
   vk.output_begun = true;
   rect.x          = 0;
   rect.y          = 0;
   rect.width      = (int)RHI_X(vk.config.output_size);
   rect.height     = (int)RHI_Y(vk.config.output_size);
   vk_viewport(&rect);
   vk_post(PIPE_RESOLVE, SET_RESOLVE, post);
}

static void vulkan_ui_draw(const rhi_ui_t *ui)
{
   uint32_t vertex_size = ui->vertex_count * (uint32_t)sizeof(rhi_ui_vertex_t);
   uint32_t index_size  = ui->index_count * (uint32_t)sizeof(uint16_t);
   VkDeviceSize offset;
   VkRect2D scissor;
   rhi_post_t post;

   if (!vk.frame || !vk.output || !vk.ui[ui->texture].image
         || DYNAMIC_SIZE - vk.dynamic_used < vertex_size + index_size + 8)
      return;
   if (!vk.output_begun)
   {
      if (vk.config.resolve)
      {
         vk_pass_begin(PASS_MAIN, vk.output->framebuffer, vk.config.output_size);
         vk.output_begun = true;
      }
      else
         vk_main_open();
   }
   offset = vk.dynamic_used;
   memcpy(vk.frame->dynamic.mapped + offset, ui->vertices, vertex_size);
   vk.f.CmdBindVertexBuffers(vk.frame->cmd, 0, 1, &vk.frame->dynamic.buffer, &offset);
   vk.bound_vertices = VK_NULL_HANDLE;
   offset           += vertex_size;
   if (ui->index_count)
   {
      memcpy(vk.frame->dynamic.mapped + offset, ui->indices, index_size);
      vk.f.CmdBindIndexBuffer(vk.frame->cmd, vk.frame->dynamic.buffer, offset, VK_INDEX_TYPE_UINT16);
   }
   vk.dynamic_used = ((uint32_t)offset + index_size + 3u) & ~3u;

   vk_viewport(&ui->viewport);
   scissor.offset.x      = ui->scissor.x;
   scissor.offset.y      = ui->scissor.y;
   scissor.extent.width  = (uint32_t)ui->scissor.width;
   scissor.extent.height = (uint32_t)ui->scissor.height;
   vk.f.CmdSetScissor(vk.frame->cmd, 0, 1, &scissor);
   vk_bind(ui->blend ? PIPE_UI_BLEND : PIPE_UI);
   vk.f.CmdBindDescriptorSets(vk.frame->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk.post_layout, 0, 1,
         &vk.sets[SET_UI + ui->texture], 0, NULL);
   vk_post_init(&post);
   post.rect[0] = ui->scale[0] * 2.0f;
   post.rect[1] = ui->scale[1] * 2.0f;
   post.rect[2] = ui->offset[0] * 2.0f - 1.0f;
   post.rect[3] = ui->offset[1] * 2.0f - 1.0f;
   vk.f.CmdPushConstants(vk.frame->cmd, vk.post_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
         0, sizeof(post), &post);
   if (ui->index_count)
      vk.f.CmdDrawIndexed(vk.frame->cmd, ui->index_count, 1, 0, 0, 0);
   else
      vk.f.CmdDraw(vk.frame->cmd, ui->vertex_count, 1, 0, 0);
}

/* --- setting up --- */

static void vk_targets_free(void)
{
   unsigned i;

   if (vk.scene_framebuffer)
      vk.f.DestroyFramebuffer(vk.device, vk.scene_framebuffer, NULL);
   if (vk.main_framebuffer)
      vk.f.DestroyFramebuffer(vk.device, vk.main_framebuffer, NULL);
   vk.scene_framebuffer = VK_NULL_HANDLE;
   vk.main_framebuffer  = VK_NULL_HANDLE;
   for (i = 0; i < 3; i++)
   {
      if (vk.trans_framebuffer[i])
         vk.f.DestroyFramebuffer(vk.device, vk.trans_framebuffer[i], NULL);
      vk.trans_framebuffer[i] = VK_NULL_HANDLE;
      vk_image_free(&vk.colour[i]);
   }
   vk_image_free(&vk.depth[0]);
   vk_image_free(&vk.depth[1]);
   vk_image_free(&vk.main);
}

static bool vulkan_configure(const rhi_config_t *config)
{
   VkImageView views[4];
   unsigned i;

   /* uploads may have been recorded, with nothing of the targets in them */
   vk_idle();
   vk_targets_free();
   vk.config = *config;
   for (i = 0; i < 3; i++)
   {
      if (!vk_image_make(&vk.colour[i], COLOUR_FORMAT, config->main_size, 1, 1, 0,
               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT))
         return false;
      views[i] = vk.colour[i].view;
      vk_set_write(SET_COMPOSITE, i + 1, vk.colour[i].view, vk.nearest);
   }
   for (i = 0; i < 2; i++)
   {
      if (!vk_image_make(&vk.depth[i], vk.depth_format, config->main_size, 1, 1, 0,
               VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
               DEPTH_ASPECTS))
         return false;
   }
   views[3] = vk.depth[0].view;
   if (!vk_framebuffer_make(PASS_SCENE, views, 4, config->main_size, &vk.scene_framebuffer))
      return false;
   for (i = 0; i < 3; i++)
   {
      VkImageView pair[2];

      pair[0] = vk.colour[i ? 2 : 1].view;
      pair[1] = vk.depth[i == 1].view;
      if (!vk_framebuffer_make(i ? PASS_TRANS2 : PASS_TRANS1, pair, 2, config->main_size, &vk.trans_framebuffer[i]))
         return false;
   }
   if (config->resolve)
   {
      if (!vk_image_make(&vk.main, COLOUR_FORMAT, config->main_size, 1, 1, 0,
               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT)
            || !vk_framebuffer_make(PASS_MAIN, &vk.main.view, 1, config->main_size, &vk.main_framebuffer))
         return false;
      vk_set_write(SET_RESOLVE, 1, vk.main.view, vk.nearest);
   }
   for (i = 0; i < 2; i++)
      vk_set_write(SET_TILE + i, 1, vk.tiles[i].view, config->tile_filter ? vk.linear : vk.nearest);
   for (i = 0; i < 4; i++)
      vk.los_pending[i] = false;
   return vk_tile_pipeline_make();
}

static unsigned vulkan_caps(void)
{
   return vk.quads ? RHI_CAP_QUADS : 0;
}

static void vulkan_destroy(void)
{
   unsigned i;

   if (vk.device)
   {
      vk_idle();
      vk_targets_free();
      for (i = 0; i < MAX_FRAMES; i++)
      {
         if (vk.outputs[i].framebuffer)
            vk.f.DestroyFramebuffer(vk.device, vk.outputs[i].framebuffer, NULL);
         vk_image_free(&vk.outputs[i].image);
         vk_frame_free(&vk.frames[i]);
      }
      for (i = 0; i < PIPE_COUNT; i++)
         if (vk.pipelines[i])
            vk.f.DestroyPipeline(vk.device, vk.pipelines[i], NULL);
      for (i = 0; i < PASS_COUNT; i++)
         if (vk.passes[i])
            vk.f.DestroyRenderPass(vk.device, vk.passes[i], NULL);
      for (i = 0; i < RHI_UI_TEXTURES; i++)
         vk_image_free(&vk.ui[i]);
      vk_image_free(&vk.tiles[0]);
      vk_image_free(&vk.tiles[1]);
      vk_image_free(&vk.bank);
      vk_buffer_free(&vk.rom);
      if (vk.nearest)
         vk.f.DestroySampler(vk.device, vk.nearest, NULL);
      if (vk.linear)
         vk.f.DestroySampler(vk.device, vk.linear, NULL);
      if (vk.cache)
         vk.f.DestroyPipelineCache(vk.device, vk.cache, NULL);
      if (vk.scene_layout)
         vk.f.DestroyPipelineLayout(vk.device, vk.scene_layout, NULL);
      if (vk.post_layout)
         vk.f.DestroyPipelineLayout(vk.device, vk.post_layout, NULL);
      if (vk.descriptors)
         vk.f.DestroyDescriptorPool(vk.device, vk.descriptors, NULL);
      if (vk.scene_set_layout)
         vk.f.DestroyDescriptorSetLayout(vk.device, vk.scene_set_layout, NULL);
      if (vk.post_set_layout)
         vk.f.DestroyDescriptorSetLayout(vk.device, vk.post_set_layout, NULL);
   }
   memset(&vk, 0, sizeof(vk));
}

/* What does not depend on the size of the picture */
static bool vk_make(void)
{
   static const VkFormat depth_formats[2] = { VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT };
   static const uint32_t white            = 0xFFFFFFFFu;
   VkDescriptorPoolSize sizes[3];
   VkDescriptorPoolCreateInfo pool;
   VkDescriptorSetAllocateInfo set;
   VkDescriptorSetLayout layouts[SET_COUNT];
   VkPipelineCacheCreateInfo cache;
   VkPhysicalDeviceProperties props;
   uint32_t mask;
   unsigned i;

   vk.depth_format = VK_FORMAT_UNDEFINED;
   for (i = 0; i < 2 && vk.depth_format == VK_FORMAT_UNDEFINED; i++)
   {
      VkFormatProperties format;

      vk.f.GetPhysicalDeviceFormatProperties(vk.iface->gpu, depth_formats[i], &format);
      if (format.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
         vk.depth_format = depth_formats[i];
   }
   if (vk.depth_format == VK_FORMAT_UNDEFINED)
      return false;

   /* quad.vert reads the vertices as a storage buffer, and has sixteen outputs */
   vk.f.GetPhysicalDeviceProperties(vk.iface->gpu, &props);
   vk.quads = props.limits.maxStorageBufferRange >= RHI_ROM_VERTS * sizeof(rhi_vertex_t)
      && props.limits.maxPerStageDescriptorStorageBuffers >= 1
      && props.limits.maxVertexOutputComponents >= 64 && props.limits.maxFragmentInputComponents >= 64;

   for (i = 0; i < PASS_COUNT; i++)
      if (!vk_render_pass_make((int)i, &vk.passes[i]))
         return false;
   if (!vk_set_layout_make(true, &vk.scene_set_layout) || !vk_set_layout_make(false, &vk.post_set_layout)
         || !vk_layout_make(vk.scene_set_layout, &vk.scene_layout) || !vk_layout_make(vk.post_set_layout, &vk.post_layout)
         || !vk_sampler_make(VK_FILTER_NEAREST, &vk.nearest) || !vk_sampler_make(VK_FILTER_LINEAR, &vk.linear))
      return false;

   sizes[0].type            = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
   sizes[0].descriptorCount = MAX_FRAMES * 2;
   sizes[1].type            = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
   sizes[1].descriptorCount = MAX_FRAMES * 2 + SET_COUNT * 3;
   sizes[2].type            = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
   sizes[2].descriptorCount = MAX_FRAMES * 2;
   pool.sType               = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
   pool.pNext               = NULL;
   pool.flags               = 0;
   pool.maxSets             = MAX_FRAMES * 2 + SET_COUNT;
   pool.poolSizeCount       = 3;
   pool.pPoolSizes          = sizes;
   if (vk.f.CreateDescriptorPool(vk.device, &pool, NULL, &vk.descriptors) != VK_SUCCESS)
      return false;
   for (i = 0; i < SET_COUNT; i++)
      layouts[i] = vk.post_set_layout;
   set.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
   set.pNext              = NULL;
   set.descriptorPool     = vk.descriptors;
   set.descriptorSetCount = SET_COUNT;
   set.pSetLayouts        = layouts;
   if (vk.f.AllocateDescriptorSets(vk.device, &set, vk.sets) != VK_SUCCESS)
      return false;

   cache.sType           = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
   cache.pNext           = NULL;
   cache.flags           = 0;
   cache.initialDataSize = 0;
   cache.pInitialData    = NULL;
   if (vk.f.CreatePipelineCache(vk.device, &cache, NULL, &vk.cache) != VK_SUCCESS || !vk_pipelines_make())
      return false;

   if (!vk_buffer_make(&vk.rom, (VkDeviceSize)RHI_ROM_VERTS * sizeof(rhi_vertex_t),
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false)
         || !vk_image_make(&vk.bank, VK_FORMAT_R16_UINT, RHI_PACK(RHI_BANK_WIDTH, RHI_BANK_HEIGHT), RHI_BANK_LEVELS, 2, 0,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT))
      return false;
   for (i = 0; i < 2; i++)
   {
      if (!vk_image_make(&vk.tiles[i], COLOUR_FORMAT, RHI_PACK(RHI_TILE_WIDTH, RHI_TILE_HEIGHT), 1, 1, 0,
               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT))
         return false;
   }

   /* a frame for each of the frontend's, and one for what is recorded before
    * the last of those is back */
   mask           = vk.iface->get_sync_index_mask(vk.iface->handle);
   vk.frame_count = 1;
   for (i = 0; i < MAX_FRAMES - 1; i++)
      vk.frame_count += (mask >> i) & 1;
   for (i = 0; i < vk.frame_count; i++)
      if (!vk_frame_make(&vk.frames[i]))
         return false;

   if (!vk_record())
      return false;
   vk_image_barrier(vk.bank.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
   vulkan_ui_texture(RHI_UI_WHITE, 1, 1, &white);
   return true;
}

static void vulkan_setup(struct retro_hw_render_callback *cb, retro_environment_t env)
{
   (void)env;
   cb->context_type  = RETRO_HW_CONTEXT_VULKAN;
   cb->version_major = VK_MAKE_VERSION(1, 0, 18);
   cb->version_minor = 0;
}

static bool vulkan_reset(const struct retro_hw_render_callback *cb, retro_environment_t env, retro_log_printf_t log)
{
   const struct retro_hw_render_interface_vulkan *iface = NULL;

   (void)cb;
   memset(&vk, 0, sizeof(vk));
   vk.log       = log;
   vk.open_pass = -1;
   if (!env(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_VULKAN
         || iface->interface_version != RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION)
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Vulkan: no usable render interface from the frontend.\n");
      return false;
   }
   vk.iface = iface;
#define X(name) \
   vk.f.name = (PFN_vk##name)iface->get_device_proc_addr(iface->device, "vk" #name); \
   if (!vk.f.name) \
      return false;
   DEVICE_FUNCS(X)
#undef X
   vk.f.GetPhysicalDeviceMemoryProperties = (PFN_vkGetPhysicalDeviceMemoryProperties)
      iface->get_instance_proc_addr(iface->instance, "vkGetPhysicalDeviceMemoryProperties");
   vk.f.GetPhysicalDeviceFormatProperties = (PFN_vkGetPhysicalDeviceFormatProperties)
      iface->get_instance_proc_addr(iface->instance, "vkGetPhysicalDeviceFormatProperties");
   vk.f.GetPhysicalDeviceProperties = (PFN_vkGetPhysicalDeviceProperties)
      iface->get_instance_proc_addr(iface->instance, "vkGetPhysicalDeviceProperties");
   if (!vk.f.GetPhysicalDeviceMemoryProperties || !vk.f.GetPhysicalDeviceFormatProperties || !vk.f.GetPhysicalDeviceProperties)
      return false;
   vk.f.GetPhysicalDeviceMemoryProperties(iface->gpu, &vk.memory);
   vk.device = iface->device;
   if (!vk_make())
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Vulkan: could not make the renderer's objects.\n");
      vulkan_destroy();
      return false;
   }
   log(RETRO_LOG_INFO, "[Supermodel] Vulkan: %s depth, %u frames.\n",
         vk.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT ? "32-bit float" : "24-bit", vk.frame_count);
   return true;
}

const rhi_backend_t rhi_backend_vulkan =
{
   "vulkan",
   "Vulkan",
   RETRO_HW_CONTEXT_VULKAN,
   vulkan_setup,
   vulkan_reset,
   vulkan_destroy,
   vulkan_configure,
   vulkan_caps,
   vulkan_bank_upload,
   vulkan_tile_upload,
   vulkan_ui_texture,
   vulkan_rom_upload,
   vulkan_ram_map,
   vulkan_ram_unmap,
   vulkan_frame_begin,
   vulkan_frame_end,
   vulkan_main_clear,
   vulkan_tile_draw,
   vulkan_scene_begin,
   vulkan_scene_fog,
   vulkan_scene_pass,
   vulkan_scene_view,
   vulkan_scene_draw,
   vulkan_los_request,
   vulkan_los_result,
   vulkan_scene_end,
   vulkan_resolve,
   vulkan_ui_draw
};
