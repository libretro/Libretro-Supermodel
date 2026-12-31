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
 * C140.c
 *
 * Namco C140: see C140.h.
 *
 * Registers of a voice, 16 for each: 0 the volume at the right, 1 at the left, 2 and 3 the frequency, 4 the bank, 5
 * bit 7 the key, 4 whether it loops, 3 whether it has 8 bits, 6 to B where it starts, ends and loops to.
 * 1F8 is what the timer starts from, 1FA starts it again, and 1FE has it on.
 */

#include <stddef.h>
#include <string.h>

#include <retro_miscellaneous.h>

#include "C140.h"

#define MODE_LOOPS  0x10
#define MODE_8_BITS 0x08
#define MOST        64                   /* frames that are done at once */

static INT32 read_sample(const c140_t *chip, const c140_voice_t *v)
{
   const UINT32 addr = ((UINT32)v->bank << 16) + (UINT32)(v->start + v->pos);
   const UINT32 at   = (addr & 0x300000) >> 1 | (addr & 0x7FFFF);
   const UINT16 word = at < chip->rom_words ? chip->rom[at] : 0;

   return (v->mode & MODE_8_BITS ? chip->expanded[word >> 8] : (INT16)(word & 0xFFF0)) >> 4;
}

/* Adds products of samples with 16 bits below their 12, and volumes of 8 bits */
static void add_voice(c140_t *chip, c140_voice_t *v, const UINT8 *reg, INT64 *mix, unsigned frames)
{
   /* Two steps to a sample */
   const UINT32 step = ((UINT32)reg[2] << 8 | reg[3]) * 2;
   const INT32 left  = reg[1];
   const INT32 right = reg[0];
   unsigned i;

   if (!step)
      return;
   for (i = 0; i < frames; i++)
   {
      const UINT32 fraction = v->fraction + step;
      const INT32 passed    = (INT32)(fraction >> 16);
      INT32 value;

      v->fraction = (UINT16)fraction;
      v->pos     += passed;
      if (v->pos >= v->end - v->start)
      {
         if (!(v->mode & MODE_LOOPS))
         {
            v->key = false;
            return;
         }
         v->pos = v->loop - v->start;
      }
      if (passed)
      {
         v->last       = v->next;
         v->next       = read_sample(chip, v);
         v->difference = v->next - v->last;
      }
      value           = v->difference * (INT32)v->fraction + v->last * 65536;
      mix[i * 2]     += (INT64)value * left;
      mix[i * 2 + 1] += (INT64)value * right;
   }
}

/* In steps of 1/4096 of the 16 bits. A voice has a third of what there is at most: products of 2048 * 65536 * 256. */
static INT32 convert(INT64 sum)
{
   const INT64 value = sum < 0 ? -((384 - sum) / 768) : (sum + 384) / 768;

   return (INT32)MAX(-32768 * 4096, MIN(32767 * 4096, value));
}

void c140_render(c140_t *chip, INT32 *out, unsigned frames)
{
   while (frames)
   {
      const unsigned part = MIN(frames, MOST);
      INT64 mix[MOST * 2];
      unsigned i;

      memset(mix, 0, sizeof(mix));
      for (i = 0; i < C140_VOICES; i++)
         if (chip->voices[i].key)
            add_voice(chip, &chip->voices[i], &chip->reg[i * 16], mix, part);
      for (i = 0; i < part * 2; i++)
         out[i] = convert(mix[i]);
      if (chip->timer >= 0 && (chip->timer -= (INT32)part) <= 0)
      {
         chip->timer     = -1;
         chip->interrupt = true;
      }
      out    += part * 2;
      frames -= part;
   }
}

UINT8 c140_read(const c140_t *chip, unsigned reg)
{
   const UINT8 data = chip->reg[reg &= 0x1FF];

   if (reg < C140_VOICES * 16 && (reg & 15) == 5)
      return (UINT8)((data & 0x3F) | (chip->voices[reg >> 4].key ? 0x40 : 0));
   return reg == 0x1F8 ? (UINT8)(data + 1) : data;
}

static void write_mode(c140_t *chip, unsigned number, UINT8 data)
{
   const UINT8 *reg = &chip->reg[number * 16];
   c140_voice_t *v  = &chip->voices[number];

   if (!(data & 0x80) && !((data & 0x40) && v->key))
   {
      v->key        = false;
      return;
   }
   memset(v, 0, sizeof(*v));
   v->key           = true;
   v->mode          = data;
   v->bank          = reg[4];
   v->start         = reg[6] << 8 | reg[7];
   v->end           = reg[8] << 8 | reg[9];
   v->loop          = reg[10] << 8 | reg[11];
}

void c140_write(c140_t *chip, unsigned reg, UINT8 data)
{
   reg           &= 0x1FF;
   chip->reg[reg] = data;
   if (reg < C140_VOICES * 16)
   {
      if ((reg & 15) == 5)
         write_mode(chip, reg >> 4, data);
   }
   else if (reg == 0x1FA)
   {
      chip->interrupt    = false;
      if (chip->reg[0x1FE] & 1)
         chip->timer     = (chip->reg[0x1F8] + 1) * 2;
   }
   else if (reg == 0x1FE)
   {
      if (!(data & 1))
      {
         chip->interrupt = false;
         chip->timer     = -1;
      }
      else if (chip->timer < 0)
         chip->interrupt = true;
   }
}

void c140_reset(c140_t *chip)
{
   memset(chip, 0, offsetof(c140_t, rom));
   chip->timer = -1;
}

void c140_init(c140_t *chip, const UINT16 *rom, UINT32 rom_words)
{
   int i;

   chip->rom       = rom;
   chip->rom_words = rom_words;
   for (i = 0; i < 0x100; i++)
   {
      const int value  = (i ^ 0x80) - 0x80;
      const int shift  = value & 7;
      const int steps  = (value < 0 ? -(value >> 3) : value >> 3) & 31;
      const int size   = ((0x80 << shift) & 0xFF00) + (steps << (shift ? shift + 3 : 4));
      chip->expanded[i] = (INT16)(value < 0 ? -size : size);
   }
   c140_reset(chip);
}

void c140_save_state(const c140_t *chip, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, chip, offsetof(c140_t, rom));
}

void c140_load_state(c140_t *chip, blockfile_t *file, const char *name)
{
   if (blockfile_find_block(file, name))
      blockfile_read(file, chip, offsetof(c140_t, rom));
}
