/* mtlsim.h: a stand-in for Metal and the Objective-C runtime, for rhitest
 * off a Mac (../host_metal.c).
 *
 * mtlsim.c takes the messages Src/Graphics/RHI/rhi_metal.c sends, holds
 * them to what Metal asks of its caller - who owns an object and for how
 * long, what a pass, a pipeline state and a draw have to agree on, what has
 * to be bound and how much of it a function reads, what a copy may span -
 * and draws what comes of them in software, by running the shaders:
 * air_native.py turns the AIR in Src/Graphics/RHI/shaders/air.h, the very
 * bytes the core hands to newLibraryWithData:, into this machine's code.
 * Whether Apple's Metal takes that AIR only shows on a Mac
 * (.github/workflows/metal.yml).
 *
 * Command buffers run in the order they were committed, as late as the
 * frontend says: what one reads is read when it runs.  x86-64 only.
 *
 * It began as the stand-in of libretro-prboom and tyrquake, and has what
 * this renderer adds to theirs: several colour attachments with a write
 * mask each, depth with stencil and the stencil test, bytes set inline,
 * triangle strips, 16-bit indices, 16-bit textures with levels, copies of
 * depth and stencil.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License, version 3 or later.
 */
#ifndef MTLSIM_H
#define MTLSIM_H

#include <stddef.h>
#include <objc/runtime.h>

id MTLCreateSystemDefaultDevice(void);

/* a rule was broken: said once, counted, and the run fails */
void mtlsim_error(const char *fmt, ...);
extern unsigned mtlsim_errors;
/* 0: command buffers are checked and their copies made, but nothing is
 * rasterized, for frames nobody looks at */
extern int mtlsim_draw;
extern unsigned mtlsim_triangles, mtlsim_most_draws;
/* the GPU gets to all but the newest `lag` command buffers */
void mtlsim_advance(id queue, unsigned lag);
/* the command buffers committed on a queue that the GPU has not got to */
unsigned mtlsim_pending(id queue);
/* objects made and not yet let go of, by anyone */
unsigned mtlsim_alive(void);
/* times a command buffer was waited for, by anyone */
extern unsigned mtlsim_waits;
/* asked when a command buffer's status is: not 0, and it has not completed */
extern int (*mtlsim_busy)(void);

/* --- what air_native.py makes of the shaders (air_native.c) ------------ */
enum
{
   MTLSIM_VERTEX_INPUT = 1,  /* index: its location */
   MTLSIM_VARYING,           /* name, comps */
   MTLSIM_POSITION,
   MTLSIM_VERTEX_ID,
   MTLSIM_BUFFER,            /* index, size: what the function reads of it */
   MTLSIM_TEXTURE,           /* index */
   MTLSIM_SAMPLER,           /* index */
   MTLSIM_TARGET             /* index */
};

typedef struct mtlsim_arg
{
   int kind, index, comps;
   unsigned size;
   const char *name;
} mtlsim_arg_t;

typedef struct mtlsim_function
{
   const char *name;       /* in its library */
   const char *shader;     /* which of air.h's it is */
   int fragment;
   /* the library it is in, as the core carries it */
   unsigned lib_size, lib_hash;
   /* values 16 bytes apart, the resources' pointers, the results 16
    * bytes apart */
   void (*run)(const float *in, void *const *res, float *out);
   const mtlsim_arg_t *args, *outs;
   unsigned num_args, num_outs;
   unsigned derivatives;        /* how many calls of dfdx and dfdy there are */
} mtlsim_function_t;

extern const mtlsim_function_t mtlsim_functions[];
extern const unsigned mtlsim_num_functions;

/* called by the shaders */
void mtlsim_sample(const void *texture, const void *sampler, float u, float v, float *out);
void mtlsim_read(const void *texture, int x, int y, int level, float *out);
void mtlsim_derivative(int axis, int count, float *values);
void mtlsim_discard(void);

#endif
