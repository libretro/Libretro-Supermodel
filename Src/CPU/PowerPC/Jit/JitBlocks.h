/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011-2026 The Supermodel Team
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
 * JitBlocks.h
 *
 * What the recompilers have in common: the blocks and how they are found, joined, run and
 * forgotten. JitX86.c, JitArm32.c and JitArm64.c have the instructions.
 *
 * They give the interpreter's results exactly: after any number of cycles the
 * registers, memory and cycle counter are what the interpreter would have left. What is
 * not translated is done by the interpreter's own handlers, called from the block.
 *
 * A block is a run of instructions up to an unconditional branch. It is entered only if
 * all of it fits in what is left of the time slice and the decrementer does not run out
 * within it. Conditional branches leave it from the side. Blocks jump straight to each
 * other where the target is known, and look for it in a small table where it is not.
 */

#ifndef INCLUDED_JITBLOCKS_H
#define INCLUDED_JITBLOCKS_H

#include <stddef.h>

#include "Jit.h"

#ifdef PPC_JIT

/* Virtua Fighter 3 has 22000 blocks, of 12 MB and another 19 MB that rarely run on x86-64. It
 * is only memory as far as it is used, but on the Switch. Jumps of 32-bit ARM reach 32 MB. */
#if defined(__SWITCH__) || defined(PPC_JIT_ARM32)
#define CODE_SIZE       (32 * 1024 * 1024)
#else
#define CODE_SIZE       (64 * 1024 * 1024)
#endif
#define TARGETS_START   4096                /* a page of its own, apart from any code */
/* Code that rarely runs is kept apart, but both kinds of a block are in the same part of
 * the buffer. The jumps with a condition of 64-bit ARM reach no further than this. */
#ifdef PPC_JIT_ARM64
#define WINDOW_SIZE     (1024 * 1024)
#define COLD_START      (WINDOW_SIZE / 8 * 5)
#else
#define WINDOW_SIZE     CODE_SIZE
#define COLD_START      (WINDOW_SIZE / 8 * 3)
#endif
#define MAX_INSTS       64

/* The functions that blocks call */
enum
{
   FN_READ8 = 0,
   FN_READ16,
   FN_READ32,
   FN_READ64,
   FN_WRITE8,
   FN_WRITE16,
   FN_WRITE32,
   FN_WRITE64,
   FN_DISPATCH,
   FN_COUNT
};

/* What is loaded, or stored */
enum
{
   M_8 = 0,
   M_16,
   M_16S,       /* sign extended */
   M_16R,       /* bytes reversed */
   M_32,
   M_32R,
   M_F32,       /* a float, kept as a double */
   M_F64
};

/* A jump that is to go straight to the block of target once there is one */
typedef struct
{
   UINT8 *site;         /* what jit_host_patch() takes */
   UINT32 target;
   UINT32 next;
} fixup_t;

/* Where the block of an address is, for branches to LR and CTR to find. These are in the
 * buffer in front of the code, which has their address relative to itself. For 64-bit ARM
 * they are not, for there the buffer can't be written to while code runs. */
typedef struct
{
   UINT32 pc;           /* ~0 for nothing, as no address is odd */
   UINT32 code;         /* from TARGET_BASE */
} target_t;

#ifdef PPC_JIT_ARM64
#define TARGET_BASE     jit_code
#else
#define TARGET_BASE     ((UINT8 *)jit_targets)
#endif

#define TARGET_BITS     11
#define TARGETS         (1 << TARGET_BITS)
#define TARGET(pc)      (((pc) >> 2) & (TARGETS - 1))

/* The block that is being compiled */
typedef struct
{
   UINT8 *p;            /* where code goes now */
   UINT8 *other;        /* the place of the other kind, cold or hot */
   UINT8 *guard;        /* what jit_host_end() is to complete */
   UINT32 pc;           /* of the instruction */
   UINT32 op;
   unsigned index;      /* of the instruction in the block */
   unsigned counted;    /* instructions icount has been told of */
   unsigned num_pending;
   int flags_crf;       /* the CR field the flags are of, or -1 */
   bool flags_unsigned;
   bool ca_dirty;       /* XER may not have the carry that xer_ca has */
   bool rounds_nearest; /* a floating point instruction has seen to that */
   int fprf;            /* FPSCR[FPRF] is to have the class of this register, or -1 if it is right */
   bool done;
   fixup_t pending[MAX_INSTS + 2];
} cc_t;

/* The buffer: the stubs, the targets, the hot code and from COLD_START on the cold code */
extern UINT8    *jit_code;
/* From where code is written to where it runs, on systems where that is not the same */
extern ptrdiff_t jit_run_distance;
extern target_t *jit_targets;
extern UINT8    *jit_exit_stub;     /* where a block that is left goes, with pc and npc in place */

#define SWAP_PLACE() \
   do { UINT8 *place = cc->p; cc->p = cc->other; cc->other = place; } while (0)

/* The mask of the rotate instructions */
UINT32 jit_rotate_mask(unsigned mb, unsigned me);

/*
 * Every arithmetic instruction for floating point sets FPSCR[FPRF] to what kind of number
 * its result is, which hardly anything ever looks at. So the result is only put aside, in
 * fprf_value, and jit_settle_fprf() looks at it when the interpreter goes on or does an
 * instruction. That is done when the block is left or the register is written to by one that
 * does not set it: most of the time the next one that does comes before that.
 *
 * Whether the instruction @op is of that last kind, writing to register @n
 */
bool jit_overwrites_fpr(UINT32 op, int n);

/*
 * What each has
 */

/* Whether this processor can run what it makes */
bool jit_host_supported(void);
/* Writes the way in and the way out to the start of the buffer, up to TARGETS_START, and
 * sets jit_exit_stub */
void jit_host_start(UINT8 *code);
/* Before the buffer goes */
void jit_host_stop(void);
/* Runs from there on */
void jit_host_enter(PPC_REGS *ppc, const UINT8 *code);
/* The start of a block: leaves it, with npc its address @start, if it does not fit in what
 * is left. How long it is jit_host_end() is told. */
void jit_host_begin(cc_t *cc, UINT32 start);
void jit_host_end(cc_t *cc, unsigned length);
/* Goes on at @target with this instruction done. The jump goes into cc->pending. */
void jit_host_branch(cc_t *cc, UINT32 target);
/* The instruction cc->op. Flags are what the one before it left. */
void jit_host_translate(cc_t *cc, int flags_crf, bool flags_unsigned);
/* Has the jump at @at go to @target */
void jit_host_patch(UINT8 *at, const UINT8 *target);
/* What was written there is what runs there from now on */
void jit_host_publish(UINT8 *start, UINT8 *end);

#endif  /* PPC_JIT */

#endif  /* INCLUDED_JITBLOCKS_H */
