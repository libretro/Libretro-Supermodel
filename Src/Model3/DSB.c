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
 * DSB.c
 *
 * Sega Digital Sound Board (MPEG audio), types 1 and 2. Based on code donated
 * by R. Belmont.
 *
 * The music is assumed to be sampled at 32 kHz, as that of all known games is.
 *
 * Resampling
 * ----------
 * The music is brought to 44.1 kHz by linear interpolation between the last
 * two samples that were taken from the decoder. The position between them is
 * counted in units of 1/44100 of an input sample: each output sample adds the
 * stream's own rate to it, and every 44100 of it take the next input sample.
 * So streams of any rate play at their speed, and exactly.
 */

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "DSB.h"
#include "CPU/Bus.h"
#include "CPU/68K/68K.h"
#include "CPU/Z80/Z80.h"
#include "OSD/Logger.h"
#include "Sound/MPEG/MpegAudio.h"

#define FIFO_STACK_SIZE      0x100
#define FIFO_STACK_SIZE_MASK (FIFO_STACK_SIZE - 1)

#define MIN(a, b)            ((a) < (b) ? (a) : (b))

#define QUEUE_SIZE           1024    /* bytes that are on their way */

#define OUTPUT_RATE          44100
#define MPEG_RATE            32000   /* before a stream says otherwise */

#define DSB1_CLOCK            4000000
#define DSB2_CLOCK            11000000
#define DSB2_TIMER_PERIOD    (DSB2_CLOCK/1000)  /* 1 kHz timer */
#define MAX_SLICE            500     /* cycles with commands that wait for the CPU */

/* The resampler makes a sample of this many of the music's, half of them before it */
#define TAPS                 32
/* The most different places between two samples, which is at 32 and 16 kHz */
#define MAX_PHASES           441

/* Interrupts of the 68K. That of level 2 is taken to be from a timer at 1 kHz (a discovery of
 * Matthew Daniels'): music fades and timing depend on it. It is likely to be configurable. */
#define DSB2_IRQ_COMMAND     1
#define DSB2_IRQ_TIMER       2

/* Stereo mode of type 2. The values are those of the save state. */
#define DSB2_STEREO          0   /* both channels */
#define DSB2_MONO_LEFT       1   /* mono, using left stream as source data */
#define DSB2_MONO_RIGHT      2   /* mono, using right stream as source data */

/* MPEG state machine of type 2 */
enum
{
   ST_IDLE = 0,
   ST_GOT14,   /* start/loop addr */
   ST_14_0,
   ST_14_1,
   ST_GOT24,   /* end addr */
   ST_24_0,
   ST_24_1,
   ST_GOT74,
   ST_GOTA0,
   ST_GOTA1,
   ST_GOTA3,
   ST_GOTA4,
   ST_GOTA5,
   ST_GOTA7,
   ST_GOTB0,
   ST_GOTB1,
   ST_GOTB2,
   ST_GOTB4,
   ST_GOTB5,
   ST_GOTB6
};

struct dsb
{
   mpeg_audio_t mpeg;
   union
   {
      z80_t z80;                /* type 1 */
      M68KCtx m68k;             /* type 2 */
   } cpu;
   bus_t bus;
   const UINT8 *prog_rom;
   const UINT8 *mpeg_rom;

   enum dsb_type type;

   /* Resampler: the last samples of each channel, twice, where the oldest is, and where the
    * output is between the two in the middle (in 1/44100) */
   float history[2][2 * TAPS];
   int newest;
   UINT32 phase;
   int filter_rate;             /* of the music that @filter is for */
   UINT32 filter_step;          /* of the phase from one of its rows to the next */
   float filter[MAX_PHASES][TAPS];

   /* From the main board, in the order they were sent */
   struct
   {
      UINT32 time;              /* in the frame, of 65536. Later ones are in the next. */
      UINT8  data;
   } queue[QUEUE_SIZE];
   int queued;

   /* Commands that have arrived */
   UINT8 fifo[FIFO_STACK_SIZE];
   int fifo_idx_w;
   int fifo_idx_r;

   /* The frame that is running */
   float *music;
   int rendered;                /* samples of it that are there */
   int frames;
   float level;                 /* of the music volume setting */
   int slice_start;             /* the cycle that the CPU was given time at last */
   int overrun;                 /* cycles that it has run of the next frame */

   /* MPEG playback registers */
   int mpeg_start;
   int mpeg_end;
   int mpeg_state;
   int loop_start;              /* type 1 */
   int loop_end;
   int playing;                 /* type 2 */
   int cmd_latch;

   /* Settings of the stream that is playing, which may not match the registers */
   UINT32 using_loop_start;
   UINT32 using_loop_end;
   UINT32 using_mpeg_start;
   UINT32 using_mpeg_end;

   UINT32 start_latch;          /* type 1: MPEG start and end address latches */
   UINT32 end_latch;

   /* Type 2: the cycle of the next timer interrupt, and the interrupts that the 68K has not
    * taken yet, a bit for each level */
   int next_timer;
   unsigned interrupts;

   UINT8 ram[0x20000];          /* 32 KB of type 1, 128 KB of type 2 */
   UINT8 status;                /* type 1 */
   UINT8 volume[2];             /* type 1: one, 0x00-0x7F; type 2: left and right, 0x00-0xFF */
   UINT8 stereo;
   bool emulate;
};


/******************************************************************************
 Resampler
******************************************************************************/

/*
 * The filter for music of a rate: what a sample between two others is with all that is below
 * half of the lower rate. A row for each place in between that there is, normalized.
 */
static void make_filter(dsb_t *dsb, int rate)
{
   const double pi     = 3.14159265358979323846;
   const double cutoff = rate > OUTPUT_RATE ? (double)OUTPUT_RATE / rate : 1.0;
   int step            = OUTPUT_RATE;
   int rest            = rate;
   int row, i;

   while (rest)
   {
      const int next = step % rest;
      step = rest;
      rest = next;
   }
   dsb->filter_rate = rate;
   dsb->filter_step = (UINT32)step;
   dsb->phase      -= dsb->phase % dsb->filter_step;
   for (row = 0; row < OUTPUT_RATE / step && row < MAX_PHASES; row++)
   {
      const double at = (double)row * step / OUTPUT_RATE + (TAPS / 2 - 1);
      double sum      = 0.0;
      double values[TAPS];

      for (i = 0; i < TAPS; i++)
      {
         const double x      = (i - at) * pi;
         const double angle  = x / (TAPS / 2);
         /* Blackman's window, 0 at the ends */
         const double window = 0.42 + 0.5 * cos(angle) + 0.08 * cos(2.0 * angle);

         values[i] = fabs(x) < 1e-9 ? 1.0 : (fabs(i - at) >= TAPS / 2 ? 0.0 : sin(x * cutoff) / (x * cutoff) * window);
         sum      += values[i];
      }
      for (i = 0; i < TAPS; i++)
         dsb->filter[row][i] = (float)(values[i] / sum);
   }
}

static void next_sample(dsb_t *dsb)
{
   mpeg_audio_t *mpeg = &dsb->mpeg;
   float left         = 0.0f;
   float right        = 0.0f;

   /* Straight from the decoder's frame, which is refilled when it has been played */
   if (!mpeg->stopped && (mpeg->pcm_pos < mpeg->num_samples * mpeg->info.channels || mpeg_audio_next_frame(mpeg)))
   {
      left           = mpeg->pcm[mpeg->pcm_pos];
      right          = mpeg->pcm[mpeg->pcm_pos + mpeg->info.channels - 1];
      mpeg->pcm_pos += mpeg->info.channels;
   }
   dsb->history[0][dsb->newest] = dsb->history[0][dsb->newest + TAPS] = left;
   dsb->history[1][dsb->newest] = dsb->history[1][dsb->newest + TAPS] = right;
   dsb->newest                  = (dsb->newest + 1) % TAPS;
}

/*
 * Writes @count stereo frames of music. @left and @right say which channel of
 * the stream goes to which side, and the volumes are factors.
 */
static void resample(dsb_t *dsb, float *out, int count,
      int left, int right, float volumeL, float volumeR)
{
   const mpeg_audio_t *mpeg = &dsb->mpeg;
   int i, k;

   for (i = 0; i < count; i++)
   {
      const int rate = (mpeg->num_samples > 0 && mpeg->info.hz > 0) ? mpeg->info.hz : MPEG_RATE;
      const float *filter, *l, *r;
      float sumL = 0.0f, sumR = 0.0f;

      if (rate != dsb->filter_rate)
         make_filter(dsb, rate);
      filter = dsb->filter[dsb->phase / dsb->filter_step];
      l      = dsb->history[left] + dsb->newest;
      r      = dsb->history[right] + dsb->newest;
      for (k = 0; k < TAPS; k++)
      {
         sumL += l[k] * filter[k];
         sumR += r[k] * filter[k];
      }
      *out++ = sumL * volumeL;
      *out++ = sumR * volumeR;

      dsb->phase += (UINT32)rate;
      while (dsb->phase >= OUTPUT_RATE)
      {
         dsb->phase -= OUTPUT_RATE;
         next_sample(dsb);
      }
   }
}

/* The music of the frame up to sample @to, as the CPU has set it up */
static void render(dsb_t *dsb, int to)
{
   const int count = MIN(to, dsb->frames) - dsb->rendered;
   float *out      = dsb->music + 2 * dsb->rendered;

   if (count <= 0)
      return;
   dsb->rendered += count;
   if (dsb->type == DSB_TYPE_1)
   {
      const float volume = dsb->level * (float)dsb->volume[0] * (1.0f / 127.0f);
      resample(dsb, out, count, 0, 1, volume, volume);
   }
   else
   {
      const int left     = dsb->stereo == DSB2_MONO_RIGHT ? 1 : 0;
      const int right    = dsb->stereo == DSB2_MONO_LEFT ? 0 : 1;
      const float volume = dsb->level * (1.0f / 255.0f);
      resample(dsb, out, count, left, right,
            volume * (float)dsb->volume[left], volume * (float)dsb->volume[right]);
   }
}

/* The CPU, @ran cycles into its slice, accesses what plays the music */
static void catch_up(dsb_t *dsb, int ran)
{
   const int clock = dsb->type == DSB_TYPE_1 ? DSB1_CLOCK : DSB2_CLOCK;
   render(dsb, (int)((INT64)(dsb->slice_start + ran) * OUTPUT_RATE / clock));
}


/******************************************************************************
 Digital Sound Board Type 1: Z80 CPU
******************************************************************************/

static UINT8 dsb1_read8(void *object, UINT32 addr)
{
   dsb_t *dsb = (dsb_t *)object;

   /* ROM: 0x0000-0x7FFF */
   if (addr < 0x8000)
      return dsb->prog_rom[addr];

   /* RAM: 0x8000-0xFFFF */
   return dsb->ram[addr&0x7FFF];
}

static void dsb1_write8(void *object, UINT32 addr, UINT8 data)
{
   dsb_t *dsb = (dsb_t *)object;

   if (addr >= 0x8000)
      dsb->ram[addr&0x7FFF] = data;
}

static void dsb1_io_write8(void *object, UINT32 addr, UINT8 data)
{
   dsb_t *dsb = (dsb_t *)object;

   catch_up(dsb, dsb->cpu.z80.ran);
   switch ((addr&0xFF))
   {
   case 0xE0:  /* MPEG trigger */
      dsb->mpeg_state = data;

      if (data == 0)  /* stop */
      {
         dsb->mpeg.stopped = true;
         return;
      }

      if (data == 1 || data == 2)  /* play; with 2 the Z80 sets up a loop later */
      {
         /* The settings of the MPEG currently playing */
         dsb->using_loop_start = 0;
         dsb->using_loop_end   = 0;
         dsb->using_mpeg_start = dsb->mpeg_start;
         dsb->using_mpeg_end   = dsb->mpeg_end;

         mpeg_audio_set_memory(&dsb->mpeg, dsb->mpeg_rom, dsb->mpeg_start, dsb->mpeg_end - dsb->mpeg_start, false);
         return;
      }
      break;

   case 0xE2:  /* MPEG start, high byte */
      dsb->start_latch &= 0x00FFFF;
      dsb->start_latch |= ((UINT32)data) << 16;
      break;

   case 0xE3:  /* MPEG start, middle byte */
      dsb->start_latch &= 0xFF00FF;
      dsb->start_latch |= ((UINT32)data) << 8;
      break;

   case 0xE4:  /* MPEG start, low byte */
      dsb->start_latch &= 0xFFFF00;
      dsb->start_latch |= data;

      if (dsb->mpeg_state == 0)
         dsb->mpeg_start = dsb->start_latch;
      else
      {
         dsb->loop_start = dsb->start_latch;
         dsb->using_loop_start = dsb->loop_start;
         /* A loop end of zero means "keep the previous end marker" */
         if (dsb->loop_end == 0)
            dsb->using_loop_end = dsb->mpeg_end-dsb->loop_start;
         else
            dsb->using_loop_end = dsb->loop_end-dsb->loop_start;
         mpeg_audio_update_memory(&dsb->mpeg, dsb->mpeg_rom, dsb->using_loop_start, dsb->using_loop_end, true);
      }
      break;

   case 0xE5:  /* MPEG end, high byte */
      dsb->end_latch &= 0x00FFFF;
      dsb->end_latch |= ((UINT32)data) << 16;
      break;

   case 0xE6:  /* MPEG end, middle byte */
      dsb->end_latch &= 0xFF00FF;
      dsb->end_latch |= ((UINT32)data) << 8;
      break;

   case 0xE7:  /* MPEG end, low byte */
      dsb->end_latch &= 0xFFFF00;
      dsb->end_latch |= data;

      if (dsb->mpeg_state == 0)
         dsb->mpeg_end = dsb->end_latch;
      else
      {
         dsb->loop_end         = dsb->end_latch;
         dsb->using_loop_start = dsb->loop_start;
         dsb->using_loop_end   = dsb->loop_end-dsb->loop_start;
         mpeg_audio_update_memory(&dsb->mpeg, dsb->mpeg_rom, dsb->using_loop_start, dsb->using_loop_end, true);
      }
      break;

   case 0xE8:  /* MPEG volume */
      dsb->volume[0] = 0x7F-data;
      break;

   case 0xE9:  /* MPEG stereo */
      dsb->stereo = data;
      break;
   }
}

static UINT8 dsb1_io_read8(void *object, UINT32 addr)
{
   dsb_t *dsb = (dsb_t *)object;
   int progress;
   UINT8 d;

   if (addr >= 0xE2 && addr <= 0xE4)
      catch_up(dsb, dsb->cpu.z80.ran);

   switch ((addr&0xFF))
   {
   case 0xE2:  /* MPEG position, high byte */
      progress = dsb->mpeg.pos + dsb->mpeg_start;  /* byte address currently playing */
      return (progress>>16)&0xFF;

   case 0xE3:  /* MPEG position, middle byte */
      progress = dsb->mpeg.pos + dsb->mpeg_start;
      return (progress>>8)&0xFF;

   case 0xE4:  /* MPEG position, low byte */
      progress = dsb->mpeg.pos + dsb->mpeg_start;
      return progress&0xFF;

   case 0xF0:  /* Latch */
      d = dsb->fifo[dsb->fifo_idx_r];     /* next command byte */
      if (dsb->fifo_idx_r != dsb->fifo_idx_w)   /* if these are equal, nothing has been written yet (don't advance) */
      {
         dsb->fifo_idx_r++;
         dsb->fifo_idx_r &= FIFO_STACK_SIZE_MASK;
      }

      if (dsb->fifo_idx_r == dsb->fifo_idx_w)   /* FIFO empty? */
         dsb->status &= ~2;          /* yes, indicate no commands left */
      else
         dsb->status |= 2;

      z80_set_int(&dsb->cpu.z80, dsb->fifo_idx_r != dsb->fifo_idx_w);
      return d;

   case 0xF1:  /* Status */
      /*
       * Bit 0: Must be 1 for most games.
       * Bit 1: Command pending (some programs poll this instead of taking the IRQ)
       * Bits 3 to 5 have to be 0, or programs loop endlessly.
       */
      return dsb->status;
   }

   return 0;
}

static int dsb1_irq_callback(z80_t *z80)
{
   (void)z80;
   return 0x38;
}

/* A command byte is there */
static void dsb1_receive(dsb_t *dsb, UINT8 data)
{
   dsb->fifo[dsb->fifo_idx_w] = data;
   dsb->fifo_idx_w            = (dsb->fifo_idx_w + 1) & FIFO_STACK_SIZE_MASK;
   dsb->status               |= 2;
   z80_set_int(&dsb->cpu.z80, true);
}

static void dsb1_save_state(dsb_t *dsb, blockfile_t *StateFile)
{
   UINT32 playOffset, endOffset;
   UINT8  isPlaying;
   UINT8  cmdLatch;

   blockfile_new_block(StateFile, "DSB1", "Src/Model3/DSB.cpp");

   /* MPEG playback state */
   isPlaying  = (UINT8)(dsb->mpeg.buffer != NULL && !dsb->mpeg.stopped);   /* stopped music stays stopped */
   playOffset = (UINT32)dsb->mpeg.pos;
   endOffset  = 0;

   blockfile_write(StateFile, &isPlaying, sizeof(isPlaying));
   blockfile_write(StateFile, &playOffset, sizeof(playOffset));
   blockfile_write(StateFile, &endOffset, sizeof(endOffset));
   blockfile_write(StateFile, &dsb->using_mpeg_start, sizeof(dsb->using_mpeg_start));
   blockfile_write(StateFile, &dsb->using_mpeg_end, sizeof(dsb->using_mpeg_end));
   blockfile_write(StateFile, &dsb->using_loop_start, sizeof(dsb->using_loop_start));
   blockfile_write(StateFile, &dsb->using_loop_end, sizeof(dsb->using_loop_end));

   /* MPEG board state */
   blockfile_write(StateFile, dsb->ram, 0x8000);
   blockfile_write(StateFile, dsb->fifo, sizeof(dsb->fifo));
   blockfile_write(StateFile, &dsb->fifo_idx_r, sizeof(dsb->fifo_idx_r));
   blockfile_write(StateFile, &dsb->fifo_idx_w, sizeof(dsb->fifo_idx_w));
   blockfile_write(StateFile, &dsb->mpeg_start, sizeof(dsb->mpeg_start));
   blockfile_write(StateFile, &dsb->mpeg_end, sizeof(dsb->mpeg_end));
   blockfile_write(StateFile, &dsb->mpeg_state, sizeof(dsb->mpeg_state));
   blockfile_write(StateFile, &dsb->loop_start, sizeof(dsb->loop_start));
   blockfile_write(StateFile, &dsb->loop_end, sizeof(dsb->loop_end));
   blockfile_write(StateFile, &dsb->status, sizeof(dsb->status));
   cmdLatch = (UINT8)dsb->cmd_latch;
   blockfile_write(StateFile, &cmdLatch, sizeof(cmdLatch));
   blockfile_write(StateFile, &dsb->volume[0], sizeof(dsb->volume[0]));
   blockfile_write(StateFile, &dsb->stereo, sizeof(dsb->stereo));

   /* Z80 CPU state */
   z80_save_state(&dsb->cpu.z80, StateFile, "DSB1 Z80");
}

/* If a stream of a state ends in the ROM. The registers can give one of less than nothing. */
static bool is_in_rom(UINT32 start, UINT32 length)
{
   return start <= DSB_MPEG_ROM_SIZE && (INT32)length <= (INT32)(DSB_MPEG_ROM_SIZE - start)
      && (INT32)length >= -DSB_MPEG_ROM_SIZE;
}

/* Sets up MPEG audio as it was, and where. The position counts when it is stopped, too: it can
 * be read. */
static void restore_playback(dsb_t *dsb, UINT8 isPlaying, UINT32 playOffset)
{
   const bool sound = is_in_rom(dsb->using_mpeg_start, 0) && is_in_rom(dsb->using_mpeg_end, 0)
         && (!dsb->using_loop_end || is_in_rom(dsb->using_loop_start, dsb->using_loop_end));

   if (sound)
   {
      mpeg_audio_set_memory(&dsb->mpeg, dsb->mpeg_rom, dsb->using_mpeg_start,
            dsb->using_mpeg_end - dsb->using_mpeg_start, false);

      /* Only if looping was actually enabled */
      if (dsb->using_loop_end != 0)
         mpeg_audio_update_memory(&dsb->mpeg, dsb->mpeg_rom, dsb->using_loop_start, dsb->using_loop_end, true);

      mpeg_audio_set_position(&dsb->mpeg, dsb->mpeg_rom, DSB_MPEG_ROM_SIZE, (int)playOffset);
   }
   dsb->mpeg.stopped = !isPlaying || !sound;
}

static void dsb1_load_state(dsb_t *dsb, blockfile_t *StateFile)
{
   UINT32 playOffset, endOffset;
   UINT8  isPlaying;
   UINT8  cmdLatch;

   if (!blockfile_find_block(StateFile, "DSB1"))
   {
      ErrorLog("Unable to load Digital Sound Board state. Save state file is corrupt.");
      return;
   }

   blockfile_read(StateFile, &isPlaying, sizeof(isPlaying));
   blockfile_read(StateFile, &playOffset, sizeof(playOffset));
   blockfile_read(StateFile, &endOffset, sizeof(endOffset));
   blockfile_read(StateFile, &dsb->using_mpeg_start, sizeof(dsb->using_mpeg_start));
   blockfile_read(StateFile, &dsb->using_mpeg_end, sizeof(dsb->using_mpeg_end));
   blockfile_read(StateFile, &dsb->using_loop_start, sizeof(dsb->using_loop_start));
   blockfile_read(StateFile, &dsb->using_loop_end, sizeof(dsb->using_loop_end));
   blockfile_read(StateFile, dsb->ram, 0x8000);
   blockfile_read(StateFile, dsb->fifo, sizeof(dsb->fifo));
   blockfile_read(StateFile, &dsb->fifo_idx_r, sizeof(dsb->fifo_idx_r));
   blockfile_read(StateFile, &dsb->fifo_idx_w, sizeof(dsb->fifo_idx_w));
   dsb->fifo_idx_r &= FIFO_STACK_SIZE_MASK;
   dsb->fifo_idx_w &= FIFO_STACK_SIZE_MASK;
   blockfile_read(StateFile, &dsb->mpeg_start, sizeof(dsb->mpeg_start));
   blockfile_read(StateFile, &dsb->mpeg_end, sizeof(dsb->mpeg_end));
   blockfile_read(StateFile, &dsb->mpeg_state, sizeof(dsb->mpeg_state));
   blockfile_read(StateFile, &dsb->loop_start, sizeof(dsb->loop_start));
   blockfile_read(StateFile, &dsb->loop_end, sizeof(dsb->loop_end));
   blockfile_read(StateFile, &dsb->status, sizeof(dsb->status));
   cmdLatch = (UINT8)dsb->cmd_latch;
   blockfile_read(StateFile, &cmdLatch, sizeof(cmdLatch));
   dsb->cmd_latch = cmdLatch;
   blockfile_read(StateFile, &dsb->volume[0], sizeof(dsb->volume[0]));
   blockfile_read(StateFile, &dsb->stereo, sizeof(dsb->stereo));

   z80_load_state(&dsb->cpu.z80, StateFile, "DSB1 Z80");

   restore_playback(dsb, isPlaying, playOffset);
}


/******************************************************************************
 Digital Sound Board Type 2: 68K CPU
******************************************************************************/

static void dsb2_start_play(dsb_t *dsb)
{
   dsb->using_loop_start = 0;
   dsb->using_loop_end   = 0;
   dsb->using_mpeg_start = dsb->mpeg_start;
   dsb->using_mpeg_end   = dsb->mpeg_end;
   dsb->playing          = 1;

   mpeg_audio_set_memory(&dsb->mpeg, dsb->mpeg_rom, dsb->mpeg_start, dsb->mpeg_end - dsb->mpeg_start, false);
}

static void dsb2_write_mpeg_fifo(dsb_t *dsb, UINT8 byte)
{
   switch (dsb->mpeg_state)
   {
      case ST_IDLE:
         if (byte == 0x14) dsb->mpeg_state = ST_GOT14;
         else if (byte == 0x15) dsb->mpeg_state = ST_GOT14;
         else if (byte == 0x24) dsb->mpeg_state = ST_GOT24;
         else if (byte == 0x25) dsb->mpeg_state = ST_GOT24;

         else if (byte == 0x74 || byte == 0x75)   /* "start play" */
            dsb2_start_play(dsb);

         else if (byte == 0x84 || byte == 0x85)
         {
            dsb->mpeg.stopped = true;
            dsb->playing = 0;
         }

         else if (byte == 0xa0) dsb->mpeg_state = ST_GOTA0;
         else if (byte == 0xa1) dsb->mpeg_state = ST_GOTA1;
         else if (byte == 0xA3) dsb->mpeg_state = ST_GOTA3;   /* volume (front right?) */
         else if (byte == 0xa4) dsb->mpeg_state = ST_GOTA4;
         else if (byte == 0xa5) dsb->mpeg_state = ST_GOTA5;
         else if (byte == 0xA7) dsb->mpeg_state = ST_GOTA7;   /* volume (rear right?) */

         else if (byte == 0xb0) dsb->mpeg_state = ST_GOTB0;
         else if (byte == 0xb1) dsb->mpeg_state = ST_GOTB1;
         else if (byte == 0xB2) dsb->mpeg_state = ST_GOTB2;   /* volume (front left?) */
         else if (byte == 0xb4) dsb->mpeg_state = ST_GOTB4;
         else if (byte == 0xb5) dsb->mpeg_state = ST_GOTB5;
         else if (byte == 0xB6) dsb->mpeg_state = ST_GOTB6;   /* volume (rear left?) */

         break;

      case ST_GOT14:
         dsb->mpeg_start &= 0x00FFFF;
         dsb->mpeg_start |= (byte<<16);
         dsb->mpeg_state++;
         break;
      case ST_14_0:
         dsb->mpeg_start &= 0xFF00FF;
         dsb->mpeg_start |= (byte<<8);
         dsb->mpeg_state++;
         break;
      case ST_14_1:
         dsb->mpeg_start &= 0xFFFF00;
         dsb->mpeg_start |= (byte);
         dsb->mpeg_state = ST_IDLE;

         if (dsb->playing)
         {
            dsb->using_loop_start = dsb->mpeg_start;
            dsb->using_loop_end   = dsb->mpeg_end - dsb->mpeg_start;
            mpeg_audio_update_memory(&dsb->mpeg, dsb->mpeg_rom, dsb->using_loop_start, dsb->using_loop_end, true);
         }

         break;
      case ST_GOT24:
         dsb->mpeg_end &= 0x00FFFF;
         dsb->mpeg_end |= (byte<<16);
         dsb->mpeg_state++;
         break;
      case ST_24_0:
         dsb->mpeg_end &= 0xFF00FF;
         dsb->mpeg_end |= (byte<<8);
         dsb->mpeg_state++;
         break;
      case ST_24_1:
         dsb->mpeg_end &= 0xFFFF00;
         dsb->mpeg_end |= (byte);

         dsb->stereo = DSB2_STEREO;
         dsb->mpeg_state = ST_IDLE;
         break;

      case ST_GOTA0:
         dsb->stereo = (byte != 0x00) ? DSB2_MONO_LEFT : DSB2_STEREO;
         dsb->mpeg_state = ST_IDLE;
         break;

      case ST_GOTA4:   /* 0x75 starts a tune from this state, too */
         dsb->mpeg_state = ST_IDLE;
         if (byte == 0x75)
            dsb2_start_play(dsb);
         break;
      case ST_GOTA5:
         dsb->mpeg_state = ST_IDLE;
         break;
      case ST_GOTB1:
         dsb->stereo = (byte != 0x00) ? DSB2_MONO_RIGHT : DSB2_STEREO;
         dsb->mpeg_state = ST_IDLE;
         break;
      case ST_GOTB4:
         dsb->mpeg_state = ST_IDLE;
         if (byte == 0x96)
         {
            dsb->mpeg.stopped = true;
            dsb->playing = 0;
         }
         break;
      case ST_GOTB5:
         dsb->mpeg_state = ST_IDLE;
         break;

      /*
       * Speaker volume: B6, A7 are used for rear speakers and B2, A3 for
       * front ones; or B0, A1; B0, A0 and B4, A4 when all four are set.
       * B4, A4, B1, A1, B5 and A5 may be volume or speaker related, too.
       */
      case ST_GOTB6:   /* rear left(?) volume */
      case ST_GOTB0:   /* left volume */
         dsb->volume[0] = byte;
         dsb->mpeg_state = ST_IDLE;
         break;
      case ST_GOTA7:   /* rear right(?) volume */
      case ST_GOTA1:   /* right volume */
         dsb->volume[1] = byte;
         dsb->mpeg_state = ST_IDLE;
         break;
      case ST_GOTB2:
      case ST_GOTA3:
         dsb->mpeg_state = ST_IDLE;
         break;
      default:
         break;
   }
}

static UINT8 dsb2_read8(void *object, UINT32 addr)
{
   dsb_t *dsb = (dsb_t *)object;

   if (addr < (128*1024))
      return dsb->prog_rom[addr^1];

   if (addr == 0xc00001)
      return dsb->cmd_latch;
   if (addr == 0xc00003)   /* bit 0 = command valid */
      return 1;

   if (addr == 0xe80001)
      return 0x01;         /* MPEG busy status: bit 1 = busy */

   if ((addr >= 0xf00000) && (addr < 0xf10000))
   {
      addr &= 0x1ffff;
      return dsb->ram[addr^1];
   }

   return 0;
}

static UINT16 dsb2_read16(void *object, UINT32 addr)
{
   dsb_t *dsb = (dsb_t *)object;
   UINT16 data = 0;

   if (addr < (128*1024))
      memcpy(&data, &dsb->prog_rom[addr], sizeof(data));
   else if ((addr >= 0xf00000) && (addr < 0xf20000))
      memcpy(&data, &dsb->ram[addr & 0x1ffff], sizeof(data));

   return data;
}

static UINT32 dsb2_read32(void *object, UINT32 addr)
{
   dsb_t *dsb = (dsb_t *)object;
   UINT16 hi = 0, lo = 0;

   if (addr < (128*1024))
   {
      memcpy(&hi, &dsb->prog_rom[addr], sizeof(hi));
      memcpy(&lo, &dsb->prog_rom[addr+2], sizeof(lo));
   }
   else if ((addr >= 0xf00000) && (addr < 0xf20000))
   {
      addr &= 0x1ffff;
      memcpy(&hi, &dsb->ram[addr], sizeof(hi));
      memcpy(&lo, &dsb->ram[addr+2], sizeof(lo));
   }
   return ((UINT32)hi<<16)|lo;
}

static void dsb2_write8(void *object, UINT32 addr, UINT8 data)
{
   dsb_t *dsb = (dsb_t *)object;

   if ((addr >= 0xf00000) && (addr < 0xf20000))
   {
      addr &= 0x1ffff;
      dsb->ram[addr^1] = data;
      return;
   }

   if (addr == 0xe00003)
   {
      catch_up(dsb, m68k_cycles_run());
      dsb2_write_mpeg_fifo(dsb, data);
   }
}

static void dsb2_write16(void *object, UINT32 addr, UINT16 data)
{
   dsb_t *dsb = (dsb_t *)object;

   if ((addr >= 0xf00000) && (addr < 0xf20000))
      memcpy(&dsb->ram[addr & 0x1ffff], &data, sizeof(data));
}

static void dsb2_write32(void *object, UINT32 addr, UINT32 data)
{
   dsb_t *dsb = (dsb_t *)object;

   if ((addr >= 0xf00000) && (addr < 0xf20000))
   {
      UINT16 hi = (UINT16)(data>>16), lo = (UINT16)data;

      addr &= 0x1ffff;
      memcpy(&dsb->ram[addr+0], &hi, sizeof(hi));
      memcpy(&dsb->ram[addr+2], &lo, sizeof(lo));
   }
}

/* The board whose 68K is running */
static dsb_t *dsb2_running;

static void dsb2_set_interrupts(const dsb_t *dsb)
{
   M68KSetIRQ(dsb->interrupts & (1u << DSB2_IRQ_TIMER) ? DSB2_IRQ_TIMER
         : (dsb->interrupts & (1u << DSB2_IRQ_COMMAND) ? DSB2_IRQ_COMMAND : 0));
}

/* One that is taken is over. The other one stays. */
static int dsb2_irq_ack(int level)
{
   dsb2_running->interrupts &= ~(1u << level);
   dsb2_set_interrupts(dsb2_running);
   return M68K_IRQ_AUTOVECTOR;
}

static void dsb2_receive(dsb_t *dsb, UINT8 data)
{
   dsb->cmd_latch   = data;
   dsb->interrupts |= 1u << DSB2_IRQ_COMMAND;
   dsb2_set_interrupts(dsb);
}

static void dsb2_save_state(dsb_t *dsb, blockfile_t *StateFile)
{
   UINT32 playOffset, endOffset;
   UINT8  isPlaying;

   blockfile_new_block(StateFile, "DSB2", "Src/Model3/DSB.cpp");

   /* MPEG playback state */
   isPlaying  = (UINT8)(dsb->mpeg.buffer != NULL && !dsb->mpeg.stopped);   /* stopped music stays stopped */
   playOffset = (UINT32)dsb->mpeg.pos;
   endOffset  = 0;

   blockfile_write(StateFile, &isPlaying, sizeof(isPlaying));
   blockfile_write(StateFile, &playOffset, sizeof(playOffset));
   blockfile_write(StateFile, &endOffset, sizeof(endOffset));
   blockfile_write(StateFile, &dsb->using_mpeg_start, sizeof(dsb->using_mpeg_start));
   blockfile_write(StateFile, &dsb->using_mpeg_end, sizeof(dsb->using_mpeg_end));
   blockfile_write(StateFile, &dsb->using_loop_start, sizeof(dsb->using_loop_start));
   blockfile_write(StateFile, &dsb->using_loop_end, sizeof(dsb->using_loop_end));

   /* MPEG board state */
   blockfile_write(StateFile, dsb->ram, 0x20000);
   blockfile_write(StateFile, dsb->fifo, sizeof(dsb->fifo));
   blockfile_write(StateFile, &dsb->fifo_idx_r, sizeof(dsb->fifo_idx_r));
   blockfile_write(StateFile, &dsb->fifo_idx_w, sizeof(dsb->fifo_idx_w));
   blockfile_write(StateFile, &dsb->cmd_latch, sizeof(dsb->cmd_latch));
   blockfile_write(StateFile, &dsb->mpeg_state, sizeof(dsb->mpeg_state));
   blockfile_write(StateFile, &dsb->mpeg_start, sizeof(dsb->mpeg_start));
   blockfile_write(StateFile, &dsb->mpeg_end, sizeof(dsb->mpeg_end));
   blockfile_write(StateFile, &dsb->playing, sizeof(dsb->playing));
   blockfile_write(StateFile, dsb->volume, sizeof(dsb->volume));
   blockfile_write(StateFile, &dsb->stereo, sizeof(dsb->stereo));

   /* 68K CPU state */
   M68KSetContext(&dsb->cpu.m68k);
   M68KSaveState(StateFile, "DSB2 68K");
}

static void dsb2_load_state(dsb_t *dsb, blockfile_t *StateFile)
{
   UINT32 playOffset, endOffset;
   UINT8  isPlaying;

   if (!blockfile_find_block(StateFile, "DSB2"))
   {
      ErrorLog("Unable to load Digital Sound Board state. Save state file is corrupt.");
      return;
   }

   blockfile_read(StateFile, &isPlaying, sizeof(isPlaying));
   blockfile_read(StateFile, &playOffset, sizeof(playOffset));
   blockfile_read(StateFile, &endOffset, sizeof(endOffset));
   blockfile_read(StateFile, &dsb->using_mpeg_start, sizeof(dsb->using_mpeg_start));
   blockfile_read(StateFile, &dsb->using_mpeg_end, sizeof(dsb->using_mpeg_end));
   blockfile_read(StateFile, &dsb->using_loop_start, sizeof(dsb->using_loop_start));
   blockfile_read(StateFile, &dsb->using_loop_end, sizeof(dsb->using_loop_end));

   blockfile_read(StateFile, dsb->ram, 0x20000);
   blockfile_read(StateFile, dsb->fifo, sizeof(dsb->fifo));
   blockfile_read(StateFile, &dsb->fifo_idx_r, sizeof(dsb->fifo_idx_r));
   blockfile_read(StateFile, &dsb->fifo_idx_w, sizeof(dsb->fifo_idx_w));
   dsb->fifo_idx_r &= FIFO_STACK_SIZE_MASK;
   dsb->fifo_idx_w &= FIFO_STACK_SIZE_MASK;
   blockfile_read(StateFile, &dsb->cmd_latch, sizeof(dsb->cmd_latch));
   blockfile_read(StateFile, &dsb->mpeg_state, sizeof(dsb->mpeg_state));
   blockfile_read(StateFile, &dsb->mpeg_start, sizeof(dsb->mpeg_start));
   blockfile_read(StateFile, &dsb->mpeg_end, sizeof(dsb->mpeg_end));
   blockfile_read(StateFile, &dsb->playing, sizeof(dsb->playing));
   blockfile_read(StateFile, dsb->volume, sizeof(dsb->volume));
   blockfile_read(StateFile, &dsb->stereo, sizeof(dsb->stereo));

   M68KSetContext(&dsb->cpu.m68k);
   M68KLoadState(StateFile, "DSB2 68K");
   M68KGetContext(&dsb->cpu.m68k);

   restore_playback(dsb, isPlaying, playOffset);
}


/******************************************************************************
 Interface
******************************************************************************/

void dsb_send_command(dsb_t *dsb, UINT8 data, UINT32 time)
{
   if (dsb->queued == QUEUE_SIZE)
   {
      ErrorLog("Too many commands for the Digital Sound Board.");
      return;
   }
   dsb->queue[dsb->queued].time   = time;
   dsb->queue[dsb->queued++].data = data;
}

/*
 * The CPU runs up to the next command or timer interrupt. The music is made up to where it
 * changes something about it, and to the end of the frame.
 */
void dsb_run_frame(dsb_t *dsb, float *music, int frames, int music_volume)
{
   const bool is_z80 = dsb->type == DSB_TYPE_1;
   const int period  = (int)(((INT64)(is_z80 ? DSB1_CLOCK : DSB2_CLOCK) * frames) / OUTPUT_RATE);
   int now           = dsb->overrun;
   int sent          = 0;
   int i;

   if (!dsb->emulate)
   {
      memset(music, 0, (size_t)frames * 2 * sizeof(*music));
      dsb->queued = 0;
      return;
   }

   dsb->music    = music;
   dsb->frames   = frames;
   dsb->rendered = 0;
   dsb->level    = (float)(music_volume < 0 ? 0 : (music_volume > 200 ? 200 : music_volume)) * (32768.0f / 100.0f);
   dsb2_running  = dsb;
   if (!is_z80)
      M68KSetContext(&dsb->cpu.m68k);

   while (now < period)
   {
      int until = period;
      int ran;

      for (; sent < dsb->queued; sent++)
      {
         const UINT32 time = dsb->queue[sent].time;
         const int at      = time < 65536 ? (int)(((INT64)time * period) >> 16) : period;

         if (at > now)
         {
            until = MIN(until, at);
            break;
         }
         /* There is room for one if the 68K has not taken the one before */
         if (!is_z80 && (dsb->interrupts & (1u << DSB2_IRQ_COMMAND)))
         {
            until = MIN(until, now + MAX_SLICE);
            break;
         }
         if (is_z80)
            dsb1_receive(dsb, dsb->queue[sent].data);
         else
            dsb2_receive(dsb, dsb->queue[sent].data);
      }
      if (!is_z80)
      {
         if (now >= dsb->next_timer)
         {
            dsb->interrupts |= 1u << DSB2_IRQ_TIMER;
            dsb2_set_interrupts(dsb);
            dsb->next_timer += DSB2_TIMER_PERIOD;
         }
         until = MIN(until, dsb->next_timer);
      }

      dsb->slice_start = now;
      ran              = is_z80 ? z80_run(&dsb->cpu.z80, until - now) : M68KRun(until - now);
      /* It may have halted */
      now              = now + ran > until ? now + ran : until;
   }

   if (!is_z80)
   {
      M68KGetContext(&dsb->cpu.m68k);
      dsb->next_timer -= period;
   }
   dsb->overrun = now - period;
   render(dsb, frames);

   /* What has not arrived yet does in the next frame */
   dsb->queued -= sent;
   memmove(dsb->queue, dsb->queue + sent, (size_t)dsb->queued * sizeof(dsb->queue[0]));
   for (i = 0; i < dsb->queued; i++)
      dsb->queue[i].time = dsb->queue[i].time > 65536 ? dsb->queue[i].time - 65536 : 0;
}

void dsb_reset(dsb_t *dsb)
{
   dsb->mpeg.stopped     = true;
   dsb->phase            = 0;
   dsb->newest           = 0;
   memset(dsb->history, 0, sizeof(dsb->history));

   memset(dsb->fifo, 0, sizeof(dsb->fifo));
   dsb->fifo_idx_r = 0;
   dsb->fifo_idx_w = 0;
   dsb->queued     = 0;
   dsb->overrun    = 0;
   dsb->interrupts = 0;

   dsb->mpeg_state       = 0;
   dsb->stereo           = 0;
   dsb->using_loop_start = 0;
   dsb->using_loop_end   = 0;
   dsb->using_mpeg_start = 0;
   dsb->using_mpeg_end   = 0;

   /* The CPU is reset even if the board is not emulated, to give it a valid state */
   if (dsb->type == DSB_TYPE_1)
   {
      dsb->status    = 1;
      dsb->volume[0] = 0x7F;   /* full volume */
      z80_reset(&dsb->cpu.z80);
   }
   else
   {
      dsb->mpeg_start = 0;
      dsb->mpeg_end   = 0;
      dsb->playing    = 0;
      dsb->volume[0]  = 0xFF;  /* full volume, in case the commands that set it are missed */
      dsb->volume[1]  = 0xFF;

      M68KSetContext(&dsb->cpu.m68k);
      M68KReset();
      M68KGetContext(&dsb->cpu.m68k);

      dsb->overrun    = 0;
      dsb->next_timer = DSB2_TIMER_PERIOD;
   }
}

typedef void (*transfer_t)(blockfile_t *file, void *data, size_t size);

static void write_state(blockfile_t *file, void *data, size_t size) { blockfile_write(file, data, size); }
static void read_state(blockfile_t *file, void *data, size_t size)  { blockfile_read(file, data, size); }

#define TRANSFER(field)    transfer(file, &(field), sizeof(field))

/* What there is of the decoder between two frames, and the room it has in a state. That is
 * more, for it to be the same whatever the alignment is of what follows it. */
#define MP3D_SIZE       (offsetof(rmp3dec, reserv_buf) + sizeof(((rmp3dec *)0)->reserv_buf))
#define MP3D_STATE_SIZE 6672

/* What makes the music go on as if nothing had happened, and what is on its way to the board */
static void transfer_music(dsb_t *dsb, blockfile_t *file, transfer_t transfer)
{
   UINT8 padding[MP3D_STATE_SIZE - MP3D_SIZE] = { 0 };

   TRANSFER(dsb->history);
   TRANSFER(dsb->newest);
   TRANSFER(dsb->phase);
   TRANSFER(dsb->queue);
   TRANSFER(dsb->queued);
   TRANSFER(dsb->overrun);
   TRANSFER(dsb->next_timer);
   TRANSFER(dsb->interrupts);
   TRANSFER(dsb->start_latch);
   TRANSFER(dsb->end_latch);
   transfer(file, &dsb->mpeg.mp3d, MP3D_SIZE);
   transfer(file, padding, sizeof(padding));
   TRANSFER(dsb->mpeg.info);
   TRANSFER(dsb->mpeg.pcm);
   TRANSFER(dsb->mpeg.num_samples);
   TRANSFER(dsb->mpeg.pcm_pos);
}

static bool is_music_valid(const dsb_t *dsb)
{
   static const int rates[] = { 44100, 48000, 32000, 22050, 24000, 16000, 11025, 12000, 8000 };
   const mpeg_audio_t *mpeg = &dsb->mpeg;
   unsigned i;

   for (i = 0; i < sizeof(rates) / sizeof(rates[0]) && rates[i] != mpeg->info.hz; i++);
   if (mpeg->num_samples && i == sizeof(rates) / sizeof(rates[0]))
      return false;
   return (unsigned)dsb->newest < TAPS && dsb->phase < OUTPUT_RATE && (unsigned)dsb->queued <= QUEUE_SIZE
      && (unsigned)dsb->overrun < 0x10000 && (unsigned)dsb->next_timer <= 2 * DSB2_TIMER_PERIOD
      && mpeg->num_samples >= 0 && mpeg->pcm_pos >= 0 && (mpeg->num_samples == 0
            || ((mpeg->info.channels == 1 || mpeg->info.channels == 2)
               && mpeg->num_samples <= RMP3_MAX_SAMPLES_PER_FRAME / 2))
      && mpeg->mp3d.reserv >= 0 && mpeg->mp3d.reserv <= (int)sizeof(mpeg->mp3d.reserv_buf)
      && mpeg->mp3d.free_format_bytes >= 0 && mpeg->mp3d.free_format_bytes <= 2304;
}

static size_t music_size(dsb_t *dsb)
{
   blockfile_t file;

   blockfile_measure(&file);
   transfer_music(dsb, &file, write_state);
   return file.offset;
}

static void reset_music(dsb_t *dsb)
{
   memset(dsb->history, 0, sizeof(dsb->history));
   dsb->newest           = 0;
   dsb->phase            = 0;
   dsb->queued           = 0;
   dsb->overrun          = 0;
   dsb->next_timer       = DSB2_TIMER_PERIOD;
   dsb->interrupts       = 0;
   dsb->mpeg.num_samples = 0;
   dsb->mpeg.pcm_pos     = 0;
   rmp3dec_init(&dsb->mpeg.mp3d);
}

void dsb_save_state(dsb_t *dsb, blockfile_t *file)
{
   if (dsb->type == DSB_TYPE_1)
      dsb1_save_state(dsb, file);
   else
      dsb2_save_state(dsb, file);
   blockfile_new_block(file, "DSB Music", "Src/Model3/DSB.c");
   transfer_music(dsb, file, write_state);
}

void dsb_load_state(dsb_t *dsb, blockfile_t *file)
{
   if (dsb->type == DSB_TYPE_1)
      dsb1_load_state(dsb, file);
   else
      dsb2_load_state(dsb, file);
   reset_music(dsb);
   /* Older states have none: the music goes on with the next frame of the stream */
   if (blockfile_find_block(file, "DSB Music"))
   {
      if (blockfile_left(file) == music_size(dsb))
         transfer_music(dsb, file, read_state);
      if (!is_music_valid(dsb))
         reset_music(dsb);
   }
}

dsb_t *dsb_create(enum dsb_type type, const UINT8 *prog_rom, const UINT8 *mpeg_rom, bool emulate)
{
   dsb_t *dsb = (dsb_t *)calloc(1, sizeof(*dsb));

   if (!dsb)
      return NULL;

   dsb->type     = type;
   dsb->prog_rom = prog_rom;
   dsb->mpeg_rom = mpeg_rom;
   dsb->emulate  = emulate;
   /* The usual one is there when the music starts */
   make_filter(dsb, MPEG_RATE);

   bus_init(&dsb->bus, dsb);
   if (type == DSB_TYPE_1)
   {
      dsb->bus.read8     = dsb1_read8;
      dsb->bus.write8    = dsb1_write8;
      dsb->bus.io_read8  = dsb1_io_read8;
      dsb->bus.io_write8 = dsb1_io_write8;
      z80_init(&dsb->cpu.z80, &dsb->bus, dsb1_irq_callback);
   }
   else
   {
      dsb->volume[0] = 0xFF;
      dsb->volume[1] = 0xFF;
      dsb->next_timer = DSB2_TIMER_PERIOD;

      dsb->bus.read8   = dsb2_read8;
      dsb->bus.read16  = dsb2_read16;
      dsb->bus.read32  = dsb2_read32;
      dsb->bus.write8  = dsb2_write8;
      dsb->bus.write16 = dsb2_write16;
      dsb->bus.write32 = dsb2_write32;
      M68KInit(&dsb->bus, dsb2_irq_ack);
      M68KGetContext(&dsb->cpu.m68k);
   }

   return dsb;
}
