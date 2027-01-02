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
 * TMS32025Jit.c
 *
 * A recompiler for the TMS32025, made of the operations of JitEmit.h.
 *
 * After any number of clocks the registers, memory and cycles are what the interpreter would have left. Instructions that
 * programs are not made of are done by the interpreter's functions, called from the block.
 *
 * Much of what an instruction does depends on the status: the page of direct addresses, which address register is used, how
 * products are shifted, whether there are signs and saturation, and where B0 is. A block is only for one status, so that
 * all of that is known when it is made. What it changes of it is written back where the block is left.
 *
 * A block is a run of instructions up to a jump that is always taken. It is entered only if all of it fits in what is left
 * of the time. Branches leave it from the side, straight to the block of their target. Only handlers can have a
 * block left after an instruction: see leave_if(). Interrupts are taken between blocks: nothing in one can be a reason for
 * them but a handler, or an instruction that ends it.
 *
 * K0 is the accumulator, K1 the product, and K2 what was left of the time where the block began (icount - limit). All else
 * is in memory. The carry is only kept if something may look at it before the next one.
 */

#include "TMS32025Jit.h"

#ifdef TMS32025_JIT

#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "CPU/Jit/JitMemory.h"
#include "OSD/Logger.h"

#define CODE_SIZE    JIT_MEMORY_PART
#define FIRST_BLOCK  1024                    /* in front of it is what the blocks share */
#define COLD_START   (JIT_WINDOW / 2)
#define BLOCK_ROOM   (32 * 1024)             /* more than one can have */
#define MAX_BLOCKS   16384
#define MAX_LINKS    (MAX_BLOCKS * 4)
#define MAX_INSTS    48
#define MAX_CLOCKS   1024                    /* no instruction is added after so many: see emit_check_limit() */
#define HASH_SIZE    4096

#define ACC   K0
#define PRO   K1
#define LEFT  K2

#define CLK   TMS32025_CLOCKS

/* A block's status and address: the 9 bits of the page, 3 of the address register, 2 for products and a bit each */
typedef struct status
{
   UINT8 arp, pm;
   bool sxm, ovm, cnf;
   UINT16 dp;
} status_t;

typedef struct block
{
   UINT64 key;
   int cost;                                 /* clocks that have to be left to enter it */
   int next;                                 /* with the same hash, or -1 */
   const UINT8 *code;
} block_t;

/* A jump that is to go straight to the block of @key once there is one */
typedef struct link
{
   UINT8 *site;
   UINT64 key;
   int next;
} link_t;

typedef struct tms32025_jit
{
   UINT8 *code;
   ptrdiff_t run_distance;
   UINT8 *window;                            /* the part that is being filled, */
   UINT8 *hot, *cold;                        /* and where the next block goes */
   const UINT8 *begin, *enter;               /* the way in, where it runs: the second loads the registers */
   const UINT8 *exit_all, *exit_saved;
   UINT32 has_code[0x10000 / 32];            /* a bit for each word of program memory that is in a block */
   INT8 program_of[TMS32025_PAGES];          /* the page of programs that one of data is, too, or -1 */
   bool flushed;                             /* since a block was entered */
   int num_blocks, num_links;
   int block_of[HASH_SIZE];
   int links_of[HASH_SIZE];
   block_t blocks[MAX_BLOCKS];
   link_t links[MAX_LINKS];
} jit_t;

typedef struct compiler
{
   emit_t emit;
   tms32025_t *dsp;
   jit_t *jit;
   UINT32 pc, next_pc;                       /* of the instruction and the next one, */
   UINT32 op, word;                          /* and its words */
   int cost;                                 /* clocks of it */
   int most;                                 /* to any way out */
   bool keeps_carry;                         /* something may look at what it gives */
   bool loops;                               /* loops that wait are looked for */
   bool done;

   /* What is another one after a branch than before it */
   struct
   {
      int clocks;                            /* before the instruction */
      status_t status;
      UINT32 mask0, bits0;                   /* what st0 and st1 are still to get */
      UINT32 mask1, bits1;
   } s;
} cc_t;

#define E            (&cc->emit)
#define OFS(field)   ((int)offsetof(tms32025_t, field))
#define AR(n)        (OFS(ar) + 2 * (int)(n))
#define HERE(at)     emit_patch(at, cc->emit.p)
#define JMP_TO(to)   emit_patch(emit_jump(E, C_ALWAYS), to)
#define COLD()       EMIT_SWAP(E)

#define OP_H         (cc->op >> 8)
#define OP_L         (cc->op & 0xFF)
#define IS_INDIRECT  ((cc->op & 0x80) != 0)
#define SEXT16(v)    ((UINT32)(INT32)(INT16)(UINT16)(v))

/******************************************************************************
 What Blocks Call
******************************************************************************/

/* They return whether the block is to be left after the instruction: a handler has ended the run or has written to a
 * program, the timer's end is another one, or there is an interrupt */

#define WATCH(action) \
   tms32025_t *c    = (tms32025_t *)cpu; \
   const int icount = c->icount; \
   const int limit  = c->limit; \
   c->jit->flushed  = false; \
   action; \
   return icount != c->icount || limit != c->limit || c->jit->flushed || ((c->ifr & c->imr) && !(c->st0 & INTM_FLAG))

static JIT_CALL UINT32 x_write(void *cpu, UINT32 addr, UINT32 value)
{
   WATCH(tms32025_write(c, addr, value));
}

/* @pc: the next one */
static JIT_CALL UINT32 x_operate(void *cpu, UINT32 op, UINT32 pc)
{
   WATCH(c->pc = (UINT16)pc; tms32025_operate(c, op));
}

static JIT_CALL UINT32 x_read(void *cpu, UINT32 addr, UINT32 b)
{
   (void)b;
   return tms32025_read((tms32025_t *)cpu, addr) & 0xFFFF;
}

static JIT_CALL UINT32 x_step(void *cpu, UINT32 pc, UINT32 b)
{
   (void)b;
   ((tms32025_t *)cpu)->pc = (UINT16)pc;
   tms32025_step((tms32025_t *)cpu);
   return 0;
}

static JIT_CALL UINT32 x_push(void *cpu, UINT32 value, UINT32 b)
{
   (void)b;
   tms32025_push((tms32025_t *)cpu, value);
   return 0;
}

static JIT_CALL UINT32 x_pop(void *cpu, UINT32 a, UINT32 b)
{
   (void)a;
   (void)b;
   return tms32025_pop((tms32025_t *)cpu);
}

static JIT_CALL UINT32 x_divide(void *cpu, UINT32 value, UINT32 count)
{
   tms32025_divide((tms32025_t *)cpu, value, count);
   return 0;
}

/******************************************************************************
 The Status
******************************************************************************/

static UINT64 make_key(const status_t *s, UINT32 pc)
{
   return (UINT64)((UINT32)s->pm << 3 | (UINT32)s->sxm << 2 | (UINT32)s->ovm << 1 | (UINT32)s->cnf) << 32
      | (pc & 0xFFFF) | (UINT32)s->arp << 16 | (UINT32)s->dp << 19;
}

#define HASH(key) ((UINT32)((key) ^ (key) >> 15 ^ (key) >> 30) & (HASH_SIZE - 1))

static void read_status(const tms32025_t *c, status_t *s)
{
   s->arp = (UINT8)(c->st0 >> 13);
   s->dp  = c->st0 & DP_REG;
   s->ovm = (c->st0 & OVM_FLAG) != 0;
   s->sxm = (c->st1 & SXM_FLAG) != 0;
   s->cnf = (c->st1 & CNF_FLAG) != 0;
   s->pm  = c->st1 & PM_REG;
}

static void set_st0(cc_t *cc, UINT32 mask, UINT32 bits)
{
   cc->s.mask0 |= mask;
   cc->s.bits0  = (cc->s.bits0 & ~mask) | bits;
}

static void set_st1(cc_t *cc, UINT32 mask, UINT32 bits)
{
   cc->s.mask1 |= mask;
   cc->s.bits1  = (cc->s.bits1 & ~mask) | bits;
}

/* To memory, as something may look at it there */
static void write_status_back(cc_t *cc)
{
   if (cc->s.mask0)
      emit_change16(E, OFS(st0), cc->s.mask0 & ~cc->s.bits0, cc->s.bits0);
   if (cc->s.mask1)
      emit_change16(E, OFS(st1), cc->s.mask1 & ~cc->s.bits1, cc->s.bits1);
}

static void forget_written(cc_t *cc)
{
   cc->s.mask0 = cc->s.bits0 = cc->s.mask1 = cc->s.bits1 = 0;
}

/******************************************************************************
 Ways Out
******************************************************************************/

static void save_registers(cc_t *cc)
{
   emit_st(E, M_32, OFS(acc), ACC);
   emit_st(E, M_32, OFS(p), PRO);
}

/* icount as it is before the instruction. T1 is lost. */
static void store_icount(cc_t *cc)
{
   emit_ld(E, M_32, T1, OFS(limit));
   emit_op(E, O_ADD, T1, T1, LEFT);
   if (cc->s.clocks)
      emit_op_imm(E, O_SUB, T1, T1, (UINT32)cc->s.clocks);
   emit_st(E, M_32, OFS(icount), T1);
}

/* A handler may look at pc, and the chip's own at the status */
static void prepare_handler(cc_t *cc)
{
   write_status_back(cc);
   store_icount(cc);
   emit_st_imm(E, M_U16, OFS(pc), cc->next_pc);
}

/* If T0 is not 0. The instruction is done, and icount is what a handler may have changed. @saved: the registers are in
 * memory. */

static void leave_if(cc_t *cc, bool saved)
{
   UINT8 *leave;

   emit_cmp_imm(E, T0, 0);
   leave = emit_jump(E, C_NE);
   COLD();
   HERE(leave);
   emit_ld(E, M_32, T0, OFS(icount));
   emit_op_imm(E, O_SUB, T0, T0, (UINT32)cc->cost);
   emit_st(E, M_32, OFS(icount), T0);
   if (!saved)
      save_registers(cc);
   write_status_back(cc);
   JMP_TO(cc->jit->exit_saved);
   COLD();
}

/* The interpreter does the instruction, and with it the block ends */
static void step_out(cc_t *cc)
{
   store_icount(cc);
   save_registers(cc);
   write_status_back(cc);
   emit_call(E, x_step, cc->pc, 0);
   JMP_TO(cc->jit->exit_saved);
}

/* The clocks so far are those of the whole way */
static void count(cc_t *cc, int clocks)
{
   if (clocks > cc->most)
      cc->most = clocks;
   emit_op_imm(E, O_SUB, LEFT, LEFT, (UINT32)clocks);
}

static int find_block(const jit_t *j, UINT64 key)
{
   int i = j->block_of[HASH(key)];
   while (i >= 0 && j->blocks[i].key != key)
      i = j->blocks[i].next;
   return i;
}

/* On to @target with the instruction done */
static void go_to(cc_t *cc, UINT32 target)
{
   jit_t *j         = cc->jit;
   const UINT64 key = make_key(&cc->s.status, target);
   const int i      = find_block(j, key);
   UINT8 *site;

   write_status_back(cc);
   count(cc, cc->s.clocks + cc->cost);

   /* Back to close by. If something has changed since the last time it is no loop that waits. */
   if (cc->loops && ((cc->pc - target) & 0xFFFF) < 8)
   {
      UINT8 *same, *back, *now;

      emit_ld(E, M_32, T0, OFS(changed));
      emit_cmp_imm(E, T0, 0);
      same = emit_jump(E, C_EQ);
      back = cc->emit.p;
      emit_st_imm(E, M_32, OFS(changed), 0);
      emit_st_imm(E, M_U8, OFS(loop_known), 0);
      COLD();
      HERE(same);
      emit_ld(E, M_32, T0, OFS(loop_skips));
      emit_op_imm(E, O_SUB, T0, T0, 1);
      now = emit_jump(E, C_BELOW);
      emit_st(E, M_32, OFS(loop_skips), T0);
      JMP_TO(back);
      HERE(now);
      emit_st_imm(E, M_U16, OFS(ppc), cc->pc);
      emit_st_imm(E, M_U16, OFS(pc), target);
      emit_st_imm(E, M_32, OFS(loop_ended), 1);
      JMP_TO(j->exit_all);
      COLD();
   }

   site = emit_jump(E, C_ALWAYS);
   if (i >= 0)
      emit_patch(site, j->blocks[i].code);
   else
   {
      link_t *link = &j->links[j->num_links];
      link->site   = site;
      link->key    = key;
      link->next   = j->links_of[HASH(key)];
      j->links_of[HASH(key)] = j->num_links++;
      COLD();
      HERE(site);
      emit_st_imm(E, M_U16, OFS(pc), target);
      JMP_TO(j->exit_all);
      COLD();
   }
}

/* To where T0 says */
static void go_to_register(cc_t *cc)
{
   emit_st(E, M_U16, OFS(pc), T0);
   write_status_back(cc);
   count(cc, cc->s.clocks + cc->cost);
   JMP_TO(cc->jit->exit_all);
}

/******************************************************************************
 Operands
******************************************************************************/

/* Those with a target, which change the address register without a bit that says so */
static bool is_branch(UINT32 op)
{
   const UINT32 high = op >> 8;
   return high == 0x5E || high == 0x5F || (high >= 0xF0 && high != 0xF7);
}

/* What an indirect address does to its register. T1 is lost. */
static void modify_ar(cc_t *cc)
{
   const int ar = AR(cc->s.status.arp);

   if (!IS_INDIRECT && !is_branch(cc->op))
      return;
   switch (cc->op & 0x70)
   {
      case 0x10: emit_add16_imm_to(E, ar, -1); break;
      case 0x20: emit_add16_imm_to(E, ar, 1); break;
      case 0x50:
         emit_ld(E, M_U16, T1, AR(0));
         emit_sub16_to(E, ar, T1);
         break;
      case 0x60:
         emit_ld(E, M_U16, T1, AR(0));
         emit_add16_to(E, ar, T1);
         break;
   }
   if (cc->op & 8)
   {
      set_st1(cc, ARB_REG, (UINT32)cc->s.status.arp << 13);
      set_st0(cc, ARP_REG, (cc->op & 7) << 13);
      cc->s.status.arp = (UINT8)(cc->op & 7);
   }
}

static UINT32 direct_address(const cc_t *cc)
{
   return (UINT32)cc->s.status.dp << 7 | (cc->op & 0x7F);
}

/* The field of a word in the chip, or -1 */
static int find_field(const cc_t *cc, UINT32 addr)
{
   if (addr >= 0x300 && addr < 0x400)
      return OFS(b1) + 2 * (int)(addr & 0xFF);
   if (addr >= 0x200 && addr < 0x300 && !cc->s.status.cnf)
      return OFS(b0) + 2 * (int)(addr & 0xFF);
   if (addr >= 0x60 && addr < 0x80)
      return OFS(b2) + 2 * (int)(addr & 0x1F);
   return -1;
}

/* T0 = the operand, with its sign if @size is M_S16. T1 and T2 are lost. */
static void read_operand(cc_t *cc, int size)
{
   const unsigned cnf = cc->s.status.cnf;
   const UINT32 addr  = direct_address(cc);

   if (IS_INDIRECT)
   {
      UINT8 *outside, *back;

      emit_ld(E, M_U16, T0, AR(cc->s.status.arp));
      emit_shift(E, K_SHR, T1, T0, 8);
      outside = emit_find_page(E, T1, OFS(jit_read) + (int)(cnf * 0x100 * sizeof(cc->dsp->jit_read[0][0])));
      emit_extend(E, M_U8, T0, T0);
      emit_index(E, T1, T0);
      emit_load(E, size, T0, T1, 0);
      back    = cc->emit.p;
      COLD();
      HERE(outside);
      prepare_handler(cc);
      emit_call(E, x_read, -1, 0);
      if (size == M_S16)
         emit_extend(E, M_S16, T0, T0);
      JMP_TO(back);
      COLD();
      modify_ar(cc);
      return;
   }
   if (find_field(cc, addr) >= 0)
      emit_ld(E, size, T0, find_field(cc, addr));
   else if (cc->dsp->jit_read[cnf][addr >> 8])
   {
      emit_pointer(E, T1, cc->dsp->jit_read[cnf][addr >> 8]);
      emit_load(E, size, T0, T1, addr & 0xFF);
   }
   else
   {
      prepare_handler(cc);
      emit_call(E, x_read, addr, 0);
      if (size == M_S16)
         emit_extend(E, M_S16, T0, T0);
   }
}

static int sign_size(const cc_t *cc)
{
   return cc->s.status.sxm ? M_S16 : M_U16;
}

/* changed |= what is in T0 and another word than T2, of 16 bits. T0 is lost. */
static void note_change(cc_t *cc)
{
   emit_op(E, O_XOR, T0, T0, T2);
   emit_extend(E, M_U16, T0, T0);
   emit_or_to(E, M_32, OFS(changed), T0);
}

/* The operand = T2. T0 and T1 are lost. */
static void write_operand(cc_t *cc)
{
   const unsigned cnf = cc->s.status.cnf;
   const int pages    = OFS(jit_write) + (int)(cnf * 0x100 * sizeof(cc->dsp->jit_write[0][0]));
   const UINT32 addr  = direct_address(cc);
   UINT8 *outside, *back;

   if (!IS_INDIRECT && find_field(cc, addr) >= 0)
   {
      if (cc->loops)
      {
         emit_ld(E, M_U16, T0, find_field(cc, addr));
         note_change(cc);
      }
      emit_st(E, M_U16, find_field(cc, addr), T2);
      return;
   }
   if (!IS_INDIRECT && addr < 0x400)
   {
      if (addr >= 0x200)                                            /* B0 is not there */
         return;
      prepare_handler(cc);
      emit_call(E, x_write, addr, -1);
      leave_if(cc, false);
      return;
   }
   if (IS_INDIRECT)
   {
      emit_ld(E, M_U16, T0, AR(cc->s.status.arp));
      modify_ar(cc);
      emit_shift(E, K_SHR, T1, T0, 8);
      outside = emit_find_page(E, T1, pages);
      emit_extend(E, M_U8, T0, T0);
      emit_index(E, T1, T0);
   }
   else
   {
      emit_ld_pointer(E, T1, pages + (int)((addr >> 8) * sizeof(cc->dsp->jit_write[0][0])));
      outside = emit_jump_null(E, T1);
   }
   if (cc->loops)
   {
      emit_load(E, M_U16, T0, T1, IS_INDIRECT ? 0 : addr & 0xFF);
      note_change(cc);
   }
   emit_store16(E, T2, T1, IS_INDIRECT ? 0 : addr & 0xFF);
   back = cc->emit.p;
   COLD();
   HERE(outside);
   prepare_handler(cc);
   emit_call(E, x_write, IS_INDIRECT ? -1 : (INT64)addr, -1);
   {
      /* As leave_if(), but this is cold already */
      UINT8 *leave;
      emit_cmp_imm(E, T0, 0);
      leave = emit_jump(E, C_NE);
      JMP_TO(back);
      HERE(leave);
      emit_ld(E, M_32, T0, OFS(icount));
      emit_op_imm(E, O_SUB, T0, T0, (UINT32)cc->cost);
      emit_st(E, M_32, OFS(icount), T0);
      save_registers(cc);
      write_status_back(cc);
      JMP_TO(cc->jit->exit_saved);
   }
   COLD();
}

/******************************************************************************
 Arithmetic
******************************************************************************/

/* T0 = the product as it is added */
static void shift_product(cc_t *cc)
{
   switch (cc->s.status.pm)
   {
      case 0: emit_mov(E, T0, PRO); break;
      case 1: emit_shift(E, K_SHL, T0, PRO, 1); break;
      case 2: emit_shift(E, K_SHL, T0, PRO, 4); break;
      case 3: emit_shift(E, K_SAR, T0, PRO, 6); break;
   }
}

/* A flag of st1 = T1, which is 1 or 0. T1 and T2 are lost. */
static void store_flag(cc_t *cc, UINT32 flag, unsigned bit)
{
   emit_shift(E, K_SHL, T1, T1, bit);
   emit_ld(E, M_U16, T2, OFS(st1));
   emit_op_imm(E, O_AND, T2, T2, 0xFFFF & ~flag);
   emit_op(E, O_OR, T2, T2, T1);
   emit_st(E, M_U16, OFS(st1), T2);
}

#define C_BIT  9
#define TC_BIT 11

static void store_carry(cc_t *cc)
{
   if (cc->keeps_carry)
      store_flag(cc, C_FLAG, C_BIT);
}

/* The accumulator is what an addition has made that has overflown. What is left of it is the nearest number of its sign. */
static void saturate(cc_t *cc, int d)
{
   emit_shift(E, K_SAR, d, ACC, 31);
   emit_op_imm(E, O_XOR, d, d, 0x80000000);
}

/* The accumulator + or - T0 */
static void accumulate(cc_t *cc, bool subtracts)
{
   UINT8 *over, *back;

   emit_op(E, subtracts ? O_SUB : O_ADD, ACC, ACC, T0);
   over = emit_jump(E, C_OVERFLOW);
   if (cc->keeps_carry)
      emit_set(E, subtracts ? C_NOT_BELOW : C_CARRY, T1);
   back = cc->emit.p;
   store_carry(cc);

   COLD();
   HERE(over);
   /* What it was before */
   if (cc->keeps_carry)
      emit_op(E, subtracts ? O_ADD : O_SUB, T1, ACC, T0);
   if (cc->s.status.ovm)
   {
      saturate(cc, T2);
      emit_mov(E, ACC, T2);
   }
   /* The carry is whether it is less than it was, or not */
   if (cc->keeps_carry)
   {
      emit_cmp(E, subtracts ? T1 : ACC, subtracts ? ACC : T1);
      emit_set(E, subtracts ? C_NOT_BELOW : C_BELOW, T1);
   }
   emit_change16(E, OFS(st0), 0, OV_FLAG);
   JMP_TO(back);
   COLD();
}

/* ADDH and SUBH: with the upper half, and the carry is only set by one of them and cleared by the other */
static void accumulate_high(cc_t *cc, bool subtracts)
{
   UINT8 *over, *back;

   read_operand(cc, M_U16);
   emit_shift(E, K_SHL, T0, T0, 16);
   emit_op(E, subtracts ? O_SUB : O_ADD, ACC, ACC, T0);
   over = emit_jump(E, C_OVERFLOW);
   if (cc->keeps_carry)
      emit_set(E, subtracts ? C_BELOW : C_CARRY, T1);
   back = cc->emit.p;
   if (cc->keeps_carry)
   {
      emit_shift(E, K_SHL, T1, T1, C_BIT);
      if (subtracts)
      {
         emit_op_imm(E, O_XOR, T1, T1, 0xFFFF);
         emit_ld(E, M_U16, T2, OFS(st1));
         emit_op(E, O_AND, T2, T2, T1);
         emit_st(E, M_U16, OFS(st1), T2);
      }
      else
         emit_or_to(E, M_U16, OFS(st1), T1);
   }
   COLD();
   HERE(over);
   if (cc->keeps_carry)
   {
      emit_op(E, subtracts ? O_ADD : O_SUB, T1, ACC, T0);
      emit_cmp(E, subtracts ? T1 : ACC, subtracts ? ACC : T1);
      emit_set(E, C_BELOW, T1);
   }
   if (cc->s.status.ovm)
   {
      saturate(cc, T2);
      emit_op_imm(E, O_AND, T2, T2, 0xFFFF0000);
      emit_extend(E, M_U16, T0, ACC);
      emit_op(E, O_OR, ACC, T0, T2);
   }
   emit_change16(E, OFS(st0), 0, OV_FLAG);
   JMP_TO(back);
   COLD();
}

/* The word of an instruction, as a number that is shifted */
static UINT32 long_immediate(const cc_t *cc, bool has_sign)
{
   return (has_sign && cc->s.status.sxm ? SEXT16(cc->word) : cc->word) << (OP_H & 15);
}

/* The product of T0 and another */
static void multiply(cc_t *cc, int size)
{
   emit_ld(E, size, T1, OFS(t));
   emit_mul(E, T0, T1);
   emit_mov(E, PRO, T0);
}

/******************************************************************************
 Instructions
******************************************************************************/

/* How an instruction is done */
enum
{
   IS_STEP = 0,                              /* by the interpreter, and the block ends with it */
   IS_OPERATION,                             /* by the interpreter's function: what it does to the status is known */
   IS_NATIVE
};

/* One with an operand, or one with a function of its own */
static int find_kind(UINT32 op)
{
   const UINT32 high = op >> 8;
   const UINT32 low  = op & 0xFF;
   /* *BR0+ and *BR0- */
   const bool reversed = ((op & 0x80) || is_branch(op)) && ((op & 0x70) == 0x40 || (op & 0x70) == 0x70);

   if (high < 0x38)
      return reversed ? IS_OPERATION : IS_NATIVE;                   /* ADD, SUB, LAC, LAR */
   if (high >= 0x60 && high < 0x78)
      return reversed ? IS_OPERATION : IS_NATIVE;                   /* SACL, SACH, SAR */
   if (high >= 0x80 && high < 0x90)
      return IS_OPERATION;                                          /* IN */
   if (high >= 0x90 && high < 0xA0)
      return reversed ? IS_OPERATION : IS_NATIVE;                   /* BIT */
   if (high >= 0xA0 && high < 0xCB)
      return IS_NATIVE;                                             /* MPYK, LARK, LDPK, LACK */
   if (high >= 0xD0 && high < 0xE0)
      return (low & 0xF8) || low > 6 ? IS_STEP : IS_NATIVE;         /* with a word */
   if (high >= 0xE0 && high < 0xF0)
      return IS_OPERATION;                                          /* OUT */
   switch (high)
   {
      /* MPY, SQRA, MPYA, MPYS, LT, LTA, LTP, LTS */
      case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x5B:
      /* ZALH, ZALS, SUBH, SUBS, ADDH, ADDS, ZALR */
      case 0x40: case 0x41: case 0x44: case 0x45: case 0x48: case 0x49: case 0x7B:
      /* XOR, OR, AND, MAR, SPL, SPH, MPYU */
      case 0x4C: case 0x4D: case 0x4E: case 0x55: case 0x7C: case 0x7D: case 0xCF:
         return reversed ? IS_OPERATION : IS_NATIVE;
      case 0x7E: case 0x7F: case 0xCC: case 0xCD:                   /* ADRK, SBRK, ADDK, SUBK */
         return IS_NATIVE;
      /* LTD, LACT, ADDC, SUBT, SUBC, ADDT, SUBB */
      case 0x3F: case 0x42: case 0x43: case 0x46: case 0x47: case 0x4A: case 0x4F:
      /* LPH, PSHD, DMOV, BITT, SQRS, SST, SST1, POPD */
      case 0x53: case 0x54: case 0x56: case 0x57: case 0x5A: case 0x78: case 0x79: case 0x7A:
         return IS_OPERATION;
      case 0xCB:                                                    /* RPTK: see divide() */
         return IS_NATIVE;
      case 0x5E: case 0x5F: case 0xF1: case 0xF2: case 0xF3: case 0xF4: case 0xF5: case 0xF6:   /* branches */
      case 0xF8: case 0xF9: case 0xFB: case 0xFE: case 0xFF:
         return reversed ? IS_STEP : IS_NATIVE;
      case 0xCE:
         switch (low)
         {
            /* DINT, ROVM, SOVM, CNFD, CNFP, RSXM, SSXM */
            case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
            case 0x08: case 0x09: case 0x0A: case 0x0B:                                         /* SPM */
            /* PAC, APAC, SPAC, SFL, SFR, CMPL */
            case 0x14: case 0x15: case 0x16: case 0x18: case 0x19: case 0x27:
            case 0x24: case 0x25: case 0x26:                                                    /* CALA, BACC, RET */
               return IS_NATIVE;
            /* RXF, SXF, FORT, ABS, PUSH, POP */
            case 0x0C: case 0x0D: case 0x0E: case 0x0F: case 0x1B: case 0x1C: case 0x1D:
            /* RTXM, STXM, NEG, RC, SC, RTC, STC */
            case 0x20: case 0x21: case 0x23: case 0x30: case 0x31: case 0x32: case 0x33:
            /* ROL, ROR, RFSM, SFSM, RHM, SHM */
            case 0x34: case 0x35: case 0x36: case 0x37: case 0x38: case 0x39:
            /* CONF, CMPR */
            case 0x3C: case 0x3D: case 0x3E: case 0x3F: case 0x50: case 0x51: case 0x52: case 0x53:
               return IS_OPERATION;
            case 0x82: case 0x92: case 0xA2: case 0xB2: case 0xC2: case 0xD2: case 0xE2: case 0xF2:             /* NORM */
               return IS_OPERATION;
         }
         return IS_STEP;
   }
   return IS_STEP;
}

/* Whether all there is of a carry from before is gone with it, and whether it looks at that */
static bool sets_carry(UINT32 op)
{
   const UINT32 high = op >> 8;

   if (find_kind(op) != IS_NATIVE)
      return false;
   if (high < 0x20)
      return true;
   if (high >= 0xD0 && high < 0xE0)
      return (op & 0xFF) == 2 || (op & 0xFF) == 3;
   if (high == 0xCE)
      return (op & 0xFF) == 0x15 || (op & 0xFF) == 0x16 || (op & 0xFF) == 0x18 || (op & 0xFF) == 0x19;
   return high == 0x39 || high == 0x3A || high == 0x3B || high == 0x3D || high == 0x5B || high == 0x45
         || high == 0x49 || high == 0xCC || high == 0xCD;
}

static bool has_word(UINT32 op)
{
   return is_branch(op) || (op >> 8 >= 0xD0 && op >> 8 < 0xE0);
}

/* With the one that a repetition has after it, that is not in the count of the words of an instruction */
static bool is_division(UINT32 op, UINT32 next)
{
   return op >> 8 == 0xCB && next >> 8 == 0x47 && (!(next & 0x80) || !(next & 0x78));
}

static bool leaves_carry_alone(UINT32 op)
{
   return find_kind(op) == IS_NATIVE && !is_branch(op) && op >> 8 != 0xCB
         && !(op >> 8 == 0xCE && (op & 0xFF) >= 0x24 && (op & 0xFF) <= 0x26);
}

static void divide(cc_t *cc)
{
   const UINT32 times = (cc->op & 0xFF) + 1;
   const UINT32 addr  = (UINT32)cc->s.status.dp << 7 | (cc->word & 0x7F);

   cc->op      = cc->word;
   cc->next_pc = (cc->pc + 2) & 0xFFFF;
   cc->cost    = (int)(2 + times) * CLK;
   if (IS_INDIRECT)
   {
      UINT8 *outside;

      emit_ld(E, M_U16, T0, AR(cc->s.status.arp));
      emit_shift(E, K_SHR, T1, T0, 8);
      outside = emit_find_page(E, T1, OFS(jit_read) + (int)(cc->s.status.cnf * 0x100 * sizeof(cc->dsp->jit_read[0][0])));
      emit_extend(E, M_U8, T0, T0);
      emit_index(E, T1, T0);
      emit_load(E, sign_size(cc), T0, T1, 0);
      COLD();
      HERE(outside);
      step_out(cc);
      COLD();
   }
   else if (find_field(cc, addr) < 0 && !cc->dsp->jit_read[cc->s.status.cnf][addr >> 8])
   {
      step_out(cc);
      cc->done = true;
      return;
   }
   else
      read_operand(cc, sign_size(cc));
   emit_shift(E, K_SHL, T0, T0, 15);
   emit_st(E, M_32, OFS(acc), ACC);
   emit_call(E, x_divide, -1, times);
   emit_ld(E, M_32, ACC, OFS(acc));
}

static void branch(cc_t *cc)
{
   const UINT32 high = OP_H;
   UINT8 *not_taken;
   int condition     = C_NE;                 /* to take it */
   cc_t before;

   if (high == 0xFF || high == 0xFE)                                /* B, CALL */
   {
      if (high == 0xFE)
         emit_call(E, x_push, cc->next_pc, 0);
      modify_ar(cc);
      go_to(cc, cc->word);
      cc->done = true;
      return;
   }
   if (high == 0xFB)                                                /* BANZ: what it was before */
      emit_ld(E, M_U16, T0, AR(cc->s.status.arp));
   modify_ar(cc);
   switch (high)
   {
      case 0x5E: emit_test16(E, OFS(st1), C_FLAG); break;           /* BC, BNC */
      case 0x5F: emit_test16(E, OFS(st1), C_FLAG);  condition = C_EQ; break;
      case 0xF9: emit_test16(E, OFS(st1), TC_FLAG); break;          /* BBNZ, BBZ */
      case 0xF8: emit_test16(E, OFS(st1), TC_FLAG); condition = C_EQ; break;
      case 0xFB: emit_cmp_imm(E, T0, 0); break;
      default:
         emit_cmp_imm(E, ACC, 0);
         condition = high == 0xF1 ? C_GT : high == 0xF2 ? C_LE : high == 0xF3 ? C_LT
               : high == 0xF4 ? C_GE : high == 0xF5 ? C_NE : C_EQ;
         break;
   }
   {
      static const UINT8 others[7] = { 0, C_NE, C_EQ, C_GE, C_LT, C_GT, C_LE };
      not_taken = emit_jump(E, others[condition]);
   }
   before = *cc;
   go_to(cc, cc->word);
   cc->s  = before.s;
   HERE(not_taken);
}

static void native(cc_t *cc)
{
   const UINT32 high = OP_H;

   if (is_branch(cc->op))
   {
      branch(cc);
      return;
   }
   if (high < 0x10 || (high < 0x30 && high >= 0x20) || (high >= 0x10 && high < 0x20))           /* ADD, SUB, LAC */
   {
      read_operand(cc, sign_size(cc));
      emit_shift(E, K_SHL, T0, T0, high & 15);
      if (high >= 0x20)
         emit_mov(E, ACC, T0);
      else
         accumulate(cc, high >= 0x10);
      return;
   }
   if (high < 0x38)                                                 /* LAR */
   {
      read_operand(cc, M_U16);
      emit_st(E, M_U16, AR(high & 7), T0);
      return;
   }
   if (high >= 0x60 && high < 0x70)                                 /* SACL, SACH */
   {
      emit_shift(E, K_SHL, T2, ACC, high & 7);
      if (high >= 0x68)
         emit_shift(E, K_SHR, T2, T2, 16);
      write_operand(cc);
      return;
   }
   if (high >= 0x70 && high < 0x78)                                 /* SAR */
   {
      emit_ld(E, M_U16, T2, AR(high & 7));
      write_operand(cc);
      return;
   }
   if (high >= 0x90 && high < 0xA0)                                 /* BIT */
   {
      read_operand(cc, M_U16);
      emit_shift(E, K_SHR, T1, T0, 15 - (high & 15));
      emit_op_imm(E, O_AND, T1, T1, 1);
      store_flag(cc, TC_FLAG, TC_BIT);
      return;
   }
   if (high >= 0xA0 && high < 0xC0)                                 /* MPYK */
   {
      emit_mov_imm(E, T0, (UINT32)((INT32)(INT16)(UINT16)(cc->op << 3) >> 3));
      multiply(cc, M_S16);
      return;
   }
   if (high >= 0xC0 && high < 0xC8)                                 /* LARK */
   {
      emit_st_imm(E, M_U16, AR(high & 7), OP_L);
      return;
   }
   if (high >= 0xD0 && high < 0xE0)
   {
      const UINT32 value = long_immediate(cc, (OP_L >= 1 && OP_L <= 3));

      switch (OP_L)
      {
         case 0: emit_st_imm(E, M_U16, AR(high & 7), cc->word); return;       /* LRLK */
         case 1: emit_mov_imm(E, ACC, value); return;                         /* LALK */
         case 2: case 3:                                                      /* ADLK, SBLK */
            emit_mov_imm(E, T0, value);
            accumulate(cc, OP_L == 3);
            return;
         case 4: emit_op_imm(E, O_AND, ACC, ACC, value); return;              /* ANDK, ORK, XORK */
         case 5: emit_op_imm(E, O_OR, ACC, ACC, value); return;
         default: emit_op_imm(E, O_XOR, ACC, ACC, value); return;
      }
   }
   switch (high)
   {
      case 0x38:                                                    /* MPY, MPYU */
         read_operand(cc, M_S16);
         multiply(cc, M_S16);
         break;
      case 0xCF:
         read_operand(cc, M_U16);
         multiply(cc, M_U16);
         break;
      case 0x3A: case 0x3B:                                         /* MPYA, MPYS */
         shift_product(cc);
         accumulate(cc, high == 0x3B);
         read_operand(cc, M_S16);
         multiply(cc, M_S16);
         break;
      case 0x39:                                                    /* SQRA */
         shift_product(cc);
         accumulate(cc, false);
         read_operand(cc, M_S16);
         emit_st(E, M_U16, OFS(t), T0);
         emit_mul(E, T0, T0);
         emit_mov(E, PRO, T0);
         break;
      case 0x3C: case 0x3D: case 0x3E: case 0x5B:                   /* LT, LTA, LTP, LTS */
         read_operand(cc, M_U16);
         emit_st(E, M_U16, OFS(t), T0);
         if (high == 0x3C)
            break;
         shift_product(cc);
         if (high == 0x3E)
            emit_mov(E, ACC, T0);
         else
            accumulate(cc, high == 0x5B);
         break;
      case 0x40: case 0x7B:                                         /* ZALH, ZALR */
         read_operand(cc, M_U16);
         emit_shift(E, K_SHL, ACC, T0, 16);
         if (high == 0x7B)
            emit_op_imm(E, O_OR, ACC, ACC, 0x8000);
         break;
      case 0x41:                                                    /* ZALS */
         read_operand(cc, M_U16);
         emit_mov(E, ACC, T0);
         break;
      case 0x44: case 0x48: accumulate_high(cc, high == 0x44); break;
      case 0x45: case 0x49:                                         /* SUBS, ADDS */
         read_operand(cc, M_U16);
         accumulate(cc, high == 0x45);
         break;
      case 0x4C: case 0x4D: case 0x4E:
         read_operand(cc, M_U16);
         emit_op(E, high == 0x4C ? O_XOR : high == 0x4D ? O_OR : O_AND, ACC, ACC, T0);
         break;
      case 0x55: modify_ar(cc); break;                              /* MAR, and NOP */
      case 0x7C: case 0x7D:                                         /* SPL, SPH */
         shift_product(cc);
         emit_shift(E, K_SHR, T2, T0, high == 0x7D ? 16 : 0);
         write_operand(cc);
         break;
      case 0x7E: emit_add16_imm_to(E, AR(cc->s.status.arp), (int)OP_L); break;
      case 0x7F: emit_add16_imm_to(E, AR(cc->s.status.arp), -(int)OP_L); break;
      case 0xC8: case 0xC9:                                         /* LDPK */
         cc->s.status.dp = (UINT16)(cc->op & DP_REG);
         set_st0(cc, DP_REG, cc->op & DP_REG);
         break;
      case 0xCA: emit_mov_imm(E, ACC, OP_L); break;                 /* LACK */
      case 0xCB: divide(cc); break;
      case 0xCC: case 0xCD:                                         /* ADDK, SUBK */
         emit_mov_imm(E, T0, OP_L);
         accumulate(cc, high == 0xCD);
         break;
      case 0xCE:
         switch (OP_L)
         {
            case 0x01: set_st0(cc, INTM_FLAG, INTM_FLAG); break;
            case 0x02: case 0x03:
               cc->s.status.ovm = OP_L == 3;
               set_st0(cc, OVM_FLAG, OP_L == 3 ? OVM_FLAG : 0);
               break;
            case 0x04: case 0x05:
               cc->s.status.cnf = OP_L == 5;
               set_st1(cc, CNF_FLAG, OP_L == 5 ? CNF_FLAG : 0);
               break;
            case 0x06: case 0x07:
               cc->s.status.sxm = OP_L == 7;
               set_st1(cc, SXM_FLAG, OP_L == 7 ? SXM_FLAG : 0);
               break;
            case 0x08: case 0x09: case 0x0A: case 0x0B:
               cc->s.status.pm = (UINT8)(OP_L & 3);
               set_st1(cc, PM_REG, OP_L & 3);
               break;
            case 0x14:
               shift_product(cc);
               emit_mov(E, ACC, T0);
               break;
            case 0x15: case 0x16:
               shift_product(cc);
               accumulate(cc, OP_L == 0x16);
               break;
            case 0x18:
               if (cc->keeps_carry)
                  emit_shift(E, K_SHR, T1, ACC, 31);
               emit_shift(E, K_SHL, ACC, ACC, 1);
               store_carry(cc);
               break;
            case 0x19:
               if (cc->keeps_carry)
                  emit_op_imm(E, O_AND, T1, ACC, 1);
               emit_shift(E, cc->s.status.sxm ? K_SAR : K_SHR, ACC, ACC, 1);
               store_carry(cc);
               break;
            case 0x27: emit_op_imm(E, O_XOR, ACC, ACC, 0xFFFFFFFF); break;
            case 0x24: case 0x25:                                   /* CALA, BACC */
               if (OP_L == 0x24)
                  emit_call(E, x_push, cc->next_pc, 0);
               emit_mov(E, T0, ACC);
               go_to_register(cc);
               cc->done = true;
               break;
            case 0x26:
               emit_call(E, x_pop, 0, 0);
               go_to_register(cc);
               cc->done = true;
               break;
         }
         break;
   }
}

/* By the interpreter's function, which has all it needs in memory */
static void operate(cc_t *cc)
{
   store_icount(cc);
   save_registers(cc);
   write_status_back(cc);
   forget_written(cc);
   emit_call(E, x_operate, cc->op, cc->next_pc);
   /* It has set the address register that is used, but SST and SST1 don't */
   if (OP_H != 0xCE && OP_H != 0x78 && OP_H != 0x79 && IS_INDIRECT && (cc->op & 8))
      cc->s.status.arp = (UINT8)(cc->op & 7);
   leave_if(cc, true);
   emit_ld(E, M_32, ACC, OFS(acc));
   emit_ld(E, M_32, PRO, OFS(p));
}

/******************************************************************************
 Blocks
******************************************************************************/

static UINT16 program_word(const tms32025_t *c, UINT32 pc)
{
   return c->program[pc >> TMS32025_PAGE_SHIFT & (TMS32025_PAGES - 1)][pc & TMS32025_PAGE_MASK];
}

/* Whether blocks can be made of it */
static bool is_program(const tms32025_t *c, UINT32 pc)
{
   return pc < 0xFF00 && c->program[pc >> TMS32025_PAGE_SHIFT]
         && c->program[(pc + 2) >> TMS32025_PAGE_SHIFT & (TMS32025_PAGES - 1)];
}

/* Where data is read and written without a handler. With CNF there is nothing at 200. */
static void find_pages(tms32025_t *c)
{
   static const UINT16 nothing[0x100];
   unsigned cnf, i;

   for (cnf = 0; cnf < 2; cnf++)
   {
      for (i = 4; i < 0x100; i++)
      {
         const unsigned page     = i >> (TMS32025_PAGE_SHIFT - 8);
         const unsigned in_page  = i << 8 & TMS32025_PAGE_MASK;
         c->jit_read[cnf][i]     = c->read_page[page] ? c->read_page[page] + in_page : NULL;
         c->jit_write[cnf][i]    = c->bus->data[page] ? c->bus->data[page] + in_page : NULL;
      }
      c->jit_read[cnf][0]  = c->jit_read[cnf][1]  = NULL;
      c->jit_write[cnf][0] = c->jit_write[cnf][1] = NULL;
      c->jit_read[cnf][2]  = cnf ? nothing : c->b0;
      c->jit_write[cnf][2] = cnf ? NULL : c->b0;
      c->jit_read[cnf][3]  = c->b1;
      c->jit_write[cnf][3] = c->b1;
   }
}

/* Writes to data that is this program as well have to be seen */
static void mark(tms32025_t *c, UINT32 pc)
{
   jit_t *j = c->jit;
   unsigned i;

   if (j->has_code[pc >> 5] >> (pc & 31) & 1)
      return;
   j->has_code[pc >> 5] |= (UINT32)1 << (pc & 31);
   for (i = 0; i < TMS32025_PAGES; i++)
      if (j->program_of[i] == (INT8)(pc >> TMS32025_PAGE_SHIFT))
      {
         const unsigned part = i << (TMS32025_PAGE_SHIFT - 8) | (pc >> 8 & 15);
         c->jit_write[0][part] = NULL;
         c->jit_write[1][part] = NULL;
      }
}

void tms32025_jit_flush(tms32025_t *c)
{
   jit_t *j = c->jit;
   int i;

   memset(j->has_code, 0, sizeof(j->has_code));
   for (i = 0; i < HASH_SIZE; i++)
      j->block_of[i] = j->links_of[i] = -1;
   j->num_blocks = 0;
   j->num_links  = 0;
   j->window     = j->code;
   j->hot        = j->code + FIRST_BLOCK;
   j->cold       = j->code + COLD_START;
   j->flushed    = true;
   find_pages(c);
}

void tms32025_jit_written(tms32025_t *c, UINT32 addr)
{
   if (c->jit->has_code[(addr & 0xFFFF) >> 5] >> (addr & 31) & 1)
      tms32025_jit_flush(c);
}

void tms32025_jit_data_written(tms32025_t *c, UINT32 addr)
{
   const INT8 page = c->jit->program_of[addr >> TMS32025_PAGE_SHIFT];

   if (page >= 0)
      tms32025_jit_written(c, (UINT32)page << TMS32025_PAGE_SHIFT | (addr & TMS32025_PAGE_MASK));
}

/* One instruction. @op has been looked at already. */
static void translate(cc_t *cc)
{
   const int kind = find_kind(cc->op);

   cc->cost = (has_word(cc->op) || (OP_H >= 0x80 && OP_H < 0x90) || (OP_H >= 0xE0 && OP_H < 0xF0)
         || (OP_H == 0xCE && OP_L >= 0x24 && OP_L <= 0x26) ? 2 : 1) * CLK;
   if (kind == IS_STEP || (OP_H == 0xCB && !is_division(cc->op, cc->word)))
   {
      step_out(cc);
      cc->done = true;
   }
   else if (kind == IS_NATIVE)
      native(cc);
   else
      operate(cc);
   cc->s.clocks += cc->cost;
   if (cc->s.clocks > cc->most)
      cc->most = cc->s.clocks;
}

static const block_t *compile(tms32025_t *c, const status_t *status, UINT32 start)
{
   const UINT64 key = make_key(status, start);
   jit_t *j         = c->jit;
   UINT32 places[MAX_INSTS];
   bool keeps[MAX_INSTS];
   cc_t here;
   cc_t *cc         = &here;
   UINT8 *hot, *cold, *limit, *no_time;
   block_t *b;
   UINT32 pc        = start;
   bool keep        = true;
   int clocks       = 0;
   int i, n, index;

   if (j->hot > j->window + COLD_START - BLOCK_ROOM || j->cold > j->window + JIT_WINDOW - BLOCK_ROOM)
   {
      j->window += JIT_WINDOW;
      j->hot     = j->window;
      j->cold    = j->window + COLD_START;
   }
   if (j->num_blocks >= MAX_BLOCKS || j->num_links > MAX_LINKS - 2 * MAX_INSTS || j->window >= j->code + CODE_SIZE)
      tms32025_jit_flush(c);

   /* The instructions of it, and then from the last one on whether their carry is looked at */
   for (n = 0; n < MAX_INSTS && clocks < MAX_CLOCKS && is_program(c, pc); n++)
   {
      const UINT32 op   = program_word(c, pc);
      const UINT32 next = program_word(c, (pc + 1) & 0xFFFF);

      places[n] = pc;
      clocks   += is_division(op, next) ? (int)(op & 0xFF) * CLK : 2 * CLK;
      pc       += has_word(op) || is_division(op, next) ? 2 : 1;
      if (find_kind(op) == IS_STEP || op >> 8 == 0xFE || op >> 8 == 0xFF || (op >> 8 == 0xCB && !is_division(op, next))
            || (op >> 8 == 0xCE && (op & 0xFF) >= 0x24 && (op & 0xFF) <= 0x26))
      {
         n++;
         break;
      }
   }
   for (i = n; i-- > 0; )
   {
      const UINT32 op = program_word(c, places[i]);

      keeps[i] = keep;
      if (sets_carry(op))
         keep  = false;
      else if (!leaves_carry_alone(op))
         keep  = true;
   }

   memset(cc, 0, sizeof(*cc));
   cc->dsp        = c;
   cc->jit        = j;
   cc->s.status   = *status;
   cc->loops      = c->bus->steady != NULL;
   index          = j->num_blocks++;
   b              = &j->blocks[index];
   b->key         = key;
   b->code        = j->hot;
   b->next        = j->block_of[HASH(key)];
   j->block_of[HASH(key)] = index;
   hot            = j->hot;
   cold           = j->cold;
   cc->emit.p     = hot;
   cc->emit.other = cold;

   jit_memory_writable(true);
   no_time        = emit_check_limit(E, &limit);
   COLD();
   HERE(no_time);
   emit_st_imm(E, M_U16, OFS(pc), start);
   JMP_TO(j->exit_all);
   COLD();
   for (i = 0; i < n && !cc->done; i++)
   {
      cc->pc          = places[i];
      cc->op          = program_word(c, cc->pc);
      cc->word        = program_word(c, (cc->pc + 1) & 0xFFFF);
      cc->next_pc     = (cc->pc + (has_word(cc->op) ? 2 : 1)) & 0xFFFF;
      cc->keeps_carry = keeps[i];
      mark(c, cc->pc);
      if (has_word(cc->op) || cc->op >> 8 == 0xCB)
         mark(c, (cc->pc + 1) & 0xFFFF);
      translate(cc);
   }
   if (!cc->done)
   {
      cc->cost = 0;
      cc->pc   = cc->next_pc + 0x100;        /* this is no loop */
      go_to(cc, cc->next_pc);
   }
   b->cost = cc->most;
   emit_set_limit(limit, cc->most);
   j->hot  = cc->emit.p;
   j->cold = cc->emit.other;
   jit_memory_publish(hot, j->hot, j->run_distance);
   jit_memory_publish(cold, j->cold, j->run_distance);

   /* Those that want to come here. The list is of a hash, so that others stay in it. */
   {
      int *link = &j->links_of[HASH(key)];
      while ((i = *link) >= 0)
      {
         if (j->links[i].key == key)
         {
            emit_patch(j->links[i].site, b->code);
            jit_memory_publish(j->links[i].site, j->links[i].site + 4, j->run_distance);
            *link = j->links[i].next;
         }
         else
            link = &j->links[i].next;
      }
   }
   jit_memory_writable(false);
   return b;
}

/******************************************************************************
 Interface
******************************************************************************/

bool tms32025_jit_create(tms32025_t *c)
{
   jit_t *j = (jit_t *)calloc(1, sizeof(*j));
   cc_t here;
   cc_t *cc = &here;
   int i, k;

   if (!j)
      return false;
   j->code = jit_memory_take(CODE_SIZE, &j->run_distance);
   if (!j->code)
   {
      free(j);
      ErrorLog("There is no memory for the TMS32025's recompiler. The interpreter is used.");
      return false;
   }
   for (i = 0; i < TMS32025_PAGES; i++)
   {
      j->program_of[i] = -1;
      for (k = 0; k < TMS32025_PAGES; k++)
         if (c->bus->data[i] && c->bus->data[i] == c->program[k])
            j->program_of[i] = (INT8)k;
   }

   memset(cc, 0, sizeof(*cc));
   jit_memory_writable(true);
   cc->emit.p = j->code + JIT_UNWIND_SIZE;
   j->begin   = cc->emit.p + j->run_distance;
   emit_add_unwind(j->code, CODE_SIZE, cc->emit.p);
   emit_begin(E);
   j->enter   = cc->emit.p + j->run_distance;
   emit_ld(E, M_32, ACC, OFS(acc));
   emit_ld(E, M_32, PRO, OFS(p));
   emit_ld(E, M_32, LEFT, OFS(icount));
   emit_ld(E, M_32, T0, OFS(limit));
   emit_op(E, O_SUB, LEFT, LEFT, T0);
   emit_ld_pointer(E, T1, OFS(jit_entry));
   emit_jump_pointer(E, T1);
   j->exit_all = cc->emit.p;
   emit_ld(E, M_32, T0, OFS(limit));
   emit_op(E, O_ADD, T0, T0, LEFT);
   emit_st(E, M_32, OFS(icount), T0);
   save_registers(cc);
   j->exit_saved = cc->emit.p;
   emit_end(E);
   jit_memory_publish(j->code, j->code + FIRST_BLOCK, j->run_distance);
   jit_memory_writable(false);
   c->jit = j;
   tms32025_jit_flush(c);
   return true;
}

void tms32025_jit_free(tms32025_t *c)
{
   jit_t *j = c->jit;

   emit_remove_unwind(j->code);
   jit_memory_give(j->code, CODE_SIZE);
   free(j);
   c->jit = NULL;
}

void tms32025_jit_run(tms32025_t *c)
{
   jit_t *j = c->jit;

   do
   {
      const block_t *b;
      status_t status;
      int i;

      if (((c->ifr & c->imr) && !(c->st0 & INTM_FLAG)) || !is_program(c, c->pc))
      {
         tms32025_step(c);
         if (c->dead)
            return;
         continue;
      }
      read_status(c, &status);
      i = find_block(j, make_key(&status, c->pc));
      b = i >= 0 ? &j->blocks[i] : compile(c, &status, c->pc);
      if (c->icount - c->limit < b->cost)
      {
         tms32025_interpret(c);
         return;
      }
      c->opcode     = 0x5500;                /* any but EINT, after which there is no interrupt */
      c->loop_ended = 0;
      c->jit_entry  = b->code + j->run_distance;
      emit_enter(j->begin, c, j->enter);
      if (c->loop_ended || c->dead)
         return;
   } while (c->icount > c->limit);
}

#endif  /* TMS32025_JIT */
