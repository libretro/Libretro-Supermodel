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
 * R4650Jit32.c
 *
 * The R4650's instructions for hosts of 32 bits. See R4650Jit32.h, and R4650JitBlocks.h for how it works.
 */

#include "R4650Jit32.h"

#ifdef R4650_JIT_32

#include <string.h>

#define GPR(n)       (OFS(r) + 8 * (int)(n))             /* of hosts with the lower half first */
#define HIGH(ofs)    ((ofs) + 4)
#define FCR31        OFS(fcr31)
#define FCR31_TRUE   0x800000                            /* what C.cond has found */

/* Where a number of the FPU is, and the half of it that a single is in */
#define FPR64_OF(mode, n)  (OFS(f) + 8 * (int)((mode) & KEY_FR ? (n) : (n) & ~1u))
#define FPR32_OF(mode, n)  ((mode) & KEY_FR ? FPR64_OF(mode, n) : FPR64_OF(mode, n) + 4 * (int)((n) & 1))
#define FPR64(n)           FPR64_OF(cc->mode, n)
#define FPR32(n)           FPR32_OF(cc->mode, n)

#ifdef HAVE_JIT_FPU
#define HAS_FPU      true
#else
#define HAS_FPU      false
#endif

#define HERE(at)     r4650_host_patch(at, cc->p)
#define JMP_TO(to)   r4650_host_patch(e_jump(cc, C_ALWAYS), to)

/******************************************************************************
 What Blocks Call
******************************************************************************/

/* Loads and stores leave the value in the CPU, or take it from there */
#define MODE(c)      ((c)->cp0[R4650_SR] & R4650_FR ? KEY_FR : 0)

static UINT32 JIT_ABI x_step(r4650_t *c, UINT32 a, UINT32 b)
{
   (void)a;
   (void)b;
   r4650_step(c);
   return 0;
}

static UINT32 JIT_ABI x_step_in_block(r4650_t *c, UINT32 pc, UINT32 b)
{
   (void)b;
   return r4650_step_in_block(c, pc);
}

static UINT32 JIT_ABI x_looped(r4650_t *c, UINT32 a, UINT32 b)
{
   (void)a;
   (void)b;
   return r4650_looped(c);
}

static UINT32 JIT_ABI x_compute(r4650_t *c, UINT32 op, UINT32 b)
{
   (void)b;
   r4650_compute(c, op);
   return 0;
}

static UINT32 get32(const r4650_t *c, unsigned n)
{
   UINT32 v;
   memcpy(&v, (const UINT8 *)c + FPR32_OF(MODE(c), n), 4);
   return v;
}

static void set32(r4650_t *c, unsigned n, UINT32 v)
{
   memcpy((UINT8 *)c + FPR32_OF(MODE(c), n), &v, 4);
}

static UINT64 *number64(r4650_t *c, unsigned n)
{
   return &c->f[MODE(c) ? n : n & ~1u];
}

/* A number that is too small, or 0 */
static UINT32 JIT_ABI x_flush(r4650_t *c, UINT32 fd, UINT32 is_double)
{
   if (is_double)
   {
      UINT64 *v = number64(c, fd);
      if (*v << 1)
         *v     = r4650_flush64(c, *v);
   }
   else if (get32(c, fd) << 1)
      set32(c, fd, r4650_flush32(c, get32(c, fd)));
   return 0;
}

static UINT32 JIT_ABI x_load(r4650_t *c, UINT32 addr, UINT32 op)
{
   const UINT32 kind = op >> 26;
   const unsigned rt = op >> 16 & 31;
   const UINT64 v    = r4650_load(c, addr & c->mask, op);

   if (kind == 0x31)
      set32(c, rt, (UINT32)v);
   else if (kind == 0x35)
      *number64(c, rt) = v;
   else if (rt)
      c->r[rt] = v;
   return 0;
}

static UINT32 JIT_ABI x_store(r4650_t *c, UINT32 addr, UINT32 op)
{
   const UINT32 kind = op >> 26;
   const unsigned rt = op >> 16 & 31;

   r4650_store(c, addr & c->mask, kind == 0x39 ? get32(c, rt) : kind == 0x3D ? *number64(c, rt) : c->r[rt], op);
   return 0;
}

static UINT32 JIT_ABI x_written(r4650_t *c, UINT32 addr, UINT32 size)
{
   r4650_jit_written(c, addr, size);
   return 0;
}

const jit_function_t r4650_jit_functions[X_COUNT] =
{
   x_step, x_step_in_block, x_looped, x_compute, x_flush, x_load, x_store, x_written
};

/******************************************************************************
 The CPU's Registers in the Host's
******************************************************************************/

#define IS_WORD(n)   (cc->s.words >> (n) & 1)

/* The register that has the lower half of r[n]. Two of them at a time stay. */
static int get(cc_t *cc, unsigned n)
{
   int i = r4650_jit_find(cc, n);

   if (i < 0)
   {
      i = r4650_jit_take(cc, n);
      e_ld(cc, r4650_hosts[i], GPR(n));
   }
   return r4650_hosts[i];
}

/* The one that the lower half is to be put into */
static int set(cc_t *cc, unsigned n, bool is_word)
{
   const UINT32 bit = (UINT32)1 << n;
   int i;

   cc->s.known &= ~bit;
   cc->s.words  = is_word ? cc->s.words | bit : cc->s.words & ~bit;
   i            = r4650_jit_find(cc, n);
   if (i < 0)
      i = r4650_jit_take(cc, n);
   return r4650_hosts[i];
}

/* What an instruction gives, in @reg: 32 bits with a sign. T1 is lost. */
static void put_word(cc_t *cc, unsigned n, int reg)
{
   int d;

   if (!n)
      return;
   d = set(cc, n, true);
   e_mov(cc, d, reg);
   e_st(cc, GPR(n), d);
   e_shift(cc, K_SAR, T1, d, 31);
   e_st(cc, HIGH(GPR(n)), T1);
}

/* The same without a sign. @is_word: it is less than 2^31. */
static void put_unsigned(cc_t *cc, unsigned n, int reg, bool is_word)
{
   int d;

   if (!n)
      return;
   d = set(cc, n, is_word);
   e_mov(cc, d, reg);
   e_st(cc, GPR(n), d);
   e_st_imm(cc, HIGH(GPR(n)), 0);
}

static void put_halves(cc_t *cc, unsigned n, int low, int high)
{
   int d;

   if (!n)
      return;
   d = set(cc, n, false);
   e_mov(cc, d, low);
   e_st(cc, GPR(n), d);
   e_st(cc, HIGH(GPR(n)), high);
}

void r4650_host_put_imm(cc_t *cc, unsigned n, UINT32 v)
{
   int d;

   if (!n)
      return;
   d              = set(cc, n, true);
   cc->s.known   |= (UINT32)1 << n;
   cc->s.value[n] = (INT32)v;
   e_mov_imm(cc, d, v);
   e_st(cc, GPR(n), d);
   e_st_imm(cc, HIGH(GPR(n)), v >> 31 ? ~(UINT32)0 : 0);
}

/* Nothing is known but that r0 is 0 */
static void forget(cc_t *cc)
{
   cc->s.known   = 1;
   cc->s.words   = 1;
   cc->s.spoiled = false;
}

/******************************************************************************
 Ways Out
******************************************************************************/

/* cpu->cycles as they are before the instruction. T2 is lost. */
static void store_cycles(cc_t *cc)
{
   e_ld(cc, T2, OFS(stop));
   e_op(cc, O_ADD, T2, T2, LEFT);
   if (cc->s.cycles)
      e_op_imm(cc, O_SUB, T2, T2, (UINT32)cc->s.cycles);
   e_st(cc, OFS(cycles), T2);
}

void r4650_host_spoil(cc_t *cc)
{
   if (!cc->s.spoiled)
      e_st_imm(cc, OFS(idle.spoiled), 1);
   cc->s.spoiled = true;
}

/* Where it goes on after the instruction */
static void store_next_pc(cc_t *cc)
{
   if (!cc->s.slot)
      e_st_imm(cc, OFS(pc), cc->pc + 4);
   else if (!cc->s.to_register)
      e_st_imm(cc, OFS(pc), cc->s.target);
   else
   {
      e_ld(cc, T2, OFS(jit_target));
      e_st(cc, OFS(pc), T2);
   }
}

/* After an instruction that was done by a function: the loop is left if something wants that. cpu->cycles is not
 * to change but for it. */
static UINT8 *stopped(cc_t *cc)
{
   e_ld(cc, T2, OFS(stop));
   e_cmp_imm(cc, T2, R4650_LEAVE);
   return e_jump(cc, C_EQ);
}

static void count_one(cc_t *cc)
{
   e_ld(cc, T2, OFS(cycles));
   e_op_imm(cc, O_SUB, T2, T2, 1);
   e_st(cc, OFS(cycles), T2);
}

static void leave_after(cc_t *cc)
{
   count_one(cc);
   store_next_pc(cc);
   JMP_TO(cc->jit->exit_pc);
}

/* The CPU is at the delay slot @pc of a jump that is taken */
static void store_slot(cc_t *cc, UINT32 pc)
{
   e_st_imm(cc, OFS(pc), pc);
   if (cc->s.to_register)
   {
      e_ld(cc, T2, OFS(jit_target));
      e_st(cc, OFS(next_pc), T2);
   }
   else
      e_st_imm(cc, OFS(next_pc), cc->s.target);
   e_st8_imm(cc, OFS(in_delay), 1);
}

void r4650_host_step_out(cc_t *cc)
{
   store_cycles(cc);
   if (cc->s.slot)
   {
      store_slot(cc, cc->pc);
      e_call(cc, X_STEP, -1, 0, 0);
   }
   else
      e_call(cc, X_STEP_IN_BLOCK, -1, cc->pc, 0);
   JMP_TO(cc->jit->exit_raw);
}

/* The interpreter does it, and the block goes on */
static void step_over(cc_t *cc)
{
   UINT8 *on;

   if (cc->s.slot)
   {
      r4650_host_step_out(cc);
      cc->done = true;
      return;
   }
   store_cycles(cc);
   e_call(cc, X_STEP_IN_BLOCK, -1, cc->pc, 0);
   e_cmp_imm(cc, T0, 0);
   on = e_jump(cc, C_NE);
   JMP_TO(cc->jit->exit_raw);
   HERE(on);
   r4650_jit_forget(cc, 0);
   forget(cc);
}

void r4650_host_count(cc_t *cc)
{
   e_op_imm(cc, O_SUB, LEFT, LEFT, (UINT32)cc->s.cycles);
}

UINT8 *r4650_host_jump(cc_t *cc)
{
   return e_jump(cc, C_ALWAYS);
}

void r4650_host_leave_to(cc_t *cc, UINT32 pc)
{
   e_st_imm(cc, OFS(pc), pc);
   JMP_TO(cc->jit->exit_cycles);
}

void r4650_host_set_target(cc_t *cc)
{
   e_st(cc, OFS(jit_target), get(cc, RS));
}

void r4650_host_go_to_target(cc_t *cc)
{
   UINT8 *unaligned, *unknown;

   r4650_host_count(cc);
   e_ld(cc, T0, OFS(jit_target));
   e_op_imm(cc, O_AND, T1, T0, 3);
   unaligned = e_jump(cc, C_NE);
   if (cc->mode)
      e_op_imm(cc, O_OR, T0, T0, cc->mode);
   e_shift(cc, K_SHL, T1, T0, 30 - TARGET_BITS);
   e_shift(cc, K_SHR, T1, T1, 32 - TARGET_BITS);
   e_shift(cc, K_SHL, T1, T1, 3);
   e_op_imm(cc, O_ADD, T1, T1, (UINT32)(size_t)cc->jit->targets);
   e_load(cc, M_32, T2, T1, 0);
   e_cmp(cc, T0, T2);
   unknown = e_jump(cc, C_NE);
   e_load(cc, M_32, T1, T1, 4);
   e_op_imm(cc, O_ADD, T1, T1, (UINT32)(size_t)cc->jit->code);
   e_jump_to(cc, T1);

   swap(cc);
   HERE(unaligned);
   HERE(unknown);
   e_ld(cc, T0, OFS(jit_target));
   e_st(cc, OFS(pc), T0);
   JMP_TO(cc->jit->exit_cycles);
   swap(cc);
}

/******************************************************************************
 Memory
******************************************************************************/

/* T0 = the address, and T1 = where it is in the host. Without @unaligned and @outside it is known to be there. */
static void find_memory(cc_t *cc, bool writes, UINT32 align, UINT8 **unaligned, UINT8 **outside)
{
   *unaligned = NULL;
   *outside   = NULL;
   if (KNOWN(RS))
   {
      const UINT32 addr = ((UINT32)VALUE(RS) + (UINT32)SIMM) & cc->cpu->mask;
      UINT32 *page      = writes ? cc->cpu->write_page[addr >> 16] : cc->cpu->read_page[addr >> 16];
      const UINT32 at   = (addr & 0xFFFF) ^ (align == 0 ? 3 : align == 1 ? 2 : 0);

      if (writes)
         e_mov_imm(cc, T0, addr);
      e_mov_imm(cc, T1, (UINT32)(size_t)page + at);
      return;
   }
   e_op_imm(cc, O_ADD, T0, get(cc, RS), (UINT32)SIMM);
   if (align)
   {
      e_op_imm(cc, O_AND, T1, T0, align);
      *unaligned = e_jump(cc, C_NE);
   }
   e_find_page(cc, writes);
   *outside = e_jump(cc, C_EQ);
   e_extend(cc, M_16, T2, T0);
   if (align < 3)
      e_op_imm(cc, O_XOR, T2, T2, align == 0 ? 3 : 2);
   e_op(cc, O_ADD, T1, T1, T2);
}

static void load(cc_t *cc)
{
   const UINT32 kind  = cc->op >> 26;
   const UINT32 align = r4650_jit_align(kind);
   const UINT32 addr  = ((UINT32)VALUE(RS) + (UINT32)SIMM) & cc->cpu->mask;
   const bool is_fpu  = kind == 0x31 || kind == 0x35;
   const bool is_word = kind != 0x27 && kind != 0x37;
   UINT8 *unaligned, *outside, *stop, *back;
   int d              = -1;

   if (KNOWN(RS) && (addr & align))
   {
      step_over(cc);
      return;
   }
   if (KNOWN(RS) && !cc->cpu->read_page[addr >> 16])
   {
      store_cycles(cc);
      e_call(cc, X_LOAD, -1, addr, cc->op);
      stop = stopped(cc);
      swap(cc);
      HERE(stop);
      leave_after(cc);
      swap(cc);
      if (!is_fpu && RT)
         e_ld(cc, set(cc, RT, is_word), GPR(RT));
      return;
   }
   find_memory(cc, false, align, &unaligned, &outside);
   if (align == 7)
   {
      const int at = kind == 0x35 ? FPR64(RT) : GPR(RT);

      e_load(cc, M_32, T2, T1, 0);
      e_load(cc, M_32, T0, T1, 4);
      if (is_fpu)
      {
         e_st(cc, at, T0);
         e_st(cc, HIGH(at), T2);
      }
      else
         put_halves(cc, RT, T0, T2);
   }
   else
   {
      static const UINT8 kinds[8] = { M_8S, M_16S, 0, M_32, M_8, M_16, 0, M_32 };          /* LB, LH, LW, LBU, LHU, LWU */

      e_load(cc, kind == 0x31 ? M_32 : kinds[kind - 0x20], T0, T1, 0);
      if (kind == 0x31)
         e_st(cc, FPR32(RT), T0);
      else if (kind >= 0x24)
         put_unsigned(cc, RT, T0, is_word);
      else
         put_word(cc, RT, T0);
   }
   if (!outside)
      return;
   if (!is_fpu && RT)
      d = r4650_hosts[r4650_jit_find(cc, RT)];
   back = cc->p;
   swap(cc);
   HERE(outside);
   store_cycles(cc);
   e_call(cc, X_LOAD, T0, 0, cc->op);
   stop = stopped(cc);
   if (d >= 0)
      e_ld(cc, d, GPR(RT));
   JMP_TO(back);
   HERE(stop);
   leave_after(cc);
   if (unaligned)
   {
      HERE(unaligned);
      r4650_host_step_out(cc);
   }
   swap(cc);
}

static void store(cc_t *cc)
{
   const UINT32 kind  = cc->op >> 26;
   const UINT32 align = r4650_jit_align(kind);
   const UINT32 addr  = ((UINT32)VALUE(RS) + (UINT32)SIMM) & cc->cpu->mask;
   UINT8 *unaligned, *outside, *stop, *in_block, *back;
   int value          = T2;

   if (KNOWN(RS) && (addr & align))
   {
      step_over(cc);
      return;
   }
   if (KNOWN(RS) && !cc->cpu->write_page[addr >> 16])
   {
      store_cycles(cc);
      e_call(cc, X_STORE, -1, addr, cc->op);
      cc->s.spoiled = true;
      stop = stopped(cc);
      swap(cc);
      HERE(stop);
      leave_after(cc);
      swap(cc);
      return;
   }
   /* Now, for the code that comes back from outside has it too */
   if (kind != 0x39 && align != 7)
      value = get(cc, RT);
   find_memory(cc, true, align, &unaligned, &outside);
   if (align == 7)
   {
      const int from = kind == 0x3D ? FPR64(RT) : GPR(RT);

      e_ld(cc, T2, HIGH(from));
      e_store(cc, M_32, T2, T1, 0);
      e_ld(cc, T2, from);
      e_store(cc, M_32, T2, T1, 4);
      r4650_host_spoil(cc);
   }
   else
   {
      const int size = align == 0 ? M_8 : align == 1 ? M_16 : M_32;

      /* T0 has the address, for afterwards */
      if (kind == 0x39)
      {
         if (cc->s.spoiled)
            e_ld(cc, T2, FPR32(RT));
         else
         {
            e_load(cc, M_32, T2, T1, 0);
            e_xor_from(cc, T2, FPR32(RT));
            e_or_to(cc, OFS(idle.spoiled), T2);
            e_ld(cc, T2, FPR32(RT));
         }
         e_store(cc, M_32, T2, T1, 0);
      }
      else
      {
         if (!cc->s.spoiled)
         {
            e_load(cc, size, T2, T1, 0);
            e_op(cc, O_XOR, T2, T2, value);
            if (size != M_32)
               e_extend(cc, size, T2, T2);
            e_or_to(cc, OFS(idle.spoiled), T2);
         }
         e_mov(cc, T2, value);
         e_store(cc, size, T2, T1, 0);
      }
   }
   /* Has it been a program? */
   e_find_line(cc);
   in_block = e_jump(cc, C_NE);
   back     = cc->p;

   swap(cc);
   HERE(in_block);
   store_cycles(cc);
   e_call(cc, X_WRITTEN, T0, 0, align + 1);
   stop = stopped(cc);
   JMP_TO(back);
   if (outside)
   {
      UINT8 *stop2;
      HERE(outside);
      store_cycles(cc);
      e_call(cc, X_STORE, T0, 0, cc->op);
      stop2 = stopped(cc);
      JMP_TO(back);
      HERE(stop2);
   }
   HERE(stop);
   leave_after(cc);
   if (unaligned)
   {
      HERE(unaligned);
      r4650_host_step_out(cc);
   }
   swap(cc);
}

/******************************************************************************
 The FPU
******************************************************************************/

/* By the interpreter's function, for which all there is is in memory. It does not change registers of the CPU. */
static void compute(cc_t *cc)
{
   e_call(cc, X_COMPUTE, -1, cc->op, 0);
}

#ifdef HAVE_JIT_FPU
/* A result that can be too small */
static void put_result(cc_t *cc, bool is_double, unsigned fd)
{
   const int at = is_double ? FPR64(fd) : FPR32(fd);
   UINT8 *small_one, *back;

   e_fst(cc, is_double, at);
   e_ld(cc, T0, is_double ? HIGH(at) : at);
   e_op_imm(cc, O_AND, T0, T0, is_double ? 0x7FF00000 : 0x7F800000);
   small_one = e_jump(cc, C_EQ);
   back      = cc->p;
   swap(cc);
   HERE(small_one);
   e_call(cc, X_FLUSH, -1, fd, is_double);
   JMP_TO(back);
   swap(cc);
}

/* To a word. @mode: 4 is as FCR31 says, which is to the nearest here. */
static void to_word(cc_t *cc, bool is_double, unsigned mode, unsigned fd)
{
   UINT8 *sites[2];
   UINT8 *other = NULL;
   UINT8 *back;
   int i;

   if (mode == 4)
   {
      e_ld(cc, T0, FCR31);
      e_op_imm(cc, O_AND, T0, T0, 3);
      other = e_jump(cc, C_NE);
   }
   e_fld(cc, is_double, 0, is_double ? FPR64(RD) : FPR32(RD));
   e_fto(cc, is_double, mode == 1, sites);
   e_st(cc, FPR32(fd), T0);
   back = cc->p;
   swap(cc);
   for (i = 0; i < 2; i++)
      if (sites[i])
         HERE(sites[i]);
   if (other)
      HERE(other);
   compute(cc);
   JMP_TO(back);
   swap(cc);
}

/* What the processor does itself. False if it is for compute(). */
static bool calculate(cc_t *cc, unsigned format, unsigned function)
{
   const bool is_double = format == 0x11;
   const unsigned fs    = RD;
   const unsigned fd    = SHIFT;

   if (format == 0x14 && (function == 0x20 || function == 0x21))    /* CVT.S and CVT.D from W */
   {
      e_ffrom(cc, function == 0x21, FPR32(fs));
      e_fst(cc, function == 0x21, function == 0x21 ? FPR64(fd) : FPR32(fd));
      return true;
   }
   if (format != 0x10 && format != 0x11)
      return false;
   if (function >= 0x30)                                            /* C.cond */
   {
      if (function & 7)
      {
         e_fcompare(cc, is_double, function & 7, is_double ? FPR64(fs) : FPR32(fs), is_double ? FPR64(RT) : FPR32(RT));
         e_shift(cc, K_SHL, T0, T0, 23);
      }
      e_ld(cc, T1, FCR31);
      e_op_imm(cc, O_AND, T1, T1, ~(UINT32)FCR31_TRUE);
      if (function & 7)
         e_op(cc, O_OR, T1, T1, T0);
      e_st(cc, FCR31, T1);
      return true;
   }
   switch (function)
   {
      case 0x00: case 0x01: case 0x02: case 0x03:                   /* ADD, SUB, MUL, DIV */
         e_fld(cc, is_double, 0, is_double ? FPR64(fs) : FPR32(fs));
         e_fld(cc, is_double, 1, is_double ? FPR64(RT) : FPR32(RT));
         e_fop(cc, is_double, F_ADD + (int)function);
         put_result(cc, is_double, fd);
         return true;
      case 0x04:                                                    /* SQRT */
         e_fld(cc, is_double, 0, is_double ? FPR64(fs) : FPR32(fs));
         e_fop(cc, is_double, F_SQRT);
         e_fst(cc, is_double, is_double ? FPR64(fd) : FPR32(fd));
         return true;
      case 0x0C: case 0x0D:                                         /* ROUND.W, TRUNC.W */
         to_word(cc, is_double, function & 3, fd);
         return true;
      case 0x24:                                                    /* CVT.W */
         to_word(cc, is_double, 4, fd);
         return true;
      case 0x20:                                                    /* CVT.S.D */
         if (!is_double)
            return false;
         e_fld(cc, true, 0, FPR64(fs));
         e_fconvert(cc, false);
         put_result(cc, false, fd);
         return true;
      case 0x21:                                                    /* CVT.D.S */
         if (is_double)
            return false;
         e_fld(cc, false, 0, FPR32(fs));
         e_fconvert(cc, true);
         e_fst(cc, true, FPR64(fd));
         return true;
   }
   return false;
}
#endif

/* Whether there is such an instruction, of those that compute */
static bool is_fpu_function(unsigned format, unsigned function)
{
   if (format == 0x10 || format == 0x11)
      return function <= 0x0F || function == (format == 0x10 ? 0x21u : 0x20u) || function == 0x24 || function == 0x25 || function >= 0x30;
   return (format == 0x14 || format == 0x15) && (function == 0x20 || function == 0x21);
}

static void fpu(cc_t *cc)
{
   const unsigned fs       = RD;
   const unsigned fd       = SHIFT;
   const unsigned format   = RS;
   const unsigned function = cc->op & 0x3F;

   if (!(cc->mode & KEY_CU1))
   {
      step_over(cc);
      return;
   }
   r4650_host_spoil(cc);
   switch (format)
   {
      case 0x00:                                                    /* MFC1 */
         e_ld(cc, T0, FPR32(fs));
         put_word(cc, RT, T0);
         return;
      case 0x01:                                                    /* DMFC1 */
         e_ld(cc, T0, FPR64(fs));
         e_ld(cc, T1, HIGH(FPR64(fs)));
         put_halves(cc, RT, T0, T1);
         return;
      case 0x02:                                                    /* CFC1 */
         if (fs != 31)
         {
            step_over(cc);
            return;
         }
         e_ld(cc, T0, FCR31);
         put_word(cc, RT, T0);
         return;
      case 0x04:                                                    /* MTC1 */
         e_st(cc, FPR32(fs), get(cc, RT));
         return;
      case 0x05:                                                    /* DMTC1 */
         e_ld(cc, T0, HIGH(GPR(RT)));
         e_st(cc, FPR64(fs), get(cc, RT));
         e_st(cc, HIGH(FPR64(fs)), T0);
         return;
      case 0x06:                                                    /* CTC1 */
         if (fs == 31)
            e_st(cc, FCR31, get(cc, RT));
         return;
      case 0x10: case 0x11:
         /* ABS, MOV, NEG: the sign is in the upper half. The x87, if that is the interpreter's, makes another NaN of some. */
         if (function == 0x06 || (HAS_FPU && (function == 0x05 || function == 0x07)))
         {
            const bool is_double = format == 0x11;
            const int from       = is_double ? FPR64(fs) : FPR32(fs);
            const int to         = is_double ? FPR64(fd) : FPR32(fd);

            if (is_double)
               e_ld(cc, T1, from);
            e_ld(cc, T0, is_double ? HIGH(from) : from);
            if (function == 0x05)
               e_op_imm(cc, O_AND, T0, T0, 0x7FFFFFFF);
            else if (function == 0x07)
               e_op_imm(cc, O_XOR, T0, T0, 0x80000000);
            if (is_double)
               e_st(cc, to, T1);
            e_st(cc, is_double ? HIGH(to) : to, T0);
            return;
         }
         break;
   }
#ifdef HAVE_JIT_FPU
   if (calculate(cc, format, function))
      return;
#endif
   if (is_fpu_function(format, function))
      compute(cc);
   else
      step_over(cc);
}

/******************************************************************************
 Integers
******************************************************************************/

/* rd = rs, whose upper half may be another */
static void copy(cc_t *cc, unsigned rd, unsigned rs)
{
   if (!rd || rd == rs)
      return;
   if (IS_WORD(rs))
      put_word(cc, rd, get(cc, rs));
   else
   {
      e_ld(cc, T1, HIGH(GPR(rs)));
      put_halves(cc, rd, get(cc, rs), T1);
   }
}

/* rd = rs op rt, of 32 bits */
static void arithmetic(cc_t *cc, int op)
{
   const int a = get(cc, RS);
   const int b = get(cc, RT);

   e_op(cc, op, T0, a, b);
   put_word(cc, RD, T0);
}

/* The same, but the interpreter does it if it overflows */
static void leave_if_overflown(cc_t *cc)
{
   UINT8 *over = e_jump(cc, C_OVERFLOW);

   swap(cc);
   HERE(over);
   r4650_host_step_out(cc);
   swap(cc);
}

/* Of 64 bits: @op of the lower halves and @op_high of the upper ones */
static void arithmetic64(cc_t *cc, int op, int op_high)
{
   const int a        = get(cc, RS);
   const int b        = get(cc, RT);
   const bool is_word = op == op_high && IS_WORD(RS) && IS_WORD(RT);

   if (!RD)
      return;
   e_op(cc, op, T0, a, b);
   if (is_word)
   {
      put_word(cc, RD, T0);
      return;
   }
   e_ld(cc, T1, HIGH(GPR(RS)));
   e_ld(cc, T2, HIGH(GPR(RT)));
   e_op(cc, op_high, T1, T1, T2);
   put_halves(cc, RD, T0, T1);
}

static void shift(cc_t *cc, int kind, unsigned n)
{
   const int b = get(cc, RT);

   if (!RD)
      return;
   if (n)
      e_shift(cc, kind, T0, b, n);
   else
      e_mov(cc, T0, b);
   put_word(cc, RD, T0);
}

static void shift_by_register(cc_t *cc, int kind)
{
   const int a = get(cc, RS);
   const int b = get(cc, RT);

   e_shift_by(cc, kind, T0, b, a);
   put_word(cc, RD, T0);
}

static void shift64(cc_t *cc, int kind, unsigned n)
{
   const int b = get(cc, RT);

   if (!RD)
      return;
   if (!n)
   {
      copy(cc, RD, RT);
      return;
   }
   if (kind == K_SHL)
   {
      e_ld(cc, T1, HIGH(GPR(RT)));
      if (n < 32)
      {
         e_shift(cc, K_SHL, T1, T1, n);
         e_shift(cc, K_SHR, T2, b, 32 - n);
         e_op(cc, O_OR, T1, T1, T2);
         e_shift(cc, K_SHL, T0, b, n);
      }
      else
      {
         if (n > 32)
            e_shift(cc, K_SHL, T1, b, n - 32);
         else
            e_mov(cc, T1, b);
         e_mov_imm(cc, T0, 0);
      }
      put_halves(cc, RD, T0, T1);
      return;
   }
   e_ld(cc, T1, HIGH(GPR(RT)));
   if (n < 32)
   {
      e_shift(cc, K_SHR, T0, b, n);
      e_shift(cc, K_SHL, T2, T1, 32 - n);
      e_op(cc, O_OR, T0, T0, T2);
      e_shift(cc, kind, T1, T1, n);
      put_halves(cc, RD, T0, T1);
      return;
   }
   if (n > 32)
      e_shift(cc, kind, T0, T1, n - 32);
   else
      e_mov(cc, T0, T1);
   if (kind == K_SAR)
      put_word(cc, RD, T0);
   else
      put_unsigned(cc, RD, T0, n > 32);
}

/* HI and LO = T2 and T0, each extended. T1 is lost. */
static void put_product(cc_t *cc)
{
   e_st(cc, OFS(lo), T0);
   e_st(cc, OFS(hi), T2);
   e_shift(cc, K_SAR, T1, T0, 31);
   e_st(cc, HIGH(OFS(lo)), T1);
   e_shift(cc, K_SAR, T1, T2, 31);
   e_st(cc, HIGH(OFS(hi)), T1);
}

static void product(cc_t *cc, bool is_signed)
{
   const int a = get(cc, RS);
   const int b = get(cc, RT);

   e_mov(cc, T0, a);
   e_mov(cc, T1, b);
   e_mul(cc, is_signed);
}

/* rd = rs < rt */
static void set_if(cc_t *cc, int condition)
{
   const int a = get(cc, RS);
   const int b = get(cc, RT);

   if (IS_WORD(RS) && IS_WORD(RT))
      e_cmp(cc, a, b);
   else
   {
      e_ld(cc, T1, HIGH(GPR(RS)));
      e_ld(cc, T2, HIGH(GPR(RT)));
      e_cmp(cc, a, b);
      e_op(cc, O_SBC, T1, T1, T2);
   }
   e_set(cc, condition, T0);
   put_unsigned(cc, RD, T0, true);
}

static void set_if_immediate(cc_t *cc, int condition)
{
   const int a = get(cc, RS);

   if (!IS_WORD(RS))
      e_ld(cc, T1, HIGH(GPR(RS)));
   e_cmp_imm(cc, a, (UINT32)SIMM);
   if (!IS_WORD(RS))
      e_op_imm(cc, O_SBC, T1, T1, SIMM < 0 ? ~(UINT32)0 : 0);
   e_set(cc, condition, T0);
   put_unsigned(cc, RT, T0, true);
}

static void move_from(cc_t *cc, int ofs)
{
   e_ld(cc, T0, ofs);
   e_ld(cc, T1, HIGH(ofs));
   put_halves(cc, RD, T0, T1);
}

static void move_to(cc_t *cc, int ofs)
{
   e_ld(cc, T0, HIGH(GPR(RS)));
   e_st(cc, ofs, get(cc, RS));
   e_st(cc, HIGH(ofs), T0);
}

static void special(cc_t *cc)
{
   const unsigned function = cc->op & 0x3F;

   switch (function)
   {
      case 0x00: if (RD) shift(cc, K_SHL, SHIFT); break;            /* SLL, and NOP */
      case 0x02: shift(cc, K_SHR, SHIFT); break;
      case 0x03: shift(cc, K_SAR, SHIFT); break;
      case 0x04: shift_by_register(cc, K_SHL); break;
      case 0x06: shift_by_register(cc, K_SHR); break;
      case 0x07: shift_by_register(cc, K_SAR); break;
      case 0x0F: break;                                             /* SYNC */
      case 0x10: move_from(cc, OFS(hi)); break;
      case 0x11: move_to(cc, OFS(hi)); break;
      case 0x12: move_from(cc, OFS(lo)); break;
      case 0x13: move_to(cc, OFS(lo)); break;
      case 0x18: case 0x19:                                         /* MULT, MULTU */
         product(cc, function == 0x18);
         put_product(cc);
         break;
      case 0x20: case 0x22:                                         /* ADD, SUB */
      {
         const int a = get(cc, RS);
         const int b = get(cc, RT);
         e_op(cc, function == 0x20 ? O_ADD : O_SUB, T0, a, b);
         leave_if_overflown(cc);
         put_word(cc, RD, T0);
         break;
      }
      case 0x21: arithmetic(cc, O_ADD); break;
      case 0x23: arithmetic(cc, O_SUB); break;
      case 0x24: arithmetic64(cc, O_AND, O_AND); break;
      case 0x25: case 0x2D:                                         /* OR, DADDU: often only to copy */
         if (!RT)
            copy(cc, RD, RS);
         else if (!RS)
            copy(cc, RD, RT);
         else if (function == 0x25)
            arithmetic64(cc, O_OR, O_OR);
         else
            arithmetic64(cc, O_ADD, O_ADC);
         break;
      case 0x26: arithmetic64(cc, O_XOR, O_XOR); break;
      case 0x27:                                                    /* NOR */
      {
         const int a = get(cc, RS);
         const int b = get(cc, RT);
         e_op(cc, O_OR, T0, a, b);
         e_op_imm(cc, O_XOR, T0, T0, ~(UINT32)0);
         if (IS_WORD(RS) && IS_WORD(RT))
         {
            put_word(cc, RD, T0);
            break;
         }
         e_ld(cc, T1, HIGH(GPR(RS)));
         e_ld(cc, T2, HIGH(GPR(RT)));
         e_op(cc, O_OR, T1, T1, T2);
         e_op_imm(cc, O_XOR, T1, T1, ~(UINT32)0);
         put_halves(cc, RD, T0, T1);
         break;
      }
      case 0x2A: set_if(cc, C_LT); break;
      case 0x2B: set_if(cc, C_BELOW); break;
      case 0x2F: arithmetic64(cc, O_SUB, O_SBC); break;
      case 0x38: shift64(cc, K_SHL, SHIFT); break;
      case 0x3A: shift64(cc, K_SHR, SHIFT); break;
      case 0x3B: shift64(cc, K_SAR, SHIFT); break;
      case 0x3C: shift64(cc, K_SHL, SHIFT + 32); break;
      case 0x3E: shift64(cc, K_SHR, SHIFT + 32); break;
      case 0x3F: shift64(cc, K_SAR, SHIFT + 32); break;
      default: step_over(cc); break;                                /* divisions, products of 64 bits, traps, ... */
   }
}

/* ORI and XORI: the upper half stays */
static void logic(cc_t *cc, int op)
{
   const int a = get(cc, RS);

   if (!RT)
      return;
   e_op_imm(cc, op, T0, a, UIMM);
   if (IS_WORD(RS))
      put_word(cc, RT, T0);
   else
   {
      e_ld(cc, T1, HIGH(GPR(RS)));
      put_halves(cc, RT, T0, T1);
   }
}

void r4650_host_instruction(cc_t *cc)
{
   const UINT32 kind = cc->op >> 26;

   switch (kind)
   {
      case 0x00: special(cc); break;
      case 0x08:                                                    /* ADDI */
         e_op_imm(cc, O_ADD, T0, get(cc, RS), (UINT32)SIMM);
         leave_if_overflown(cc);
         put_word(cc, RT, T0);
         break;
      case 0x09:                                                    /* ADDIU */
         if (KNOWN(RS))
            r4650_host_put_imm(cc, RT, (UINT32)VALUE(RS) + (UINT32)SIMM);
         else
         {
            e_op_imm(cc, O_ADD, T0, get(cc, RS), (UINT32)SIMM);
            put_word(cc, RT, T0);
         }
         break;
      case 0x0A: set_if_immediate(cc, C_LT); break;
      case 0x0B: set_if_immediate(cc, C_BELOW); break;
      case 0x0C:                                                    /* ANDI */
         e_op_imm(cc, O_AND, T0, get(cc, RS), UIMM);
         put_unsigned(cc, RT, T0, true);
         break;
      case 0x0D:                                                    /* ORI */
         if (KNOWN(RS))
            r4650_host_put_imm(cc, RT, (UINT32)VALUE(RS) | UIMM);
         else
            logic(cc, O_OR);
         break;
      case 0x0E: logic(cc, O_XOR); break;
      case 0x0F: r4650_host_put_imm(cc, RT, UIMM << 16); break;
      case 0x11: fpu(cc); break;
      case 0x19:                                                    /* DADDIU */
         if (!RS)
         {
            r4650_host_put_imm(cc, RT, (UINT32)SIMM);
            break;
         }
         e_ld(cc, T1, HIGH(GPR(RS)));
         e_op_imm(cc, O_ADD, T0, get(cc, RS), (UINT32)SIMM);
         e_op_imm(cc, O_ADC, T1, T1, SIMM < 0 ? ~(UINT32)0 : 0);
         put_halves(cc, RT, T0, T1);
         break;
      case 0x1C:                                                    /* MAD, MADU, MUL */
         switch (cc->op & 0x1F)
         {
            case 0x00: case 0x01:
               product(cc, !(cc->op & 1));
               e_ld(cc, T1, OFS(lo));
               e_op(cc, O_ADD, T0, T0, T1);
               e_ld(cc, T1, OFS(hi));
               e_op(cc, O_ADC, T2, T2, T1);
               put_product(cc);
               break;
            case 0x02:
               product(cc, false);
               put_word(cc, RD, T0);
               break;
            default: step_over(cc); break;
         }
         break;
      case 0x2F: case 0x33: break;                                  /* CACHE, PREF */
      case 0x31: case 0x35: case 0x39: case 0x3D:                   /* LWC1, LDC1, SWC1, SDC1 */
         if (!(cc->mode & KEY_CU1))
         {
            step_over(cc);
            break;
         }
         /* fall through */
      case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: case 0x27: case 0x37: case 0x28: case 0x29: case 0x2B: case 0x3F:
         if (r4650_jit_is_store(kind))
            store(cc);
         else
            load(cc);
         break;
      default: step_over(cc); break;
   }
}

/******************************************************************************
 Branches
******************************************************************************/

UINT8 *r4650_host_unless(cc_t *cc, int condition)
{
   int a;

   if (condition >= IF_FALSE)
   {
      e_ld(cc, T0, FCR31);
      e_op_imm(cc, O_AND, T0, T0, FCR31_TRUE);
      return e_jump(cc, condition == IF_FALSE ? C_NE : C_EQ);
   }
   a = get(cc, RS);
   switch (condition)
   {
      case IF_EQUAL: case IF_NOT_EQUAL:
         if (!RT && IS_WORD(RS))
            e_cmp_imm(cc, a, 0);
         else if (!RT)
         {
            e_ld(cc, T0, HIGH(GPR(RS)));
            e_op(cc, O_OR, T0, T0, a);
         }
         else
         {
            const int b = get(cc, RT);
            if (IS_WORD(RS) && IS_WORD(RT))
               e_cmp(cc, a, b);
            else
            {
               e_op(cc, O_XOR, T0, a, b);
               e_ld(cc, T1, HIGH(GPR(RS)));
               e_ld(cc, T2, HIGH(GPR(RT)));
               e_op(cc, O_XOR, T1, T1, T2);
               e_op(cc, O_OR, T0, T0, T1);
            }
         }
         return e_jump(cc, condition == IF_EQUAL ? C_NE : C_EQ);
      case IF_NEGATIVE: case IF_NOT_NEGATIVE:
         if (!IS_WORD(RS))
         {
            e_ld(cc, T0, HIGH(GPR(RS)));
            a = T0;
         }
         e_cmp_imm(cc, a, 0);
         return e_jump(cc, condition == IF_NEGATIVE ? C_GE : C_LT);
      default:
         if (IS_WORD(RS))
         {
            e_cmp_imm(cc, a, 0);
            return e_jump(cc, condition == IF_POSITIVE ? C_LE : C_GT);
         }
         /* 0 less it */
         e_mov_imm(cc, T0, 0);
         e_ld(cc, T1, HIGH(GPR(RS)));
         e_cmp(cc, T0, a);
         e_op(cc, O_SBC, T0, T0, T1);
         return e_jump(cc, condition == IF_POSITIVE ? C_GE : C_LT);
   }
}

void r4650_host_check_loop(cc_t *cc)
{
   UINT8 *another, *now, *no_time, *back;
   int i;

   e_ld(cc, T0, OFS(idle.pc));
   e_cmp_imm(cc, T0, cc->pc);
   another = e_jump(cc, C_NE);
   e_ld(cc, T0, OFS(idle.wait));
   e_op_imm(cc, O_SUB, T0, T0, 1);
   now     = e_jump(cc, C_BELOW);
   e_st(cc, OFS(idle.wait), T0);
   back    = cc->p;
   swap(cc);
   HERE(another);
   HERE(now);
   store_cycles(cc);
   e_st_imm(cc, OFS(this_pc), cc->pc);
   e_call(cc, X_LOOPED, -1, 0, 0);
   e_cmp_imm(cc, T0, 0);
   no_time = e_jump(cc, C_EQ);
   for (i = 0; i < NUM_HOSTS; i++)
      if (cc->s.guest[i] >= 0)
         e_ld(cc, r4650_hosts[i], GPR(cc->s.guest[i]));
   e_ld(cc, LEFT, OFS(cycles));
   e_ld(cc, T2, OFS(stop));
   e_op(cc, O_SUB, LEFT, LEFT, T2);
   if (cc->s.cycles)
      e_op_imm(cc, O_ADD, LEFT, LEFT, (UINT32)cc->s.cycles);
   JMP_TO(back);
   HERE(no_time);
   store_slot(cc, cc->pc + 4);
   count_one(cc);
   JMP_TO(cc->jit->exit_raw);
   swap(cc);
   /* It can have changed them */
   forget(cc);
}

#endif  /* R4650_JIT_32 */
