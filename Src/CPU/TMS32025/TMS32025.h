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
 * TMS32025.h
 *
 * Texas Instruments TMS320C25, a 16-bit fixed point DSP. Namco's C71 and C67 are
 * ones with a program of theirs in the 4096 words of ROM in the chip.
 *
 * Based on original work by Tony La Porta in MAME. Portions Copyright (c) Tony La
 * Porta, used under the BSD 3-Clause License.
 */

#ifndef INCLUDED_TMS32025_H
#define INCLUDED_TMS32025_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Pages of the address spaces: 16 of 4096 words */
#define TMS32025_PAGES      16
#define TMS32025_PAGE_SHIFT 12
#define TMS32025_PAGE_MASK  0xFFF

/* A cycle takes 4 clocks, and clocks are what is counted here */
#define TMS32025_CLOCKS 4

/* The registers up to the timer */
#define TMS32025_LOOP_WORDS 17

enum tms32025_irq
{
   TMS32025_INT0 = 0,
   TMS32025_INT1 = 1,
   TMS32025_INT2 = 2,
   TMS32025_TINT = 3,               /* the timer in the chip */
   TMS32025_RINT = 4,               /* something came in on the serial port, */
   TMS32025_XINT = 5                /* or has gone out */
};

/* What is around the chip. Addresses are of words. */
typedef struct tms32025_bus
{
   void *object;                    /* what the handlers are called with */
   /* Memory that is read and written without a handler, NULL where there is one. That
    * in the chip comes first: ROM in program page 0, RAM below 400 in data page 0. */
   const UINT16 *program[TMS32025_PAGES];
   UINT16 *data[TMS32025_PAGES];
   const UINT16 *data_read[TMS32025_PAGES];                    /* and where only what is written has one */
   UINT16 (*read_program)(void *object, UINT32 addr);
   void (*write_program)(void *object, UINT32 addr, UINT32 value);
   UINT16 (*read_data)(void *object, UINT32 addr);
   void (*write_data)(void *object, UINT32 addr, UINT32 value);
   UINT16 (*read_io)(void *object, UINT32 port);               /* 0 to 15 */
   void (*write_io)(void *object, UINT32 port, UINT32 value);
   bool (*bio)(void *object);       /* the pin that BIOZ branches on is low */
   /* Whether reading this port once more in the same run gives the same, and does nothing. If there is such a
    * handler that has to be so for read_data and bio too, and loops that only wait are skipped to the end of the
    * run or of the timer: the result is the same. */
   bool (*steady)(void *object, UINT32 port);
   UINT16 (*receive)(void *object);                            /* the serial port */
   void (*transmit)(void *object, UINT32 value);               /* NULL without one */
} tms32025_bus_t;

typedef struct tms32025
{
   /* What a state has comes first */
   UINT32 acc, p;                   /* accumulator, product */
   UINT32 alu;                      /* what came last from memory, or is on its way there */
   UINT32 old_acc;
   UINT32 address;                  /* of the operand */
   UINT16 t;
   UINT16 pc, ppc;                  /* the next instruction and this one */
   UINT16 pfc;                      /* the program memory that instructions go through */
   UINT16 st0, st1;                 /* status */
   UINT16 ar[8];
   UINT16 stack[8];
   UINT16 drr, dxr;                 /* the serial port, */
   UINT16 tim, prd;                 /* timer and what it starts from, */
   UINT16 imr, greg;                /* interrupts that are let through */
   UINT16 opcode;
   UINT16 b0[0x100], b1[0x100], b2[0x20];
   UINT8 ifr;                       /* interrupts that wait */
   UINT8 rptc;                      /* how often the instruction is still repeated */
   UINT8 timer_clocks;              /* of the cycle that the timer is in */
   UINT8 repeat;                    /* 0: in a repetition, 1: not, 2: one begins */
   UINT8 idle;
   UINT8 external;                  /* the operand is outside of the chip */
   UINT8 awaits_frame;              /* a word that is to go out */
   UINT8 dead;                      /* by an instruction that there is not */

   const tms32025_bus_t *bus;
   const UINT16 *program[TMS32025_PAGES];
   int cycles;                      /* clocks of this instruction */
   int icount;                      /* clocks that are left */
   int timed;                       /* what icount was when the timer was as it is, */
   int limit;                       /* and where the instructions end: of the run or the timer */
   int left;                        /* clocks that tms32025_stop() took from this run */
   /* A loop that may only wait: whether anything but the registers has changed in it, what those were at its
    * start, and when that was */
   UINT32 changed;
   UINT8 loop_known;
   UINT8 loop_ifr;
   UINT8 jit_failed;                /* there was no memory for it */
   UINT16 loop_pc;
   int loop_icount;
   UINT32 loop[TMS32025_LOOP_WORDS];
   /* The recompiler, if it is on. Its blocks come back with loop_ended where check_loop() may have something to skip, but
    * not for the next loop_skips times: that is for loops that don't wait. */
   struct tms32025_jit *jit;
   const UINT8 *jit_entry;          /* where it goes in */
   UINT32 loop_ended, loop_skips;
   int loop_misses;
   const UINT16 *read_page[TMS32025_PAGES];
   /* Parts of 100 words of the data, with CNF clear and set. NULL is for a handler, or a program that has blocks. */
   const UINT16 *jit_read[2][0x100];
   UINT16 *jit_write[2][0x100];
} tms32025_t;

/* @rom: the 1000 words in the chip, or NULL if program memory is all outside.
 * It has to stay, as has @bus. */
void tms32025_init(tms32025_t *dsp, const tms32025_bus_t *bus, const UINT16 *rom);
/* The RAM stays as it is */
void tms32025_reset(tms32025_t *dsp);

/* With the recompiler, if there is one for this machine: it gives the same. tms32025_free() is for what it takes. */
void tms32025_use_jit(tms32025_t *dsp, bool on);
void tms32025_free(tms32025_t *dsp);
/* Whether machines are to have it */
void tms32025_set_jit_enabled(bool on);
bool tms32025_get_jit_enabled(void);
/* Something else, or a handler, has written a word of program memory that has a page */
void tms32025_program_written(tms32025_t *dsp, UINT32 addr);

/* Returns the clocks used: some more than asked for */
int tms32025_run(tms32025_t *dsp, int clocks);
/* From a handler, but for read_data: this is the last instruction of the run, and what is left of it does not count as used */
void tms32025_stop(tms32025_t *dsp);
/* Not from a handler */
void tms32025_interrupt(tms32025_t *dsp, enum tms32025_irq irq);

/* @name: the block's */
void tms32025_save_state(const tms32025_t *dsp, blockfile_t *file, const char *name);
void tms32025_load_state(tms32025_t *dsp, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_TMS32025_H */
