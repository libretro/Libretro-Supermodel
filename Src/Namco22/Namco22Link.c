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
 * Namco22Link.c
 *
 * The C139: see Namco22Link.h. Its registers:
 *
 *    0   read: bit 1 something came in, bit 2 nothing is being sent. Written: an interrupt is
 *        acknowledged, and without bit 1 what came in is seen.
 *    1   interrupts that are off: bit 1 for what comes in, bit 2 for what is sent. One that
 *        there was is off after it.
 *    2   bit 0: words of the RAM get bit 1 as their ninth
 *    5   words to be sent, which starts it. When it is done this is 0.
 *    6   where in the ring what comes in goes, and
 *    7   what is sent is
 */

#include <string.h>

#include "Namco22Link.h"

#define IRQ_RECEIVED 2
#define IRQ_SENT     4

void namco22_link_reset(namco22_link_t *link)
{
   memset(link->reg, 0, sizeof(link->reg));
   link->reg[1]   = 0xF;
   link->received = 0;
   link->sending  = 0;
}

UINT16 namco22_link_read_ram(const namco22_link_t *link, unsigned index)
{
   return link->ram[index & (NAMCO22_LINK_WORDS - 1)];
}

void namco22_link_write_ram(namco22_link_t *link, unsigned index, UINT32 data, UINT32 mask)
{
   UINT16 *word = &link->ram[index & (NAMCO22_LINK_WORDS - 1)];

   *word = (UINT16)((*word & ~(mask & 0x1FF)) | (data & mask & 0x1FF));
   if ((link->reg[2] & 1) && (mask & 0xFF))
      *word = (UINT16)((*word & 0xFF) | (link->reg[2] & 2) << 7);
}

UINT16 namco22_link_read(const namco22_link_t *link, unsigned reg)
{
   reg &= 7;
   if (reg == 0)
      return (UINT16)((link->received ? 2 : 0) | (link->sending ? 0 : 4));
   if (reg == 5 && !link->sending)
      return 0;
   return link->reg[reg];
}

void namco22_link_write(namco22_link_t *link, unsigned reg, UINT32 data, UINT32 mask)
{
   reg &= 7;
   link->reg[reg] = (UINT16)((link->reg[reg] & ~mask) | (data & mask));
   if (reg == 0)
   {
      if (!(link->reg[0] & 2))
         link->received = 0;
   }
   else if (reg == 1)
      link->reg[1] &= 0xF;
   else if (reg == 5 && (link->reg[5] & 0x1FF) && !link->sending)
      link->sending = 1;
}

bool namco22_link_run(namco22_link_t *link, bool irq_enabled)
{
   unsigned causes = 0;

   if (link->sending)
      link->sending--;
   if (link->received)
      causes |= IRQ_RECEIVED;
   if (!link->sending)
      causes |= IRQ_SENT;
   causes &= ~(unsigned)link->reg[1];
   if (!causes || !irq_enabled)
      return false;
   link->reg[1] |= (UINT16)causes;
   return true;
}

void namco22_link_save_state(const namco22_link_t *link, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 22 Link", "");
   blockfile_write(file, link, sizeof(*link));
}

void namco22_link_load_state(namco22_link_t *link, blockfile_t *file)
{
   if (blockfile_find_block(file, "Namco System 22 Link"))
      blockfile_read(file, link, sizeof(*link));
}
