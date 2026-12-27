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
 * Model2.h
 *
 * A complete Sega Model 2 machine: the first one and the 2A, whose coprocessor
 * is a TGP, the 2B with a SHARC, and the 2C with a TGPx4.
 *
 * How the boards work is from MAME's model2 (R. Belmont, Olivier Galibert, ElSemi,
 * Angelo Salese), with the corrections of Supermodel's port of it. Portions
 * Copyright (c) R. Belmont, Olivier Galibert, ElSemi and Angelo Salese, used under
 * the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_MODEL2_H
#define INCLUDED_MODEL2_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "CPU/I960/I960.h"
#include "CPU/MB86233/MB86233.h"
#include "CPU/MB86235/MB86235.h"
#include "CPU/SHARC/SHARC.h"
#include "Game.h"
#include "GameLoader.h"
#include "Graphics/Render2D.h"
#include "Inputs/Inputs.h"
#include "Model2/Decompressor.h"
#include "Model2/Model2Comm.h"
#include "Model2/Model2Drive.h"
#include "Model2/Model2Render.h"
#include "Model2/Model1SoundBoard.h"
#include "Model2/Model2Tilemap.h"
#include "Model2/Model2Video.h"
#include "Model2/UART.h"
#include "Model3/93C46.h"
#include "Model3/Crypto.h"
#include "Model3/DSB.h"
#include "Model3/SoundBoard.h"
#include "OSD/Outputs.h"
#include "Util/Config.h"
#include "Util/FrameTimings.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MODEL2_FIFO_SIZE 4096         /* a power of 2 that what is written in a line always fits in */

enum model2_board
{
   MODEL2_ORIGINAL = 0,
   MODEL2_A,
   MODEL2_B,
   MODEL2_C
};

/* The CPUs */
enum model2_cpu
{
   MODEL2_MAIN = 0,
   MODEL2_COPRO,
   MODEL2_NUM_CPUS
};

/* Words between the two CPUs. The hardware has room for 8, on the 2B for 16: whoever
 * writes more waits, so there are only so many. */
typedef struct model2_fifo
{
   UINT32 first, count;
   UINT32 reader_waits, writer_waits;
   UINT32 words[MODEL2_FIFO_SIZE];
} model2_fifo_t;

/* What changes in the machine but for its memories and chips that have a file of
 * their own. Times are in units of 1.25 ns. */
typedef struct model2_state
{
   INT64 time[MODEL2_NUM_CPUS];
   INT64 line_end;
   INT64 timer_start[4];
   UINT32 timer_count[4];             /* they count down from it, at 25 MHz */
   UINT32 timer_value[4];             /* where one that does not run is */
   UINT32 timer_runs[4];
   UINT32 irq_requests, irq_enable;

   model2_fifo_t fifos[2];            /* to and from the coprocessor */
   UINT32 halted[MODEL2_NUM_CPUS];
   UINT32 copro_held;                 /* there is no program for it */
   UINT32 copro_control;
   UINT32 copro_count;                /* words of the program that have been written */
   UINT32 copro_bank;
   UINT32 sincos, inverse, inverse_root;   /* what the tables are looked up with */
   UINT32 arctan[4];

   UINT32 geo_control;
   UINT32 geo_write, geo_read;        /* addresses in the buffer RAM */
   UINT32 video_control;
   UINT32 render_mode;                /* 1: the i960 draws, 4: at 60 Hz */
   UINT32 frame, vblank_frame;
   UINT32 line;
   UINT32 uart_time;

   UINT8 waits[0x38];                 /* what the program has set for each area */
   UINT8 io_ports[7];                 /* of the I/O chip, as written */
   UINT8 io_config;                   /* which are inputs */
   UINT8 adc_channel;
   UINT8 serial_mux;
   UINT8 port_b_eeprom;
   UINT8 gear;
   UINT8 io_board_boot;               /* frames until the I/O board of the first Model 2 is there */
   UINT8 slider_commands;             /* that a motion board has got */
   UINT8 crypto_first;                /* the next word of the protection chip is not one */
   UINT8 protection;                  /* the state of others */
   UINT8 ski_command;                 /* what the board of the skis is asked for */
   UINT8 unused;
} model2_state_t;

/* Where the memories are that have to wait, as the program sets it */
enum model2_area
{
   MODEL2_AREA_PALETTE = 0,
   MODEL2_AREA_COMM,
   MODEL2_AREA_IO,
   MODEL2_AREA_SOUND,
   MODEL2_AREA_BACKUP,
   MODEL2_AREA_SECURITY,
   MODEL2_AREA_DATA_ROM,
   MODEL2_AREAS
};

/* The sound board of a deluxe cabinet that is there in addition to the other one, whose rate
 * the output has. Its ROMs are after this. */
#define MODEL2_SOUND_ROWS 3087        /* 44100 / 14 1/7, and MODEL1_SOUND_RATE's are 3125 of that */
typedef struct model2_second_sound
{
   resampler_t resampler;
   INT32 filter[MODEL2_SOUND_ROWS][RESAMPLER_TAPS];
   INT32 samples[2 * MODEL1_SOUND_MAX_FRAMES];
} model2_second_sound_t;

typedef struct model2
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
   UINT32 *ram;                       /* 256 KB */
   UINT32 *work_ram;                  /* 1 MB */
   UINT32 *buffer_ram;                /* 128 KB, the display list */
   UINT32 *copro_program;             /* 16 KB */
   UINT32 *texture_ram[2];            /* 2 MB each */
   UINT32 *security_ram;              /* 64 KB */
   UINT16 *frame_buffer[2];           /* 512 KB each, that the i960 draws to */
   UINT16 *tile_ram;                  /* 64 KB */
   UINT16 *char_ram;                  /* 512 KB */
   UINT16 *palette_ram;               /* 16 KB */
   UINT16 *colour_tables;             /* 48 KB */
   UINT8 *luma_ram;                   /* 32 KB */
   UINT8 *io_ram;                     /* 2 KB, the I/O board of the first Model 2 has it too */
   UINT32 *backup_ram;                /* 16 KB, battery backed */
   UINT32 *program;                   /* 2 MB */
   UINT32 *main_data;                 /* 32 MB */
   UINT32 *copro_tables;              /* 256 KB */
   UINT32 *copro_data;                /* 8 MB */
   UINT32 *polygon_rom;               /* 32 MB */
   UINT16 *texture_rom;               /* 16 MB */
   UINT8 *sound_rom;                  /* 512 KB */
   UINT8 *sample_rom;                 /* 16 MB */
   UINT8 *protection_rom;             /* 2 MB */
   UINT8 *music_rom;                  /* of the MPEG board: 16 MB, and 128 KB of its program */

   i960_t main_cpu;
   mb86233_t copro;
   mb86233_ports_t copro_ports;
   sharc_t *sharc;                    /* instead of it on the 2B, otherwise NULL */
   sharc_ports_t sharc_ports;
   mb86235_t *tgpx4;                  /* and on the 2C */
   mb86235_ports_t tgpx4_ports;
   bus_t bus;
   uart_t uart;
   model2_comm_t comm;
   eeprom_t eeprom;
   crypto_t crypto;
   decompressor_t decompressor;       /* of Dead or Alive */
   model2_video_t *video;
   model2_tilemap_t tilemap;
   sound_board_t sound_board;
   dsb_t *dsb;                        /* the MPEG board, or NULL */
   model1_sound_t *model1_sound;      /* NULL if there is none */
   model2_second_sound_t *second_sound;   /* if there is another board as well */
   model2_drive_t *drive;             /* the board behind the wheel, NULL without its ROM */
   model2_state_t state;
   game_t game;

   int area_waits[MODEL2_AREAS];      /* cycles */
   int running;                       /* the CPU that does */
   int board;                         /* enum model2_board */
   int controls;                      /* how they are wired */
   UINT32 fifo_words;                 /* that a FIFO has room for */
   int protection;
   bool has_sound;
   bool palette_changed;              /* all of it */
   bool slider;                       /* there is a motion board */
   bool skis;                         /* one with skis */
   bool seat;                         /* and that of Rail Chase 2 */
   bool colours_changed;              /* some of those of the 3D */

   /* What the controls are to the game. A pressed button is 0. */
   UINT8 buttons[3];
   UINT8 analog[8];
   UINT16 guns[4];                    /* y and x of each */
   UINT8 guns_off_screen;

   UINT8 gamma[256];
   UINT32 palette[0x1000];            /* as the tilemaps show it */
   UINT8 colour_changed[MODEL2_COLOURS];  /* those of the 3D */
   model2_tables_t tables;
   frame_timings_t timings;
   /* What the tilemaps have behind the 3D and in front of it. Without a GPU the first
    * becomes all of the picture. */
   tilegen_buffer_t layers[2];
   int first_changed[2], last_changed[2];         /* rows of the frame being run */
   UINT8 line_used[MODEL2_HEIGHT];    /* there is something in front */
} model2_t;

/* A machine without a game. The settings have to stay where they are. NULL if there
 * is no memory. */
model2_t *model2_create(const config_t *config);
/* At any stage, with NULL too */
void model2_free(model2_t *m);

/* Whether it can be a machine for the game */
bool model2_is_for(const game_t *game);

/* Gives it the ROMs of a game. Once. Logs why if it fails. */
bool model2_load(model2_t *m, const game_t *game, rom_set_t *roms);

void model2_reset(model2_t *m);
/* Before a reset, for one as if the machine had been turned off: games may take their settings
 * from the RAM if it still has them */
void model2_clear_ram(model2_t *m);

/* The 64 words of the EEPROM. The first Model 2 has it on its I/O board. */
void model2_get_eeprom(const model2_t *m, UINT16 *words);
void model2_set_eeprom(model2_t *m, const UINT16 *words);

/* Before the first frame, and whenever they are others. NULL before they go away.
 * @render3d: of model2_render_create(), or NULL if that can't be. */
void model2_attach_renderers(model2_t *m, render2d_t *render2d, void *render3d, super_aa_t *super_aa);

/* Runs a frame, and draws it unless it is skipped. The audio is stereo. */
/* The rate of the audio is @rate / @part, in Hz */
void model2_audio_rate(const model2_t *m, unsigned *rate, unsigned *part);
void model2_run_frame(model2_t *m, bool skip_render, INT16 *audio, unsigned audio_frames);

/* Draws the last frame again */
void model2_render_frame(model2_t *m);

void model2_save_state(model2_t *m, blockfile_t *file);
void model2_load_state(model2_t *m, blockfile_t *file);
void model2_save_nvram(model2_t *m, blockfile_t *file);
void model2_load_nvram(model2_t *m, blockfile_t *file);
void model2_clear_nvram(model2_t *m);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL2_H */
