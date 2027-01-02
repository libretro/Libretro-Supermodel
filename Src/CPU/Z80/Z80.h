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
 * Z80.h
 *
 * Z80 instruction set simulator.
 *
 * Known inaccuracies:
 *
 *  - Interrupts are accepted immediately after EI instruction. In reality,
 *    interrupts become enabled after the instruction following EI. This
 *    feature exists to prevent interrupts from occuring before a RETI
 *    instruction executes in the interrupt handler. Interrupt callbacks
 *    should take care to immediately clear the interrupt line, otherwise,
 *    an improperly timed interrupt may occur right after an EI instruction
 *    but before the service routine has a chance to return.
 *  - HALT instruction is not implemented (it just exits).
 *  - 16-bit words are read as two bytes but these reads may not occur in
 *    the exact same order as the real device. Needs to be checked.
 */

#ifndef INCLUDED_Z80_H
#define INCLUDED_Z80_H

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What an interrupt callback returns in mode 0, where the interrupting device
 * puts an instruction on the bus: one of the RST ones, no other is supported */
#define Z80_INT_RST_00  0xC7
#define Z80_INT_RST_08  0xCF
#define Z80_INT_RST_10  0xD7
#define Z80_INT_RST_18  0xDF
#define Z80_INT_RST_20  0xE7
#define Z80_INT_RST_28  0xEF
#define Z80_INT_RST_30  0xF7
#define Z80_INT_RST_38  0xFF

struct z80;

/* The CPU takes an interrupt. Must clear the line if the interrupt is not to be
 * taken again. Gives what the device puts on the bus: an instruction in mode 0,
 * the low byte of the vector's address in mode 2. */
typedef int (*z80_int_t)(struct z80 *z80);

typedef struct z80
{
   const bus_t *bus;
   z80_int_t int_callback;      /* NULL: interrupts clear the line by themselves */
   struct
   {
      UINT16 bc;
      UINT16 de;
      UINT16 hl;
   } regs[2];                   /* primary and alternate */
   UINT16 af[2];
   UINT16 ir;                   /* interrupt vector (I) and memory refresh (R) */
   UINT16 ix;
   UINT16 iy;
   UINT16 sp;
   UINT16 pc;                   /* not up to date within z80_run */
   UINT8 iff;                   /* interrupt flip flops (bit 1: IFF2, 0: IFF1) */
   UINT8 im;                    /* interrupt mode (0, 1 or 2) */
   int regs_sel;                /* active register set */
   int af_sel;                  /* active AF */
   int ran;                     /* cycles of z80_run() before the access to a port */
   int before;                  /* and what has to be counted with them: 0, but for z80_wait_run() */
   bool halted;                 /* a HALT has ended the run */
   bool nmi_trigger;
   bool int_line;
} z80_t;

void z80_init(z80_t *z80, const bus_t *bus, z80_int_t int_callback);
void z80_reset(z80_t *z80);

/* Runs for at least @cycles, unless the CPU halts. Returns how many it were. */
int z80_run(z80_t *z80, int cycles);

/*
 * A CPU that mostly waits for something from outside, in a loop: see z80_wait_run(). This is not part of a state.
 */
#define Z80_WAIT_MOST 64        /* instructions of a loop */

typedef struct z80_registers
{
   UINT16 main[2][3], af[2], ir, ix, iy, sp, pc;
   UINT8 iff, im, regs_sel, af_sel;
} z80_registers_t;

typedef struct z80_wait
{
   UINT64 clock;                /* cycles that it has run */
   UINT64 until;                /* when what the loop has read from a port can be another */
   bool is_waiting;             /* the loop is known */
   bool is_watched;             /* or it is looked for, */
   bool has_changed;            /* and something was done that ends it */
   bool is_enabled;             /* interrupts are, somewhere in the loop */
   int count;                   /* of its instructions, */
   int at;                      /* and the next one */
   int pause, tries;            /* runs without looking for one, and how often there was none */
   int ends[Z80_WAIT_MOST + 1]; /* cycles of the loop before each */
   z80_registers_t registers[Z80_WAIT_MOST + 1];
} z80_wait_t;

/* The same as z80_run(), but a loop that does nothing, as often as it is run, is not run again until something happens. For
 * that the handlers of the bus have to tell about all that is not reading memory that stays as it is, or writing what is
 * there already: with z80_wait_end(), or for a port that has the same for some cycles with z80_wait_port(). So has anything
 * else that changes the memory, or the CPU, except for its interrupts. */
int z80_wait_run(z80_wait_t *wait, z80_t *z80, int cycles);
void z80_wait_end(z80_wait_t *wait);
/* @cycles: from now on, in which the port that is read gives the same */
void z80_wait_port(z80_wait_t *wait, const z80_t *z80, UINT64 cycles);

#define z80_trigger_nmi(z80)    ((z80)->nmi_trigger = true)
#define z80_set_int(z80, state) ((z80)->int_line = (state))

/* @name: the block's */
void z80_save_state(const z80_t *z80, blockfile_t *file, const char *name);
void z80_load_state(z80_t *z80, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_Z80_H */
