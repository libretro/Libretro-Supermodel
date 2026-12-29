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
 * rhi_metal.c
 *
 * The renderer on Metal: macOS, iOS and tvOS.
 *
 * Written in C. Metal is reached through the Objective-C runtime, each message
 * sent as the function its method is: objc_msgSend() cast to that method's own
 * prototype. No message here returns a structure. What a call hands out without
 * a reference lives in an autorelease pool of the entry that made the call.
 *
 * The shaders are AIR, the Apple Intermediate Representation, in Metal's
 * library container: shaders/air.h, which Tools/shaders/regen.sh makes of the
 * GLSL in shaders/glsl. There is no Metal shading language anywhere and nothing
 * is compiled from source; every pipeline state is made when the context comes
 * up. Where the AIR has its resources: the view's constants are buffer 0 and a
 * draw's (the push block) buffer 1 of both stages, vertices are buffer 2, and a
 * texture and its sampler have the number of their binding.
 *
 * The device and the command queue are the frontend's (libretro_metal.h). A
 * frame is one command buffer, committed before the picture is handed over.
 * Command buffers on a queue run in the order they were committed and keep
 * what they use, so there is no fence and nothing is ever waited for:
 *
 *   - What the CPU writes for a frame (this frame's vertices, the overlay's,
 *     the memory uploads are copied out of, the line of sight results) belongs
 *     to one of a ring of frames. A frame is written again once the command
 *     buffer that read it says it has completed, which is asked and never
 *     waited for. With none free, frame_begin() fails and the frame is not
 *     drawn.
 *   - Textures and the static vertices are the GPU's alone. An upload is a copy
 *     in the frame's command buffer, behind the frames that still read the old
 *     contents. One that comes while no frame is free goes out in a command
 *     buffer of its own with memory of its own: it cannot be dropped.
 *   - A line of sight is a copy of one depth and one stencil value into the
 *     frame's memory. What a request gave is read when its frame has
 *     completed; until then the last value known stands.
 *
 * The scene's layers are stored bottom row first, as rhi.h has it: clip space
 * y is flipped for them, and viewports, the fragment's position and the line of
 * sight then mean what they mean to OpenGL. Depth is the rasterizer's own:
 * scene.frag writes none here (see scene.vert), so an Apple GPU sorts out
 * hidden fragments before it shades them. The depth buffers are copied and
 * read between passes, so they cannot live in tile memory alone.
 */

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <TargetConditionals.h>
#include <objc/message.h>
#include <objc/runtime.h>

#include "rhi.h"
#include <libretro_metal.h>

#include "shaders/air.h"

/* Of libdispatch. Its header has this only where the compiler has blocks.
 * Without a destructor the data is copied. */
extern id dispatch_data_create(const void *buffer, size_t size, void *queue, void *destructor);

typedef unsigned long mtl_uint;         /* NSUInteger */

/* From Metal's headers */
#define MTL_FORMAT_R16                20
#define MTL_FORMAT_RGBA8              70
#define MTL_FORMAT_DEPTH32_STENCIL8   260
#define MTL_STORAGE_SHARED            0
#define MTL_STORAGE_PRIVATE           2
#define MTL_RESOURCE_STORAGE(m)       ((mtl_uint)(m) << 4)
#define MTL_USAGE_SHADER_READ         1
#define MTL_USAGE_RENDER_TARGET       4
#define MTL_VERTEX_UCHAR4_NORM        9
#define MTL_VERTEX_FLOAT              28
#define MTL_VERTEX_FLOAT2             29
#define MTL_VERTEX_FLOAT3             30
#define MTL_VERTEX_FLOAT4             31
#define MTL_BLEND_ONE                 1
#define MTL_BLEND_SRC_ALPHA           4
#define MTL_BLEND_INV_SRC_ALPHA       5
#define MTL_WRITE_ALPHA               1
#define MTL_WRITE_COLOURS             14
#define MTL_COMPARE_EQUAL             2
#define MTL_COMPARE_GREATER_EQUAL     6
#define MTL_COMPARE_ALWAYS            7
#define MTL_STENCIL_KEEP              0
#define MTL_STENCIL_REPLACE           2
#define MTL_STENCIL_INCREMENT_CLAMP   3
#define MTL_FILTER_LINEAR             1
#define MTL_PRIMITIVE_TRIANGLE        3
#define MTL_PRIMITIVE_TRIANGLE_STRIP  4
#define MTL_INDEX_UINT16              0
#define MTL_LOAD_DONT_CARE            0
#define MTL_LOAD_LOAD                 1
#define MTL_LOAD_CLEAR                2
#define MTL_STORE                     1
#define MTL_STATUS_COMPLETED          4
#define MTL_BLIT_DEPTH                1
#define MTL_BLIT_STENCIL              2

typedef struct { mtl_uint width, height, depth; } mtl_size_t;
typedef struct { mtl_uint x, y, z; } mtl_origin_t;
typedef struct { mtl_uint x, y, width, height; } mtl_scissor_t;
typedef struct { double red, green, blue, alpha; } mtl_color_t;
typedef struct { double x, y, width, height, znear, zfar; } mtl_viewport_t;

/* Where the AIR has them */
#define MTL_BUFFER_VIEW      0
#define MTL_BUFFER_PUSH      1
#define MTL_BUFFER_VERTICES  2

/* The texture memory: the second page below the first. The Real3D has levels
 * down to two texels. */
#define MTL_BANK_HEIGHT      (RHI_BANK_HEIGHT * 2)
#define MTL_SHEET_PAGES      8           /* below each other. 8192 rows is what there can be everywhere. */
#define MTL_BANK_LEVELS      11

#define MTL_FRAMES           3
#define MTL_OUTPUTS          4
#define MTL_STAGING          (8u << 20)
#define MTL_MAX_STAGING      32
#define MTL_DYNAMIC_SIZE     (1u << 20) /* overlay vertices and indices */

enum
{
   MTL_PIPE_SCENE = 0,
   MTL_PIPE_MODEL2,
   MTL_PIPE_FOG,
   MTL_PIPE_COMPOSITE,
   MTL_PIPE_TILE,               /* as sampled, biquintic, bicubic */
   MTL_PIPE_RESOLVE = MTL_PIPE_TILE + 3,
   MTL_PIPE_UI,
   MTL_PIPE_UI_BLEND,
   MTL_PIPE_NAMCO22,            /* these once rhi_config_t.namco22 was set */
   MTL_PIPE_NAMCO22_BLENDED,
   MTL_PIPE_NAMCO22_ALPHA,
   MTL_PIPE_NAMCO22_MIX,
   MTL_PIPE_COUNT
};

enum
{
   MTL_FN_SCENE_VERT = 0,
   MTL_FN_MODEL2_VERT,
   MTL_FN_POST_VERT,
   MTL_FN_UI_VERT,
   MTL_FN_SCENE_FRAG,
   MTL_FN_MODEL2_FRAG,
   MTL_FN_FOG_FRAG,
   MTL_FN_COMPOSITE_FRAG,
   MTL_FN_TILE_FRAG,
   MTL_FN_TILE_BIQUINTIC_FRAG,
   MTL_FN_TILE_BICUBIC_FRAG,
   MTL_FN_RESOLVE_FRAG,
   MTL_FN_UI_FRAG,
   MTL_FN_NAMCO22_VERT,
   MTL_FN_NAMCO22_FRAG,
   MTL_FN_NAMCO22_MIX_FRAG,
   MTL_FN_COUNT
};

enum
{
   MTL_BLEND_NONE = 0,
   MTL_BLEND_ALPHA,
   MTL_BLEND_PREMULTIPLIED,
   MTL_BLEND_COLOUR,            /* as MTL_BLEND_ALPHA, with no alpha written */
   MTL_BLEND_ONLY_ALPHA         /* and nothing but that, as it is */
};

/* depth and stencil: 0 and 1 the scene's, for what is layered, and none */
#define MTL_DS_NONE  2
#define MTL_DS_COUNT 3

/* what is being encoded */
enum
{
   MTL_ENC_NONE = 0,
   MTL_ENC_BLIT,
   MTL_ENC_SCENE,               /* the scene, with its depth buffer */
   MTL_ENC_MAIN,
   MTL_ENC_OUTPUT               /* the output where it is not main */
};

/* What a frame is recorded with: written again only once the command buffer
 * that read it has completed */
typedef struct mtl_frame
{
   id flown;                    /* its last command buffer, kept. NULL: never used */
   id vertices;                 /* RHI_RAM_VERTS */
   id dynamic;
   id los;                      /* depth and stencil for each slot, eight bytes */
   id staging[MTL_MAX_STAGING];
   uint8_t *staging_map[MTL_MAX_STAGING];
   void *vertices_map;
   uint8_t *dynamic_map;
   uint8_t *los_map;
   unsigned staging_chunk, staging_used;
   uint32_t serial;             /* of flown */
   unsigned los_mask;           /* the slots flown copies into */
} mtl_frame_t;

typedef struct mtl_target
{
   id texture;
   uint32_t size;
} mtl_target_t;

static struct
{
   const struct retro_hw_render_interface_metal *iface;
   retro_log_printf_t log;
   id device, queue;

   id pipelines[MTL_PIPE_COUNT];
   id depth_states[MTL_DS_COUNT];
   id nearest, linear;

   id rom;                      /* RHI_ROM_VERTS */
   id bank;
   unsigned bank_pages;
   id tiles[2];
   id ui[RHI_UI_TEXTURES];
   mtl_target_t colour;
   mtl_target_t depth;
   mtl_target_t main;           /* only with a resolve pass */
   mtl_target_t outputs[MTL_OUTPUTS];
   mtl_frame_t frames[MTL_FRAMES];

   rhi_config_t config;
   unsigned frame_next;
   unsigned output_next;
   uint32_t serial;             /* of the command buffer committed last */

   /* what is being recorded */
   mtl_frame_t *frame;          /* NULL: nothing */
   mtl_target_t *output;        /* NULL outside of a frame */
   id cmd;                      /* kept */
   id encoder;                  /* kept */
   unsigned encoding;           /* MTL_ENC_* */

   /* what the encoder has, forgotten with it */
   id bound_pipeline;
   id bound_vertices;
   id bound_texture;
   uint32_t bound_ds;
   bool scissored;
   bool view_sent;

   rhi_view_t view;
   rhi_rect_t viewport;
   rhi_rect_t bottom;           /* the lower tile layer waits for main to be opened */
   float clear[4];
   uint32_t dynamic_used;
   bool bottom_pending;
   bool main_begun;
   bool output_begun;
   bool colour_clear;           /* the scene is to be cleared when next drawn into */
   bool depth_clear;            /* and so are depth and stencil */
   bool depth_clean;            /* they were cleared and nothing drawn with them */

   /* line of sight: the frame each slot was asked in last, and what is known */
   uint32_t los_asked[4];
   uint32_t los_serial[4];      /* of the frame los_depth and los_stencil are from */
   float los_depth[4];
   unsigned los_stencil[4];
   bool los_known[4];
   bool made;
   bool configured;             /* every picture is there */
} mt;

/* --- messages, by what they take and return --- */

/* objc_msgSend() goes on to the method with the arguments as they are: it has
 * to be called as what the method is, never as what it is declared. */
static void (*mtl_message)(void) = (void (*)(void))objc_msgSend;

#define MTL_SEL(name) sel_registerName(name)

/* What every draw sends */
static SEL mtl_sel_pipeline, mtl_sel_depth_state, mtl_sel_stencil_reference, mtl_sel_viewport, mtl_sel_scissor;
static SEL mtl_sel_vertex_buffer, mtl_sel_vertex_bytes, mtl_sel_fragment_bytes;
static SEL mtl_sel_fragment_texture, mtl_sel_fragment_sampler, mtl_sel_draw, mtl_sel_draw_indexed;

static id mtl_send(id object, const char *name)
{
   return ((id (*)(id, SEL))mtl_message)(object, MTL_SEL(name));
}

static id mtl_send_uint(id object, const char *name, mtl_uint value)
{
   return ((id (*)(id, SEL, mtl_uint))mtl_message)(object, MTL_SEL(name), value);
}

static id mtl_send_id(id object, const char *name, id value)
{
   return ((id (*)(id, SEL, id))mtl_message)(object, MTL_SEL(name), value);
}

static void mtl_set(id object, const char *name, mtl_uint value)
{
   ((void (*)(id, SEL, mtl_uint))mtl_message)(object, MTL_SEL(name), value);
}

static void mtl_set_u32(id object, const char *name, uint32_t value)
{
   ((void (*)(id, SEL, uint32_t))mtl_message)(object, MTL_SEL(name), value);
}

static void mtl_set_bool(id object, const char *name, bool value)
{
   ((void (*)(id, SEL, BOOL))mtl_message)(object, MTL_SEL(name), value ? 1 : 0);
}

static void mtl_set_id(id object, const char *name, id value)
{
   ((void (*)(id, SEL, id))mtl_message)(object, MTL_SEL(name), value);
}

/* The caller's to release */
static id mtl_new(const char *name)
{
   return mtl_send((id)objc_getClass(name), "new");
}

static void mtl_release(id *object)
{
   if (*object)
      mtl_send(*object, "release");
   *object = NULL;
}

static id mtl_pool_new(void)
{
   return mtl_new("NSAutoreleasePool");
}

static void mtl_pool_drain(id pool)
{
   mtl_send(pool, "drain");
}

static void mtl_log_error(const char *what, id error)
{
   id text = error ? mtl_send(error, "localizedDescription") : NULL;

   mt.log(RETRO_LOG_ERROR, "[Supermodel] Metal: %s: %s\n", what,
         text ? (const char *)mtl_send(text, "UTF8String") : "no reason given");
}

/* --- objects --- */

static id mtl_buffer_make(mtl_uint size, unsigned storage, void **map)
{
   id buffer = ((id (*)(id, SEL, mtl_uint, mtl_uint))mtl_message)(mt.device,
         MTL_SEL("newBufferWithLength:options:"), size, MTL_RESOURCE_STORAGE(storage));

   if (map)
   {
      *map = buffer ? (void *)mtl_send(buffer, "contents") : NULL;
      if (buffer && !*map)
         mtl_release(&buffer);
   }
   return buffer;
}

static id mtl_texture_make(mtl_uint format, unsigned width, unsigned height, unsigned levels, mtl_uint usage)
{
   id texture;
   id desc = mtl_new("MTLTextureDescriptor");

   mtl_set(desc, "setPixelFormat:", format);
   mtl_set(desc, "setWidth:", width);
   mtl_set(desc, "setHeight:", height);
   mtl_set(desc, "setMipmapLevelCount:", levels);
   mtl_set(desc, "setStorageMode:", MTL_STORAGE_PRIVATE);
   mtl_set(desc, "setUsage:", usage);
   texture = mtl_send_id(mt.device, "newTextureWithDescriptor:", desc);
   mtl_release(&desc);
   return texture;
}

static void mtl_target_free(mtl_target_t *t)
{
   mtl_release(&t->texture);
   t->size = 0;
}

static bool mtl_target_make(mtl_target_t *t, mtl_uint format, uint32_t size, mtl_uint usage)
{
   mtl_target_free(t);
   t->texture = mtl_texture_make(format, RHI_X(size), RHI_Y(size), 1, usage);
   if (!t->texture)
      return false;
   t->size = size;
   return true;
}

/* --- the ring of frames --- */

static bool mtl_frame_done(const mtl_frame_t *f)
{
   return !f->flown || (mtl_uint)mtl_send(f->flown, "status") >= MTL_STATUS_COMPLETED;
}

/* Takes what the line of sight copies of a completed frame left */
static void mtl_los_collect(mtl_frame_t *f)
{
   unsigned slot;

   for (slot = 0; slot < 4; slot++)
   {
      const uint8_t *data = f->los_map + slot * 8;

      if (!(f->los_mask & (1u << slot)) || (mt.los_known[slot] && (int32_t)(f->serial - mt.los_serial[slot]) <= 0))
         continue;
      memcpy(&mt.los_depth[slot], data, sizeof(float));
      mt.los_stencil[slot] = data[4];
      mt.los_serial[slot]  = f->serial;
      mt.los_known[slot]   = true;
   }
   f->los_mask = 0;
}

static void mtl_encoder_forget(void)
{
   mt.bound_pipeline = NULL;
   mt.bound_vertices = NULL;
   mt.bound_texture  = NULL;
   mt.bound_ds       = ~0u;
   mt.scissored      = false;
   mt.view_sent      = false;
}

static void mtl_encoder_end(void)
{
   if (mt.encoder)
      mtl_send(mt.encoder, "endEncoding");
   mtl_release(&mt.encoder);
   mt.encoding = MTL_ENC_NONE;
   mtl_encoder_forget();
}

/* A frame to record with. False while the GPU has not finished with any: the
 * next one in turn is asked, and nothing is waited for. */
static bool mtl_record(void)
{
   mtl_frame_t *f;
   id pool;

   if (mt.frame)
      return true;
   if (!mt.made)
      return false;
   f = &mt.frames[mt.frame_next % MTL_FRAMES];
   if (!mtl_frame_done(f))
      return false;
   if (f->flown)
      mtl_los_collect(f);
   pool   = mtl_pool_new();
   mt.cmd = mtl_send(mtl_send(mt.queue, "commandBuffer"), "retain");
   mtl_pool_drain(pool);
   if (!mt.cmd)
      return false;
   mtl_release(&f->flown);
   mt.frame_next++;
   f->staging_chunk = 0;
   f->staging_used  = 0;
   mt.frame         = f;
   mt.dynamic_used  = 0;
   return true;
}

static void mtl_commit(void)
{
   mtl_encoder_end();
   mtl_send(mt.cmd, "commit");
   mt.frame->flown  = mt.cmd;   /* kept, to ask whether it is done */
   mt.frame->serial = ++mt.serial;
   mt.cmd           = NULL;
   mt.frame         = NULL;
}

/* --- copies --- */

static id mtl_blit_open(void)
{
   id pool;

   if (mt.encoding == MTL_ENC_BLIT)
      return mt.encoder;
   mtl_encoder_end();
   pool       = mtl_pool_new();
   mt.encoder = mtl_send(mtl_send(mt.cmd, "blitCommandEncoder"), "retain");
   mtl_pool_drain(pool);
   if (mt.encoder)
      mt.encoding = MTL_ENC_BLIT;
   return mt.encoder;
}

/* Memory of the frame's for a copy to come out of. More chunks than a frame of
 * play takes are made when a game loads, and kept. */
static uint8_t *mtl_stage(uint32_t size, id *buffer, mtl_uint *offset)
{
   mtl_frame_t *f = mt.frame;

   size = (size + 15u) & ~15u;
   if (size > MTL_STAGING)
      return NULL;
   if (!f->staging[f->staging_chunk] || f->staging_used + size > MTL_STAGING)
   {
      unsigned chunk = f->staging[f->staging_chunk] ? f->staging_chunk + 1 : f->staging_chunk;

      if (chunk >= MTL_MAX_STAGING)
         return NULL;
      if (!f->staging[chunk])
      {
         void *map = NULL;

         f->staging[chunk]     = mtl_buffer_make(MTL_STAGING, MTL_STORAGE_SHARED, &map);
         f->staging_map[chunk] = (uint8_t *)map;
         if (!f->staging[chunk])
            return NULL;
      }
      f->staging_chunk = chunk;
      f->staging_used  = 0;
   }
   *buffer          = f->staging[f->staging_chunk];
   *offset          = f->staging_used;
   f->staging_used += size;
   return f->staging_map[f->staging_chunk] + *offset;
}

/* An upload: where its bytes go, and the encoder that copies them from there.
 * In the frame being recorded, or, with every frame still with the GPU, in a
 * command buffer and memory of this upload's own. */
typedef struct mtl_upload
{
   id pool;
   id cmd, encoder;             /* its own, or NULL */
   id blit;
   id buffer;
   mtl_uint offset;
   uint8_t *bytes;
} mtl_upload_t;

static bool mtl_upload_begin(mtl_upload_t *u, uint32_t size)
{
   void *map = NULL;

   memset(u, 0, sizeof(*u));
   if (!mt.made || !size)
      return false;
   if (mtl_record())
   {
      u->bytes = mtl_stage(size, &u->buffer, &u->offset);
      u->blit  = u->bytes ? mtl_blit_open() : NULL;
      return u->blit != NULL;
   }
   u->pool    = mtl_pool_new();
   u->buffer  = mtl_send(mtl_buffer_make((size + 15u) & ~15u, MTL_STORAGE_SHARED, &map), "autorelease");
   u->bytes   = (uint8_t *)map;
   u->cmd     = u->buffer ? mtl_send(mt.queue, "commandBuffer") : NULL;
   u->encoder = u->cmd ? mtl_send(u->cmd, "blitCommandEncoder") : NULL;
   u->blit    = u->encoder;
   if (!u->blit)
   {
      mtl_pool_drain(u->pool);
      return false;
   }
   return true;
}

/* The command buffer keeps the memory until it is done */
static void mtl_upload_end(mtl_upload_t *u)
{
   if (!u->pool)
      return;
   mtl_send(u->encoder, "endEncoding");
   mtl_send(u->cmd, "commit");
   mtl_pool_drain(u->pool);
}

/* Copies a rectangle of texels, @pitch bytes from row to row, into a level of a
 * texture, in as many pieces as the staging memory asks for */
static bool mtl_texture_upload(id texture, unsigned level, unsigned x, unsigned y, unsigned width, unsigned height,
      const void *texels, size_t pitch, unsigned texel_size)
{
   const uint8_t *src = (const uint8_t *)texels;
   const size_t row   = (size_t)width * texel_size;
   unsigned most      = (unsigned)(MTL_STAGING / row);

   while (height)
   {
      const unsigned rows = height < most ? height : most;
      mtl_upload_t u;
      mtl_origin_t at;
      mtl_size_t size;
      unsigned i;

      if (!rows || !mtl_upload_begin(&u, (uint32_t)(row * rows)))
         return false;
      if (row == pitch)
         memcpy(u.bytes, src, row * rows);
      else
      {
         for (i = 0; i < rows; i++)
            memcpy(u.bytes + i * row, src + i * pitch, row);
      }
      at.x        = x;
      at.y        = y;
      at.z        = 0;
      size.width  = width;
      size.height = rows;
      size.depth  = 1;
      ((void (*)(id, SEL, id, mtl_uint, mtl_uint, mtl_uint, mtl_size_t, id, mtl_uint, mtl_uint,
            mtl_origin_t))mtl_message)(u.blit,
            MTL_SEL("copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:"
               "toTexture:destinationSlice:destinationLevel:destinationOrigin:"),
            u.buffer, u.offset, (mtl_uint)row, (mtl_uint)(row * rows), size, texture, 0, level, at);
      mtl_upload_end(&u);
      src    += pitch * rows;
      y      += rows;
      height -= rows;
   }
   return true;
}

static void metal_bank_upload(unsigned page, unsigned level, unsigned x, unsigned y,
      unsigned width, unsigned height, const uint16_t *texels)
{
   if (!mt.bank || level >= MTL_BANK_LEVELS || page >= mt.bank_pages || !width || !height)
      return;
   /* see shaders/glsl/namco22_bank.inc */
   mtl_texture_upload(mt.bank, level, x + page / MTL_SHEET_PAGES * RHI_BANK_WIDTH, y + page % MTL_SHEET_PAGES * (RHI_BANK_HEIGHT >> level), width, height, texels,
         RHI_BANK_WIDTH * sizeof(uint16_t), sizeof(uint16_t));
}

static bool metal_tile_upload(unsigned layer, const uint32_t *texels, unsigned first, unsigned count)
{
   return mt.tiles[layer] && mtl_texture_upload(mt.tiles[layer], 0, 0, first, RHI_TILE_WIDTH, count,
         texels + first * RHI_TILE_PITCH,
         RHI_TILE_PITCH * sizeof(uint32_t), sizeof(uint32_t));
}

static void metal_ui_texture(unsigned slot, unsigned width, unsigned height, const uint32_t *texels)
{
   id texture;

   if (!mt.made || !width || !height || width > 8192 || height > 8192)
      return;
   /* these come while the renderer is set up. A frame under way keeps the old one. */
   texture = mtl_texture_make(MTL_FORMAT_RGBA8, width, height, 1, MTL_USAGE_SHADER_READ);
   if (!texture)
      return;
   mtl_release(&mt.ui[slot]);
   mt.ui[slot] = texture;
   mtl_texture_upload(texture, 0, 0, 0, width, height, texels, (size_t)width * 4, 4);
}

static void metal_rom_upload(unsigned first, unsigned count, const void *vertices)
{
   const uint8_t *src = (const uint8_t *)vertices;
   const unsigned most = MTL_STAGING / (unsigned)sizeof(rhi_vertex_t);

   if (!mt.rom || first + count > RHI_ROM_VERTS)
      return;
   while (count)
   {
      const unsigned n    = count < most ? count : most;
      const uint32_t size = n * (uint32_t)sizeof(rhi_vertex_t);
      mtl_upload_t u;

      if (!mtl_upload_begin(&u, size))
         return;
      memcpy(u.bytes, src, size);
      ((void (*)(id, SEL, id, mtl_uint, id, mtl_uint, mtl_uint))mtl_message)(u.blit,
            MTL_SEL("copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size:"),
            u.buffer, u.offset, mt.rom, (mtl_uint)first * sizeof(rhi_vertex_t), size);
      mtl_upload_end(&u);
      src   += size;
      first += n;
      count -= n;
   }
}

static void *metal_ram_map(void)
{
   return mtl_record() ? mt.frame->vertices_map : NULL;
}

static void metal_ram_unmap(unsigned count)
{
   (void)count;                 /* the GPU reads the memory itself */
}

/* --- passes --- */

static void mtl_attachment(id a, id texture, mtl_uint load)
{
   mtl_set_id(a, "setTexture:", texture);
   mtl_set(a, "setLoadAction:", load);
   mtl_set(a, "setStoreAction:", MTL_STORE);
}

static void mtl_clear_colour(id a, const float *colour)
{
   mtl_color_t c;

   c.red   = colour[0];
   c.green = colour[1];
   c.blue  = colour[2];
   c.alpha = colour[3];
   ((void (*)(id, SEL, mtl_color_t))mtl_message)(a, MTL_SEL("setClearColor:"), c);
}

/* Starts a pass over the pass descriptor's attachments. The descriptor is the
 * pool's. */
static bool mtl_pass_begin(id desc, unsigned encoding)
{
   mt.encoder = mtl_send(mtl_send_id(mt.cmd, "renderCommandEncoderWithDescriptor:", desc), "retain");
   if (!mt.encoder)
      return false;
   mt.encoding = encoding;
   return true;
}

/* A pass into one picture. @load: MTL_LOAD_*, cleared to @colour */
static bool mtl_picture_open(const mtl_target_t *t, unsigned encoding, mtl_uint load, const float *colour)
{
   id pool, desc, a;
   bool ok;

   if (mt.encoding == encoding)
      return true;
   mtl_encoder_end();
   pool = mtl_pool_new();
   desc = mtl_send((id)objc_getClass("MTLRenderPassDescriptor"), "renderPassDescriptor");
   a    = mtl_send_uint(mtl_send(desc, "colorAttachments"), "objectAtIndexedSubscript:", 0);
   mtl_attachment(a, t->texture, load);
   if (load == MTL_LOAD_CLEAR)
      mtl_clear_colour(a, colour);
   ok = mtl_pass_begin(desc, encoding);
   mtl_pool_drain(pool);
   return ok;
}

/* The scene with its depth buffer. What scene_begin and scene_pass asked to be
 * cleared is, by how the pass loads it: a pass that is open is ended for that. */
static bool mtl_scene_open(void)
{
   static const float none[4] = { 0.0f, 0.0f, 0.0f, 128.0f / 255.0f };   /* nothing there, and not translucent */
   id pool, desc, a;
   bool ok;

   if (mt.encoding == MTL_ENC_SCENE && !mt.colour_clear && !mt.depth_clear)
      return true;
   mtl_encoder_end();
   pool = mtl_pool_new();
   desc = mtl_send((id)objc_getClass("MTLRenderPassDescriptor"), "renderPassDescriptor");
   a    = mtl_send_uint(mtl_send(desc, "colorAttachments"), "objectAtIndexedSubscript:", 0);
   mtl_attachment(a, mt.colour.texture, mt.colour_clear ? MTL_LOAD_CLEAR : MTL_LOAD_LOAD);
   if (mt.colour_clear)
      mtl_clear_colour(a, none);
   /* reverse z: 0 is the far end */
   a = mtl_send(desc, "depthAttachment");
   mtl_attachment(a, mt.depth.texture, mt.depth_clear ? MTL_LOAD_CLEAR : MTL_LOAD_LOAD);
   ((void (*)(id, SEL, double))mtl_message)(a, MTL_SEL("setClearDepth:"), 0.0);
   a = mtl_send(desc, "stencilAttachment");
   mtl_attachment(a, mt.depth.texture, mt.depth_clear ? MTL_LOAD_CLEAR : MTL_LOAD_LOAD);
   mtl_set_u32(a, "setClearStencil:", 0);
   ok = mtl_pass_begin(desc, MTL_ENC_SCENE);
   mtl_pool_drain(pool);
   if (!ok)
      return false;
   mt.colour_clear = false;
   if (mt.depth_clear)
   {
      mt.depth_clear = false;
      mt.depth_clean = true;
   }
   return true;
}

/* --- binding --- */

static void mtl_pipeline(unsigned pipeline)
{
   if (mt.bound_pipeline == mt.pipelines[pipeline])
      return;
   mt.bound_pipeline = mt.pipelines[pipeline];
   ((void (*)(id, SEL, id))mtl_message)(mt.encoder, mtl_sel_pipeline, mt.bound_pipeline);
}

static void mtl_depth_state(unsigned state, uint32_t reference)
{
   const uint32_t key = state << 8 | reference;

   if (key == mt.bound_ds)
      return;
   if ((key ^ mt.bound_ds) >> 8)
      ((void (*)(id, SEL, id))mtl_message)(mt.encoder, mtl_sel_depth_state, mt.depth_states[state]);
   if (mt.bound_ds == ~0u || ((key ^ mt.bound_ds) & 0xFFu))
      ((void (*)(id, SEL, uint32_t))mtl_message)(mt.encoder, mtl_sel_stencil_reference, reference);
   mt.bound_ds = key;
}

/* A viewport may reach outside of what is drawn into */
static void mtl_viewport(const rhi_rect_t *rect)
{
   mtl_viewport_t v;

   v.x      = (double)rect->x;
   v.y      = (double)rect->y;
   v.width  = (double)rect->width;
   v.height = (double)rect->height;
   v.znear  = 0.0;
   v.zfar   = 1.0;
   ((void (*)(id, SEL, mtl_viewport_t))mtl_message)(mt.encoder, mtl_sel_viewport, v);
}

/* A scissor rectangle has to lie inside. False when nothing of it does. */
static bool mtl_scissor(const rhi_rect_t *rect, uint32_t size)
{
   const int width  = (int)RHI_X(size), height = (int)RHI_Y(size);
   int x0 = rect->x < 0 ? 0 : rect->x;
   int y0 = rect->y < 0 ? 0 : rect->y;
   int x1 = rect->x + rect->width > width ? width : rect->x + rect->width;
   int y1 = rect->y + rect->height > height ? height : rect->y + rect->height;
   mtl_scissor_t s;

   if (x1 <= x0 || y1 <= y0)
      return false;
   s.x      = (mtl_uint)x0;
   s.y      = (mtl_uint)y0;
   s.width  = (mtl_uint)(x1 - x0);
   s.height = (mtl_uint)(y1 - y0);
   ((void (*)(id, SEL, mtl_scissor_t))mtl_message)(mt.encoder, mtl_sel_scissor, s);
   return true;
}

/* The push block of both stages. Metal copies the bytes. */
static void mtl_push(const void *data, size_t size)
{
   ((void (*)(id, SEL, const void *, mtl_uint, mtl_uint))mtl_message)(mt.encoder, mtl_sel_vertex_bytes,
         data, size, MTL_BUFFER_PUSH);
   ((void (*)(id, SEL, const void *, mtl_uint, mtl_uint))mtl_message)(mt.encoder, mtl_sel_fragment_bytes,
         data, size, MTL_BUFFER_PUSH);
}

static void mtl_texture(unsigned slot, id texture, id sampler)
{
   ((void (*)(id, SEL, id, mtl_uint))mtl_message)(mt.encoder, mtl_sel_fragment_texture, texture, slot);
   ((void (*)(id, SEL, id, mtl_uint))mtl_message)(mt.encoder, mtl_sel_fragment_sampler, sampler, slot);
   mt.bound_texture = NULL;
}

static void mtl_whole(rhi_rect_t *rect, uint32_t size)
{
   rect->x      = 0;
   rect->y      = 0;
   rect->width  = (int)RHI_X(size);
   rect->height = (int)RHI_Y(size);
}

static void mtl_post_init(rhi_post_t *post)
{
   memset(post, 0, sizeof(*post));
   post->rect[0] = -1.0f;       /* clip space y is up: the first row is at 1 */
   post->rect[1] = 1.0f;
   post->rect[2] = 1.0f;
   post->rect[3] = -1.0f;
   post->uv[2]   = 1.0f;
   post->uv[3]   = 1.0f;
}

/* A rectangle over the viewport of the pass that is open */
static void mtl_post(unsigned pipeline, const rhi_post_t *post, const rhi_rect_t *viewport, uint32_t size)
{
   mtl_pipeline(pipeline);
   if (mt.encoding == MTL_ENC_SCENE)
      mtl_depth_state(MTL_DS_NONE, 0);
   if (mt.scissored)
   {
      rhi_rect_t whole;

      mtl_whole(&whole, size);
      mtl_scissor(&whole, size);
      mt.scissored = false;
   }
   mtl_viewport(viewport);
   mtl_push(post, sizeof(*post));
   ((void (*)(id, SEL, mtl_uint, mtl_uint, mtl_uint))mtl_message)(mt.encoder, mtl_sel_draw,
         MTL_PRIMITIVE_TRIANGLE_STRIP, 0, 4);
}

static void mtl_tile(unsigned layer, const rhi_rect_t *viewport)
{
   rhi_post_t post;

   if (viewport->width <= 0 || viewport->height <= 0)
      return;
   mtl_post_init(&post);
   post.a[0] = RHI_TILE_WIDTH;
   post.a[1] = RHI_TILE_HEIGHT;
   post.a[2] = 1.0f / RHI_TILE_WIDTH;
   post.a[3] = 1.0f / RHI_TILE_HEIGHT;
   mtl_texture(1, mt.tiles[layer], mt.config.tile_filter ? mt.linear : mt.nearest);
   mtl_post(MTL_PIPE_TILE + (mt.config.tile_filter == 1 ? 1 : mt.config.tile_filter == 3 ? 2 : 0), &post, viewport,
         mt.config.main_size);
}

/* Main is opened as late as possible, so that everything on it is one pass */
static bool mtl_main_open(void)
{
   const mtl_target_t *t = mt.config.resolve ? &mt.main : mt.output;

   if (mt.encoding == MTL_ENC_MAIN)
      return true;
   if (!mtl_picture_open(t, MTL_ENC_MAIN, mt.main_begun ? MTL_LOAD_LOAD : MTL_LOAD_CLEAR, mt.clear))
      return false;
   mt.main_begun = true;
   if (!mt.config.resolve)
      mt.output_begun = true;
   if (mt.bottom_pending)
   {
      mt.bottom_pending = false;
      mtl_tile(0, &mt.bottom);
   }
   return true;
}

/* --- the frame --- */

static bool metal_frame_begin(void)
{
   unsigned i;

   if (!mt.made || !mt.configured || !mtl_record())
      return false;
   /* The pictures go round in the core's own order: the frontend's sync index is
    * its video thread's frame and may stand still for the core's. */
   mt.output         = &mt.outputs[mt.output_next++ % MTL_OUTPUTS];
   mt.bottom_pending = false;
   mt.main_begun     = false;
   mt.output_begun   = false;
   mt.colour_clear   = false;
   mt.depth_clear    = false;
   mt.depth_clean    = false;
   for (i = 0; i < 4; i++)
      mt.clear[i] = 0.0f;
   return true;
}

static void metal_frame_end(void)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   mtl_target_t *t = mt.output;

   if (!t || !mt.frame)
      return;
   if (!mt.main_begun && !mt.config.resolve)
      mtl_main_open();
   if (!mt.output_begun)
      mtl_picture_open(t, MTL_ENC_OUTPUT, MTL_LOAD_CLEAR, black);
   /* before video_refresh: the frontend's work on the queue comes after */
   mtl_commit();
   mt.output = NULL;
   mt.iface->set_texture(mt.iface->handle, t->texture);
}

static void metal_main_clear(const float *colour)
{
   if (!mt.output || !mt.frame)
      return;
   /* the pass clears as it loads: one that is open starts over */
   if (mt.encoding == MTL_ENC_MAIN)
      mtl_encoder_end();
   mt.bottom_pending = false;
   mt.main_begun     = false;
   memcpy(mt.clear, colour, sizeof(mt.clear));
   mtl_main_open();
}

static void metal_tile_draw(unsigned layer, const rhi_rect_t *viewport)
{
   if (!mt.output || !mt.frame)
      return;
   if (layer == 0 && !mt.main_begun)
   {
      mt.bottom         = *viewport;
      mt.bottom_pending = true;
      return;
   }
   if (mtl_main_open())
      mtl_tile(layer, viewport);
}

static void metal_scene_begin(void)
{
   if (!mt.frame)
      return;
   /* Nothing of the frame before is kept. Depth and stencil go with the
    * colour, in the one pass that the fog and the first polygons then share. */
   mt.colour_clear = true;
   mt.depth_clear  = true;
   mt.depth_clean  = false;
}

static void metal_scene_fog(const rhi_post_t *fog, const rhi_rect_t *viewport)
{
   if (!mt.frame || viewport->width <= 0 || viewport->height <= 0 || !mtl_scene_open())
      return;
   mtl_post(MTL_PIPE_FOG, fog, viewport, mt.config.main_size);
   mt.view_sent = false;        /* the viewport is the fog's now */
}

static void metal_scene_pass(void)
{
   if (mt.frame && !mt.depth_clean)
      mt.depth_clear = true;
}

static void metal_scene_view(const rhi_view_t *view, const rhi_rect_t *viewport)
{
   mt.view         = *view;
   mt.view.misc[2] = -1.0f;     /* rows are stored from the bottom, and clip space y is up */
   mt.viewport     = *viewport;
   mt.view_sent    = false;
}

static void metal_scene_draw(const rhi_draw_t *draw, unsigned first, unsigned count)
{
   const unsigned layered = (draw->bits[0] & RHI_BIT_LAYERED) ? 1 : 0;
   id vertices            = mt.rom;

   if (!mt.frame || !count || mt.viewport.width <= 0 || mt.viewport.height <= 0 || !mtl_scene_open())
      return;
   if (first >= RHI_ROM_VERTS)
   {
      first   -= RHI_ROM_VERTS;
      vertices = mt.frame->vertices;
   }
   mt.depth_clean = false;
   mtl_pipeline(mt.config.namco22 ? (draw->bits[0] & RHI_BIT_BLENDED ? MTL_PIPE_NAMCO22_BLENDED
            : draw->bits[0] & RHI_BIT_ONLY_ALPHA ? MTL_PIPE_NAMCO22_ALPHA : MTL_PIPE_NAMCO22)
         : mt.config.model2 ? MTL_PIPE_MODEL2 : MTL_PIPE_SCENE);
   mtl_depth_state(layered, !layered && (draw->bits[0] & RHI_BIT_NO_LOS) ? 0x80 : 0);
   if (!mt.view_sent)
   {
      ((void (*)(id, SEL, const void *, mtl_uint, mtl_uint))mtl_message)(mt.encoder, mtl_sel_vertex_bytes,
            &mt.view, sizeof(mt.view), MTL_BUFFER_VIEW);
      ((void (*)(id, SEL, const void *, mtl_uint, mtl_uint))mtl_message)(mt.encoder, mtl_sel_fragment_bytes,
            &mt.view, sizeof(mt.view), MTL_BUFFER_VIEW);
      mtl_viewport(&mt.viewport);
      mt.view_sent = true;
   }
   if (mt.bound_texture != mt.bank)
   {
      mtl_texture(1, mt.bank, mt.nearest);
      mt.bound_texture = mt.bank;
   }
   if (mt.bound_vertices != vertices)
   {
      ((void (*)(id, SEL, id, mtl_uint, mtl_uint))mtl_message)(mt.encoder, mtl_sel_vertex_buffer,
            vertices, 0, MTL_BUFFER_VERTICES);
      mt.bound_vertices = vertices;
   }
   mtl_push(draw, sizeof(*draw));
   ((void (*)(id, SEL, mtl_uint, mtl_uint, mtl_uint))mtl_message)(mt.encoder, mtl_sel_draw,
         MTL_PRIMITIVE_TRIANGLE, first, count);
}

static void metal_los_request(unsigned slot, uint32_t position)
{
   static const mtl_uint option[2] = { MTL_BLIT_DEPTH, MTL_BLIT_STENCIL };
   mtl_origin_t at;
   mtl_size_t size;
   unsigned i;
   id blit;

   if (!mt.frame || slot >= 4 || RHI_X(position) >= RHI_X(mt.config.main_size)
         || RHI_Y(position) >= RHI_Y(mt.config.main_size))
      return;
   /* a pass that drew nothing still cleared */
   if (mt.colour_clear || mt.depth_clear)
      mtl_scene_open();
   if (!(blit = mtl_blit_open()))
      return;
   at.x        = RHI_X(position);
   at.y        = RHI_Y(position);
   at.z        = 0;
   size.width  = 1;
   size.height = 1;
   size.depth  = 1;
   /* four bytes of depth, then one of stencil */
   for (i = 0; i < 2; i++)
      ((void (*)(id, SEL, id, mtl_uint, mtl_uint, mtl_origin_t, mtl_size_t, id, mtl_uint, mtl_uint, mtl_uint,
            mtl_uint))mtl_message)(blit,
            MTL_SEL("copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
               "toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:options:"),
            mt.depth.texture, 0, 0, at, size, mt.frame->los, slot * 8 + i * 4,
            i ? 1 : 4, i ? 1 : 4, option[i]);
   mt.frame->los_mask |= 1u << slot;
   mt.los_asked[slot]  = mt.serial + 1;
}

/* What the newest completed frame that asked gave. Nothing is waited for: a
 * frame the GPU still has leaves the value of the one before it. */
static bool metal_los_result(unsigned slot, float *depth, unsigned *stencil)
{
   unsigned i;

   /* asked in the frame before this one? */
   if (!mt.made || slot >= 4 || mt.los_asked[slot] != mt.serial)
      return false;
   for (i = 0; i < MTL_FRAMES; i++)
   {
      mtl_frame_t *f = &mt.frames[i];

      if (f != mt.frame && f->flown && f->los_mask && mtl_frame_done(f))
         mtl_los_collect(f);
   }
   if (!mt.los_known[slot])
      return false;
   *depth   = mt.los_depth[slot];
   *stencil = mt.los_stencil[slot];
   return true;
}

static void metal_scene_end(void)
{
   rhi_post_t post;
   rhi_rect_t rect;

   if (!mt.frame || !mt.output)
      return;
   /* a scene that was never drawn into is empty: nothing to put over main */
   if (mt.colour_clear)
   {
      if (!mt.config.namco22)
      {
         mt.colour_clear = false;
         mt.depth_clear  = false;
         return;
      }
      mtl_scene_open();         /* its text is there without one: only clears */
   }
   if (!mtl_main_open())
      return;
   mtl_whole(&rect, mt.config.main_size);
   mtl_post_init(&post);
   post.a[0] = (float)(rect.height - 1);
   post.a[2] = mt.config.edges ? 1.0f : 0.0f;
   post.a[1] = (float)(rect.width - 1);
   mtl_texture(1, mt.colour.texture, mt.nearest);
   if (mt.config.namco22)
      mtl_texture(2, mt.bank, mt.nearest);
   mtl_post(mt.config.namco22 ? MTL_PIPE_NAMCO22_MIX : MTL_PIPE_COMPOSITE, &post, &rect, mt.config.main_size);
}

static void metal_resolve(const rhi_post_t *post)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   rhi_post_t p = *post;
   rhi_rect_t rect;

   if (!mt.frame || !mt.output || !mt.config.resolve)
      return;
   if (!mt.main_begun)
      mtl_main_open();
   /* every pixel of the output is written */
   if (!mtl_picture_open(mt.output, MTL_ENC_OUTPUT, MTL_LOAD_DONT_CARE, black))
      return;
   mt.output_begun = true;
   p.rect[1]       = 1.0f;
   p.rect[3]       = -1.0f;
   mtl_whole(&rect, mt.config.output_size);
   mtl_texture(1, mt.main.texture, mt.nearest);
   mtl_post(MTL_PIPE_RESOLVE, &p, &rect, mt.config.output_size);
}

static void metal_ui_draw(const rhi_ui_t *ui)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   const uint32_t vertex_size  = ui->vertex_count * (uint32_t)sizeof(rhi_ui_vertex_t);
   const uint32_t index_size   = ui->index_count * (uint32_t)sizeof(uint16_t);
   uint32_t vertices, indices;
   rhi_post_t post;

   if (!mt.frame || !mt.output || !mt.ui[ui->texture] || !vertex_size
         || MTL_DYNAMIC_SIZE - mt.dynamic_used < vertex_size + index_size + 8)
      return;
   if (mt.config.resolve)
   {
      if (!mtl_picture_open(mt.output, MTL_ENC_OUTPUT, mt.output_begun ? MTL_LOAD_LOAD : MTL_LOAD_CLEAR, black))
         return;
      mt.output_begun = true;
   }
   else if (!mtl_main_open())
      return;
   if (!mtl_scissor(&ui->scissor, mt.config.output_size))
      return;
   mt.scissored    = true;
   vertices        = mt.dynamic_used;
   indices         = vertices + ((vertex_size + 3u) & ~3u);
   mt.dynamic_used = indices + ((index_size + 3u) & ~3u);
   memcpy(mt.frame->dynamic_map + vertices, ui->vertices, vertex_size);
   if (index_size)
      memcpy(mt.frame->dynamic_map + indices, ui->indices, index_size);

   mtl_post_init(&post);
   post.rect[0] = ui->scale[0] * 2.0f;
   post.rect[1] = ui->scale[1] * -2.0f;
   post.rect[2] = ui->offset[0] * 2.0f - 1.0f;
   post.rect[3] = 1.0f - ui->offset[1] * 2.0f;
   mtl_pipeline(ui->blend ? MTL_PIPE_UI_BLEND : MTL_PIPE_UI);
   mtl_viewport(&ui->viewport);
   mtl_push(&post, sizeof(post));
   mtl_texture(1, mt.ui[ui->texture], mt.linear);
   ((void (*)(id, SEL, id, mtl_uint, mtl_uint))mtl_message)(mt.encoder, mtl_sel_vertex_buffer,
         mt.frame->dynamic, vertices, MTL_BUFFER_VERTICES);
   mt.bound_vertices = NULL;
   if (ui->index_count)
      ((void (*)(id, SEL, mtl_uint, mtl_uint, mtl_uint, id, mtl_uint))mtl_message)(mt.encoder, mtl_sel_draw_indexed,
            MTL_PRIMITIVE_TRIANGLE, ui->index_count, MTL_INDEX_UINT16, mt.frame->dynamic, indices);
   else
      ((void (*)(id, SEL, mtl_uint, mtl_uint, mtl_uint))mtl_message)(mt.encoder, mtl_sel_draw,
            MTL_PRIMITIVE_TRIANGLE, 0, ui->vertex_count);
}

/* --- setting up --- */

static void mtl_targets_free(void)
{
   mtl_target_free(&mt.colour);
   mtl_target_free(&mt.depth);
   mtl_target_free(&mt.main);
}

static unsigned metal_caps(void)
{
   return RHI_CAP_CLIP_Y_UP | RHI_CAP_EDGES | RHI_CAP_MODEL2 | RHI_CAP_NAMCO22;
}

/* Nothing is waited for: the command buffers under way keep what they use
 * until they are done. */
static void mtl_objects_free(void)
{
   unsigned i, k;

   mtl_encoder_end();
   mtl_release(&mt.cmd);        /* never committed */
   mt.frame  = NULL;
   mt.output = NULL;
   mtl_targets_free();
   for (i = 0; i < MTL_OUTPUTS; i++)
      mtl_target_free(&mt.outputs[i]);
   for (i = 0; i < MTL_FRAMES; i++)
   {
      mtl_frame_t *f = &mt.frames[i];

      mtl_release(&f->flown);
      mtl_release(&f->vertices);
      mtl_release(&f->dynamic);
      mtl_release(&f->los);
      for (k = 0; k < MTL_MAX_STAGING; k++)
         mtl_release(&f->staging[k]);
      memset(f, 0, sizeof(*f));
   }
   for (i = 0; i < RHI_UI_TEXTURES; i++)
      mtl_release(&mt.ui[i]);
   mtl_release(&mt.tiles[0]);
   mtl_release(&mt.tiles[1]);
   mtl_release(&mt.bank);
   mtl_release(&mt.rom);
   for (i = 0; i < MTL_PIPE_COUNT; i++)
      mtl_release(&mt.pipelines[i]);
   for (i = 0; i < MTL_DS_COUNT; i++)
      mtl_release(&mt.depth_states[i]);
   mtl_release(&mt.nearest);
   mtl_release(&mt.linear);
}

static void metal_destroy(void)
{
   id pool;

   if (!mt.made)
      return;
   pool = mtl_pool_new();
   mt.iface->set_texture(mt.iface->handle, NULL);
   mtl_objects_free();
   mtl_pool_drain(pool);
   memset(&mt, 0, sizeof(mt));
}

/* The one function of a library, kept */
static id mtl_function_make(const uint32_t *air, size_t size, const char *name)
{
   id error = NULL, function = NULL;
   id data  = dispatch_data_create(air, size, NULL, NULL);
   id lib   = ((id (*)(id, SEL, id, id *))mtl_message)(mt.device, MTL_SEL("newLibraryWithData:error:"), data, &error);

   mtl_release(&data);
   if (!lib)
   {
      mtl_log_error(name, error);
      return NULL;
   }
   function = mtl_send_id(lib, "newFunctionWithName:",
         ((id (*)(id, SEL, const char *))mtl_message)((id)objc_getClass("NSString"),
            MTL_SEL("stringWithUTF8String:"), "main0"));
   mtl_release(&lib);
   if (!function)
      mt.log(RETRO_LOG_ERROR, "[Supermodel] Metal: the library of %s has no function.\n", name);
   return function;
}

static void mtl_attribute(id desc, unsigned location, mtl_uint format, size_t offset)
{
   id a = mtl_send_uint(mtl_send(desc, "attributes"), "objectAtIndexedSubscript:", location);

   mtl_set(a, "setFormat:", format);
   mtl_set(a, "setOffset:", offset);
   mtl_set(a, "setBufferIndex:", MTL_BUFFER_VERTICES);
}

/* @vertices: 0: none, 1: rhi_vertex_t, 2: rhi_ui_vertex_t. The pool's. */
static id mtl_vertex_descriptor(unsigned vertices)
{
   id desc = mtl_send((id)objc_getClass("MTLVertexDescriptor"), "vertexDescriptor");
   id layout;

   if (vertices == 1)
   {
      mtl_attribute(desc, 0, MTL_VERTEX_FLOAT4, offsetof(rhi_vertex_t, position));
      mtl_attribute(desc, 1, MTL_VERTEX_FLOAT3, offsetof(rhi_vertex_t, normal));
      mtl_attribute(desc, 2, MTL_VERTEX_FLOAT2, offsetof(rhi_vertex_t, tex_coord));
      mtl_attribute(desc, 3, MTL_VERTEX_FLOAT, offsetof(rhi_vertex_t, fixed_shade));
      mtl_attribute(desc, 4, MTL_VERTEX_FLOAT3, offsetof(rhi_vertex_t, face_normal));
      mtl_attribute(desc, 5, MTL_VERTEX_UCHAR4_NORM, offsetof(rhi_vertex_t, colour));
      mtl_attribute(desc, 6, MTL_VERTEX_FLOAT, offsetof(rhi_vertex_t, texture_np));
   }
   else
   {
      mtl_attribute(desc, 0, MTL_VERTEX_FLOAT2, offsetof(rhi_ui_vertex_t, x));
      mtl_attribute(desc, 1, MTL_VERTEX_FLOAT2, offsetof(rhi_ui_vertex_t, u));
      mtl_attribute(desc, 2, MTL_VERTEX_UCHAR4_NORM, offsetof(rhi_ui_vertex_t, colour));
   }
   layout = mtl_send_uint(mtl_send(desc, "layouts"), "objectAtIndexedSubscript:", MTL_BUFFER_VERTICES);
   mtl_set(layout, "setStride:", vertices == 1 ? sizeof(rhi_vertex_t) : sizeof(rhi_ui_vertex_t));
   return desc;
}

/* a pipeline's fixed function state */
typedef struct mtl_state
{
   uint8_t vs, fs;              /* MTL_FN_* */
   uint8_t vertices;            /* as mtl_vertex_descriptor() */
   bool depth;                  /* the target is the scene, with depth and stencil */
   uint8_t blend;               /* MTL_BLEND_* */
} mtl_state_t;

static bool mtl_pipeline_make(unsigned which, const mtl_state_t *s, const id *functions)
{
   id error = NULL;
   id desc  = mtl_new("MTLRenderPipelineDescriptor");
   id colour;

   mtl_set_id(desc, "setVertexFunction:", functions[s->vs]);
   mtl_set_id(desc, "setFragmentFunction:", functions[s->fs]);
   if (s->vertices)
      mtl_set_id(desc, "setVertexDescriptor:", mtl_vertex_descriptor(s->vertices));
   if (s->depth)
   {
      mtl_set(desc, "setDepthAttachmentPixelFormat:", MTL_FORMAT_DEPTH32_STENCIL8);
      mtl_set(desc, "setStencilAttachmentPixelFormat:", MTL_FORMAT_DEPTH32_STENCIL8);
   }
   colour = mtl_send_uint(mtl_send(desc, "colorAttachments"), "objectAtIndexedSubscript:", 0);
   mtl_set(colour, "setPixelFormat:", MTL_FORMAT_RGBA8);
   if (s->blend >= MTL_BLEND_COLOUR)
      mtl_set(colour, "setWriteMask:", s->blend == MTL_BLEND_COLOUR ? MTL_WRITE_COLOURS : MTL_WRITE_ALPHA);
   if (s->blend != MTL_BLEND_NONE && s->blend != MTL_BLEND_ONLY_ALPHA)
   {
      mtl_set_bool(colour, "setBlendingEnabled:", true);
      mtl_set(colour, "setSourceRGBBlendFactor:", s->blend == MTL_BLEND_PREMULTIPLIED ? MTL_BLEND_ONE : MTL_BLEND_SRC_ALPHA);
      mtl_set(colour, "setSourceAlphaBlendFactor:", s->blend == MTL_BLEND_PREMULTIPLIED ? MTL_BLEND_ONE : MTL_BLEND_SRC_ALPHA);
      mtl_set(colour, "setDestinationRGBBlendFactor:", MTL_BLEND_INV_SRC_ALPHA);
      mtl_set(colour, "setDestinationAlphaBlendFactor:", MTL_BLEND_INV_SRC_ALPHA);
   }
   mt.pipelines[which] = ((id (*)(id, SEL, id, id *))mtl_message)(mt.device,
         MTL_SEL("newRenderPipelineStateWithDescriptor:error:"), desc, &error);
   mtl_release(&desc);
   if (!mt.pipelines[which])
   {
      mtl_log_error("a pipeline state", error);
      mt.log(RETRO_LOG_ERROR, "[Supermodel] Metal: no pipeline state %u.\n", which);
   }
   return mt.pipelines[which] != NULL;
}

#define MTL_CODE(name) name, sizeof(name), #name

/* From @first to before @end */
static bool mtl_pipelines_make(unsigned first, unsigned end)
{
   static const struct
   {
      const uint32_t *air;
      size_t size;
      const char *name;
   } code[MTL_FN_COUNT] =
   {
      { MTL_CODE(air_scene_vert) }, { MTL_CODE(air_model2_vert) }, { MTL_CODE(air_post_vert) }, { MTL_CODE(air_ui_vert) },
      { MTL_CODE(air_scene_frag) }, { MTL_CODE(air_model2_frag) }, { MTL_CODE(air_fog_frag) }, { MTL_CODE(air_composite_frag) },
      { MTL_CODE(air_tile_frag) }, { MTL_CODE(air_tile_biquintic_frag) }, { MTL_CODE(air_tile_bicubic_frag) },
      { MTL_CODE(air_resolve_frag) }, { MTL_CODE(air_ui_frag) },
      { MTL_CODE(air_namco22_vert) }, { MTL_CODE(air_namco22_frag) }, { MTL_CODE(air_namco22_mix_frag) }
   };
   static const mtl_state_t states[MTL_PIPE_COUNT] =
   {
      { MTL_FN_SCENE_VERT, MTL_FN_SCENE_FRAG, 1, true, MTL_BLEND_NONE },
      { MTL_FN_MODEL2_VERT, MTL_FN_MODEL2_FRAG, 1, true, MTL_BLEND_NONE },
      { MTL_FN_POST_VERT, MTL_FN_FOG_FRAG, 0, true, MTL_BLEND_NONE },
      { MTL_FN_POST_VERT, MTL_FN_COMPOSITE_FRAG, 0, false, MTL_BLEND_PREMULTIPLIED },
      { MTL_FN_POST_VERT, MTL_FN_TILE_FRAG, 0, false, MTL_BLEND_ALPHA },
      { MTL_FN_POST_VERT, MTL_FN_TILE_BIQUINTIC_FRAG, 0, false, MTL_BLEND_ALPHA },
      { MTL_FN_POST_VERT, MTL_FN_TILE_BICUBIC_FRAG, 0, false, MTL_BLEND_ALPHA },
      { MTL_FN_POST_VERT, MTL_FN_RESOLVE_FRAG, 0, false, MTL_BLEND_NONE },
      { MTL_FN_UI_VERT, MTL_FN_UI_FRAG, 2, false, MTL_BLEND_NONE },
      { MTL_FN_UI_VERT, MTL_FN_UI_FRAG, 2, false, MTL_BLEND_ALPHA },
      { MTL_FN_NAMCO22_VERT, MTL_FN_NAMCO22_FRAG, 1, true, MTL_BLEND_NONE },
      { MTL_FN_NAMCO22_VERT, MTL_FN_NAMCO22_FRAG, 1, true, MTL_BLEND_COLOUR },
      { MTL_FN_NAMCO22_VERT, MTL_FN_NAMCO22_FRAG, 1, true, MTL_BLEND_ONLY_ALPHA },
      { MTL_FN_POST_VERT, MTL_FN_NAMCO22_MIX_FRAG, 0, false, MTL_BLEND_PREMULTIPLIED }
   };
   id functions[MTL_FN_COUNT];
   unsigned i;
   bool ok = true;

   memset(functions, 0, sizeof(functions));
   for (i = first; ok && i < end; i++)
   {
      const unsigned used[2] = { states[i].vs, states[i].fs };
      unsigned k;

      for (k = 0; k < 2; k++)
      {
         const unsigned f = used[k];
         if (!functions[f])
            functions[f]  = mtl_function_make(code[f].air, code[f].size, code[f].name);
         ok               = ok && functions[f];
      }
      ok = ok && mtl_pipeline_make(i, &states[i], functions);
   }
   for (i = 0; i < MTL_FN_COUNT; i++)
      mtl_release(&functions[i]);
   return ok;
}

static id mtl_sampler_make(bool linear)
{
   id sampler;
   id desc = mtl_new("MTLSamplerDescriptor");

   if (linear)
   {
      mtl_set(desc, "setMinFilter:", MTL_FILTER_LINEAR);
      mtl_set(desc, "setMagFilter:", MTL_FILTER_LINEAR);
   }
   sampler = mtl_send_id(mt.device, "newSamplerStateWithDescriptor:", desc);
   mtl_release(&desc);
   return sampler;
}

static bool mtl_states_make(void)
{
   unsigned i;

   /* The top stencil bit is the line of sight's: whether the polygon drawn
    * last is to be ignored. The others count the decals on a pixel: only the
    * first one is drawn. */
   for (i = 0; i < MTL_DS_COUNT; i++)
   {
      const bool layered = i == 1;
      id desc            = mtl_new("MTLDepthStencilDescriptor");

      if (i != MTL_DS_NONE)
      {
         id stencil = mtl_new("MTLStencilDescriptor");

         mtl_set(desc, "setDepthCompareFunction:", MTL_COMPARE_GREATER_EQUAL);
         mtl_set_bool(desc, "setDepthWriteEnabled:", true);
         mtl_set(stencil, "setStencilCompareFunction:", layered ? MTL_COMPARE_EQUAL : MTL_COMPARE_ALWAYS);
         mtl_set(stencil, "setStencilFailureOperation:", MTL_STENCIL_KEEP);
         mtl_set(stencil, "setDepthFailureOperation:", MTL_STENCIL_KEEP);
         mtl_set(stencil, "setDepthStencilPassOperation:", layered ? MTL_STENCIL_INCREMENT_CLAMP : MTL_STENCIL_REPLACE);
         mtl_set_u32(stencil, "setReadMask:", layered ? 0x7F : 0x80);
         mtl_set_u32(stencil, "setWriteMask:", layered ? 0x7F : 0x80);
         mtl_set_id(desc, "setFrontFaceStencil:", stencil);
         mtl_set_id(desc, "setBackFaceStencil:", stencil);
         mtl_release(&stencil);
      }
      mt.depth_states[i] = mtl_send_id(mt.device, "newDepthStencilStateWithDescriptor:", desc);
      mtl_release(&desc);
      if (!mt.depth_states[i])
         return false;
   }
   mt.nearest = mtl_sampler_make(false);
   mt.linear  = mtl_sampler_make(true);
   if (!mt.nearest || !mt.linear)
      return false;

   mtl_sel_pipeline          = MTL_SEL("setRenderPipelineState:");
   mtl_sel_depth_state       = MTL_SEL("setDepthStencilState:");
   mtl_sel_stencil_reference = MTL_SEL("setStencilReferenceValue:");
   mtl_sel_viewport          = MTL_SEL("setViewport:");
   mtl_sel_scissor           = MTL_SEL("setScissorRect:");
   mtl_sel_vertex_buffer     = MTL_SEL("setVertexBuffer:offset:atIndex:");
   mtl_sel_vertex_bytes      = MTL_SEL("setVertexBytes:length:atIndex:");
   mtl_sel_fragment_bytes    = MTL_SEL("setFragmentBytes:length:atIndex:");
   mtl_sel_fragment_texture  = MTL_SEL("setFragmentTexture:atIndex:");
   mtl_sel_fragment_sampler  = MTL_SEL("setFragmentSamplerState:atIndex:");
   mtl_sel_draw              = MTL_SEL("drawPrimitives:vertexStart:vertexCount:");
   mtl_sel_draw_indexed      = MTL_SEL("drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:");
   return true;
}

/* What does not depend on the size of the picture */
static bool mtl_make(void)
{
   static const uint32_t white = 0xFFFFFFFFu;
   unsigned i;

   if (!mtl_pipelines_make(0, MTL_PIPE_NAMCO22) || !mtl_states_make())
      return false;
   for (i = 0; i < MTL_FRAMES; i++)
   {
      mtl_frame_t *f = &mt.frames[i];
      void *map      = NULL;

      f->vertices    = mtl_buffer_make((mtl_uint)RHI_RAM_VERTS * sizeof(rhi_vertex_t), MTL_STORAGE_SHARED,
            &f->vertices_map);
      f->dynamic     = mtl_buffer_make(MTL_DYNAMIC_SIZE, MTL_STORAGE_SHARED, &map);
      f->dynamic_map = (uint8_t *)map;
      f->los         = mtl_buffer_make(4 * 8, MTL_STORAGE_SHARED, &map);
      f->los_map     = (uint8_t *)map;
      f->staging[0]  = mtl_buffer_make(MTL_STAGING, MTL_STORAGE_SHARED, &map);
      f->staging_map[0] = (uint8_t *)map;
      if (!f->vertices || !f->dynamic || !f->los || !f->staging[0])
         return false;
   }
   mt.rom  = mtl_buffer_make((mtl_uint)RHI_ROM_VERTS * sizeof(rhi_vertex_t), MTL_STORAGE_PRIVATE, NULL);
   mt.bank = mtl_texture_make(MTL_FORMAT_R16, RHI_BANK_WIDTH, MTL_BANK_HEIGHT, MTL_BANK_LEVELS, MTL_USAGE_SHADER_READ);
   for (i = 0; i < 2; i++)
      mt.tiles[i] = mtl_texture_make(MTL_FORMAT_RGBA8, RHI_TILE_WIDTH, RHI_TILE_HEIGHT, 1, MTL_USAGE_SHADER_READ);
   mt.bank_pages = 2;
   if (!mt.rom || !mt.bank || !mt.tiles[0] || !mt.tiles[1])
      return false;
   mt.made = true;
   metal_ui_texture(RHI_UI_WHITE, 1, 1, &white);
   return mt.ui[RHI_UI_WHITE] != NULL;
}

/* Uploads may have been recorded: they have nothing of the targets in them */
static bool metal_configure(const rhi_config_t *config)
{
   id pool;
   unsigned i;
   bool ok;

   if (!mt.made)
      return false;
   pool = mtl_pool_new();
   mtl_targets_free();
   mt.config       = *config;
   mt.config.quads = false;
   ok = mtl_target_make(&mt.colour, MTL_FORMAT_RGBA8, config->main_size, MTL_USAGE_RENDER_TARGET | MTL_USAGE_SHADER_READ)
      && mtl_target_make(&mt.depth, MTL_FORMAT_DEPTH32_STENCIL8, config->main_size, MTL_USAGE_RENDER_TARGET);
   if (ok && config->resolve)
      ok = mtl_target_make(&mt.main, MTL_FORMAT_RGBA8, config->main_size,
            MTL_USAGE_RENDER_TARGET | MTL_USAGE_SHADER_READ);
   /* the frontend keeps the one it may still show */
   for (i = 0; ok && i < MTL_OUTPUTS; i++)
      if (mt.outputs[i].size != config->output_size)
         ok = mtl_target_make(&mt.outputs[i], MTL_FORMAT_RGBA8, config->output_size,
               MTL_USAGE_RENDER_TARGET | MTL_USAGE_SHADER_READ);
   /* One for the other boards can have as many pages */
   if (ok && config->namco22 && (mt.bank_pages != config->namco22 || !mt.pipelines[MTL_PIPE_NAMCO22]))
   {
      mtl_release(&mt.bank);
      mt.bank       = mtl_texture_make(MTL_FORMAT_R16, (config->namco22 + MTL_SHEET_PAGES - 1) / MTL_SHEET_PAGES * RHI_BANK_WIDTH,
            (config->namco22 < MTL_SHEET_PAGES ? config->namco22 : MTL_SHEET_PAGES) * RHI_BANK_HEIGHT, 1, MTL_USAGE_SHADER_READ);
      mt.bank_pages = config->namco22;
      ok            = mt.bank && mtl_pipelines_make(MTL_PIPE_NAMCO22, MTL_PIPE_COUNT);
   }
   mt.configured = ok;
   mtl_pool_drain(pool);
   for (i = 0; i < 4; i++)
   {
      mt.los_asked[i] = mt.serial - 1;
      mt.los_known[i] = false;
   }
   for (i = 0; i < MTL_FRAMES; i++)
      mt.frames[i].los_mask = 0;
   return ok;
}

static void metal_setup(struct retro_hw_render_callback *cb, retro_environment_t env)
{
   (void)env;
   cb->context_type  = RETRO_HW_CONTEXT_METAL;
   cb->version_major = 0;
   cb->version_minor = 0;
}

static bool metal_reset(const struct retro_hw_render_callback *cb, retro_environment_t env, retro_log_printf_t log)
{
   const struct retro_hw_render_interface_metal *iface = NULL;
   id pool;
   bool ok;

   (void)cb;
   memset(&mt, 0, sizeof(mt));
   if (!env(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_METAL
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_METAL_VERSION
         || !iface->device || !iface->command_queue)
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Metal: no usable render interface from the frontend.\n");
      return false;
   }
   mt.iface    = iface;
   mt.log      = log;
   mt.device   = (id)iface->device;
   mt.queue    = (id)iface->command_queue;
   mt.bound_ds = ~0u;
   pool        = mtl_pool_new();
   ok          = mtl_make();
   if (!ok)
   {
      log(RETRO_LOG_ERROR, "[Supermodel] Metal: could not make the renderer's objects.\n");
      mtl_objects_free();
   }
   mtl_pool_drain(pool);
   if (!ok)
   {
      memset(&mt, 0, sizeof(mt));
      return false;
   }
   log(RETRO_LOG_INFO, "[Supermodel] Metal: interface version %u.\n", iface->interface_version);
   return true;
}

const rhi_backend_t rhi_backend_metal =
{
   "metal",
   "Metal",
   RETRO_HW_CONTEXT_METAL,
   metal_setup,
   metal_reset,
   metal_destroy,
   metal_configure,
   metal_caps,
   metal_bank_upload,
   metal_tile_upload,
   metal_ui_texture,
   metal_rom_upload,
   metal_ram_map,
   metal_ram_unmap,
   metal_frame_begin,
   metal_frame_end,
   metal_main_clear,
   metal_tile_draw,
   metal_scene_begin,
   metal_scene_fog,
   metal_scene_pass,
   metal_scene_view,
   metal_scene_draw,
   metal_los_request,
   metal_los_result,
   metal_scene_end,
   metal_resolve,
   metal_ui_draw
};
