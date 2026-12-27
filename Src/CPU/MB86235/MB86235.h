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
 * MB86235.h
 *
 * Fujitsu MB86235, the "TGPx4": the coprocessor of the Model 2C.
 *
 * How it works is from MAME's interpreter (Angelo Salese, ElSemi, Ville Linde,
 * Matthew Daniels), with the corrections of Supermodel's port of it. Portions
 * Copyright (c) Angelo Salese, ElSemi, Ville Linde and Matthew Daniels, used under
 * the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * The chip has 4 K instructions of 64 bits and two banks of 1 K words of 32 bits, all
 * inside. An instruction has an operation of the ALU, one of the multiplier, or both, and
 * moves one or two words, or it branches. It takes a cycle, a branch up to two more. The
 * instruction after a branch is always executed.
 *
 * Not emulated:
 *
 *  - Interrupts, and the 33rd bit of the FIFOs.
 *  - FLOG, FEA and FES are not used by any game, so that they are only as their names tell.
 */

#ifndef INCLUDED_MB86235_H
#define INCLUDED_MB86235_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MB86235_PROGRAM_WORDS 0x2000  /* of 32 bits, the lower half of an instruction first */
#define MB86235_RAM_WORDS     0x400

/* The FIFOs, as branches test them */
#define MB86235_OUTPUT_FULL   0x01000000u
#define MB86235_OUTPUT_EMPTY  0x02000000u
#define MB86235_INPUT_FULL    0x04000000u
#define MB86235_INPUT_EMPTY   0x08000000u

/* What is around the chip */
typedef struct mb86235_ports
{
   void *object;                      /* what the handlers are called with */
   UINT32 (*read)(void *object, UINT32 addr);              /* words, 24 bits of address */
   void (*write)(void *object, UINT32 addr, UINT32 data);
   UINT32 (*read_fifo)(void *object);
   void (*write_fifo)(void *object, UINT32 data);
   UINT32 (*test_fifos)(void *object);                     /* the flags above */
   void (*clear_fifos)(void *object, bool input, bool output);
} mb86235_ports_t;

/* All of it is in save states */
typedef struct mb86235_state
{
   UINT32 inputs[2][8];               /* of the ALU: AA and AB, */
   UINT32 factors[2][8];              /* and of the multiplier: MA and MB */
   UINT32 params[24];                 /* PR, */
   UINT32 param_read, param_write;    /* with an index for each direction */
   UINT32 ar[8];                      /* addresses, 14 bits */
   UINT32 eb, eo;                     /* and those of the external memory */
   UINT32 sp;
   UINT32 mod, st;
   UINT32 pdr, ddr;
   UINT32 repeats, loops;
   UINT32 pc, delayed_pc;
   UINT32 is_delayed;                 /* there was a branch before this instruction */
   UINT32 callers[4], num_callers;
   UINT32 failed;
   UINT32 ram[2][MB86235_RAM_WORDS];
   UINT32 program[MB86235_PROGRAM_WORDS];
} mb86235_state_t;

struct mb86235;

/* An instruction, and what executes it. They are compared with the program each time, so that
 * the host may write it as it likes. */
typedef struct mb86235_op
{
   UINT32 hi, lo;
   void (*execute)(struct mb86235 *chip, const struct mb86235_op *op);
   void (*compute)(struct mb86235 *chip, UINT32 hi, UINT32 lo);
} mb86235_op_t;

typedef struct mb86235
{
   const mb86235_ports_t *ports;
   int icount;
   int requested;                     /* by mb86235_run() */
   UINT32 at;                         /* the instruction that is executed */
   bool stalled, ends;
   mb86235_op_t ops[MB86235_PROGRAM_WORDS / 2];
   mb86235_state_t state;
} mb86235_t;

/* The memories are cleared, too */
void mb86235_init(mb86235_t *chip, const mb86235_ports_t *ports);

/* Returns the cycles used: may be two more than asked for */
int mb86235_run(mb86235_t *chip, int cycles);

/* Within mb86235_run(), the cycles used so far */
#define mb86235_ran(chip) ((chip)->requested - (chip)->icount)

/* For the handler that reads the FIFO: there is nothing to be read now. The instruction is
 * executed again in the next run. */
#define mb86235_stall(chip) ((chip)->stalled = true)
/* For the one that writes it: this is the last instruction of this run */
#define mb86235_end_run(chip) ((chip)->ends = true)

/* @name: the block's */
void mb86235_save_state(const mb86235_t *chip, blockfile_t *file, const char *name);
void mb86235_load_state(mb86235_t *chip, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MB86235_H */
