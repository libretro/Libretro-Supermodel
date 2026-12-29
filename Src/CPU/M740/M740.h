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
 * M740.h
 *
 * Mitsubishi M37450, a microcontroller of the 740 family, whose CPU is much like a 6502. Namco's C68 is one with a
 * program of theirs in the ROM in the chip.
 *
 * Every access to memory takes a cycle, and with those that a real one does without need there is one in each cycle.
 * The opcode of the next instruction is read at the end of the one before. Interrupts are seen before each access but
 * for that, and are taken there unless they are masked.
 *
 * In the chip are RAM, ports, the A/D converter and the registers of interrupts. Its timers and serial port are not
 * emulated.
 *
 * Based on original work by Olivier Galibert and R. Belmont in MAME. Portions Copyright (c) Olivier Galibert and
 * R. Belmont, used under the BSD 3-Clause License.
 */

#ifndef INCLUDED_M740_H
#define INCLUDED_M740_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define M740_PORTS 4

/* What is around the chip */
typedef struct m740_bus
{
   void *object;                         /* what the handlers are called with */
   UINT8 (*read)(void *object, UINT32 addr);              /* from 200 on */
   void (*write)(void *object, UINT32 addr, UINT8 data);
   UINT8 (*read_port)(void *object, unsigned port);       /* the pins of 3 to 6 */
   void (*write_port)(void *object, unsigned port, UINT8 data);
   UINT8 (*read_analog)(void *object, unsigned channel);  /* 0 to 7 */
} m740_bus_t;

/* Pins that ask for an interrupt */
enum m740_line
{
   M740_INT1 = 0, M740_INT2, M740_INT3
};

typedef struct m740
{
   /* What a state has comes first */
   UINT64 time;                          /* cycles before this run */
   UINT64 conversion_end;                /* the first cycle that sees it done */
   UINT32 lines;                         /* interrupts that are asked for and enabled, by their vectors */
   UINT16 pc, sp;
   UINT16 vector;                        /* of the last interrupt that waited */
   UINT8 a, x, y, p;
   UINT8 opcode;                         /* the next one */
   UINT8 memory_mode;                    /* T, as it was when that was read */
   UINT8 taken;                          /* an interrupt is, in place of it */
   UINT8 sampled;                        /* there was one before the last access */
   UINT8 in_reset;
   UINT8 state;                          /* it runs, waits for an interrupt, or is stuck */
   UINT8 converts;
   UINT8 analog_control;
   UINT8 request[2], enable[2];          /* of interrupts */
   UINT8 port[M740_PORTS], direction[M740_PORTS];
   UINT8 unused[4];
   UINT8 ram[0x200];                     /* C0 to FF are the registers, and not in here */

   const m740_bus_t *bus;
   int cycles;                           /* of this run */
} m740_t;

/* @bus has to stay */
void m740_init(m740_t *cpu, const m740_bus_t *bus);
/* The RAM stays as it is */
void m740_reset(m740_t *cpu);

/* Returns the cycles used: some more than asked for */
int m740_run(m740_t *cpu, int cycles);

/* From handlers too */
void m740_set_line(m740_t *cpu, enum m740_line line, bool state);

/* @name: the block's */
void m740_save_state(const m740_t *cpu, blockfile_t *file, const char *name);
void m740_load_state(m740_t *cpu, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_M740_H */
