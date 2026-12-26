/* mtlsim.c: see mtlsim.h. */
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mtlsim.h"

#if !defined(__x86_64__)
#error "mtlsim's objc_msgSend is written for x86-64"
#endif

typedef unsigned long nsuint;
typedef void (*imp_t)(void);

unsigned mtlsim_errors, mtlsim_triangles, mtlsim_most_draws, mtlsim_waits;
int (*mtlsim_busy)(void);
int mtlsim_draw = 1;

void mtlsim_error(const char *fmt, ...)
{
   va_list ap;
   if (mtlsim_errors++ >= 24)
      return;
   fputs("mtlsim: ", stderr);
   va_start(ap, fmt);
   vfprintf(stderr, fmt, ap);
   va_end(ap);
   fputc('\n', stderr);
}

/* --- the runtime -------------------------------------------------------- */

#define MAX_SELS 224

struct objc_selector { const char *name; unsigned index; };
static struct objc_selector sels[MAX_SELS];
static unsigned num_sels;

SEL sel_registerName(const char *name)
{
   unsigned i;
   for (i = 0; i < num_sels; i++)
      if (!strcmp(sels[i].name, name))
         return &sels[i];
   if (num_sels == MAX_SELS)
   {
      fprintf(stderr, "mtlsim: too many selectors\n");
      abort();
   }
   sels[num_sels].name  = strdup(name);
   sels[num_sels].index = num_sels;
   return &sels[num_sels++];
}

enum
{
   K_CLASS, K_POOL, K_STRING, K_DATA, K_DEVICE, K_QUEUE, K_CMD, K_BLIT, K_RENDER,
   K_BUFFER, K_TEXTURE, K_LIBRARY, K_FUNCTION, K_PSO, K_DSS, K_SAMPLER,
   K_TEXDESC, K_PSODESC, K_VTXDESC, K_DSDESC, K_SAMPDESC, K_PASSDESC, K_STENCILDESC,
   K_PART,        /* an array or an attachment inside a descriptor: its owner's */
   K_COUNT
};
static const char *const kind_name[K_COUNT] =
{
   "class", "autorelease pool", "string", "data", "device", "command queue", "command buffer",
   "blit encoder", "render encoder", "buffer", "texture", "library", "function",
   "pipeline state", "depth state", "sampler state", "texture descriptor",
   "pipeline descriptor", "vertex descriptor", "depth descriptor", "sampler descriptor",
   "pass descriptor", "stencil descriptor", "part of a descriptor"
};

typedef struct sim_class
{
   const char *name;
   imp_t imps[MAX_SELS];
} sim_class_t;

struct objc_object
{
   sim_class_t *isa;
   int kind, refs;         /* refs 0: dead */
   void (*dealloc)(id);
};

static unsigned alive;
unsigned mtlsim_alive(void) { return alive; }

static sim_class_t classes[K_COUNT];     /* instances', by kind */
#define NUM_CLASSES 9
static sim_class_t metas[NUM_CLASSES];   /* the classes' own */
static struct objc_object class_objs[NUM_CLASSES];
static const char *const class_names[NUM_CLASSES] =
{
   "NSAutoreleasePool", "NSString", "MTLTextureDescriptor", "MTLRenderPipelineDescriptor",
   "MTLVertexDescriptor", "MTLDepthStencilDescriptor", "MTLSamplerDescriptor",
   "MTLRenderPassDescriptor", "MTLStencilDescriptor"
};
static void sim_setup(void);
static int set_up;

Class objc_getClass(const char *name)
{
   unsigned i;
   sim_setup();
   for (i = 0; i < NUM_CLASSES; i++)
      if (!strcmp(class_names[i], name))
         return &class_objs[i];
   return NULL;            /* as for MTLHeapDescriptor on an old system */
}

static void *nil_imp(void) { return NULL; }

/* what objc_msgSend jumps to */
imp_t mtlsim_lookup(id obj, SEL sel)
{
   imp_t imp;
   if (!obj)
      return (imp_t)nil_imp;
   if (!obj->refs)
   {
      mtlsim_error("%s sent to a %s that was released", sel->name, kind_name[obj->kind]);
      return (imp_t)nil_imp;
   }
   imp = obj->isa->imps[sel->index];
   if (!imp)
   {
      mtlsim_error("a %s does not take %s", obj->isa->name, sel->name);
      return (imp_t)nil_imp;
   }
   return imp;
}

/* The arguments stay where the caller put them, in registers and on the
 * stack, and the method returns to the caller. */
__asm__(
   ".text\n"
   ".globl objc_msgSend\n"
   ".type objc_msgSend,@function\n"
   "objc_msgSend:\n"
   "  pushq %rbp\n"
   "  movq %rsp, %rbp\n"
   "  subq $176, %rsp\n"
   "  movq %rdi, 0(%rsp)\n"
   "  movq %rsi, 8(%rsp)\n"
   "  movq %rdx, 16(%rsp)\n"
   "  movq %rcx, 24(%rsp)\n"
   "  movq %r8, 32(%rsp)\n"
   "  movq %r9, 40(%rsp)\n"
   "  movdqu %xmm0, 48(%rsp)\n"
   "  movdqu %xmm1, 64(%rsp)\n"
   "  movdqu %xmm2, 80(%rsp)\n"
   "  movdqu %xmm3, 96(%rsp)\n"
   "  movdqu %xmm4, 112(%rsp)\n"
   "  movdqu %xmm5, 128(%rsp)\n"
   "  movdqu %xmm6, 144(%rsp)\n"
   "  movdqu %xmm7, 160(%rsp)\n"
   "  call mtlsim_lookup@PLT\n"
   "  movq 0(%rsp), %rdi\n"
   "  movq 8(%rsp), %rsi\n"
   "  movq 16(%rsp), %rdx\n"
   "  movq 24(%rsp), %rcx\n"
   "  movq 32(%rsp), %r8\n"
   "  movq 40(%rsp), %r9\n"
   "  movdqu 48(%rsp), %xmm0\n"
   "  movdqu 64(%rsp), %xmm1\n"
   "  movdqu 80(%rsp), %xmm2\n"
   "  movdqu 96(%rsp), %xmm3\n"
   "  movdqu 112(%rsp), %xmm4\n"
   "  movdqu 128(%rsp), %xmm5\n"
   "  movdqu 144(%rsp), %xmm6\n"
   "  movdqu 160(%rsp), %xmm7\n"
   "  movq %rbp, %rsp\n"
   "  popq %rbp\n"
   "  jmp *%rax\n"
   ".size objc_msgSend, .-objc_msgSend\n");

static void *obj_new(int kind, size_t size, void (*dealloc)(id))
{
   id o = (id)calloc(1, size);
   sim_setup();
   o->isa     = &classes[kind];
   o->kind    = kind;
   o->refs    = 1;
   o->dealloc = dealloc;
   alive++;
   return o;
}

static id m_retain(id o, SEL s)
{
   (void)s;
   if (o->kind != K_CLASS && o->kind != K_PART)
      o->refs++;
   return o;
}

static void m_release(id o, SEL s)
{
   (void)s;
   if (o->kind == K_CLASS || o->kind == K_PART)
      return;
   if (--o->refs)
      return;
   if (o->dealloc)
      o->dealloc(o);
   alive--;       /* the memory stays, to tell a message to the dead */
}

static id keep(void *o) { return o ? m_retain((id)o, NULL) : NULL; }
static void drop(void *o) { if (o) m_release((id)o, NULL); }

static BOOL m_responds(id o, SEL s, SEL which)
{
   (void)s;
   return o->isa->imps[which->index] != NULL;
}

/* the pools */
typedef struct { struct objc_object o; id *held; unsigned n, cap; } sim_pool_t;
static sim_pool_t *pools[16];
static unsigned num_pools;

static id autorelease(void *o)
{
   sim_pool_t *p;
   if (!num_pools)
   {
      mtlsim_error("a %s was handed out with no autorelease pool to hold it", kind_name[((id)o)->kind]);
      return (id)o;
   }
   p = pools[num_pools - 1];
   if (p->n == p->cap)
      p->held = (id *)realloc(p->held, sizeof(id) * (p->cap = p->cap * 2 + 16));
   p->held[p->n++] = (id)o;
   return (id)o;
}

static id m_autorelease(id o, SEL s) { (void)s; return autorelease(o); }

static id pool_new(id cls, SEL s)
{
   sim_pool_t *p = (sim_pool_t *)obj_new(K_POOL, sizeof(*p), NULL);
   (void)cls; (void)s;
   if (num_pools == 16)
      abort();
   pools[num_pools++] = p;
   return &p->o;
}

static void pool_drain(id o, SEL s)
{
   sim_pool_t *p = (sim_pool_t *)o;
   unsigned i;
   if (!num_pools || pools[num_pools - 1] != p)
   {
      mtlsim_error("an autorelease pool drained out of turn");
      return;
   }
   num_pools--;
   for (i = 0; i < p->n; i++)
      drop(p->held[i]);
   free(p->held);
   p->held = NULL;
   m_release(o, s);
}

typedef struct { struct objc_object o; char *text; } sim_string_t;
static void string_dealloc(id o) { free(((sim_string_t *)o)->text); }
static id string_make(const char *text)
{
   sim_string_t *st = (sim_string_t *)obj_new(K_STRING, sizeof(*st), string_dealloc);
   st->text = strdup(text);
   return autorelease(st);
}
static id string_with(id cls, SEL s, const char *text) { (void)cls; (void)s; return string_make(text); }
static const char *string_utf8(id o, SEL s) { (void)s; return ((sim_string_t *)o)->text; }
/* an error is its own description */
static id string_self(id o, SEL s) { (void)s; return o; }

typedef struct { struct objc_object o; unsigned char *bytes; size_t size; } sim_data_t;
static void data_dealloc(id o) { free(((sim_data_t *)o)->bytes); }
id dispatch_data_create(const void *buffer, size_t size, void *queue, void *destructor)
{
   sim_data_t *d = (sim_data_t *)obj_new(K_DATA, sizeof(*d), data_dealloc);
   (void)queue; (void)destructor;
   d->bytes = (unsigned char *)malloc(size);
   memcpy(d->bytes, buffer, size);
   d->size = size;
   return &d->o;
}

/* --- Metal's objects ---------------------------------------------------- */

#define FMT_R16     20
#define FMT_RGBA8   70
#define FMT_RGB10A2 90
#define FMT_RGBA16F 115
#define FMT_DEPTH32 252
#define FMT_DS      260    /* a float of depth and eight bits of stencil: kept as a float and a word */
#define STORAGE_SHARED 0
#define STORAGE_PRIVATE 2
#define STORAGE_MEMORYLESS 3
#define USAGE_READ 1
#define USAGE_TARGET 4
#define MAX_LEVELS 16

typedef struct { nsuint width, height, depth; } mtl_size_t;
typedef struct { nsuint x, y, z; } mtl_origin_t;
typedef struct { double red, green, blue, alpha; } mtl_color_t;
typedef struct { double x, y, width, height, znear, zfar; } mtl_viewport_t;

typedef struct { struct objc_object o; unsigned char *bytes; nsuint length; unsigned storage; } sim_buffer_t;
typedef struct
{
   struct objc_object o;
   unsigned w, h, format, storage, usage, levels;
   void *px;               /* bytes, packed words or floats, by format: the first level's */
   void *level[MAX_LEVELS];
} sim_texture_t;
typedef struct { struct objc_object o; unsigned format, w, h, storage, usage, levels; } sim_texdesc_t;
typedef struct { struct objc_object o; unsigned hash, size; } sim_library_t;
typedef struct { struct objc_object o; const mtlsim_function_t *f; } sim_function_t;
typedef struct
{
   struct objc_object o;
   unsigned compare, sfail, dfail, pass, read_mask, write_mask;
} sim_stencil_t;
typedef struct { struct objc_object o; unsigned compare, write; sim_stencil_t front, back; } sim_dss_t;
typedef struct { struct objc_object o; unsigned linear, repeat_s, repeat_t, mips; } sim_sampler_t;

typedef struct
{
   struct objc_object o;
   unsigned format, mask, blend, src_rgb, dst_rgb, src_a, dst_a, op_rgb, op_a;
} sim_color_t;
typedef struct { struct objc_object o; unsigned format, offset, buffer; } sim_attr_t;
typedef struct { struct objc_object o; unsigned stride, step; } sim_layout_t;   /* step 2: an instance's */
#define MAX_ATTRS 8
#define MAX_BUFFERS 4
typedef struct
{
   struct objc_object o;
   struct objc_object attrs, layouts;
   sim_attr_t attr[MAX_ATTRS];
   sim_layout_t layout[MAX_BUFFERS];
} sim_vtxdesc_t;
#define MAX_COLORS 4
typedef struct
{
   struct objc_object o;
   struct objc_object colors;
   sim_color_t color[MAX_COLORS];
   sim_function_t *vs, *fs;
   sim_vtxdesc_t *layout;
   unsigned depth_format, stencil_format;
} sim_psodesc_t;
typedef struct
{
   struct objc_object o;
   const mtlsim_function_t *vs, *fs;
   sim_color_t color[MAX_COLORS];
   unsigned depth_format, stencil_format, has_layout;
   sim_attr_t attr[MAX_ATTRS];
   sim_layout_t layout[MAX_BUFFERS];
   int link[16];           /* a fragment argument's place among the vertex results */
} sim_pso_t;
typedef struct
{
   struct objc_object o;
   sim_texture_t *tex;
   unsigned load, store, is_depth, clear_stencil;
   mtl_color_t clear;
   double clear_depth;
} sim_att_t;
typedef struct
{
   struct objc_object o;
   struct objc_object colors;
   sim_att_t color[MAX_COLORS], depth, stencil;
} sim_passdesc_t;

/* what a draw is made with */
typedef struct
{
   sim_pso_t *pso;
   sim_dss_t *dss;
   mtl_viewport_t vp;
   sim_buffer_t *vbuf[MAX_BUFFERS], *fbuf[2];
   nsuint voff[MAX_BUFFERS], foff[2];
   sim_texture_t *ftex[4];
   sim_sampler_t *fsamp[4];
   unsigned cull, winding;          /* 0 none, 1 front, 2 back; 0 clockwise */
   unsigned scissor[4], scissored;  /* x, y, width, height */
   unsigned stencil_ref;
} sim_state_t;

enum { OP_PASS, OP_DRAW, OP_BUF_TEX, OP_TEX_TEX, OP_BUF_BUF, OP_TEX_BUF };
typedef struct
{
   int kind;
   sim_state_t st;
   sim_texture_t *color[MAX_COLORS], *depth, *stencil;
   unsigned color_load[MAX_COLORS], depth_load, stencil_load, clear_stencil;
   mtl_color_t clear[MAX_COLORS];
   double clear_depth;
   unsigned tw, th;        /* the size of what the pass draws into */
   int indexed, strip, index16, option;
   nsuint count, first;
   sim_buffer_t *ibuf;
   nsuint ioff;
   sim_buffer_t *sbuf, *dbuf;
   sim_texture_t *stex, *dtex;
   nsuint soff, doff, pitch, size, instances;
   unsigned x, y, w, h, sx, sy, level;
} sim_op_t;

struct sim_queue;
typedef struct sim_cmd
{
   struct objc_object o;
   struct sim_queue *queue;
   sim_op_t *ops;
   unsigned num_ops, cap_ops;
   id *held;
   unsigned num_held, cap_held;
   int encoding, status;   /* 0 not committed, 2 committed, 4 completed */
} sim_cmd_t;
typedef struct sim_queue
{
   struct objc_object o;
   sim_cmd_t **pending;
   unsigned num_pending, cap_pending;
} sim_queue_t;
typedef struct
{
   struct objc_object o;
   sim_cmd_t *cmd;
   int ended;
   /* a render encoder's */
   sim_texture_t *color[MAX_COLORS], *depth, *stencil;
   unsigned tw, th, live;
   sim_state_t st;
} sim_encoder_t;

/* --- buffers and textures ---------------------------------------------- */

static void buffer_dealloc(id o) { free(((sim_buffer_t *)o)->bytes); ((sim_buffer_t *)o)->bytes = NULL; }
static id device_new_buffer(id dev, SEL s, nsuint length, nsuint options)
{
   sim_buffer_t *b;
   (void)dev; (void)s;
   if (!length)
   {
      mtlsim_error("a buffer of no length");
      return NULL;
   }
   b = (sim_buffer_t *)obj_new(K_BUFFER, sizeof(*b), buffer_dealloc);
   b->length  = length;
   b->storage = (unsigned)(options >> 4) & 15;
   b->bytes   = (unsigned char *)calloc(1, length);
   return &b->o;
}
static void *buffer_contents(id o, SEL s)
{
   sim_buffer_t *b = (sim_buffer_t *)o;
   (void)s;
   if (b->storage != STORAGE_SHARED)
   {
      mtlsim_error("the contents of a buffer that is the GPU's alone");
      return NULL;
   }
   return b->bytes;
}
static nsuint buffer_length(id o, SEL s) { (void)s; return ((sim_buffer_t *)o)->length; }

static unsigned texel_size(unsigned format)
{
   return format == FMT_RGBA16F ? 16 : format == FMT_DS ? 8 : format == FMT_R16 ? 2 : 4;
}
static int is_depth_format(unsigned format) { return format == FMT_DEPTH32 || format == FMT_DS; }
static void texture_dealloc(id o)
{
   sim_texture_t *t = (sim_texture_t *)o;
   unsigned i;
   for (i = 0; i < MAX_LEVELS; i++)
   {
      free(t->level[i]);
      t->level[i] = NULL;
   }
   t->px = NULL;
}
static unsigned level_size(unsigned size, unsigned level) { return size >> level ? size >> level : 1; }
static id texdesc_new(id cls, SEL s)
{
   sim_texdesc_t *d = (sim_texdesc_t *)obj_new(K_TEXDESC, sizeof(*d), NULL);
   (void)cls; (void)s;
   d->format  = FMT_RGBA8;
   d->storage = 1;         /* managed, as on a Mac */
   d->usage   = USAGE_READ;
   d->levels  = 1;
   return &d->o;
}
#define SETTER(fn, type, field) \
   static void fn(id o, SEL s, nsuint v) { (void)s; ((type *)o)->field = (unsigned)v; }
SETTER(texdesc_format, sim_texdesc_t, format)
SETTER(texdesc_width, sim_texdesc_t, w)
SETTER(texdesc_height, sim_texdesc_t, h)
SETTER(texdesc_storage, sim_texdesc_t, storage)
SETTER(texdesc_usage, sim_texdesc_t, usage)
SETTER(texdesc_levels, sim_texdesc_t, levels)

static id device_new_texture(id dev, SEL s, id desc)
{
   sim_texdesc_t *d = (sim_texdesc_t *)desc;
   sim_texture_t *t;
   (void)dev; (void)s;
   if (!d || !d->w || !d->h)
   {
      mtlsim_error("a texture of no size");
      return NULL;
   }
   if (d->format != FMT_RGBA8 && d->format != FMT_RGB10A2 && d->format != FMT_RGBA16F && d->format != FMT_DEPTH32
         && d->format != FMT_R16 && d->format != FMT_DS)
   {
      mtlsim_error("pixel format %u is not one mtlsim has", d->format);
      return NULL;
   }
   if (d->storage == STORAGE_MEMORYLESS && d->usage != USAGE_TARGET)
   {
      mtlsim_error("a texture in tile memory can only be drawn into");
      return NULL;
   }
   if (is_depth_format(d->format) && d->storage != STORAGE_PRIVATE && d->storage != STORAGE_MEMORYLESS)
   {
      mtlsim_error("a depth texture the CPU can reach");
      return NULL;
   }
   if (!d->levels || d->levels > MAX_LEVELS || (d->levels > 1 && !((d->w | d->h) >> (d->levels - 1))))
   {
      mtlsim_error("%u levels of a %ux%u texture", d->levels, d->w, d->h);
      return NULL;
   }
   if (d->levels > 1 && ((d->format != FMT_RGBA8 && d->format != FMT_R16) || (d->usage & USAGE_TARGET)))
   {
      mtlsim_error("mtlsim has levels only of RGBA8 and R16 textures that are read");
      return NULL;
   }
   t = (sim_texture_t *)obj_new(K_TEXTURE, sizeof(*t), texture_dealloc);
   t->w = d->w; t->h = d->h; t->format = d->format; t->storage = d->storage; t->usage = d->usage;
   t->levels = d->levels;
   {
      unsigned i;
      for (i = 0; i < t->levels; i++)
         t->level[i] = calloc((size_t)level_size(t->w, i) * level_size(t->h, i), texel_size(t->format));
   }
   t->px = t->level[0];
   return &t->o;
}
static nsuint texture_width(id o, SEL s) { (void)s; return ((sim_texture_t *)o)->w; }
static nsuint texture_height(id o, SEL s) { (void)s; return ((sim_texture_t *)o)->h; }
static nsuint texture_format(id o, SEL s) { (void)s; return ((sim_texture_t *)o)->format; }

static void texel_get(const sim_texture_t *t, unsigned x, unsigned y, float *c)
{
   size_t at = (size_t)y * t->w + x;
   if (t->format == FMT_R16)
   {
      c[0] = ((const uint16_t *)t->px)[at] * (1.0f / 65535.0f);
      c[1] = c[2] = 0.0f; c[3] = 1.0f;
   }
   else if (t->format == FMT_DS)
   {
      c[0] = ((const float *)t->px)[at * 2];
      c[1] = c[2] = 0.0f; c[3] = 1.0f;
   }
   else if (t->format == FMT_RGBA8)
   {
      const unsigned char *p = (const unsigned char *)t->px + at * 4;
      c[0] = p[0] * (1.0f / 255.0f); c[1] = p[1] * (1.0f / 255.0f);
      c[2] = p[2] * (1.0f / 255.0f); c[3] = p[3] * (1.0f / 255.0f);
   }
   else if (t->format == FMT_RGBA16F)
      memcpy(c, (const float *)t->px + at * 4, 16);
   else if (t->format == FMT_RGB10A2)
   {
      uint32_t p = ((const uint32_t *)t->px)[at];
      c[0] = (p & 1023) * (1.0f / 1023.0f); c[1] = ((p >> 10) & 1023) * (1.0f / 1023.0f);
      c[2] = ((p >> 20) & 1023) * (1.0f / 1023.0f); c[3] = (p >> 30) * (1.0f / 3.0f);
   }
   else
   {
      c[0] = ((const float *)t->px)[at];
      c[1] = c[2] = 0.0f; c[3] = 1.0f;
   }
}

/* a level of an RGBA8 or R16 texture */
static void texel_level(const sim_texture_t *t, unsigned level, unsigned x, unsigned y, float *c)
{
   const size_t at = (size_t)y * level_size(t->w, level) + x;
   if (t->format == FMT_R16)
   {
      c[0] = ((const uint16_t *)t->level[level])[at] * (1.0f / 65535.0f);
      c[1] = c[2] = 0.0f; c[3] = 1.0f;
   }
   else
   {
      const unsigned char *p = (const unsigned char *)t->level[level] + at * 4;
      c[0] = p[0] * (1.0f / 255.0f); c[1] = p[1] * (1.0f / 255.0f);
      c[2] = p[2] * (1.0f / 255.0f); c[3] = p[3] * (1.0f / 255.0f);
   }
}

static float unit(float v) { return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; }   /* a NaN is 0 */

static void texel_put(sim_texture_t *t, unsigned x, unsigned y, const float *c)
{
   size_t at = (size_t)y * t->w + x;
   if (t->format == FMT_RGBA8)
   {
      unsigned char *p = (unsigned char *)t->px + at * 4;
      int i;
      for (i = 0; i < 4; i++)
         p[i] = (unsigned char)(unit(c[i]) * 255.0f + 0.5f);
   }
   else if (t->format == FMT_RGBA16F)
      memcpy((float *)t->px + at * 4, c, 16);
   else
      ((uint32_t *)t->px)[at] = (uint32_t)(unit(c[0]) * 1023.0f + 0.5f)
         | (uint32_t)(unit(c[1]) * 1023.0f + 0.5f) << 10
         | (uint32_t)(unit(c[2]) * 1023.0f + 0.5f) << 20
         | (uint32_t)(unit(c[3]) * 3.0f + 0.5f) << 30;
}

/* --- shaders ------------------------------------------------------------ */

static id device_new_library(id dev, SEL s, id data, id *error)
{
   sim_data_t *d = (sim_data_t *)data;
   sim_library_t *l;
   unsigned i, hash = 2166136261u;
   size_t n;
   (void)dev; (void)s;
   for (n = 0; d && n < d->size; n++)
      hash = (hash ^ d->bytes[n]) * 16777619u;
   for (i = 0; d && i < mtlsim_num_functions; i++)
      if (mtlsim_functions[i].lib_size == d->size && mtlsim_functions[i].lib_hash == hash)
         break;
   if (!d || i == mtlsim_num_functions)
   {
      mtlsim_error("a library that is not one of Src/Graphics/RHI/shaders/air.h's: build rhitest again");
      if (error)
         *error = string_make("not a library mtlsim was built with");
      return NULL;
   }
   l = (sim_library_t *)obj_new(K_LIBRARY, sizeof(*l), NULL);
   l->hash = hash;
   l->size = (unsigned)d->size;
   return &l->o;
}

static id library_new_function(id o, SEL s, id name)
{
   sim_library_t *l = (sim_library_t *)o;
   const char *want = name ? ((sim_string_t *)name)->text : "";
   unsigned i;
   (void)s;
   for (i = 0; i < mtlsim_num_functions; i++)
      if (mtlsim_functions[i].lib_size == l->size && mtlsim_functions[i].lib_hash == l->hash
            && !strcmp(mtlsim_functions[i].name, want))
      {
         sim_function_t *f = (sim_function_t *)obj_new(K_FUNCTION, sizeof(*f), NULL);
         f->f = &mtlsim_functions[i];
         return &f->o;
      }
   return NULL;
}

/* --- descriptors -------------------------------------------------------- */

static void part_init(struct objc_object *o, sim_class_t *cls)
{
   o->isa  = cls;
   o->kind = K_PART;
   o->refs = 1;
}

static sim_class_t cls_color_array, cls_color, cls_attr_array, cls_attr, cls_layout_array, cls_layout;
static sim_class_t cls_pass_array, cls_att;

static void color_defaults(sim_color_t *c)
{
   part_init(&c->o, &cls_color);
   c->mask = 15;
   c->src_rgb = c->src_a = 1;
}

static void psodesc_dealloc(id o)
{
   sim_psodesc_t *d = (sim_psodesc_t *)o;
   drop(d->vs); drop(d->fs); drop(d->layout);
}
static id psodesc_new(id cls, SEL s)
{
   sim_psodesc_t *d = (sim_psodesc_t *)obj_new(K_PSODESC, sizeof(*d), psodesc_dealloc);
   (void)cls; (void)s;
   part_init(&d->colors, &cls_color_array);
   {
      int i;
      for (i = 0; i < MAX_COLORS; i++)
         color_defaults(&d->color[i]);
   }
   return &d->o;
}
#define OWNER(type, member, part) ((type *)((char *)(part) - offsetof(type, member)))
static id psodesc_colors(id o, SEL s) { (void)s; return &((sim_psodesc_t *)o)->colors; }
static id color_array_at(id o, SEL s, nsuint i)
{
   (void)s;
   if (i >= MAX_COLORS)
   {
      mtlsim_error("mtlsim has %d colour attachments", MAX_COLORS);
      return NULL;
   }
   return &OWNER(sim_psodesc_t, colors, o)->color[i].o;
}
#define OBJ_SETTER(fn, type, field, ftype) \
   static void fn(id o, SEL s, id v) \
   { ftype **f = &((type *)o)->field; (void)s; keep(v); drop(*f); *f = (ftype *)v; }
OBJ_SETTER(psodesc_vs, sim_psodesc_t, vs, sim_function_t)
OBJ_SETTER(psodesc_fs, sim_psodesc_t, fs, sim_function_t)
OBJ_SETTER(psodesc_layout, sim_psodesc_t, layout, sim_vtxdesc_t)
SETTER(psodesc_depth, sim_psodesc_t, depth_format)
SETTER(psodesc_stencil, sim_psodesc_t, stencil_format)
SETTER(color_format, sim_color_t, format)
SETTER(color_mask, sim_color_t, mask)
SETTER(color_src_rgb, sim_color_t, src_rgb)
SETTER(color_dst_rgb, sim_color_t, dst_rgb)
SETTER(color_src_a, sim_color_t, src_a)
SETTER(color_dst_a, sim_color_t, dst_a)
SETTER(color_op_rgb, sim_color_t, op_rgb)
SETTER(color_op_a, sim_color_t, op_a)
static void color_blend(id o, SEL s, BOOL v) { (void)s; ((sim_color_t *)o)->blend = v != 0; }

static id vtxdesc_make(id cls, SEL s)
{
   sim_vtxdesc_t *d = (sim_vtxdesc_t *)obj_new(K_VTXDESC, sizeof(*d), NULL);
   int i;
   (void)cls; (void)s;
   part_init(&d->attrs, &cls_attr_array);
   part_init(&d->layouts, &cls_layout_array);
   for (i = 0; i < MAX_ATTRS; i++)
      part_init(&d->attr[i].o, &cls_attr);
   for (i = 0; i < MAX_BUFFERS; i++)
      part_init(&d->layout[i].o, &cls_layout);
   return autorelease(d);
}
static id vtxdesc_attrs(id o, SEL s) { (void)s; return &((sim_vtxdesc_t *)o)->attrs; }
static id vtxdesc_layouts(id o, SEL s) { (void)s; return &((sim_vtxdesc_t *)o)->layouts; }
static id attr_array_at(id o, SEL s, nsuint i)
{
   (void)s;
   return i < MAX_ATTRS ? &OWNER(sim_vtxdesc_t, attrs, o)->attr[i].o : NULL;
}
static id layout_array_at(id o, SEL s, nsuint i)
{
   (void)s;
   return i < MAX_BUFFERS ? &OWNER(sim_vtxdesc_t, layouts, o)->layout[i].o : NULL;
}
SETTER(attr_format, sim_attr_t, format)
SETTER(attr_offset, sim_attr_t, offset)
SETTER(attr_buffer, sim_attr_t, buffer)
SETTER(layout_stride, sim_layout_t, stride)
SETTER(layout_step, sim_layout_t, step)

static void stencil_defaults(sim_stencil_t *st)
{
   st->compare    = 7;
   st->sfail      = st->dfail = st->pass = 0;
   st->read_mask  = 0xFFFFFFFFu;
   st->write_mask = 0xFFFFFFFFu;
}
static id stencildesc_new(id cls, SEL s)
{
   sim_stencil_t *d = (sim_stencil_t *)obj_new(K_STENCILDESC, sizeof(*d), NULL);
   (void)cls; (void)s;
   stencil_defaults(d);
   return &d->o;
}
SETTER(stencildesc_compare, sim_stencil_t, compare)
SETTER(stencildesc_sfail, sim_stencil_t, sfail)
SETTER(stencildesc_dfail, sim_stencil_t, dfail)
SETTER(stencildesc_pass, sim_stencil_t, pass)
static void stencildesc_read(id o, SEL s, uint32_t v) { (void)s; ((sim_stencil_t *)o)->read_mask = v; }
static void stencildesc_write(id o, SEL s, uint32_t v) { (void)s; ((sim_stencil_t *)o)->write_mask = v; }

static id dsdesc_new(id cls, SEL s)
{
   sim_dss_t *d = (sim_dss_t *)obj_new(K_DSDESC, sizeof(*d), NULL);
   (void)cls; (void)s;
   d->compare = 7;
   stencil_defaults(&d->front);
   stencil_defaults(&d->back);
   return &d->o;
}
SETTER(dsdesc_compare, sim_dss_t, compare)
static void dsdesc_write(id o, SEL s, BOOL v) { (void)s; ((sim_dss_t *)o)->write = v != 0; }
/* the descriptor copies what it is given: nil is the default */
static void stencil_copy(sim_stencil_t *to, id from)
{
   const sim_stencil_t *f = (const sim_stencil_t *)from;
   if (!f)
      stencil_defaults(to);
   else
   {
      to->compare = f->compare; to->sfail = f->sfail; to->dfail = f->dfail; to->pass = f->pass;
      to->read_mask = f->read_mask; to->write_mask = f->write_mask;
   }
}
static void dsdesc_front(id o, SEL s, id v) { (void)s; stencil_copy(&((sim_dss_t *)o)->front, v); }
static void dsdesc_back(id o, SEL s, id v) { (void)s; stencil_copy(&((sim_dss_t *)o)->back, v); }
static int stencil_used(const sim_stencil_t *st)
{
   return st->compare != 7 || st->sfail || st->dfail || st->pass;
}
static id device_new_dss(id dev, SEL s, id desc)
{
   sim_dss_t *d = (sim_dss_t *)obj_new(K_DSS, sizeof(*d), NULL);
   const sim_dss_t *from = (const sim_dss_t *)desc;
   (void)dev; (void)s;
   d->compare = from->compare;
   d->write   = from->write;
   stencil_copy(&d->front, (id)&from->front);
   stencil_copy(&d->back, (id)&from->back);
   if (d->compare > 7 || d->front.compare > 7 || d->back.compare > 7)
      mtlsim_error("a comparison that is none of Metal's");
   if (d->front.sfail > 7 || d->front.dfail > 7 || d->front.pass > 7 || d->back.sfail > 7 || d->back.dfail > 7
         || d->back.pass > 7)
      mtlsim_error("a stencil operation that is none of Metal's");
   if (memcmp(&d->front.compare, &d->back.compare, sizeof(unsigned) * 6))
      mtlsim_error("mtlsim has one stencil state for both faces");
   return &d->o;
}

static id sampdesc_new(id cls, SEL s)
{
   (void)cls; (void)s;
   return (id)obj_new(K_SAMPDESC, sizeof(sim_sampler_t), NULL);
}
static void sampdesc_min(id o, SEL s, nsuint v) { (void)s; ((sim_sampler_t *)o)->linear = (((sim_sampler_t *)o)->linear & 2) | (v == 1); }
static void sampdesc_mag(id o, SEL s, nsuint v) { (void)s; ((sim_sampler_t *)o)->linear = (((sim_sampler_t *)o)->linear & 1) | (v == 1 ? 2 : 0); }
static void sampdesc_mip(id o, SEL s, nsuint v) { (void)s; ((sim_sampler_t *)o)->mips = v != 0; }
static void sampdesc_s(id o, SEL s, nsuint v) { (void)s; ((sim_sampler_t *)o)->repeat_s = v == 2; }
static void sampdesc_t(id o, SEL s, nsuint v) { (void)s; ((sim_sampler_t *)o)->repeat_t = v == 2; }
static id device_new_sampler(id dev, SEL s, id desc)
{
   sim_sampler_t *d = (sim_sampler_t *)obj_new(K_SAMPLER, sizeof(*d), NULL);
   const sim_sampler_t *from = (const sim_sampler_t *)desc;
   (void)dev; (void)s;
   if (from->linear == 1 || from->linear == 2)
      mtlsim_error("mtlsim filters a texture one way, smaller or larger");
   d->linear = from->linear != 0;
   d->repeat_s = from->repeat_s;
   d->repeat_t = from->repeat_t;
   d->mips = from->mips;
   return &d->o;
}

static void passdesc_dealloc(id o)
{
   sim_passdesc_t *d = (sim_passdesc_t *)o;
   int i;
   for (i = 0; i < MAX_COLORS; i++)
      drop(d->color[i].tex);
   drop(d->depth.tex); drop(d->stencil.tex);
}
static id passdesc_make(id cls, SEL s)
{
   sim_passdesc_t *d = (sim_passdesc_t *)obj_new(K_PASSDESC, sizeof(*d), passdesc_dealloc);
   (void)cls; (void)s;
   part_init(&d->colors, &cls_pass_array);
   {
      int i;
      for (i = 0; i < MAX_COLORS; i++)
      {
         part_init(&d->color[i].o, &cls_att);
         d->color[i].store = 1;
      }
   }
   part_init(&d->depth.o, &cls_att);
   part_init(&d->stencil.o, &cls_att);
   d->depth.is_depth = 1;
   d->depth.load = 2;
   d->depth.clear_depth = 1.0;
   d->stencil.is_depth = 2;
   d->stencil.load = 2;
   return autorelease(d);
}
static id passdesc_colors(id o, SEL s) { (void)s; return &((sim_passdesc_t *)o)->colors; }
static id passdesc_depth(id o, SEL s) { (void)s; return &((sim_passdesc_t *)o)->depth.o; }
static id passdesc_stencil(id o, SEL s) { (void)s; return &((sim_passdesc_t *)o)->stencil.o; }
static id pass_array_at(id o, SEL s, nsuint i)
{
   (void)s;
   return i >= MAX_COLORS ? NULL : &OWNER(sim_passdesc_t, colors, o)->color[i].o;
}
OBJ_SETTER(att_texture, sim_att_t, tex, sim_texture_t)
SETTER(att_load, sim_att_t, load)
SETTER(att_store, sim_att_t, store)
static void att_clear(id o, SEL s, mtl_color_t c) { (void)s; ((sim_att_t *)o)->clear = c; }
static void att_clear_depth(id o, SEL s, double d) { (void)s; ((sim_att_t *)o)->clear_depth = d; }
static void att_clear_stencil(id o, SEL s, uint32_t v) { (void)s; ((sim_att_t *)o)->clear_stencil = v; }

/* --- pipeline states ---------------------------------------------------- */

static int attr_comps(unsigned format)
{
   switch (format)
   {
      case 9:  return 4;   /* uchar4 normalized */
      case 28: return 1;   /* floats */
      case 29: return 2;
      case 30: return 3;
      case 31: return 4;
      default: break;
   }
   return 0;
}

static id device_new_pso(id dev, SEL s, id desc, id *error)
{
   sim_psodesc_t *d = (sim_psodesc_t *)desc;
   sim_pso_t *p;
   const mtlsim_function_t *vs = d->vs ? d->vs->f : NULL, *fs = d->fs ? d->fs->f : NULL;
   char why[160];
   unsigned i, j;
   int link[16];
   (void)dev; (void)s;
   why[0] = 0;
   if (!vs || vs->fragment || !fs || !fs->fragment)
      snprintf(why, sizeof(why), "a pipeline state needs a vertex and a fragment function");
   else if (d->depth_format && !is_depth_format(d->depth_format))
      snprintf(why, sizeof(why), "depth format %u cannot be drawn into", d->depth_format);
   else if (d->stencil_format && d->stencil_format != FMT_DS)
      snprintf(why, sizeof(why), "stencil format %u has no stencil", d->stencil_format);
   else if (d->stencil_format && d->depth_format && d->depth_format != d->stencil_format)
      snprintf(why, sizeof(why), "depth and stencil of two formats, %u and %u", d->depth_format, d->stencil_format);
   for (i = 0; !why[0] && i < MAX_COLORS; i++)
      if (d->color[i].format && d->color[i].format != FMT_RGBA8 && d->color[i].format != FMT_RGB10A2
            && d->color[i].format != FMT_RGBA16F)
         snprintf(why, sizeof(why), "colour format %u cannot be drawn into", d->color[i].format);
   for (i = 0; !why[0] && i < fs->num_outs; i++)
      if (fs->outs[i].kind == MTLSIM_TARGET && fs->outs[i].index >= MAX_COLORS)
         snprintf(why, sizeof(why), "%s writes colour %d", fs->shader, fs->outs[i].index);
   for (i = 0; !why[0] && i < vs->num_args; i++)
   {
      const mtlsim_arg_t *a = &vs->args[i];
      if (a->kind != MTLSIM_VERTEX_INPUT)
         continue;
      if (!d->layout || a->index >= MAX_ATTRS || !attr_comps(d->layout->attr[a->index].format))
         snprintf(why, sizeof(why), "%s reads attribute %d, which the vertex descriptor does not have",
               vs->shader, a->index);
      else if (d->layout->attr[a->index].buffer >= MAX_BUFFERS
            || !d->layout->layout[d->layout->attr[a->index].buffer].stride)
         snprintf(why, sizeof(why), "attribute %d is in a buffer with no stride", a->index);
   }
   for (i = 0; !why[0] && i < fs->num_args; i++)
   {
      const mtlsim_arg_t *a = &fs->args[i];
      link[i] = -1;
      if (a->kind != MTLSIM_VARYING)
         continue;
      for (j = 0; j < vs->num_outs; j++)
         if (vs->outs[j].kind == MTLSIM_VARYING && !strcmp(vs->outs[j].name, a->name)
               && vs->outs[j].comps == a->comps)
            link[i] = (int)j;
      if (link[i] < 0)
         snprintf(why, sizeof(why), "%s reads %s, which %s does not write", fs->shader, a->name, vs->shader);
   }
   if (why[0])
   {
      if (error)
         *error = string_make(why);
      return NULL;
   }
   p = (sim_pso_t *)obj_new(K_PSO, sizeof(*p), NULL);
   p->vs = vs;
   p->fs = fs;
   memcpy(p->color, d->color, sizeof(p->color));
   p->depth_format = d->depth_format;
   p->stencil_format = d->stencil_format;
   memcpy(p->link, link, sizeof(link));
   if (d->layout)
   {
      p->has_layout = 1;
      memcpy(p->attr, d->layout->attr, sizeof(p->attr));
      memcpy(p->layout, d->layout->layout, sizeof(p->layout));
   }
   for (i = 0; i < MAX_COLORS; i++)
      if (p->color[i].blend && (p->color[i].src_rgb > 5 || p->color[i].dst_rgb > 5 || p->color[i].src_a > 5
               || p->color[i].dst_a > 5 || p->color[i].op_rgb || (p->color[i].op_a && p->color[i].op_a != 4)))
         mtlsim_error("a blend mtlsim does not have");
   return &p->o;
}

/* --- command buffers ---------------------------------------------------- */

static void cmd_hold(sim_cmd_t *c, void *o)
{
   if (!o)
      return;
   if (c->num_held == c->cap_held)
      c->held = (id *)realloc(c->held, sizeof(id) * (c->cap_held = c->cap_held * 2 + 64));
   c->held[c->num_held++] = keep(o);
}

static sim_op_t *cmd_op(sim_cmd_t *c, int kind)
{
   sim_op_t *op;
   if (c->num_ops == c->cap_ops)
      c->ops = (sim_op_t *)realloc(c->ops, sizeof(sim_op_t) * (c->cap_ops = c->cap_ops * 2 + 64));
   op = &c->ops[c->num_ops++];
   memset(op, 0, sizeof(*op));
   op->kind = kind;
   return op;
}

static void cmd_done(sim_cmd_t *c)
{
   unsigned i;
   for (i = 0; i < c->num_held; i++)
      drop(c->held[i]);
   free(c->held); free(c->ops);
   c->held = NULL; c->ops = NULL;
   c->num_held = c->num_ops = c->cap_held = c->cap_ops = 0;
}
static void cmd_dealloc(id o) { cmd_done((sim_cmd_t *)o); }

static id queue_command_buffer(id o, SEL s)
{
   sim_cmd_t *c = (sim_cmd_t *)obj_new(K_CMD, sizeof(*c), cmd_dealloc);
   (void)s;
   c->queue = (sim_queue_t *)o;
   return autorelease(c);
}
static id device_new_queue(id dev, SEL s)
{
   (void)dev; (void)s;
   return (id)obj_new(K_QUEUE, sizeof(sim_queue_t), NULL);
}

static sim_cmd_t *enc_begin(id cmd, const char *what)
{
   sim_cmd_t *c = (sim_cmd_t *)cmd;
   if (c->status)
      mtlsim_error("%s on a command buffer that was committed", what);
   if (c->encoding)
      mtlsim_error("%s while another encoder of the command buffer is open", what);
   c->encoding = 1;
   return c;
}
static int enc_open(sim_encoder_t *e, const char *what)
{
   if (e->ended)
      mtlsim_error("%s on an encoder that has ended", what);
   return !e->ended;
}
static void enc_end(id o, SEL s)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (enc_open(e, "endEncoding"))
      e->cmd->encoding = 0;
   e->ended = 1;
}
static void enc_dealloc(id o)
{
   if (!((sim_encoder_t *)o)->ended)
      mtlsim_error("an encoder let go of before endEncoding");
}

static id cmd_blit(id cmd, SEL s)
{
   sim_encoder_t *e = (sim_encoder_t *)obj_new(K_BLIT, sizeof(*e), enc_dealloc);
   (void)s;
   e->cmd = enc_begin(cmd, "blitCommandEncoder");
   return autorelease(e);
}

static int blit_texture_ok(const sim_texture_t *t, const char *what)
{
   if (!t)
      mtlsim_error("%s: no texture", what);
   else if (t->storage == STORAGE_MEMORYLESS)
      mtlsim_error("%s: a texture in tile memory", what);
   else if (t->format == FMT_DEPTH32)
      mtlsim_error("%s: mtlsim copies depth only with its stencil", what);
   else
      return 1;
   return 0;
}

static void blit_buf_tex(id o, SEL s, id src, nsuint soff, nsuint pitch, nsuint image,
      mtl_size_t size, id dst, nsuint slice, nsuint level, mtl_origin_t at)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_buffer_t *b = (sim_buffer_t *)src;
   sim_texture_t *t = (sim_texture_t *)dst;
   sim_op_t *op;
   (void)s;
   if (!enc_open(e, "a copy") || !blit_texture_ok(t, "a copy to a texture"))
      return;
   if (t->format == FMT_DS)
   {
      mtlsim_error("a copy from a buffer into depth and stencil");
      return;
   }
   if (!b || slice || level >= t->levels || at.z || size.depth != 1 || !size.width || !size.height
         || at.x + size.width > level_size(t->w, (unsigned)level)
         || at.y + size.height > level_size(t->h, (unsigned)level))
   {
      mtlsim_error("a copy to a texture outside it: %lux%lu at %lu,%lu of level %lu of %ux%u", size.width,
            size.height, at.x, at.y, level, t->w, t->h);
      return;
   }
   if (pitch < size.width * texel_size(t->format) || pitch % texel_size(t->format)
         || image < pitch * size.height
         || soff + pitch * (size.height - 1) + size.width * texel_size(t->format) > b->length)
   {
      mtlsim_error("a copy to a texture from outside its buffer, or at a pitch that does not fit");
      return;
   }
   op = cmd_op(e->cmd, OP_BUF_TEX);
   op->sbuf = b; op->dtex = t; op->soff = soff; op->pitch = pitch; op->level = (unsigned)level;
   op->x = (unsigned)at.x; op->y = (unsigned)at.y; op->w = (unsigned)size.width; op->h = (unsigned)size.height;
   cmd_hold(e->cmd, b); cmd_hold(e->cmd, t);
}

static void blit_tex_tex(id o, SEL s, id src, nsuint sslice, nsuint slevel, mtl_origin_t from,
      mtl_size_t size, id dst, nsuint dslice, nsuint dlevel, mtl_origin_t at)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_texture_t *a = (sim_texture_t *)src, *b = (sim_texture_t *)dst;
   sim_op_t *op;
   (void)s;
   if (!enc_open(e, "a copy") || !blit_texture_ok(a, "a copy from a texture")
         || !blit_texture_ok(b, "a copy to a texture"))
      return;
   if (a->format != b->format)
   {
      mtlsim_error("a copy between textures of formats %u and %u", a->format, b->format);
      return;
   }
   if (a == b || sslice || slevel || dslice || dlevel || size.depth != 1 || !size.width || !size.height
         || from.x + size.width > a->w || from.y + size.height > a->h
         || at.x + size.width > b->w || at.y + size.height > b->h)
   {
      mtlsim_error("a copy between textures outside them");
      return;
   }
   op = cmd_op(e->cmd, OP_TEX_TEX);
   op->stex = a; op->dtex = b;
   op->sx = (unsigned)from.x; op->sy = (unsigned)from.y;
   op->x = (unsigned)at.x; op->y = (unsigned)at.y; op->w = (unsigned)size.width; op->h = (unsigned)size.height;
   cmd_hold(e->cmd, a); cmd_hold(e->cmd, b);
}

static void blit_buf_buf(id o, SEL s, id src, nsuint soff, id dst, nsuint doff, nsuint size)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_buffer_t *a = (sim_buffer_t *)src, *b = (sim_buffer_t *)dst;
   sim_op_t *op;
   (void)s;
   if (!enc_open(e, "a copy"))
      return;
   if (!a || !b || !size || soff + size > a->length || doff + size > b->length)
   {
      mtlsim_error("a copy between buffers outside them");
      return;
   }
   if ((soff | doff | size) & 3)
   {
      mtlsim_error("a copy between buffers not in units of 4 bytes");    /* a Mac's rule */
      return;
   }
   if (a == b)
   {
      mtlsim_error("a copy from a buffer to itself");
      return;
   }
   op = cmd_op(e->cmd, OP_BUF_BUF);
   op->sbuf = a; op->dbuf = b; op->soff = soff; op->doff = doff; op->size = size;
   cmd_hold(e->cmd, a); cmd_hold(e->cmd, b);
}

static void blit_tex_buf_how(id o, SEL s, id src, nsuint slice, nsuint level, mtl_origin_t from,
      mtl_size_t size, id dst, nsuint doff, nsuint pitch, nsuint image, nsuint option)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_texture_t *t = (sim_texture_t *)src;
   sim_buffer_t *b = (sim_buffer_t *)dst;
   sim_op_t *op;
   unsigned bytes;
   (void)s; (void)image;
   if (!enc_open(e, "a copy") || !blit_texture_ok(t, "a copy from a texture"))
      return;
   /* of depth and stencil one is copied at a time, and said which */
   if ((t->format == FMT_DS) != (option == 1 || option == 2) || option > 2)
   {
      mtlsim_error("a copy from a texture of format %u to a buffer with option %lu", t->format, option);
      return;
   }
   bytes = option == 1 ? 4 : option == 2 ? 1 : texel_size(t->format);
   if (!b || slice || level || !size.width || !size.height || size.depth != 1
         || from.x + size.width > t->w || from.y + size.height > t->h
         || pitch < size.width * bytes || pitch % bytes
         || doff + pitch * (size.height - 1) + size.width * bytes > b->length)
   {
      mtlsim_error("a copy from a texture outside it or its buffer");
      return;
   }
   op = cmd_op(e->cmd, OP_TEX_BUF);
   op->stex = t; op->dbuf = b; op->doff = doff; op->pitch = pitch; op->option = (int)option;
   op->sx = (unsigned)from.x; op->sy = (unsigned)from.y; op->w = (unsigned)size.width; op->h = (unsigned)size.height;
   cmd_hold(e->cmd, t); cmd_hold(e->cmd, b);
}
static void blit_tex_buf(id o, SEL s, id src, nsuint slice, nsuint level, mtl_origin_t from,
      mtl_size_t size, id dst, nsuint doff, nsuint pitch, nsuint image)
{
   blit_tex_buf_how(o, s, src, slice, level, from, size, dst, doff, pitch, image, 0);
}

/* --- the render encoder ------------------------------------------------- */

static id cmd_render(id cmd, SEL s, id desc)
{
   sim_passdesc_t *d = (sim_passdesc_t *)desc;
   sim_encoder_t *e = (sim_encoder_t *)obj_new(K_RENDER, sizeof(*e), enc_dealloc);
   const sim_texture_t *first = NULL;
   sim_op_t *op;
   unsigned i;
   int ok = 1;
   (void)s;
   e->cmd = enc_begin(cmd, "renderCommandEncoderWithDescriptor:");
   autorelease(e);
   if (!d)
   {
      mtlsim_error("a pass with no descriptor");
      return &e->o;
   }
   for (i = 0; i < MAX_COLORS + 2; i++)
   {
      const sim_att_t *a = i < MAX_COLORS ? &d->color[i] : i == MAX_COLORS ? &d->depth : &d->stencil;
      const sim_texture_t *t = a->tex;
      if (!t)
         continue;
      if (!first)
         first = t;
      if (!(t->usage & USAGE_TARGET))
         mtlsim_error("a pass into a texture that was not made to be drawn into"), ok = 0;
      if (t->w != first->w || t->h != first->h)
         mtlsim_error("a pass into textures of two sizes"), ok = 0;
      if (i < MAX_COLORS && is_depth_format(t->format))
         mtlsim_error("a pass with a depth texture for its colour"), ok = 0;
      if (i == MAX_COLORS && !is_depth_format(t->format))
         mtlsim_error("a pass whose depth is not a depth texture"), ok = 0;
      if (i == MAX_COLORS + 1 && t->format != FMT_DS)
         mtlsim_error("a pass whose stencil is a texture with none"), ok = 0;
      if (i == MAX_COLORS + 1 && d->depth.tex && d->depth.tex->format == FMT_DS && d->depth.tex != t)
         mtlsim_error("a pass whose depth and stencil are two textures of the one format"), ok = 0;
      if (t->storage == STORAGE_MEMORYLESS && (a->load == 1 || a->store != 0))
         mtlsim_error("a pass that loads or stores what is in tile memory"), ok = 0;
      if (a->load > 2 || a->store > 1)
         mtlsim_error("a load or store action mtlsim does not have"), ok = 0;
   }
   if (!first)
      mtlsim_error("a pass with nothing to draw into"), ok = 0;
   if (!ok)
      return &e->o;
   e->live = 1;
   e->tw = first->w;
   e->th = first->h;
   for (i = 0; i < MAX_COLORS; i++)
      e->color[i] = d->color[i].tex;
   e->depth   = d->depth.tex;
   e->stencil = d->stencil.tex;
   e->st.vp.width  = e->tw;
   e->st.vp.height = e->th;
   e->st.vp.zfar   = 1.0;
   op = cmd_op(e->cmd, OP_PASS);
   op->tw = e->tw; op->th = e->th;
   for (i = 0; i < MAX_COLORS; i++)
   {
      op->color[i] = e->color[i];
      op->color_load[i] = d->color[i].load;
      op->clear[i] = d->color[i].clear;
      cmd_hold(e->cmd, e->color[i]);
      /* what is not stored is not there afterwards: mtlsim keeps it, and says so here */
      if (e->color[i] && d->color[i].store != 1)
         mtlsim_error("a pass that does not store its colour");
   }
   op->depth = e->depth; op->stencil = e->stencil;
   op->depth_load = d->depth.load; op->stencil_load = d->stencil.load;
   op->clear_depth = d->depth.clear_depth; op->clear_stencil = d->stencil.clear_stencil;
   cmd_hold(e->cmd, e->depth); cmd_hold(e->cmd, e->stencil);
   return &e->o;
}

static void render_pso(id o, SEL s, id v)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_pso_t *p = (sim_pso_t *)v;
   unsigned i;
   (void)s;
   if (!enc_open(e, "setRenderPipelineState:") || !e->live)
      return;
   if (!p)
   {
      mtlsim_error("no pipeline state");
      return;
   }
   for (i = 0; i < MAX_COLORS; i++)
      if (p->color[i].format != (e->color[i] ? e->color[i]->format : 0))
      {
         mtlsim_error("a pipeline state for colour format %u in a pass with %u at %u", p->color[i].format,
               e->color[i] ? e->color[i]->format : 0, i);
         return;
      }
   if (p->depth_format != (e->depth ? e->depth->format : 0))
      mtlsim_error("a pipeline state for depth format %u in a pass with %u", p->depth_format,
            e->depth ? e->depth->format : 0);
   else if (p->stencil_format != (e->stencil ? e->stencil->format : 0))
      mtlsim_error("a pipeline state for stencil format %u in a pass with %u", p->stencil_format,
            e->stencil ? e->stencil->format : 0);
   else
      e->st.pso = p;
}
static void render_dss(id o, SEL s, id v) { (void)s; ((sim_encoder_t *)o)->st.dss = (sim_dss_t *)v; }
static void render_stencil_ref(id o, SEL s, uint32_t v) { (void)s; ((sim_encoder_t *)o)->st.stencil_ref = v; }
static void render_viewport(id o, SEL s, mtl_viewport_t vp)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (!e->live)
      return;
   /* it may reach outside of what is drawn into, which then cuts it */
   if (!(vp.width > 0.0) || !(vp.height > 0.0) || !(fabs(vp.x) < 1e6) || !(fabs(vp.y) < 1e6)
         || vp.znear < 0.0 || vp.zfar > 1.0)
      mtlsim_error("a viewport of no size, or of a depth outside 0 to 1: %gx%g at %g,%g", vp.width, vp.height,
            vp.x, vp.y);
   e->st.vp = vp;
}
typedef struct { nsuint x, y, width, height; } mtl_rect_t;
static void render_scissor(id o, SEL s, mtl_rect_t r)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (!e->live)
      return;
   if (!r.width || !r.height || r.x + r.width > e->tw || r.y + r.height > e->th)
   {
      mtlsim_error("a scissor rectangle of no size, or outside what is drawn into: %lux%lu at %lu,%lu of %ux%u",
            r.width, r.height, r.x, r.y, e->tw, e->th);
      return;
   }
   e->st.scissor[0] = (unsigned)r.x; e->st.scissor[1] = (unsigned)r.y;
   e->st.scissor[2] = (unsigned)r.width; e->st.scissor[3] = (unsigned)r.height;
   e->st.scissored  = 1;
}
static void render_cull(id o, SEL s, nsuint v)
{
   (void)s;
   if (v > 2)
      mtlsim_error("cull mode %lu", v);
   else
      ((sim_encoder_t *)o)->st.cull = (unsigned)v;
}
static void render_winding(id o, SEL s, nsuint v) { (void)s; ((sim_encoder_t *)o)->st.winding = v != 0; }
static void render_vbuf(id o, SEL s, id b, nsuint off, nsuint i)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (i >= MAX_BUFFERS || !b || off >= ((sim_buffer_t *)b)->length)
   {
      mtlsim_error("setVertexBuffer: nothing, or past its end, or index %lu", i);
      return;
   }
   e->st.vbuf[i] = (sim_buffer_t *)b;
   e->st.voff[i] = off;
}
static void render_voff(id o, SEL s, nsuint off, nsuint i)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (i >= MAX_BUFFERS || !e->st.vbuf[i] || off >= e->st.vbuf[i]->length)
      mtlsim_error("setVertexBufferOffset: with no buffer there, or past its end");
   else
      e->st.voff[i] = off;
}
static void render_fbuf(id o, SEL s, id b, nsuint off, nsuint i)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (i >= 2 || !b || off >= ((sim_buffer_t *)b)->length)
   {
      mtlsim_error("setFragmentBuffer: nothing, or past its end, or index %lu", i);
      return;
   }
   e->st.fbuf[i] = (sim_buffer_t *)b;
   e->st.foff[i] = off;
}
static void render_foff(id o, SEL s, nsuint off, nsuint i)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (i >= 2 || !e->st.fbuf[i] || off >= e->st.fbuf[i]->length)
      mtlsim_error("setFragmentBufferOffset: with no buffer there, or past its end");
   else
      e->st.foff[i] = off;
}
/* Bytes Metal copies: a buffer of the command buffer's own */
static sim_buffer_t *bytes_buffer(sim_encoder_t *e, const void *bytes, nsuint length)
{
   sim_buffer_t *b;
   if (!bytes || !length || length > 4096)
   {
      mtlsim_error("%lu bytes set inline: none, or more than the 4096 Metal copies", length);
      return NULL;
   }
   b = (sim_buffer_t *)obj_new(K_BUFFER, sizeof(*b), buffer_dealloc);
   b->length  = length;
   b->storage = STORAGE_PRIVATE;
   b->bytes   = (unsigned char *)malloc(length);
   memcpy(b->bytes, bytes, length);
   cmd_hold(e->cmd, b);
   drop(b);
   return b;
}
static void render_vbytes(id o, SEL s, const void *bytes, nsuint length, nsuint i)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_buffer_t *b;
   (void)s;
   if (!enc_open(e, "setVertexBytes:") || i >= MAX_BUFFERS || !(b = bytes_buffer(e, bytes, length)))
      return;
   e->st.vbuf[i] = b;
   e->st.voff[i] = 0;
}
static void render_fbytes(id o, SEL s, const void *bytes, nsuint length, nsuint i)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_buffer_t *b;
   (void)s;
   if (!enc_open(e, "setFragmentBytes:") || i >= 2 || !(b = bytes_buffer(e, bytes, length)))
      return;
   e->st.fbuf[i] = b;
   e->st.foff[i] = 0;
}
static void render_ftex(id o, SEL s, id t, nsuint i)
{
   (void)s;
   if (i < 4)
      ((sim_encoder_t *)o)->st.ftex[i] = (sim_texture_t *)t;
}
static void render_fsamp(id o, SEL s, id t, nsuint i)
{
   (void)s;
   if (i < 4)
      ((sim_encoder_t *)o)->st.fsamp[i] = (sim_sampler_t *)t;
}

/* what the functions of the draw's pipeline state read is there */
static int draw_ok(sim_encoder_t *e)
{
   const sim_state_t *st = &e->st;
   const mtlsim_function_t *fn[2];
   unsigned i, k, c;
   if (!e->live)
      return 0;
   if (!st->pso)
   {
      mtlsim_error("a draw with no pipeline state");
      return 0;
   }
   if (e->depth && !st->dss)
   {
      mtlsim_error("a draw into a pass with depth and no depth state set");
      return 0;
   }
   if (st->dss && !e->depth && (st->dss->compare != 7 || st->dss->write))
   {
      mtlsim_error("a draw that tests or writes depth in a pass with none");
      return 0;
   }
   if (st->dss && !e->stencil && stencil_used(&st->dss->front))
   {
      mtlsim_error("a draw that tests or writes stencil in a pass with none");
      return 0;
   }
   fn[0] = st->pso->vs;
   fn[1] = st->pso->fs;
   for (k = 0; k < 2; k++)
      for (i = 0; i < fn[k]->num_args; i++)
      {
         const mtlsim_arg_t *a = &fn[k]->args[i];
         if (a->kind == MTLSIM_BUFFER)
         {
            const sim_buffer_t *b = k ? st->fbuf[a->index] : st->vbuf[a->index];
            nsuint off = k ? st->foff[a->index] : st->voff[a->index];
            if (!b || off + a->size > b->length)
            {
               mtlsim_error("%s reads %u bytes of buffer %d: %s", fn[k]->shader, a->size, a->index,
                     b ? "there are fewer from its offset" : "none is set");
               return 0;
            }
            if (off & 15)
            {
               mtlsim_error("%s: buffer %d at an offset that is no multiple of 16", fn[k]->shader, a->index);
               return 0;
            }
         }
         else if (a->kind == MTLSIM_TEXTURE)
         {
            const sim_texture_t *t = st->ftex[a->index];
            int target = 0;
            for (c = 0; t && c < MAX_COLORS; c++)
               if (t == e->color[c])
                  target = 1;
            if (!t || !(t->usage & USAGE_READ) || is_depth_format(t->format) || target)
            {
               mtlsim_error("%s reads texture %d: %s", fn[k]->shader, a->index, !t ? "none is set"
                     : target ? "it is what the pass draws into" : "it was not made to be read");
               return 0;
            }
         }
         else if (a->kind == MTLSIM_SAMPLER && !st->fsamp[a->index])
         {
            mtlsim_error("%s reads sampler %d: none is set", fn[k]->shader, a->index);
            return 0;
         }
         else if (a->kind == MTLSIM_VERTEX_INPUT && !st->vbuf[st->pso->attr[a->index].buffer])
         {
            mtlsim_error("%s reads attribute %d: its buffer is not set", fn[k]->shader, a->index);
            return 0;
         }
      }
   return 1;
}

static void draw_record(sim_encoder_t *e, int indexed, nsuint count, nsuint first, sim_buffer_t *ib, nsuint ioff)
{
   sim_op_t *op = cmd_op(e->cmd, OP_DRAW);
   unsigned i;
   op->st = e->st;
   op->instances = 1;
   op->indexed = indexed; op->count = count; op->first = first; op->ibuf = ib; op->ioff = ioff;
   memcpy(op->color, e->color, sizeof(op->color));
   op->depth = e->depth; op->stencil = e->stencil;
   op->tw = e->tw; op->th = e->th;
   cmd_hold(e->cmd, op->st.pso); cmd_hold(e->cmd, op->st.dss); cmd_hold(e->cmd, ib);
   for (i = 0; i < MAX_BUFFERS; i++)
      cmd_hold(e->cmd, op->st.vbuf[i]);
   for (i = 0; i < 2; i++)
      cmd_hold(e->cmd, op->st.fbuf[i]);
   for (i = 0; i < 4; i++)
   {
      cmd_hold(e->cmd, op->st.ftex[i]);
      cmd_hold(e->cmd, op->st.fsamp[i]);
   }
}

static void render_draw_indexed(id o, SEL s, nsuint prim, nsuint count, nsuint type, id ib, nsuint ioff)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_buffer_t *b = (sim_buffer_t *)ib;
   (void)s;
   if (!enc_open(e, "a draw") || !draw_ok(e))
      return;
   if (prim != 3 || type > 1)
   {
      mtlsim_error("mtlsim draws indexed triangles, with 16 or 32-bit indices");
      return;
   }
   if (!count || count % 3 || !b || (ioff & (type ? 3 : 1)) || ioff + count * (type ? 4 : 2) > b->length)
   {
      mtlsim_error("a draw of %lu indices from %lu: not whole triangles, or outside the index buffer", count, ioff);
      return;
   }
   draw_record(e, 1, count, 0, b, ioff);
   e->cmd->ops[e->cmd->num_ops - 1].index16 = !type;
}
static void render_draw_instances(id o, SEL s, nsuint prim, nsuint count, nsuint type, id ib, nsuint ioff,
      nsuint instances)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   unsigned before = e->cmd ? e->cmd->num_ops : 0;
   if (!instances)
   {
      mtlsim_error("a draw of no instances");
      return;
   }
   render_draw_indexed(o, s, prim, count, type, ib, ioff);
   if (e->cmd && e->cmd->num_ops > before)
      e->cmd->ops[e->cmd->num_ops - 1].instances = instances;
}
static void render_draw(id o, SEL s, nsuint prim, nsuint first, nsuint count)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (!enc_open(e, "a draw") || !draw_ok(e))
      return;
   if ((prim != 3 && prim != 4) || !count || (prim == 3 ? count % 3 != 0 : count < 3))
   {
      mtlsim_error("mtlsim draws whole triangles, in a list or a strip");
      return;
   }
   draw_record(e, 0, count, first, NULL, 0);
   e->cmd->ops[e->cmd->num_ops - 1].strip = prim == 4;
}

/* --- drawing ------------------------------------------------------------ */

static __thread int discarded;
void mtlsim_discard(void) { discarded = 1; }

void mtlsim_read(const void *texture, int x, int y, int level, float *out)
{
   const sim_texture_t *t = (const sim_texture_t *)texture;
   if (level < 0 || (unsigned)level >= t->levels || x < 0 || y < 0
         || (unsigned)x >= level_size(t->w, (unsigned)level) || (unsigned)y >= level_size(t->h, (unsigned)level))
   {
      /* what Metal gives then is not defined */
      mtlsim_error("a read of texel %d,%d of level %d of a %ux%u texture of %u levels", x, y, level, t->w, t->h,
            t->levels);
      out[0] = out[1] = out[2] = out[3] = 0.0f;
   }
   else if (t->format == FMT_RGBA8 || t->format == FMT_R16)
      texel_level(t, (unsigned)level, (unsigned)x, (unsigned)y, out);
   else
      texel_get(t, (unsigned)x, (unsigned)y, out);
}

static int wrap(int v, int n, int repeat)
{
   if (repeat)
   {
      v %= n;
      return v < 0 ? v + n : v;
   }
   return v < 0 ? 0 : v >= n ? n - 1 : v;
}

/* Which level a sample reads is a matter of how far apart the samples of
 * neighbouring pixels are.  A GPU runs a fragment function for four pixels
 * at once to know; here the pixel to the right and the one below are run
 * first, and their samples only noted. */
#define MAX_SAMPLES 8
static __thread int probing;              /* 1, 2: the neighbours; 0: the pixel */
static __thread unsigned sample_no, probe_samples[3];
static __thread float probe_uv[3][MAX_SAMPLES][2];

/* The same for derivatives. Once a neighbour has given them all it is left, if
 * nothing that it samples is needed. */
#define MAX_DERIVATIVES 8
static __thread unsigned derivative_no, derivatives_wanted;
static __thread float probe_values[3][MAX_DERIVATIVES][4];
static __thread jmp_buf probed;

void mtlsim_derivative(int axis, int count, float *values)
{
   const unsigned no = derivative_no++;
   int i;

   if (no >= MAX_DERIVATIVES)
   {
      mtlsim_error("mtlsim has room for %d derivatives", MAX_DERIVATIVES);
      return;
   }
   for (i = 0; i < count; i++)
   {
      if (probing)
      {
         probe_values[probing][no][i] = values[i];
         values[i]                    = 0.0f;
      }
      else
         values[i] = probe_values[axis][no][i] - values[i];
   }
   if (probing && derivative_no == derivatives_wanted)
      longjmp(probed, 1);
}

/* The function up to the last of its derivatives */
static void run_for_derivatives(const mtlsim_function_t *f, const float *in, void *const *res, float *out)
{
   if (!setjmp(probed))
      f->run(in, res, out);
}

static void sample_level(const sim_texture_t *t, const sim_sampler_t *sm, unsigned level,
      float u, float v, float *out)
{
   const int w = (int)level_size(t->w, level), h = (int)level_size(t->h, level);
   float x = u * (float)w, y = v * (float)h;
   if (!(x == x) || !(y == y) || fabsf(x) > 1e9f || fabsf(y) > 1e9f)
      x = y = 0.0f;
   if (t->levels == 1 && t->format != FMT_RGBA8)
   {
      /* (a picture of another format: its one level, the nearest texel) */
      texel_get(t, (unsigned)wrap((int)floorf(x), w, (int)sm->repeat_s),
            (unsigned)wrap((int)floorf(y), h, (int)sm->repeat_t), out);
      return;
   }
   if (!sm->linear)
      texel_level(t, level, (unsigned)wrap((int)floorf(x), w, (int)sm->repeat_s),
            (unsigned)wrap((int)floorf(y), h, (int)sm->repeat_t), out);
   else
   {
      float fx = x - 0.5f, fy = y - 0.5f, c[4][4];
      int x0 = (int)floorf(fx), y0 = (int)floorf(fy), i;
      float ax = fx - (float)x0, ay = fy - (float)y0;
      int xa = wrap(x0, w, (int)sm->repeat_s), xb = wrap(x0 + 1, w, (int)sm->repeat_s);
      int ya = wrap(y0, h, (int)sm->repeat_t), yb = wrap(y0 + 1, h, (int)sm->repeat_t);
      texel_level(t, level, (unsigned)xa, (unsigned)ya, c[0]);
      texel_level(t, level, (unsigned)xb, (unsigned)ya, c[1]);
      texel_level(t, level, (unsigned)xa, (unsigned)yb, c[2]);
      texel_level(t, level, (unsigned)xb, (unsigned)yb, c[3]);
      for (i = 0; i < 4; i++)
         out[i] = (c[0][i] * (1.0f - ax) + c[1][i] * ax) * (1.0f - ay)
                + (c[2][i] * (1.0f - ax) + c[3][i] * ax) * ay;
   }
}

void mtlsim_sample(const void *texture, const void *sampler, float u, float v, float *out)
{
   const sim_texture_t *t = (const sim_texture_t *)texture;
   const sim_sampler_t *sm = (const sim_sampler_t *)sampler;
   const unsigned k = sample_no++;
   unsigned level = 0;

   if (k < MAX_SAMPLES)
   {
      probe_uv[probing][k][0] = u;
      probe_uv[probing][k][1] = v;
   }
   if (probing)
   {
      out[0] = out[1] = out[2] = out[3] = 1.0f;
      return;
   }
   if (sm->mips && t->levels > 1 && k < MAX_SAMPLES && k < probe_samples[1] && k < probe_samples[2])
   {
      const float ax = (probe_uv[1][k][0] - u) * (float)t->w, ay = (probe_uv[1][k][1] - v) * (float)t->h;
      const float bx = (probe_uv[2][k][0] - u) * (float)t->w, by = (probe_uv[2][k][1] - v) * (float)t->h;
      const float a = ax * ax + ay * ay, b = bx * bx + by * by;
      const float rho = a > b ? a : b;
      if (rho > 1.0f && rho < 1e30f)
      {
         /* the nearest level, a half going to the larger one */
         const float lod = ceilf(0.5f * log2f(rho) + 0.5f) - 1.0f;
         level = lod <= 0.0f ? 0 : lod >= (float)(t->levels - 1) ? t->levels - 1 : (unsigned)lod;
      }
   }
   sample_level(t, sm, level, u, v, out);
}

#define MAX_OUTS 8
typedef struct { float v[MAX_OUTS][4]; } sim_vertex_t;    /* a vertex function's results, the position first */

static float blend_factor(unsigned f, const float *src, int alpha)
{
   (void)alpha;
   switch (f)
   {
      case 0: return 0.0f;
      case 1: return 1.0f;
      case 4: return src[3];
      case 5: return 1.0f - src[3];
      default: break;
   }
   return 1.0f;
}

static void run_vertex(const sim_op_t *op, unsigned index, unsigned instance, sim_vertex_t *out)
{
   const sim_pso_t *p = op->st.pso;
   const mtlsim_function_t *f = p->vs;
   float in[16][4], res[MAX_OUTS][4];
   void *ptr[8];
   unsigned i, nin = 0, nptr = 0, k = 0;

   for (i = 0; i < f->num_args; i++)
   {
      const mtlsim_arg_t *a = &f->args[i];
      if (a->kind == MTLSIM_VERTEX_INPUT)
      {
         const sim_attr_t *at = &p->attr[a->index];
         const sim_buffer_t *b = op->st.vbuf[at->buffer];
         nsuint where = op->st.voff[at->buffer] + at->offset + (nsuint)p->layout[at->buffer].stride
            * (p->layout[at->buffer].step == 2 ? instance : index);
         int comps = attr_comps(at->format), c;
         float *v = in[nin++];
         v[0] = v[1] = v[2] = 0.0f; v[3] = 1.0f;
         if (where + (at->format == 9 ? 4u : 4u * (unsigned)comps) > b->length)
         {
            mtlsim_error("vertex %u is past the end of its buffer", index);
            continue;
         }
         if (at->format == 9)
            for (c = 0; c < 4; c++)
               v[c] = b->bytes[where + (unsigned)c] * (1.0f / 255.0f);
         else
            memcpy(v, b->bytes + where, 4u * (unsigned)comps);
      }
      else if (a->kind == MTLSIM_VERTEX_ID)
         memcpy(in[nin++], &index, 4);
      else if (a->kind == MTLSIM_BUFFER)
         ptr[nptr++] = op->st.vbuf[a->index]->bytes + op->st.voff[a->index];
   }
   memset(res, 0, sizeof(res));
   f->run(&in[0][0], ptr, &res[0][0]);
   /* the position first, whatever its place */
   for (i = 0; i < f->num_outs; i++)
      if (f->outs[i].kind == MTLSIM_POSITION)
         memcpy(out->v[0], res[i], 16);
      else
         memcpy(out->v[1 + k++], res[i], 16);
}

/* where a fragment function's varying is among sim_vertex_t's */
static int varying_slot(const mtlsim_function_t *vs, int out)
{
   int i, k = 0;
   for (i = 0; i < out; i++)
      if (vs->outs[i].kind != MTLSIM_POSITION)
         k++;
   return 1 + k;
}

static int64_t edge(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t px, int64_t py)
{
   return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

static float *depth_at(const sim_texture_t *t, unsigned x, unsigned y)
{
   const size_t at = (size_t)y * t->w + x;
   return t->format == FMT_DS ? (float *)t->px + at * 2 : (float *)t->px + at;
}
static uint32_t *stencil_at(const sim_texture_t *t, unsigned x, unsigned y)
{
   return (uint32_t *)t->px + ((size_t)y * t->w + x) * 2 + 1;
}
/* a fn b, by Metal's numbers */
static int compare_values(unsigned fn, double a, double b)
{
   switch (fn)
   {
      case 0:  return 0;
      case 1:  return a < b;
      case 2:  return a == b;
      case 3:  return a <= b;
      case 4:  return a > b;
      case 5:  return a != b;
      case 6:  return a >= b;
      default: break;
   }
   return 1;
}
static uint32_t stencil_op(unsigned op, uint32_t v, uint32_t ref)
{
   switch (op)
   {
      case 1:  return 0;
      case 2:  return ref & 255;
      case 3:  return v < 255 ? v + 1 : 255;
      case 4:  return v ? v - 1 : 0;
      case 5:  return ~v & 255;
      case 6:  return (v + 1) & 255;
      case 7:  return (v - 1) & 255;
      default: break;
   }
   return v;
}

#define MAX_FS_OUTS 4

static void draw_triangle(const sim_op_t *op, const sim_vertex_t *tri[3], int nvar)
{
   const sim_pso_t *p = op->st.pso;
   const mtlsim_function_t *f = p->fs;
   const mtl_viewport_t *vp = &op->st.vp;
   const sim_dss_t *dss = op->st.dss;
   sim_texture_t *depth = dss ? op->depth : NULL, *stencil = dss ? op->stencil : NULL;
   const sim_stencil_t *sten = dss ? &dss->front : NULL;
   const uint32_t ref = op->st.stencil_ref & 255;
   int64_t X[3], Y[3], area, bias[3];
   double sx[3], sy[3], sz[3], rw[3], true_area;
   int minx, miny, maxx, maxy, x, y, i, probes = 0, probe;

   for (i = 0; i < 3; i++)
   {
      double w = tri[i]->v[0][3];
      rw[i] = 1.0 / w;
      sx[i] = vp->x + (tri[i]->v[0][0] * rw[i] + 1.0) * 0.5 * vp->width;
      sy[i] = vp->y + (1.0 - tri[i]->v[0][1] * rw[i]) * 0.5 * vp->height;
      sz[i] = vp->znear + tri[i]->v[0][2] * rw[i] * (vp->zfar - vp->znear);
      if (!(fabs(sx[i]) < 1e7) || !(fabs(sy[i]) < 1e7))
         return;           /* far outside: the planes at the sides are not clipped against */
      X[i] = (int64_t)floor(sx[i] * 256.0 + 0.5);
      Y[i] = (int64_t)floor(sy[i] * 256.0 + 0.5);
   }
   area = edge(X[0], Y[0], X[1], Y[1], X[2], Y[2]);
   if (!area)
      return;
   /* on the screen, whose y goes down, a positive area goes clockwise */
   if (op->st.cull && ((area > 0) == !op->st.winding) == (op->st.cull == 1))
      return;
   if (area < 0)
   {
      const sim_vertex_t *t = tri[1]; int64_t ti; double td;
      tri[1] = tri[2]; tri[2] = t;
#define SWAP(a, tmp) tmp = a[1]; a[1] = a[2]; a[2] = tmp
      SWAP(X, ti); SWAP(Y, ti); SWAP(sx, td); SWAP(sy, td); SWAP(sz, td); SWAP(rw, td);
#undef SWAP
      area = -area;
   }
   /* the top left rule: a pixel on an edge is the triangle's whose edge
    * is its top or its left one */
   for (i = 0; i < 3; i++)
   {
      int64_t dx = X[(i + 2) % 3] - X[(i + 1) % 3], dy = Y[(i + 2) % 3] - Y[(i + 1) % 3];
      bias[i] = (dy < 0 || (dy == 0 && dx > 0)) ? 0 : -1;
   }
   /* Which pixels are the triangle's is decided on the grid its corners are
    * snapped to. What a pixel gets of each corner is not: that is weighed with
    * the corners where they are, as GPUs and Mesa's rasterizers do it, or a
    * texture seen from far away shifts by a part of a texel. */
   true_area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sy[1] - sy[0]) * (sx[2] - sx[0]);
   if (!(fabs(true_area) > 1e-9))
      true_area = 0.0;
   minx = (int)floor(fmin(sx[0], fmin(sx[1], sx[2])));
   maxx = (int)ceil(fmax(sx[0], fmax(sx[1], sx[2])));
   miny = (int)floor(fmin(sy[0], fmin(sy[1], sy[2])));
   maxy = (int)ceil(fmax(sy[0], fmax(sy[1], sy[2])));
   if (minx < (int)floor(vp->x)) minx = (int)floor(vp->x);
   if (miny < (int)floor(vp->y)) miny = (int)floor(vp->y);
   if (maxx > (int)ceil(vp->x + vp->width) - 1) maxx = (int)ceil(vp->x + vp->width) - 1;
   if (maxy > (int)ceil(vp->y + vp->height) - 1) maxy = (int)ceil(vp->y + vp->height) - 1;
   /* what is drawn into cuts the viewport */
   if (minx < 0) minx = 0;
   if (miny < 0) miny = 0;
   if (maxx > (int)op->tw - 1) maxx = (int)op->tw - 1;
   if (maxy > (int)op->th - 1) maxy = (int)op->th - 1;
   if (op->st.scissored)
   {
      const unsigned *sc = op->st.scissor;
      if (minx < (int)sc[0]) minx = (int)sc[0];
      if (miny < (int)sc[1]) miny = (int)sc[1];
      if (maxx > (int)(sc[0] + sc[2]) - 1) maxx = (int)(sc[0] + sc[2]) - 1;
      if (maxy > (int)(sc[1] + sc[3]) - 1) maxy = (int)(sc[1] + sc[3]) - 1;
   }
   for (i = 0; i < 4; i++)
      if (op->st.ftex[i] && op->st.fsamp[i] && op->st.ftex[i]->levels > 1 && op->st.fsamp[i]->mips)
         probes = 2;
   derivatives_wanted = probes ? 0 : f->derivatives;
   if (f->derivatives)
      probes = 2;
   mtlsim_triangles++;

   for (y = miny; y <= maxy; y++)
      for (x = minx; x <= maxx; x++)
      {
         int64_t px = (int64_t)x * 256 + 128, py = (int64_t)y * 256 + 128;
         int64_t e0 = edge(X[1], Y[1], X[2], Y[2], px, py);
         int64_t e1 = edge(X[2], Y[2], X[0], Y[0], px, py);
         int64_t e2 = edge(X[0], Y[0], X[1], Y[1], px, py);
         double b0, b1, b2, z, pw, q0, q1, q2, over_w;
         float in[16][4], outs[MAX_FS_OUTS][4], dst[4];
         void *ptr[12];
         unsigned a, nin = 0, nptr = 0, o;
         uint32_t sv = 0;
         int s_ok = 1, d_ok = 1;
         if (e0 + bias[0] < 0 || e1 + bias[1] < 0 || e2 + bias[2] < 0)
            continue;
         b0 = (double)e0 / (double)area;
         b1 = (double)e1 / (double)area;
         if (true_area != 0.0)
         {
            const double cx = (double)x + 0.5, cy = (double)y + 0.5;
            b0 = ((sx[2] - sx[1]) * (cy - sy[1]) - (sy[2] - sy[1]) * (cx - sx[1])) / true_area;
            b1 = ((sx[0] - sx[2]) * (cy - sy[2]) - (sy[0] - sy[2]) * (cx - sx[2])) / true_area;
         }
         b2 = 1.0 - b0 - b1;
         z  = b0 * sz[0] + b1 * sz[1] + b2 * sz[2];
         z  = z < 0.0 ? 0.0 : z > 1.0 ? 1.0 : z;
         /* stencil, then depth; what fails either is shaded only where that
          * changes the stencil, as a fragment the function discards changes
          * nothing */
         if (stencil)
         {
            sv   = *stencil_at(stencil, (unsigned)x, (unsigned)y) & 255;
            s_ok = compare_values(sten->compare, ref & sten->read_mask, sv & sten->read_mask);
         }
         if (depth)
            d_ok = compare_values(dss->compare, (float)z, *depth_at(depth, (unsigned)x, (unsigned)y));
         if (!s_ok && (!stencil || !sten->sfail))
            continue;
         if (s_ok && !d_ok && (!stencil || !sten->dfail))
            continue;
         /* the neighbours first, for what they sample; then the pixel */
         for (probe = probes; probe >= 0; probe--)
         {
            const int qx = x + (probe == 1), qy = y + (probe == 2);
            double c0 = b0, c1 = b1, c2;
            nin = nptr = 0;
            if (probe)
            {
               const int64_t ox = (int64_t)qx * 256 + 128, oy = (int64_t)qy * 256 + 128;
               c0 = (double)edge(X[1], Y[1], X[2], Y[2], ox, oy) / (double)area;
               c1 = (double)edge(X[2], Y[2], X[0], Y[0], ox, oy) / (double)area;
               if (true_area != 0.0)
               {
                  const double cx = (double)qx + 0.5, cy = (double)qy + 0.5;
                  c0 = ((sx[2] - sx[1]) * (cy - sy[1]) - (sy[2] - sy[1]) * (cx - sx[1])) / true_area;
                  c1 = ((sx[0] - sx[2]) * (cy - sy[2]) - (sy[0] - sy[2]) * (cx - sx[2])) / true_area;
               }
            }
            c2 = 1.0 - c0 - c1;
            q0 = c0 * rw[0]; q1 = c1 * rw[1]; q2 = c2 * rw[2];
            over_w = q0 + q1 + q2;
            pw = 1.0 / over_w;
            q0 *= pw; q1 *= pw; q2 *= pw;
            for (a = 0; a < f->num_args; a++)
            {
               const mtlsim_arg_t *arg = &f->args[a];
               if (arg->kind == MTLSIM_VARYING)
               {
                  int slot = varying_slot(p->vs, p->link[a]), c;
                  float *v = in[nin++];
                  for (c = 0; c < 4; c++)
                     v[c] = (float)(q0 * tri[0]->v[slot][c] + q1 * tri[1]->v[slot][c] + q2 * tri[2]->v[slot][c]);
               }
               else if (arg->kind == MTLSIM_POSITION)
               {
                  float *v = in[nin++];
                  v[0] = (float)qx + 0.5f; v[1] = (float)qy + 0.5f; v[2] = (float)z; v[3] = (float)over_w;
               }
               else if (arg->kind == MTLSIM_BUFFER)
                  ptr[nptr++] = op->st.fbuf[arg->index]->bytes + op->st.foff[arg->index];
               else if (arg->kind == MTLSIM_TEXTURE)
                  ptr[nptr++] = op->st.ftex[arg->index];
               else if (arg->kind == MTLSIM_SAMPLER)
                  ptr[nptr++] = op->st.fsamp[arg->index];
            }
            probing       = probe;
            sample_no     = 0;
            derivative_no = 0;
            discarded     = 0;
            memset(outs, 0, sizeof(outs));
            if (probe && derivatives_wanted)
               run_for_derivatives(f, &in[0][0], ptr, &outs[0][0]);
            else
               f->run(&in[0][0], ptr, &outs[0][0]);
            probe_samples[probe] = sample_no;
         }
         (void)nvar;
         if (discarded)
            continue;
         if (stencil)
         {
            const uint32_t made = stencil_op(!s_ok ? sten->sfail : !d_ok ? sten->dfail : sten->pass, sv, ref);
            uint32_t *at = stencil_at(stencil, (unsigned)x, (unsigned)y);
            *at = ((sv & ~sten->write_mask) | (made & sten->write_mask)) & 255;
         }
         if (!s_ok || !d_ok)
            continue;
         if (depth && dss->write)
            *depth_at(depth, (unsigned)x, (unsigned)y) = (float)z;
         for (o = 0; o < f->num_outs && o < MAX_FS_OUTS; o++)
         {
            const int target = f->outs[o].index;
            sim_texture_t *color = f->outs[o].kind == MTLSIM_TARGET ? op->color[target] : NULL;
            const sim_color_t *how = &p->color[target];
            float *src = outs[o];
            if (!color || !how->mask)
               continue;
            if (color->format != FMT_RGBA16F)
               for (i = 0; i < 4; i++)
                  src[i] = unit(src[i]);
            if (how->blend || how->mask != 15)
               texel_get(color, (unsigned)x, (unsigned)y, dst);
            if (how->blend)
            {
               float sf, df, sa, da;
               sf = blend_factor(how->src_rgb, src, 0);
               df = blend_factor(how->dst_rgb, src, 0);
               sa = blend_factor(how->src_a, src, 1);
               da = blend_factor(how->dst_a, src, 1);
               for (i = 0; i < 3; i++)
                  src[i] = src[i] * sf + dst[i] * df;
               src[3] = how->op_a == 4 ? fmaxf(src[3], dst[3]) : src[3] * sa + dst[3] * da;
            }
            /* red is 8, green 4, blue 2, alpha 1 */
            for (i = 0; i < 4; i++)
               if (!(how->mask & (8u >> i)))
                  src[i] = dst[i];
            texel_put(color, (unsigned)x, (unsigned)y, src);
         }
      }
}

/* how far inside one of the six planes of clip space a point is */
static float clip_dist(const sim_vertex_t *v, int plane)
{
   const float *p = v->v[0];
   switch (plane)
   {
      case 0:  return p[2];            /* near: 0 <= z */
      case 1:  return p[3] - p[2];     /* far: z <= w */
      case 2:  return p[3] + p[0];
      case 3:  return p[3] - p[0];
      case 4:  return p[3] + p[1];
      default: break;
   }
   return p[3] - p[1];
}

/* a polygon, cut by a plane */
static int clip_plane(const sim_vertex_t **poly, int n, sim_vertex_t *made, int *nmade, int plane)
{
   const sim_vertex_t *out[16];
   int i, m = 0;
   for (i = 0; i < n; i++)
   {
      const sim_vertex_t *a = poly[i], *b = poly[(i + 1) % n];
      float da = clip_dist(a, plane), db = clip_dist(b, plane);
      if (da >= 0.0f)
         out[m++] = a;
      if ((da >= 0.0f) != (db >= 0.0f))
      {
         float t = da / (da - db);
         sim_vertex_t *v = &made[(*nmade)++];
         int k, c;
         for (k = 0; k < MAX_OUTS; k++)
            for (c = 0; c < 4; c++)
               v->v[k][c] = a->v[k][c] + (b->v[k][c] - a->v[k][c]) * t;
         out[m++] = v;
      }
   }
   memcpy(poly, out, sizeof(out[0]) * (size_t)m);
   return m;
}

/* A triangle, cut to clip space: a vertex may be behind the eye, or with
 * a w of 0 endlessly far away. */
static void draw_clipped(const sim_op_t *op, const sim_vertex_t *v[3], int nvar)
{
   sim_vertex_t made[16];
   const sim_vertex_t *poly[16], *tri[3];
   int i, plane, n = 3, nmade = 0;

   poly[0] = v[0]; poly[1] = v[1]; poly[2] = v[2];
   for (plane = 0; plane < 6 && n >= 3; plane++)
      n = clip_plane(poly, n, made, &nmade, plane);
   for (i = 1; i + 1 < n; i++)
   {
      if (poly[0]->v[0][3] <= 0.0f || poly[i]->v[0][3] <= 0.0f || poly[i + 1]->v[0][3] <= 0.0f)
         continue;
      tri[0] = poly[0]; tri[1] = poly[i]; tri[2] = poly[i + 1];
      draw_triangle(op, tri, nvar);
   }
}

static void run_draw(const sim_op_t *op)
{
   nsuint i;
   sim_vertex_t v[3];
   const sim_vertex_t *tri[3];
   unsigned cached[3] = { ~0u, ~0u, ~0u };
   nsuint instance;
   for (instance = 0; instance < op->instances; instance++, cached[0] = cached[1] = cached[2] = ~0u)
   for (i = 0; i + 2 < op->count; i += op->strip ? 1 : 3)
   {
      unsigned k;
      for (k = 0; k < 3; k++)
      {
         /* a strip's odd triangles go the other way round */
         const unsigned corner = op->strip && (i & 1) && k ? 3 - k : k;
         unsigned index = (unsigned)(op->first + i + corner);
         if (op->indexed && op->index16)
         {
            uint16_t small_index;
            memcpy(&small_index, op->ibuf->bytes + op->ioff + (i + corner) * 2, 2);
            index = small_index;
         }
         else if (op->indexed)
            memcpy(&index, op->ibuf->bytes + op->ioff + (i + corner) * 4, 4);
         /* a fan or a strip in a list names two of the last three again */
         if (cached[k] != index)
         {
            run_vertex(op, index, (unsigned)instance, &v[k]);
            cached[k] = index;
         }
         tri[k] = &v[k];
      }
      draw_clipped(op, tri, 0);
   }
}

static void run_pass(const sim_op_t *op)
{
   unsigned x, y, i;
   for (i = 0; i < MAX_COLORS; i++)
   {
      /* not loaded: what was there is gone, and something shows where it is read */
      float c[4] = { 1.0f, 0.0f, 1.0f, 1.0f };
      if (!op->color[i] || op->color_load[i] == 1)
         continue;
      if (op->color_load[i] == 2)
      {
         c[0] = (float)op->clear[i].red; c[1] = (float)op->clear[i].green;
         c[2] = (float)op->clear[i].blue; c[3] = (float)op->clear[i].alpha;
      }
      for (y = 0; y < op->color[i]->h; y++)
         for (x = 0; x < op->color[i]->w; x++)
            texel_put(op->color[i], x, y, c);
   }
   /* depth that was not loaded is no number: nothing passes a test against it */
   if (op->depth && op->depth_load != 1)
      for (y = 0; y < op->depth->h; y++)
         for (x = 0; x < op->depth->w; x++)
            *depth_at(op->depth, x, y) = op->depth_load == 2 ? (float)op->clear_depth : (float)NAN;
   if (op->stencil && op->stencil_load != 1)
      for (y = 0; y < op->stencil->h; y++)
         for (x = 0; x < op->stencil->w; x++)
            *stencil_at(op->stencil, x, y) = op->stencil_load == 2 ? (op->clear_stencil & 255) : 0xAA;
}

static void cmd_run(sim_cmd_t *c)
{
   unsigned i, y, draws = 0;
   for (i = 0; i < c->num_ops; i++)
   {
      const sim_op_t *op = &c->ops[i];
      switch (op->kind)
      {
         case OP_PASS:
            if (mtlsim_draw)
               run_pass(op);
            break;
         case OP_DRAW:
            draws++;
            if (mtlsim_draw)
               run_draw(op);
            break;
         case OP_BUF_TEX:
            for (y = 0; y < op->h; y++)
               memcpy((char *)op->dtex->level[op->level]
                     + ((size_t)(op->y + y) * level_size(op->dtex->w, op->level) + op->x) * texel_size(op->dtex->format),
                     op->sbuf->bytes + op->soff + op->pitch * y, (size_t)op->w * texel_size(op->dtex->format));
            break;
         case OP_TEX_TEX:
            for (y = 0; y < op->h; y++)
               memcpy((char *)op->dtex->px + ((size_t)(op->y + y) * op->dtex->w + op->x) * texel_size(op->dtex->format),
                     (const char *)op->stex->px + ((size_t)(op->sy + y) * op->stex->w + op->sx) * texel_size(op->stex->format),
                     (size_t)op->w * texel_size(op->dtex->format));
            break;
         case OP_BUF_BUF:
            memcpy(op->dbuf->bytes + op->doff, op->sbuf->bytes + op->soff, op->size);
            break;
         case OP_TEX_BUF:
            for (y = 0; y < op->h && !op->option; y++)
               memcpy(op->dbuf->bytes + op->doff + op->pitch * y,
                     (const char *)op->stex->px + ((size_t)(op->sy + y) * op->stex->w + op->sx) * texel_size(op->stex->format),
                     (size_t)op->w * texel_size(op->stex->format));
            /* depth alone, or stencil alone as bytes */
            for (y = 0; y < op->h && op->option; y++)
            {
               unsigned x;
               for (x = 0; x < op->w; x++)
               {
                  unsigned char *to = op->dbuf->bytes + op->doff + op->pitch * y + x * (op->option == 1 ? 4 : 1);
                  if (op->option == 1)
                     memcpy(to, depth_at(op->stex, op->sx + x, op->sy + y), 4);
                  else
                     *to = (unsigned char)*stencil_at(op->stex, op->sx + x, op->sy + y);
               }
            }
            break;
         default:
            break;
      }
   }
   if (draws > mtlsim_most_draws)
      mtlsim_most_draws = draws;
   c->status = 4;
   cmd_done(c);
}

/* the GPU gets to all but the newest `lag` */
void mtlsim_advance(id queue, unsigned lag)
{
   sim_queue_t *q = (sim_queue_t *)queue;
   unsigned i, n;
   if (!q || q->num_pending <= lag)
      return;
   n = q->num_pending - lag;
   for (i = 0; i < n; i++)
   {
      cmd_run(q->pending[i]);
      drop(q->pending[i]);
   }
   memmove(q->pending, q->pending + n, sizeof(q->pending[0]) * lag);
   q->num_pending = lag;
}

unsigned mtlsim_pending(id queue)
{
   return queue ? ((sim_queue_t *)queue)->num_pending : 0;
}

static void cmd_commit(id o, SEL s)
{
   sim_cmd_t *c = (sim_cmd_t *)o;
   sim_queue_t *q = c->queue;
   (void)s;
   if (c->status)
   {
      mtlsim_error("a command buffer committed twice");
      return;
   }
   if (c->encoding)
      mtlsim_error("a command buffer committed with an encoder open");
   c->status = 2;
   if (q->num_pending == q->cap_pending)
      q->pending = (sim_cmd_t **)realloc(q->pending, sizeof(q->pending[0]) * (q->cap_pending = q->cap_pending * 2 + 16));
   q->pending[q->num_pending++] = (sim_cmd_t *)keep(c);
}
static nsuint cmd_status(id o, SEL s)
{
   const sim_cmd_t *c = (const sim_cmd_t *)o;
   (void)s;
   return c->status == 4 && mtlsim_busy && mtlsim_busy() ? 2 : (nsuint)c->status;
}
static void cmd_wait(id o, SEL s)
{
   sim_cmd_t *c = (sim_cmd_t *)o;
   sim_queue_t *q = c->queue;
   unsigned i;
   (void)s;
   mtlsim_waits++;
   if (!c->status)
   {
      mtlsim_error("waiting for a command buffer that was not committed");
      return;
   }
   for (i = 0; i < q->num_pending; i++)
      if (q->pending[i] == c)
      {
         mtlsim_advance(&q->o, q->num_pending - i - 1);
         return;
      }
}

/* --- the device --------------------------------------------------------- */

static BOOL device_family(id dev, SEL s, long family)
{
   const char *tiled = getenv("MTLSIM_TILED");
   (void)dev; (void)s;
   return family == 1001 && (!tiled || atoi(tiled));    /* an Apple GPU, unless told */
}

id MTLCreateSystemDefaultDevice(void)
{
   return (id)obj_new(K_DEVICE, sizeof(struct objc_object), NULL);
}

static void method(sim_class_t *c, const char *sel, void *imp)
{
   c->imps[sel_registerName(sel)->index] = (imp_t)imp;
}

static void sim_setup(void)
{
   static const char *const part_names[8] =
   {
      "colour attachment array", "colour attachment", "attribute array", "attribute",
      "layout array", "layout", "pass attachment array", "pass attachment"
   };
   sim_class_t *parts[8];
   sim_class_t *c;
   unsigned i;
   if (set_up)
      return;
   set_up = 1;
   parts[0] = &cls_color_array; parts[1] = &cls_color; parts[2] = &cls_attr_array; parts[3] = &cls_attr;
   parts[4] = &cls_layout_array; parts[5] = &cls_layout; parts[6] = &cls_pass_array; parts[7] = &cls_att;
   for (i = 0; i < K_COUNT; i++)
   {
      classes[i].name = kind_name[i];
      method(&classes[i], "retain", m_retain);
      method(&classes[i], "release", m_release);
      method(&classes[i], "autorelease", m_autorelease);
      method(&classes[i], "respondsToSelector:", m_responds);
   }
   for (i = 0; i < 8; i++)
      parts[i]->name = part_names[i];
   for (i = 0; i < NUM_CLASSES; i++)
   {
      metas[i].name  = class_names[i];
      class_objs[i].isa  = &metas[i];
      class_objs[i].kind = K_CLASS;
      class_objs[i].refs = 1;
   }
   method(&metas[0], "new", pool_new);
   method(&classes[K_POOL], "drain", pool_drain);
   method(&metas[1], "stringWithUTF8String:", string_with);
   method(&classes[K_STRING], "UTF8String", string_utf8);
   method(&classes[K_STRING], "localizedDescription", string_self);
   method(&metas[2], "new", texdesc_new);
   method(&metas[3], "new", psodesc_new);
   method(&metas[4], "vertexDescriptor", vtxdesc_make);
   method(&metas[5], "new", dsdesc_new);
   method(&metas[6], "new", sampdesc_new);
   method(&metas[7], "renderPassDescriptor", passdesc_make);
   method(&metas[8], "new", stencildesc_new);
   c = &classes[K_STENCILDESC];
   method(c, "setStencilCompareFunction:", stencildesc_compare);
   method(c, "setStencilFailureOperation:", stencildesc_sfail);
   method(c, "setDepthFailureOperation:", stencildesc_dfail);
   method(c, "setDepthStencilPassOperation:", stencildesc_pass);
   method(c, "setReadMask:", stencildesc_read);
   method(c, "setWriteMask:", stencildesc_write);

   c = &classes[K_DEVICE];
   method(c, "newBufferWithLength:options:", device_new_buffer);
   method(c, "newTextureWithDescriptor:", device_new_texture);
   method(c, "newLibraryWithData:error:", device_new_library);
   method(c, "newRenderPipelineStateWithDescriptor:error:", device_new_pso);
   method(c, "newDepthStencilStateWithDescriptor:", device_new_dss);
   method(c, "newSamplerStateWithDescriptor:", device_new_sampler);
   method(c, "newCommandQueue", device_new_queue);
   method(c, "supportsFamily:", device_family);
   method(&classes[K_LIBRARY], "newFunctionWithName:", library_new_function);
   method(&classes[K_BUFFER], "contents", buffer_contents);
   method(&classes[K_BUFFER], "length", buffer_length);
   method(&classes[K_TEXTURE], "width", texture_width);
   method(&classes[K_TEXTURE], "height", texture_height);
   method(&classes[K_TEXTURE], "pixelFormat", texture_format);

   c = &classes[K_TEXDESC];
   method(c, "setPixelFormat:", texdesc_format);
   method(c, "setWidth:", texdesc_width);
   method(c, "setHeight:", texdesc_height);
   method(c, "setStorageMode:", texdesc_storage);
   method(c, "setUsage:", texdesc_usage);
   method(c, "setMipmapLevelCount:", texdesc_levels);
   c = &classes[K_PSODESC];
   method(c, "setVertexFunction:", psodesc_vs);
   method(c, "setFragmentFunction:", psodesc_fs);
   method(c, "setVertexDescriptor:", psodesc_layout);
   method(c, "setDepthAttachmentPixelFormat:", psodesc_depth);
   method(c, "setStencilAttachmentPixelFormat:", psodesc_stencil);
   method(c, "colorAttachments", psodesc_colors);
   method(&cls_color_array, "objectAtIndexedSubscript:", color_array_at);
   c = &cls_color;
   method(c, "setPixelFormat:", color_format);
   method(c, "setWriteMask:", color_mask);
   method(c, "setBlendingEnabled:", color_blend);
   method(c, "setSourceRGBBlendFactor:", color_src_rgb);
   method(c, "setDestinationRGBBlendFactor:", color_dst_rgb);
   method(c, "setSourceAlphaBlendFactor:", color_src_a);
   method(c, "setDestinationAlphaBlendFactor:", color_dst_a);
   method(c, "setRgbBlendOperation:", color_op_rgb);
   method(c, "setAlphaBlendOperation:", color_op_a);
   c = &classes[K_VTXDESC];
   method(c, "attributes", vtxdesc_attrs);
   method(c, "layouts", vtxdesc_layouts);
   method(&cls_attr_array, "objectAtIndexedSubscript:", attr_array_at);
   method(&cls_layout_array, "objectAtIndexedSubscript:", layout_array_at);
   method(&cls_attr, "setFormat:", attr_format);
   method(&cls_attr, "setOffset:", attr_offset);
   method(&cls_attr, "setBufferIndex:", attr_buffer);
   method(&cls_layout, "setStride:", layout_stride);
   method(&cls_layout, "setStepFunction:", layout_step);
   method(&classes[K_DSDESC], "setDepthCompareFunction:", dsdesc_compare);
   method(&classes[K_DSDESC], "setDepthWriteEnabled:", dsdesc_write);
   method(&classes[K_DSDESC], "setFrontFaceStencil:", dsdesc_front);
   method(&classes[K_DSDESC], "setBackFaceStencil:", dsdesc_back);
   c = &classes[K_SAMPDESC];
   method(c, "setMinFilter:", sampdesc_min);
   method(c, "setMagFilter:", sampdesc_mag);
   method(c, "setMipFilter:", sampdesc_mip);
   method(c, "setSAddressMode:", sampdesc_s);
   method(c, "setTAddressMode:", sampdesc_t);
   c = &classes[K_PASSDESC];
   method(c, "colorAttachments", passdesc_colors);
   method(c, "depthAttachment", passdesc_depth);
   method(c, "stencilAttachment", passdesc_stencil);
   method(&cls_pass_array, "objectAtIndexedSubscript:", pass_array_at);
   c = &cls_att;
   method(c, "setTexture:", att_texture);
   method(c, "setLoadAction:", att_load);
   method(c, "setStoreAction:", att_store);
   method(c, "setClearColor:", att_clear);
   method(c, "setClearDepth:", att_clear_depth);
   method(c, "setClearStencil:", att_clear_stencil);

   method(&classes[K_QUEUE], "commandBuffer", queue_command_buffer);
   c = &classes[K_CMD];
   method(c, "blitCommandEncoder", cmd_blit);
   method(c, "renderCommandEncoderWithDescriptor:", cmd_render);
   method(c, "commit", cmd_commit);
   method(c, "status", cmd_status);
   method(c, "waitUntilCompleted", cmd_wait);
   c = &classes[K_BLIT];
   method(c, "copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:"
         "toTexture:destinationSlice:destinationLevel:destinationOrigin:", blit_buf_tex);
   method(c, "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
         "toTexture:destinationSlice:destinationLevel:destinationOrigin:", blit_tex_tex);
   method(c, "copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size:", blit_buf_buf);
   method(c, "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
         "toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:", blit_tex_buf);
   method(c, "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
         "toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:options:", blit_tex_buf_how);
   method(c, "endEncoding", enc_end);
   c = &classes[K_RENDER];
   method(c, "setRenderPipelineState:", render_pso);
   method(c, "setDepthStencilState:", render_dss);
   method(c, "setStencilReferenceValue:", render_stencil_ref);
   method(c, "setVertexBytes:length:atIndex:", render_vbytes);
   method(c, "setFragmentBytes:length:atIndex:", render_fbytes);
   method(c, "setViewport:", render_viewport);
   method(c, "setVertexBuffer:offset:atIndex:", render_vbuf);
   method(c, "setVertexBufferOffset:atIndex:", render_voff);
   method(c, "setFragmentBuffer:offset:atIndex:", render_fbuf);
   method(c, "setFragmentBufferOffset:atIndex:", render_foff);
   method(c, "setFragmentTexture:atIndex:", render_ftex);
   method(c, "setFragmentSamplerState:atIndex:", render_fsamp);
   method(c, "drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:", render_draw_indexed);
   method(c, "drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:instanceCount:",
         render_draw_instances);
   method(c, "drawPrimitives:vertexStart:vertexCount:", render_draw);
   method(c, "setCullMode:", render_cull);
   method(c, "setFrontFacingWinding:", render_winding);
   method(c, "setScissorRect:", render_scissor);
   method(c, "endEncoding", enc_end);
}
