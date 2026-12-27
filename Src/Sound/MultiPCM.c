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
 * MultiPCM.c
 *
 * Sega 315-5560 "MultiPCM": see MultiPCM.h.
 *
 * The registers of a voice:
 *
 *    0        pan in the upper half
 *    1        number of the sample. Its header goes to registers 6 to 10.
 *    2, 3     bit 0 of 2 belongs to that number. Pitch: 10 bits from bit 2 of 2 on, and an
 *             octave with a sign in the upper half of 3
 *    4        bit 7: key
 *    5        attenuation in bits 1-7. Bit 0: at once
 *    6        LFO: rate in bits 3-5, depth of the vibrato in 0-2
 *    7        attack rate, first decay rate
 *    8        level where the second decay begins, its rate
 *    9        how much rates go by the pitch, release rate
 *    10       depth of the tremolo
 *
 * The ROM begins with 12 bytes for each sample: the address, bit 22 of which is set if it
 * has 12 bits, where the loop begins, the length (negative), and the registers.
 */

#include <math.h>
#include <string.h>

#include <retro_inline.h>

#include "MultiPCM.h"
#include "OSD/Logger.h"

#define FRACTION    24                /* bits, of a position */
#define BLOCK       64                /* samples that are made in one go */
#define SCALE(value, factor) ((UINT32)(((UINT64)(value) * (factor)) >> 30))
#define LEVEL       12
#define ENVELOPE    16
#define LOUDEST     (0x3FF << ENVELOPE)

enum { ATTACK = 0, DECAY, SUSTAIN, RELEASE };

/******************************************************************************
 Tables
******************************************************************************/

/* How long an attack takes, in ms at 44.1 kHz */
static const double attack_times[64] =
{
   0,       0,       0,       0,       6222.95, 4978.37, 4148.66, 3556.01,
   3111.47, 2489.21, 2074.33, 1778.00, 1555.74, 1244.63, 1037.19, 889.02,
   777.87,  622.31,  518.59,  444.54,  388.93,  311.16,  259.32,  222.27,
   194.47,  155.60,  129.66,  111.16,  97.23,   77.82,   64.85,   55.60,
   48.62,   38.91,   32.43,   27.80,   24.31,   19.46,   16.24,   13.92,
   12.15,   9.75,    8.12,    6.98,    6.08,    4.90,    4.08,    3.49,
   3.04,    2.49,    2.13,    1.90,    1.72,    1.41,    1.18,    1.04,
   0.91,    0.73,    0.59,    0.50,    0.45,    0.45,    0.45,    0.45
};

#define DECAY_TIME  14.32833          /* compared to an attack */
#define LEVEL_TIME  78.2              /* ms from the loudest to the lowest level */

/* All tables are rounded to far less than what they are calculated with, so that they are the
 * same on all machines */
static UINT32 power(double base, double exponent)
{
   return (UINT32)(pow(base, exponent) * (1 << 30) + 0.5);
}

static void make_volumes(multipcm_t *chip)
{
   int level, pan, i;

   for (level = 0; level < 128; level++)
   {
      const double total = level * -24.0 / 64.0;    /* in dB, as those of the pan */

      for (pan = 0; pan < 16; pan++)
      {
         const bool is_left      = pan > 8;
         const int steps         = is_left ? 16 - pan : pan;       /* of 3 dB, away from one side */
         const UINT32 lower      = steps >= 7 ? 0 : power(10.0, (total - steps * 3.0) / 20.0);
         const UINT32 upper      = pan == 8 ? 0 : power(10.0, total / 20.0);

         chip->left[pan][level]  = is_left ? upper : lower;
         chip->right[pan][level] = is_left ? lower : upper;
      }
   }
   for (i = 0; i < 1024; i++)
      chip->volume[i] = power(10.0, (i - 1024) * 96.0 / 1024.0 / 20.0);
}

static void make_envelopes(multipcm_t *chip)
{
   int i;

   for (i = 4; i < 64; i++)
   {
      chip->attack_steps[i] = (INT32)((0x400 << ENVELOPE) / (attack_times[i] * 44.1));
      chip->decay_steps[i]  = (INT32)((0x400 << ENVELOPE) / (attack_times[i] * DECAY_TIME * 44.1));
   }
   chip->attack_steps[63]   = 0x400 << ENVELOPE;
   chip->level_down         = -(INT32)((0x80 << LEVEL) / (LEVEL_TIME * 44.1));
   chip->level_up           = (INT32)((0x80 << LEVEL) / (LEVEL_TIME * 2 * 44.1));
}

/* The LFO is a triangle */
static void make_lfo(multipcm_t *chip, double rate)
{
   static const double frequencies[8] = { 0.168, 2.019, 3.196, 4.206, 5.215, 5.888, 6.224, 7.066 };
   static const double cents[8]       = { 0.0, 3.378, 5.065, 6.750, 10.114, 20.170, 40.180, 79.307 };
   static const double decibels[8]    = { 0.0, 0.4, 0.8, 1.5, 3.0, 6.0, 12.0, 24.0 };
   int depth, i;

   for (depth = 0; depth < 8; depth++)
   {
      chip->lfo_steps[depth]    = (UINT32)(frequencies[depth] / rate * 4294967296.0 + 0.5);
      for (i = 0; i < 256; i++)
      {
         const int pitch        = i < 64 ? i * 2 : (i < 128 ? 255 - i * 2 : (i < 192 ? 256 - i * 2 : i * 2 - 511));
         const int volume       = i < 128 ? 255 - i * 2 : i * 2 - 256;

         chip->vibrato[depth][i] = power(2.0, cents[depth] * pitch / 128.0 / 1200.0);
         chip->tremolo[depth][i] = power(10.0, -decibels[depth] * volume / 256.0 / 20.0);
      }
   }
}

/******************************************************************************
 Registers
******************************************************************************/

static INLINE UINT32 read_rom(const multipcm_t *chip, UINT32 address)
{
   const UINT8 *page = chip->pages[(address >> 20) & 3];

   return page ? page[address & (MULTIPCM_PAGE - 1)] : 0;
}

static INT32 rate_of(const INT32 *steps, int rate, unsigned value)
{
   int i;

   if (!value)
      return 0;
   if (value == 15)
      return steps[63];
   i = 4 * (int)value + rate;
   return steps[i < 0 ? 0 : (i > 63 ? 63 : i)];
}

static int octave_of(const multipcm_voice_t *v)
{
   return ((v->regs[3] >> 4) ^ 8) - 8;
}

static void set_envelope(const multipcm_t *chip, multipcm_voice_t *v)
{
   const int scaling  = v->regs[9] >> 4;
   const int rate     = scaling == 15 ? 0 : (octave_of(v) + scaling) * 2 + ((v->regs[3] >> 3) & 1);

   v->attack          = rate_of(chip->attack_steps, rate, v->regs[7] >> 4);
   v->decay           = rate_of(chip->decay_steps, rate, v->regs[7] & 15);
   v->sustain         = rate_of(chip->decay_steps, rate, v->regs[8] & 15);
   v->release         = rate_of(chip->decay_steps, rate, v->regs[9] & 15);
   v->decay_end       = (UINT8)(15 - (v->regs[8] >> 4));
}

static void start(const multipcm_t *chip, multipcm_voice_t *v)
{
   v->playing         = 1;
   v->position        = 0;
   v->previous        = 0;
   v->level           = v->target_level << LEVEL;
   v->phase           = ATTACK;
   v->envelope        = (0x3FF - 0x2A0) << ENVELOPE;
   set_envelope(chip, v);
}

static void set_lfo(const multipcm_t *chip, multipcm_voice_t *v, UINT8 data)
{
   if (data)
   {
      v->vibrato_step = chip->lfo_steps[(v->regs[6] >> 3) & 7];
      v->tremolo_step = v->vibrato_step;
   }
}

static void select_sample(const multipcm_t *chip, multipcm_voice_t *v)
{
   const UINT32 header = (v->regs[1] | ((v->regs[2] & 1u) << 8)) * 12;
   UINT32 start_word;
   unsigned i;

   start_word         = (read_rom(chip, header) << 16) | (read_rom(chip, header + 1) << 8) | read_rom(chip, header + 2);
   v->start           = start_word & 0x3FFFFF;
   v->packed          = (start_word >> 22) & 1;
   v->loop            = (read_rom(chip, header + 3) << 8) | read_rom(chip, header + 4);
   v->end             = 0x10000 - ((read_rom(chip, header + 5) << 8) | read_rom(chip, header + 6));
   for (i = 6; i < 11; i++)
      v->regs[i]      = (UINT8)read_rom(chip, header + i + 1);
   v->regs[10]       &= 15;
   set_lfo(chip, v, v->regs[6] | v->regs[10]);
   if (v->playing)
      start(chip, v);
}

/* 1 is a pitch of 0 in octave 1 */
static void set_step(multipcm_voice_t *v)
{
   const UINT32 pitch = ((v->regs[3] & 15u) << 6) | (v->regs[2] >> 2);
   const int octave   = octave_of(v) - 1;

   v->step            = (UINT64)(0x400 + pitch) << (FRACTION - 10);
   v->step            = octave < 0 ? v->step >> -octave : v->step << octave;
}

static void write_voice(const multipcm_t *chip, multipcm_voice_t *v, unsigned reg, UINT8 data)
{
   v->regs[reg] = data;
   switch (reg)
   {
      case 1:
         select_sample(chip, v);
         break;
      case 2:
      case 3:
         set_step(v);
         break;
      case 4:
         if (data & 0x80)
            start(chip, v);
         else if ((v->regs[9] & 15) == 15)
            v->playing = 0;
         else if (v->playing)
            v->phase   = RELEASE;
         break;
      case 5:
         v->target_level  = data >> 1;
         if (data & 1)
            v->level      = v->target_level << LEVEL;
         else
            v->level_step = (v->level >> LEVEL) > v->target_level ? chip->level_down : chip->level_up;
         break;
      case 6:
      case 10:
         set_lfo(chip, v, data);
         break;
      case 7:
      case 8:
      case 9:
         set_envelope(chip, v);
         break;
   }
}

void multipcm_write(multipcm_t *chip, unsigned port, UINT8 data)
{
   multipcm_state_t *s = &chip->state;

   switch (port)
   {
      case 0:
         if (s->voice < MULTIPCM_VOICES && s->address < 11)
            write_voice(chip, &s->voices[s->voice], s->address, data);
         break;
      case 1:
         /* Four groups of seven */
         data    &= 31;
         s->voice = (data & 7) == 7 ? MULTIPCM_VOICES : (UINT32)(data - (data >> 3));
         break;
      case 2:
         s->address = data;
         break;
   }
}

void multipcm_set_page(multipcm_t *chip, unsigned page, const UINT8 *rom)
{
   chip->pages[page & 3] = rom;
}

/******************************************************************************
 Voices
******************************************************************************/

static INLINE UINT32 run_envelope(const multipcm_t *chip, multipcm_voice_t *v)
{
   switch (v->phase)
   {
      case ATTACK:
         v->envelope += (INT32)(((INT64)((0x817 << (ENVELOPE - 1)) - v->envelope) * v->attack) >> 24);
         if (v->envelope >= LOUDEST)
         {
            v->envelope = LOUDEST;
            v->phase    = v->decay >= (0x400 << ENVELOPE) ? SUSTAIN : DECAY;
         }
         break;
      case DECAY:
         v->envelope   -= v->decay;
         if (v->envelope < 0)
            v->envelope = 0;
         if ((v->envelope >> (ENVELOPE + 6)) <= v->decay_end)
            v->phase    = SUSTAIN;
         break;
      case SUSTAIN:
         v->envelope   -= v->sustain;
         if (v->envelope < 0)
            v->envelope = 0;
         break;
      default:
         v->envelope   -= v->release;
         if (v->envelope <= 0)
         {
            v->envelope = 0;
            v->playing  = 0;
         }
         break;
   }
   return chip->volume[v->envelope >> ENVELOPE];
}

static INLINE INT32 read_sample(const multipcm_t *chip, const multipcm_voice_t *v, UINT32 at)
{
   UINT32 address;

   if (!v->packed)
      return (INT16)(read_rom(chip, v->start + at) << 8);
   /* Two in three bytes, whose middle one has the lower bits of the first in its lower half */
   address = v->start + (at >> 1) * 3;
   if (at & 1)
      return (INT16)((read_rom(chip, address + 2) << 8) | (read_rom(chip, address + 1) & 0xF0));
   return (INT16)((read_rom(chip, address) << 8) | ((read_rom(chip, address + 1) & 15) << 4));
}

/* Adds its samples, which have 16 bits below those of the chip */
static void run_voice(const multipcm_t *chip, multipcm_voice_t *v, INT64 (*sum)[2], unsigned count)
{
   const UINT32 *vibrato      = (v->regs[6] & 7) ? chip->vibrato[v->regs[6] & 7] : NULL;
   const UINT32 *tremolo      = (v->regs[10] & 7) ? chip->tremolo[v->regs[10] & 7] : NULL;
   const UINT32 *left_levels  = chip->left[v->regs[0] >> 4];
   const UINT32 *right_levels = chip->right[v->regs[0] >> 4];
   const UINT64 end           = (UINT64)v->end << FRACTION;
   unsigned i;

   for (i = 0; i < count && v->playing; i++)
   {
      const UINT32 at    = (UINT32)(v->position >> FRACTION);
      const INT32 part   = (INT32)(v->position & ((1 << FRACTION) - 1));
      const INT32 now    = read_sample(chip, v, at);
      const UINT32 level = (v->level >> LEVEL) & 0x7F;
      const INT64 value  = (INT64)v->previous * 65536 + (((INT64)(now - v->previous) * part) >> (FRACTION - 16));
      UINT64 step        = v->step;
      UINT32 volume;

      if (vibrato)
      {
         v->vibrato_phase += v->vibrato_step;
         step              = (step * vibrato[v->vibrato_phase >> 24]) >> 30;
      }
      v->position       += step;
      if (at != (UINT32)(v->position >> FRACTION))
         v->previous     = now;
      if (v->position >= end)
         v->position    -= (UINT64)(v->end - v->loop) << FRACTION;

      if ((v->level >> LEVEL) != v->target_level)
         v->level       += (UINT32)v->level_step;
      volume             = run_envelope(chip, v);
      if (tremolo)
      {
         v->tremolo_phase += v->tremolo_step;
         volume            = SCALE(volume, tremolo[v->tremolo_phase >> 24]);
      }
      sum[i][0]         += (value * SCALE(volume, left_levels[level])) >> 30;
      sum[i][1]         += (value * SCALE(volume, right_levels[level])) >> 30;
   }
}

/* What the DAC of the chip can have, with 12 of the 16 bits */
static INLINE INT32 clip(INT64 value)
{
   value = (value + 8) >> 4;
   return (INT32)(value > 32767 * 4096 ? 32767 * 4096 : (value < -32768 * 4096 ? -32768 * 4096 : value));
}

void multipcm_generate(multipcm_t *chip, INT32 *left, INT32 *right, unsigned count)
{
   while (count)
   {
      const unsigned block = count < BLOCK ? count : BLOCK;
      INT64 sum[BLOCK][2];
      unsigned i;

      memset(sum, 0, sizeof(sum));
      for (i = 0; i < MULTIPCM_VOICES; i++)
         if (chip->state.voices[i].playing)
            run_voice(chip, &chip->state.voices[i], sum, block);
      for (i = 0; i < block; i++)
      {
         left[i]  = clip(sum[i][0]);
         right[i] = clip(sum[i][1]);
      }
      left  += block;
      right += block;
      count -= block;
   }
}

/******************************************************************************
 The chip
******************************************************************************/

void multipcm_reset(multipcm_t *chip)
{
   memset(&chip->state, 0, sizeof(chip->state));
}

void multipcm_init(multipcm_t *chip, UINT32 clock)
{
   memset(chip, 0, sizeof(*chip));
   make_volumes(chip);
   make_envelopes(chip);
   make_lfo(chip, (double)clock / MULTIPCM_CLOCKS);
}

void multipcm_save_state(const multipcm_t *chip, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, &chip->state, sizeof(chip->state));
}

void multipcm_load_state(multipcm_t *chip, blockfile_t *file, const char *name)
{
   unsigned i;

   if (!blockfile_find_block(file, name) || !blockfile_read(file, &chip->state, sizeof(chip->state)))
   {
      ErrorLog("Unable to load MultiPCM state. Save state file is corrupt.");
      return;
   }
   for (i = 0; i < MULTIPCM_VOICES; i++)
      if (chip->state.voices[i].envelope < 0 || chip->state.voices[i].envelope > LOUDEST)
         chip->state.voices[i].envelope = 0;
}
