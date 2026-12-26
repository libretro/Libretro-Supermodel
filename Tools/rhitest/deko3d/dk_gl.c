/*
 * dk_gl.c: a GPU for deko3d on a machine that is no Switch.
 *
 * The backend is linked to devkitPro's own library, built with its checks
 * on over a stand-in for libnx (libnx/switch.h), so a call it would refuse
 * on the console ends the run here.  The functions that draw are stood in
 * front of: each is noted down on its way through, and when the GPU gets
 * to the list it is in, OpenGL does the same, with the GLSL the shader's
 * bytecode was made from.  The GPU runs behind: what a list reads is read
 * when it is run, so memory written too early shows in the picture.
 *
 * What the two APIs have different is worked out from deko3d's source
 * (dk_device.h, gpu_3d_base.cpp).  The device's origin is the upper left:
 * clip space's Y up goes to the rows with the lower numbers, unless the
 * viewport's swizzle turns it over.  The GPU takes a triangle for
 * counterclockwise as it is seen with row 0 at the top.
 *
 * From Boom3's tools/deko3d_host, and fitted to what this core draws with:
 * several targets, integer textures, stencil views, storage buffers and
 * constants written by the commands.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>

#include "switch.h"
#include "dk_gl.h"
#include "dksh_names.h"

/* the library's own, under these names (build.sh reads this list) */
void      real_dkMemBlockDestroy(DkMemBlock); /* REAL */
void      real_dkImageLayoutInitialize(DkImageLayout *, DkImageLayoutMaker const *); /* REAL */
void      real_dkImageInitialize(DkImage *, DkImageLayout const *, DkMemBlock, uint32_t); /* REAL */
void      real_dkImageDescriptorInitialize(DkImageDescriptor *, DkImageView const *, bool, bool); /* REAL */
void      real_dkSamplerDescriptorInitialize(DkSamplerDescriptor *, DkSampler const *); /* REAL */
void      real_dkShaderInitialize(DkShader *, DkShaderMaker const *); /* REAL */
DkCmdList real_dkCmdBufFinishList(DkCmdBuf); /* REAL */
void      real_dkCmdBufClear(DkCmdBuf); /* REAL */
void      real_dkCmdBufBarrier(DkCmdBuf, DkBarrier, uint32_t); /* REAL */
void      real_dkCmdBufBindShaders(DkCmdBuf, uint32_t, DkShader const *const *, uint32_t); /* REAL */
void      real_dkCmdBufBindUniformBuffers(DkCmdBuf, DkStage, uint32_t, DkBufExtents const *, uint32_t); /* REAL */
void      real_dkCmdBufBindTextures(DkCmdBuf, DkStage, uint32_t, DkResHandle const *, uint32_t); /* REAL */
void      real_dkCmdBufBindImageDescriptorSet(DkCmdBuf, DkGpuAddr, uint32_t); /* REAL */
void      real_dkCmdBufBindSamplerDescriptorSet(DkCmdBuf, DkGpuAddr, uint32_t); /* REAL */
void      real_dkCmdBufBindRenderTargets(DkCmdBuf, DkImageView const *const *, uint32_t, DkImageView const *); /* REAL */
void      real_dkCmdBufBindRasterizerState(DkCmdBuf, DkRasterizerState const *); /* REAL */
void      real_dkCmdBufBindColorState(DkCmdBuf, DkColorState const *); /* REAL */
void      real_dkCmdBufBindColorWriteState(DkCmdBuf, DkColorWriteState const *); /* REAL */
void      real_dkCmdBufBindBlendStates(DkCmdBuf, uint32_t, DkBlendState const *, uint32_t); /* REAL */
void      real_dkCmdBufBindDepthStencilState(DkCmdBuf, DkDepthStencilState const *); /* REAL */
void      real_dkCmdBufBindVtxAttribState(DkCmdBuf, DkVtxAttribState const *, uint32_t); /* REAL */
void      real_dkCmdBufBindVtxBufferState(DkCmdBuf, DkVtxBufferState const *, uint32_t); /* REAL */
void      real_dkCmdBufBindVtxBuffers(DkCmdBuf, uint32_t, DkBufExtents const *, uint32_t); /* REAL */
void      real_dkCmdBufBindIdxBuffer(DkCmdBuf, DkIdxFormat, DkGpuAddr); /* REAL */
void      real_dkCmdBufSetViewports(DkCmdBuf, uint32_t, DkViewport const *, uint32_t); /* REAL */
void      real_dkCmdBufSetViewportSwizzles(DkCmdBuf, uint32_t, DkViewportSwizzle const *, uint32_t); /* REAL */
void      real_dkCmdBufSetScissors(DkCmdBuf, uint32_t, DkScissor const *, uint32_t); /* REAL */
void      real_dkCmdBufSetDepthBias(DkCmdBuf, float, float, float); /* REAL */
void      real_dkCmdBufSetDepthBounds(DkCmdBuf, bool, float, float); /* REAL */
void      real_dkCmdBufSetStencil(DkCmdBuf, DkFace, uint8_t, uint8_t, uint8_t); /* REAL */
void      real_dkCmdBufClearColor(DkCmdBuf, uint32_t, uint32_t, const void *); /* REAL */
void      real_dkCmdBufClearDepthStencil(DkCmdBuf, bool, float, uint8_t, uint8_t); /* REAL */
void      real_dkCmdBufDraw(DkCmdBuf, DkPrimitive, uint32_t, uint32_t, uint32_t, uint32_t); /* REAL */
void      real_dkCmdBufDrawIndexed(DkCmdBuf, DkPrimitive, uint32_t, uint32_t, uint32_t, int32_t, uint32_t); /* REAL */
void      real_dkCmdBufPushConstants(DkCmdBuf, DkGpuAddr, uint32_t, uint32_t, uint32_t, const void *); /* REAL */
void      real_dkCmdBufBindStorageBuffers(DkCmdBuf, DkStage, uint32_t, DkBufExtents const *, uint32_t); /* REAL */
void      real_dkCmdBufCopyBuffer(DkCmdBuf, DkGpuAddr, DkGpuAddr, uint32_t); /* REAL */
void      real_dkCmdBufCopyImage(DkCmdBuf, DkImageView const *, DkImageRect const *, DkImageView const *, DkImageRect const *, uint32_t); /* REAL */
void      real_dkCmdBufCopyBufferToImage(DkCmdBuf, DkCopyBuf const *, DkImageView const *, DkImageRect const *, uint32_t); /* REAL */
void      real_dkCmdBufCopyImageToBuffer(DkCmdBuf, DkImageView const *, DkImageRect const *, DkCopyBuf const *, uint32_t); /* REAL */
void      real_dkQueueSubmitCommands(DkQueue, DkCmdList); /* REAL */

#define MAX_MAPS    1024
#define MAX_IMAGES  1024
#define MAX_KICKS   256
#define MAX_ENTRIES 1024
#define MAX_DESCS   8192             /* a power of two */
#define UNITS       8

unsigned dkgl_errors, dkgl_draws;
uint32_t __nx_applet_exit_mode;
static int may_wait = 1;

static void bad(const char *what)
{
   if (dkgl_errors++ < 12)
      fprintf(stderr, "dk_gl: %s\n", what);
}

/* --- libnx: memory ------------------------------------------------------ */

typedef struct { u64 iova; u32 id, size; unsigned char *cpu; } map_t;
static map_t maps[MAX_MAPS];
static NvMap objs[MAX_MAPS];
static u64 next_iova = 0x10000000;

Result nvInitialize(void) { return 0; }
void   nvExit(void) { }
Result nvGpuInit(void) { return 0; }
void   nvGpuExit(void) { }
Result nvFenceInit(void) { return 0; }
void   nvFenceExit(void) { }
Result nvMapInit(void) { return 0; }
void   nvMapExit(void) { }
u32    nvGpuGetZcullCtxSize(void) { return 0x20000; }
Result nvGpuGetTimestamp(u64 *t) { *t = 0; return 0; }
const nvioctl_gpu_characteristics *nvGpuGetCharacteristics(void)
{
   static const nvioctl_gpu_characteristics c = { 1, 2, 128, 0x20000 };
   return &c;
}
const nvioctl_zcull_info *nvGpuGetZcullInfo(void)
{
   static const nvioctl_zcull_info z = { 0x20, 0x20, 0x400, 0x800, 0x20, 0x20, 0xc0, 0x20, 0x40, 0x10 };
   return &z;
}

Result nvMapCreate(NvMap *m, void *cpu, u32 size, u32 align, NvKind kind, bool cached)
{
   u32 i;
   (void)align; (void)kind; (void)cached;
   for (i = 1; i < MAX_MAPS && objs[i].has_init; i++) ;
   if (i == MAX_MAPS)
      return 1;
   m->has_init = true;
   m->id       = i;
   m->size     = size;
   m->cpu_addr = cpu;
   objs[i]     = *m;
   return 0;
}
void nvMapClose(NvMap *m) { objs[m->id].has_init = false; m->has_init = false; }

Result nvAddressSpaceCreate(NvAddressSpace *a, u32 page_size) { (void)page_size; a->has_init = true; return 0; }
void   nvAddressSpaceClose(NvAddressSpace *a) { a->has_init = false; }
Result nvAddressSpaceAlloc(NvAddressSpace *a, bool sparse, u64 size, u64 *iova)
{
   (void)a; (void)sparse; (void)size;
   *iova = (u64)0x4000 << 24;
   return 0;
}
Result nvAddressSpaceFree(NvAddressSpace *a, u64 iova, u64 size) { (void)a; (void)iova; (void)size; return 0; }
Result nvAddressSpaceMapFixed(NvAddressSpace *a, u32 handle, bool cached, NvKind kind, u64 iova)
{
   int i;
   (void)a; (void)cached; (void)kind;
   for (i = 0; i < MAX_MAPS && maps[i].cpu; i++) ;
   if (i == MAX_MAPS)
      return 1;
   maps[i].iova = iova;
   maps[i].id   = handle;
   maps[i].size = objs[handle].size;
   maps[i].cpu  = (unsigned char *)objs[handle].cpu_addr;
   return 0;
}
Result nvAddressSpaceMap(NvAddressSpace *a, u32 handle, bool cached, NvKind kind, u64 *iova)
{
   /* no address comes round again, so an old one is found out */
   *iova      = next_iova;
   next_iova += (objs[handle].size + 0x1ffffu) & ~(u64)0xffff;
   return nvAddressSpaceMapFixed(a, handle, cached, kind, *iova);
}
Result nvAddressSpaceModify(NvAddressSpace *a, u64 iova, u64 offset, u64 size, NvKind kind)
{
   (void)a; (void)iova; (void)offset; (void)size; (void)kind;
   return 0;
}
Result nvAddressSpaceUnmap(NvAddressSpace *a, u64 iova)
{
   int i;
   (void)a;
   for (i = 0; i < MAX_MAPS; i++)
      if (maps[i].cpu && maps[i].iova == iova)
         maps[i].cpu = NULL;
   return 0;
}

/* what the GPU has at an address, and that there is as much of it */
static unsigned char *at_iova(u64 iova, u64 size)
{
   int i;
   for (i = 0; i < MAX_MAPS; i++)
      if (maps[i].cpu && iova >= maps[i].iova && iova + size <= maps[i].iova + maps[i].size)
         return maps[i].cpu + (iova - maps[i].iova);
   return NULL;
}

/* --- what the lists hold ------------------------------------------------ */

enum
{
   OP_SHADERS, OP_UBO, OP_TEX, OP_IMAGES, OP_SAMPLERS, OP_TARGET, OP_RASTER, OP_COLOR, OP_WRITE, OP_BLEND,
   OP_DEPTH, OP_ATTRIB, OP_STRIDE, OP_VB, OP_IB, OP_VIEWPORT, OP_SWIZZLE, OP_SCISSOR, OP_BIAS, OP_BOUNDS,
   OP_STENCIL, OP_CLEAR, OP_CLEAR_DS, OP_DRAW, OP_DRAW_INDEXED, OP_COPY, OP_UPLOAD, OP_READ,
   OP_PUSH, OP_STORAGE, OP_COPY_BUFFER, OP_BARRIER
};

typedef struct
{
   int kind;
   u64 addr, addr2;
   u32 size;
   unsigned n, first, level;
   int base;
   DkImageRect from, to;
   union
   {
      DkRasterizerState rs; DkColorState cs; DkColorWriteState cw; DkBlendState bl; DkDepthStencilState ds;
      DkVtxAttribState at[8]; DkViewport vp; DkViewportSwizzle sw; DkScissor sc; float f[4];
      DkResHandle tex[UNITS]; int i[4]; u32 u[4]; unsigned char data[256];
      struct { u64 colour[3], depth; } to;
   } u;
} op_t;

typedef struct list
{
   struct list *next;
   DkCmdBuf cmd;
   DkCmdList list;                       /* 0 while it is recorded */
   op_t *op;
   unsigned n, cap;
} list_t;

static list_t *lists;                    /* the newest first; kept until the end */
static list_t **jobs;
static unsigned num_jobs, cap_jobs, jobs_done;

typedef struct
{
   u64 iova;
   DkImageLayoutMaker m;
   GLuint tex, stencil;
   GLenum target;
   unsigned sampled;                     /* st.waits then, plus one: 0 for never */
} image_t;
static image_t images[MAX_IMAGES];
static struct { const void *at; u64 iova; DkImageView v; } descs[MAX_DESCS];
static struct { const void *at; GLuint gl; } samplers[256];
static struct { const DkShader *obj; int name; } shaders[128];
static DkImageLayoutMaker last_layout;

static op_t *note(DkCmdBuf cmd, int kind)
{
   list_t *l;
   for (l = lists; l && (l->cmd != cmd || l->list); l = l->next) ;
   if (!l)
   {
      l       = (list_t *)calloc(1, sizeof(*l));
      l->cmd  = cmd;
      l->next = lists;
      lists   = l;
   }
   if (l->n == l->cap)
   {
      l->cap = l->cap ? l->cap * 2 : 64;
      l->op  = (op_t *)realloc(l->op, l->cap * sizeof(op_t));
   }
   memset(&l->op[l->n], 0, sizeof(op_t));
   l->op[l->n].kind = kind;
   return &l->op[l->n++];
}

/* --- the GPU ------------------------------------------------------------ */

typedef struct { u64 iova; u32 words; } entry_t;
static struct { entry_t e[64]; unsigned n, jobs; } kicks[MAX_KICKS];
static unsigned num_kicks, kicks_done;
static entry_t entries[MAX_ENTRIES];
static unsigned num_entries;

static GLuint vao, fbo, gl_vb, gl_ib, gl_ub[2], gl_sb[2];
static u64 stored[2];                    /* what the storage buffers hold, by address: 0 is stale */
static const char *shader_dir;
static GLuint compiled[DKSH_NAMES];
static struct { int vs, fs; GLuint gl; } programs[128];
static struct
{
   int vs, fs;
   u64 ubo[2][2], images, samplers, vb, ib, sb;   /* ubo: by stage, binding */
   u32 ubo_size[2][2], num_images, num_samplers, stride, num_attribs, vb_size, sb_size;
   DkIdxFormat ib_format;
   DkResHandle tex[UNITS];
   DkVtxAttribState at[8];
   DkRasterizerState rs;
   DkDepthStencilState ds;
   DkColorWriteState cw;
   DkViewport vp;
   int turned;
   int drawn, copied;                    /* since the barrier that has the other wait */
   unsigned waits;                       /* barriers that have fragments wait */
   u64 colour[3];
   int stencil_write, stencil_ref, stencil_mask;
   float bias[2];
   int have_target;
} st;

static image_t *image_at(u64 iova)
{
   int i;
   for (i = 0; i < MAX_IMAGES; i++)
      if (images[i].iova == iova && iova)
         return &images[i];
   return NULL;
}

typedef struct { DkImageFormat dk; GLenum internal, format, type; unsigned bytes; int block; } format_t;
static const format_t formats[] =
{
   { DkImageFormat_R8_Unorm,       GL_R8,           GL_RED,  GL_UNSIGNED_BYTE,  1, 0 },
   { DkImageFormat_R16_Unorm,      GL_R16,          GL_RED,  GL_UNSIGNED_SHORT, 2, 0 },
   { DkImageFormat_RG16_Unorm,     GL_RG16,         GL_RG,   GL_UNSIGNED_SHORT, 4, 0 },
   { DkImageFormat_RG32_Float,     GL_RG32F,        GL_RG,   GL_FLOAT,          8, 0 },
   { DkImageFormat_RGBA8_Unorm,    GL_RGBA8,        GL_RGBA, GL_UNSIGNED_BYTE,  4, 0 },
   { DkImageFormat_BGRA8_Unorm,    GL_RGBA8,        GL_BGRA, GL_UNSIGNED_BYTE,  4, 0 },
   { DkImageFormat_RGBA16_Unorm,   GL_RGBA16,       GL_RGBA, GL_UNSIGNED_SHORT, 8, 0 },
   { DkImageFormat_RGBA16_Float,   GL_RGBA16F,      GL_RGBA, GL_HALF_FLOAT,     8, 0 },
   { DkImageFormat_RGBA32_Float,   GL_RGBA32F,      GL_RGBA, GL_FLOAT,         16, 0 },
   { DkImageFormat_RGB10A2_Unorm,  GL_RGB10_A2,     GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, 4, 0 },
   { DkImageFormat_R16_Uint,       GL_R16UI,        GL_RED_INTEGER,  GL_UNSIGNED_SHORT, 2, 0 },
   { DkImageFormat_RGBA32_Uint,    GL_RGBA32UI,     GL_RGBA_INTEGER, GL_UNSIGNED_INT,  16, 0 },
   { DkImageFormat_ZF32_X24S8,     GL_DEPTH32F_STENCIL8, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, 8, 0 },
   { DkImageFormat_Z24S8,          GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, 4, 0 },
   { DkImageFormat_RGBA_BC1,       GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, 0, 0,  8, 1 },
   { DkImageFormat_RGBA_BC2,       GL_COMPRESSED_RGBA_S3TC_DXT3_EXT, 0, 0, 16, 1 },
   { DkImageFormat_RGBA_BC3,       GL_COMPRESSED_RGBA_S3TC_DXT5_EXT, 0, 0, 16, 1 },
   { DkImageFormat_RGBA_BC7_Unorm, GL_COMPRESSED_RGBA_BPTC_UNORM,    0, 0, 16, 1 }
};

static const format_t *format_of(const image_t *im)
{
   unsigned i;
   for (i = 0; i < sizeof(formats) / sizeof(formats[0]); i++)
      if (formats[i].dk == im->m.format)
         return &formats[i];
   bad("an image format this does not know");
   return &formats[4];
}

static GLuint texture(image_t *im)
{
   if (!im->tex)
   {
      im->target = im->m.type == DkImageType_Cubemap ? GL_TEXTURE_CUBE_MAP
         : im->m.type == DkImageType_2DArray ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
      glCreateTextures(im->target, 1, &im->tex);
      if (im->target == GL_TEXTURE_2D_ARRAY)
         glTextureStorage3D(im->tex, (GLsizei)im->m.mipLevels, format_of(im)->internal, (GLsizei)im->m.dimensions[0],
               (GLsizei)im->m.dimensions[1], (GLsizei)im->m.dimensions[2]);
      else
         glTextureStorage2D(im->tex, (GLsizei)(im->m.mipLevels ? im->m.mipLevels : 1), format_of(im)->internal,
            (GLsizei)im->m.dimensions[0], (GLsizei)im->m.dimensions[1]);
   }
   return im->tex;
}

static GLuint shader(int name)
{
   static char text[1 << 20];
   const char *src = text;
   char path[512];
   GLint ok = 0;
   size_t n;
   FILE *f;
   GLuint s;
   if (compiled[name])
      return compiled[name];
   sprintf(path, "%.400s/%s.glsl", shader_dir, dksh_names[name].name);
   f       = fopen(path, "rb");
   n       = f ? fread(text, 1, sizeof(text) - 1, f) : 0;
   text[n] = 0;
   if (f)
      fclose(f);
   s = glCreateShader(dksh_names[name].fragment ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
   glShaderSource(s, 1, &src, NULL);
   glCompileShader(s);
   glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
   if (!ok)
   {
      char log[2048];
      glGetShaderInfoLog(s, sizeof(log), NULL, log);
      fprintf(stderr, "dk_gl: %s: %s\n", path, log);
      bad("a shader OpenGL will not take");
   }
   return compiled[name] = s;
}

static GLuint program(int vs, int fs)
{
   int i;
   GLint ok = 0;
   for (i = 0; i < 127 && programs[i].gl; i++)
      if (programs[i].vs == vs && programs[i].fs == fs)
         return programs[i].gl;
   programs[i].vs = vs;
   programs[i].fs = fs;
   programs[i].gl = glCreateProgram();
   glAttachShader(programs[i].gl, shader(vs));
   glAttachShader(programs[i].gl, shader(fs));
   glLinkProgram(programs[i].gl);
   glGetProgramiv(programs[i].gl, GL_LINK_STATUS, &ok);
   if (!ok)
      bad("a pair of shaders that do not fit");
   return programs[i].gl;
}

static GLenum factor(DkBlendFactor f)
{
   switch (f)
   {
      case DkBlendFactor_Zero:        return GL_ZERO;
      case DkBlendFactor_One:         return GL_ONE;
      case DkBlendFactor_SrcColor:    return GL_SRC_COLOR;
      case DkBlendFactor_InvSrcColor: return GL_ONE_MINUS_SRC_COLOR;
      case DkBlendFactor_SrcAlpha:    return GL_SRC_ALPHA;
      case DkBlendFactor_InvSrcAlpha: return GL_ONE_MINUS_SRC_ALPHA;
      case DkBlendFactor_DstAlpha:    return GL_DST_ALPHA;
      case DkBlendFactor_InvDstAlpha: return GL_ONE_MINUS_DST_ALPHA;
      case DkBlendFactor_DstColor:    return GL_DST_COLOR;
      case DkBlendFactor_InvDstColor: return GL_ONE_MINUS_DST_COLOR;
      case DkBlendFactor_SrcAlphaSaturate: return GL_SRC_ALPHA_SATURATE;
      default: break;
   }
   bad("a blend factor this does not know");
   return GL_ZERO;
}

static GLenum compare(DkCompareOp c) { return GL_NEVER + (GLenum)c - DkCompareOp_Never; }
static GLenum stencil_op(DkStencilOp o)
{
   switch (o)
   {
      case DkStencilOp_Keep:     return GL_KEEP;
      case DkStencilOp_Zero:     return GL_ZERO;
      case DkStencilOp_Replace:  return GL_REPLACE;
      case DkStencilOp_Incr:     return GL_INCR;
      case DkStencilOp_Decr:     return GL_DECR;
      case DkStencilOp_Invert:   return GL_INVERT;
      case DkStencilOp_IncrWrap: return GL_INCR_WRAP;
      case DkStencilOp_DecrWrap: return GL_DECR_WRAP;
   }
   return GL_KEEP;
}

static void masks(void)
{
   GLuint i;
   for (i = 0; i < 3; i++)
      glColorMaski(i, (st.cw.masks >> (i * 4)) & 1, (st.cw.masks >> (i * 4 + 1)) & 1, (st.cw.masks >> (i * 4 + 2)) & 1,
            (st.cw.masks >> (i * 4 + 3)) & 1);
   glDepthMask((GLboolean)st.ds.depthWriteEnable);
   glStencilMask((GLuint)st.stencil_write);
}

static void draw_state(void)
{
   int clip_ccw_front;
   unsigned u;
   glUseProgram(program(st.vs, st.fs));
   glClipControl(st.turned ? GL_LOWER_LEFT : GL_UPPER_LEFT, GL_ZERO_TO_ONE);
   glViewport((GLint)st.vp.x, (GLint)st.vp.y, (GLsizei)st.vp.width, (GLsizei)st.vp.height);
   glDepthRangef(st.vp.near, st.vp.far);

   /* OpenGL has the winding as clip space does with either origin.  Here
    * a triangle that is counterclockwise there is so with row 0 at the
    * top unless the viewport is turned over */
   clip_ccw_front = !st.turned;
   if (st.rs.frontFace == DkFrontFace_CW)
      clip_ccw_front = !clip_ccw_front;
   glFrontFace(clip_ccw_front ? GL_CCW : GL_CW);
   if (st.rs.cullMode == DkFace_None)
      glDisable(GL_CULL_FACE);
   else
   {
      glEnable(GL_CULL_FACE);
      glCullFace(st.rs.cullMode == DkFace_Front ? GL_FRONT : st.rs.cullMode == DkFace_Back ? GL_BACK : GL_FRONT_AND_BACK);
   }
   glPolygonMode(GL_FRONT_AND_BACK, st.rs.polygonModeFront == DkPolygonMode_Line ? GL_LINE : GL_FILL);
   if (st.rs.depthBiasEnableMask & DkPolygonFlag_Fill)
      glEnable(GL_POLYGON_OFFSET_FILL);
   else
      glDisable(GL_POLYGON_OFFSET_FILL);
   glPolygonOffset(st.bias[1], st.bias[0]);

   if (st.ds.depthTestEnable)
      glEnable(GL_DEPTH_TEST);
   else
      glDisable(GL_DEPTH_TEST);
   glDepthFunc(compare(st.ds.depthCompareOp));
   if (st.ds.stencilTestEnable)
      glEnable(GL_STENCIL_TEST);
   else
      glDisable(GL_STENCIL_TEST);
   glStencilOpSeparate(GL_FRONT, stencil_op(st.ds.stencilFrontFailOp), stencil_op(st.ds.stencilFrontDepthFailOp), stencil_op(st.ds.stencilFrontPassOp));
   glStencilOpSeparate(GL_BACK, stencil_op(st.ds.stencilBackFailOp), stencil_op(st.ds.stencilBackDepthFailOp), stencil_op(st.ds.stencilBackPassOp));
   glStencilFuncSeparate(GL_FRONT, compare(st.ds.stencilFrontCompareOp), st.stencil_ref, (GLuint)st.stencil_mask);
   glStencilFuncSeparate(GL_BACK, compare(st.ds.stencilBackCompareOp), st.stencil_ref, (GLuint)st.stencil_mask);
   masks();

   for (u = 0; u < 2; u++)
   {
      const unsigned char *p = st.ubo_size[0][u] ? at_iova(st.ubo[0][u], st.ubo_size[0][u]) : NULL;
      if (st.ubo[0][u] != st.ubo[1][u])
         bad("the stages have different uniforms, which this does not do");
      if (!p)
         continue;
      glNamedBufferData(gl_ub[u], st.ubo_size[0][u], p, GL_STREAM_DRAW);
      glBindBufferBase(GL_UNIFORM_BUFFER, u, gl_ub[u]);
   }
   for (u = 0; u < UNITS; u++)
   {
      unsigned id = st.tex[u] & 0xfffff, sampler = st.tex[u] >> 20, k, i;
      const void *d = id < st.num_images ? at_iova(st.images + (u64)id * sizeof(DkImageDescriptor), sizeof(DkImageDescriptor)) : NULL;
      const void *s = sampler < st.num_samplers ? at_iova(st.samplers + (u64)sampler * sizeof(DkSamplerDescriptor), sizeof(DkSamplerDescriptor)) : NULL;
      image_t *im = NULL;
      GLuint gl;
      if (!d || !s)
         continue;
      for (k = (unsigned)((uintptr_t)d >> 5) % MAX_DESCS; descs[k].at && descs[k].at != d; k = (k + 1) % MAX_DESCS) ;
      if (descs[k].at)
         im = image_at(descs[k].iova);
      for (i = 0; i < 255 && samplers[i].at != s; i++) ;
      if (!im)
      {
         bad("a texture whose image is gone or never was");
         continue;
      }
      im->sampled = st.waits + 1;
      gl = texture(im);
      for (k = (unsigned)((uintptr_t)d >> 5) % MAX_DESCS; descs[k].at != d; k = (k + 1) % MAX_DESCS) ;
      if (descs[k].v.dsSource == DkDsSource_Stencil)
      {
         if (!im->stencil)
         {
            glGenTextures(1, &im->stencil);
            glTextureView(im->stencil, GL_TEXTURE_2D, gl, format_of(im)->internal, 0, 1, 0, 1);
            glTextureParameteri(im->stencil, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX);
         }
         /* the format's own order of components: stencil is the second */
         {
            static const GLint second[4] = { GL_ZERO, GL_RED, GL_ZERO, GL_ONE };
            glTextureParameteriv(im->stencil, GL_TEXTURE_SWIZZLE_RGBA, second);
         }
         gl = im->stencil;
      }
      else
      {
         static const GLint from[] = { GL_ZERO, GL_ONE, GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA };
         GLint sw[4];
         for (k = 0, i = (unsigned)((uintptr_t)d >> 5) % MAX_DESCS; descs[i].at != d; i = (i + 1) % MAX_DESCS) ;
         for (k = 0; k < 4; k++)
            sw[k] = from[descs[i].v.swizzle[k]];
         glTextureParameteriv(gl, GL_TEXTURE_SWIZZLE_RGBA, sw);
      }
      glBindTextureUnit(u, gl);
      for (i = 0; i < 255 && samplers[i].at != s; i++) ;
      glBindSampler(u, samplers[i].at == s ? samplers[i].gl : 0);
   }
}

static void attributes(void)
{
   unsigned i;
   for (i = 0; i < 8; i++)
   {
      const DkVtxAttribState *a = &st.at[i];
      GLint n = a->size == DkVtxAttribSize_1x32 ? 1 : a->size == DkVtxAttribSize_2x32 ? 2 : a->size == DkVtxAttribSize_3x32 ? 3 : 4;
      if (i >= st.num_attribs)
      {
         glDisableVertexAttribArray(i);
         continue;
      }
      if (a->size != DkVtxAttribSize_4x8 && a->type != DkVtxAttribType_Float)
         bad("a vertex attribute this does not know");
      glEnableVertexAttribArray(i);
      glVertexAttribPointer(i, n, a->size == DkVtxAttribSize_4x8 ? GL_UNSIGNED_BYTE : GL_FLOAT,
            a->size == DkVtxAttribSize_4x8, (GLsizei)st.stride, (const void *)(uintptr_t)a->offset);
   }
}

static void run_draw(const op_t *o)
{
   dkgl_draws++;
   if (!st.have_target)
      bad("a draw with no target");
   draw_state();
   glBindVertexArray(vao);
   if (st.sb && !strcmp(dksh_names[st.vs].name, "quad_vert"))       /* the one that reads it */
   {
      /* whole, but once for a list and an address */
      unsigned k = stored[0] == st.sb ? 0 : stored[1] == st.sb ? 1 : 2;
      if (k == 2)
      {
         const unsigned char *p = at_iova(st.sb, st.sb_size);
         k = stored[0] ? 1 : 0;
         if (!p)
            bad("a storage buffer that is not there");
         else
            glNamedBufferData(gl_sb[k], st.sb_size, p, GL_STREAM_DRAW);
         stored[k] = st.sb;
      }
      glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, gl_sb[k]);
   }
   if (o->kind == OP_DRAW)
   {
      const unsigned char *vb;
      unsigned i;
      for (i = 0; i < 8; i++)
         glDisableVertexAttribArray(i);
      if (st.num_attribs)
      {
         vb = at_iova(st.vb + (u64)o->first * st.stride, (u64)o->n * st.stride);
         if (!vb || (u64)(o->first + o->n) * st.stride > st.vb_size)
         {
            bad("a draw's vertices are not there");
            return;
         }
         glNamedBufferData(gl_vb, (GLsizeiptr)o->n * st.stride, vb, GL_STREAM_DRAW);
         glBindBuffer(GL_ARRAY_BUFFER, gl_vb);
         attributes();
      }
      glDrawArrays((GLenum)o->base, st.num_attribs ? 0 : (GLint)o->first, (GLsizei)o->n);
      return;
   }
   {
      const unsigned size = st.ib_format == DkIdxFormat_Uint16 ? 2 : 4;
      const unsigned char *ib = at_iova(st.ib + (u64)o->first * size, (u64)o->n * size);
      const unsigned char *vb;
      unsigned i, top = 0;
      if (!ib)
      {
         bad("a draw's indices are not there");
         return;
      }
      for (i = 0; i < o->n; i++)
      {
         unsigned v = size == 2 ? ((const unsigned short *)(const void *)ib)[i] : ((const unsigned *)(const void *)ib)[i];
         if (v > top)
            top = v;
      }
      glNamedBufferData(gl_ib, (GLsizeiptr)o->n * size, ib, GL_STREAM_DRAW);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl_ib);
      for (i = 0; i < 8; i++)
         glDisableVertexAttribArray(i);
      if (!st.num_attribs)      /* the shader reads them itself */
      {
         glDrawElements(GL_TRIANGLES, (GLsizei)o->n, size == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, NULL);
         return;
      }
      /* the vertices it can reach, and no more */
      vb = at_iova(st.vb + (u64)o->base * st.stride, (u64)(top + 1) * st.stride);
      if (!vb || (u64)(o->base + (int)top + 1) * st.stride > st.vb_size)
      {
         bad("a draw's vertices are not there");
         return;
      }
      glNamedBufferData(gl_vb, (GLsizeiptr)(top + 1) * st.stride, vb, GL_STREAM_DRAW);
      glBindBuffer(GL_ARRAY_BUFFER, gl_vb);
      attributes();
      glDrawElements(GL_TRIANGLES, (GLsizei)o->n, size == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, NULL);
   }
}

static void run_op(const op_t *o)
{
   image_t *im, *to;
   const format_t *f;
   unsigned i;
   /* neither engine waits for the other by itself, nor the 3D engine for the
    * copy engine with less than a full barrier */
   switch (o->kind)
   {
      case OP_DRAW: case OP_DRAW_INDEXED: case OP_CLEAR: case OP_CLEAR_DS:
         if (st.copied)
            bad("a draw with no full barrier after a copy");
         /* nor does a draw for the pixels of those before it */
         for (i = 0; i < 3 && o->kind != OP_CLEAR_DS; i++)
            if (st.colour[i] && (im = image_at(st.colour[i])) && im->sampled == st.waits + 1)
               bad("a target that a draw before may still be sampling");
         st.drawn = 1;
         break;
      case OP_COPY: case OP_UPLOAD: case OP_READ: case OP_COPY_BUFFER:
         if (st.drawn)
            bad("a copy with no barrier after a draw");
         st.copied = 1;
         break;
   }
   switch (o->kind)
   {
      case OP_BARRIER:
         if (o->n >= DkBarrier_Fragments)
            st.waits++;
         if (o->n == DkBarrier_Full)
            st.copied = 0;
         if (o->n >= DkBarrier_Primitives)
            st.drawn = 0;
         break;
      case OP_SHADERS:  st.vs = o->u.i[0]; st.fs = o->u.i[1]; break;
      case OP_UBO:      st.ubo[o->n][o->first] = o->addr; st.ubo_size[o->n][o->first] = o->size; break;
      case OP_TEX:      memcpy(&st.tex[o->first], o->u.tex, o->n * sizeof(st.tex[0])); break;
      case OP_STORAGE:  st.sb = o->addr; st.sb_size = o->size; break;
      case OP_PUSH:
      {
         unsigned char *p = at_iova(o->addr, o->size);
         if (p)
            memcpy(p, o->u.data, o->size);
         else
            bad("constants written to nowhere");
         break;
      }
      case OP_COPY_BUFFER:
      {
         const unsigned char *a = at_iova(o->addr, o->size);
         unsigned char *b = at_iova(o->addr2, o->size);
         if (a && b)
            memcpy(b, a, o->size);
         else
            bad("a copy of memory that is not there");
         stored[0] = stored[1] = 0;
         break;
      }
      case OP_IMAGES:   st.images = o->addr; st.num_images = o->n; break;
      case OP_SAMPLERS: st.samplers = o->addr; st.num_samplers = o->n; break;
      case OP_RASTER:   st.rs = o->u.rs; break;
      case OP_COLOR:
         for (i = 0; i < 3; i++)
         {
            if (o->u.cs.blendEnableMask & (1u << i))
               glEnablei(GL_BLEND, i);
            else
               glDisablei(GL_BLEND, i);
         }
         break;
      case OP_WRITE:    st.cw = o->u.cw; break;
      case OP_BLEND:
         if (o->u.bl.colorBlendOp != DkBlendOp_Add || o->u.bl.alphaBlendOp != DkBlendOp_Add)
            bad("a blend this does not know");
         glBlendFuncSeparate(factor(o->u.bl.srcColorBlendFactor), factor(o->u.bl.dstColorBlendFactor),
               factor(o->u.bl.srcAlphaBlendFactor), factor(o->u.bl.dstAlphaBlendFactor));
         break;
      case OP_DEPTH:    st.ds = o->u.ds; break;
      case OP_ATTRIB:   memcpy(st.at, o->u.at, sizeof(st.at)); st.num_attribs = o->n; break;
      case OP_STRIDE:   st.stride = o->n; break;
      case OP_VB:       st.vb = o->addr; st.vb_size = o->size; break;
      case OP_IB:       st.ib = o->addr; st.ib_format = (DkIdxFormat)o->n; break;
      case OP_VIEWPORT: st.vp = o->u.vp; break;
      case OP_SWIZZLE:  st.turned = o->u.sw.y == DkSwizzle_NegativeY; break;
      case OP_BIAS:     st.bias[0] = o->u.f[0]; st.bias[1] = o->u.f[2]; break;
      case OP_BOUNDS:
         if (o->n)
            bad("the depth bounds test, which Mesa's software drivers do not have");
         break;
      case OP_STENCIL:
         st.stencil_write = o->u.i[0];
         st.stencil_ref   = o->u.i[1];
         st.stencil_mask  = o->u.i[2];
         break;
      case OP_TARGET:
      {
         static const GLenum buffers[3] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2 };
         st.have_target = 1;
         glBindFramebuffer(GL_FRAMEBUFFER, fbo);
         for (i = 0; i < 4; i++)
         {
            u64 at = i < 3 ? o->u.to.colour[i] : o->u.to.depth;
            im     = image_at(at);
            if (i < 3)
               st.colour[i] = at;
            if (at && (!im || !(im->m.flags & DkImageFlags_UsageRender)))
            {
               bad("a target that is none");
               im = NULL;
            }
            glFramebufferTexture(GL_FRAMEBUFFER, i < 3 ? GL_COLOR_ATTACHMENT0 + i : GL_DEPTH_STENCIL_ATTACHMENT,
                  im ? texture(im) : 0, 0);
         }
         glDrawBuffers((GLsizei)o->n, buffers);
         if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            bad("targets that do not go together");
         break;
      }
      case OP_SCISSOR:
         glEnable(GL_SCISSOR_TEST);
         glScissor((GLint)o->u.sc.x, (GLint)o->u.sc.y, (GLsizei)o->u.sc.width, (GLsizei)o->u.sc.height);
         break;
      case OP_CLEAR:
         glColorMaski(o->first, o->n & 1, (o->n >> 1) & 1, (o->n >> 2) & 1, (o->n >> 3) & 1);
         glClearBufferfv(GL_COLOR, (GLint)o->first, o->u.f);
         masks();
         break;
      case OP_CLEAR_DS:
         glDepthMask(GL_TRUE);
         glStencilMask(o->first);
         glClearDepthf(o->u.f[0]);
         glClearStencil(o->base);
         glClear((o->n ? GL_DEPTH_BUFFER_BIT : 0) | (o->first ? GL_STENCIL_BUFFER_BIT : 0));
         masks();
         break;
      case OP_COPY:
         im = image_at(o->addr);
         to = image_at(o->addr2);
         if (!im || !to)
         {
            bad("a copy of an image that is none");
            break;
         }
         texture(im);
         texture(to);
         glCopyImageSubData(im->tex, im->target, 0, (GLint)o->from.x, (GLint)o->from.y, 0,
               to->tex, to->target, 0, (GLint)o->to.x, (GLint)o->to.y, 0,
               (GLsizei)o->from.width, (GLsizei)o->from.height, 1);
         break;
      case OP_UPLOAD:
      case OP_READ:
      {
         unsigned bytes;
         unsigned char *p;
         im = image_at(o->addr2);
         if (!im)
         {
            bad("a copy with an image that is none");
            break;
         }
         texture(im);
         f     = format_of(im);
         bytes = f->block ? (o->to.width + 3) / 4 * ((o->to.height + 3) / 4) * f->bytes
            : o->to.width * o->to.height * f->bytes;
         p     = at_iova(o->addr, bytes);
         if (!p)
         {
            bad("a copy with memory that is not there");
            break;
         }
         glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
         glPixelStorei(GL_PACK_ALIGNMENT, 1);
         if (o->kind == OP_READ)
            glGetTextureSubImage(im->tex, 0, (GLint)o->to.x, (GLint)o->to.y, 0, (GLsizei)o->to.width,
                  (GLsizei)o->to.height, 1, f->format, f->type, (GLsizei)bytes, p);
         else if (f->block && im->target == GL_TEXTURE_2D)
            glCompressedTextureSubImage2D(im->tex, (GLint)o->level, 0, 0, (GLsizei)o->to.width,
                  (GLsizei)o->to.height, f->internal, (GLsizei)bytes, p);
         else if (f->block)
         {
            glBindTexture(GL_TEXTURE_CUBE_MAP, im->tex);
            glCompressedTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + o->to.z, (GLint)o->level, 0, 0,
                  (GLsizei)o->to.width, (GLsizei)o->to.height, f->internal, (GLsizei)bytes, p);
         }
         else if (im->target == GL_TEXTURE_2D)
            glTextureSubImage2D(im->tex, (GLint)o->level, (GLint)o->to.x, (GLint)o->to.y, (GLsizei)o->to.width,
                  (GLsizei)o->to.height,
                  f->format, f->type, p);
         else
            glTextureSubImage3D(im->tex, (GLint)o->level, (GLint)o->to.x, (GLint)o->to.y, (GLint)o->to.z, (GLsizei)o->to.width,
                  (GLsizei)o->to.height, 1, f->format, f->type, p);
         break;
      }
      case OP_DRAW:
      case OP_DRAW_INDEXED:
         run_draw(o);
         break;
   }
   i = glGetError();
   if (i != GL_NO_ERROR)
   {
      fprintf(stderr, "dk_gl: OpenGL error %x at command %d\n", i, o->kind);
      bad("OpenGL will not do it");
   }
}

/* the next kickoff there is, as far as it goes: its lists, then the
 * fences it signals.  0: there is none */
static int run_kick(void)
{
   unsigned i;
   if (kicks_done == num_kicks)
      return 0;
   while (jobs_done < kicks[kicks_done % MAX_KICKS].jobs)
   {
      const list_t *l = jobs[jobs_done++];
      stored[0] = stored[1] = 0;        /* the CPU may have written since */
      for (i = 0; i < l->n; i++)
         run_op(&l->op[i]);
   }
   for (i = 0; i < kicks[kicks_done % MAX_KICKS].n; i++)
   {
      const entry_t *e = &kicks[kicks_done % MAX_KICKS].e[i];
      const u32 *w = (const u32 *)(const void *)at_iova(e->iova, (u64)e->words * 4), *end = w + e->words;
      if (!w)
      {
         bad("commands were given back that the GPU had still to read");
         continue;
      }
      while (w < end)
      {
         u32 head = *w++, count = (head >> 16) & 0x1fff;
         if ((head >> 29) == 4)
            continue;                    /* the data is in the word */
         if ((head >> 29) == 1 && (head & 0x1fff) == 0x6c0 && !((head >> 13) & 7) && count == 4 && !(w[3] & 3))
         {
            u32 *to = (u32 *)(void *)at_iova(((u64)w[0] << 32) | w[1], 4);
            if (to)
               *to = w[2];
         }
         w += count;
      }
   }
   kicks_done++;
   return 1;
}

Result nvGpuChannelCreate(NvGpuChannel *c, NvAddressSpace *a, NvChannelPriority p) { (void)a; (void)p; c->has_init = true; return 0; }
void   nvGpuChannelClose(NvGpuChannel *c) { c->has_init = false; num_entries = 0; }
Result nvGpuChannelZcullBind(NvGpuChannel *c, u64 iova) { (void)c; (void)iova; return 0; }
Result nvGpuChannelAppendEntry(NvGpuChannel *c, u64 iova, size_t cmds, u32 flags, u32 threshold)
{
   (void)flags; (void)threshold;
   if (num_entries == MAX_ENTRIES)
      return 1;
   entries[num_entries].iova    = iova;
   entries[num_entries++].words = (u32)cmds;
   c->num_entries++;
   return 0;
}
Result nvGpuChannelKickoff(NvGpuChannel *c)
{
   unsigned at = 0;
   do
   {
      unsigned k = num_kicks % MAX_KICKS, n = num_entries - at;
      if (num_kicks - kicks_done == MAX_KICKS)
         run_kick();
      if (n > 64)
         n = 64;
      memcpy(kicks[k].e, entries + at, n * sizeof(entry_t));
      kicks[k].n    = n;
      kicks[k].jobs = num_jobs;
      num_kicks++;
      at += n;
   } while (at < num_entries);
   num_entries    = 0;
   c->num_entries = 0;
   return 0;
}
Result nvGpuChannelGetErrorNotification(NvGpuChannel *c, NvNotification *n) { (void)c; memset(n, 0, sizeof(*n)); return 0; }
Result nvGpuChannelGetErrorInfo(NvGpuChannel *c, NvError *e) { (void)c; memset(e, 0, sizeof(*e)); return 0; }
u32    nvGpuChannelGetSyncpointId(NvGpuChannel *c) { (void)c; return 1; }
void   nvGpuChannelGetFence(NvGpuChannel *c, NvFence *f) { *f = c->fence; }
void   nvGpuChannelIncrFence(NvGpuChannel *c) { c->fence.value++; }
Result nvFenceWait(NvFence *f, s32 timeout_us)
{
   (void)f; (void)timeout_us;
   if (!may_wait)
      bad("the backend waits for the GPU");
   if (!run_kick())
   {
      bad("a wait for what was never handed to the GPU");
      exit(1);
   }
   return 0;
}
Result nvMultiFenceCreate(NvMultiFence *m, const NvFence *f) { m->num_fences = 1; m->fences[0] = *f; return 0; }
Result nvMultiFenceWait(NvMultiFence *m, s32 timeout_us) { (void)m; (void)timeout_us; return 0; }

/* --- in front of the library -------------------------------------------- */

void dkMemBlockDestroy(DkMemBlock mem)
{
   u64 base = dkMemBlockGetGpuAddr(mem);
   int i, j;
   /* its images go, under whichever of its addresses they have */
   for (j = 0; j < MAX_MAPS && !(maps[j].cpu && maps[j].iova == base); j++) ;
   for (i = 0; j < MAX_MAPS && i < MAX_IMAGES; i++)
   {
      int k;
      if (!images[i].iova)
         continue;
      for (k = 0; k < MAX_MAPS; k++)
         if (maps[k].cpu && maps[k].id == maps[j].id && images[i].iova >= maps[k].iova
               && images[i].iova < maps[k].iova + maps[k].size)
         {
            if (images[i].tex)
               glDeleteTextures(1, &images[i].tex);
            if (images[i].stencil)
               glDeleteTextures(1, &images[i].stencil);
            memset(&images[i], 0, sizeof(images[i]));
            break;
         }
   }
   real_dkMemBlockDestroy(mem);
}

void dkImageLayoutInitialize(DkImageLayout *o, DkImageLayoutMaker const *m)
{
   last_layout = *m;
   real_dkImageLayoutInitialize(o, m);
}

void dkImageInitialize(DkImage *o, DkImageLayout const *l, DkMemBlock mem, uint32_t offset)
{
   image_t *im;
   u64 iova;
   int i;
   if ((u64)offset + dkImageLayoutGetSize(l) > dkMemBlockGetSize(mem))
      bad("an image larger than its memory");
   if (offset % dkImageLayoutGetAlignment(l))
      bad("an image out of line");
   real_dkImageInitialize(o, l, mem, offset);
   iova = dkImageGetGpuAddr(o);
   im   = image_at(iova);
   for (i = 0; !im && i < MAX_IMAGES; i++)
      if (!images[i].iova)
         im = &images[i];
   if (!im)
   {
      bad("more images than this has room for");
      exit(1);
   }
   if (im->tex)
      glDeleteTextures(1, &im->tex);
   if (im->stencil)
      glDeleteTextures(1, &im->stencil);
   im->tex  = 0;
   im->stencil = 0;
   im->iova = iova;
   im->m    = last_layout;
}

void dkImageDescriptorInitialize(DkImageDescriptor *o, DkImageView const *v, bool store, bool decay)
{
   unsigned k;
   for (k = (unsigned)((uintptr_t)o >> 5) % MAX_DESCS; descs[k].at && descs[k].at != o; k = (k + 1) % MAX_DESCS) ;
   descs[k].at   = o;
   descs[k].iova = dkImageGetGpuAddr(v->pImage);
   descs[k].v    = *v;
   real_dkImageDescriptorInitialize(o, v, store, decay);
}

static GLenum wrap(DkWrapMode w)
{
   return w == DkWrapMode_Repeat ? GL_REPEAT : w == DkWrapMode_ClampToEdge ? GL_CLAMP_TO_EDGE
      : w == DkWrapMode_ClampToBorder ? GL_CLAMP_TO_BORDER : 0;
}

void dkSamplerDescriptorInitialize(DkSamplerDescriptor *o, DkSampler const *s)
{
   static const GLenum min[2][3] =
   {
      { GL_NEAREST, GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST_MIPMAP_LINEAR },
      { GL_LINEAR,  GL_LINEAR_MIPMAP_NEAREST,  GL_LINEAR_MIPMAP_LINEAR }
   };
   GLuint gl;
   float border[4];
   int i;
   for (i = 0; i < 255 && samplers[i].at && samplers[i].at != o; i++) ;
   if (!samplers[i].gl)
      glCreateSamplers(1, &samplers[i].gl);
   samplers[i].at = o;
   gl = samplers[i].gl;
   glSamplerParameteri(gl, GL_TEXTURE_MIN_FILTER, (GLint)min[s->minFilter == DkFilter_Linear][s->mipFilter - DkMipFilter_None]);
   glSamplerParameteri(gl, GL_TEXTURE_MAG_FILTER, s->magFilter == DkFilter_Linear ? GL_LINEAR : GL_NEAREST);
   glSamplerParameteri(gl, GL_TEXTURE_WRAP_S, (GLint)wrap(s->wrapMode[0]));
   glSamplerParameteri(gl, GL_TEXTURE_WRAP_T, (GLint)wrap(s->wrapMode[1]));
   glSamplerParameterf(gl, GL_TEXTURE_MIN_LOD, s->lodClampMin);
   glSamplerParameterf(gl, GL_TEXTURE_MAX_LOD, s->lodClampMax);
   glSamplerParameterf(gl, GL_TEXTURE_LOD_BIAS, s->lodBias);
   glSamplerParameterf(gl, GL_TEXTURE_MAX_ANISOTROPY_EXT, s->maxAnisotropy);
   for (i = 0; i < 4; i++)
      border[i] = s->borderColor[i].value_f;
   glSamplerParameterfv(gl, GL_TEXTURE_BORDER_COLOR, border);
   real_dkSamplerDescriptorInitialize(o, s);
}

/* which of the tree's shaders it is, by its code as it lies in memory */
void dkShaderInitialize(DkShader *o, DkShaderMaker const *m)
{
   const unsigned char *code = (const unsigned char *)dkMemBlockGetCpuAddr(m->codeMem) + m->codeOffset;
   int i, k;
   real_dkShaderInitialize(o, m);
   for (i = 0; i < 127 && shaders[i].obj && shaders[i].obj != o; i++) ;
   for (k = 0; k < DKSH_NAMES; k++)
   {
      const unsigned char *blob = dksh_names[k].code;
      unsigned control = blob[8] | (unsigned)blob[9] << 8 | (unsigned)blob[10] << 16 | (unsigned)blob[11] << 24;
      unsigned skip    = m->control ? control : 0;
      if (dksh_names[k].bytes - skip <= dkMemBlockGetSize(m->codeMem) - m->codeOffset
            && !memcmp(code, blob + skip, dksh_names[k].bytes - skip)
            && (!m->control || !memcmp(m->control, blob, control)))
         break;
   }
   if (k == DKSH_NAMES)
   {
      bad("a shader that is none of the tree's");
      return;
   }
   shaders[i].obj  = o;
   shaders[i].name = k;
}

DkCmdList dkCmdBufFinishList(DkCmdBuf cmd)
{
   DkCmdList real = real_dkCmdBufFinishList(cmd);
   list_t *l;
   for (l = lists; l && (l->cmd != cmd || l->list); l = l->next) ;
   if (l)
      l->list = real;
   return real;
}

void dkCmdBufClear(DkCmdBuf cmd)
{
   list_t *l;
   /* what was submitted has been taken; what was not is gone */
   for (l = lists; l; l = l->next)
      if (l->cmd == cmd)
      {
         l->cmd = NULL;
         l->list = 0;
      }
   real_dkCmdBufClear(cmd);
}

void dkCmdBufBindShaders(DkCmdBuf c, uint32_t mask, DkShader const *const *s, uint32_t n)
{
   op_t *o = note(c, OP_SHADERS);
   uint32_t i, j;
   o->u.i[0] = o->u.i[1] = -1;
   for (i = 0; i < n; i++)
      for (j = 0; j < 128; j++)
         if (shaders[j].obj == s[i])
            o->u.i[dksh_names[shaders[j].name].fragment] = shaders[j].name;
   if (o->u.i[0] < 0 || o->u.i[1] < 0)
   {
      bad("not a vertex and a fragment shader");
      o->u.i[0] = o->u.i[1] = 0;
   }
   real_dkCmdBufBindShaders(c, mask, s, n);
}
void dkCmdBufBindUniformBuffers(DkCmdBuf c, DkStage stage, uint32_t id, DkBufExtents const *b, uint32_t n)
{
   op_t *o = note(c, OP_UBO);
   if ((stage != DkStage_Vertex && stage != DkStage_Fragment) || id > 1 || n != 1)
      bad("a uniform buffer no shader has");
   o->n     = stage == DkStage_Fragment;
   o->first = id & 1;
   o->addr  = b->addr;
   o->size  = b->size;
   real_dkCmdBufBindUniformBuffers(c, stage, id, b, n);
}
void dkCmdBufBindTextures(DkCmdBuf c, DkStage stage, uint32_t id, DkResHandle const *h, uint32_t n)
{
   op_t *o = note(c, OP_TEX);
   if (stage != DkStage_Fragment || id + n > UNITS)
   {
      bad("textures no shader has");
      n = 0;
   }
   o->first = id;
   o->n     = n;
   memcpy(o->u.tex, h, n * sizeof(*h));
   real_dkCmdBufBindTextures(c, stage, id, h, n);
}
void dkCmdBufBindImageDescriptorSet(DkCmdBuf c, DkGpuAddr a, uint32_t n)
{
   op_t *o = note(c, OP_IMAGES);
   o->addr = a;
   o->n    = n;
   real_dkCmdBufBindImageDescriptorSet(c, a, n);
}
void dkCmdBufBindSamplerDescriptorSet(DkCmdBuf c, DkGpuAddr a, uint32_t n)
{
   op_t *o = note(c, OP_SAMPLERS);
   o->addr = a;
   o->n    = n;
   real_dkCmdBufBindSamplerDescriptorSet(c, a, n);
}
void dkCmdBufBindRenderTargets(DkCmdBuf c, DkImageView const *const *v, uint32_t n, DkImageView const *depth)
{
   op_t *o  = note(c, OP_TARGET);
   uint32_t i;
   if (!n || n > 3)
      bad("more targets than this has room for");
   for (i = 0; i < n && i < 3; i++)
      o->u.to.colour[i] = dkImageGetGpuAddr(v[i]->pImage);
   o->u.to.depth = depth ? dkImageGetGpuAddr(depth->pImage) : 0;
   o->n          = n;
   real_dkCmdBufBindRenderTargets(c, v, n, depth);
}
void dkCmdBufBindRasterizerState(DkCmdBuf c, DkRasterizerState const *s) { note(c, OP_RASTER)->u.rs = *s; real_dkCmdBufBindRasterizerState(c, s); }
void dkCmdBufBindColorState(DkCmdBuf c, DkColorState const *s) { note(c, OP_COLOR)->u.cs = *s; real_dkCmdBufBindColorState(c, s); }
void dkCmdBufBindColorWriteState(DkCmdBuf c, DkColorWriteState const *s) { note(c, OP_WRITE)->u.cw = *s; real_dkCmdBufBindColorWriteState(c, s); }
void dkCmdBufBindBlendStates(DkCmdBuf c, uint32_t id, DkBlendState const *s, uint32_t n) { note(c, OP_BLEND)->u.bl = *s; real_dkCmdBufBindBlendStates(c, id, s, n); }
void dkCmdBufBindDepthStencilState(DkCmdBuf c, DkDepthStencilState const *s) { note(c, OP_DEPTH)->u.ds = *s; real_dkCmdBufBindDepthStencilState(c, s); }
void dkCmdBufBindVtxAttribState(DkCmdBuf c, DkVtxAttribState const *s, uint32_t n)
{
   op_t *o = note(c, OP_ATTRIB);
   memcpy(o->u.at, s, n * sizeof(*s));
   o->n = n;
   real_dkCmdBufBindVtxAttribState(c, s, n);
}
void dkCmdBufBindVtxBufferState(DkCmdBuf c, DkVtxBufferState const *s, uint32_t n) { if (n) note(c, OP_STRIDE)->n = s->stride; real_dkCmdBufBindVtxBufferState(c, s, n); }
void dkCmdBufBindVtxBuffers(DkCmdBuf c, uint32_t id, DkBufExtents const *b, uint32_t n)
{
   op_t *o = note(c, OP_VB);
   o->addr = b->addr;
   o->size = b->size;
   real_dkCmdBufBindVtxBuffers(c, id, b, n);
}
void dkCmdBufBindIdxBuffer(DkCmdBuf c, DkIdxFormat f, DkGpuAddr a)
{
   op_t *o = note(c, OP_IB);
   o->addr = a;
   o->n    = f;
   real_dkCmdBufBindIdxBuffer(c, f, a);
}
void dkCmdBufSetViewports(DkCmdBuf c, uint32_t id, DkViewport const *v, uint32_t n) { note(c, OP_VIEWPORT)->u.vp = *v; real_dkCmdBufSetViewports(c, id, v, n); }
void dkCmdBufBarrier(DkCmdBuf c, DkBarrier mode, uint32_t flags) { note(c, OP_BARRIER)->n = mode; real_dkCmdBufBarrier(c, mode, flags); }
void dkCmdBufSetViewportSwizzles(DkCmdBuf c, uint32_t id, DkViewportSwizzle const *s, uint32_t n) { note(c, OP_SWIZZLE)->u.sw = *s; real_dkCmdBufSetViewportSwizzles(c, id, s, n); }
void dkCmdBufSetScissors(DkCmdBuf c, uint32_t id, DkScissor const *s, uint32_t n) { note(c, OP_SCISSOR)->u.sc = *s; real_dkCmdBufSetScissors(c, id, s, n); }
void dkCmdBufSetDepthBias(DkCmdBuf c, float a, float b, float s)
{
   op_t *o = note(c, OP_BIAS);
   o->u.f[0] = a;
   o->u.f[2] = s;
   real_dkCmdBufSetDepthBias(c, a, b, s);
}
void dkCmdBufSetDepthBounds(DkCmdBuf c, bool on, float a, float b)
{
   op_t *o = note(c, OP_BOUNDS);
   o->n      = on;
   o->u.f[0] = a;
   o->u.f[1] = b;
   real_dkCmdBufSetDepthBounds(c, on, a, b);
}
void dkCmdBufSetStencil(DkCmdBuf c, DkFace f, uint8_t write, uint8_t ref, uint8_t mask)
{
   op_t *o = note(c, OP_STENCIL);
   if (f != DkFace_FrontAndBack)
      bad("a stencil face at a time, which this does not do");
   o->u.i[0] = write;
   o->u.i[1] = ref;
   o->u.i[2] = mask;
   real_dkCmdBufSetStencil(c, f, write, ref, mask);
}
void dkCmdBufClearColor(DkCmdBuf c, uint32_t id, uint32_t mask, const void *data)
{
   op_t *o = note(c, OP_CLEAR);
   memcpy(o->u.f, data, sizeof(float) * 4);
   o->n     = mask;
   o->first = id;
   real_dkCmdBufClearColor(c, id, mask, data);
}
void dkCmdBufClearDepthStencil(DkCmdBuf c, bool depth, float value, uint8_t mask, uint8_t stencil)
{
   op_t *o = note(c, OP_CLEAR_DS);
   o->n      = depth;
   o->first  = mask;
   o->base   = stencil;
   o->u.f[0] = value;
   real_dkCmdBufClearDepthStencil(c, depth, value, mask, stencil);
}
void dkCmdBufDraw(DkCmdBuf c, DkPrimitive p, uint32_t n, uint32_t instances, uint32_t first, uint32_t first_instance)
{
   op_t *o = note(c, OP_DRAW);
   if ((p != DkPrimitive_Triangles && p != DkPrimitive_TriangleStrip) || instances != 1 || first_instance)
      bad("a draw this does not know");
   o->base  = p == DkPrimitive_Triangles ? GL_TRIANGLES : GL_TRIANGLE_STRIP;
   o->n     = n;
   o->first = first;
   real_dkCmdBufDraw(c, p, n, instances, first, first_instance);
}
void dkCmdBufDrawIndexed(DkCmdBuf c, DkPrimitive p, uint32_t n, uint32_t instances, uint32_t first, int32_t base, uint32_t first_instance)
{
   op_t *o = note(c, OP_DRAW_INDEXED);
   if (p != DkPrimitive_Triangles || instances != 1 || first_instance)
      bad("a draw this does not know");
   o->n     = n;
   o->first = first;
   o->base  = base;
   real_dkCmdBufDrawIndexed(c, p, n, instances, first, base, first_instance);
}
void dkCmdBufPushConstants(DkCmdBuf c, DkGpuAddr a, uint32_t whole, uint32_t offset, uint32_t size, const void *data)
{
   op_t *o = note(c, OP_PUSH);
   if (size > sizeof(o->u.data) || offset + size > whole)
      bad("more constants than there is room for");
   else
      memcpy(o->u.data, data, size);
   o->addr = a + offset;
   o->size = size;
   real_dkCmdBufPushConstants(c, a, whole, offset, size, data);
}
void dkCmdBufBindStorageBuffers(DkCmdBuf c, DkStage stage, uint32_t id, DkBufExtents const *b, uint32_t n)
{
   op_t *o = note(c, OP_STORAGE);
   if (stage != DkStage_Vertex || id != 2 || n != 1)
      bad("a storage buffer no shader has");
   o->addr = b->addr;
   o->size = b->size;
   real_dkCmdBufBindStorageBuffers(c, stage, id, b, n);
}
void dkCmdBufCopyBuffer(DkCmdBuf c, DkGpuAddr from, DkGpuAddr to, uint32_t size)
{
   op_t *o  = note(c, OP_COPY_BUFFER);
   o->addr  = from;
   o->addr2 = to;
   o->size  = size;
   real_dkCmdBufCopyBuffer(c, from, to, size);
}
void dkCmdBufCopyImage(DkCmdBuf c, DkImageView const *v, DkImageRect const *r, DkImageView const *w, DkImageRect const *q, uint32_t flags)
{
   op_t *o  = note(c, OP_COPY);
   o->addr  = dkImageGetGpuAddr(v->pImage);
   o->addr2 = dkImageGetGpuAddr(w->pImage);
   o->from  = *r;
   o->to    = *q;
   real_dkCmdBufCopyImage(c, v, r, w, q, flags);
}
void dkCmdBufCopyBufferToImage(DkCmdBuf c, DkCopyBuf const *b, DkImageView const *v, DkImageRect const *r, uint32_t flags)
{
   op_t *o  = note(c, OP_UPLOAD);
   o->addr  = b->addr;
   o->addr2 = dkImageGetGpuAddr(v->pImage);
   o->to    = *r;
   o->level = v->mipLevelOffset;
   real_dkCmdBufCopyBufferToImage(c, b, v, r, flags);
}
void dkCmdBufCopyImageToBuffer(DkCmdBuf c, DkImageView const *v, DkImageRect const *r, DkCopyBuf const *b, uint32_t flags)
{
   op_t *o  = note(c, OP_READ);
   o->addr  = b->addr;
   o->addr2 = dkImageGetGpuAddr(v->pImage);
   o->to    = *r;
   real_dkCmdBufCopyImageToBuffer(c, v, r, b, flags);
}

void dkQueueSubmitCommands(DkQueue q, DkCmdList list)
{
   list_t *l;
   for (l = lists; l && l->list != list; l = l->next) ;
   real_dkQueueSubmitCommands(q, list);
   if (!l)
      return;                            /* barriers and no more */
   if (num_jobs == cap_jobs)
   {
      cap_jobs = cap_jobs ? cap_jobs * 2 : 256;
      jobs     = (list_t **)realloc(jobs, cap_jobs * sizeof(*jobs));
   }
   jobs[num_jobs++] = l;
}

/* --- for the test ------------------------------------------------------- */

void dkgl_may_wait(int yes) { may_wait = yes; }

void dkgl_run(unsigned behind)
{
   while (num_kicks - kicks_done > behind)
      run_kick();
}

int dkgl_read(const DkImage *image, unsigned char *rgba, unsigned w, unsigned h)
{
   image_t *im = image_at(dkImageGetGpuAddr(image));
   if (!im || !im->tex || im->m.dimensions[0] != w || im->m.dimensions[1] != h
         || !(im->m.flags & DkImageFlags_Usage2DEngine))
      return 0;
   glPixelStorei(GL_PACK_ALIGNMENT, 1);
   glGetTextureImage(im->tex, 0, GL_RGBA, GL_UNSIGNED_BYTE, (GLsizei)(w * h * 4), rgba);
   return 1;
}

DkDevice dkgl_start(const char *dir)
{
   static const EGLint cfg_attr[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE };
   static const EGLint attr[] = { EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
      EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE };
   EGLDisplay dpy;
   EGLConfig cfg;
   EGLContext ctx;
   EGLint n = 0;
   DkDeviceMaker m;

   shader_dir = dir;
   dpy = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
   if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, NULL, NULL) || !eglBindAPI(EGL_OPENGL_API)
         || !eglChooseConfig(dpy, cfg_attr, &cfg, 1, &n) || n < 1)
      return NULL;
   ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, attr);
   if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
      return NULL;
   glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
   glCreateVertexArrays(1, &vao);
   glCreateFramebuffers(1, &fbo);
   glCreateBuffers(1, &gl_vb);
   glCreateBuffers(1, &gl_ib);
   glCreateBuffers(2, gl_ub);
   glCreateBuffers(2, gl_sb);
   st.stencil_write = 0xff;
   st.cw.masks      = 0xffffffffu;

   dkDeviceMakerDefaults(&m);
   m.flags = DkDeviceFlags_DepthZeroToOne | DkDeviceFlags_OriginUpperLeft;
   return dkDeviceCreate(&m);
}

void dkgl_stop(DkDevice device)
{
   /* the library ends the run itself if there is a queue or a block of
    * memory left */
   dkDeviceDestroy(device);
}
