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
 * MB86233.h
 *
 * Fujitsu MB86233 and MB86234, the "TGP": the coprocessor of the Sega Model 1, 2
 * and 2A.
 *
 * The instructions are those of MAME's mb86233 (Olivier Galibert), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Olivier
 * Galibert, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * All memory consists of 32-bit words, with an address for each. There are two
 * banks of RAM in the chip, at 000-0FF and 200-3FF. The Model 1 has its FIFOs in the
 * rest of the data space, and the Model 2 nothing: it reads as 0.
 *
 * A cycle is a third of a clock. Instructions take one, those that calculate with
 * floating point two.
 *
 * Not emulated:
 *
 *  - Fixed point, interrupts and the stack, which no program uses.
 *  - The denormals, NaNs and infinities of IEEE floats that the chip does not have
 *    either are only partly avoided: an exponent of 255 is taken as the largest
 *    number there is, and 0 / 0 as 0.
 */

#ifndef INCLUDED_MB86233_H
#define INCLUDED_MB86233_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MB86233_RAM_WORDS 0x400
#define MB86233_PROGRAM_WORDS 0x1000
#define MB86233_UNKNOWN   0xFF

/* What is around the chip */
typedef struct mb86233_ports
{
   void *object;                    /* what the handlers are called with */
   UINT32 (*read_io)(void *object, UINT32 addr);               /* 16 bits of address */
   void (*write_io)(void *object, UINT32 addr, UINT32 data);
   UINT32 (*read_port)(void *object, UINT32 port);             /* 0 to 15 */
   void (*write_port)(void *object, UINT32 port, UINT32 data);
   /* The data space but for the RAM in the chip. NULL if there is nothing. */
   UINT32 (*read_data)(void *object, UINT32 addr);
   void (*write_data)(void *object, UINT32 addr, UINT32 data);
} mb86233_ports_t;

typedef struct mb86233
{
   const mb86233_ports_t *ports;
   const UINT32 *program;
   UINT32 program_words;

   UINT32 st;                       /* status */
   UINT32 a, b, d, p;
   UINT32 ram[MB86233_RAM_WORDS];
   UINT16 ppc;                      /* the instruction being executed */
   UINT16 pc;
   UINT16 b0, b1;                   /* bases, */
   UINT16 x0, x1;                   /* indices */
   UINT16 i0, i1;                   /* and increments of addresses */
   UINT16 index_mask;               /* for circular buffers */
   UINT16 callers[4];
   UINT16 sp;
   UINT16 irq_mask;
   UINT16 mode;
   UINT8 repeat;                    /* how often the next instruction is executed */
   UINT8 rpc;
   UINT8 c0, c1;                    /* loop counters: at 1 the loop ends */
   UINT8 shift;

   int icount;
   int requested;                   /* by mb86233_run(), what was given up not included */
   bool stalled;
   bool inputs[4];                  /* pins that branches test */
   UINT8 kinds[MB86233_PROGRAM_WORDS];    /* of the instructions, or MB86233_UNKNOWN until they are executed */
} mb86233_t;

/* @program has to stay there, and has up to MB86233_PROGRAM_WORDS. Past the end of it instructions are 0. */
void mb86233_init(mb86233_t *tgp, const mb86233_ports_t *ports, const UINT32 *program, UINT32 program_words);
/* To be called after the program is written to. A reset and mb86233_load_state() do it for all of it. */
#define mb86233_written(tgp, addr) ((tgp)->kinds[addr] = MB86233_UNKNOWN)
/* The RAM stays as it is */
void mb86233_reset(mb86233_t *tgp);

/* Returns the cycles used: may be one more than asked for */
int mb86233_run(mb86233_t *tgp, int cycles);

/* Within mb86233_run(), the cycles used so far */
#define mb86233_ran(tgp) ((tgp)->requested - (tgp)->icount)

/* For the handlers that read: there is nothing to be read now. The instruction is
 * executed again in the next run. */
#define mb86233_stall(tgp) ((tgp)->stalled = true)
/* For those that write: this is the last instruction of this run */
#define mb86233_end_run(tgp) do { (tgp)->requested -= (tgp)->icount; (tgp)->icount = 0; } while (0)

/* @name: the block's */
void mb86233_save_state(const mb86233_t *tgp, blockfile_t *file, const char *name);
void mb86233_load_state(mb86233_t *tgp, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MB86233_H */
