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

#ifdef __cplusplus
extern "C" {
#endif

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
   float *audio_fl;             /* a frame of the front and rear channels */
   float *audio_fr;
   float *audio_rl;
   float *audio_rr;
   UINT8 ctrl_reg;              /* ROM banking */
} sound_board_t;

/*
 * The ROMs are in the byte order of the host. @balance: of the SCSPs, -100
 * (rear only) to 100 (front only). Fails if there is no memory.
 */
bool sound_board_init(sound_board_t *board, const UINT8 *sound_rom, const UINT8 *sample_rom,
      float balance, bool legacy_dsp);
void sound_board_reset(sound_board_t *board);

/* A byte from the main board, whose thread is the only one to call this */
void sound_board_write_midi(sound_board_t *board, UINT8 data);

/*
 * Runs the board for a frame and outputs its audio. The volumes are percents,
 * 0 to 200. Returns whether the audio output has all it can take.
 */
bool sound_board_run_frame(sound_board_t *board, int sound_volume, int music_volume, bool flip_stereo);

/* The DSB is part of the state */
void sound_board_save_state(sound_board_t *board, blockfile_t *file);
void sound_board_load_state(sound_board_t *board, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_SOUNDBOARD_H */
