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
 * IRQ.c
 *
 * Model 3 IRQ controller.
 */

#include "IRQ.h"

#include "CPU/PowerPC/ppc.h"
#include "OSD/Logger.h"

void irq_reset(irq_t *irq)
{
   irq->enable = 0;
   irq->state  = 0;
}

void irq_assert(irq_t *irq, unsigned bits)
{
   irq->state |= bits;
   if (irq->state & (irq->enable | ~IRQ_MASKABLE))
      ppc_set_irq_line(1);
}

void irq_deassert(irq_t *irq, unsigned bits)
{
   irq->state &= ~bits;
   if (!(irq->state & (irq->enable | ~IRQ_MASKABLE)))
      ppc_set_irq_line(0);
}

void irq_save_state(const irq_t *irq, blockfile_t *file)
{
   blockfile_new_block(file, "IRQ", "Src/Model3/IRQ.cpp");
   blockfile_write(file, &irq->enable, sizeof(irq->enable));
   blockfile_write(file, &irq->state, sizeof(irq->state));
}

void irq_load_state(irq_t *irq, blockfile_t *file)
{
   if (!blockfile_find_block(file, "IRQ"))
   {
      ErrorLog("Unable to load IRQ controller state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, &irq->enable, sizeof(irq->enable));
   blockfile_read(file, &irq->state, sizeof(irq->state));
}
