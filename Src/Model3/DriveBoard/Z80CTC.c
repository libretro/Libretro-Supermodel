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
 * Z80CTC.c
 *
 * The Z80's counter/timer chip.
 */

#include <string.h>

#include "Z80CTC.h"

void z80ctc_reset(z80ctc_t *ctc)
{
   memset(ctc, 0, sizeof(*ctc));
}

void z80ctc_write(z80ctc_t *ctc, unsigned channel, UINT8 data)
{
   z80ctc_channel_t *c = &ctc->channels[channel & (Z80CTC_CHANNELS - 1)];

   if (data & 0x01)
   {
      c->control                   = data;
      c->interrupt_enabled         = (data & 0x80) != 0;
      c->counter_mode              = (data & 0x40) != 0;
      c->prescaler_256             = (data & 0x20) != 0;
      c->trigger_rising            = (data & 0x10) != 0;
      c->manual_trigger            = (data & 0x08) != 0;
      c->waiting_for_time_constant = (data & 0x04) != 0;
      if (data & 0x02)
      {
         c->counter = 0;
         c->running = 0;
      }
   }
   else if (c->waiting_for_time_constant)
   {
      c->time_constant             = data;
      c->counter                   = data ? data : 256;
      c->waiting_for_time_constant = 0;
      c->running                   = !c->manual_trigger;
   }
}

UINT32 z80ctc_frequency(const z80ctc_t *ctc, unsigned channel, UINT32 input_frequency)
{
   UINT64 divider = 1;

   /* a counter counts what the channel before it puts out */
   for (;; channel--)
   {
      const z80ctc_channel_t *c = &ctc->channels[channel];

      if (!c->counter_mode)
      {
         divider *= c->prescaler_256 ? 256 : 16;
         divider *= c->time_constant ? c->time_constant : 256;
         return (UINT32)(input_frequency / divider);
      }
      if (!channel || !c->trigger_rising || !c->counter)
         return 0;
      divider *= c->counter;
   }
}

void z80ctc_save_state(const z80ctc_t *ctc, blockfile_t *file)
{
   blockfile_write(file, ctc->channels, sizeof(ctc->channels));
}

void z80ctc_load_state(z80ctc_t *ctc, blockfile_t *file)
{
   blockfile_read(file, ctc->channels, sizeof(ctc->channels));
}
