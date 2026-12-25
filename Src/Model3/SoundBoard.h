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
 * SoundBoard.h
 *
 * Model 3 sound board: a 68K, two SCSPs with 1 MB of RAM each, and the
 * Digital Sound Board if the game has one. There is one sound board: the
 * SCSPs are not objects.
 */

#ifndef INCLUDED_SOUNDBOARD_H
#define INCLUDED_SOUNDBOARD_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"
#include "CPU/Bus.h"
#include "CPU/68K/68K.h"
#include "Model3/DSB.h"
#include "Sound/SCSP.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The most samples a video frame can have */
#define SOUND_BOARD_MAX_FRAMES 1024

typedef struct sound_board
{
   M68KCtx m68k;
   bus_t bus;
   dsb_t *dsb;                  /* NULL if there is none; it gets all MIDI commands, too */
   const UINT8 *sound_rom;      /* 68K program */
   const UINT8 *sample_rom;
   const UINT8 *sample_bank;    /* the high or the low 8 MB of the sample ROM */
   UINT8 *memory_pool;          /* all that follows; freed with free() */
   UINT8 *ram1;                 /* RAM of the SCSPs */
   UINT8 *ram2;
   float *music;                /* a frame of the DSB's */
   float gains[SCSP_GAINS];     /* of the mix, before the volume settings */
   UINT8 ctrl_reg;              /* ROM banking */
   bool flip_game;              /* the game has its left and right channels swapped */
} sound_board_t;

/*
 * The ROMs are in the byte order of the host. The balances go from -100 to
 * 100: @balance between the rear and the front SCSP, the others between the
 * channels of the output, whose left and right are the mean of the front and
 * rear ones. Fails if there is no memory.
 */
bool sound_board_init(sound_board_t *board, const UINT8 *sound_rom, const UINT8 *sample_rom,
      float balance, float balance_left_right, float balance_front_rear, bool legacy_dsp);
void sound_board_reset(sound_board_t *board);

/* A byte from the main board, whose thread is the only one to call this */
void sound_board_write_midi(sound_board_t *board, UINT8 data);

/*
 * Runs the board for the time of @frames samples at 44.1 kHz, which is what a
 * video frame has of them, and writes as many stereo frames to @out. The
 * volumes are percents, 0 to 200.
 */
void sound_board_run_frame(sound_board_t *board, INT16 *out, unsigned frames,
      int sound_volume, int music_volume, bool flip_stereo);

/* The DSB is part of the state */
void sound_board_save_state(sound_board_t *board, blockfile_t *file);
void sound_board_load_state(sound_board_t *board, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_SOUNDBOARD_H */
