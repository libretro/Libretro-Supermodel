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
 * Model1.h
 *
 * The Sega Model 1: a V60 with a TGP that calculates for it, a geometry engine and
 * tilemaps, and the sound board that the first Model 2 has too.
 *
 * How the hardware works is what MAME found out (Olivier Galibert), with the corrections of
 * Supermodel's port of it. Portions Copyright (c) Olivier Galibert, used under the BSD
 * 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * The program of the I/O board is not run. What it does for games, which is to tell about
 * the controls and to keep the settings, is done here.
 */

#ifndef INCLUDED_MODEL1_H
#define INCLUDED_MODEL1_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "CPU/MB86233/MB86233.h"
#include "Game.h"
#include "GameLoader.h"
#include "Graphics/Render2D.h"
#include "Inputs/Inputs.h"
#include "Model1Comm.h"
#include "Model1Geometry.h"
#include "Model2/Model1SoundBoard.h"
#include "Model2/Model2Layers.h"
#include "Model2/Model2Render.h"
#include "Model2/Model2Tilemap.h"
#include "Model2/UART.h"
#include "Model3/DSB.h"
#include "OSD/Outputs.h"
#include "Types.h"
#include "Util/Config.h"
#include "Util/FrameTimings.h"

#ifdef __cplusplus
extern "C" {
#endif

enum model1_cpu
{
   MODEL1_MAIN = 0,
   MODEL1_COPRO,
   MODEL1_NUM_CPUS
};

/* Between the two. One that writes to a full FIFO, which has 16 words, waits, but not before all that
 * the instruction writes is in it. */
#define MODEL1_FIFO_WORDS 16
#define MODEL1_FIFO_SIZE  1024        /* a power of 2 */
typedef struct model1_fifo
{
   UINT32 words[MODEL1_FIFO_SIZE];
   UINT32 first, count;
   UINT32 reader_waits, writer_waits;
} model1_fifo_t;

/* All that changes but for the memories and the chips. Times are in units of 12.5 ns. */
typedef struct model1_state
{
   INT64 time[MODEL1_NUM_CPUS];
   INT64 line_end;
   INT32 timer_left[2];               /* cycles of the V60 until each is over */
   UINT16 timer_period[2];            /* times 0x800 cycles. 0 for one that is off. */
   UINT16 timer_value[2];             /* what was read from it last */
   UINT16 timer_mode;
   UINT8 irq_requests;                /* by level */
   UINT8 irq_mask;                    /* a 1 has it off */
   UINT8 irq_taken;                   /* the level of the last */
   UINT8 io_board_boot;               /* frames until the I/O board is there */
   UINT8 bank;                        /* of the data ROM */
   UINT8 throttle;                    /* where the lever is, */
   UINT8 throttle_axis;               /* and the axis when it was moved without that */
   UINT8 throttle_follows;            /* it goes by the axis */
   UINT8 unused[2];

   model1_fifo_t fifos[2];            /* to and from the coprocessor */
   UINT32 halted[MODEL1_NUM_CPUS];
   UINT32 fifo_read, fifo_write;      /* the word that the V60 has half of */
   UINT16 copro_address;              /* of the V60 in the RAM of the coprocessor */
   UINT16 copro_word[2];
   UINT16 unused2;
   UINT32 copro_addresses[4];         /* and its own */
   UINT32 sincos, inverse, inverse_root;   /* what the tables are looked up with */
   UINT32 arctan[4];
   UINT32 data_bank;

   UINT32 frame;
   UINT32 line;
   UINT32 uart_time;
} model1_state_t;

typedef struct model1
{
   const config_t *config;
   inputs_t *inputs;
   outputs_t *outputs;
   render2d_t *render2d;              /* NULL if there is nothing to draw with */
   super_aa_t *super_aa;
   void *render3d;                    /* of Model2Render.h, NULL if the 3D is drawn without a GPU */

   /* The memories, all in one allocation. Words are in the order of the host. */
   UINT8 *memory;
   /* The ones that are part of the state come first */
   UINT16 *backup_ram;                /* 64 KB, battery backed */
   UINT16 *ram;                       /* 256 KB */
   UINT16 *lists[2];                  /* 64 KB each, the display lists */
   UINT16 *tile_ram;                  /* 64 KB */
   UINT16 *char_ram;                  /* 512 KB */
   UINT16 *palette_ram;               /* 16 KB */
   UINT16 *colour_tables;             /* 48 KB */
   UINT32 *copro_ram;                 /* 32 KB */
   UINT8 *io_ram;                     /* 2 KB, the I/O board has it too */
   /* The program of the V60 is as it is in the ROMs */
   UINT8 *program;                    /* 3 MB from 000000 */
   UINT8 *boot;                       /* 512 KB from F80000 */
   UINT8 *main_data;                  /* 8 MB, in banks of 1 MB */
   UINT32 *copro_program;             /* 8 KB */
   UINT32 *copro_tables;              /* 256 KB */
   UINT32 *copro_data;                /* 4 MB */
   UINT32 *polygon_rom;               /* 16 MB */
   UINT8 *sound_rom;                  /* 512 KB */
   UINT8 *sample_rom;                 /* 8 MB */
   UINT8 *default_nvram;              /* 64 KB */
   UINT8 *music_rom;                  /* of the MPEG board: 16 MB, and 128 KB of its program */

   mb86233_t copro;
   mb86233_ports_t copro_ports;
   bus_t bus, io_bus;                 /* the V60 has two */
   uart_t uart;
   model1_comm_t comm;
   model1_geometry_t *geometry;
   model2_tilemap_t tilemap;
   model1_sound_t *sound;             /* NULL if there is none */
   dsb_t *dsb;                        /* the MPEG board, or NULL */
   model1_sound_mixer_t *sound_mixer; /* if there is one */
   model1_state_t state;
   game_t game;

   UINT32 copro_data_mask;            /* its words, less 1 */
   int running;                       /* the CPU that does */
   int controls;                      /* how they are wired */
   bool has_nvram;                    /* the game comes with it */

   UINT32 palette[0x1000];            /* as the tilemaps show it */
   model2_tables_t tables;
   model2_layers_t layers;
   INT32 music[2 * MODEL1_SOUND_MAX_FRAMES];
   frame_timings_t timings;
} model1_t;

/* A machine without a game. The settings have to stay where they are. NULL if there
 * is no memory. */
model1_t *model1_create(const config_t *config);
/* At any stage, with NULL too */
void model1_free(model1_t *m);

/* Whether it can be a machine for the game */
bool model1_is_for(const game_t *game);

/* Gives it the ROMs of a game. Once. Logs why if it fails. There is one V60, so that there can
 * be only one machine that has them. */
bool model1_load(model1_t *m, const game_t *game, rom_set_t *roms);

void model1_reset(model1_t *m);

/* Before the first frame, and whenever they are others. NULL before they go away.
 * @render3d: of model2_render_create(), or NULL if that can't be. */
void model1_attach_renderers(model1_t *m, render2d_t *render2d, void *render3d, super_aa_t *super_aa);

/* The rate of the audio is @rate / @part, in Hz */
void model1_audio_rate(const model1_t *m, unsigned *rate, unsigned *part);
/* Runs a frame, and draws it unless it is skipped. The audio is stereo. */
void model1_run_frame(model1_t *m, bool skip_render, INT16 *audio, unsigned audio_frames);

/* Draws the last frame again */
void model1_render_frame(model1_t *m);

void model1_save_state(model1_t *m, blockfile_t *file);
void model1_load_state(model1_t *m, blockfile_t *file);
void model1_save_nvram(model1_t *m, blockfile_t *file);
void model1_load_nvram(model1_t *m, blockfile_t *file);
void model1_clear_nvram(model1_t *m);

/* The EEPROM of the I/O board, which some games have their settings in as well */
#define MODEL1_EEPROM_WORDS 64
void model1_get_eeprom(const model1_t *m, UINT16 *words);
void model1_set_eeprom(model1_t *m, const UINT16 *words);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL1_H */
