/*
 * rhitest: a deko3d frontend off the console, on devkitPro's own library with
 * its checks on. What it is asked to draw is drawn with OpenGL: see
 * deko3d/dk_gl.c. The GPU is always one submission behind.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License, version 3 or later.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include <libretro_deko3d.h>
#include "deko3d/dk_gl.h"

#define SYNC 2

static struct
{
   DkDevice device;
   struct retro_hw_render_interface_deko3d iface;
   struct
   {
      DkImage image;
      unsigned width, height;
      bool pending;
   } sync[SYNC];
   DkImage handed;
   unsigned index, errors;
   bool have;
} dk;

static bool deko3d_request(struct retro_hw_render_callback *cb)
{
   return cb->context_type == RETRO_HW_CONTEXT_DEKO3D && !cb->bottom_left_origin;
}

static void deko3d_set_image(void *handle, const struct retro_deko3d_image *image, const DkFence *acquire)
{
   (void)handle;
   dk.have = image != NULL;
   if (!image)
      return;
   if (!acquire)
      host_complain("a picture without a fence");
   if (image->x || image->y || image->width != image->image_width || image->height != image->image_height)
      host_complain("a picture that is not the whole of its image");
   dk.handed = *image->image;
}

static uint32_t deko3d_get_sync_index(void *handle)
{
   (void)handle;
   return dk.index;
}

static uint32_t deko3d_get_sync_index_mask(void *handle)
{
   (void)handle;
   return (1u << SYNC) - 1;
}

/* Gives out the picture that was handed over with a sync index */
static void deko3d_write_out(unsigned index)
{
   unsigned width = dk.sync[index].width, height = dk.sync[index].height;
   unsigned char *pixels;

   if (!dk.sync[index].pending)
      return;
   dk.sync[index].pending = false;
   pixels = (unsigned char *)malloc((size_t)width * height * 4);
   if (pixels && dkgl_read(&dk.sync[index].image, pixels, width, height))
      host_picture(pixels, width, height, (ptrdiff_t)width * 4, false);
   else
      host_complain("the picture cannot be read");
   free(pixels);
}

static void deko3d_wait_sync_index(void *handle)
{
   unsigned i;

   (void)handle;
   /* images may go after this: what is still to be given out is read now */
   dkgl_run(0);
   for (i = 0; i < SYNC; i++)
      deko3d_write_out((dk.index + i) % SYNC);
}

static void deko3d_check(void)
{
   if (dkgl_errors != dk.errors)
      host_complain("the stand-in for the GPU has found something wrong");
   dk.errors = dkgl_errors;
}

static bool deko3d_open(unsigned max_width, unsigned max_height)
{
   const char *shaders = getenv("RHITEST_DEKO3D_GLSL");
   (void)max_width;
   (void)max_height;
   dk.device = dkgl_start(shaders ? shaders : DEKO3D_GLSL);
   dk.iface.interface_type      = RETRO_HW_RENDER_INTERFACE_DEKO3D;
   dk.iface.interface_version   = RETRO_HW_RENDER_INTERFACE_DEKO3D_VERSION;
   dk.iface.device              = dk.device;
   dk.iface.set_image           = deko3d_set_image;
   dk.iface.get_sync_index      = deko3d_get_sync_index;
   dk.iface.get_sync_index_mask = deko3d_get_sync_index_mask;
   dk.iface.wait_sync_index     = deko3d_wait_sync_index;
   return dk.device != NULL;
}

static const void *deko3d_render_interface(void)
{
   return &dk.iface;
}

static void deko3d_frame_begin(void)
{
}

static void deko3d_frame_end(unsigned width, unsigned height)
{
   if (!dk.have)
   {
      host_complain("a frame without a picture");
      return;
   }
   dk.sync[dk.index].image   = dk.handed;
   dk.sync[dk.index].width   = width;
   dk.sync[dk.index].height  = height;
   dk.sync[dk.index].pending = true;
   dk.index                  = (dk.index + 1) % SYNC;
   dkgl_run(1);
   deko3d_write_out(dk.index);
   deko3d_check();
}

static void deko3d_close(void)
{
   if (dk.have)
      host_complain("a picture was left handed over");
   if (dk.device)
      dkgl_stop(dk.device);
   deko3d_check();
}

const host_api_t host_deko3d =
{
   "deko3d", RETRO_HW_CONTEXT_DEKO3D, deko3d_request, NULL, NULL, deko3d_open,
   deko3d_render_interface, deko3d_frame_begin, deko3d_frame_end, deko3d_close
};
