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
 * System32.h
 *
 * The Sega System 32: a V60, a Z80 with two YM3438 and an RF5C68, and video chips that zoom tilemaps and sprites. The
 * System Multi 32 has a V70, one YM3438 and a MultiPCM, and two screens. Two boards of the former are linked for
 * F1 Exhaust Note and Air Rescue.
 *
 * How the hardware works is what MAME found out (Aaron Giles and others), with the corrections of Supermodel's port of it.
 * Portions Copyright (c) the authors of those parts of MAME, used under the BSD 3-Clause License: see
 * Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_SYSTEM32_H
#define INCLUDED_SYSTEM32_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "CPU/V25/V25.h"
#include "CPU/V60/V60.h"
#include "CPU/Z80/Z80.h"
#include "Game.h"
#include "GameLoader.h"
#include "Inputs/Inputs.h"
#include "Model3/93C46.h"
#include "OSD/Outputs.h"
#include "OSD/libretro/board_bands.h"
#include "Sound/MultiPCM.h"
#include "Sound/RF5C68.h"
#include "Sound/Resampler.h"
#include "Sound/YM3438.h"
#include "System32Comm.h"
#include "System32Video.h"
#include "Types.h"
#include "Util/Config.h"
#include "Util/FrameTimings.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYSTEM32_FRAME_RATE   60000000   /* frames a second, in millionths */

/* Samples of a chip that there is room for: more than are made in two frames */
#define SYSTEM32_SOUND_FRAMES 2048
/* and that can be left when a frame is over */
#define SYSTEM32_SOUND_LEFT   16

/* A 315-5296: eight ports, each of which is read or written */
typedef struct system32_io
{
   UINT8 latches[8];
   UINT8 writes;                         /* a bit for each port */
   UINT8 control;
} system32_io_t;

/* A uPD4701: how far a ball has turned, and had when it was reset */
typedef struct system32_ball
{
   INT16 x, y;
   INT16 from_x, from_y;
} system32_ball_t;

/* All that changes of a board but for the memories and the chips */
typedef struct system32_state
{
   INT64 timers[2];                      /* clocks of the V60 until they are over, -1 if they are off */
   UINT64 clocks;                        /* of the V60 since power on, */
   UINT64 sound_time;                    /* and of the Z80, while it is held as well */
   UINT64 ym_frames, pcm_frames;         /* samples made since then */
   INT64 main_credit;                    /* parts of clocks that are left, see take_clocks(). One instruction can be long. */
   INT64 sound_credit;
   INT64 v25_credit;
   UINT32 random;
   UINT32 frame;
   UINT32 ym_count, pcm_count;           /* samples that wait to be heard */
   UINT32 bank;                          /* of the sound program, 8 KB */
   INT32 ball_axis[2][2];                /* where the axes of each player were */
   system32_io_t io[2];                  /* the second one of a Multi 32 */
   system32_ball_t balls[3];
   UINT16 dsp[4];                        /* of Air Rescue, which only has two commands */
   UINT8 interrupts[8];                  /* vectors, 6 what is masked, 7 what is requested */
   UINT8 timer_counts[4];
   UINT8 sound_routes[4];                /* which interrupt each level has, and what is masked */
   UINT8 sound_requests;
   UINT8 sound_vector;
   UINT8 sound_held;                     /* the Z80, in reset */
   UINT8 sound_port;                     /* what was written to it is read again */
   UINT8 ym_interrupts;
   UINT8 pcm_bank;                       /* of a MultiPCM */
   UINT8 display_on[2];
   UINT8 tile_bank;
   UINT8 analog_shift;
   UINT8 analog_bank;
   UINT8 bus_codes[16];                  /* for each megabyte, how long its accesses take */
   UINT8 ppi_control, ppi[3];            /* an 8255 */
   UINT8 high_gear;
   UINT8 balls_known;
   UINT8 unused[3];
} system32_state_t;

struct system32;

typedef struct system32_board
{
   struct system32 *machine;
   int number;                           /* 0, or 1 for the second one */
   system32_state_t state;

   /* The memories, all in one allocation. All of them are part of the state. */
   UINT8 *memory;
   size_t memory_size;
   UINT8 *work_ram;                      /* 64 KB, 128 KB for a Multi 32 */
   UINT16 *video_ram, *sprite_ram;       /* 128 KB each, in words of the host */
   UINT16 *palette[2];                   /* 32 KB each */
   UINT16 *mixer[2];
   UINT8 *shared_ram;                    /* 8 KB that the Z80 has too */
   UINT8 *dual_ram;                      /* 2 KB that the V25 has too */

   bus_t bus, sound_bus, protection_bus;
   z80_t z80;
   z80_wait_t z80_wait;
   v25_t v25;
   ym3438_t ym[2];
   rf5c68_t rf5c68;                      /* this, */
   multipcm_t multipcm;                  /* or this one for a Multi 32 */
   eeprom_t eeprom;
   eeprom_times_t eeprom_times;
   system32_video_t video;
   system32_comm_t comm;

   resampler_t resampler;                /* to the rate of the YM3438 */
   INT32 ym_samples[2][2][SYSTEM32_SOUND_FRAMES];
   INT32 pcm_samples[2][SYSTEM32_SOUND_FRAMES];

   bool at_port;                         /* the Z80 reads or writes one */

   /* The controls, 0 for what is pressed */
   UINT8 ports[2][8];
   UINT8 more_ports[3];                  /* at the 8255 */
   UINT8 analog[8];
} system32_board_t;

typedef struct system32
{
   const config_t *config;
   inputs_t *inputs;
   outputs_t *outputs;

   game_t game;
   int kind;                             /* which one, or 0 for one that is not different from the others */
   bool multi32;
   bool has_v25;
   bool has_ppi;                         /* an 8255 for more controls */
   bool has_us_coins;                    /* whose switches are there */
   system32_board_t *boards[2];          /* the second one is NULL if there is none */
   int in_v60;                           /* the board whose V60 is in V60.c. The other one's is there: */
   void *other_v60;
   int line;

   /* The ROMs, and what is made for the resamplers, in one allocation too */
   UINT8 *roms;
   UINT8 *program;                       /* 2 MB */
   UINT8 *sound_program;
   UINT32 sound_size;                    /* a power of 2 */
   UINT8 *tiles;                         /* see System32Video.h */
   UINT32 tile_mask;
   UINT32 *sprites;
   UINT32 sprite_banks;
   UINT8 opcodes[256];                   /* of the V25 */
   UINT8 *protection;                    /* 64 KB for the V25 */
   UINT8 *samples;                       /* 4 MB, and how many of it */
   UINT32 sample_size;
   INT32 (*filter)[RESAMPLER_TAPS];
   UINT16 default_eeprom[64];
   bool has_default_eeprom;
   UINT16 link_ram[0x800];               /* that both boards have */

   INT64 sums[2 * SYSTEM32_SOUND_FRAMES];/* the sound of a frame */

   UINT32 *picture;                      /* NULL if the frame is not seen */
   size_t pitch;
   unsigned width;                       /* of a screen: 320 or 416, as it was when the last frame was over */
   int scale;                            /* how many times as large it is drawn, */
   board_bands_t bands;                  /* which others help with */

   frame_timings_t timings;
} system32_t;

/* Whether the game is for this hardware */
bool system32_is_for(const game_t *game);

/* @config has to stay there. Without memory it is NULL. */
system32_t *system32_create(const config_t *config, const game_t *game);
/* With NULL too */
void system32_free(system32_t *m);
bool system32_load(system32_t *m, rom_set_t *roms);
void system32_reset(system32_t *m);

/* Screens that are next to each other. Known from the start on. */
unsigned system32_screens(const system32_t *m);

/* How many times as large the picture is drawn in both directions, from 1 to SYSTEM32_MAX_SCALE, before or while the game
 * runs. Without memory for it it is 1. */
void system32_set_scale(system32_t *m, int scale);

/* The audio is that of the YM3438, and its rate @rate / @part */
void system32_audio_rate(const system32_t *m, unsigned frame_rate, unsigned *rate, unsigned *part);
void system32_run_frame(system32_t *m, INT16 *audio, unsigned audio_frames);
/* Where the next frames are drawn to: pixels of 0xXXRRGGBB, rows of @pitch bytes, all screens and as large as the scale
 * has them */
void system32_set_picture(system32_t *m, void *pixels, size_t pitch);
/* Whether it is in memory that is slow to read, such as that of a GPU. Then it is only written. */
void system32_set_slow_picture(system32_t *m, bool is_slow);

void system32_save_state(system32_t *m, blockfile_t *file);
void system32_load_state(system32_t *m, blockfile_t *file);
void system32_save_nvram(system32_t *m, blockfile_t *file);
void system32_load_nvram(system32_t *m, blockfile_t *file);
void system32_clear_nvram(system32_t *m);
/* As after it was switched off: some games keep their settings there, too */
void system32_clear_ram(system32_t *m);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_SYSTEM32_H */
