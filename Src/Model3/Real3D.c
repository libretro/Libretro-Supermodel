/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson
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
 * Real3D.c
 *
 * The Model 3's Real3D-based graphics hardware. Based on the Real3D Pro-1000
 * family of image generators.
 *
 * PCI IDs
 * -------
 * It appears that accessing the PCI configuration space returns the PCI ID
 * of Mercury (0x16C311DB) on Step 1.x and the DMA device (0x178611DB) on
 * Step 2.x, while accessing the Step 2.x DMA device register returns the
 * PCI ID of Mercury. Step 2.x games by AM3 expect this behavior.
 *
 * To-Do List
 * ----------
 * - For consistency, the status registers should probably be byte reversed (this is a
 *   little endian device), forcing the Model3 Read32/Write32 handlers to
 *   manually reverse the data. This keeps with the convention for VRAM.
 * 
 * Info
 * ----
 * Games can start to write data for the next frame when the ping_pong bit flips, which is often at 66% of the frame time.
 * Basically the CPU can queue up new data for the next frame whilst the current frame is being generated.
 * Any writes that happen here are written to a temporary buffer which lives at the start of the low culling memory.
 * The sizes of these buffers are configured by the configurations registers which are written upon boot.
 * At the start of vblank any buffered data is written and synced to the correct memory locations.
 */

#include <stdlib.h>
#include <string.h>

#include "Real3D.h"
#include "OSD/Logger.h"

/* Offsets of memory regions within Real3D object memory pool */
#define OFFSET_8C           0x0000000  /* 4 MB, culling RAM low (at 0x8C000000) */
#define OFFSET_8E           0x0400000  /* 1 MB, culling RAM high (at 0x8E000000) */
#define OFFSET_98           0x0500000  /* 4 MB, polygon RAM (at 0x98000000) */
#define OFFSET_TEXRAM       0x0900000  /* 8 MB, texture RAM */
#define OFFSET_TEXFIFO      0x1100000  /* 1 MB, texture FIFO */
#define MEM_POOL_SIZE_RW    (0x400000 + 0x100000 + 0x400000 + 0x800000 + 0x100000)
#define OFFSET_8C_RO        0x1200000  /* the read-only snapshots of the first four */
#define OFFSET_8E_RO        0x1600000
#define OFFSET_98_RO        0x1700000
#define OFFSET_TEXRAM_RO    0x1B00000
#define MEM_POOL_SIZE_RO    (0x400000 + 0x100000 + 0x400000 + 0x800000)

/* Macros that divide memory regions into pages and mark them as dirty when
 * they are written to: a bit a page */
#define PAGE_WIDTH 12
#define PAGE_SIZE (1 << PAGE_WIDTH)
#define DIRTY_SIZE(array_size) (1 + ((array_size) - 1) / (8 * PAGE_SIZE))
#define MARK_DIRTY(dirty, addr) ((dirty)[(addr) >> (PAGE_WIDTH + 3)] |= (UINT8)(1 << (((addr) >> PAGE_WIDTH) & 7)))

#define OFFSET_8C_DIRTY     0x2300000
#define OFFSET_8E_DIRTY     (OFFSET_8C_DIRTY + DIRTY_SIZE(0x400000))
#define OFFSET_98_DIRTY     (OFFSET_8E_DIRTY + DIRTY_SIZE(0x100000))
#define OFFSET_TEXRAM_DIRTY (OFFSET_98_DIRTY + DIRTY_SIZE(0x400000))
#define MEM_POOL_SIZE_DIRTY (DIRTY_SIZE(MEM_POOL_SIZE_RO))

#define MEMORY_POOL_SIZE    (MEM_POOL_SIZE_RW + MEM_POOL_SIZE_RO + MEM_POOL_SIZE_DIRTY)

#define FLIP32(d)  ((((d) >> 24) & 0x000000FF) | (((d) >> 8) & 0x0000FF00) | (((d) << 8) & 0x00FF0000) | (((d) << 24) & 0xFF000000))

/* A block of buffered writes: the first and the last address it is for, in
 * 32-bit words, and then the data. There is always at least one word. */
#define BLOCK_START(block)  ((block)[0])
#define BLOCK_LAST(block)   ((block)[1])
#define BLOCK_DATA(block)   ((block) + 2)
#define BLOCK_COUNT(block)  (BLOCK_LAST(block) - BLOCK_START(block) + 1)

/* The memories they are kept in and are for, in 32-bit words */
#define CULLING_RAM_LO_WORDS (0x400000 / 4)
#define CULLING_RAM_HI_WORDS (0x100000 / 4)
#define POLY_RAM_WORDS       (0x400000 / 4)
#define TEXTURE_FIFO_WORDS   (0x100000 / 4)

/* The lines of the texture RAM, both pages */
#define TEXTURE_LINES        2048
#define MIP_LEVELS           11

#define MIN(a, b)            ((a) < (b) ? (a) : (b))
#define MAX(a, b)            ((a) > (b) ? (a) : (b))

#define POLL_PING_PONG(gpu) ((gpu)->ping_pong != (gpu)->ping_pong_copy)

/* Mipmap coordinates for each reduction level (within a single 2048x1024 page) */
static const int mip_x_base[]  = { 0, 1024, 1536, 1792, 1920, 1984, 2016, 2032, 2040, 2044, 2046, 2047 };
static const int mip_y_base[]  = { 0, 512, 768, 896, 960, 992, 1008, 1016, 1020, 1022, 1023 };
static const int mip_divisor[] = { 1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024 };

/******************************************************************************
 Save States
******************************************************************************/

/* The text of the blocks is part of what has been saved so far */
#define FRAME_BLOCK "Real3D Frame"

/* Where in a frame it is */
static void transfer_frame(real3d_t *gpu, blockfile_t *file)
{
   blockfile_transfer(file, &gpu->ping_pong_copy, sizeof(gpu->ping_pong_copy));
   blockfile_transfer(file, &gpu->frame, sizeof(gpu->frame));
   blockfile_transfer(file, &gpu->los_wanted, sizeof(gpu->los_wanted));
   blockfile_transfer(file, gpu->los_next, sizeof(gpu->los_next));
   blockfile_transfer_bool(file, &gpu->tilegen_draw_frame);
   blockfile_transfer_bool(file, &gpu->block_culling_ro);
}

void real3d_save_state(real3d_t *gpu, blockfile_t *file)
{
   UINT32 poly_update_offset      = 0xFFFFFFFF;
   UINT32 high_cull_update_offset = 0xFFFFFFFF;

   blockfile_new_block(file, "Real3D", "Src/Model3/Real3D.cpp");

   /* Not the read-only snapshots or the dirty page arrays */
   blockfile_write(file, gpu->memory_pool, MEM_POOL_SIZE_RW);
   blockfile_write(file, &gpu->fifo_idx, sizeof(gpu->fifo_idx));
   blockfile_write(file, gpu->vrom_texture_fifo, sizeof(gpu->vrom_texture_fifo));

   blockfile_write(file, &gpu->dma_src, sizeof(gpu->dma_src));
   blockfile_write(file, &gpu->dma_dest, sizeof(gpu->dma_dest));
   blockfile_write(file, &gpu->dma_length, sizeof(gpu->dma_length));
   blockfile_write(file, &gpu->dma_data, sizeof(gpu->dma_data));
   blockfile_write(file, &gpu->dma_unknown_reg, sizeof(gpu->dma_unknown_reg));
   blockfile_write(file, &gpu->dma_status, sizeof(gpu->dma_status));
   blockfile_write(file, &gpu->dma_config, sizeof(gpu->dma_config));

   /* These used to be occupied by the JTAG state */
   blockfile_write(file, gpu->internal_render_config, sizeof(gpu->internal_render_config));
   blockfile_write(file, &gpu->command_port_written, sizeof(gpu->command_port_written));
   blockfile_write(file, &gpu->ping_pong, sizeof(gpu->ping_pong));
   blockfile_write(file, gpu->modeword, sizeof(gpu->modeword));
   blockfile_write(file, &gpu->vrom_texture_fifo_idx, sizeof(gpu->vrom_texture_fifo_idx));
   blockfile_write(file, gpu->config_regs, sizeof(gpu->config_regs));

   /* Where the buffered writes end, as offsets from where they start */
   if (gpu->poly_update_block)
      poly_update_offset = (UINT32)(gpu->poly_update_block - (gpu->culling_ram_lo + gpu->config_regs[0]));
   if (gpu->high_ram_update_block)
      high_cull_update_offset = (UINT32)(gpu->high_ram_update_block - gpu->culling_ram_lo);
   blockfile_write(file, &poly_update_offset, sizeof(poly_update_offset));
   blockfile_write(file, &high_cull_update_offset, sizeof(high_cull_update_offset));

   blockfile_new_block(file, FRAME_BLOCK, "Src/Model3/Real3D.c");
   transfer_frame(gpu, file);
}

static void queue_upload(real3d_upload_queue_t *queue, unsigned level, unsigned x, unsigned y, unsigned width,
      unsigned height);

/* Has the renderer take the lines @first to @end of the texture RAM at the next frame, for
 * each of the mipmap levels that have some of them. All is what it has a shorter way for. */
static void queue_lines(real3d_t *gpu, UINT32 first, UINT32 end)
{
   UINT32 page;
   unsigned level;

   if (first == 0 && end == TEXTURE_LINES)
   {
      gpu->uploads_ro.count = 0;
      queue_upload(&gpu->uploads_ro, 0, 0, 0, 2048, 2048);
      return;
   }
   for (page = 0; page < 2048; page += 1024)
   {
      for (level = 0; level < MIP_LEVELS; level++)
      {
         const UINT32 start = page + (UINT32)mip_y_base[level];
         const UINT32 from  = first > start ? first : start;
         const UINT32 stop  = start + (1024u >> level);
         const UINT32 to    = end < stop ? end : stop;

         if (from < to)
            queue_upload(&gpu->uploads_ro, level, (unsigned)mip_x_base[level], from, 2048u >> level, to - from);
      }
   }
}

/* A page of a state, which is the same mostly. The one that a renderer in its own thread reads
 * is brought up to date as well. True if the renderer sees another one now. */
static bool load_page(const real3d_t *gpu, const UINT8 *from, UINT8 *to, UINT8 *shown, UINT8 *dirty, unsigned page)
{
   const UINT8 bit = (UINT8)(1 << (page & 7));
   bool differs, same;

   from += page * PAGE_SIZE;
   to   += page * PAGE_SIZE;
   if (!gpu->multi_threaded)
   {
      if (!memcmp(to, from, PAGE_SIZE))
         return false;
      memcpy(to, from, PAGE_SIZE);
      return true;
   }
   /* A texture without a mark is the same in both. Writes that wait in the culling RAM do not
    * get one. */
   same    = page >= OFFSET_TEXRAM / PAGE_SIZE && !(dirty[page / 8] & bit);
   shown  += page * PAGE_SIZE;
   differs = memcmp(shown, from, PAGE_SIZE) != 0;
   if (differs)
      memcpy(shown, from, PAGE_SIZE);
   if (differs || !same)
      memcpy(to, from, PAGE_SIZE);
   dirty[page / 8] &= (UINT8)~bit;
   return differs;
}

/* The culling and polygon RAMs, and the textures. The renderer only hears of the lines of those
 * that are others: a line is a page. */
static void load_memories(real3d_t *gpu, blockfile_t *file)
{
   const UINT8 *from = blockfile_borrow(file, OFFSET_TEXFIFO);
   UINT8 *to         = gpu->memory_pool;
   UINT8 *shown      = (UINT8 *)gpu->culling_ram_lo_ro;
   UINT8 *dirty      = gpu->culling_ram_lo_dirty;
   UINT32 first      = 0;            /* of the run of lines that is being gone through */
   bool in_run       = false;
   UINT32 page, line;

   if (!from)
      return;
   for (page = 0; page < OFFSET_TEXRAM / PAGE_SIZE; page++)
      load_page(gpu, from, to, shown, dirty, page);
   for (line = 0; line < TEXTURE_LINES; line++)
   {
      const bool differs = load_page(gpu, from, to, shown, dirty, page + line);

      if (differs && !in_run)
         first = line;
      else if (!differs && in_run)
         queue_lines(gpu, first, line);
      in_run = differs;
   }
   if (in_run)
      queue_lines(gpu, first, TEXTURE_LINES);
}

void real3d_load_state(real3d_t *gpu, blockfile_t *file)
{
   UINT32 poly_update_offset      = 0;
   UINT32 high_cull_update_offset = 0;
   bool written;

   if (!blockfile_find_block(file, "Real3D"))
   {
      ErrorLog("Unable to load Real3D GPU state. Save state file is corrupt.");
      return;
   }

   load_memories(gpu, file);
   blockfile_read(file, gpu->texture_fifo, MEM_POOL_SIZE_RW - OFFSET_TEXFIFO);
   gpu->uploads.count = 0;

   blockfile_read(file, &gpu->fifo_idx, sizeof(gpu->fifo_idx));
   blockfile_read(file, gpu->vrom_texture_fifo, sizeof(gpu->vrom_texture_fifo));

   blockfile_read(file, &gpu->dma_src, sizeof(gpu->dma_src));
   blockfile_read(file, &gpu->dma_dest, sizeof(gpu->dma_dest));
   blockfile_read(file, &gpu->dma_length, sizeof(gpu->dma_length));
   blockfile_read(file, &gpu->dma_data, sizeof(gpu->dma_data));
   blockfile_read(file, &gpu->dma_unknown_reg, sizeof(gpu->dma_unknown_reg));
   blockfile_read(file, &gpu->dma_status, sizeof(gpu->dma_status));
   blockfile_read(file, &gpu->dma_config, sizeof(gpu->dma_config));

   blockfile_read(file, gpu->internal_render_config, sizeof(gpu->internal_render_config));
   written = gpu->command_port_written != 0;
   blockfile_read_bool(file, &written);
   gpu->command_port_written = written;
   blockfile_read(file, &gpu->ping_pong, sizeof(gpu->ping_pong));
   blockfile_read(file, gpu->modeword, sizeof(gpu->modeword));
   blockfile_read(file, &gpu->vrom_texture_fifo_idx, sizeof(gpu->vrom_texture_fifo_idx));
   blockfile_read(file, gpu->config_regs, sizeof(gpu->config_regs));

   blockfile_read(file, &poly_update_offset, sizeof(poly_update_offset));
   blockfile_read(file, &high_cull_update_offset, sizeof(high_cull_update_offset));
   if (poly_update_offset != 0xFFFFFFFF)
      poly_update_offset += gpu->config_regs[0];
   gpu->poly_update_block     = poly_update_offset < CULLING_RAM_LO_WORDS - 2
         ? gpu->culling_ram_lo + poly_update_offset : NULL;
   gpu->high_ram_update_block = high_cull_update_offset < CULLING_RAM_LO_WORDS - 2
         ? gpu->culling_ram_lo + high_cull_update_offset : NULL;

   if (gpu->vrom_texture_fifo_idx > 2)
      gpu->vrom_texture_fifo_idx = 0;
   if (gpu->fifo_idx > TEXTURE_FIFO_WORDS)
      gpu->fifo_idx = 0;

   /* Older states have none of these: taken as they are between frames */
   gpu->ping_pong_copy     = gpu->ping_pong ^ 1;
   gpu->tilegen_draw_frame = false;
   gpu->block_culling_ro   = (gpu->modeword[JTAG_MERCURY] & 4) == 4;
   gpu->los_wanted         = 0;
   memset(gpu->los_next, 0, sizeof(gpu->los_next));
   if (blockfile_find_block(file, FRAME_BLOCK))
      transfer_frame(gpu, file);
   gpu->shown_frame        = gpu->frame;
   if (gpu->renderer.set_sun_clamp)
   {
      gpu->renderer.set_sun_clamp(gpu->renderer.object, (gpu->modeword[JTAG_MARS] & 0x40000) == 0);
      gpu->renderer.set_block_culling(gpu->renderer.object, gpu->block_culling_ro);
   }
}

/******************************************************************************
 Rendering
******************************************************************************/

/* Buffered writes go where they are for. @last is the last block of them, or
 * NULL if there are none; @offset is where they start in the low culling RAM,
 * and @dst_words the size of @dst. The game can write over the blocks too, so
 * one that does not fit ends it. */
static void sync_buffered_mem(const real3d_t *gpu, const UINT32 *last, UINT32 offset, UINT32 *dst, UINT32 dst_words,
      UINT8 *dirty)
{
   if (!last)
      return;
   while (offset < CULLING_RAM_LO_WORDS - 2)
   {
      const UINT32 *block = gpu->culling_ram_lo + offset;
      const UINT32 start  = BLOCK_START(block);
      const UINT32 end    = BLOCK_LAST(block);

      if (start > end || end >= dst_words || end - start >= CULLING_RAM_LO_WORDS - 2 - offset)
         break;
      memcpy(dst + start, BLOCK_DATA(block), (size_t)(end - start + 1) * 4);
      if (gpu->multi_threaded)
      {
         const UINT32 last_page = (end * 4) >> PAGE_WIDTH;
         UINT32 page;
         for (page = (start * 4) >> PAGE_WIDTH; page <= last_page; page++)
            MARK_DIRTY(dirty, page << PAGE_WIDTH);
      }
      if (block == last)
         break;
      offset += 2 + (end - start + 1);
   }
}

/* A frame is drawn of what there is now */
static void draw_frame(real3d_t *gpu)
{
   gpu->tilegen_draw_frame   = false;
   gpu->command_port_written = false;

   /* In multi-threaded mode block_culling_ro is copied over at the sync */
   gpu->block_culling_ro = (gpu->modeword[JTAG_MERCURY] & 4) == 4;
   if (!gpu->multi_threaded && gpu->renderer.set_block_culling)
      gpu->renderer.set_block_culling(gpu->renderer.object, gpu->block_culling_ro);
}

static void upload_texture(real3d_t *gpu, UINT32 header, const UINT16 *tex_data, UINT32 available);

static void flush_textures(real3d_t *gpu)
{
   /* If the texture header/data aren't present, discard the texture (prevents
    * garbage textures in Ski Champ) */
   if (gpu->fifo_idx > 2)
   {
      UINT32 i;
      for (i = 0; i < gpu->fifo_idx - 2; )
      {
         /* The size is in bytes of texture data; with the two header words, in words */
         const UINT32 size   = (2 + gpu->texture_fifo[i + 0] / 2) / 4;
         const UINT32 header = gpu->texture_fifo[i + 1];   /* texture information header */

         if (size == 0)   /* would loop forever */
            break;
         /* Its data is what was written of it: a header can ask for more */
         upload_texture(gpu, header, (const UINT16 *)&gpu->texture_fifo[i + 2], 2 * (gpu->fifo_idx - (i + 2)));
         i += size;
      }
   }
   gpu->fifo_idx = 0;
}

void real3d_begin_vblank(real3d_t *gpu)
{
   gpu->ping_pong_copy = gpu->ping_pong;

   /* What was written since the bit flipped takes effect now */
   sync_buffered_mem(gpu, gpu->high_ram_update_block, 0, gpu->culling_ram_hi, CULLING_RAM_HI_WORDS,
         gpu->culling_ram_hi_dirty);
   sync_buffered_mem(gpu, gpu->poly_update_block, gpu->config_regs[0], gpu->poly_ram, POLY_RAM_WORDS,
         gpu->poly_ram_dirty);
   gpu->poly_update_block     = NULL;
   gpu->high_ram_update_block = NULL;

   if (gpu->command_port_written)
      flush_textures(gpu);
   if (gpu->tilegen_draw_frame && gpu->command_port_written)
      draw_frame(gpu);
}

void real3d_end_vblank(real3d_t *gpu)
{
   gpu->error = false;   /* clear error (just needs to be done once per frame) */
}

void real3d_flip_ping_pong_bit(real3d_t *gpu)
{
   gpu->ping_pong            = !gpu->ping_pong;
   gpu->tilegen_draw_frame   = false;
   gpu->command_port_written = false;
}

void real3d_tilegen_draw_frame(real3d_t *gpu, UINT32 flags)
{
   (void)flags;
   gpu->tilegen_draw_frame = true;

   /* After the flip the frame is drawn at the vertical blank */
   if (!POLL_PING_PONG(gpu) && gpu->command_port_written)
      draw_frame(gpu);
}

static UINT32 update_snapshot(const UINT8 *src, UINT8 *dst, unsigned size, UINT8 *dirty)
{
   const unsigned dirty_size = DIRTY_SIZE(size);
   UINT32 copied             = 0;
   unsigned i, j;

   for (i = 0; i < dirty_size; i++, src += 8 * PAGE_SIZE, dst += 8 * PAGE_SIZE)
   {
      UINT8 d = dirty[i];
      if (!d)
         continue;
      for (j = 0; j < 8; j++, d >>= 1)
      {
         if (d & 1)
         {
            /* If not at the very end of the region, an extra 4 bytes: a write
             * may have gone across the end of its page */
            const UINT32 to_copy = (i < dirty_size - 1 || j < 7) ? PAGE_SIZE + 4 : PAGE_SIZE;
            memcpy(dst + j * PAGE_SIZE, src + j * PAGE_SIZE, to_copy);
            copied += to_copy;
         }
      }
      dirty[i] = 0;
   }
   return copied;
}

static UINT32 update_snapshots(real3d_t *gpu)
{
   return update_snapshot((const UINT8 *)gpu->culling_ram_lo, (UINT8 *)gpu->culling_ram_lo_ro, 0x400000, gpu->culling_ram_lo_dirty)
        + update_snapshot((const UINT8 *)gpu->culling_ram_hi, (UINT8 *)gpu->culling_ram_hi_ro, 0x100000, gpu->culling_ram_hi_dirty)
        + update_snapshot((const UINT8 *)gpu->poly_ram,       (UINT8 *)gpu->poly_ram_ro,       0x400000, gpu->poly_ram_dirty)
        + update_snapshot((const UINT8 *)gpu->texture_ram,    (UINT8 *)gpu->texture_ram_ro,    0x800000, gpu->texture_ram_dirty);
}

UINT32 real3d_sync_snapshots(real3d_t *gpu)
{
   real3d_upload_queue_t queue;

   gpu->shown_frame = gpu->frame;

   /* Only with the renderer in its own thread are there snapshots */
   if (!gpu->multi_threaded)
      return 0;

   /* The queue of uploads becomes the renderer's, and the other one, which it
    * has emptied, is filled next */
   queue                 = gpu->uploads_ro;
   gpu->uploads_ro       = gpu->uploads;
   gpu->uploads          = queue;
   gpu->uploads.count    = 0;

   if (gpu->renderer.set_block_culling)
      gpu->renderer.set_block_culling(gpu->renderer.object, gpu->block_culling_ro);

   return update_snapshots(gpu);
}

void real3d_begin_frame(real3d_t *gpu)
{
   /* Any texture uploads to the renderer that have been queued */
   unsigned i;

   for (i = 0; i < gpu->uploads_ro.count; i++)
   {
      const real3d_upload_t *upload = &gpu->uploads_ro.items[i];
      gpu->renderer.upload_textures(gpu->renderer.object, upload->level, upload->x, upload->y,
            upload->width, upload->height);
   }
   gpu->uploads_ro.count = 0;
}

void real3d_begin_run(real3d_t *gpu)
{
   memcpy(gpu->los, gpu->los_next, sizeof(gpu->los));
   if (!++gpu->frame)
      gpu->frame = 1;
}

/* The renderer gets the lines of sight that it was asked for when it rendered last, and
 * asks for those of this frame. If a state was loaded in between, the machine waits for
 * others. Without them it goes on with those it had. */
static void take_los(real3d_t *gpu)
{
   unsigned slot = gpu->los_asked % REAL3D_LOS_RESULTS;
   int i;

   gpu->los_results[slot].frame = gpu->los_asked;
   for (i = 0; i < 4; i++)
   {
      const float value = gpu->renderer.los_value ? gpu->renderer.los_value(gpu->renderer.object, i) : 0.0f;
      memcpy(&gpu->los_results[slot].values[i], &value, sizeof(value));
   }
   slot = gpu->los_wanted % REAL3D_LOS_RESULTS;
   if (gpu->los_wanted && gpu->los_results[slot].frame == gpu->los_wanted)
      memcpy(gpu->los_next, gpu->los_results[slot].values, sizeof(gpu->los_next));
   gpu->los_asked  = gpu->shown_frame;
   gpu->los_wanted = gpu->shown_frame;
}

void real3d_render_frame(real3d_t *gpu)
{
   gpu->renderer.render_frame(gpu->renderer.object);
   take_los(gpu);
}

/******************************************************************************
 Texture Uploading and Decoding
******************************************************************************/

/* Tables of texel offsets corresponding to an NxN texel texture tile */
static const unsigned decode8x8[64] =
{
    1, 0, 5, 4, 9, 8,13,12,
    3, 2, 7, 6,11,10,15,14,
   17,16,21,20,25,24,29,28,
   19,18,23,22,27,26,31,30,
   33,32,37,36,41,40,45,44,
   35,34,39,38,43,42,47,46,
   49,48,53,52,57,56,61,60,
   51,50,55,54,59,58,63,62
};

static const unsigned decode8x4[32] =
{
    1, 0, 5, 4,
    3, 2, 7, 6,
    9, 8,13,12,
   11,10,15,14,
   17,16,21,20,
   19,18,23,22,
   25,24,29,28,
   27,26,31,30
};

static const unsigned decode8x2[16] =
{
    1, 0,
    3, 2,
    5, 4,
    7, 6,
    9, 8,
   11,10,
   13,12,
   15,14
};

static void queue_upload(real3d_upload_queue_t *queue, unsigned level, unsigned x, unsigned y, unsigned width,
      unsigned height)
{
   real3d_upload_t *upload;

   if (queue->count == queue->capacity)
   {
      const unsigned capacity = queue->capacity ? 2 * queue->capacity : 256;
      real3d_upload_t *items  = (real3d_upload_t *)realloc(queue->items, capacity * sizeof(*items));
      if (!items)
         return;
      queue->items    = items;
      queue->capacity = capacity;
   }
   upload         = &queue->items[queue->count++];
   upload->level  = level;
   upload->x      = x;
   upload->y      = y;
   upload->width  = width;
   upload->height = height;
}

/* The renderer hears of a texture: at the next sync if it has its own thread */
static void tell_renderer(real3d_t *gpu, unsigned level, unsigned x, unsigned y, unsigned width, unsigned height)
{
   if (gpu->multi_threaded)
      queue_upload(&gpu->uploads, level, x, y, width, height);
   else if (gpu->renderer.upload_textures)
      gpu->renderer.upload_textures(gpu->renderer.object, level, x, y, width, height);
}

/* It keeps the levels apart, but in the texture RAM the smaller ones are where larger ones
 * have texels as well. Those are the same, too. */
static void tell_other_levels(real3d_t *gpu, unsigned level, unsigned x, unsigned y, unsigned width, unsigned height)
{
   const unsigned page = y & ~1023u;
   unsigned other;

   for (other = 0; other < MIP_LEVELS; other++)
   {
      const unsigned left   = MAX(x, (unsigned)mip_x_base[other]);
      const unsigned right  = MIN(x + width, 2048);
      const unsigned top    = MAX(y, page + (unsigned)mip_y_base[other]);
      const unsigned bottom = MIN(y + height, page + (unsigned)mip_y_base[other] + (1024u >> other));

      if (other != level && left < right && top < bottom)
         tell_renderer(gpu, other, left, top, right - left, bottom - top);
   }
}

/* Decodes a texture into the texture RAM and tells the renderer. Gives the
 * number of 16-bit words of @tex_data that it was. There are @available of
 * them: a texture that would be more is decoded as far as they go. */
static UINT32 store_texture(real3d_t *gpu, unsigned level, unsigned x_pos, unsigned y_pos, unsigned width,
      unsigned height, const UINT16 *tex_data, UINT32 available, bool sixteen_bit, bool write_lsb, bool write_msb)
{
   const UINT32 tile_x       = width < 8 ? width : 8;
   const UINT32 tile_y       = height < 8 ? height : 8;
   const unsigned *decode    = (tile_x == 8) ? decode8x8 : (tile_x == 4) ? decode8x4 : (tile_x == 2) ? decode8x2 : NULL;
   UINT16 *tex_ram           = gpu->texture_ram;
   const UINT32 tex_ram_size = 2048 * 2048;  /* texels. Data past the last row has nowhere to go. */
   UINT32 used               = 0;
   UINT32 x, y, xx, yy;

   if (sixteen_bit)
   {
      for (y = y_pos; y < y_pos + height; y += tile_y)
      {
         for (x = x_pos; x < x_pos + width; x += tile_x)
         {
            UINT32 dest_offset = y * 2048 + x;
            if (available - used < tile_y * tile_x)
               goto done;
            for (yy = 0; yy < tile_y && dest_offset + tile_x <= tex_ram_size; yy++)
            {
               UINT16 *dest        = tex_ram + dest_offset;
               const unsigned *src = decode + yy * tile_x;
               for (xx = 0; xx < tile_x; xx++)
                  dest[xx] = tex_data[src[xx]];
               dest_offset += 2048;   /* next line */
            }
            tex_data += tile_y * tile_x;   /* next tile */
            used     += tile_y * tile_x;
         }
      }
   }
   else
   {
      /* 8-bit textures: a byte of the texel, or both, is written. The data is
       * in the same tile order, half as many words. */
      static const UINT16 byte_mask[4] = { 0xFFFF, 0xFF00, 0x00FF, 0x0000 };
      const UINT16 keep_mask           = byte_mask[(write_lsb ? 1 : 0) | (write_msb ? 2 : 0)];
      const UINT32 offset              = (tile_y * tile_x) / 2 > 1 ? (tile_y * tile_x) / 2 : 1;

      for (y = y_pos; y < y_pos + height; y += tile_y)
      {
         for (x = x_pos; x < x_pos + width; x += tile_x)
         {
            UINT32 dest_offset = y * 2048 + x;
            if (available - used < offset)
               goto done;
            for (yy = 0; yy < tile_y && (write_lsb || write_msb) && dest_offset + tile_x <= tex_ram_size; yy++)
            {
               UINT16 *dest = tex_ram + dest_offset;
               for (xx = 0; xx < tile_x; xx++)
               {
                  const UINT8 shift  = (UINT8)(8 * ((xx & 1) ^ 1));
                  const UINT8 index  = (UINT8)((yy ^ 1) * tile_x + (xx ^ 1) - (tile_x & 1));
                  const UINT16 texel = (UINT16)(((tex_data[decode[index] / 2] >> shift) & 0xFF) * 0x0101);
                  dest[xx]           = (UINT16)((dest[xx] & keep_mask) | (texel & ~keep_mask));
               }
               dest_offset += 2048;   /* next line */
            }
            tex_data += offset;   /* next tile */
            used     += offset;
         }
      }
   }

done:
   /* A line of the texture RAM is a page (2048 texels of 2 bytes). A texture
    * that runs past the right edge goes on in the lines below. */
   if (gpu->multi_threaded && (sixteen_bit || write_lsb || write_msb))
   {
      const UINT32 end       = y_pos + height - 1 + (x_pos + width - 1) / 2048;
      const UINT32 last_line = end < 2047 ? end : 2047;
      for (y = y_pos; y <= last_line; y++)
         MARK_DIRTY(gpu->texture_ram_dirty, y << PAGE_WIDTH);
   }

   tell_renderer(gpu, level, x_pos, y_pos, width, height);
   if (x_pos + width > 1024 && (y_pos & 1023) + height > 512)
      tell_other_levels(gpu, level, x_pos, y_pos, width, height);
   return used;
}

/*
Texture header:
-------- -------- -------- --xxxxxx X-position
-------- -------- ----xxxx x------- Y-position
-------- -------x xx------ -------- Width
-------- ----xxx- -------- -------- Height
-------- ---x---- -------- -------- Texture page
-------- --x----- -------- -------- Write 8-bit data to the lower byte of texel
-------- -x------ -------- -------- Write 8-bit data to the upper byte of texel
-------- x------- -------- -------- Bitdepth, 0 = 8-bit, 1 = 16-bit
xxxxxxxx -------- -------- -------- Texture type:
                                      0x00 = texture with mipmaps
                                      0x01 = texture without mipmaps
                                      0x02 = only mipmaps
                                      0x80 = possibly gamma table
*/

/* Texture data will be in little endian format */
static void upload_texture(real3d_t *gpu, UINT32 header, const UINT16 *tex_data, UINT32 available)
{
   const UINT32 x        = 32 * (header & 0x3F);
   const UINT32 y        = 32 * ((header >> 7) & 0x1F);
   const UINT32 page     = (header >> 20) & 1;
   UINT32 width          = 32 << ((header >> 14) & 7);
   UINT32 height         = 32 << ((header >> 17) & 7);
   const UINT32 type     = (header >> 24) & 0xFF;
   const bool sixteen    = ((header >> 23) & 1) != 0;
   const bool write_msb  = ((header >> 22) & 1) != 0;
   const bool write_lsb  = ((header >> 21) & 1) != 0;
   UINT32 used;
   int i;

   switch (type)
   {
      case 0x00:  /* texture w/ mipmaps */
      case 0x01:  /* texture w/out mipmaps */
         used       = store_texture(gpu, 0, x, y + page * 1024, width, height, tex_data, available, sixteen, write_lsb, write_msb);
         tex_data  += used;
         available -= used;
         if (type == 0x01)
            break;
         /* fall through */
      case 0x02:  /* mipmaps only */
         for (i = 1; width >= 4 && height >= 4; i++)
         {
            const int x_pos = mip_x_base[i] + (int)(x / (UINT32)mip_divisor[i]);
            const int y_pos = mip_y_base[i] + (int)(y / (UINT32)mip_divisor[i]);
            width  /= 2;
            height /= 2;
            used       = store_texture(gpu, (unsigned)i, (unsigned)x_pos, (unsigned)y_pos + page * 1024, width, height,
                  tex_data, available, sixteen, write_lsb, write_msb);
            tex_data  += used;
            available -= used;
         }
         break;
      default:    /* 0x80: MAME thinks these might be a gamma table (vf3 uploads this as the first texture); others unknown */
         break;
   }
}

/******************************************************************************
 DMA Device

 Register 0xC:
 -------------
 +---+---+---+---+---+---+---+---+
 |BUS|???|???|???|???|???|???|IRQ|
 +---+---+---+---+---+---+---+---+
  BUS:  Busy (see von2 0x18A104) if 1.
  IRQ:  IRQ pending.
******************************************************************************/

static void dma_copy(real3d_t *gpu)
{
   const bus_t *bus = gpu->bus;

   if (gpu->dma_config & 0x80)   /* reverse bytes */
   {
      while (gpu->dma_length != 0)
      {
         const UINT32 data = bus_read32(bus, gpu->dma_src);
         bus_write32(bus, gpu->dma_dest, FLIP32(data));
         gpu->dma_src  += 4;
         gpu->dma_dest += 4;
         --gpu->dma_length;
      }
   }
   else
   {
      while (gpu->dma_length != 0)
      {
         bus_write32(bus, gpu->dma_dest, bus_read32(bus, gpu->dma_src));
         gpu->dma_src  += 4;
         gpu->dma_dest += 4;
         --gpu->dma_length;
      }
   }
}

UINT8 real3d_read_dma_register8(const real3d_t *gpu, unsigned reg)
{
   switch (reg)
   {
      case 0xC: return gpu->dma_status;
      case 0xE: return gpu->dma_config;
      default:  return 0;
   }
}

void real3d_write_dma_register8(real3d_t *gpu, unsigned reg, UINT8 data)
{
   switch (reg)
   {
      case 0xD:   /* IRQ acknowledge */
         if (data & 1)
         {
            gpu->dma_status &= ~1;
            irq_deassert(gpu->irq, gpu->dma_irq);
         }
         break;
      case 0xE:   /* configuration */
         gpu->dma_config = data;
         break;
      default:
         break;
   }
}

UINT32 real3d_read_dma_register32(const real3d_t *gpu, unsigned reg)
{
   return reg == 0x14 ? gpu->dma_data : 0;   /* command result */
}

void real3d_write_dma_register32(real3d_t *gpu, unsigned reg, UINT32 data)
{
   switch (reg)
   {
      case 0x00:  /* DMA source address */
         gpu->dma_src = data;
         break;
      case 0x04:  /* DMA destination address */
         gpu->dma_dest = data;
         break;
      case 0x08:  /* DMA length */
         gpu->dma_length = data;
         dma_copy(gpu);
         if (gpu->dma_config & 1)   /* only fire an IRQ if the low bit of dma_config is set */
         {
            gpu->dma_status |= 1;
            irq_assert(gpu->irq, gpu->dma_irq);
         }
         break;
      case 0x10:  /* command register */
         if (data & 0x20000000)        /* DMA ID command */
            gpu->dma_data = REAL3D_PCI_ID_STEP_1X;
         else if (data & 0x80000000)
            gpu->dma_data = real3d_read_register(gpu, data & 0x3F);
         break;
      case 0x14:  /* ? */
         gpu->dma_data = 0xFFFFFFFF;
         break;
      default:
         break;
   }
}

void real3d_write_configuration_register(real3d_t *gpu, unsigned reg, UINT32 data)
{
   gpu->config_regs[(reg & 0xF) / 4] = data;
}

/******************************************************************************
 Basic Emulation Functions, Registers, Memory, and Texture FIFO
******************************************************************************/

void real3d_flush(real3d_t *gpu)
{
   gpu->command_port_written = true;

   if (!POLL_PING_PONG(gpu))
   {
      flush_textures(gpu);
      if (gpu->tilegen_draw_frame)
         draw_frame(gpu);
   }
}

void real3d_write_texture_fifo(real3d_t *gpu, UINT32 data)
{
   if (gpu->fifo_idx >= TEXTURE_FIFO_WORDS)
   {
      if (!gpu->error)
         ErrorLog("Overflow in Real3D texture FIFO!");
      gpu->error = true;
   }
   else
      gpu->texture_fifo[gpu->fifo_idx++] = data;
}

void real3d_write_texture_port(real3d_t *gpu, unsigned reg, UINT32 data)
{
   (void)reg;

   if (gpu->step == 0x10)
   {
      /* Step 1.0: a texture straight from the video ROM, through the FIFO */
      const UINT32 addr      = data & 0xFFFFFF;
      const UINT32 room      = TEXTURE_FIFO_WORDS - gpu->fifo_idx;
      UINT32 num_words       = (2 + gpu->vrom[addr + 0] / 2) / 4;
      UINT32 i;

      /* Up to one more than there is room for, which is the overflow */
      if (num_words > room + 1)
         num_words = room + 1;
      for (i = 0; i < num_words; i++)
         real3d_write_texture_fifo(gpu, gpu->vrom[(addr + i) & 0xFFFFFF]);
   }
   else if (gpu->vrom_texture_fifo_idx == 2)
   {
      /* The third write: the texture of the two before it, an address and a
       * header. From the polygon RAM or from the video ROM. */
      const UINT32 addr   = gpu->vrom_texture_fifo[0];
      const UINT32 header = gpu->vrom_texture_fifo[1];

      /* Up to the end of the memory it is in */
      if (addr < 0x100000)
         upload_texture(gpu, header, (const UINT16 *)&gpu->poly_ram[addr], 2 * (0x100000 - addr));
      else
         upload_texture(gpu, header, (const UINT16 *)&gpu->vrom[addr & 0xFFFFFF], 2 * (0x1000000 - (addr & 0xFFFFFF)));
      gpu->vrom_texture_fifo_idx = 0;
   }
   else
      gpu->vrom_texture_fifo[gpu->vrom_texture_fifo_idx++] = data;
}

void real3d_write_low_culling_ram(real3d_t *gpu, UINT32 addr, UINT32 data)
{
   if (gpu->multi_threaded)
      MARK_DIRTY(gpu->culling_ram_lo_dirty, addr);
   gpu->culling_ram_lo[addr / 4] = data;
}

/* A write after the ping-pong bit has flipped: to the end of the last block
 * of them, or into a new one if it does not go on where that one stopped.
 * Gives the last block. @offset is where the first one goes in the low culling
 * RAM; what does not fit in there is dropped. */
static UINT32 *buffer_write(real3d_t *gpu, UINT32 *block, UINT32 offset, UINT32 addr, UINT32 data)
{
   const UINT32 *end = gpu->culling_ram_lo + CULLING_RAM_LO_WORDS;

   if (!block)
   {
      if (offset > CULLING_RAM_LO_WORDS - 3)
         return NULL;
      block              = gpu->culling_ram_lo + offset;
      BLOCK_START(block) = addr;
   }
   else if (BLOCK_LAST(block) + 1 != addr)
   {
      /* The game can have written over the block, so its size is anything */
      const UINT32 count = BLOCK_COUNT(block);

      if ((size_t)count + 5 > (size_t)(end - block))
         return block;
      block             += 2 + count;
      BLOCK_START(block) = addr;
   }
   else if ((size_t)(addr - BLOCK_START(block)) + 3 > (size_t)(end - block))
      return block;
   BLOCK_LAST(block) = addr;
   BLOCK_DATA(block)[addr - BLOCK_START(block)] = data;
   return block;
}

void real3d_write_high_culling_ram(real3d_t *gpu, UINT32 addr, UINT32 data)
{
   if (POLL_PING_PONG(gpu))
   {
      /* Updates are written to the start of low culling memory */
      gpu->high_ram_update_block = buffer_write(gpu, gpu->high_ram_update_block, 0, addr / 4, data);
      return;
   }
   if (gpu->multi_threaded)
      MARK_DIRTY(gpu->culling_ram_hi_dirty, addr);
   gpu->culling_ram_hi[addr / 4] = data;
}

void real3d_write_polygon_ram(real3d_t *gpu, UINT32 addr, UINT32 data)
{
   if (POLL_PING_PONG(gpu))
   {
      gpu->poly_update_block = buffer_write(gpu, gpu->poly_update_block, gpu->config_regs[0], addr / 4, data);
      return;
   }
   if (gpu->multi_threaded)
      MARK_DIRTY(gpu->poly_ram_dirty, addr);
   gpu->poly_ram[addr / 4] = data;
}

/* Registers correspond to the Stat_Pckt in the Real3d sdk */
void real3d_write_jtag_modeword(void *object, enum jtag_asic device, UINT32 data)
{
   real3d_t *gpu = (real3d_t *)object;

   gpu->modeword[device] = data;
   if (device == JTAG_MARS && gpu->renderer.set_sun_clamp)
      gpu->renderer.set_sun_clamp(gpu->renderer.object, (data & 0x40000) == 0);
}

/*
Stat Packet

0x00:   xxxx---- -------- -------- --------     spare1
        ----x--- -------- -------- --------     gp_done
        -----x-- -------- -------- --------     dp_done
        ------x- -------- -------- --------     ping_pong
        -------x -------- -------- --------     update_done
        -------- x------- -------- --------     rend_done
        -------- -xxxxxxx xxxxxxxx xxxxxxxx     tot_clks 23bit val (0x7FFFFF). This is a 33.33mhz clock value.
                                                Think this is the time the GPU takes to process the frame, used by software to
                                                estimate the frame rate.

0x01:   -------- -------- -------- --------     spare2
        -------- -xxxxxxx xxxxxxxx xxxxxxxx     vpt0_clks - not sure what this is used for (if anything). It's not used by the SDK

0x02:   -------- -------- -------- --------     spare3
        -------- -xxxxxxx xxxxxxxx xxxxxxxx     vpt1_clks - not sure what this is used for (if anything). It's not used by the SDK

0x03:   -------- -------- -------- --------     spare4
        -------- -xxxxxxx xxxxxxxx xxxxxxxx     vpt2_clks - not sure what this is used for (if anything). It's not used by the SDK

0x04:   -------- -------- -------- --------     spare5
        -------- -xxxxxxx xxxxxxxx xxxxxxxx     vpt3_clks - not sure what this is used for (if anything). It's not used by the SDK


0x05:   range0      (float) Line of sight value for priority level 0
0x06:   range1      (float) Line of sight value for priority level 1
0x07:   range2      (float) Line of sight value for priority level 2
0x08:   range3      (float) Line of sight value for priority level 3
0x09:   ls_cycle    (uint32) Think this is the frame number, don't think it's used by model3, since games never read this far into memory
*/
UINT32 real3d_read_register(real3d_t *gpu, unsigned reg)
{
   if (reg == 0)
      return 0xfdffffff | (gpu->ping_pong ? 0x02000000 : 0x0);
   if (reg >= 20 && reg <= 32)   /* line of sight registers */
      return gpu->los[(reg - 20) / 4];
   return 0xffffffff;
}

UINT32 real3d_read_pci_config_space(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset)
{
   const real3d_t *gpu = (const real3d_t *)object;
   UINT32 d;

   (void)device;
   (void)offset;
   if (bits == 8 || reg != 0x00)
      return 0;

   /* Device ID and Vendor ID */
   d = FLIP32(gpu->pci_id);
   if (bits == 16)
   {
      d >>= (2 - offset) * 8;  /* offset will be 0 or 2 only; select either high or low word */
      d  &= 0xFFFF;
   }
   return d;
}

void real3d_write_pci_config_space(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset,
      UINT32 data)
{
   (void)object;
   (void)device;
   (void)reg;
   (void)bits;
   (void)offset;
   (void)data;
}

void real3d_reset(real3d_t *gpu)
{
   gpu->error                 = false;
   gpu->ping_pong             = 0;
   gpu->command_port_written  = false;
   gpu->tilegen_draw_frame    = false;
   gpu->block_culling_ro      = false;
   gpu->uploads.count         = 0;
   gpu->uploads_ro.count      = 0;
   gpu->fifo_idx              = 0;
   gpu->vrom_texture_fifo_idx = 0;
   gpu->ping_pong_copy        = 0;
   gpu->frame                 = 0;
   gpu->shown_frame           = 0;
   gpu->los_asked             = 0;
   gpu->los_wanted            = 0;
   memset(gpu->los, 0, sizeof(gpu->los));
   memset(gpu->los_next, 0, sizeof(gpu->los_next));
   memset(gpu->los_results, 0, sizeof(gpu->los_results));

   gpu->dma_src         = 0;
   gpu->dma_dest        = 0;
   gpu->dma_length      = 0;
   gpu->dma_data        = 0;
   gpu->dma_unknown_reg = 0;
   gpu->dma_status      = 0;
   gpu->dma_config      = 0;

   gpu->poly_update_block     = NULL;
   gpu->high_ram_update_block = NULL;

   memset(gpu->config_regs, 0, sizeof(gpu->config_regs));
   memset(gpu->memory_pool, 0, gpu->multi_threaded ? MEMORY_POOL_SIZE : MEM_POOL_SIZE_RW);
   memset(gpu->vrom_texture_fifo, 0, sizeof(gpu->vrom_texture_fifo));
   memset(gpu->internal_render_config, 0, sizeof(gpu->internal_render_config));

   /* The renderer still has the textures */
   queue_lines(gpu, 0, TEXTURE_LINES);
}

/******************************************************************************
 Configuration, Initialization, and Shutdown
******************************************************************************/

void real3d_attach_renderer(real3d_t *gpu, const real3d_renderer_t *renderer)
{
   void *object;

   gpu->renderer = *renderer;
   object        = renderer->object;

   /* If multi-threaded, attach read-only snapshots to renderer instead of real ones */
   if (gpu->multi_threaded)
      renderer->attach_memory(object, gpu->culling_ram_lo_ro, gpu->culling_ram_hi_ro, gpu->poly_ram_ro, gpu->vrom,
            gpu->texture_ram_ro);
   else
      renderer->attach_memory(object, gpu->culling_ram_lo, gpu->culling_ram_hi, gpu->poly_ram, gpu->vrom,
            gpu->texture_ram);
   renderer->set_stepping(object, gpu->step);

   /* A renderer that is attached later than the first one (the 3D engine was
    * changed) has none of what was sent before it existed */
   renderer->upload_textures(object, 0, 0, 0, 2048, 2048);
   gpu->uploads_ro.count = 0;
   renderer->set_sun_clamp(object, (gpu->modeword[JTAG_MARS] & 0x40000) == 0);
   renderer->set_block_culling(object, gpu->block_culling_ro);
}

void real3d_set_stepping(real3d_t *gpu, int stepping)
{
   gpu->step = stepping;
   if (gpu->step != 0x10 && gpu->step != 0x15 && gpu->step != 0x20 && gpu->step != 0x21)
      gpu->step = 0x10;

   /* Set PCI ID */
   gpu->pci_id = stepping >= 0x20 ? REAL3D_PCI_ID_STEP_2X : REAL3D_PCI_ID_STEP_1X;

   /* Pass to renderer */
   if (gpu->renderer.set_stepping)
      gpu->renderer.set_stepping(gpu->renderer.object, gpu->step);
}

bool real3d_init(real3d_t *gpu, const UINT8 *vrom, const bus_t *bus, irq_t *irq, unsigned dma_irq_bit,
      bool multi_threaded)
{
   const UINT32 mem_size = multi_threaded ? MEMORY_POOL_SIZE : MEM_POOL_SIZE_RW;
   UINT8 *pool;

   memset(gpu, 0, sizeof(*gpu));
   gpu->multi_threaded = multi_threaded;
   gpu->bus            = bus;
   gpu->irq            = irq;
   gpu->dma_irq        = dma_irq_bit;
   gpu->vrom           = (const UINT32 *)vrom;

   /* Allocate all Real3D RAM regions */
   pool = (UINT8 *)malloc(mem_size);
   if (!pool)
   {
      ErrorLog("Insufficient memory for Real3D object (needs %1.1f MB).", (float)mem_size / (float)0x100000);
      return false;
   }
   gpu->memory_pool = pool;

   /* Set up main pointers */
   gpu->culling_ram_lo = (UINT32 *)&pool[OFFSET_8C];
   gpu->culling_ram_hi = (UINT32 *)&pool[OFFSET_8E];
   gpu->poly_ram       = (UINT32 *)&pool[OFFSET_98];
   gpu->texture_ram    = (UINT16 *)&pool[OFFSET_TEXRAM];
   gpu->texture_fifo   = (UINT32 *)&pool[OFFSET_TEXFIFO];

   /* If multi-threaded, set up pointers for read-only snapshots and dirty page arrays too */
   if (multi_threaded)
   {
      gpu->culling_ram_lo_ro    = (UINT32 *)&pool[OFFSET_8C_RO];
      gpu->culling_ram_hi_ro    = (UINT32 *)&pool[OFFSET_8E_RO];
      gpu->poly_ram_ro          = (UINT32 *)&pool[OFFSET_98_RO];
      gpu->texture_ram_ro       = (UINT16 *)&pool[OFFSET_TEXRAM_RO];
      gpu->culling_ram_lo_dirty = &pool[OFFSET_8C_DIRTY];
      gpu->culling_ram_hi_dirty = &pool[OFFSET_8E_DIRTY];
      gpu->poly_ram_dirty       = &pool[OFFSET_98_DIRTY];
      gpu->texture_ram_dirty    = &pool[OFFSET_TEXRAM_DIRTY];
   }
   return true;
}

void real3d_free(real3d_t *gpu)
{
   free(gpu->memory_pool);
   free(gpu->uploads.items);
   free(gpu->uploads_ro.items);
   memset(gpu, 0, sizeof(*gpu));
}
