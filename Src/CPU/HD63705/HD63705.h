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
 * Hitachi HD63705Z0: a 6805 with a MUL and an address bus of 16 bits. Namco's C65 is one.
 *
 * Its own RAM is at 0040-01BF, and its ROM from there to 1FFF. The registers below that are the bus's, as is the rest:
 * of its ports, timers and converters there is nothing here but the interrupts.
 *
 * Interrupts are taken between instructions while I is off, and cost 11 cycles.
 *
 * Based on original work by Aaron Giles, Vas Crabb and Olivier Galibert in MAME. Portions Copyright (c) them, used
 * under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_HD63705_H
#define INCLUDED_HD63705_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HD63705_ROM_SIZE 0x2000

typedef struct hd63705_bus
{
   void *object;                         /* what the handlers are called with */
   const UINT8 *rom;                     /* HD63705_ROM_SIZE, of which what is below 1C0 is not used */
   UINT8 (*read)(void *object, UINT32 addr);
   void (*write)(void *object, UINT32 addr, UINT8 data);
} hd63705_bus_t;

/* The first ones go first, but NMI is before all */
enum hd63705_line
{
   HD63705_IRQ1 = 0, HD63705_IRQ2, HD63705_ADC, HD63705_TIMER1, HD63705_TIMER2, HD63705_TIMER3, HD63705_PCI, HD63705_SCI,
   HD63705_NMI,
   HD63705_LINES
};

typedef struct hd63705
{
   /* What a state has comes first */
   UINT16 pc, s;
   UINT16 pending;                       /* a bit for each line that came on */
   UINT8 a, x, cc;
   UINT8 irq1;                           /* it is on, until an interrupt is taken */
   UINT8 ram[0x180];

   const hd63705_bus_t *bus;
   int cycles;                           /* of this run */
} hd63705_t;

/* @bus has to stay */
void hd63705_init(hd63705_t *cpu, const hd63705_bus_t *bus);
/* IRQ1 stays as it is */
void hd63705_reset(hd63705_t *cpu);

/* Returns the cycles used, some more than asked for. There is one for four clocks. */
int hd63705_run(hd63705_t *cpu, int cycles);

/* A pulse. That of IRQ1 lasts until an interrupt is taken, and it can't come again before. From handlers too. */
void hd63705_interrupt(hd63705_t *cpu, enum hd63705_line line);

/* @name: the block's */
void hd63705_save_state(const hd63705_t *cpu, blockfile_t *file, const char *name);
void hd63705_load_state(hd63705_t *cpu, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_HD63705_H */
