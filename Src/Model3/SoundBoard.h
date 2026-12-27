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
 * Digital Sound Board if the game has one.
 *
 * It runs for a video frame at a time, which has a number of samples that the
 * caller knows, and has made exactly those afterwards. What the main board
 * sends comes with the time in the frame that it is sent at.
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
#define SOUND_BOARD_QUEUE      1024    /* bytes that are on their way */

/* What the output is mixed from, each with a gain for the left and the right channel */
enum
{
   SOUND_GAIN_FRONT = 0,        /* the first SCSP */
   SOUND_GAIN_REAR  = 2,        /* the second one */
   SOUND_GAIN_MUSIC = 4,
   SOUND_GAINS      = 6
};

typedef struct sound_board
{
   M68KCtx m68k;
   bus_t bus;
   scsp_t scsp[2];              /* the first one has the MIDI port and interrupts the 68K */
   dsb_t *dsb;                  /* NULL if there is none; it gets all MIDI commands, too */
   const UINT8 *sound_rom;      /* 68K program */
   const UINT8 *sample_rom;
   const UINT8 *sample_bank;    /* the high or the low 8 MB of the sample ROM */
   UINT8 *memory_pool;          /* all that follows; freed with free() */
   UINT8 *ram1;                 /* RAM of the SCSPs */
   UINT8 *ram2;
   INT32 *music;                /* a frame of the DSB's */
   INT32 gains[SOUND_GAINS];    /* of the mix, before the volume settings. 65536 is 1 */
   INT16 *output[2];            /* a frame of each SCSP */

   /* Within the frame, in samples. The 68K is ahead of the chips, which catch up with it
    * when it gets to one of them. */
   int slice_start;             /* where the 68K was given time to run last */
   int slice_end;
   int rendered;                /* the chips have been run up to here */
   int overrun;                 /* cycles the 68K has already run of the next sample */
   struct
   {
      int at;                   /* -1 for none */
      UINT16 data;
   } monitor[2];                /* the slot of each chip that is to be watched from then on */

   /* From the main board, in the order they were sent */
   struct
   {
      UINT32 time;              /* in the frame, of 65536. Later ones are in the next. */
      UINT8  data;
   } queue[SOUND_BOARD_QUEUE];
   int queued;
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
      float balance, float balance_left_right, float balance_front_rear);
void sound_board_reset(sound_board_t *board);

/* A byte from the main board that arrives at @time of 65536 of the next frame, or after it.
 * Not while the sound board is running. */
void sound_board_write_midi(sound_board_t *board, UINT8 data, UINT32 time);

/*
 * Runs the board for the time of @frames samples at 44.1 kHz, which is what a
 * video frame has of them, and writes as many stereo frames to @out, as
 * OSD/Audio.h has them. The
 * volumes are percents, 0 to 200.
 */
void sound_board_run_frame(sound_board_t *board, INT32 *out, unsigned frames,
      int sound_volume, int music_volume, bool flip_stereo);

/* The DSB is part of the state */
void sound_board_save_state(sound_board_t *board, blockfile_t *file);
void sound_board_load_state(sound_board_t *board, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_SOUNDBOARD_H */
