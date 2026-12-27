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
 * Model1SoundBoard.c
 *
 * The sound board of the Sega Model 1: see Model1SoundBoard.h.
 *
 * The 68000 sees
 *
 *    000000   program
 *    080000   the same from 020000 on
 *    C20000   the link: data, status and control
 *    C40000   the first MultiPCM. C50000: its bank
 *    C60000   the second one, C70000
 *    D00000   the YM3438
 *    F00000   RAM
 *
 * A MultiPCM always has the first MB of its samples, and one of four after that.
 */

#include <string.h>

#include <retro_inline.h>

#include "Model1SoundBoard.h"
#include "OSD/Logger.h"

#define TICKS        40000000u         /* in a second */
#define CPU_CYCLE    4                 /* 10 MHz */
#define YM_CLOCK     5                 /* 8 MHz */
#define PCM_RATE     10000000          /* Hz */
#define PCM_CLOCK    4
#define UART_CLOCK   80                /* 500 kHz */
#define SLICE        (16 * UART_CLOCK) /* the time of a bit on the link */
#define OUTPUT_RATE  44100

#define IRQ_UART     2

/* Of the mix, 1 << 14 is 1 */
#define YM_LEVEL     4915              /* 0.3 */
#define PCM_LEVEL    8192

/* How long a sample takes */
static const UINT32 periods[MODEL1_SOUND_CHIPS] =
{
   YM3438_CLOCKS * YM_CLOCK, MULTIPCM_CLOCKS * PCM_CLOCK, MULTIPCM_CLOCKS * PCM_CLOCK
};

/******************************************************************************
 The chips
******************************************************************************/

static UINT64 time_of(const model1_sound_t *board)
{
   if (board->running)
   {
      const int ran = m68k_cycles_run();

      return board->slice + (UINT64)(ran > 0 ? ran : 0) * CPU_CYCLE;
   }
   return board->state.now;
}

/* Has a chip make all samples before number @end */
static void generate(model1_sound_t *board, unsigned chip, UINT64 end)
{
   model1_sound_stream_t *s = &board->streams[chip];
   const UINT64 have        = s->first + s->count;
   INT32 *left              = &s->samples[0][s->count];
   INT32 *right             = &s->samples[1][s->count];
   unsigned count;

   if (end <= have)
      return;
   count = end - have > MODEL1_SOUND_SAMPLES - s->count ? MODEL1_SOUND_SAMPLES - s->count : (unsigned)(end - have);
   if (chip == 0)
      ym3438_generate(&board->ym, left, right, count);
   else
      multipcm_generate(&board->pcm[chip - 1], left, right, count);
   s->count += count;
}

static void catch_up(model1_sound_t *board, unsigned chip, UINT64 now)
{
   generate(board, chip, (now + periods[chip] - 1) / periods[chip]);
}

static void set_bank(model1_sound_t *board, unsigned chip, unsigned bank)
{
   board->state.banks[chip] = (UINT8)(bank & 3);
   multipcm_set_page(&board->pcm[chip], 1, board->samples[chip] + (bank & 3) * MULTIPCM_PAGE);
}

/******************************************************************************
 The link
******************************************************************************/

static void transmit(void *object, UINT8 data)
{
   model1_sound_t *board = (model1_sound_t*)object;

   board->transmit(board->object, data);
}

/* The 68K is the active one whenever this is called */
static void check_uart(void *object)
{
   model1_sound_t *board = (model1_sound_t*)object;
   const UINT8 irq       = uart_has_received(&board->uart) ? IRQ_UART : 0;

   if (irq != board->state.irq)
      M68KSetIRQ(irq);
   board->state.irq      = irq;
}

static void run_uart_to(model1_sound_t *board, UINT64 clocks)
{
   if (clocks <= board->state.uart_clocks)
      return;
   uart_run(&board->uart, (unsigned)(clocks - board->state.uart_clocks));
   board->state.uart_clocks = clocks;
}

static void run_uart(model1_sound_t *board, UINT64 now)
{
   const model1_sound_state_t *s = &board->state;

   /* Only while a frame runs, which is when their times are in ticks */
   for (; board->sent < s->queued && s->queue[board->sent].time <= now; board->sent++)
   {
      run_uart_to(board, s->queue[board->sent].time / UART_CLOCK);
      uart_receive(&board->uart, (UINT8)s->queue[board->sent].data);
   }
   run_uart_to(board, now / UART_CLOCK);
}

/******************************************************************************
 What the 68K sees
******************************************************************************/

/* All of them are at odd addresses */
static UINT8 read_device(model1_sound_t *board, UINT32 a)
{
   const unsigned port = (a >> 1) & 7;
   const UINT64 now    = time_of(board);

   if ((a & 0xFFFFF0) == 0xC20000 && port < 2)
   {
      run_uart(board, now);
      return uart_read(&board->uart, port);
   }
   if ((a & 0xFFFFF0) == 0xD00000 && port < 4)
      return ym3438_read(&board->ym, port, now);
   return 0;
}

static void write_device(model1_sound_t *board, UINT32 a, UINT8 data)
{
   const unsigned port = (a >> 1) & 7;
   const UINT64 now    = time_of(board);

   if (port > 3)
      return;
   switch (a & 0xFFFFF0)
   {
      case 0xC20000:
         if (port < 2)
         {
            run_uart(board, now);
            uart_write(&board->uart, port, data);
         }
         break;
      case 0xC40000:
      case 0xC60000:
         catch_up(board, a & 0x20000 ? 2 : 1, now);
         multipcm_write(&board->pcm[a & 0x20000 ? 1 : 0], port, data);
         break;
      case 0xD00000:
         catch_up(board, 0, now);
         ym3438_write(&board->ym, port, data, now);
         break;
   }
}

/* Returns whether that is what it was */
static bool write_bank(model1_sound_t *board, UINT32 a, unsigned bank)
{
   const unsigned chip = (a & 0x20000) ? 1 : 0;

   if ((a & 0xFDFFFE) != 0xC50000)
      return false;
   catch_up(board, 1 + chip, time_of(board));
   set_bank(board, chip, bank);
   return true;
}

/* NULL if there is no memory */
static INLINE const UINT8 *memory_at(const model1_sound_t *board, UINT32 a)
{
   if (a < 0x40000)
      return &board->rom[a];
   if (a >= 0xF00000 && a < 0xF10000)
      return &board->ram[a & 0xFFFF];
   if (a >= 0x80000 && a < 0xA0000)
      return &board->rom[a - 0x60000];
   return NULL;
}

static UINT8 sound_read8(void *object, UINT32 a)
{
   model1_sound_t *board = (model1_sound_t*)object;
   const UINT8 *memory   = memory_at(board, a & 0xFFFFFE);

   if (memory)
      return memory[(a & 1) ^ 1];
   return (a & 1) ? read_device(board, a & 0xFFFFFF) : 0;
}

static UINT16 sound_read16(void *object, UINT32 a)
{
   model1_sound_t *board = (model1_sound_t*)object;
   const UINT8 *memory   = memory_at(board, a & 0xFFFFFE);
   UINT16 data;

   if (!memory)
      return read_device(board, (a & 0xFFFFFF) | 1);
   memcpy(&data, memory, sizeof(data));
   return data;
}

static UINT32 sound_read32(void *object, UINT32 a)
{
   const UINT32 high = sound_read16(object, a);

   return (high << 16) | sound_read16(object, a + 2);
}

static void sound_write8(void *object, UINT32 a, UINT8 data)
{
   model1_sound_t *board = (model1_sound_t*)object;

   a &= 0xFFFFFF;
   if (a >= 0xF00000)
   {
      if (a < 0xF10000)
         board->ram[(a & 0xFFFF) ^ 1] = data;
   }
   else if (!write_bank(board, a, (a & 1) ? data : 0) && (a & 1))
      write_device(board, a, data);
}

static void sound_write16(void *object, UINT32 a, UINT16 data)
{
   model1_sound_t *board = (model1_sound_t*)object;

   a &= 0xFFFFFE;
   if (a >= 0xF00000)
   {
      if (a < 0xF10000)
         memcpy(&board->ram[a & 0xFFFF], &data, sizeof(data));
   }
   else if (!write_bank(board, a, data))
      write_device(board, a | 1, (UINT8)data);
}

static void sound_write32(void *object, UINT32 a, UINT32 data)
{
   sound_write16(object, a, (UINT16)(data >> 16));
   sound_write16(object, a + 2, (UINT16)data);
}

static int irq_ack(int level)
{
   (void)level;
   return M68K_IRQ_AUTOVECTOR;
}

/******************************************************************************
 Frames
******************************************************************************/

void model1_sound_write(model1_sound_t *board, UINT8 data, UINT32 time)
{
   model1_sound_state_t *s = &board->state;

   if (s->queued == MODEL1_SOUND_QUEUE)
   {
      ErrorLog("Too many commands for the sound board.");
      return;
   }
   s->queue[s->queued].time   = time;
   s->queue[s->queued++].data = data;
}

/*
 * What the main board has sent in its frame gets on the link at the same part of this one, as
 * if both had run together: after the start the program would not be ready for all of it at
 * once.
 */
static void run_board(model1_sound_t *board, UINT64 end)
{
   model1_sound_state_t *s = &board->state;
   const UINT64 length     = end > s->now ? end - s->now : 0;
   unsigned i;

   for (i = 0; i < s->queued; i++)
      s->queue[i].time     = s->now + ((length * s->queue[i].time) >> 16);
   board->sent             = 0;
   while (s->now < end)
   {
      UINT64 slice_end     = s->now + SLICE < end ? s->now + SLICE : end;
      UINT64 timer;
      int cycles, ran;

      if (ym3438_next_timer(&board->ym) <= s->now)
      {
         catch_up(board, 0, s->now);
         ym3438_run_timers(&board->ym, s->now);
      }
      timer                = ym3438_next_timer(&board->ym);
      if (timer < slice_end)
         slice_end         = timer;

      cycles               = (int)((slice_end - s->now + CPU_CYCLE - 1) / CPU_CYCLE);
      board->slice         = s->now;
      board->running       = true;
      ran                  = M68KRun(cycles);
      board->running       = false;
      s->now              += (UINT64)(ran > 0 ? ran : 1) * CPU_CYCLE;

      run_uart(board, s->now);
   }
   /* All of them were for a time in this frame */
   s->queued               = 0;
}

/* The rates of the chips become that of the output, with what is between their samples */
static void mix_stream(model1_sound_t *board, unsigned chip, INT32 (*mix)[2], unsigned frames)
{
   model1_sound_stream_t *s = &board->streams[chip];
   const UINT32 length      = periods[chip] * OUTPUT_RATE;       /* of a sample, in ticks / 44100 */
   const UINT32 scale       = (UINT32)(((UINT64)1 << 46) / length);
   const INT32 level        = chip ? PCM_LEVEL : YM_LEVEL;
   const INT32 *left        = s->samples[0];
   const INT32 *right       = s->samples[1];
   UINT32 part              = s->part;
   unsigned at              = 0;
   unsigned i;

   generate(board, chip, s->first + (part + (UINT64)TICKS * frames) / length + 2);
   for (i = 0; i < frames; i++)
   {
      const INT32 weight    = (INT32)(((UINT64)part * scale) >> 32);

      mix[i][0]            += (left[at] + (((left[at + 1] - left[at]) * weight) >> 14)) * level;
      mix[i][1]            += (right[at] + (((right[at + 1] - right[at]) * weight) >> 14)) * level;
      for (part += TICKS; part >= length; part -= length)
         at++;
   }
   s->part                  = part;
   s->first                += at;
   s->count                -= at;
   memmove(s->samples[0], s->samples[0] + at, s->count * sizeof(INT32));
   memmove(s->samples[1], s->samples[1] + at, s->count * sizeof(INT32));
}

static INLINE INT16 clip(INT32 value)
{
   return (INT16)(value > 32767 ? 32767 : (value < -32768 ? -32768 : value));
}

void model1_sound_run_frame(model1_sound_t *board, INT16 *out, unsigned frames, int volume, bool flip_stereo)
{
   INT32 mix[MODEL1_SOUND_MAX_FRAMES][2];
   const unsigned left     = flip_stereo ? 1 : 0;
   unsigned i;

   if (frames > MODEL1_SOUND_MAX_FRAMES)
      frames               = MODEL1_SOUND_MAX_FRAMES;
   volume                  = volume < 0 ? 0 : (volume > 200 ? 200 : volume);

   M68KSetContext(&board->m68k);
   run_board(board, (board->state.frames + frames) * TICKS / OUTPUT_RATE);
   M68KGetContext(&board->m68k);
   board->state.frames    += frames;

   memset(mix, 0, frames * sizeof(mix[0]));
   for (i = 0; i < MODEL1_SOUND_CHIPS; i++)
      mix_stream(board, i, mix, frames);
   for (i = 0; i < frames; i++)
   {
      /* 7 bits are a fraction */
      out[2 * i + left]    = clip(out[2 * i + left] + (((mix[i][0] >> 7) * volume / 100 + 64) >> 7));
      out[2 * i + 1 - left] = clip(out[2 * i + 1 - left] + (((mix[i][1] >> 7) * volume / 100 + 64) >> 7));
   }
}

/******************************************************************************
 The board
******************************************************************************/

void model1_sound_reset(model1_sound_t *board)
{
   memset(&board->state, 0, sizeof(board->state));
   memset(board->streams, 0, sizeof(board->streams));
   memset(board->ram, 0, sizeof(board->ram));
   M68KSetContext(&board->m68k);
   uart_reset(&board->uart);
   ym3438_reset(&board->ym);
   multipcm_reset(&board->pcm[0]);
   multipcm_reset(&board->pcm[1]);
   set_bank(board, 0, 0);
   set_bank(board, 1, 0);
   M68KReset();
   M68KSetIRQ(0);
   M68KGetContext(&board->m68k);
}

void model1_sound_init(model1_sound_t *board, const UINT8 *rom, const UINT8 *samples1, const UINT8 *samples2,
      void *object, void (*transmit_to)(void *object, UINT8 data))
{
   memset(board, 0, sizeof(*board));
   board->rom         = rom;
   board->samples[0]  = samples1;
   board->samples[1]  = samples2;
   board->object      = object;
   board->transmit    = transmit_to;
   bus_init(&board->bus, board);
   board->bus.read8   = sound_read8;
   board->bus.read16  = sound_read16;
   board->bus.read32  = sound_read32;
   board->bus.write8  = sound_write8;
   board->bus.write16 = sound_write16;
   board->bus.write32 = sound_write32;
   uart_init(&board->uart, board, transmit, check_uart);
   ym3438_init(&board->ym, YM_CLOCK);
   multipcm_init(&board->pcm[0], PCM_RATE);
   multipcm_init(&board->pcm[1], PCM_RATE);
   multipcm_set_page(&board->pcm[0], 0, samples1);
   multipcm_set_page(&board->pcm[1], 0, samples2);
   M68KInit(&board->bus, irq_ack);
   M68KGetContext(&board->m68k);
}

void model1_sound_save_state(model1_sound_t *board, blockfile_t *file)
{
   unsigned i;

   blockfile_new_block(file, "Model 1 Sound", "");
   blockfile_write(file, board->ram, sizeof(board->ram));
   blockfile_write(file, &board->state, sizeof(board->state));
   for (i = 0; i < MODEL1_SOUND_CHIPS; i++)
      blockfile_write(file, &board->streams[i], sizeof(board->streams[i]));
   M68KSetContext(&board->m68k);
   M68KSaveState(file, "Model 1 Sound 68K");
   uart_save_state(&board->uart, file, "Model 1 Sound UART");
   ym3438_save_state(&board->ym, file, "Model 1 Sound YM3438");
   multipcm_save_state(&board->pcm[0], file, "Model 1 Sound PCM 1");
   multipcm_save_state(&board->pcm[1], file, "Model 1 Sound PCM 2");
}

void model1_sound_load_state(model1_sound_t *board, blockfile_t *file)
{
   unsigned i;

   if (!blockfile_find_block(file, "Model 1 Sound"))
   {
      ErrorLog("Unable to load sound board state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, board->ram, sizeof(board->ram));
   blockfile_read(file, &board->state, sizeof(board->state));
   if (board->state.queued > MODEL1_SOUND_QUEUE)
      board->state.queued = 0;
   for (i = 0; i < MODEL1_SOUND_CHIPS; i++)
   {
      model1_sound_stream_t *s = &board->streams[i];

      blockfile_read(file, s, sizeof(*s));
      if (s->count > MODEL1_SOUND_SAMPLES)
         s->count   = 0;
      s->part      %= periods[i] * OUTPUT_RATE;
   }
   set_bank(board, 0, board->state.banks[0]);
   set_bank(board, 1, board->state.banks[1]);
   M68KSetContext(&board->m68k);   /* the context's callbacks are kept */
   M68KLoadState(file, "Model 1 Sound 68K");
   M68KGetContext(&board->m68k);
   uart_load_state(&board->uart, file, "Model 1 Sound UART");
   ym3438_load_state(&board->ym, file, "Model 1 Sound YM3438");
   multipcm_load_state(&board->pcm[0], file, "Model 1 Sound PCM 1");
   multipcm_load_state(&board->pcm[1], file, "Model 1 Sound PCM 2");
}
