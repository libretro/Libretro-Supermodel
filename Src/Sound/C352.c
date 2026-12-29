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
 * C352.c
 *
 * Namco C352. See C352.h.
 *
 * Based on original work by R. Belmont and superctr in MAME. Portions Copyright (c)
 * R. Belmont and superctr, used under the BSD 3-Clause License.
 */

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>

#include "C352.h"

/* Registers of a voice */
enum
{
   VOL_FRONT, VOL_REAR,             /* left in the high byte */
   FREQ,
   FLAGS,
   BANK, START, END, LOOP
};

#define FLAG_BUSY      0x8000
#define FLAG_KEY_ON    0x4000
#define FLAG_KEY_OFF   0x2000
#define FLAG_LOOPED    0x0800
#define FLAG_INVERT_RL 0x0200
#define FLAG_INVERT_FL 0x0100
#define FLAG_INVERT_R  0x0080       /* front and rear */
#define FLAG_BACKWARDS 0x0040       /* where a loop that turns around goes now */
#define FLAG_LINK      0x0020       /* the loop is in another bank */
#define FLAG_NOISE     0x0010
#define FLAG_MULAW     0x0008
#define FLAG_DIRECT    0x0004       /* nothing between samples */
#define FLAG_LOOP      0x0002
#define FLAG_REVERSE   0x0001

#define MAX_BLOCK 64                /* frames that are added up at once */

static void fetch_sample(c352_t *chip, c352_voice_t *v)
{
   UINT32 flags = v->reg[FLAGS];
   const UINT32 pos = v->pos & 0xFFFF;
   UINT8 data;

   v->last_sample = v->sample;
   if (flags & FLAG_NOISE)
   {
      chip->random = (UINT16)((chip->random >> 1) ^ (chip->random & 1 ? 0xFFF6 : 0));
      v->sample    = (INT16)chip->random;
      return;
   }

   v->pos   &= 0xFFFFFF;
   data      = v->pos < chip->rom_size ? chip->rom[v->pos] : 0;
   v->sample = flags & FLAG_MULAW ? chip->mulaw[data] : (INT16)((INT8)data * 256);

   if ((flags & (FLAG_LOOP | FLAG_REVERSE)) == (FLAG_LOOP | FLAG_REVERSE))
   {
      if ((flags & FLAG_BACKWARDS) && pos == v->reg[LOOP])
         flags &= ~(UINT32)FLAG_BACKWARDS;
      else if (!(flags & FLAG_BACKWARDS) && pos == v->reg[END])
         flags |= FLAG_BACKWARDS;
      v->pos += flags & FLAG_BACKWARDS ? 0xFFFFFFFF : 1;
   }
   else if (pos != v->reg[END])
      v->pos += flags & FLAG_REVERSE ? 0xFFFFFFFF : 1;
   else if (flags & FLAG_LOOP)
   {
      v->pos  = flags & FLAG_LINK ? (UINT32)v->reg[START] << 16 : v->pos & 0xFF0000;
      v->pos |= v->reg[LOOP];
      flags  |= FLAG_LOOPED;
   }
   else
   {
      flags     = (flags | FLAG_KEY_OFF) & ~(UINT32)FLAG_BUSY;
      v->sample = 0;
   }
   v->reg[FLAGS] = (UINT16)flags;
}

static INLINE void ramp_volume(c352_voice_t *v, unsigned output, UINT32 target)
{
   target &= 0xFF;
   if (v->volume[output] > target)
      v->volume[output]--;
   else if (v->volume[output] < target)
      v->volume[output]++;
}

static INLINE void add_voice(c352_t *chip, c352_voice_t *v, INT32 *sum)
{
   const UINT32 next = v->counter + v->reg[FREQ];
   UINT32 flags;
   int sample;

   if (next & 0x10000)
      fetch_sample(chip, v);
   if ((next ^ v->counter) & 0x18000)
   {
      ramp_volume(v, 0, v->reg[VOL_FRONT] >> 8);
      ramp_volume(v, 1, v->reg[VOL_FRONT]);
      ramp_volume(v, 2, v->reg[VOL_REAR] >> 8);
      ramp_volume(v, 3, v->reg[VOL_REAR]);
   }
   v->counter = next & 0xFFFF;
   flags      = v->reg[FLAGS];
   sample     = v->sample;
   if (!(flags & FLAG_DIRECT))
      sample  = (INT16)(v->last_sample
            + (INT32)((v->counter * (UINT32)(v->sample - v->last_sample)) >> 16));

   sum[0] += ((flags & FLAG_INVERT_FL ? -sample : sample) * v->volume[0]) >> 8;
   sum[1] += ((flags & FLAG_INVERT_R  ? -sample : sample) * v->volume[1]) >> 8;
   sum[2] += ((flags & (chip->rear_as_front ? FLAG_INVERT_FL : FLAG_INVERT_RL) ? -sample : sample) * v->volume[2]) >> 8;
   sum[3] += ((flags & FLAG_INVERT_R  ? -sample : sample) * v->volume[3]) >> 8;
}

void c352_render(c352_t *chip, INT16 *out, unsigned frames)
{
   INT32 sums[MAX_BLOCK * C352_OUTPUTS];

   while (frames)
   {
      const unsigned block = frames < MAX_BLOCK ? frames : MAX_BLOCK;
      c352_voice_t *noise[C352_VOICES];
      unsigned count = 0;
      unsigned i;
      unsigned k;

      memset(sums, 0, block * C352_OUTPUTS * sizeof(*sums));
      for (i = 0; i < C352_VOICES; i++)
      {
         c352_voice_t *v = &chip->voices[i];
         if (!(v->reg[FLAGS] & FLAG_BUSY))
            continue;
         if (v->reg[FLAGS] & FLAG_NOISE)
            noise[count++] = v;
         else
            for (k = 0; k < block && (v->reg[FLAGS] & FLAG_BUSY); k++)
               add_voice(chip, v, &sums[k * C352_OUTPUTS]);
      }
      /* Those of noise take turns with the random numbers */
      if (count)
         for (k = 0; k < block; k++)
            for (i = 0; i < count; i++)
               add_voice(chip, noise[i], &sums[k * C352_OUTPUTS]);
      for (k = 0; k < block * C352_OUTPUTS; k++)
         out[k] = (INT16)(sums[k] >> 3);
      out    += block * C352_OUTPUTS;
      frames -= block;
   }
}

UINT16 c352_read(const c352_t *chip, unsigned reg)
{
   if (reg < C352_VOICES * 8)
      return chip->voices[reg >> 3].reg[reg & 7];
   return reg == 0x200 ? chip->control : 0;
}

static void change_keys(c352_t *chip)
{
   unsigned i;

   for (i = 0; i < C352_VOICES; i++)
   {
      c352_voice_t *v = &chip->voices[i];

      if (v->reg[FLAGS] & FLAG_KEY_ON)
      {
         v->pos         = (UINT32)v->reg[BANK] << 16 | v->reg[START];
         v->sample      = 0;
         v->last_sample = 0;
         v->counter     = 0xFFFF;
         v->reg[FLAGS]  = (UINT16)((v->reg[FLAGS] | FLAG_BUSY) & ~(FLAG_KEY_ON | FLAG_LOOPED));
         memset(v->volume, 0, sizeof(v->volume));
      }
      if (v->reg[FLAGS] & FLAG_KEY_OFF)
      {
         v->reg[FLAGS] &= (UINT16)~(FLAG_BUSY | FLAG_KEY_OFF);
         v->counter     = 0xFFFF;
      }
   }
}

void c352_write(c352_t *chip, unsigned reg, UINT16 data, UINT16 mask)
{
   if (reg < C352_VOICES * 8)
   {
      UINT16 *r = &chip->voices[reg >> 3].reg[reg & 7];
      *r        = (UINT16)((*r & ~mask) | (data & mask));
   }
   else if (reg == 0x200)
      chip->control = (UINT16)((chip->control & ~mask) | (data & mask));
   else if (reg == 0x202 && mask == 0xFFFF)
      change_keys(chip);
}

void c352_reset(c352_t *chip)
{
   memset(chip->voices, 0, sizeof(chip->voices));
   chip->random  = 0x1234;
   chip->control = 0;
}

void c352_init(c352_t *chip, const UINT8 *rom, UINT32 rom_size)
{
   int value = 0;
   int i;

   memset(chip, 0, sizeof(*chip));
   chip->rom      = rom;
   chip->rom_size = rom_size;
   for (i = 0; i < 128; i++)
   {
      chip->mulaw[i]       = (INT16)(value << 5);
      chip->mulaw[i + 128] = (INT16)(~(value << 5) & ~0x1F);
      value += i < 16 ? 1 : i < 24 ? 2 : i < 48 ? 4 : i < 100 ? 8 : 16;
   }
   c352_reset(chip);
}

void c352_save_state(const c352_t *chip, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, chip, offsetof(c352_t, mulaw));
}

void c352_load_state(c352_t *chip, blockfile_t *file, const char *name)
{
   if (blockfile_find_block(file, name))
      blockfile_read(file, chip, offsetof(c352_t, mulaw));
}
