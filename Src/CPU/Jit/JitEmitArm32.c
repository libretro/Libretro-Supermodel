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
 * JitEmitArm32.c
 *
 * JitEmit.h for ARM of 32 bits, from version 7 on. r4 is the CPU. T0 to T2 are r0 to r2, and K0 to K2 r5 to r7. r3, ip and lr are
 * scratch here.
 */

#include "JitEmit.h"

#ifdef JIT_EMIT_ARM32

#include <string.h>

/* @R3 is for values that an instruction can't have, @LR for addresses and @IP for what is at them */
enum { R3 = 3, CPU = 4, IP = 12, SP, LR, PC };

static const UINT8 registers[6] = { 0, 1, 2, 5, 6, 7 };
#define R(n) ((UINT32)registers[n])

typedef void (*enter_t)(void *cpu, const UINT8 *code);

enum { EQ = 0, NE, CS, CC, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL };

#define ALWAYS     0xE0000000u
#define IMMEDIATE  0x02000000u

static void emit(emit_t *e, UINT32 op)
{
   memcpy(e->p, &op, 4);
   e->p += 4;
}

#define OP(op)              emit(e, ALWAYS | (op))
#define DP(op, rd, rn, rm)  OP((op) | (UINT32)(rn) << 16 | (UINT32)(rd) << 12 | (UINT32)(rm))

/* Without the flags */
#define ADD   0x00800000u
#define SUB   0x00400000u
#define ORR   0x01800000u
#define MOV   0x01A00000u
#define BIC   0x01C00000u
#define MVN   0x01E00000u
/* and with them */
#define TST   0x01100000u
#define CMP   0x01500000u
#define FLAGS 0x00100000u

/* A value that is 8 bits turned around by an even number. False if it isn't. */
static bool encode(UINT32 imm, UINT32 *encoded)
{
   unsigned turn;

   for (turn = 0; turn < 32; turn += 2)
   {
      const UINT32 v = turn ? imm << turn | imm >> (32 - turn) : imm;
      if (v < 0x100)
      {
         *encoded = turn / 2 << 8 | v;
         return true;
      }
   }
   return false;
}

static void mov_imm(emit_t *e, UINT32 d, UINT32 imm)
{
   UINT32 encoded;

   if (encode(imm, &encoded))
      DP(IMMEDIATE | MOV, d, 0, encoded);
   else if (encode(~imm, &encoded))
      DP(IMMEDIATE | MVN, d, 0, encoded);
   else
   {
      DP(0x03000000u, d, imm >> 12 & 15, imm & 0xFFF);              /* movw */
      if (imm >> 16)
         DP(0x03400000u, d, imm >> 28, imm >> 16 & 0xFFF);          /* movt */
   }
}

static void op_imm(emit_t *e, UINT32 op, UINT32 d, UINT32 a, UINT32 imm)
{
   UINT32 encoded;

   if (encode(imm, &encoded))
      DP(IMMEDIATE | op, d, a, encoded);
   else
   {
      mov_imm(e, R3, imm);
      DP(op, d, a, R3);
   }
}

/* Loads and stores, by the size. Those of 16 bits have offsets of 8 bits, in two parts. */
static const UINT32 loads[4]  = { 0x05D00000, 0x01D000B0, 0x01D000F0, 0x05900000 };
static const UINT32 stores[4] = { 0x05C00000, 0x01C000B0, 0x01C000B0, 0x05800000 };

static void access_at(emit_t *e, UINT32 op, UINT32 reg, UINT32 base, int ofs)
{
   if (op & 0x04000000)
      DP(op, reg, base, ofs);
   else
      DP(op, reg, base, (ofs & 0xF0) << 4 | (ofs & 15));
}

/* So that @ofs is one that words of 16 bits can have */
static UINT32 get_near(emit_t *e, UINT32 base, int *ofs)
{
   if (*ofs < 0x100)
      return base;
   op_imm(e, ADD, LR, base, (UINT32)*ofs & ~0xFFu);
   *ofs &= 0xFF;
   return LR;
}

static void access_any(emit_t *e, UINT32 op, UINT32 reg, UINT32 base, int ofs)
{
   if (!(op & 0x04000000))
      base = get_near(e, base, &ofs);
   access_at(e, op, reg, base, ofs);
}

void emit_ld(emit_t *e, int size, int d, int ofs)
{
   access_any(e, loads[size], R(d), CPU, ofs);
}

void emit_st(emit_t *e, int size, int ofs, int reg)
{
   access_any(e, stores[size], R(reg), CPU, ofs);
}

void emit_st_imm(emit_t *e, int size, int ofs, UINT32 imm)
{
   mov_imm(e, IP, imm);
   access_any(e, stores[size], IP, CPU, ofs);
}

void emit_ld_pointer(emit_t *e, int d, int ofs)
{
   UINT32 base = CPU;

   if (ofs >= 0x1000)
   {
      op_imm(e, ADD, LR, CPU, (UINT32)ofs & ~0xFFFu);
      base = LR;
      ofs &= 0xFFF;
   }
   access_at(e, loads[M_32], R(d), base, ofs);
}

static void op16_to(emit_t *e, UINT32 op, int ofs, UINT32 reg)
{
   const UINT32 base = get_near(e, CPU, &ofs);

   access_at(e, loads[M_U16], IP, base, ofs);
   DP(op, IP, IP, reg);
   access_at(e, stores[M_U16], IP, base, ofs);
}

void emit_or_to(emit_t *e, int size, int ofs, int reg)
{
   if (size == M_32)
   {
      access_at(e, loads[M_32], IP, CPU, ofs);
      DP(ORR, IP, IP, R(reg));
      access_at(e, stores[M_32], IP, CPU, ofs);
   }
   else
      op16_to(e, ORR, ofs, R(reg));
}

void emit_add16_to(emit_t *e, int ofs, int reg)
{
   op16_to(e, ADD, ofs, R(reg));
}

void emit_sub16_to(emit_t *e, int ofs, int reg)
{
   op16_to(e, SUB, ofs, R(reg));
}

void emit_add16_imm_to(emit_t *e, int ofs, int imm)
{
   const UINT32 base = get_near(e, CPU, &ofs);

   access_at(e, loads[M_U16], IP, base, ofs);
   op_imm(e, imm < 0 ? SUB : ADD, IP, IP, (UINT32)(imm < 0 ? -imm : imm));
   access_at(e, stores[M_U16], IP, base, ofs);
}

void emit_change16(emit_t *e, int ofs, UINT32 clear, UINT32 set)
{
   const UINT32 base = get_near(e, CPU, &ofs);

   access_at(e, loads[M_U16], IP, base, ofs);
   if (clear)
      op_imm(e, BIC, IP, IP, clear);
   if (set)
      op_imm(e, ORR, IP, IP, set);
   access_at(e, stores[M_U16], IP, base, ofs);
}

void emit_test16(emit_t *e, int ofs, UINT32 bits)
{
   access_any(e, loads[M_U16], IP, CPU, ofs);
   op_imm(e, TST, 0, IP, bits);
}

void emit_load(emit_t *e, int size, int d, int base, unsigned index)
{
   access_any(e, loads[size], R(d), R(base), (int)(2 * index));
}

void emit_store16(emit_t *e, int reg, int base, unsigned index)
{
   access_any(e, stores[M_U16], R(reg), R(base), (int)(2 * index));
}

void emit_index(emit_t *e, int base, int reg)
{
   DP(ADD | 1 << 7, R(base), R(base), R(reg));
}

void emit_mov(emit_t *e, int d, int a)
{
   if (d != a)
      DP(MOV, R(d), 0, R(a));
}

void emit_mov_imm(emit_t *e, int d, UINT32 imm)
{
   mov_imm(e, R(d), imm);
}

void emit_pointer(emit_t *e, int d, const void *to)
{
   mov_imm(e, R(d), (UINT32)(size_t)to);
}

void emit_extend(emit_t *e, int size, int d, int a)
{
   static const UINT32 ops[3] = { 0x06EF0070, 0x06FF0070, 0x06BF0070 };

   DP(ops[size], R(d), 0, R(a));
}

static const UINT32 operations[5] = { ADD | FLAGS, SUB | FLAGS, FLAGS, ORR, 0x00200000 };

void emit_op(emit_t *e, int op, int d, int a, int b)
{
   DP(operations[op], R(d), R(a), R(b));
}

void emit_op_imm(emit_t *e, int op, int d, int a, UINT32 imm)
{
   op_imm(e, operations[op], R(d), R(a), imm);
}

void emit_shift(emit_t *e, int kind, int d, int a, unsigned n)
{
   if (!n)
      emit_mov(e, d, a);
   else
      DP(MOV | n << 7 | (UINT32)kind << 5, R(d), 0, R(a));
}

void emit_mul(emit_t *e, int d, int a)
{
   OP(0x00000090u | R(d) << 16 | R(a) << 8 | R(d));
}

void emit_cmp(emit_t *e, int a, int b)
{
   DP(CMP, 0, R(a), R(b));
}

void emit_cmp_imm(emit_t *e, int a, UINT32 imm)
{
   op_imm(e, CMP, 0, R(a), imm);
}

static const UINT8 conditions[11] = { AL, EQ, NE, LT, GE, LE, GT, CS, CC, CS, VS };

void emit_set(emit_t *e, int condition, int d)
{
   DP(IMMEDIATE | MOV, R(d), 0, 0);
   emit(e, (UINT32)conditions[condition] << 28 | IMMEDIATE | MOV | R(d) << 12 | 1);
}

UINT8 *emit_find_page(emit_t *e, int d, int ofs)
{
   op_imm(e, ADD, LR, CPU, (UINT32)ofs);
   DP(0x07900100u, R(d), LR, R(d));                                 /* ldr d, [lr, d, lsl 2] */
   return emit_jump_null(e, d);
}

UINT8 *emit_jump_null(emit_t *e, int pointer)
{
   emit_cmp_imm(e, pointer, 0);
   return emit_jump(e, C_EQ);
}

UINT8 *emit_jump(emit_t *e, int condition)
{
   emit(e, (UINT32)conditions[condition] << 28 | 0x0A000000u);
   return e->p - 4;
}

void emit_jump_pointer(emit_t *e, int pointer)
{
   OP(0x012FFF10u | R(pointer));                                    /* bx */
}

void emit_patch(UINT8 *at, const UINT8 *to)
{
   const UINT32 distance = (UINT32)((to - (at + 8)) >> 2);
   UINT32 op;

   memcpy(&op, at, 4);
   op = (op & 0xFF000000u) | (distance & 0x00FFFFFFu);
   memcpy(at, &op, 4);
}

UINT8 *emit_check_limit(emit_t *e, UINT8 **limit)
{
   *limit = e->p;
   DP(0x03000000u, IP, 0, 0);                                       /* movw ip, ... */
   DP(CMP, 0, R(K2), IP);
   return emit_jump(e, C_LT);
}

void emit_set_limit(UINT8 *at, int limit)
{
   UINT32 op;

   memcpy(&op, at, 4);
   op |= (UINT32)limit;
   memcpy(at, &op, 4);
}

void emit_call(emit_t *e, emit_function_t function, INT64 a, INT64 b)
{
   if (a < 0)
      emit_mov(e, T1, T0);
   else
      mov_imm(e, 1, (UINT32)a);
   if (b >= 0)
      mov_imm(e, 2, (UINT32)b);
   DP(MOV, 0, 0, CPU);
   mov_imm(e, IP, (UINT32)(size_t)function);
   OP(0x012FFF30u | IP);                                            /* blx */
}

void emit_begin(emit_t *e)
{
   OP(0x092D0000u | 0x41F0);                                        /* push {r4 to r8, lr} */
   DP(MOV, CPU, 0, 0);
   OP(0x012FFF10u | 1);                                             /* bx r1 */
}

void emit_end(emit_t *e)
{
   OP(0x08BD0000u | 0x81F0);                                        /* pop {r4 to r8, pc} */
}

void emit_enter(const UINT8 *begin, void *cpu, const UINT8 *code)
{
   enter_t enter;

   memcpy(&enter, &begin, sizeof(enter));
   enter(cpu, code);
}

void emit_add_unwind(UINT8 *code, size_t size, const UINT8 *begin)
{
   (void)code;
   (void)size;
   (void)begin;
}

void emit_remove_unwind(UINT8 *code)
{
   (void)code;
}

#endif  /* JIT_EMIT_ARM32 */
