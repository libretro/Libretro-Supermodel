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
 * SHARC.h
 *
 * Analog Devices ADSP-21062 "SHARC": the coprocessor of the Model 2B.
 *
 * How it works is from MAME's interpreter (Ville Linde), with the corrections of
 * Supermodel's port of it. Portions Copyright (c) Ville Linde, used under the BSD
 * 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * Every instruction takes a cycle. There are 64 KB of memory in each of two blocks,
 * for instructions of 48 bits and data of 32 or 16. The host writes the program there.
 *
 * Not emulated:
 *
 *  - The 8 bits that floats in the registers have beyond 32. All programs round to 32.
 *  - What no program of the Model 2B uses: the bit-reversed addresses, the alternate
 *    multiplier registers, the timer, the serial and link ports, and some instructions.
 *    The chip stops at one of those, which is logged.
 */

#ifndef INCLUDED_SHARC_H
#define INCLUDED_SHARC_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SHARC_BLOCK_WORDS 0x8000

/* What is around the chip. Addresses are those of words. */
typedef struct sharc_ports
{
   void *object;                    /* what the handlers are called with */
   UINT32 (*read)(void *object, UINT32 addr);
   void (*write)(void *object, UINT32 addr, UINT32 data);
} sharc_ports_t;

/* Data address generator: indices, what is added to them, and circular buffers */
typedef struct sharc_dag
{
   UINT32 i[8], m[8], b[8], l[8];
} sharc_dag_t;

typedef struct sharc_dma
{
   /* As written: 0x40 and up of the I/O registers */
   UINT32 int_index, int_modifier, int_count, chain, general, ext_index, ext_modifier, ext_count;
   UINT32 control;
   /* What is being transferred */
   UINT32 from, to, from_modifier, to_modifier;
   INT32 count;
   UINT32 next;                     /* the chain pointer of what follows */
   UINT32 packing;
   UINT32 to_external, chained;
} sharc_dma_t;

/* All of it is in save states */
typedef struct sharc_state
{
   UINT32 r[16];                    /* integers, or the bits of floats */
   sharc_dag_t dag[2];              /* for data memory, and for program memory */
   UINT32 other_r[16];              /* the alternate registers */
   sharc_dag_t other_dag[2];
   UINT32 mrf[2], mrb[2];           /* results of the multiplier, the lower half first */
   UINT32 px[2];                    /* 32 bits, and the upper 16 */

   /* The pipeline: the instruction that is executed, and the next ones */
   UINT32 pc, daddr, faddr, nfaddr;
   UINT32 delay_slots[2];

   UINT32 pc_stack[30], pcstk, pcstkp;
   UINT32 loop_addrs[6], loop_counts[6], lstkp;
   UINT32 laddr;                    /* of the loop: 24 bits of address, 5 of condition, 2 of kind */
   UINT32 curlcntr, lcntr;
   UINT32 status_stack[5][2], status_stkp;

   UINT32 mode1, mode2, astat, stky, irptl, imask, ustat[2];
   UINT32 old_astat[3];             /* before the last instructions */
   UINT32 flags[4];                 /* the pins */

   UINT32 irqs, active_irq, in_irq;
   UINT32 idle, halted, failed;

   /* MODE1 selects other registers two cycles after it is written */
   UINT32 mode1_delay, mode1_new, mode1_old;
   UINT32 sign_extend;              /* 16-bit words */

   UINT32 syscon, messages[8];
   UINT32 host_words, host_data, host_shift;
   UINT32 dma_busy;                 /* a bit for each channel */
   UINT32 dma_delay, dma_starting;  /* cycles until a channel starts */
   sharc_dma_t dma[2];              /* channels 6 and 7 */

   UINT32 ram[2][SHARC_BLOCK_WORDS];
} sharc_state_t;

struct sharc;

/* An instruction, and what executes it. They are compared with the memory each time, so that
 * whatever writes there does not have to know of them. */
typedef struct sharc_op
{
   UINT32 hi, lo;                   /* 16 bits, and 32 */
   void (*execute)(struct sharc *sharc, const struct sharc_op *op);
   void (*calculate)(struct sharc *sharc, UINT32 opcode);
} sharc_op_t;

#define SHARC_OPS 0x2000

typedef struct sharc
{
   const sharc_ports_t *ports;
   int icount;
   int requested;                   /* by sharc_run(), what was given up not included */
   int waited;                      /* cycles at the end of the last run that did nothing, as before each there is
                                     * nothing to do until a pin or the host says so. 0 if it does not wait. */
   UINT8 kinds[512];                /* of the instructions, by their upper 9 bits */
   sharc_op_t ops[SHARC_OPS];       /* by the lower bits of their address */
   sharc_state_t state;
} sharc_t;

void sharc_init(sharc_t *sharc, const sharc_ports_t *ports);
/* The chip waits for the host to write the program. The memory is cleared. */
void sharc_reset(sharc_t *sharc);

/* Returns the cycles used */
int sharc_run(sharc_t *sharc, int cycles);

/* Within sharc_run(), the cycles used so far */
#define sharc_ran(sharc) ((sharc)->requested - (sharc)->icount)

/* For the handlers: this is the last instruction of this run */
#define sharc_end_run(sharc) do { if ((sharc)->icount > 1) { (sharc)->requested -= (sharc)->icount - 1; (sharc)->icount = 1; } } while (0)

/* While it is halted time passes, but nothing is executed */
#define sharc_set_halt(sharc, is_halted) ((sharc)->state.halted = (is_halted))
/* One of four pins. Not if the program has made an output of it. */
void sharc_set_flag(sharc_t *sharc, unsigned flag, bool is_high);

/* The host accesses an I/O register, */
void sharc_write_host(sharc_t *sharc, UINT32 reg, UINT32 data);
/* or writes to where DMA channel 6 is. @count: of the writes, three for each instruction. */
void sharc_write_host_dma(sharc_t *sharc, UINT32 count, UINT32 data);

/* @name: the block's */
void sharc_save_state(const sharc_t *sharc, blockfile_t *file, const char *name);
void sharc_load_state(sharc_t *sharc, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_SHARC_H */
