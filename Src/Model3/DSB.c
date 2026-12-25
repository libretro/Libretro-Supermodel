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
 * The music is brought to 44.1 kHz by linear interpolation. For two adjacent
 * input samples in[p] and in[n] and an output sample at time t between them,
 *
 *     out[t] = pFrac * in[p] + nFrac * in[n]
 *
 * where nFrac = (t-p)/(n-p) and pFrac = 1 - nFrac. Each output sample adds
 * fin/fout to nFrac; once pFrac has gone down to 0 the next pair of input
 * samples is taken. The fractions are 24.8 fixed point and carry over from one
 * frame to the next, as do the input samples that are still needed: those are
 * moved to the start of the buffer, in front of what the next frame decodes.
 * Two samples more than a frame's worth are decoded, so that the last pair is
 * always there.
 */

#include <stdlib.h>
#include <string.h>

#include <retro_atomic.h>

#include "DSB.h"
#include "CPU/Bus.h"
#include "CPU/68K/68K.h"
#include "CPU/Z80/Z80.h"
#include "OSD/Logger.h"
#include "Sound/MPEG/MpegAudio.h"

#define FIFO_STACK_SIZE      0x100
#define FIFO_STACK_SIZE_MASK (FIFO_STACK_SIZE - 1)

#define MPEG_RATE            32000
#define MPEG_FRAME_SAMPLES   (MPEG_RATE/60+2)   /* decoded per frame, the two extra ones included */
#define MPEG_BUFFER_SAMPLES  (48000/60+2)

#define DSB2_FRAME_PERIOD    (11000000/60)
#define DSB2_TIMER_PERIOD    (11000000/1000)    /* 1 kHz timer */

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

   /* Resampler: fractions of the next and of the previous sample (24.8) */
   int n_frac;
   int p_frac;
   int retained_samples;        /* MPEG samples carried over from the previous frame */

   /* Command FIFO */
   retro_atomic_int_t fifo[FIFO_STACK_SIZE];
   retro_atomic_int_t fifo_idx_w;   /* write position, belongs to the main board's thread */
   int fifo_idx_r;                  /* read position */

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

   /* Type 2: the 68K and its timer interrupt */
   int cycles_elapsed_this_frame;
   int next_timer_interrupt_cycles;

   /* Decoded MPEG, a frame and what was retained of the one before */
   INT16 mpeg_left[MPEG_BUFFER_SAMPLES];
   INT16 mpeg_right[MPEG_BUFFER_SAMPLES];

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
 * Mixes a frame of music into the output. Returns the number of samples copied
 * back to the start of the input buffers, which is where the next ones have
 * to be decoded to.
 */
static int up_sample_and_mix(dsb_t *dsb, float *outL, float *outR, INT16 *inL, INT16 *inR,
      UINT8 volumeL, UINT8 volumeR, int music_volume, int sizeOut, int sizeIn, int outRate, int inRate)
{
   int   delta = (inRate<<8)/outRate;   /* (1/fout)/(1/fin)=fin/fout, 24.8 fixed point */
   int   outIdx = 0;
   int   inIdx = 0;
   int   nFrac = dsb->n_frac;
   int   pFrac = dsb->p_frac;
   int   i, j;
   float v[2], musicVol;

   musicVol = (float)(music_volume < 0 ? 0 : (music_volume > 200 ? 200 : music_volume));
   musicVol = musicVol * (float) (1.0 / 100.0);

   /* 256 corrects for the fixed point interpolation below */
   v[0] = musicVol * (float) volumeL * (float) (1.0 / (255.0*256.0));
   v[1] = musicVol * (float) volumeR * (float) (1.0 / (255.0*256.0));

   while (outIdx < sizeOut)
   {
      /* nFrac, pFrac never exceed 1.0 (0x100), as delta does not exceed 1 */
      INT32 leftSample  = (int)inL[inIdx]*pFrac+(int)inL[inIdx+1]*nFrac;
      INT32 rightSample = (int)inR[inIdx]*pFrac+(int)inR[inIdx+1]*nFrac;

      /* Apply DSB volume and overall music volume setting, and mix into output */
      outL[outIdx] += (float)leftSample  * v[0];
      outR[outIdx] += (float)rightSample * v[1];
      outIdx++;

      /* Time step */
      pFrac -= delta;
      nFrac += delta;

      /* When pFrac becomes 0, advance samples and reset pFrac to 1 */
      if (pFrac <= 0)
      {
         pFrac += (1<<8);
         nFrac -= (1<<8);
         inIdx++;
      }
   }

   dsb->n_frac = nFrac;
   dsb->p_frac = pFrac;

   /* Copy remaining "active" input samples to start of buffer */
   i = 0;
   j = inIdx;
   while (j < sizeIn)
   {
      inL[i] = inL[j];
      inR[i] = inR[j];
      i++;
      j++;
   }
   return i;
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
   int idxW;
   UINT8 d;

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
      idxW = retro_atomic_load_acquire_int(&dsb->fifo_idx_w);
      d = (UINT8)retro_atomic_load_relaxed_int(&dsb->fifo[dsb->fifo_idx_r]);  /* next command byte */
      if (dsb->fifo_idx_r != idxW)   /* if these are equal, nothing has been written yet (don't advance) */
      {
         dsb->fifo_idx_r++;
         dsb->fifo_idx_r &= FIFO_STACK_SIZE_MASK;
      }

      if (dsb->fifo_idx_r == idxW)   /* FIFO empty? */
         dsb->status &= ~2;          /* yes, indicate no commands left */
      else
         dsb->status |= 2;

      z80_set_int(&dsb->cpu.z80, false);   /* clear IRQ */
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

static void dsb1_run_frame(dsb_t *dsb, float *audioL, float *audioR, int music_volume)
{
   int   cycles;
   UINT8 v;

   /* While FIFO not empty, fire interrupts, run for up to one frame */
   for (cycles = (4000000/60); (cycles > 0) && (dsb->fifo_idx_r != retro_atomic_load_acquire_int(&dsb->fifo_idx_w));  )
   {
      z80_set_int(&dsb->cpu.z80, true);   /* fire an IRQ to indicate pending command */
      cycles -= z80_run(&dsb->cpu.z80, 500);
   }

   /* Run remaining cycles */
   z80_run(&dsb->cpu.z80, cycles);

   /* Convert volume from 0x00-0x7F -> 0x00-0xFF */
   v = (UINT8) ((float) dsb->volume[0] * (float)(255.0/127.0));

   /* Decode MPEG for this frame */
   mpeg_audio_decode(&dsb->mpeg, &dsb->mpeg_left[dsb->retained_samples], &dsb->mpeg_right[dsb->retained_samples],
         MPEG_FRAME_SAMPLES - dsb->retained_samples);
   dsb->retained_samples = up_sample_and_mix(dsb, audioL, audioR, dsb->mpeg_left, dsb->mpeg_right, v, v, music_volume,
         NUM_SAMPLES_PER_FRAME, MPEG_FRAME_SAMPLES, 44100, MPEG_RATE);
}

static void dsb1_save_state(dsb_t *dsb, blockfile_t *StateFile)
{
   UINT32 playOffset, endOffset;
   UINT8  isPlaying;
   UINT8  commands[FIFO_STACK_SIZE];
   UINT8  cmdLatch;
   int    i, idxW;

   blockfile_new_block(StateFile, "DSB1", "Src/Model3/DSB.cpp");

   /* MPEG playback state */
   isPlaying  = (UINT8)(dsb->mpeg.buffer != NULL);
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
   for (i = 0; i < FIFO_STACK_SIZE; i++)
      commands[i] = (UINT8)retro_atomic_load_relaxed_int(&dsb->fifo[i]);
   blockfile_write(StateFile, commands, sizeof(commands));
   blockfile_write(StateFile, &dsb->fifo_idx_r, sizeof(dsb->fifo_idx_r));
   idxW = retro_atomic_load_acquire_int(&dsb->fifo_idx_w);
   blockfile_write(StateFile, &idxW, sizeof(idxW));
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

/* Restarts MPEG audio at the position of a state */
static void restore_playback(dsb_t *dsb, UINT8 isPlaying, UINT32 playOffset)
{
   if (isPlaying)
   {
      mpeg_audio_set_memory(&dsb->mpeg, dsb->mpeg_rom, dsb->using_mpeg_start,
            dsb->using_mpeg_end - dsb->using_mpeg_start, false);

      /* Only if looping was actually enabled */
      if (dsb->using_loop_end != 0)
         mpeg_audio_update_memory(&dsb->mpeg, dsb->mpeg_rom, dsb->using_loop_start, dsb->using_loop_end, true);

      dsb->mpeg.pos = playOffset;
   }
   else
      dsb->mpeg.stopped = true;
}

static void dsb1_load_state(dsb_t *dsb, blockfile_t *StateFile)
{
   UINT32 playOffset, endOffset;
   UINT8  isPlaying;
   UINT8  commands[FIFO_STACK_SIZE];
   UINT8  cmdLatch;
   int    i, idxW = 0;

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
   memset(commands, 0, sizeof(commands));
   blockfile_read(StateFile, commands, sizeof(commands));
   for (i = 0; i < FIFO_STACK_SIZE; i++)
      retro_atomic_store_relaxed_int(&dsb->fifo[i], commands[i]);
   blockfile_read(StateFile, &dsb->fifo_idx_r, sizeof(dsb->fifo_idx_r));
   blockfile_read(StateFile, &idxW, sizeof(idxW));
   retro_atomic_store_release_int(&dsb->fifo_idx_w, idxW & FIFO_STACK_SIZE_MASK);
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
      dsb2_write_mpeg_fifo(dsb, data);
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

static void dsb2_run_frame(dsb_t *dsb, float *audioL, float *audioR, int music_volume)
{
   INT16 *leftChannelSource;
   INT16 *rightChannelSource;
   UINT8 volL, volR;

   M68KSetContext(&dsb->cpu.m68k);

   /* While FIFO not empty... */
   while (dsb->fifo_idx_r != retro_atomic_load_acquire_int(&dsb->fifo_idx_w))
   {
      dsb->cmd_latch = (UINT8)retro_atomic_load_relaxed_int(&dsb->fifo[dsb->fifo_idx_r]);   /* next command byte */
      dsb->fifo_idx_r++;
      dsb->fifo_idx_r &= FIFO_STACK_SIZE_MASK;

      M68KSetIRQ(1);   /* indicate pending command */
      dsb->cycles_elapsed_this_frame += M68KRun(500);
   }

   /*
    * IRQ2 is taken to be a timer interrupt at 1 kHz (a discovery of Matthew
    * Daniels'): music fades and timing depend on it. The timer is likely to be
    * configurable.
    */
   while (dsb->cycles_elapsed_this_frame < DSB2_FRAME_PERIOD)
   {
      int cyclesToRun;

      if (dsb->cycles_elapsed_this_frame >= dsb->next_timer_interrupt_cycles)
      {
         /* Fire timer interrupt and schedule next one */
         M68KSetIRQ(2);
         dsb->next_timer_interrupt_cycles += DSB2_TIMER_PERIOD;
      }
      cyclesToRun = (dsb->next_timer_interrupt_cycles < DSB2_FRAME_PERIOD ? dsb->next_timer_interrupt_cycles : DSB2_FRAME_PERIOD)
            - dsb->cycles_elapsed_this_frame;
      dsb->cycles_elapsed_this_frame += M68KRun(cyclesToRun);
   }
   dsb->cycles_elapsed_this_frame   -= DSB2_FRAME_PERIOD;
   dsb->next_timer_interrupt_cycles -= DSB2_FRAME_PERIOD;

   M68KGetContext(&dsb->cpu.m68k);

   /* Decode MPEG for this frame */
   mpeg_audio_decode(&dsb->mpeg, &dsb->mpeg_left[dsb->retained_samples], &dsb->mpeg_right[dsb->retained_samples],
         MPEG_FRAME_SAMPLES - dsb->retained_samples);

   switch (dsb->stereo)
   {
      default:
      case DSB2_STEREO:
         leftChannelSource  = dsb->mpeg_left;
         rightChannelSource = dsb->mpeg_right;
         volL = dsb->volume[0];
         volR = dsb->volume[1];
         break;
      case DSB2_MONO_LEFT:
         leftChannelSource  = dsb->mpeg_left;
         rightChannelSource = dsb->mpeg_left;
         volL = dsb->volume[0];
         volR = dsb->volume[0];
         break;
      case DSB2_MONO_RIGHT:
         leftChannelSource  = dsb->mpeg_right;
         rightChannelSource = dsb->mpeg_right;
         volL = dsb->volume[1];
         volR = dsb->volume[1];
         break;
   }

   dsb->retained_samples = up_sample_and_mix(dsb, audioL, audioR, leftChannelSource, rightChannelSource, volL, volR,
         music_volume, NUM_SAMPLES_PER_FRAME, MPEG_FRAME_SAMPLES, 44100, MPEG_RATE);
}

static void dsb2_save_state(dsb_t *dsb, blockfile_t *StateFile)
{
   UINT32 playOffset, endOffset;
   UINT8  isPlaying;
   UINT8  commands[FIFO_STACK_SIZE];
   int    i, idxW;

   blockfile_new_block(StateFile, "DSB2", "Src/Model3/DSB.cpp");

   /* MPEG playback state */
   isPlaying  = (UINT8)(dsb->mpeg.buffer != NULL);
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
   for (i = 0; i < FIFO_STACK_SIZE; i++)
      commands[i] = (UINT8)retro_atomic_load_relaxed_int(&dsb->fifo[i]);
   blockfile_write(StateFile, commands, sizeof(commands));
   blockfile_write(StateFile, &dsb->fifo_idx_r, sizeof(dsb->fifo_idx_r));
   idxW = retro_atomic_load_acquire_int(&dsb->fifo_idx_w);
   blockfile_write(StateFile, &idxW, sizeof(idxW));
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
   UINT8  commands[FIFO_STACK_SIZE];
   int    i, idxW = 0;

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
   memset(commands, 0, sizeof(commands));
   blockfile_read(StateFile, commands, sizeof(commands));
   for (i = 0; i < FIFO_STACK_SIZE; i++)
      retro_atomic_store_relaxed_int(&dsb->fifo[i], commands[i]);
   blockfile_read(StateFile, &dsb->fifo_idx_r, sizeof(dsb->fifo_idx_r));
   blockfile_read(StateFile, &idxW, sizeof(idxW));
   retro_atomic_store_release_int(&dsb->fifo_idx_w, idxW & FIFO_STACK_SIZE_MASK);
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

   /* The state does not have these */
   dsb->cycles_elapsed_this_frame   = 0;
   dsb->next_timer_interrupt_cycles = DSB2_TIMER_PERIOD;

   restore_playback(dsb, isPlaying, playOffset);
}


/******************************************************************************
 Interface
******************************************************************************/

void dsb_send_command(dsb_t *dsb, UINT8 data)
{
   /*
    * Commands are buffered in a FIFO. The board's CPU is not synced up with
    * the other ones and processes all commands it has received over the
    * course of a frame at once.
    */
   const int idxW = retro_atomic_load_relaxed_int(&dsb->fifo_idx_w);

   retro_atomic_store_relaxed_int(&dsb->fifo[idxW], data);
   retro_atomic_store_release_int(&dsb->fifo_idx_w, (idxW + 1) & FIFO_STACK_SIZE_MASK);
}

void dsb_run_frame(dsb_t *dsb, float *audioL, float *audioR, int music_volume)
{
   if (!dsb->emulate)
   {
      /* The resampler goes on, with silence */
      memset(dsb->mpeg_left, 0, MPEG_FRAME_SAMPLES*sizeof(INT16));
      memset(dsb->mpeg_right, 0, MPEG_FRAME_SAMPLES*sizeof(INT16));
      dsb->retained_samples = up_sample_and_mix(dsb, audioL, audioR, dsb->mpeg_left, dsb->mpeg_right, 0, 0,
            music_volume, NUM_SAMPLES_PER_FRAME, MPEG_FRAME_SAMPLES, 44100, MPEG_RATE);
   }
   else if (dsb->type == DSB_TYPE_1)
      dsb1_run_frame(dsb, audioL, audioR, music_volume);
   else
      dsb2_run_frame(dsb, audioL, audioR, music_volume);
}

void dsb_reset(dsb_t *dsb)
{
   int i;

   dsb->mpeg.stopped     = true;
   dsb->n_frac           = 0<<8;
   dsb->p_frac           = 1<<8;
   dsb->retained_samples = 0;

   for (i = 0; i < FIFO_STACK_SIZE; i++)
      retro_atomic_store_relaxed_int(&dsb->fifo[i], 0);
   dsb->fifo_idx_r = 0;
   retro_atomic_store_release_int(&dsb->fifo_idx_w, 0);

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

      dsb->cycles_elapsed_this_frame   = 0;
      dsb->next_timer_interrupt_cycles = DSB2_TIMER_PERIOD;
   }
}

void dsb_save_state(dsb_t *dsb, blockfile_t *file)
{
   if (dsb->type == DSB_TYPE_1)
      dsb1_save_state(dsb, file);
   else
      dsb2_save_state(dsb, file);
}

void dsb_load_state(dsb_t *dsb, blockfile_t *file)
{
   if (dsb->type == DSB_TYPE_1)
      dsb1_load_state(dsb, file);
   else
      dsb2_load_state(dsb, file);
}

dsb_t *dsb_create(enum dsb_type type, const UINT8 *prog_rom, const UINT8 *mpeg_rom, bool emulate)
{
   dsb_t *dsb = (dsb_t *)calloc(1, sizeof(*dsb));
   int i;

   if (!dsb)
      return NULL;

   dsb->type     = type;
   dsb->prog_rom = prog_rom;
   dsb->mpeg_rom = mpeg_rom;
   dsb->emulate  = emulate;
   dsb->n_frac   = 0<<8;
   dsb->p_frac   = 1<<8;
   for (i = 0; i < FIFO_STACK_SIZE; i++)
      retro_atomic_int_init(&dsb->fifo[i], 0);
   retro_atomic_int_init(&dsb->fifo_idx_w, 0);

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
      dsb->next_timer_interrupt_cycles = DSB2_TIMER_PERIOD;

      dsb->bus.read8   = dsb2_read8;
      dsb->bus.read16  = dsb2_read16;
      dsb->bus.read32  = dsb2_read32;
      dsb->bus.write8  = dsb2_write8;
      dsb->bus.write16 = dsb2_write16;
      dsb->bus.write32 = dsb2_write32;
      M68KInit(&dsb->bus, NULL);   /* autovectored, and clears the interrupt */
      M68KGetContext(&dsb->cpu.m68k);
   }

   return dsb;
}
