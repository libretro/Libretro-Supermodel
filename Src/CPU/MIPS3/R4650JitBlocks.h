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
 * R4650JitBlocks.h
 *
 * What the R4650's recompilers have in common: the blocks and how they are found, joined, run and forgotten, which is in
 * R4650Jit.c. R4650JitX86.c and R4650JitArm64.c have the instructions, and R4650Jit32.c those for hosts of 32 bits.
 *
 * They give the interpreter's results exactly: after any number of cycles the registers, memory and cycles are what the
 * interpreter would have left, and the bus is asked for the same at the same time. What is not translated is done by the
 * interpreter, called from the block.
 *
 * A block is a run of instructions up to a jump that is always taken. It is entered only if all of it fits in
 * what is left of the time, so that only what calls out of it has to see whether it goes on. Branches leave it from the
 * side, with a copy of their delay slot. Blocks jump straight to each other where the target is known, and look
 * for it in a small table where it is not.
 *
 * Some registers of the host have those of the CPU that the block has had to do with. What is written to one goes to
 * memory at once, so that nothing is lost where a block is left. After a function has been called those are gone
 * that it need not keep.
 *
 * Code that rarely runs is kept apart: the bus, addresses that are not aligned, and the like.
 */

#ifndef INCLUDED_R4650JITBLOCKS_H
#define INCLUDED_R4650JITBLOCKS_H

#include "R4650Jit.h"

#ifdef R4650_JIT

#include <stddef.h>

#include <retro_inline.h>

#define CODE_SIZE    (32 * 1024 * 1024)      /* of memory that is only used as far as there are blocks */
#define FIRST_BLOCK  4096                    /* in front of it is what the blocks share */
/* Both kinds of code of a block are in the same part of the buffer: the jumps with a condition of 64-bit ARM reach no
 * further than this */
#ifdef R4650_JIT_ARM64
#define WINDOW_SIZE  (1024 * 1024)
#else
#define WINDOW_SIZE  CODE_SIZE
#endif
#define COLD_START   (WINDOW_SIZE / 2)
#define MAX_BLOCKS   32768
#define MAX_LINKS    (MAX_BLOCKS * 4)
#define HASH_SIZE    16384
#define TARGET_BITS  12
#define TARGETS      (1 << TARGET_BITS)
#define LINE_SHIFT   6                       /* a line has 16 words, each of them a bit */

#define TARGET(key)  (((key) >> 2) & (TARGETS - 1))

/* What a block is of: its address, with the bits of Status that matter to the FPU in the two that are 0 */
#define KEY_CU1      1
#define KEY_FR       2

/* The functions that blocks call, in the order of their table at the start of the buffer */
enum { FN_STEP = 0, FN_STEP_IN_BLOCK, FN_LOOPED, FN_COMPUTE, FN_FLUSH32, FN_FLUSH64, FN_LOAD, FN_STORE, FN_WRITTEN, FN_COUNT };

typedef struct
{
   UINT32 key;
   UINT32 count;                             /* of words */
   int cost;                                 /* cycles that have to be left to enter it */
   int next;                                 /* with the same hash, or -1 */
   const UINT8 *code;
} block_t;

/* A jump that is to go straight to the block of @key once there is one */
typedef struct
{
   UINT8 *site;
   UINT32 key;
   int next;
} link_t;

/* Where the block of an address is, for jumps to a register to find */
typedef struct
{
   UINT32 key;                               /* or ~0 */
   UINT32 code;                              /* from the start of the buffer */
} target_t;

typedef struct r4650_jit
{
   UINT8 *code;
   ptrdiff_t run_distance;                   /* from where it is written to where it runs, for the Switch */
   UINT8 *window;                            /* the part that is being filled, */
   UINT8 *hot, *cold;                        /* and where the next block goes */
   const UINT8 *exit_cycles, *exit_pc, *exit_raw;
   const UINT8 *enter;
   UINT16 *lines;                            /* which words of memory are in blocks */
   int num_blocks, num_links;
   target_t targets[TARGETS];
   int block_of[HASH_SIZE];
   int links_of[HASH_SIZE];
   block_t blocks[MAX_BLOCKS];
   link_t links[MAX_LINKS];
} jit_t;

/* The registers of the host that have some of the CPU. Functions leave the first ones alone. */
#ifdef R4650_JIT_ARM64
#define NUM_HOSTS    15
#define NUM_KEPT     3
#elif defined(R4650_JIT_ARM32)
#define NUM_HOSTS    4
#define NUM_KEPT     4
#elif defined(R4650_JIT_X86_32)
#define NUM_HOSTS    2
#define NUM_KEPT     2
#else
#define NUM_HOSTS    8
#define NUM_KEPT     3
#endif

/* The block that is being compiled */
typedef struct
{
   r4650_t *cpu;
   jit_t *jit;
   UINT8 *p;                                 /* where code goes now */
   UINT8 *other;                             /* the place of the other kind, cold or hot */
   UINT32 mode;                              /* of the key */
   UINT32 pc;                                /* of the instruction */
   UINT32 op;
   int most;                                 /* cycles to any way out */
   bool done;

   /* What is another one after a branch than before it */
   struct
   {
      int cycles;                            /* before the instruction */
      int guest[NUM_HOSTS];                  /* that is in the host's register, or -1 */
      int used[NUM_HOSTS];                   /* when that was last */
      int now;
      bool spoiled;                          /* idle.spoiled is set */
      UINT32 known;                          /* registers whose value is known */
      INT32 value[32];
      UINT32 words;                          /* those that are 32 bits with their sign, for hosts of 32 bits */
      bool slot;                             /* it is in a delay slot, */
      bool to_register;                      /* of a jump to cpu->jit_target, */
      UINT32 target;                         /* or to here */
   } s;
} cc_t;

#define KNOWN(n)  (cc->s.known >> (n) & 1)
#define VALUE(n)  (cc->s.value[n])

#define RS     ((cc->op >> 21) & 31)
#define RT     ((cc->op >> 16) & 31)
#define RD     ((cc->op >> 11) & 31)
#define SHIFT  ((cc->op >> 6) & 31)
#define SIMM   ((INT32)(INT16)cc->op)
#define UIMM   (cc->op & 0xFFFF)

/* To the code that rarely runs, and back from it */
static INLINE void swap(cc_t *cc)
{
   UINT8 *p  = cc->p;
   cc->p     = cc->other;
   cc->other = p;
}

/* Of the registers, as numbers of the host's */
void r4650_jit_forget(cc_t *cc, int first);        /* those from this one on */
int  r4650_jit_find(cc_t *cc, unsigned n);         /* or -1 */
int  r4650_jit_take(cc_t *cc, unsigned n);         /* the one that has not been used for longest is given up */

/* Of a load or store, by its opcode */
UINT32 r4650_jit_align(UINT32 kind);               /* the bits of an address that have to be 0 */
bool   r4650_jit_is_store(UINT32 kind);

/*
 * What there is for each kind of host
 */

/* What branches look at */
enum { IF_EQUAL = 0, IF_NOT_EQUAL, IF_NOT_POSITIVE, IF_POSITIVE, IF_NEGATIVE, IF_NOT_NEGATIVE, IF_FALSE, IF_TRUE };

bool   r4650_host_supported(void);
void   r4650_host_begin(jit_t *j);                 /* the functions, the way in and the ways out */
void   r4650_host_end(jit_t *j);
void   r4650_host_enter(r4650_t *c, const UINT8 *code);
/* Code has been written from @start to @end */
void   r4650_host_publish(const jit_t *j, UINT8 *start, UINT8 *end);
/* The start of a block, that leaves it again if there is not enough time. It gives the place for
 * r4650_host_set_cost(). */
UINT8 *r4650_host_check_time(cc_t *cc);
void   r4650_host_set_cost(UINT8 *at, int cost);
/* A jump to somewhere else */
UINT8 *r4650_host_jump(cc_t *cc);
void   r4650_host_patch(UINT8 *at, const UINT8 *to);
/* The cycles so far are those of the whole way */
void   r4650_host_count(cc_t *cc);
/* Out of the blocks, with that done */
void   r4650_host_leave_to(cc_t *cc, UINT32 pc);
/* All instructions but those that jump */
void   r4650_host_instruction(cc_t *cc);
/* One that the interpreter does, and then the block is left */
void   r4650_host_step_out(cc_t *cc);
/* A jump if the condition isn't true: of r[RS], and r[RT] for the first two */
UINT8 *r4650_host_unless(cc_t *cc, int condition);
void   r4650_host_put_imm(cc_t *cc, unsigned n, UINT32 v);    /* of 32 bits, extended */
void   r4650_host_spoil(cc_t *cc);
/* A taken branch back. The interpreter looks at some of them, to see if it is a loop that waits. */
void   r4650_host_check_loop(cc_t *cc);
/* cpu->jit_target = r[RS], and the jump to there */
void   r4650_host_set_target(cc_t *cc);
void   r4650_host_go_to_target(cc_t *cc);

#endif  /* R4650_JIT */

#endif  /* INCLUDED_R4650JITBLOCKS_H */
