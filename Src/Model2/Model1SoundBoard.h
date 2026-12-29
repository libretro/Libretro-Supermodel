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
 * Model1SoundBoard.h
 *
 * The sound board of the Sega Model 1, which the first Model 2 has as well: a 68000, a
 * YM3438 for effects and two MultiPCMs with 4 MB of samples each. A serial link connects it
 * to the main board.
 *
 * How it works is from MAME's segam1audio. Portions Copyright (c) R. Belmont, used under the
 * BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_MODEL1SOUNDBOARD_H
#define INCLUDED_MODEL1SOUNDBOARD_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/68K/68K.h"
#include "CPU/Bus.h"
#include "Sound/MultiPCM.h"
#include "Sound/Resampler.h"
#include "Sound/YM3438.h"
#include "Types.h"
#include "UART.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The rate that the MultiPCMs have, and so the output: it needs no resampling but for the
 * YM3438. 312500 / 7 Hz. */
#define MODEL1_SOUND_RATE       312500
#define MODEL1_SOUND_RATE_PART  7

#define MODEL1_SOUND_MAX_FRAMES 1040  /* what 1024 at 44.1 kHz are, and some more */
#define MODEL1_SOUND_QUEUE      256   /* bytes that are on their way */
#define MODEL1_SOUND_SAMPLES    1536  /* of a chip for a frame, and some more */
#define MODEL1_SOUND_RAM        0x10000
#define MODEL1_SOUND_YM_ROWS    45    /* of the filter for the YM3438, whose rate is 56 / 45 of the output's */

/* What a chip has made and is not in the output yet */
typedef struct model1_sound_queue
{
   UINT64 first;                      /* the number of the first sample that is here */
   UINT64 count;
} model1_sound_queue_t;

typedef struct model1_sound_state
{
   UINT64 now;                        /* in ticks of 25 ns */
   UINT64 frames;                     /* of the output */
   UINT64 uart_clocks;
   struct
   {
      UINT64 time;                    /* of 65536 of the next frame. Once that runs, in ticks. */
      UINT64 data;
   } queue[MODEL1_SOUND_QUEUE];
   UINT32 queued;
   UINT8 banks[2];                    /* of the samples */
   UINT8 irq;
   UINT8 unused[5];
   model1_sound_queue_t ym;
   model1_sound_queue_t pcm[2];
} model1_sound_state_t;

typedef struct model1_sound
{
   M68KCtx m68k;
   bus_t bus;
   uart_t uart;
   ym3438_t ym;
   multipcm_t pcm[2];
   const UINT8 *rom;
   const UINT8 *samples[2];
   void *object;
   void (*transmit)(void *object, UINT8 data);
   bool running;                      /* the 68K is */
   UINT64 slice;                      /* when it was given time last */
   unsigned sent;                     /* bytes of the queue that are on the link */
   UINT64 frame_start, frame_end;     /* of the one that is being run */
   model1_sound_state_t state;
   INT32 ym_samples[2][MODEL1_SOUND_SAMPLES];
   INT32 pcm_samples[2][2][MODEL1_SOUND_SAMPLES];
   resampler_t resampler;             /* of the YM3438 */
   INT32 filter[MODEL1_SOUND_YM_ROWS][RESAMPLER_TAPS];
   UINT8 ram[MODEL1_SOUND_RAM];
} model1_sound_t;

/*
 * @rom: 256 KB, in the byte order of the host. @samples1, @samples2: 4 MB each. They are
 * read where they are. @transmit gets what is sent to the main board.
 */
void model1_sound_init(model1_sound_t *board, const UINT8 *rom, const UINT8 *samples1, const UINT8 *samples2,
      void *object, void (*transmit)(void *object, UINT8 data));
void model1_sound_reset(model1_sound_t *board);

/* A byte from the main board that is sent at @time of 65536 of the next frame */
void model1_sound_write(model1_sound_t *board, UINT8 data, UINT32 time);
/* When that is for one that @transmit gets */
UINT32 model1_sound_time(const model1_sound_t *board);

/* Runs for @frames samples at MODEL1_SOUND_RATE and writes as many stereo frames to @out,
 * or to @mix, as OSD/Audio.h has them before the output, for a mixer that comes after it. The
 * other one is NULL. @volume: percents, 0 to 200. */
void model1_sound_run_frame(model1_sound_t *board, INT16 *out, INT32 *mix, unsigned frames,
      int volume, bool flip_stereo);

void model1_sound_save_state(model1_sound_t *board, blockfile_t *file);
void model1_sound_load_state(model1_sound_t *board, blockfile_t *file);

/* For a machine with another sound board, whose rate of 44.1 kHz the output has */
#define MODEL1_SOUND_MIXER_ROWS 3087  /* 44100 / 14 1/7, and MODEL1_SOUND_RATE's are 3125 of that */
typedef struct model1_sound_mixer
{
   resampler_t resampler;
   INT32 filter[MODEL1_SOUND_MIXER_ROWS][RESAMPLER_TAPS];
   INT32 samples[2 * MODEL1_SOUND_MAX_FRAMES];
} model1_sound_mixer_t;

void model1_sound_mixer_init(model1_sound_mixer_t *mixer);
void model1_sound_mixer_reset(model1_sound_mixer_t *mixer);
/* Runs the board for @frames samples of the output and adds it to what is there: @other, which is as
 * OSD/Audio.h has it before the output, or @out itself if that is NULL */
void model1_sound_mixer_run_frame(model1_sound_mixer_t *mixer, model1_sound_t *board, const INT32 *other, INT16 *out,
      unsigned frames, int volume, bool flip_stereo);
/* @name: the block's. There may be none in a state. */
void model1_sound_mixer_save_state(const model1_sound_mixer_t *mixer, blockfile_t *file, const char *name);
void model1_sound_mixer_load_state(model1_sound_mixer_t *mixer, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL1SOUNDBOARD_H */
