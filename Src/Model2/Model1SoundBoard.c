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
#include "OSD/Audio.h"
#include "OSD/Logger.h"

#define CPU_CYCLE    4                 /* 10 MHz */
#define YM_CLOCK     5                 /* 8 MHz */
#define PCM_RATE     10000000          /* Hz */
#define PCM_CLOCK    4
#define UART_CLOCK   80                /* 500 kHz */
#define SLICE        (16 * UART_CLOCK) /* the time of a bit on the link */
#define YM_PERIOD    (YM3438_CLOCKS * YM_CLOCK)       /* of a sample */
#define PCM_PERIOD   (MULTIPCM_CLOCKS * PCM_CLOCK)

#define IRQ_UART     2

/* The mix is 0.3 of the YM3438 and half of each MultiPCM. A sixth of 9 bits is what the former
 * has, and goes through the resampler with 16 bits below, so that this makes 0.4 of it. */
#define YM_FRACTION  65536
#define YM_LEVEL     4
#define YM_OF        10
#define PCM_LEVEL    1
#define PCM_OF       2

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

/* How many samples a chip has to make for all that begin before @now to be there. Returns
 * where they go to. */
static unsigned claim(model1_sound_queue_t *queue, UINT64 now, unsigned period, unsigned *count)
{
   const UINT64 end  = (now + period - 1) / period;
   const UINT64 have = queue->first + queue->count;
   const UINT64 room = MODEL1_SOUND_SAMPLES - queue->count;
   const unsigned at = (unsigned)queue->count;

   *count            = end <= have ? 0 : (unsigned)(end - have > room ? room : end - have);
   queue->count     += *count;
   return at;
}

static void catch_up_ym(model1_sound_t *board, UINT64 now)
{
   unsigned count;
   const unsigned at = claim(&board->state.ym, now, YM_PERIOD, &count);

   if (count)
      ym3438_generate(&board->ym, board->ym_samples[0] + at, board->ym_samples[1] + at, count);
}

static void catch_up_pcm(model1_sound_t *board, unsigned chip, UINT64 now)
{
   unsigned count;
   const unsigned at = claim(&board->state.pcm[chip], now, PCM_PERIOD, &count);

   if (count)
      multipcm_generate(&board->pcm[chip], board->pcm_samples[chip][0] + at, board->pcm_samples[chip][1] + at, count);
}

/* The boards have banks of two of them */
static void set_pages(multipcm_t *chip, unsigned page, const UINT8 *rom)
{
   multipcm_set_page(chip, page, rom);
   multipcm_set_page(chip, page + 1, rom + MULTIPCM_PAGE);
}

static void set_bank(model1_sound_t *board, unsigned chip, unsigned bank)
{
   board->state.banks[chip] = (UINT8)(bank & 3);
   set_pages(&board->pcm[chip], 2, board->samples[chip] + (bank & 3) * 2 * MULTIPCM_PAGE);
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
         catch_up_pcm(board, a & 0x20000 ? 1 : 0, now);
         multipcm_write(&board->pcm[a & 0x20000 ? 1 : 0], port, data);
         break;
      case 0xD00000:
         catch_up_ym(board, now);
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
   catch_up_pcm(board, chip, time_of(board));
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

   board->frame_start      = s->now;
   board->frame_end        = end;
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
         catch_up_ym(board, s->now);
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

UINT32 model1_sound_time(const model1_sound_t *board)
{
   const UINT64 now = time_of(board);

   if (now <= board->frame_start)
      return 0;
   return now >= board->frame_end ? 65535 : (UINT32)(((now - board->frame_start) << 16) / (board->frame_end - board->frame_start));
}

/* Takes what is in the output from a queue of two channels */
static void take(model1_sound_queue_t *queue, void *left, void *right, unsigned count)
{
   count         = count > queue->count ? (unsigned)queue->count : count;
   queue->first += count;
   queue->count -= count;
   memmove(left, (const UINT8*)left + count * 4, (size_t)queue->count * 4);
   memmove(right, (const UINT8*)right + count * 4, (size_t)queue->count * 4);
}

/* The chips have DACs of their own, which the board mixes */
void model1_sound_run_frame(model1_sound_t *board, INT16 *out, INT32 *mix, unsigned frames,
      int volume, bool flip_stereo)
{
   const INT32 (*ym)[MODEL1_SOUND_SAMPLES]    = (const INT32 (*)[MODEL1_SOUND_SAMPLES])board->ym_samples;
   const INT32 (*pcm1)[MODEL1_SOUND_SAMPLES]  = (const INT32 (*)[MODEL1_SOUND_SAMPLES])board->pcm_samples[0];
   const INT32 (*pcm2)[MODEL1_SOUND_SAMPLES]  = (const INT32 (*)[MODEL1_SOUND_SAMPLES])board->pcm_samples[1];
   const unsigned left = flip_stereo ? 1 : 0;
   INT64 ym_level, pcm_level;
   unsigned taken      = 0;
   unsigned i;

   if (frames > MODEL1_SOUND_MAX_FRAMES)
      frames           = MODEL1_SOUND_MAX_FRAMES;
   volume              = volume < 0 ? 0 : (volume > 200 ? 200 : volume);
   ym_level            = AUDIO_FACTOR(volume * YM_LEVEL, 100 * YM_OF);
   pcm_level           = AUDIO_FACTOR(volume * PCM_LEVEL, 100 * PCM_OF);

   M68KSetContext(&board->m68k);
   run_board(board, (board->state.frames + frames) * PCM_PERIOD);
   M68KGetContext(&board->m68k);
   board->state.frames += frames;

   catch_up_ym(board, board->state.now);
   catch_up_pcm(board, 0, board->state.now);
   catch_up_pcm(board, 1, board->state.now);
   for (i = 0; i < frames; i++)
   {
      INT64 l, r;
      INT32 fm[2];
      unsigned next;

      resampler_get(&board->resampler, fm);
      for (next = resampler_advance(&board->resampler); next; next--, taken++)
         resampler_put(&board->resampler, ym[0][taken] * YM_FRACTION, ym[1][taken] * YM_FRACTION);
      l = fm[0] * ym_level + ((INT64)pcm1[0][i] + pcm2[0][i]) * pcm_level;
      r = fm[1] * ym_level + ((INT64)pcm1[1][i] + pcm2[1][i]) * pcm_level;
      if (mix)
      {
         mix[2 * i + left]     = (INT32)AUDIO_PRODUCT(l);
         mix[2 * i + 1 - left] = (INT32)AUDIO_PRODUCT(r);
      }
      else
      {
         out[2 * i + left]     = AUDIO_OUTPUT(l);
         out[2 * i + 1 - left] = AUDIO_OUTPUT(r);
      }
   }
   take(&board->state.ym, board->ym_samples[0], board->ym_samples[1], taken);
   for (i = 0; i < 2; i++)
      take(&board->state.pcm[i], board->pcm_samples[i][0], board->pcm_samples[i][1], frames);
}

/******************************************************************************
 The board
******************************************************************************/

void model1_sound_reset(model1_sound_t *board)
{
   memset(&board->state, 0, sizeof(board->state));
   board->resampler.phase  = 0;
   board->resampler.newest = 0;
   memset(board->resampler.history, 0, sizeof(board->resampler.history));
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
   board->bus.rom      = rom;
   board->bus.rom_size = rom ? 0x40000 : 0;
   uart_init(&board->uart, board, transmit, check_uart);
   ym3438_init(&board->ym, YM_CLOCK);
   multipcm_init(&board->pcm[0], PCM_RATE);
   multipcm_init(&board->pcm[1], PCM_RATE);
   board->resampler.filter = board->filter;
   board->resampler.rows   = MODEL1_SOUND_YM_ROWS;
   resampler_set_rates(&board->resampler, 56, 45);
   set_pages(&board->pcm[0], 0, samples1);
   set_pages(&board->pcm[1], 0, samples2);
   M68KInit(&board->bus, irq_ack);
   M68KGetContext(&board->m68k);
}

void model1_sound_save_state(model1_sound_t *board, blockfile_t *file)
{
   blockfile_new_block(file, "Model 1 Sound", "");
   blockfile_write(file, board->ram, sizeof(board->ram));
   blockfile_write(file, &board->state, sizeof(board->state));
   blockfile_write(file, board->ym_samples, sizeof(board->ym_samples));
   blockfile_write(file, board->pcm_samples, sizeof(board->pcm_samples));
   blockfile_write(file, board->resampler.history, sizeof(board->resampler.history));
   blockfile_write(file, &board->resampler.newest, sizeof(board->resampler.newest));
   blockfile_write(file, &board->resampler.phase, sizeof(board->resampler.phase));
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
   if (board->state.ym.count > MODEL1_SOUND_SAMPLES)
      board->state.ym.count      = 0;
   for (i = 0; i < 2; i++)
      if (board->state.pcm[i].count > MODEL1_SOUND_SAMPLES)
         board->state.pcm[i].count = 0;
   blockfile_read(file, board->ym_samples, sizeof(board->ym_samples));
   blockfile_read(file, board->pcm_samples, sizeof(board->pcm_samples));
   blockfile_read(file, board->resampler.history, sizeof(board->resampler.history));
   blockfile_read(file, &board->resampler.newest, sizeof(board->resampler.newest));
   blockfile_read(file, &board->resampler.phase, sizeof(board->resampler.phase));
   board->resampler.newest      &= RESAMPLER_TAPS - 1;
   board->resampler.phase       %= board->resampler.to;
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

/******************************************************************************
 Along with another board
******************************************************************************/

void model1_sound_mixer_init(model1_sound_mixer_t *mixer)
{
   memset(mixer, 0, sizeof(*mixer));
   mixer->resampler.filter = mixer->filter;
   mixer->resampler.rows   = MODEL1_SOUND_MIXER_ROWS;
   resampler_set_rates(&mixer->resampler, 3125, MODEL1_SOUND_MIXER_ROWS);
}

void model1_sound_mixer_reset(model1_sound_mixer_t *mixer)
{
   memset(mixer->resampler.history, 0, sizeof(mixer->resampler.history));
   mixer->resampler.newest = 0;
   mixer->resampler.phase  = 0;
}

void model1_sound_mixer_run_frame(model1_sound_mixer_t *mixer, model1_sound_t *board, const INT32 *other, INT16 *out,
      unsigned frames, int volume, bool flip_stereo)
{
   resampler_t *r       = &mixer->resampler;
   /* As many samples as the output takes */
   const unsigned count = (r->phase + frames * r->from) / r->to;
   const INT32 *next    = mixer->samples;
   unsigned i;

   model1_sound_run_frame(board, NULL, mixer->samples, count, volume, flip_stereo);
   for (i = 0; i < frames * 2; i += 2)
   {
      INT32 both[2];
      INT64 left, right;
      unsigned k;

      resampler_get(r, both);
      left       = ((other ? other[i] : (INT64)out[i] * 4096) + both[0]) * AUDIO_FACTOR(1, 1);
      right      = ((other ? other[i + 1] : (INT64)out[i + 1] * 4096) + both[1]) * AUDIO_FACTOR(1, 1);
      out[i]     = AUDIO_OUTPUT(left);
      out[i + 1] = AUDIO_OUTPUT(right);
      for (k = resampler_advance(r); k; k--, next += 2)
         resampler_put(r, next[0], next[1]);
   }
}

void model1_sound_mixer_save_state(const model1_sound_mixer_t *mixer, blockfile_t *file, const char *name)
{
   const resampler_t *r = &mixer->resampler;

   blockfile_new_block(file, name, "");
   blockfile_write(file, r->history, sizeof(r->history));
   blockfile_write(file, &r->newest, sizeof(r->newest));
   blockfile_write(file, &r->phase, sizeof(r->phase));
}

void model1_sound_mixer_load_state(model1_sound_mixer_t *mixer, blockfile_t *file, const char *name)
{
   resampler_t *r = &mixer->resampler;

   if (!blockfile_find_block(file, name))
      return;
   blockfile_read(file, r->history, sizeof(r->history));
   blockfile_read(file, &r->newest, sizeof(r->newest));
   blockfile_read(file, &r->phase, sizeof(r->phase));
   r->newest     &= RESAMPLER_TAPS - 1;
   r->phase      %= r->to;
}
