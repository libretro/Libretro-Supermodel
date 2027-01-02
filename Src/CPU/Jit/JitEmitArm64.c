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
 * JitEmitArm64.c
 *
 * JitEmit.h for ARM of 64 bits. x19 is the CPU. T0 to T2 are w0 to w2, and K0 to K2 w20 to w22. x3, x16 and x17 are
 * scratch here.
 */

#include "JitEmit.h"

#ifdef JIT_EMIT_ARM64

#include <string.h>

enum { R3 = 3, IP = 16, IP2, CPU = 19, FP = 29, LR, ZR, SP = 31 };

static const UINT8 registers[6] = { 0, 1, 2, 20, 21, 22 };
#define R(n) ((UINT32)registers[n])

typedef void (*enter_t)(void *cpu, const UINT8 *code);

enum { EQ = 0, NE, CS, CC, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL };

static void emit(emit_t *e, UINT32 op)
{
   memcpy(e->p, &op, 4);
   e->p += 4;
}

#define OP(op)              emit(e, (op))
#define DP(op, rd, rn, rm)  OP((op) | (UINT32)(rm) << 16 | (UINT32)(rn) << 5 | (UINT32)(rd))
#define BITS(rd, rn, from, to)  DP(0x53000000u | (UINT32)(from) << 16 | (UINT32)(to) << 10, rd, rn, 0)

/* Loads and stores of a register of ours, by the size. The offset counts in units of that. */
static const UINT32 loads[4]  = { 0x39400000, 0x79400000, 0x79C00000, 0xB9400000 };
static const UINT32 stores[4] = { 0x39000000, 0x79000000, 0x79000000, 0xB9000000 };
static const UINT8 units[4]   = { 1, 2, 2, 4 };

static void access_field(emit_t *e, UINT32 op, UINT32 reg, int ofs, int unit)
{
   OP(op | (UINT32)(ofs / unit) << 10 | CPU << 5 | reg);
}

static void mov_imm(emit_t *e, UINT32 d, UINT32 imm)
{
   if (imm >> 16 == 0xFFFF)
      OP(0x12800000u | (~imm & 0xFFFF) << 5 | d);                   /* movn */
   else if (!(imm & 0xFFFF) && imm)
      OP(0x52A00000u | (imm >> 16) << 5 | d);
   else
   {
      OP(0x52800000u | (imm & 0xFFFF) << 5 | d);
      if (imm >> 16)
         OP(0x72A00000u | (imm >> 16) << 5 | d);
   }
}

void emit_ld(emit_t *e, int size, int d, int ofs)
{
   access_field(e, loads[size], R(d), ofs, units[size]);
}

void emit_st(emit_t *e, int size, int ofs, int reg)
{
   access_field(e, stores[size], R(reg), ofs, units[size]);
}

void emit_st_imm(emit_t *e, int size, int ofs, UINT32 imm)
{
   if (imm)
      mov_imm(e, IP, imm);
   access_field(e, stores[size], imm ? IP : ZR, ofs, units[size]);
}

/* The CPU + @ofs in ip */
static void find_field(emit_t *e, int ofs)
{
   mov_imm(e, IP, (UINT32)ofs);
   DP(0x8B000000u, IP, CPU, IP);
}

void emit_ld_pointer(emit_t *e, int d, int ofs)
{
   if (ofs < 32768)
      access_field(e, 0xF9400000u, R(d), ofs, 8);
   else
   {
      find_field(e, ofs);
      OP(0xF9400000u | IP << 5 | R(d));
   }
}

static void op16_to(emit_t *e, UINT32 op, int ofs, UINT32 reg)
{
   access_field(e, loads[M_U16], IP2, ofs, 2);
   DP(op, IP2, IP2, reg);
   access_field(e, stores[M_U16], IP2, ofs, 2);
}

void emit_or_to(emit_t *e, int size, int ofs, int reg)
{
   if (size == M_32)
   {
      access_field(e, loads[M_32], IP2, ofs, 4);
      DP(0x2A000000u, IP2, IP2, R(reg));
      access_field(e, stores[M_32], IP2, ofs, 4);
   }
   else
      op16_to(e, 0x2A000000u, ofs, R(reg));
}

void emit_add16_to(emit_t *e, int ofs, int reg)
{
   op16_to(e, 0x0B000000u, ofs, R(reg));
}

void emit_sub16_to(emit_t *e, int ofs, int reg)
{
   op16_to(e, 0x4B000000u, ofs, R(reg));
}

/* @imm: less than 4096 */
void emit_add16_imm_to(emit_t *e, int ofs, int imm)
{
   access_field(e, loads[M_U16], IP2, ofs, 2);
   OP((imm < 0 ? 0x51000000u : 0x11000000u) | (UINT32)(imm < 0 ? -imm : imm) << 10 | IP2 << 5 | IP2);
   access_field(e, stores[M_U16], IP2, ofs, 2);
}

void emit_change16(emit_t *e, int ofs, UINT32 clear, UINT32 set)
{
   access_field(e, loads[M_U16], IP2, ofs, 2);
   if (clear)
   {
      mov_imm(e, IP, clear);
      DP(0x0A200000u, IP2, IP2, IP);                                /* bic */
   }
   if (set)
   {
      mov_imm(e, IP, set);
      DP(0x2A000000u, IP2, IP2, IP);
   }
   access_field(e, stores[M_U16], IP2, ofs, 2);
}

void emit_test16(emit_t *e, int ofs, UINT32 bits)
{
   access_field(e, loads[M_U16], IP2, ofs, 2);
   mov_imm(e, IP, bits);
   DP(0x6A000000u, ZR, IP2, IP);
}

void emit_load(emit_t *e, int size, int d, int base, unsigned index)
{
   OP(loads[size] | index << 10 | R(base) << 5 | R(d));
}

void emit_store16(emit_t *e, int reg, int base, unsigned index)
{
   OP(stores[M_U16] | index << 10 | R(base) << 5 | R(reg));
}

void emit_index(emit_t *e, int base, int reg)
{
   DP(0x8B000000u | 1 << 10, R(base), R(base), R(reg));             /* registers of 32 bits have 0 above */
}

void emit_mov(emit_t *e, int d, int a)
{
   if (d != a)
      DP(0x2A000000u, R(d), ZR, R(a));
}

void emit_mov_imm(emit_t *e, int d, UINT32 imm)
{
   mov_imm(e, R(d), imm);
}

static void mov_wide(emit_t *e, UINT32 d, UINT64 value)
{
   UINT32 i;

   OP(0xD2800000u | (UINT32)(value & 0xFFFF) << 5 | d);
   for (i = 1; i < 4; i++)
      if ((value >> (16 * i)) & 0xFFFF)
         OP(0xF2800000u | i << 21 | (UINT32)((value >> (16 * i)) & 0xFFFF) << 5 | d);
}

void emit_pointer(emit_t *e, int d, const void *to)
{
   mov_wide(e, R(d), (UINT64)(size_t)to);
}

void emit_extend(emit_t *e, int size, int d, int a)
{
   if (size == M_S16)
      DP(0x13003C00u, R(d), R(a), 0);
   else
      BITS(R(d), R(a), 0, size == M_U8 ? 7 : 15);
}

static const UINT32 operations[5] = { 0x2B000000, 0x6B000000, 0x6A000000, 0x2A000000, 0x4A000000 };

void emit_op(emit_t *e, int op, int d, int a, int b)
{
   DP(operations[op], R(d), R(a), R(b));
}

static void op_imm(emit_t *e, int op, UINT32 d, UINT32 a, UINT32 imm)
{
   if (op <= O_SUB && imm < 0x1000)
      OP((op == O_ADD ? 0x31000000u : 0x71000000u) | imm << 10 | a << 5 | d);
   else
   {
      mov_imm(e, IP, imm);
      DP(operations[op], d, a, IP);
   }
}

void emit_op_imm(emit_t *e, int op, int d, int a, UINT32 imm)
{
   op_imm(e, op, R(d), R(a), imm);
}

void emit_shift(emit_t *e, int kind, int d, int a, unsigned n)
{
   if (!n)
      emit_mov(e, d, a);
   else if (kind == K_SHL)
      BITS(R(d), R(a), 32 - n, 31 - n);
   else if (kind == K_SHR)
      BITS(R(d), R(a), n, 31);
   else
      DP(0x13007C00u | n << 16, R(d), R(a), 0);
}

void emit_mul(emit_t *e, int d, int a)
{
   DP(0x1B007C00u, R(d), R(d), R(a));
}

void emit_cmp(emit_t *e, int a, int b)
{
   DP(0x6B000000u, ZR, R(a), R(b));
}

void emit_cmp_imm(emit_t *e, int a, UINT32 imm)
{
   op_imm(e, O_SUB, ZR, R(a), imm);
}

static const UINT8 conditions[11] = { AL, EQ, NE, LT, GE, LE, GT, CS, CC, CS, VS };

void emit_set(emit_t *e, int condition, int d)
{
   DP(0x1A800400u | (conditions[condition] ^ 1u) << 12, R(d), ZR, ZR);        /* cset */
}

UINT8 *emit_find_page(emit_t *e, int d, int ofs)
{
   find_field(e, ofs);
   DP(0xF8607800u, R(d), IP, R(d));                                 /* ldr d, [ip, d, lsl 3] */
   return emit_jump_null(e, d);
}

UINT8 *emit_jump_null(emit_t *e, int pointer)
{
   OP(0xB4000000u | R(pointer));                                    /* cbz */
   return e->p - 4;
}

UINT8 *emit_jump(emit_t *e, int condition)
{
   OP(condition == C_ALWAYS ? 0x14000000u : 0x54000000u | conditions[condition]);
   return e->p - 4;
}

void emit_jump_pointer(emit_t *e, int pointer)
{
   OP(0xD61F0000u | R(pointer) << 5);                               /* br */
}

void emit_patch(UINT8 *at, const UINT8 *to)
{
   const UINT32 distance = (UINT32)((to - at) >> 2);
   UINT32 op;

   memcpy(&op, at, 4);
   if ((op & 0xFC000000u) == 0x14000000u)
      op = (op & 0xFC000000u) | (distance & 0x03FFFFFFu);
   else
      op = (op & 0xFF00001Fu) | (distance & 0x7FFFFu) << 5;
   memcpy(at, &op, 4);
}

UINT8 *emit_check_limit(emit_t *e, UINT8 **limit)
{
   *limit = e->p;
   emit_cmp_imm(e, K2, 0);
   return emit_jump(e, C_LT);
}

void emit_set_limit(UINT8 *at, int limit)
{
   UINT32 op;

   memcpy(&op, at, 4);
   op |= (UINT32)limit << 10;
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
   DP(0xAA000000u, 0, ZR, CPU);
   mov_wide(e, IP, (UINT64)(size_t)function);
   OP(0xD63F0000u | IP << 5);                                       /* blr */
}

/* stp and ldp of 64 bits, @n in 8 bytes from the stack pointer */
#define STP(a, b, n)    OP(0xA9000000u | (UINT32)(n) << 15 | (UINT32)(b) << 10 | SP << 5 | (UINT32)(a))
#define LDP(a, b, n)    OP(0xA9400000u | (UINT32)(n) << 15 | (UINT32)(b) << 10 | SP << 5 | (UINT32)(a))

void emit_begin(emit_t *e)
{
   OP(0xA9BD0000u | LR << 10 | SP << 5 | FP);                       /* stp fp, lr, [sp, #-48]! */
   OP(0x910003FDu);                                                 /* mov fp, sp */
   STP(19, 20, 2);
   STP(21, 22, 4);
   DP(0xAA000000u, CPU, ZR, 0);
   OP(0xD61F0000u | 1 << 5);                                        /* br x1 */
}

void emit_end(emit_t *e)
{
   LDP(19, 20, 2);
   LDP(21, 22, 4);
   OP(0xA8C30000u | LR << 10 | SP << 5 | FP);                       /* ldp fp, lr, [sp], #48 */
   OP(0xD65F03C0u);                                                 /* ret */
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

#endif  /* JIT_EMIT_ARM64 */
