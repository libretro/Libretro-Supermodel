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
 * YM3438.c
 *
 * Yamaha YM3438: see YM3438.h.
 *
 * Registers, those of channels 3 to 5 from 100 on. Of the lower two bits of what is in
 * them, a channel has one of three values, and an operator bits 2 and 3 as well.
 *
 *    22       LFO: bit 3 enables it, bits 0-2 are its rate
 *    24-26    the timers' periods: 10 bits of A, high ones first, 8 of B
 *    27       bits 6-7: other frequencies for the operators of channel 2 (2: timer A
 *             presses its keys, too), bits 4-5 reset the timers, 2-3 have them seen in
 *             the status, 0-1 run them
 *    28       keys: an operator each in bits 4-7, the channel in 0-2
 *    2A-2C    the DAC
 *    30       detune, multiple
 *    40       total level
 *    50       key scaling, attack rate
 *    60       whether the LFO modulates the amplitude, decay rate
 *    70       sustain rate
 *    80       sustain level, release rate
 *    90       the envelope of an SSG: bit 3 enables it, 2 inverts, 1 alternates, 0 holds
 *    A0, A4   frequency. The upper half is written first. A8, AC: channel 2's operators
 *    B0       feedback, algorithm
 *    B4       left, right, how much the LFO modulates amplitude and phase
 */

#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "OSD/Logger.h"
#include "YM3438.h"

#define REG_LFO        0x22
#define REG_TIMER_A    0x24
#define REG_TIMER_B    0x26
#define REG_MODE       0x27
#define REG_KEYS       0x28
#define REG_DAC        0x2A
#define REG_DAC_ENABLE 0x2B
#define REG_DAC_LOW    0x2C
#define REG_LATCH      0xB8            /* there are none here: what is written to A4 and AC */

#define STATUS_BUSY    0x80
#define PREPARE_AFTER  4096            /* samples, to notice that a channel has faded */

#define KEY_WRITTEN    1               /* key_sources */
#define KEY_TIMER      4

/* The registers of the operators, in the order that they are connected in */
static const UINT8 operator_offsets[YM3438_OPERATORS] = { 0, 8, 4, 12 };

/******************************************************************************
 What the registers say
******************************************************************************/

/* The channel's first register */
static INLINE unsigned channel_offset(unsigned channel)
{
   return channel < 3 ? channel : 0x100 + channel - 3;
}

static INLINE unsigned frequency_at(const UINT8 *regs, unsigned low, unsigned high)
{
   return ((regs[high] & 0x3Fu) << 8) | regs[low];
}

/* What the LFO adds to a frequency. By how much it does, and where the LFO is, that is
 * a sum of two shifts. */
static INT32 vibrato(unsigned frequency, unsigned depth, INT32 lfo)
{
   static const UINT8 shifts[8][8] =
   {
      { 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77 },
      { 0x77, 0x77, 0x77, 0x77, 0x72, 0x72, 0x72, 0x72 },
      { 0x77, 0x77, 0x77, 0x72, 0x72, 0x72, 0x17, 0x17 },
      { 0x77, 0x77, 0x72, 0x72, 0x17, 0x17, 0x12, 0x12 },
      { 0x77, 0x77, 0x72, 0x17, 0x17, 0x17, 0x12, 0x07 },
      { 0x77, 0x77, 0x17, 0x12, 0x07, 0x07, 0x02, 0x01 },
      { 0x77, 0x77, 0x17, 0x12, 0x07, 0x07, 0x02, 0x01 },
      { 0x77, 0x77, 0x17, 0x12, 0x07, 0x07, 0x02, 0x01 }
   };
   const unsigned both = shifts[depth][lfo < 0 ? -lfo : lfo];
   INT32 value         = (INT32)((frequency >> (both & 15)) + (frequency >> (both >> 4)));

   if (depth > 5)
      value <<= depth - 5;
   value >>= 2;
   return lfo < 0 ? -value : value;
}

static UINT32 phase_step(const ym3438_setting_t *o, unsigned depth, INT32 lfo)
{
   UINT32 number = (o->frequency & 0x7FF) << 1;
   UINT32 step;

   if (depth)
      number     = (number + (UINT32)vibrato((o->frequency >> 4) & 0x7F, depth, lfo)) & 0xFFF;
   step          = (number << (o->frequency >> 11)) >> 2;
   step          = (step + (UINT32)o->detune) & 0x1FFFF;
   return (step * o->multiple) >> 1;
}

static void set_up(ym3438_t *chip, unsigned channel, unsigned index)
{
   const UINT8 *regs    = chip->state.regs;
   const unsigned c     = channel_offset(channel);
   const UINT8 *r       = &regs[c + operator_offsets[index]];
   ym3438_setting_t *o  = &chip->settings[channel][index];
   unsigned key, scaling;

   o->frequency         = frequency_at(regs, c + 0xA0, c + 0xA4);
   if (channel == 2 && (regs[REG_MODE] & 0xC0) && index != 3)
   {
      static const UINT8 others[3] = { 1, 2, 0 };

      o->frequency      = frequency_at(regs, 0xA8u + others[index], 0xACu + others[index]);
   }
   /* The upper bits of the frequency */
   key                  = ((o->frequency >> 10) & 15) << 1;
   key                 |= (0xFE80u >> ((o->frequency >> 7) & 15)) & 1;
   o->detune            = ym_detune((r[0x30] >> 4) & 7, key);
   o->multiple          = (r[0x30] & 15) ? (r[0x30] & 15) * 2u : 1;
   o->modulated         = (regs[REG_LFO] & 8) && (regs[c + 0xB4] & 7);
   if (!o->modulated)
      o->step           = phase_step(o, regs[c + 0xB4] & 7, 0);
   o->total_level       = (r[0x40] & 0x7Fu) << 3;
   o->sustain           = r[0x80] >> 4;
   o->sustain           = (o->sustain | ((o->sustain + 1) & 0x10)) << 5;
   scaling              = key >> ((r[0x50] >> 6) ^ 3);
   o->rates[YM_ATTACK]     = ym_envelope_rate((r[0x50] & 31) * 2u, scaling);
   o->rates[YM_DECAY]      = ym_envelope_rate((r[0x60] & 31) * 2u, scaling);
   o->rates[YM_SUSTAIN]    = ym_envelope_rate((r[0x70] & 31) * 2u, scaling);
   o->rates[YM_RELEASE]    = ym_envelope_rate((r[0x80] & 15) * 4u + 2, scaling);
}

/******************************************************************************
 Operators
******************************************************************************/

static void start_attack(ym3438_operator_t *op, const ym3438_setting_t *o)
{
   op->envelope       = YM_ATTACK;
   if (o->rates[YM_ATTACK] >= 62)
      op->attenuation = 0;
}

static void key_changed(ym3438_operator_t *op, const ym3438_setting_t *o, unsigned ssg)
{
   op->key ^= 1;
   if (op->key)
   {
      if (op->envelope == YM_ATTACK)
         return;
      op->inverted       = (ssg & 0x0C) == 0x0C;
      op->phase          = 0;
      start_attack(op, o);
   }
   else if (op->envelope != YM_RELEASE)
   {
      op->envelope       = YM_RELEASE;
      if (op->inverted)
         op->attenuation = (UINT16)((0x200 - op->attenuation) & YM_ATTENUATION);
      op->inverted       = 0;
   }
}

/* The envelope of an SSG goes on or stops at the middle */
static void clock_ssg(ym3438_operator_t *op, const ym3438_setting_t *o, unsigned ssg)
{
   if (!(op->attenuation & 0x200))
      return;
   if (ssg & 1)
   {
      op->inverted       = (UINT8)(((ssg >> 2) ^ (ssg >> 1)) & 1);
      if (op->envelope != YM_ATTACK)
         op->attenuation = op->inverted ? 0x200 : YM_ATTENUATION;
   }
   else
   {
      op->inverted      ^= (ssg >> 1) & 1;
      if (op->envelope == YM_DECAY || op->envelope == YM_SUSTAIN)
         start_attack(op, o);
      if (!(ssg & 2))
         op->phase       = 0;
   }
   if (op->envelope == YM_RELEASE)
      op->attenuation    = YM_ATTENUATION;
}

/******************************************************************************
 Channels
******************************************************************************/

/* The channels have nothing to do with each other, nor most of an operator with the others. So each does some samples at
 * a time, for as long as no register is written. */
#define BLOCK 64

typedef struct block
{
   UINT32 count;                       /* samples */
   UINT32 envelope_clock;              /* at the first */
   INT32 lfo[BLOCK];                   /* what modulates the phase, -7 to 7 */
   UINT8 lfo_level[BLOCK];             /* what modulates the attenuation */
   UINT32 phases[YM3438_OPERATORS][BLOCK];
   UINT16 levels[YM3438_OPERATORS][BLOCK];
} block_t;

/* 3 is left out: three samples to a clock of the envelopes */
static INLINE UINT32 next_envelope_clock(UINT32 clock)
{
   clock++;
   return clock + ((clock & 3) == 3);
}

/* The attenuation without what modulates it. From YM_SILENT on nothing is heard, as with the highest. */
static INLINE UINT32 level_of(const ym3438_operator_t *op, const ym3438_setting_t *o)
{
   UINT32 level = op->attenuation;

   if (level > YM_SILENT)
      return YM_ATTENUATION;
   if (op->inverted)
      level     = (0x200 - level) & YM_ATTENUATION;
   level       += o->total_level;
   return level > YM_ATTENUATION ? YM_ATTENUATION : level;
}

/* The phase and the envelope of an operator, for each sample as they are after it. @depth: of the vibrato */
static void clock_operator(ym3438_operator_t *op, const ym3438_setting_t *o, unsigned ssg, unsigned depth,
      const block_t *b, UINT32 *phases, UINT16 *levels)
{
   UINT32 clock  = b->envelope_clock;
   UINT32 level;
   UINT32 i;

   if (ssg & 8)
   {
      for (i = 0; i < b->count; i++)
      {
         clock_ssg(op, o, ssg);
         if (!(clock & 3))
            ym_clock_envelope(op, o->rates, o->sustain, clock >> 2, true);
         clock      = next_envelope_clock(clock);
         op->phase += o->modulated ? phase_step(o, depth, b->lfo[i]) : o->step;
         phases[i]  = op->phase >> 10;
         levels[i]  = (UINT16)level_of(op, o);
      }
      return;
   }

   op->inverted  = 0;
   if (o->modulated)
   {
      UINT32 step = 0;
      INT32 lfo   = 8;

      for (i = 0; i < b->count; i++)
      {
         if (lfo != b->lfo[i])
         {
            lfo     = b->lfo[i];
            step    = phase_step(o, depth, lfo);
         }
         op->phase += step;
         phases[i]  = op->phase >> 10;
      }
   }
   else
   {
      const UINT32 phase = op->phase;
      const UINT32 step  = o->step;

      for (i = 0; i < b->count; i++)
         phases[i] = (phase + (i + 1) * step) >> 10;
      op->phase    = phase + b->count * step;
   }

   level = level_of(op, o);
   if (op->envelope == YM_RELEASE && op->attenuation == YM_ATTENUATION)
   {
      for (i = 0; i < b->count; i++)
         levels[i] = (UINT16)level;
      return;
   }
   for (i = 0; i < b->count; i++)
   {
      if (!(clock & 3))
      {
         ym_clock_envelope(op, o->rates, o->sustain, clock >> 2, false);
         level    = level_of(op, o);
      }
      clock       = next_envelope_clock(clock);
      levels[i]   = (UINT16)level;
   }
}

/* The same if nobody wants to know */
static void pass_operator(ym3438_operator_t *op, const ym3438_setting_t *o, unsigned ssg, unsigned depth, const block_t *b)
{
   UINT32 clock  = b->envelope_clock;
   UINT32 i;

   if ((ssg & 8) || o->modulated)
   {
      UINT32 phases[BLOCK];
      UINT16 levels[BLOCK];

      clock_operator(op, o, ssg, depth, b, phases, levels);
      return;
   }
   op->inverted  = 0;
   op->phase    += b->count * o->step;
   if (op->envelope == YM_RELEASE && op->attenuation == YM_ATTENUATION)
      return;
   for (i = 0; i < b->count; i++)
   {
      if (!(clock & 3))
         ym_clock_envelope(op, o->rates, o->sustain, clock >> 2, false);
      clock      = next_envelope_clock(clock);
   }
}

/* What the LFO adds to an attenuation */
static void add_tremolo(const block_t *b, unsigned shift, UINT16 *levels)
{
   UINT32 i;

   for (i = 0; i < b->count; i++)
   {
      const UINT32 level = levels[i] + (((UINT32)b->lfo_level[i] << 1) >> shift);
      levels[i]          = (UINT16)(level > YM_ATTENUATION ? YM_ATTENUATION : level);
   }
}

/* 14 bits each. @inputs: of other operators, whose halves modulate the phase */
static void make_outputs(const UINT32 *phases, const UINT16 *levels, const INT32 *inputs, INT32 *outputs, UINT32 count)
{
   UINT32 i;

   if (inputs)
      for (i = 0; i < count; i++)
         outputs[i] = ym_volume(phases[i] + (UINT32)(inputs[i] >> 1), levels[i]);
   else
      for (i = 0; i < count; i++)
         outputs[i] = ym_volume(phases[i], levels[i]);
}

/* Adds 9 bits for each sample. @heard: false if there is no output of it, whatever it does */
static void run_channel(ym3438_t *chip, unsigned channel, bool heard, block_t *b, INT32 *left, INT32 *right)
{
   /* What goes into operators 1, 2 and 3, by the algorithm, and which of the first three are heard. The inputs: 0
    * nothing, 1 to 3 an operator, 5 the first two, 6 the first and the third, 7 the second and the third. */
   static const UINT8 algorithms[8][4] =
   {
      { 1, 2, 3, 0 }, { 0, 5, 3, 0 }, { 0, 2, 6, 0 }, { 1, 0, 7, 0 },
      { 1, 0, 3, 2 }, { 1, 1, 1, 6 }, { 1, 0, 0, 6 }, { 0, 0, 0, 7 }
   };
   const UINT8 *r            = &chip->state.regs[channel_offset(channel)];
   ym3438_operator_t *op     = chip->state.operators[channel];
   const ym3438_setting_t *o = chip->settings[channel];
   INT16 *feedback           = chip->state.feedback[channel];
   const UINT8 *algorithm    = algorithms[r[0xB0] & 7];
   const unsigned amount     = (r[0xB0] >> 3) & 7;
   const unsigned depth      = r[0xB4] & 7;
   const unsigned shift      = (1 << (((r[0xB4] >> 4) & 3) ^ 3)) - 1;
   const UINT32 count        = b->count;
   INT32 outputs[3][BLOCK];
   INT32 sums[BLOCK];
   INT32 values[BLOCK];
   UINT32 i, k;

   if (!heard)
   {
      for (k = 0; k < YM3438_OPERATORS; k++)
         pass_operator(&op[k], &o[k], r[operator_offsets[k] + 0x90], depth, b);
      feedback[0]    = feedback[count > 1 ? 2 : 1];
      feedback[1]    = feedback[2];
      return;
   }
   for (k = 0; k < YM3438_OPERATORS; k++)
   {
      clock_operator(&op[k], &o[k], r[operator_offsets[k] + 0x90], depth, b, b->phases[k], b->levels[k]);
      if (r[operator_offsets[k] + 0x60] & 0x80)
         add_tremolo(b, shift, b->levels[k]);
   }

   /* The first one goes into itself */
   {
      INT32 older = feedback[0], old = feedback[1], last = feedback[2];

      for (i = 0; i < count; i++)
      {
         older         = old;
         old           = last;
         last          = ym_volume(b->phases[0][i] + (UINT32)(amount ? (older + old) >> (10 - amount) : 0), b->levels[0][i]);
         outputs[0][i] = last;
      }
      feedback[0]      = (INT16)older;
      feedback[1]      = (INT16)old;
      feedback[2]      = (INT16)last;
   }
   if (!(r[0xB4] & 0xC0))
      return;

   for (k = 1; k < YM3438_OPERATORS; k++)
   {
      const unsigned from = algorithm[k - 1];
      const INT32 *inputs = !from ? NULL : from < 4 ? outputs[from - 1] : sums;

      if (from > 4)
      {
         const INT32 *one = outputs[from == 7 ? 1 : 0];
         const INT32 *two = outputs[from == 5 ? 1 : 2];

         for (i = 0; i < count; i++)
            sums[i]       = one[i] + two[i];
      }
      make_outputs(b->phases[k], b->levels[k], inputs, k == 3 ? values : outputs[k], count);
   }
   for (i = 0; i < count; i++)
      values[i]      >>= 5;
   for (k = 0; k < 3; k++)
   {
      if (algorithm[3] & (1 << k))
      {
         for (i = 0; i < count; i++)
         {
            const INT32 value = values[i] + (outputs[k][i] >> 5);
            values[i]         = value > 256 ? 256 : (value < -257 ? -257 : value);
         }
      }
   }
   if (r[0xB4] & 0x80)
      for (i = 0; i < count; i++)
         left[i]       += values[i];
   if (r[0xB4] & 0x40)
      for (i = 0; i < count; i++)
         right[i]      += values[i];
}

/* Keys are only seen here, and whether a channel can be heard */
static void prepare(ym3438_t *chip)
{
   ym3438_state_t *s = &chip->state;
   unsigned channel, i;

   s->active         = 0;
   for (channel = 0; channel < YM3438_CHANNELS; channel++)
   {
      for (i = 0; i < YM3438_OPERATORS; i++)
      {
         ym3438_operator_t *op = &s->operators[channel][i];

         set_up(chip, channel, i);
         if ((op->key_sources != 0) != op->key)
            key_changed(op, &chip->settings[channel][i], s->regs[channel_offset(channel) + operator_offsets[i] + 0x90]);
         op->key_sources      &= ~KEY_TIMER;
         if (op->envelope != YM_RELEASE || op->attenuation < YM_SILENT)
            s->active         |= 1 << channel;
      }
   }
   s->modified       = 0;
   s->since_prepared = 0;
}

/* Returns what modulates the phase, -7 to 7 */
static INT32 clock_lfo(ym3438_state_t *s)
{
   static const UINT8 periods[8] = { 109, 78, 72, 68, 63, 45, 9, 6 };
   unsigned within;
   INT32 value;

   if (!(s->regs[REG_LFO] & 8))
   {
      s->lfo_clock  = 0;
      s->lfo_level  = 0x3F;
      return 0;
   }
   within           = s->lfo_clock++ & 0xFF;
   if (within >= periods[s->regs[REG_LFO] & 7])
      s->lfo_clock += 0x101 - within;
   s->lfo_level     = (UINT8)((s->lfo_clock >> 8) & 0x3F);
   if (!(s->lfo_clock & 0x4000))
      s->lfo_level ^= 0x3F;
   value            = (INT32)((s->lfo_clock >> 10) & 7);
   if (s->lfo_clock & 0x2000)
      value        ^= 7;
   return (s->lfo_clock & 0x4000) ? -value : value;
}

/* Up to BLOCK samples, without a write between them. Returns how many. */
static UINT32 generate_block(ym3438_t *chip, INT32 *left, INT32 *right, unsigned most)
{
   ym3438_state_t *s = &chip->state;
   INT32 l = 0, r = 0;
   unsigned channels, channel;
   block_t b;
   UINT32 i;

   if (s->modified || s->since_prepared >= PREPARE_AFTER)
   {
      /* It counts from the sample after this one */
      prepare(chip);
      b.count            = MIN(most, BLOCK);
      s->since_prepared  = b.count - 1;
   }
   else
   {
      b.count            = MIN(MIN(most, BLOCK), PREPARE_AFTER - s->since_prepared);
      s->since_prepared += b.count;
   }
   s->clocks             = (UINT8)(s->clocks + b.count);

   b.envelope_clock      = next_envelope_clock(s->envelope_clock);
   for (i = 0; i < b.count; i++)
      s->envelope_clock  = next_envelope_clock(s->envelope_clock);
   for (i = 0; i < b.count; i++)
   {
      b.lfo[i]           = clock_lfo(s);
      b.lfo_level[i]     = s->lfo_level;
   }

   channels = s->active;
   if (s->dac_enabled)
   {
      const INT32 dac = (s->dac & 0x1FF) - ((s->dac & 0x100) << 1);

      channels &= 0x1F;
      if (s->regs[0x1B6] & 0x80)
         l      = dac;
      if (s->regs[0x1B6] & 0x40)
         r      = dac;
   }
   for (i = 0; i < b.count; i++)
   {
      left[i]   = l;
      right[i]  = r;
   }
   for (channel = 0; channel < YM3438_CHANNELS; channel++)
      run_channel(chip, channel, (channels & (1 << channel)) != 0, &b, left, right);
   return b.count;
}

void ym3438_generate(ym3438_t *chip, INT32 *left, INT32 *right, unsigned count)
{
   while (count)
   {
      const UINT32 made = generate_block(chip, left, right, count);

      left  += made;
      right += made;
      count -= made;
   }
}

/******************************************************************************
 Timers and registers
******************************************************************************/

static void set_timer(ym3438_t *chip, unsigned timer, bool running, UINT32 less, UINT64 now)
{
   ym3438_state_t *s = &chip->state;

   if (running && !s->timer_running[timer])
   {
      const UINT32 period = timer ? 16u * (256 - s->regs[REG_TIMER_B])
            : 1024u - ((s->regs[REG_TIMER_A] << 2) | (s->regs[REG_TIMER_A + 1] & 3));

      s->timer_end[timer] = now + (UINT64)((period - less) * YM3438_CLOCKS) * chip->clock_ticks;
   }
   else if (!running)
      s->timer_end[timer] = YM3438_NEVER;
   s->timer_running[timer] = running;
}

static void write_mode(ym3438_t *chip, UINT8 data, UINT64 now)
{
   ym3438_state_t *s = &chip->state;

   s->modified       = 1;
   s->regs[REG_MODE] = data;
   s->status        &= ~((data >> 4) & 3);
   /* What timer B counts goes on all the time */
   set_timer(chip, 1, (data & 2) != 0, s->clocks & 15, now);
   set_timer(chip, 0, (data & 1) != 0, 0, now);
}

UINT64 ym3438_next_timer(const ym3438_t *chip)
{
   const UINT64 *end = chip->state.timer_end;

   return end[0] < end[1] ? end[0] : end[1];
}

void ym3438_run_timers(ym3438_t *chip, UINT64 now)
{
   ym3438_state_t *s = &chip->state;

   for (;;)
   {
      const unsigned timer = s->timer_end[0] <= s->timer_end[1] ? 0 : 1;
      const UINT64 end     = s->timer_end[timer];
      const UINT8 mode     = s->regs[REG_MODE];
      unsigned i;

      if (end == YM3438_NEVER || end > now)
         return;
      if (mode & (4 << timer))
         s->status        |= 1 << timer;
      if (!timer && (mode & 0xC0) == 0x80)
      {
         for (i = 0; i < YM3438_OPERATORS; i++)
            s->operators[2][i].key_sources |= KEY_TIMER;
         s->modified       = 1;
      }
      s->timer_running[timer] = 0;
      set_timer(chip, timer, true, 0, end);
   }
}

static void write_keys(ym3438_state_t *s, UINT8 data)
{
   unsigned channel = data & 3;
   unsigned i;

   if (channel == 3)
      return;
   if (data & 4)
      channel      += 3;
   for (i = 0; i < YM3438_OPERATORS; i++)
   {
      UINT8 *sources = &s->operators[channel][i].key_sources;

      *sources       = (UINT8)((*sources & ~KEY_WRITTEN) | ((data >> (4 + i)) & 1));
   }
}

static void write_register(ym3438_t *chip, unsigned reg, UINT8 data, UINT64 now)
{
   ym3438_state_t *s = &chip->state;

   if (reg == REG_MODE)
   {
      write_mode(chip, data, now);
      return;
   }
   s->modified       = 1;
   if ((reg & 0xF0) == 0xA0)
   {
      const unsigned latch = REG_LATCH | ((reg >> 3) & 1);

      if ((reg & 3) == 3)
         return;
      if (reg & 4)
         s->regs[latch]    = data & 0x3F;
      else
      {
         s->regs[reg]      = data;
         s->regs[reg | 4]  = s->regs[latch];
      }
      return;
   }
   if ((reg & 0xF8) == REG_LATCH)
      return;
   s->regs[reg]      = data;
   if (reg == REG_KEYS)
      write_keys(s, data);
}

UINT8 ym3438_read(const ym3438_t *chip, unsigned port, UINT64 now)
{
   if (port & 3)
      return 0;
   return (UINT8)(chip->state.status | (now < chip->state.busy_end ? STATUS_BUSY : 0));
}

void ym3438_write(ym3438_t *chip, unsigned port, UINT8 data, UINT64 now)
{
   ym3438_state_t *s = &chip->state;

   if (!(port & 1))
   {
      s->address     = (UINT16)(((port & 2) << 7) | data);
      return;
   }
   if (((port & 2) != 0) != (s->address >> 8))
      return;
   switch (s->address)
   {
      case REG_DAC:
         s->dac         = (UINT16)((s->dac & 1) | ((data ^ 0x80) << 1));
         break;
      case REG_DAC_ENABLE:
         s->dac_enabled = data >> 7;
         break;
      case REG_DAC_LOW:
         s->dac         = (UINT16)((s->dac & ~1) | ((data >> 3) & 1));
         break;
      default:
         write_register(chip, s->address, data, now);
         break;
   }
   s->busy_end       = now + (UINT64)(32 * 6) * chip->clock_ticks;
}

/******************************************************************************
 The chip
******************************************************************************/

void ym3438_reset(ym3438_t *chip)
{
   ym3438_state_t *s = &chip->state;
   unsigned channel, i;

   memset(s, 0, sizeof(*s));
   s->timer_end[0]   = YM3438_NEVER;
   s->timer_end[1]   = YM3438_NEVER;
   s->modified       = 1;
   for (channel = 0; channel < YM3438_CHANNELS; channel++)
   {
      s->regs[channel_offset(channel) + 0xB4]   = 0xC0;
      for (i = 0; i < YM3438_OPERATORS; i++)
      {
         s->operators[channel][i].attenuation   = YM_ATTENUATION;
         s->operators[channel][i].envelope      = YM_RELEASE;
      }
   }
}

void ym3438_init(ym3438_t *chip, UINT32 clock_ticks)
{
   memset(chip, 0, sizeof(*chip));
   chip->clock_ticks = clock_ticks;
   ym3438_reset(chip);
}

void ym3438_save_state(const ym3438_t *chip, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, &chip->state, sizeof(chip->state));
}

void ym3438_load_state(ym3438_t *chip, blockfile_t *file, const char *name)
{
   unsigned channel, i;

   if (!blockfile_find_block(file, name) || !blockfile_read(file, &chip->state, sizeof(chip->state)))
   {
      ErrorLog("Unable to load YM3438 state. Save state file is corrupt.");
      return;
   }
   for (channel = 0; channel < YM3438_CHANNELS; channel++)
   {
      for (i = 0; i < YM3438_OPERATORS; i++)
      {
         chip->state.operators[channel][i].envelope &= 3;
         chip->state.operators[channel][i].key      &= 1;
         set_up(chip, channel, i);
      }
   }
   chip->state.address &= 0x1FF;
}
