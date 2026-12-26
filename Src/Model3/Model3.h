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
 * Model3.h
 *
 * A complete Model 3 machine. There can only be one at a time, as there is only
 * one PowerPC.
 */

#ifndef INCLUDED_MODEL3_H
#define INCLUDED_MODEL3_H

#include <boolean.h>
#include <retro_common_api.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "CPU/PowerPC/ppc.h"
#include "Game.h"
#include "GameLoader.h"
#include "Graphics/Render2D.h"
#include "Inputs/Inputs.h"
#include "Model3/53C810.h"
#include "Model3/93C46.h"
#include "Model3/Crypto.h"
#include "Model3/DriveBoard/DriveBoard.h"
#include "Model3/DSB.h"
#include "Model3/IRQ.h"
#include "Model3/JTAG.h"
#include "Model3/MPC10x.h"
#include "Model3/PCI.h"
#include "Model3/RTC72421.h"
#include "Model3/Real3D.h"
#include "Model3/SoundBoard.h"
#include "Model3/TileGen.h"
#include "Network/net_board.h"
#include "OSD/Outputs.h"
#include "OSD/libretro/board_thread.h"
#include "Util/Config.h"

RETRO_BEGIN_DECLS

/* What the last frame took, in ticks of the CPU's performance counter. All 0 unless
 * the timing overlay is on. */
typedef struct frame_timings
{
   UINT64 ppc;
   UINT64 sync;       /* handing the frame to the renderers */
   UINT64 render;
   UINT64 sound;
   UINT64 frame;
} frame_timings_t;

typedef struct model3
{
   const config_t   *config;
   inputs_t         *inputs;
   outputs_t        *outputs;
   render2d_t       *render2d;
   super_aa_t       *super_aa;

   /* The memories, all in one allocation. What the PowerPC and the 68K see is in
    * little endian words. */
   UINT8            *memory;
   UINT8            *ram;           /* 8 MB, the PowerPC's */
   UINT8            *crom;          /* 8 MB, and 128 MB of banked ones */
   UINT8            *vrom;          /* 64 MB that only the Real3D sees */
   UINT8            *sound_rom;     /* 512 KB, the program of the 68K */
   UINT8            *sample_rom;    /* 16 MB */
   UINT8            *dsb_rom;       /* 128 KB, the program of the DSB */
   UINT8            *mpeg_rom;      /* 16 MB */
   UINT8            *backup_ram;    /* 128 KB, battery backed */
   UINT8            *security_ram;  /* 128 KB */
   UINT8            *drive_rom;     /* 64 KB, the program of the drive board */
   UINT8            *net_ram;       /* 64 KB */
   UINT8            *net_buffer;    /* 128 KB */
   UINT8            *crom_bank;     /* the banked CROM that is mapped in */

   /* The frame's audio, where the sound board writes it */
   INT16            *audio;
   unsigned          audio_frames;

   int               stepping;      /* 0x15 is 1.5 */
   int               adc_channel;
   unsigned          crom_bank_reg;
   unsigned          security_ptr;
   UINT8             input_bank;
   UINT8             serial_fifo1;
   UINT8             serial_fifo2;
   UINT8             gun_reg;
   UINT8             midi_control;  /* whether MIDI interrupts are wanted */
   UINT8             output_register[2]; /* the drive board's and the lamps' */

   PPC_FETCH_REGION  fetch_regions[3];
   bus_t             bus;
   irq_t             irq;
   mpc10x_t          pci_bridge;
   pci_bus_t         pci_bus;
   scsi_t            scsi;
   rtc_t             rtc;
   eeprom_t          eeprom;
   tilegen_t         tilegen;
   real3d_t          gpu;
   sound_board_t     sound_board;
   UINT64            frame_start;      /* of the video frame, in cycles of the PowerPC */
   UINT32            frame_cycles;
   UINT64            midi_sent;        /* when the last byte is through the link */
   UINT32            midi_byte_cycles;
   dsb_t            *dsb;           /* NULL without one */
   drive_board_t     drive_board;
   crypto_t          crypto;
   jtag_t            jtag;
   net_board_t       net_board;

   /* Which are only started if they are used */
   board_thread_t    main_thread;
   board_thread_t    sound_thread;
   board_thread_t    drive_thread;

   frame_timings_t   timings;
   game_t            game;

   bool              security_first_read;
   bool              run_net_board;      /* the network board is where the SCSI controller is */
   bool              gpus_ready;         /* there is a frame to render */
   bool              tiles_changed;      /* by a state: the tile layers shown are of before it */
   bool              multi_threaded;
   bool              gpu_multi_threaded; /* the PowerPC runs a frame while the last is rendered */
   bool              threads_started;
   bool              skip_render;        /* the frame the main board's thread runs is not shown */
   /* What is particular to some games */
   bool              fishing_upright;
   bool              fishing_deluxe;
   bool              guns_paired;        /* the axes of a gun are next to each other */
} model3_t;

/*
 * A machine without a game. The settings have to stay where they are, some are
 * read for every frame. NULL if there is no memory.
 */
model3_t *model3_create(const config_t *config);

/* Can be called at any stage, with NULL too */
void model3_free(model3_t *m);

/*
 * Allocates what the machine needs and gives it the ROMs of a game. Once. Logs why
 * if it fails.
 */
bool model3_load(model3_t *m, const game_t *game, rom_set_t *roms);

/* Before the first frame, and whenever the renderers are others */
void model3_attach_renderers(model3_t *m, render2d_t *render2d,
      const real3d_renderer_t *render3d, super_aa_t *super_aa);
/* Before they go away. No frame can be run until there are others. */
void model3_detach_renderers(model3_t *m);

void model3_reset(model3_t *m);

/*
 * Runs a frame, and renders one unless it is skipped: with a multi-threaded GPU the
 * one before. The audio is stereo.
 */
void model3_run_frame(model3_t *m, bool skip_render, INT16 *audio, unsigned audio_frames);

/* Renders the last frame again */
void model3_render_frame(model3_t *m);

/*
 * Waits for the threads of the boards to be done with the frames there were. Has to
 * be called before anything else but a frame is done with the machine from outside.
 * Does nothing with NULL.
 */
void model3_wait(model3_t *m);

void model3_save_state(model3_t *m, blockfile_t *file);
void model3_load_state(model3_t *m, blockfile_t *file);
void model3_save_nvram(model3_t *m, blockfile_t *file);
void model3_load_nvram(model3_t *m, blockfile_t *file);
void model3_clear_nvram(model3_t *m);

RETRO_END_DECLS

#endif  /* INCLUDED_MODEL3_H */
