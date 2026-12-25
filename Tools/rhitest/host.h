/*
 * rhitest: a frontend without a window for each of the graphics APIs the core
 * can draw with.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License, version 3 or later.
 */
#ifndef RHITEST_HOST_H
#define RHITEST_HOST_H

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>
#include <libretro.h>

typedef struct host_api
{
   const char *name;                            /* the frontend's video driver */
   enum retro_hw_context_type preferred;        /* what the driver says it is */
   /* The core asks for a context. False refuses it. Fills in the callbacks. */
   bool (*request)(struct retro_hw_render_callback *cb);
   /* RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE, or NULL */
   bool (*negotiate)(const void *iface);
   unsigned (*negotiation_version)(void);
   /* The device, for pictures of up to this size */
   bool (*open)(unsigned max_width, unsigned max_height);
   /* RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, or NULL */
   const void *(*render_interface)(void);
   void (*frame_begin)(void);
   /* The core handed a picture over. The host calls host_picture() for it now
    * or in a later frame, but in order. */
   void (*frame_end)(unsigned width, unsigned height);
   /* Gives out what is still under way and takes the device down */
   void (*close)(void);
} host_api_t;

#ifndef HOST_ONLY_METAL
extern const host_api_t host_gl;                /* a core profile */
extern const host_api_t host_gl_compat;         /* a compatibility profile */
extern const host_api_t host_vulkan;
#endif
#ifdef HOST_DEKO3D
extern const host_api_t host_deko3d;
#endif
#ifdef HOST_METAL
extern const host_api_t host_metal;             /* Apple's, or the stand-in under metal/ */
#endif
#ifdef _WIN32
extern const host_api_t host_d3d9;
extern const host_api_t host_d3d11;
extern const host_api_t host_d3d12;
#endif

/* @pixels: four bytes each, @pitch bytes from one row to the next (negative
 * when they are stored bottom up; @pixels is the top row); @bgra: their order */
void host_picture(const void *pixels, unsigned width, unsigned height, ptrdiff_t pitch, bool bgra);

/* A message of the API's own checks: the run fails */
void host_complain(const char *text);

/* dlopen and LoadLibrary */
void *host_library(const char *name);
void *host_symbol(void *library, const char *name);

#endif
