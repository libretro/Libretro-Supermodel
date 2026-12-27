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

#define FRACTION    12                /* bits */
#define ONE         (1 << FRACTION)
#define ENVELOPE    16
#define LOUDEST     (0x3FF << ENVELOPE)
#define LFO         8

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
#define LEVEL_TIME  78.2f             /* ms from the loudest to the lowest level */

static float power(float base, float exponent)
{
   return (float)pow(base, exponent);
}

static INT32 fixed(int bits, float value)
{
   return (INT32)((float)(1 << bits) * value);
}

static void make_volumes(multipcm_t *chip)
{
   int level, pan, i;

   for (level = 0; level < 128; level++)
   {
      const float total = power(10.0f, (float)level * -24.0f / 64.0f / 20.0f) / 4.0f;

      for (pan = 0; pan < 16; pan++)
      {
         float left  = 1.0f;
         float right = 1.0f;

         if (pan == 8)
            left = right = 0.0f;
         else if (pan > 8)
            right = pan == 9 ? 0.0f : power(10.0f, (float)(16 - pan) * -12.0f / 4.0f / 20.0f);
         else if (pan)
            left  = pan == 7 ? 0.0f : power(10.0f, (float)pan * -12.0f / 4.0f / 20.0f);
         chip->left[pan][level]  = fixed(FRACTION, left * total);
         chip->right[pan][level] = fixed(FRACTION, right * total);
      }
   }
   for (i = 0; i < 1024; i++)
      chip->volume[i] = fixed(FRACTION, power(10.0f, -(96.0f - 96.0f * (float)i / 1024.0f) / 20.0f));
}

static void make_envelopes(multipcm_t *chip)
{
   int i;

   for (i = 4; i < 64; i++)
   {
      chip->attack_steps[i] = (INT32)((float)(0x400 << ENVELOPE) / (float)(attack_times[i] * 44100.0 / 1000.0));
      chip->decay_steps[i]  = (INT32)((float)(0x400 << ENVELOPE) / (float)(attack_times[i] * DECAY_TIME * 44100.0 / 1000.0));
   }
   chip->attack_steps[63]   = 0x400 << ENVELOPE;
   chip->level_down         = (INT32)(-(float)(0x80 << FRACTION) / (LEVEL_TIME * 44100.0f / 1000.0f));
   chip->level_up           = (INT32)((float)(0x80 << FRACTION) / (LEVEL_TIME * 2 * 44100.0f / 1000.0f));
}

/* The LFO is a triangle */
static void make_lfo(multipcm_t *chip, float rate)
{
   static const float frequencies[8] = { 0.168f, 2.019f, 3.196f, 4.206f, 5.215f, 5.888f, 6.224f, 7.066f };
   static const float cents[8]       = { 0.0f, 3.378f, 5.065f, 6.750f, 10.114f, 20.170f, 40.180f, 79.307f };
   static const float decibels[8]    = { 0.0f, 0.4f, 0.8f, 1.5f, 3.0f, 6.0f, 12.0f, 24.0f };
   int depth, i;

   for (depth = 0; depth < 8; depth++)
   {
      chip->lfo_steps[depth]    = (UINT32)((float)(1 << LFO) * (frequencies[depth] * 256.0f / rate));
      for (i = 0; i < 256; i++)
      {
         const int pitch        = i < 64 ? i * 2 : (i < 128 ? 255 - i * 2 : (i < 192 ? 256 - i * 2 : i * 2 - 511));
         const int volume       = i < 128 ? 255 - i * 2 : i * 2 - 256;

         chip->vibrato[depth][i] = fixed(LFO, power(2.0f, cents[depth] * (float)pitch / 128.0f / 1200.0f)) << (FRACTION - LFO);
         chip->tremolo[depth][i] = fixed(LFO, power(10.0f, -decibels[depth] * (float)volume / 256.0f / 20.0f)) << (FRACTION - LFO);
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
   v->level           = v->target_level << FRACTION;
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

   v->step            = (0x400 + pitch) << 2;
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
            v->level      = v->target_level << FRACTION;
         else
            v->level_step = (v->level >> FRACTION) > v->target_level ? chip->level_down : chip->level_up;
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

static INLINE INT32 run_envelope(const multipcm_t *chip, multipcm_voice_t *v)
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

/* Adds its samples */
static void run_voice(const multipcm_t *chip, multipcm_voice_t *v, INT32 *left, INT32 *right, unsigned count)
{
   const INT32 *vibrato     = (v->regs[6] & 7) ? chip->vibrato[v->regs[6] & 7] : NULL;
   const INT32 *tremolo     = (v->regs[10] & 7) ? chip->tremolo[v->regs[10] & 7] : NULL;
   const INT32 *left_levels = chip->left[v->regs[0] >> 4];
   const INT32 *right_levels = chip->right[v->regs[0] >> 4];
   unsigned i;

   for (i = 0; i < count && v->playing; i++)
   {
      const UINT32 at   = v->position >> FRACTION;
      const INT32 part  = (INT32)(v->position & (ONE - 1));
      const INT32 now   = read_sample(chip, v, at);
      const UINT32 level = (v->level >> FRACTION) & 0x7F;
      UINT32 step       = v->step;
      INT32 value       = (now * part + v->previous * (ONE - part)) >> FRACTION;

      if (vibrato)
      {
         v->vibrato_phase = (UINT16)(v->vibrato_phase + v->vibrato_step);
         step             = (step * (UINT32)vibrato[v->vibrato_phase >> LFO]) >> FRACTION;
      }
      v->position      += step;
      if (at != (v->position >> FRACTION))
         v->previous    = now;
      if (v->position >= (v->end << FRACTION))
         v->position   -= (v->end - v->loop) << FRACTION;

      if ((v->level >> FRACTION) != v->target_level)
         v->level      += (UINT32)v->level_step;
      if (tremolo)
      {
         v->tremolo_phase = (UINT16)(v->tremolo_phase + v->tremolo_step);
         value            = (value * tremolo[v->tremolo_phase >> LFO]) >> FRACTION;
      }
      value             = (value * run_envelope(chip, v)) >> 10;
      left[i]          += (left_levels[level] * value) >> FRACTION;
      right[i]         += (right_levels[level] * value) >> FRACTION;
   }
}

static INLINE INT32 clip(INT32 value)
{
   return value > 32767 ? 32767 : (value < -32768 ? -32768 : value);
}

void multipcm_generate(multipcm_t *chip, INT32 *left, INT32 *right, unsigned count)
{
   unsigned i;

   memset(left, 0, count * sizeof(*left));
   memset(right, 0, count * sizeof(*right));
   for (i = 0; i < MULTIPCM_VOICES; i++)
      if (chip->state.voices[i].playing)
         run_voice(chip, &chip->state.voices[i], left, right, count);
   for (i = 0; i < count; i++)
   {
      left[i]  = clip(left[i]);
      right[i] = clip(right[i]);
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
   make_lfo(chip, (float)clock / MULTIPCM_CLOCKS);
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
