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
 * RF5C68.c
 *
 * Ricoh RF5C68: see RF5C68.h.
 *
 * Registers, of the channel that is selected: 0 the volume, 1 the pan, 2 and 3 the step, 4 and 5 where it loops to, 6
 * the page where it starts. Of all: 7 bit 7 that it is on, and the channel in the others if bit 6 is set or else the
 * bank, 8 which channels are off.
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "RF5C68.h"

#define FRACTION 11
#define PAGE     (8 + FRACTION)
#define END      0xFF                    /* in place of a sample */

UINT8 rf5c68_read(const rf5c68_t *chip, unsigned offset)
{
   return offset & 0x1000 ? chip->ram[(unsigned)chip->bank << 12 | (offset & 0xFFF)] : 0;
}

static void write_register(rf5c68_t *chip, unsigned reg, UINT8 data)
{
   rf5c68_channel_t *c = &chip->channels[chip->channel];
   int i;

   switch (reg)
   {
      case 0:
         c->volume = data;
         break;
      case 1:
         c->pan    = data;
         break;
      case 2:
         c->step   = (UINT16)((c->step & 0xFF00) | data);
         break;
      case 3:
         c->step   = (UINT16)((c->step & 0xFF) | data << 8);
         break;
      case 4:
         c->loop   = (UINT16)((c->loop & 0xFF00) | data);
         break;
      case 5:
         c->loop   = (UINT16)((c->loop & 0xFF) | data << 8);
         break;
      case 6:
         c->start  = data;
         if (!c->on)
            c->addr = (UINT32)data << PAGE;
         break;
      case 7:
         chip->on  = data >> 7;
         if (data & 0x40)
            chip->channel = data & 7;
         else
            chip->bank    = data & 15;
         break;
      case 8:
         for (i = 0; i < RF5C68_CHANNELS; i++)
         {
            c     = &chip->channels[i];
            c->on = ~data >> i & 1;
            if (!c->on)
               c->addr = (UINT32)c->start << PAGE;
         }
         break;
   }
}

void rf5c68_write(rf5c68_t *chip, unsigned offset, UINT8 data)
{
   if (offset & 0x1000)
      chip->ram[(unsigned)chip->bank << 12 | (offset & 0xFFF)] = data;
   else
      write_register(chip, offset & 15, data);
}

static void add_channel(const rf5c68_t *chip, rf5c68_channel_t *c, INT32 *left, INT32 *right, unsigned count)
{
   const UINT8 *ram       = chip->ram;
   const INT32 to_left    = (c->pan & 15) * c->volume;
   const INT32 to_right   = (c->pan >> 4) * c->volume;
   const UINT32 step      = c->step;
   UINT32 addr            = c->addr;
   unsigned i;

   for (i = 0; i < count; i++)
   {
      unsigned sample = ram[addr >> FRACTION & 0xFFFF];
      INT32 sign;

      if (sample == END)
      {
         addr   = (UINT32)c->loop << FRACTION;
         sample = ram[c->loop];
         if (sample == END)              /* It stays there, and is not heard */
            break;
      }
      addr     += step;
      /* Without the sign, which is set for those above 0. What is lost of each is before it. */
      sign      = (INT32)(sample >> 7) - 1;
      sample   &= 0x7F;
      left[i]  += (((INT32)sample * to_left >> 5) ^ sign) - sign;
      right[i] += (((INT32)sample * to_right >> 5) ^ sign) - sign;
   }
   c->addr = addr;
}

static void finish(INT32 *out, unsigned count)
{
   unsigned i;

   for (i = 0; i < count; i++)
   {
      const INT32 value = out[i] & ~63;

      out[i] = MAX(-32768, MIN(32767, value));
   }
}

void rf5c68_generate(rf5c68_t *chip, INT32 *left, INT32 *right, unsigned count)
{
   int i;

   memset(left, 0, count * sizeof(*left));
   memset(right, 0, count * sizeof(*right));
   if (!chip->on)
      return;
   for (i = 0; i < RF5C68_CHANNELS; i++)
      if (chip->channels[i].on)
         add_channel(chip, &chip->channels[i], left, right, count);
   finish(left, count);
   finish(right, count);
}

void rf5c68_init(rf5c68_t *chip)
{
   memset(chip, 0, sizeof(*chip));
   memset(chip->ram, END, sizeof(chip->ram));
}

void rf5c68_save_state(const rf5c68_t *chip, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, chip, sizeof(*chip));
}

void rf5c68_load_state(rf5c68_t *chip, blockfile_t *file, const char *name)
{
   if (!blockfile_find_block(file, name))
      return;
   blockfile_read(file, chip, sizeof(*chip));
   chip->channel &= RF5C68_CHANNELS - 1;
   chip->bank    &= 15;
}
