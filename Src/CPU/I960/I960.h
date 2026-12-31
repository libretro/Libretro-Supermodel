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
 * I960.h
 *
 * Intel 80960KB, the main CPU of the Sega Model 2.
 *
 * The instructions are those of MAME's i960 (Farfetch'd, R. Belmont), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Farfetch'd and
 * R. Belmont, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * Little endian. Unaligned accesses are done a byte at a time.
 *
 * Not emulated:
 *
 *  - Faults. An instruction that does not exist, or would raise a fault that
 *    games do not get, stops the CPU for good (fatal).
 *  - The instruction cache.
 *  - Interrupts in IAC mode.
 */

#ifndef INCLUDED_I960_H
#define INCLUDED_I960_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define I960_CACHED_FRAMES 4
#define I960_PAGE_SHIFT    20       /* 1 MB each */
#define I960_PAGES         512      /* no memory lies higher */

/* Registers with a purpose. r0-r15 are 0-15, g0-g15 are 16-31. */
enum
{
   I960_PFP = 0,                    /* previous frame */
   I960_SP  = 1,
   I960_RIP = 2,                    /* where to return to */
   I960_G14 = 30,
   I960_FP  = 31
};

/* A megabyte that starts with memory. What is accessed there does not go
 * through the bus. The memory is made of 32-bit words in the order of the host. */
typedef struct i960_page
{
   const UINT8 *read;               /* NULL if there is none */
   UINT8 *write;                    /* NULL if writes go to the bus */
   UINT32 size;                     /* the offsets that are memory, a multiple of 4 */
   UINT32 mask;                     /* which bits of them select what is in it */
   int waits;                       /* cycles that an access takes more, but for opcodes */
   bool is_shared;                  /* something else may write to the memory, between two runs */
} i960_page_t;

#define I960_KINDS     0x8000

/* A loop that only waits or counts, as far as is known */
#define I960_LOOPS     32
#define I960_BRANCHES  256
#define I960_LOOP_SIZE 64            /* bytes, up to the branch */
typedef struct i960_loop
{
   UINT32 branch;                   /* the address of the one that ends it. 0 if there is nothing here. */
   UINT32 head;
   UINT32 counters;                 /* the registers that count the iterations, by bit */
   bool counts;                     /* not known to wait: it may only count, see count_loop() */
   bool is_timed;                   /* it waits for a timer, which is in the register @value, to not be above @limit */
   int value, limit;
   int failures;
   UINT32 code[I960_LOOP_SIZE / 4 + 1];   /* it may be in RAM */
} i960_loop_t;

typedef struct i960
{
   const bus_t *bus;
   /* Whether instructions that load and store more than one word step through
    * memory there. If not all go to the same address, as with the ports of a FIFO. */
   bool (*burst)(void *object, UINT32 addr);
   /* Whether what is read there stays what it is for as long as the CPU runs or does nothing but
    * wait, and reading does nothing else. NULL if nothing does but for the memory of the pages. */
   bool (*steady)(void *object, UINT32 addr);
   /* Whether two words there are timers that are one less with each cycle, up to where they give all ones or stand
    * still, and reading them does nothing else. NULL if there is none. */
   bool (*timers)(void *object, UINT32 addr);
   void (*delayed)(void *object);   /* called after some cycles, NULL if there is nothing to */

   double fp[4];
   /* Unaligned register pairs and more of them can reach beyond the last */
   UINT32 r[32 + 4];
   UINT32 frames[I960_CACHED_FRAMES][16];    /* the local registers of the callers */
   UINT32 frame_addresses[I960_CACHED_FRAMES];
   INT32 depth;                     /* how many there are: from I960_CACHED_FRAMES on in memory */

   UINT32 sat;                      /* system address table */
   UINT32 prcb;                     /* processor control block */
   UINT32 pc;                       /* process controls */
   UINT32 ac;                       /* arithmetic controls */
   UINT32 ip;
   UINT32 pip;                      /* the instruction being executed */
   UINT32 icr;                      /* interrupt control */

   /* An interrupt that will be taken once the priority allows it */
   INT32 irq_vector;
   INT32 irq_priority;

   /* A load or store of more than one word that has to wait midway */
   UINT32 burst_address;
   INT32 burst_register;
   INT32 burst_index;
   INT32 burst_count;

   int icount;
   int requested;                   /* by i960_run(), what a stall gave up not included */
   int delay;                       /* cycles until @delayed is called */

   UINT8 irq_lines[4];
   bool irq_latched;
   bool in_burst;
   bool burst_writes;
   bool stalled;                    /* the instruction could not be completed */
   bool running;
   bool fetching;
   bool delay_armed;                /* by the instruction being executed: counts from the next on */
   bool fatal;
   bool in_loop;                    /* an iteration is being measured */
   int waits;                       /* the last run has ended in a loop that does nothing but to wait or to count, for
                                     * at least as many cycles unless what is outside of the CPU changes, and that has
                                     * nothing to do with shared memory. 0 if it has not. */

   i960_loop_t loops[I960_LOOPS];
   UINT32 other_branches[I960_BRANCHES];    /* the addresses of short ones back whose loop does something */
   i960_page_t pages[I960_PAGES];
   UINT8 kinds[I960_KINDS];         /* of the instructions, by the bits that say what they do */
} i960_t;

void i960_init(i960_t *cpu, const bus_t *bus, bool (*burst)(void *object, UINT32 addr));

/* Memory at @base, @size bytes (a multiple of 4) of which are @mask + 1 different
 * ones. NULL for @write if it is ROM. Goes up to the end of a megabyte. */
void i960_map(i960_t *cpu, UINT32 base, UINT32 size, UINT32 mask, const void *read, void *write);
/* How many cycles an access from @base on takes more */
void i960_set_waits(i960_t *cpu, UINT32 base, UINT32 size, int waits);
void i960_share(i960_t *cpu, UINT32 base);      /* the megabyte there */

void i960_reset(i960_t *cpu);
/* Returns the cycles used */
int i960_run(i960_t *cpu, int cycles);

/* Within i960_run(), the cycles used so far */
#define i960_ran(cpu) ((cpu)->running ? (cpu)->requested - (cpu)->icount : 0)

/* For the handlers of the bus: the access takes some cycles more */
#define i960_wait(cpu, cycles) do { if (!(cpu)->fetching) (cpu)->icount -= (cycles); } while (0)

/* Something else has to run soon: this run ends after so many cycles, if it goes on for longer */
#define i960_limit(cpu, cycles) do { \
   if ((cpu)->running && (cpu)->icount > (cycles)) \
   { \
      (cpu)->requested -= (cpu)->icount - (cycles); \
      (cpu)->icount     = (cycles); \
   } \
} while (0)

/* ...or cannot be completed now, as with an empty FIFO. The rest of this run is
 * given up, and the instruction executed again in the next. */
void i960_stall(i960_t *cpu);

/* The four external interrupt lines */
void i960_set_irq(i960_t *cpu, int line, bool asserted);

/* Calls @function once, that many cycles after the instruction being executed */
void i960_call_after(i960_t *cpu, int cycles, void (*function)(void *object));
/* ...or now, if there is one, as before a state is saved */
void i960_flush_delayed(i960_t *cpu);

/* @name: the block's */
void i960_save_state(const i960_t *cpu, blockfile_t *file, const char *name);
void i960_load_state(i960_t *cpu, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_I960_H */
