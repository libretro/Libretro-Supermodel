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
 * IRQ.h
 *
 * Model 3 IRQ controller.
 */

#ifndef INCLUDED_IRQ_H
#define INCLUDED_IRQ_H

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Eight IRQs can be masked. The bits above them stand for interrupts that
 * cannot, and which the machine does not see in the state register. */
#define IRQ_MASKABLE 0xFFu

typedef struct irq
{
   unsigned enable;             /* 1 = enabled */
   unsigned state;              /* 1 = pending */
} irq_t;

/* Disables everything and drops what is pending */
void irq_reset(irq_t *irq);

/* Raise and drop the IRQs whose bits are set, and the CPU's IRQ line with them */
void irq_assert(irq_t *irq, unsigned bits);
void irq_deassert(irq_t *irq, unsigned bits);

/* The 8-bit registers */
#define irq_read_enable(irq)        ((UINT8)(irq)->enable)
#define irq_read_state(irq)         ((UINT8)(irq)->state)
#define irq_write_enable(irq, bits) ((irq)->enable = (UINT8)(bits))

void irq_save_state(const irq_t *irq, blockfile_t *file);
void irq_load_state(irq_t *irq, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_IRQ_H */
