/*
 * rhitest: a Vulkan frontend. Pictures are read back by a copy recorded after
 * the core's own work and written out when their sync index comes round, so the
 * core's frames overlap on the GPU as they do in a real one.
 *
 * RHITEST_VALIDATION=1 turns the validation layer on, its messages fail the run.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License, version 3 or later.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VK_NO_PROTOTYPES
#include <libretro_vulkan.h>

#include "host.h"

#define SYNC 3

#define INSTANCE_FUNCS(X) \
   X(CreateDevice) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceQueueFamilyProperties) \
   X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceProperties) X(GetDeviceProcAddr) \
   X(DestroyInstance)
#define DEVICE_FUNCS(X) \
   X(GetDeviceQueue) X(CreateCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) \
   X(EndCommandBuffer) X(CreateFence) X(WaitForFences) X(ResetFences) X(QueueSubmit) X(CreateBuffer) \
   X(GetBufferMemoryRequirements) X(AllocateMemory) X(BindBufferMemory) X(MapMemory) \
   X(CmdPipelineBarrier) X(CmdCopyImageToBuffer) X(DeviceWaitIdle) X(DestroyDevice) \
   X(DestroyBuffer) X(FreeMemory) X(DestroyFence) X(DestroyCommandPool)

static struct
{
#define X(name) PFN_vk##name name;
   INSTANCE_FUNCS(X)
   DEVICE_FUNCS(X)
#undef X
   PFN_vkGetInstanceProcAddr GetInstanceProcAddr;
   PFN_vkCreateInstance CreateInstance;
   VkInstance instance;
   VkDebugUtilsMessengerEXT messenger;
   VkPhysicalDevice gpu;
   VkDevice device;
   VkQueue queue;
   uint32_t family;
   VkCommandPool pool;
   struct
   {
      VkCommandBuffer cmd;
      VkFence fence;
      VkBuffer buffer;
      VkDeviceMemory memory;
      void *mapped;
      unsigned width, height;
      bool pending, bgra;
   } sync[SYNC];
   unsigned index;
   const struct retro_vulkan_image *image;
   const struct retro_hw_render_context_negotiation_interface_vulkan *negotiation;
   struct retro_hw_render_interface_vulkan iface;
} vk;

static bool vk_request(struct retro_hw_render_callback *cb)
{
   return cb->context_type == RETRO_HW_CONTEXT_VULKAN;
}

static bool vk_negotiate(const void *data)
{
   vk.negotiation = (const struct retro_hw_render_context_negotiation_interface_vulkan *)data;
   return true;
}

static unsigned vk_negotiation_version(void)
{
   return RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN_VERSION;
}

static VKAPI_ATTR VkBool32 VKAPI_CALL vk_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
      VkDebugUtilsMessageTypeFlagsEXT types, const VkDebugUtilsMessengerCallbackDataEXT *data, void *user)
{
   (void)severity;
   (void)types;
   (void)user;
   host_complain(data->pMessage);
   return VK_FALSE;
}

static void vk_set_image(void *handle, const struct retro_vulkan_image *image, uint32_t semaphore_count,
      const VkSemaphore *semaphores, uint32_t family)
{
   (void)handle;
   (void)semaphores;
   (void)family;
   if (semaphore_count)
      host_complain("semaphores are not implemented here");
   vk.image = image;
}

static uint32_t vk_get_sync_index(void *handle)
{
   (void)handle;
   return vk.index;
}

static uint32_t vk_get_sync_index_mask(void *handle)
{
   (void)handle;
   return (1u << SYNC) - 1;
}

static void vk_set_command_buffers(void *handle, uint32_t count, const VkCommandBuffer *cmd)
{
   (void)handle;
   (void)cmd;
   if (count)
      host_complain("set_command_buffers is not implemented here");
}

static void vk_wait(unsigned index)
{
   if (!vk.sync[index].pending)
      return;
   vk.WaitForFences(vk.device, 1, &vk.sync[index].fence, VK_TRUE, UINT64_MAX);
   vk.ResetFences(vk.device, 1, &vk.sync[index].fence);
   vk.sync[index].pending = false;
   host_picture(vk.sync[index].mapped, vk.sync[index].width, vk.sync[index].height,
         (ptrdiff_t)vk.sync[index].width * 4, vk.sync[index].bgra);
}

static void vk_wait_sync_index(void *handle)
{
   (void)handle;
   vk_wait(vk.index);
}

static void vk_lock_queue(void *handle)
{
   (void)handle;
}

static void vk_set_signal_semaphore(void *handle, VkSemaphore semaphore)
{
   (void)handle;
   (void)semaphore;
   host_complain("set_signal_semaphore is not implemented here");
}

static bool vk_make_device(void)
{
   VkDeviceQueueCreateInfo queue;
   VkDeviceCreateInfo info;
   VkQueueFamilyProperties families[16];
   uint32_t count = 16, i;
   float priority = 1.0f;
   struct retro_vulkan_context context;
   memset(&context, 0, sizeof(context));
   if (vk.negotiation && vk.negotiation->create_device)
   {
      VkPhysicalDeviceFeatures features;
      memset(&features, 0, sizeof(features));
      if (vk.negotiation->create_device(&context, vk.instance, vk.gpu, VK_NULL_HANDLE, vk.GetInstanceProcAddr,
               NULL, 0, NULL, 0, &features))
      {
         vk.gpu    = context.gpu;
         vk.device = context.device;
         vk.family = context.queue_family_index;
         return true;
      }
   }
   vk.GetPhysicalDeviceQueueFamilyProperties(vk.gpu, &count, families);
   for (i = 0; i < count && !(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT); i++)
      ;
   vk.family = i;
   memset(&queue, 0, sizeof(queue));
   queue.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
   queue.queueFamilyIndex = i;
   queue.queueCount       = 1;
   queue.pQueuePriorities = &priority;
   memset(&info, 0, sizeof(info));
   info.sType                = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
   info.queueCreateInfoCount = 1;
   info.pQueueCreateInfos    = &queue;
   return i < count && vk.CreateDevice(vk.gpu, &info, NULL, &vk.device) == VK_SUCCESS;
}

static bool vk_open(unsigned max_width, unsigned max_height)
{
   static const char *const layers[]     = { "VK_LAYER_KHRONOS_validation" };
   static const char *const extensions[] = { "VK_EXT_debug_utils" };
   VkApplicationInfo app;
   VkInstanceCreateInfo info;
   VkPhysicalDeviceMemoryProperties memory;
   VkCommandPoolCreateInfo pool;
   uint32_t count = 1;
   unsigned i, j;
   bool validation = getenv("RHITEST_VALIDATION") != NULL;
#ifdef _WIN32
   void *library = host_library("vulkan-1.dll");
#else
   void *library = host_library("libvulkan.so.1");
#endif
   union { void *p; PFN_vkGetInstanceProcAddr f; } u;
   if (!library)
      return false;
   u.p = host_symbol(library, "vkGetInstanceProcAddr");
   vk.GetInstanceProcAddr = u.f;
   vk.CreateInstance = (PFN_vkCreateInstance)vk.GetInstanceProcAddr(NULL, "vkCreateInstance");
   memset(&app, 0, sizeof(app));
   app.sType      = VK_STRUCTURE_TYPE_APPLICATION_INFO;
   app.apiVersion = VK_API_VERSION_1_0;
   if (vk.negotiation && vk.negotiation->get_application_info && vk.negotiation->get_application_info())
      app = *vk.negotiation->get_application_info();
   memset(&info, 0, sizeof(info));
   info.sType            = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
   info.pApplicationInfo = &app;
   if (validation)
   {
      info.enabledLayerCount       = 1;
      info.ppEnabledLayerNames     = layers;
      info.enabledExtensionCount   = 1;
      info.ppEnabledExtensionNames = extensions;
   }
   if (vk.CreateInstance(&info, NULL, &vk.instance) != VK_SUCCESS)
      return false;
#define X(name) vk.name = (PFN_vk##name)vk.GetInstanceProcAddr(vk.instance, "vk" #name);
   INSTANCE_FUNCS(X)
#undef X
   if (validation)
   {
      PFN_vkCreateDebugUtilsMessengerEXT create = (PFN_vkCreateDebugUtilsMessengerEXT)
         vk.GetInstanceProcAddr(vk.instance, "vkCreateDebugUtilsMessengerEXT");
      VkDebugUtilsMessengerCreateInfoEXT messenger;
      memset(&messenger, 0, sizeof(messenger));
      messenger.sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
      messenger.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
      messenger.messageType     = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
      messenger.pfnUserCallback = vk_message;
      create(vk.instance, &messenger, NULL, &vk.messenger);
   }
   vk.EnumeratePhysicalDevices(vk.instance, &count, &vk.gpu);
   if (!count || !vk_make_device())
      return false;
#define X(name) vk.name = (PFN_vk##name)vk.GetDeviceProcAddr(vk.device, "vk" #name);
   DEVICE_FUNCS(X)
#undef X
   vk.GetDeviceQueue(vk.device, vk.family, 0, &vk.queue);
   vk.GetPhysicalDeviceMemoryProperties(vk.gpu, &memory);
   memset(&pool, 0, sizeof(pool));
   pool.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
   pool.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
   pool.queueFamilyIndex = vk.family;
   vk.CreateCommandPool(vk.device, &pool, NULL, &vk.pool);
   for (i = 0; i < SYNC; i++)
   {
      VkCommandBufferAllocateInfo cmd;
      VkFenceCreateInfo fence;
      VkBufferCreateInfo buffer;
      VkMemoryRequirements req;
      VkMemoryAllocateInfo alloc;
      memset(&cmd, 0, sizeof(cmd));
      cmd.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
      cmd.commandPool        = vk.pool;
      cmd.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      cmd.commandBufferCount = 1;
      vk.AllocateCommandBuffers(vk.device, &cmd, &vk.sync[i].cmd);
      memset(&fence, 0, sizeof(fence));
      fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
      vk.CreateFence(vk.device, &fence, NULL, &vk.sync[i].fence);
      memset(&buffer, 0, sizeof(buffer));
      buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
      buffer.size  = (VkDeviceSize)max_width * max_height * 4;
      buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      vk.CreateBuffer(vk.device, &buffer, NULL, &vk.sync[i].buffer);
      vk.GetBufferMemoryRequirements(vk.device, vk.sync[i].buffer, &req);
      memset(&alloc, 0, sizeof(alloc));
      alloc.sType          = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
      alloc.allocationSize = req.size;
      for (j = 0; j < memory.memoryTypeCount; j++)
         if ((req.memoryTypeBits & (1u << j)) && (memory.memoryTypes[j].propertyFlags
                  & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
               == (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
            break;
      alloc.memoryTypeIndex = j;
      if (vk.AllocateMemory(vk.device, &alloc, NULL, &vk.sync[i].memory) != VK_SUCCESS)
         return false;
      vk.BindBufferMemory(vk.device, vk.sync[i].buffer, vk.sync[i].memory, 0);
      vk.MapMemory(vk.device, vk.sync[i].memory, 0, VK_WHOLE_SIZE, 0, &vk.sync[i].mapped);
   }
   vk.iface.interface_type         = RETRO_HW_RENDER_INTERFACE_VULKAN;
   vk.iface.interface_version      = RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION;
   vk.iface.instance               = vk.instance;
   vk.iface.gpu                    = vk.gpu;
   vk.iface.device                 = vk.device;
   vk.iface.get_device_proc_addr   = vk.GetDeviceProcAddr;
   vk.iface.get_instance_proc_addr = vk.GetInstanceProcAddr;
   vk.iface.queue                  = vk.queue;
   vk.iface.queue_index            = vk.family;
   vk.iface.set_image              = vk_set_image;
   vk.iface.get_sync_index         = vk_get_sync_index;
   vk.iface.get_sync_index_mask    = vk_get_sync_index_mask;
   vk.iface.set_command_buffers    = vk_set_command_buffers;
   vk.iface.wait_sync_index        = vk_wait_sync_index;
   vk.iface.lock_queue             = vk_lock_queue;
   vk.iface.unlock_queue           = vk_lock_queue;
   vk.iface.set_signal_semaphore   = vk_set_signal_semaphore;
   return true;
}

static const void *vk_render_interface(void)
{
   return &vk.iface;
}

static void vk_frame_begin(void)
{
   vk.index = (vk.index + 1) % SYNC;
   vk.image = NULL;
}

static void vk_barrier(VkCommandBuffer cmd, VkImageLayout from, VkImageLayout to)
{
   VkImageMemoryBarrier b;
   bool out = to == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
   memset(&b, 0, sizeof(b));
   b.sType                       = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
   b.srcAccessMask               = out ? VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_TRANSFER_READ_BIT;
   b.dstAccessMask               = out ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_SHADER_READ_BIT;
   b.oldLayout                   = from;
   b.newLayout                   = to;
   b.srcQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
   b.dstQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
   b.image                       = vk.image->create_info.image;
   b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   b.subresourceRange.levelCount = 1;
   b.subresourceRange.layerCount = 1;
   vk.CmdPipelineBarrier(cmd, out ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
         out ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static void vk_frame_end(unsigned width, unsigned height)
{
   VkCommandBufferBeginInfo begin;
   VkBufferImageCopy region;
   VkSubmitInfo submit;
   VkCommandBuffer cmd = vk.sync[vk.index].cmd;
   VkMemoryBarrier host;
   if (!vk.image)
   {
      host_complain("a frame without an image");
      return;
   }
   vk_wait(vk.index);
   memset(&begin, 0, sizeof(begin));
   begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
   begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
   vk.BeginCommandBuffer(cmd, &begin);
   vk_barrier(cmd, vk.image->image_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
   memset(&region, 0, sizeof(region));
   region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   region.imageSubresource.layerCount = 1;
   region.imageExtent.width           = width;
   region.imageExtent.height          = height;
   region.imageExtent.depth           = 1;
   vk.CmdCopyImageToBuffer(cmd, vk.image->create_info.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
         vk.sync[vk.index].buffer, 1, &region);
   vk_barrier(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, vk.image->image_layout);
   memset(&host, 0, sizeof(host));
   host.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
   host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
   host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
   vk.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
   vk.EndCommandBuffer(cmd);
   memset(&submit, 0, sizeof(submit));
   submit.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
   submit.commandBufferCount = 1;
   submit.pCommandBuffers    = &cmd;
   vk.QueueSubmit(vk.queue, 1, &submit, vk.sync[vk.index].fence);
   vk.sync[vk.index].pending = true;
   vk.sync[vk.index].width   = width;
   vk.sync[vk.index].height  = height;
   vk.sync[vk.index].bgra    = vk.image->create_info.format == VK_FORMAT_B8G8R8A8_UNORM;
}

static void vk_close(void)
{
   unsigned i;
   for (i = 0; i < SYNC; i++)
   {
      vk.index = (vk.index + 1) % SYNC;
      vk_wait(vk.index);
   }
   vk.DeviceWaitIdle(vk.device);
   for (i = 0; i < SYNC; i++)
   {
      vk.DestroyFence(vk.device, vk.sync[i].fence, NULL);
      vk.DestroyBuffer(vk.device, vk.sync[i].buffer, NULL);
      vk.FreeMemory(vk.device, vk.sync[i].memory, NULL);
   }
   vk.DestroyCommandPool(vk.device, vk.pool, NULL);
   if (vk.negotiation && vk.negotiation->destroy_device)
      vk.negotiation->destroy_device();
   vk.DestroyDevice(vk.device, NULL);     /* complains about what the core left */
   if (vk.messenger)
   {
      PFN_vkDestroyDebugUtilsMessengerEXT destroy = (PFN_vkDestroyDebugUtilsMessengerEXT)
         vk.GetInstanceProcAddr(vk.instance, "vkDestroyDebugUtilsMessengerEXT");
      destroy(vk.instance, vk.messenger, NULL);
   }
   vk.DestroyInstance(vk.instance, NULL);
}

const host_api_t host_vulkan =
{
   "vulkan", RETRO_HW_CONTEXT_VULKAN, vk_request, vk_negotiate, vk_negotiation_version, vk_open,
   vk_render_interface, vk_frame_begin, vk_frame_end, vk_close
};
