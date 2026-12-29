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
 * M6809.h
 *
 * Motorola MC6809E, with the instructions that it has beside those in its manual.
 *
 * A cycle goes by for each access to memory and for those in which it does nothing, of which the bus is told nothing.
 * IRQ and FIRQ are looked at before each instruction. NMI is taken when it comes, but only once S was loaded.
 *
 * Based on original work by Nathan Woods and John Butler in MAME. Portions Copyright (c) Nathan Woods, used under the
 * BSD 3-Clause License.
 */

#ifndef INCLUDED_M6809_H
#define INCLUDED_M6809_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define M6809_PAGES 16                   /* of 4 KB */

typedef struct m6809_bus
{
   void *object;                         /* what the handlers are called with */
   /* Memory that is read without the handler, NULL where there is one */
   const UINT8 *page[M6809_PAGES];
   UINT8 (*read)(void *object, UINT32 addr);
   void (*write)(void *object, UINT32 addr, UINT8 data);
} m6809_bus_t;

enum m6809_line
{
   M6809_IRQ = 0, M6809_FIRQ, M6809_NMI,
   M6809_LINES
};

typedef struct m6809
{
   /* What a state has comes first */
   UINT16 x, y, u, s;                    /* in the order that opcodes have them */
   UINT16 pc;
   UINT8 a, b, dp, cc;
   UINT8 line[M6809_LINES];
   UINT8 nmi;                            /* one has come */
   UINT8 nmi_enabled;
   UINT8 runs_away;                      /* it only reads one address after the other, until a reset */
   UINT8 in_reset;
   UINT8 waits;                          /* by SYNC or CWAI */
   UINT8 unused;

   const m6809_bus_t *bus;
   int cycles;                           /* of this run */
   UINT16 address;                       /* of the operand */
   UINT8 mode;                           /* and where it is */
} m6809_t;

/* @bus has to stay */
void m6809_init(m6809_t *cpu, const m6809_bus_t *bus);
void m6809_reset(m6809_t *cpu);

/* Returns the cycles used: some more than asked for */
int m6809_run(m6809_t *cpu, int cycles);

/* From handlers too */
void m6809_set_line(m6809_t *cpu, enum m6809_line line, bool state);

/* @name: the block's */
void m6809_save_state(const m6809_t *cpu, blockfile_t *file, const char *name);
void m6809_load_state(m6809_t *cpu, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_M6809_H */
