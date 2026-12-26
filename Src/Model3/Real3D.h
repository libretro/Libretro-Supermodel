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
 * Real3D.h
 *
 * The Real3D graphics hardware: its memories, the texture FIFO and the
 * decoding of textures, the DMA device, and what of it is kept back for a
 * renderer running in another thread.
 */

#ifndef INCLUDED_REAL3D_H
#define INCLUDED_REAL3D_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "IRQ.h"
#include "JTAG.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* PCI vendor and device IDs */
#define REAL3D_PCI_ID_STEP_1X 0x16C311DB
#define REAL3D_PCI_ID_STEP_2X 0x178611DB

/* The renderer, as the Real3D sees it */
typedef struct real3d_renderer
{
   void *object;
   void  (*attach_memory)(void *object, const UINT32 *culling_ram_lo, const UINT32 *culling_ram_hi,
            const UINT32 *poly_ram, const UINT32 *vrom, const UINT16 *texture_ram);
   void  (*set_stepping)(void *object, int stepping);
   /* A rectangle of the texture sheet has changed, at a mipmap level */
   void  (*upload_textures)(void *object, unsigned level, unsigned x, unsigned y, unsigned width, unsigned height);
   void  (*set_sun_clamp)(void *object, bool enable);
   void  (*set_block_culling)(void *object, bool enable);
   float (*los_value)(void *object, int layer);    /* line of sight of a priority level */
   void  (*render_frame)(void *object);
} real3d_renderer_t;

#define REAL3D_LOS_RESULTS 16

typedef struct real3d_upload
{
   unsigned level;   /* mipmap level of the texture, saves calculating this later */
   unsigned x, y;
   unsigned width, height;
} real3d_upload_t;

typedef struct real3d_upload_queue
{
   real3d_upload_t *items;
   unsigned count, capacity;
} real3d_upload_queue_t;

typedef struct real3d
{
   real3d_renderer_t renderer;
   const bus_t  *bus;            /* for the DMA device */
   irq_t        *irq;
   const UINT32 *vrom;           /* video ROM */

   UINT8  *memory_pool;          /* all memory allocated here */
   UINT32 *culling_ram_lo;       /* 4 MB of culling RAM at 8C000000 */
   UINT32 *culling_ram_hi;       /* 1 MB of culling RAM at 8E000000 */
   UINT32 *poly_ram;             /* 4 MB of polygon RAM at 98000000 */
   UINT16 *texture_ram;          /* 8 MB of internal texture RAM */
   UINT32 *texture_fifo;         /* 1 MB texture FIFO at 0x94000000 */

   /* With the renderer in its own thread: what it reads, brought up to date
    * between frames from the pages marked dirty */
   UINT32 *culling_ram_lo_ro;
   UINT32 *culling_ram_hi_ro;
   UINT32 *poly_ram_ro;
   UINT16 *texture_ram_ro;
   UINT8  *culling_ram_lo_dirty;
   UINT8  *culling_ram_hi_dirty;
   UINT8  *poly_ram_dirty;
   UINT8  *texture_ram_dirty;
   real3d_upload_queue_t uploads;      /* texture uploads of the frame being emulated */
   real3d_upload_queue_t uploads_ro;   /* and of the one to be rendered: this one also
                                        * without a thread, for what a state has changed */

   /* Writes that came after the ping-pong bit flipped wait in the unused part
    * of the low culling RAM until the vertical blank. Each points at the last
    * block of its updates, NULL if there is none. */
   UINT32 *poly_update_block;
   UINT32 *high_ram_update_block;

   UINT64 internal_render_config[2];
   UINT32 config_regs[4];        /* [0] ping-pong memory size, in 32-bit words; [1] flags; [2] ping-pong and update memory size */
   UINT32 modeword[5];           /* of the ASICs, set through JTAG */
   UINT32 vrom_texture_fifo[2];
   UINT32 vrom_texture_fifo_idx;
   UINT32 fifo_idx;              /* index into the texture FIFO */
   UINT32 pci_id;
   UINT32 dma_irq;               /* IRQ bit of the DMA device */
   UINT32 dma_src;
   UINT32 dma_dest;
   UINT32 dma_length;
   UINT32 dma_data;
   UINT32 dma_unknown_reg;
   UINT32 ping_pong;
   UINT32 ping_pong_copy;        /* taken during the vertical blank, to see if ping_pong has flipped during the frame */
   int    step;                  /* hardware stepping (0x10, 0x15, 0x20, 0x21) */

   /* Lines of sight, which come back from the renderer a frame after they were asked for.
    * The results are kept by the frame they are of, so that one that is run again from a
    * state sees the same. */
   UINT32 los[4];                /* what the CPU sees in this frame, */
   UINT32 los_next[4];           /* and what it will in the next */
   UINT32 los_wanted;            /* the frame that is asked for with the next one rendered */
   UINT32 los_asked;             /* the one the renderer has been asked for last */
   UINT32 frame;                 /* of the emulated machine, from 1 on */
   UINT32 shown_frame;           /* the one that is rendered */
   struct
   {
      UINT32 frame;              /* 0 for none */
      UINT32 values[4];
   } los_results[REAL3D_LOS_RESULTS];

   UINT8  dma_status;
   UINT8  dma_config;
   UINT8  command_port_written;  /* 1 byte in save states */
   bool   tilegen_draw_frame;
   bool   block_culling_ro;      /* really just disables rendering */
   bool   error;                 /* an error occurred this frame */
   bool   multi_threaded;        /* the renderer has its own thread */
} real3d_t;

/* @dma_irq_bit is the bit the DMA device has at the IRQ controller. False if
 * there is no memory. */
bool   real3d_init(real3d_t *gpu, const UINT8 *vrom, const bus_t *bus, irq_t *irq, unsigned dma_irq_bit,
         bool multi_threaded);
void   real3d_free(real3d_t *gpu);
void   real3d_reset(real3d_t *gpu);
void   real3d_set_stepping(real3d_t *gpu, int stepping);
void   real3d_attach_renderer(real3d_t *gpu, const real3d_renderer_t *renderer);

void   real3d_save_state(real3d_t *gpu, blockfile_t *file);
void   real3d_load_state(real3d_t *gpu, blockfile_t *file);

/* The frame as the main board sees it */
void   real3d_begin_vblank(real3d_t *gpu);
void   real3d_end_vblank(real3d_t *gpu);
void   real3d_flip_ping_pong_bit(real3d_t *gpu);
/* The tile generator's write that has a frame drawn */
void   real3d_tilegen_draw_frame(real3d_t *gpu, UINT32 flags);

/* Before a frame is run, and before the last one is rendered at the same time */
void   real3d_begin_run(real3d_t *gpu);
/* Brings what the renderer's thread reads up to date; gives the bytes copied */
UINT32 real3d_sync_snapshots(real3d_t *gpu);
/* The renderer's side */
void   real3d_begin_frame(real3d_t *gpu);
void   real3d_render_frame(real3d_t *gpu);

/* Registers and memory. Data is as the little endian host has it. */
void   real3d_flush(real3d_t *gpu);
UINT8  real3d_read_dma_register8(const real3d_t *gpu, unsigned reg);
UINT32 real3d_read_dma_register32(const real3d_t *gpu, unsigned reg);
void   real3d_write_dma_register8(real3d_t *gpu, unsigned reg, UINT8 data);
void   real3d_write_dma_register32(real3d_t *gpu, unsigned reg, UINT32 data);
void   real3d_write_configuration_register(real3d_t *gpu, unsigned reg, UINT32 data);
void   real3d_write_low_culling_ram(real3d_t *gpu, UINT32 addr, UINT32 data);
void   real3d_write_high_culling_ram(real3d_t *gpu, UINT32 addr, UINT32 data);
void   real3d_write_texture_fifo(real3d_t *gpu, UINT32 data);
void   real3d_write_texture_port(real3d_t *gpu, unsigned reg, UINT32 data);
void   real3d_write_polygon_ram(real3d_t *gpu, UINT32 addr, UINT32 data);
UINT32 real3d_read_register(real3d_t *gpu, unsigned reg);

/* For jtag_init() and pci_bus_attach(), with the real3d_t as their object */
void   real3d_write_jtag_modeword(void *object, enum jtag_asic device, UINT32 data);
UINT32 real3d_read_pci_config_space(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset);
void   real3d_write_pci_config_space(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset,
         UINT32 data);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_REAL3D_H */
