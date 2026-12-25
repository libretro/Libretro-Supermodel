/*
 * rhitest's Metal: a frontend that lends its device and command queue, as
 * RetroArch's Metal driver does (libretro_metal.h), and copies each picture
 * the core hands over back out of its texture.
 *
 * On a Mac this is Apple's Metal. Anywhere else it is the stand-in under
 * metal/ (MTLSIM), which draws in software with the very AIR the core carries
 * and complains where the core breaks one of Metal's rules, waits for the GPU
 * or leaves objects behind. Either way Metal is reached as the core reaches
 * it: through the Objective-C runtime, in C.
 *
 * RHITEST_METAL_LAG=<n> (the stand-in only) has the GPU finish its work late,
 * n command buffers behind and one a frame, so that the core finds the memory
 * of its last frames still in use. RHITEST_METAL_BUSY=<first>-<last> has no
 * command buffer say it has completed during those frames, counted from 0: the
 * core cannot draw them, must not wait, and still has to get the textures and
 * models the game uploads meanwhile to the GPU. A frame drawn after one that was
 * not is not the picture of a run that drew them all, whatever the renderer,
 * so the pictures of those frames and of the RHITEST_METAL_SETTLE (2) after
 * them are left out. RHITEST_FRAMES=<file> gets the number of each frame whose
 * picture was written, for compare.py.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License, version 3 or later.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <objc/message.h>
#include <objc/runtime.h>

#include "host.h"
#include <libretro_metal.h>

#ifdef MTLSIM
#include "metal/mtlsim.h"
#else
extern id MTLCreateSystemDefaultDevice(void);
#endif

typedef unsigned long mtl_uint;
typedef struct { mtl_uint width, height, depth; } mtl_size_t;
typedef struct { mtl_uint x, y, z; } mtl_origin_t;

#define MTL_FORMAT_RGBA8      70
#define MTL_FORMAT_BGRA8      80
#define MTL_STATUS_COMPLETED  4
#define MTL_STATUS_ERROR      5
#define MAX_COPIES            64

/* a picture on its way out of its texture */
typedef struct mtl_copy
{
   id cmd, buffer;
   unsigned width, height, frame;
   bool bgra;
} mtl_copy_t;

static struct
{
   struct retro_hw_render_interface_metal iface;
   id device, queue;
   id texture;                  /* what the core handed over, kept */
   mtl_copy_t copies[MAX_COPIES];
   unsigned first, count;
   unsigned frame;              /* counted from 1 */
   unsigned lag;
   unsigned busy_first, busy_last, settle;      /* frames counted from 0; none if first > last */
   unsigned skipped;            /* frames without a picture */
   bool handed;                 /* this frame has one */
   FILE *frames;
} mtl;

static void (*mtl_message)(void) = (void (*)(void))objc_msgSend;

#define SEL_OF(name) sel_registerName(name)

static id mtl_send(id object, const char *name)
{
   return ((id (*)(id, SEL))mtl_message)(object, SEL_OF(name));
}

static mtl_uint mtl_number(id object, const char *name)
{
   return ((mtl_uint (*)(id, SEL))mtl_message)(object, SEL_OF(name));
}

static void mtl_release(id *object)
{
   if (*object)
      mtl_send(*object, "release");
   *object = NULL;
}

static id mtl_pool_new(void)
{
   return mtl_send((id)objc_getClass("NSAutoreleasePool"), "new");
}

#ifdef MTLSIM
static int mtl_busy(void)
{
   return mtl.frame && mtl.frame - 1 >= mtl.busy_first && mtl.frame - 1 <= mtl.busy_last;
}
#endif

/* --- what the core is lent --- */

static void mtl_set_texture(void *handle, void *texture)
{
   (void)handle;
   if (texture)
   {
      mtl_send((id)texture, "retain");
      mtl.handed = true;
   }
   mtl_release(&mtl.texture);
   mtl.texture = (id)texture;
}

static unsigned mtl_get_sync_index(void *handle)
{
   (void)handle;
   return mtl.frame & 3;
}

static unsigned mtl_get_sync_index_mask(void *handle)
{
   (void)handle;
   return 15;
}

static void mtl_wait_sync_index(void *handle)
{
   (void)handle;                /* this frontend commits its uses at once */
}

static bool mtl_request(struct retro_hw_render_callback *cb)
{
   return cb->context_type == RETRO_HW_CONTEXT_METAL;
}

static bool mtl_open(unsigned max_width, unsigned max_height)
{
   const char *lag = getenv("RHITEST_METAL_LAG");
   const char *frames = getenv("RHITEST_FRAMES");

   (void)max_width;
   (void)max_height;
   memset(&mtl, 0, sizeof(mtl));
   mtl.device = MTLCreateSystemDefaultDevice();
   if (!mtl.device)
      return false;
   mtl.queue = mtl_send(mtl.device, "newCommandQueue");
   if (!mtl.queue)
      return false;
   mtl.busy_first = 1;
#ifdef MTLSIM
   mtl.lag = lag ? (unsigned)atoi(lag) : 0;
   if (getenv("RHITEST_METAL_BUSY") && sscanf(getenv("RHITEST_METAL_BUSY"), "%u-%u", &mtl.busy_first,
            &mtl.busy_last) == 2)
   {
      mtl.settle  = getenv("RHITEST_METAL_SETTLE") ? (unsigned)atoi(getenv("RHITEST_METAL_SETTLE")) : 2;
      mtlsim_busy = mtl_busy;
   }
   else
   {
      mtl.busy_first = 1;
      mtl.busy_last  = 0;
   }
#else
   (void)lag;
#endif
   if (frames)
      mtl.frames = fopen(frames, "w");
   mtl.iface.interface_type      = RETRO_HW_RENDER_INTERFACE_METAL;
   mtl.iface.interface_version   = RETRO_HW_RENDER_INTERFACE_METAL_VERSION;
   mtl.iface.handle              = &mtl;
   mtl.iface.device              = mtl.device;
   mtl.iface.command_queue       = mtl.queue;
   mtl.iface.set_texture         = mtl_set_texture;
   mtl.iface.get_sync_index      = mtl_get_sync_index;
   mtl.iface.get_sync_index_mask = mtl_get_sync_index_mask;
   mtl.iface.wait_sync_index     = mtl_wait_sync_index;
   return true;
}

static const void *mtl_render_interface(void)
{
   return &mtl.iface;
}

/* --- pictures --- */

/* Gives out the pictures whose copies are done, in order. @all: every one,
 * waiting where that takes it: the frontend may. */
static void mtl_pictures(bool all)
{
   while (mtl.count)
   {
      mtl_copy_t *c = &mtl.copies[mtl.first];
      mtl_uint status;

#ifndef MTLSIM
      if (all)
         mtl_send(c->cmd, "waitUntilCompleted");
#endif
      status = mtl_number(c->cmd, "status");
      if (status < MTL_STATUS_COMPLETED)
      {
         if (all)
            host_complain("a picture's copy never completed");
         else
            return;
      }
      else if (status >= MTL_STATUS_ERROR)
         host_complain("the command buffer of a picture's copy failed");
      else if (c->frame - 1 < mtl.busy_first || c->frame - 1 > mtl.busy_last + mtl.settle)
      {
         host_picture(mtl_send(c->buffer, "contents"), c->width, c->height, (ptrdiff_t)c->width * 4, c->bgra);
         if (mtl.frames)
            fprintf(mtl.frames, "%u\n", c->frame - 1);
      }
      mtl_release(&c->cmd);
      mtl_release(&c->buffer);
      mtl.first = (mtl.first + 1) % MAX_COPIES;
      mtl.count--;
   }
}

static void mtl_frame_begin(void)
{
#ifdef MTLSIM
   /* the GPU gets on with its work: all of it, or with a lag one command
    * buffer and what exceeds the lag */
   if (!mtl.lag)
      mtlsim_advance(mtl.queue, 0);
   else
   {
      const unsigned pending = mtlsim_pending(mtl.queue);

      if (pending)
         mtlsim_advance(mtl.queue, pending - 1 < mtl.lag ? pending - 1 : mtl.lag);
   }
#endif
   mtl_pictures(false);
   if (mtl.frame && !mtl.handed)
      mtl.skipped++;
   mtl.frame++;
   /* a frame has no picture until the core hands one over */
   mtl_set_texture(&mtl, NULL);
   mtl.handed = false;
}

static void mtl_frame_end(unsigned width, unsigned height)
{
   id pool, blit;
   mtl_copy_t *c;
   mtl_origin_t zero;
   mtl_size_t size;
   mtl_uint format;

   if (!mtl.texture)
   {
      host_complain("a frame without a texture");
      return;
   }
   format = mtl_number(mtl.texture, "pixelFormat");
   if ((format != MTL_FORMAT_RGBA8 && format != MTL_FORMAT_BGRA8) || mtl_number(mtl.texture, "width") < width
         || mtl_number(mtl.texture, "height") < height || !width || !height)
   {
      host_complain("a texture that is not a picture of the frame's size");
      return;
   }
   if (mtl.count == MAX_COPIES)
   {
      host_complain("too many pictures under way");
      return;
   }
   pool      = mtl_pool_new();
   c         = &mtl.copies[(mtl.first + mtl.count) % MAX_COPIES];
   c->width  = width;
   c->height = height;
   c->frame  = mtl.frame;
   c->bgra   = format == MTL_FORMAT_BGRA8;
   c->buffer = ((id (*)(id, SEL, mtl_uint, mtl_uint))mtl_message)(mtl.device,
         SEL_OF("newBufferWithLength:options:"), (mtl_uint)width * height * 4, 0);
   c->cmd    = mtl_send(mtl_send(mtl.queue, "commandBuffer"), "retain");
   blit      = mtl_send(c->cmd, "blitCommandEncoder");
   memset(&zero, 0, sizeof(zero));
   size.width  = width;
   size.height = height;
   size.depth  = 1;
   ((void (*)(id, SEL, id, mtl_uint, mtl_uint, mtl_origin_t, mtl_size_t, id, mtl_uint, mtl_uint,
         mtl_uint))mtl_message)(blit,
         SEL_OF("copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
            "toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:"),
         mtl.texture, 0, 0, zero, size, c->buffer, 0, (mtl_uint)width * 4, (mtl_uint)width * height * 4);
   mtl_send(blit, "endEncoding");
   mtl_send(c->cmd, "commit");
   mtl.count++;
   mtl_send(pool, "drain");
#ifdef MTLSIM
   if (!mtl.lag)
   {
      mtlsim_advance(mtl.queue, 0);
      mtl_pictures(false);
   }
#else
   /* The GPU is done before the next frame starts: every frame gives a
    * picture, on any machine. */
   mtl_pictures(true);
#endif
}

static void mtl_close(void)
{
#ifdef MTLSIM
   char text[160];

   mtlsim_advance(mtl.queue, 0);
#endif
#ifdef MTLSIM
   mtlsim_busy = NULL;
#endif
   mtl_pictures(true);
   if (mtl.frame && !mtl.handed)
      mtl.skipped++;
   mtl_set_texture(&mtl, NULL);
   mtl_release(&mtl.queue);
   mtl_release(&mtl.device);
   if (mtl.frames)
      fclose(mtl.frames);
#ifdef MTLSIM
   if (mtlsim_errors)
   {
      snprintf(text, sizeof(text), "%u of Metal's rules were broken", mtlsim_errors);
      host_complain(text);
   }
   if (mtlsim_waits)
   {
      snprintf(text, sizeof(text), "the GPU was waited for %u times", mtlsim_waits);
      host_complain(text);
   }
   if (mtlsim_alive())
   {
      snprintf(text, sizeof(text), "%u objects of Metal's were never let go of", mtlsim_alive());
      host_complain(text);
   }
   fprintf(stderr, "mtlsim: %u triangles, at most %u draws in a command buffer, %u frames not drawn\n",
         mtlsim_triangles, mtlsim_most_draws, mtl.skipped);
#endif
}

const host_api_t host_metal =
{
   "metal", RETRO_HW_CONTEXT_METAL, mtl_request, NULL, NULL, mtl_open,
   mtl_render_interface, mtl_frame_begin, mtl_frame_end, mtl_close
};
