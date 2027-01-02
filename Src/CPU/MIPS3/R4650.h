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
 * R4650.h
 *
 * IDT's R4650: a MIPS III CPU with 64-bit integers and an FPU, big-endian, as in the Namco System 23. It has no
 * TLB, and in kernel mode an address goes to the bus as it is. User mode, with its bases and bounds, is not
 * emulated, nor are the caches.
 *
 * An instruction takes a cycle, but for those that multiply and divide. Count goes up with every second one.
 *
 * Based on original work by Aaron Giles and others in MAME. Portions Copyright (c) Aaron Giles, used under the
 * BSD 3-Clause License.
 */

#ifndef INCLUDED_R4650_H
#define INCLUDED_R4650_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define R4650_PAGES 0x2000              /* of 64 KB, in 29 bits of address */

/* What a pass of a loop has: see r4650_t.idle */
typedef struct r4650_idle
{
   UINT64 r[32];
   UINT64 hi, lo;
   UINT64 time;
   UINT32 pc;                           /* the branch back of the loop that is looked at */
   UINT32 wait;                         /* the passes until it is */
   int tries;                           /* in which it was not idle, one after the other */
   UINT32 spoiled;                      /* not 0 if something was done that can make the next pass another */
   bool watched;                        /* there is a pass to compare with, of this run */
   bool found;                          /* it was idle the last time */
   bool seeds;                          /* it is the one that skip_seeds() knows */
} r4650_idle_t;

typedef struct r4650
{
   /* What a state has comes first */
   UINT64 r[32];
   UINT64 hi, lo;
   UINT64 f[32];                        /* with FR clear a register is a half of one of the even ones */
   UINT64 time;                         /* cycles, at the start of this run */
   UINT64 count_base;                   /* when Count was 0 */
   UINT64 compare_time;                 /* when it comes to Compare */
   UINT32 cp0[32];
   UINT32 fcr31;
   UINT32 pc, next_pc;                  /* the next instruction and the one after it */
   UINT32 lines;                        /* of interrupts, at their place in Cause */
   UINT8 in_delay;                      /* the next one is in the delay slot of a branch */
   UINT8 linked;                        /* LL */
   UINT8 reserved[6];

   const bus_t *bus;
   bool (*steady)(void *object, UINT32 addr);
   UINT32 mask;                         /* of addresses */
   UINT32 this_pc;                      /* the instruction that is on, */
   bool this_delay;                     /* and whether it is in a delay slot */
   bool check_irq;
   int requested;                       /* by r4650_run() */
   int cycles;                          /* what is left of that, */
   int stop;                            /* and where the loop has something else to do */
   /* A loop that waits for something that only comes from outside, an interrupt or a line of the picture, is
    * not found by its instructions, but by what a pass does. If the registers are as they were a pass before,
    * and nothing was done that can make the next one another, all of them are the same up to the end of the
    * run or the timer's interrupt: they are only counted. */
   r4650_idle_t idle;
   struct r4650_jit *jit;               /* the recompiler, if it is on, */
   bool jit_failed;                     /* and that there was no memory for it */
   UINT32 jit_target;                   /* where a jump of one of its blocks goes, until its delay slot is done */
   /* Last, so that all else is near to the start */
   UINT32 *read_page[R4650_PAGES];
   UINT32 *write_page[R4650_PAGES];
} r4650_t;

/* @bus: aligned addresses of 28 bits, or 29 with @wide, asked for 8, 16 and 32 bits. It has to stay.
 * @steady: whether reading an address there again within a run gives the same and does nothing. */
void r4650_init(r4650_t *cpu, const bus_t *bus, bool (*steady)(void *object, UINT32 addr), bool wide);

/* Memory that is read without the bus, and written without it if it can be: 32-bit words of the host, whose
 * high byte is the first. In pages of 64 KB. */
void r4650_map(r4650_t *cpu, UINT32 start, UINT32 size, UINT32 *words, bool writable);

void r4650_reset(r4650_t *cpu);

/* With the recompiler, if there is one for this machine: it gives the same. r4650_free() is for what it takes. */
void r4650_use_jit(r4650_t *cpu, bool on);
void r4650_free(r4650_t *cpu);
/* Whether machines are to have it. They ask at the start of a frame. */
void r4650_set_jit_enabled(bool on);
bool r4650_get_jit_enabled(void);
/* Something else has written a word of memory, where there can be a program */
void r4650_written(r4650_t *cpu, UINT32 addr);

/* Returns the cycles used: some more than asked for */
int r4650_run(r4650_t *cpu, int cycles);

/* @line: 0 to 5 */
void r4650_set_irq(r4650_t *cpu, unsigned line, bool state);

/* @name: the block's */
void r4650_save_state(const r4650_t *cpu, blockfile_t *file, const char *name);
void r4650_load_state(r4650_t *cpu, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_R4650_H */
