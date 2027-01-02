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
 * R4650JitArm32.c
 *
 * The R4650's recompiler for ARM of 32 bits, from version 7 on and with VFP: what R4650Jit32.c needs of the processor.
 *
 * r4 is the CPU (r4650_t), r5 what was left of the time where the block began, r10 has the pages of memory for reading and r11
 * those for writing, and r6 to r9 have registers of the CPU. r0 to r3, ip and lr are scratch.
 */

#include "R4650Jit32.h"

#ifdef R4650_JIT_ARM32

#include <string.h>

enum { R3 = 3, CPU = 4, READ_PAGES = 10, WRITE_PAGES = 11, IP = 12, SP = 13, LR = 14, PC = 15 };

const UINT8 r4650_hosts[NUM_HOSTS] = { 6, 7, 8, 9 };

typedef void (*enter_t)(r4650_t *c, const UINT8 *code);

enum { EQ = 0, NE, CS, CC, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL };

#define ALWAYS       0xE0000000u
#define IMMEDIATE    0x02000000u

static void emit(cc_t *cc, UINT32 op)
{
   memcpy(cc->p, &op, 4);
   cc->p += 4;
}

#define OP(op)  emit(cc, (op))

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

/******************************************************************************
 Operations
******************************************************************************/

void e_ld(cc_t *cc, int d, int ofs)
{
   OP(ALWAYS | 0x05900000 | CPU << 16 | (UINT32)d << 12 | (UINT32)ofs);
}

void e_st(cc_t *cc, int ofs, int reg)
{
   OP(ALWAYS | 0x05800000 | CPU << 16 | (UINT32)reg << 12 | (UINT32)ofs);
}

void e_st_imm(cc_t *cc, int ofs, UINT32 imm)
{
   e_mov_imm(cc, IP, imm);
   e_st(cc, ofs, IP);
}

void e_st8_imm(cc_t *cc, int ofs, UINT32 imm)
{
   e_mov_imm(cc, IP, imm);
   OP(ALWAYS | 0x05C00000 | CPU << 16 | IP << 12 | (UINT32)ofs);
}

void e_xor_from(cc_t *cc, int d, int ofs)
{
   e_ld(cc, IP, ofs);
   OP(ALWAYS | 0x00200000 | (UINT32)d << 16 | (UINT32)d << 12 | IP);
}

void e_or_to(cc_t *cc, int ofs, int reg)
{
   e_ld(cc, IP, ofs);
   OP(ALWAYS | 0x01800000 | IP << 16 | IP << 12 | (UINT32)reg);
   e_st(cc, ofs, IP);
}

/* @distance: less than 16 */
void e_load(cc_t *cc, int kind, int d, int base, int distance)
{
   static const UINT32 ops[5] = { 0x05D00000, 0x01D000D0, 0x01D000B0, 0x01D000F0, 0x05900000 };

   OP(ALWAYS | ops[kind] | (UINT32)base << 16 | (UINT32)d << 12 | (UINT32)distance);
}

void e_store(cc_t *cc, int kind, int reg, int base, int distance)
{
   const UINT32 op = kind == M_8 ? 0x05C00000 : kind == M_16 ? 0x01C000B0 : 0x05800000;

   OP(ALWAYS | op | (UINT32)base << 16 | (UINT32)reg << 12 | (UINT32)distance);
}

void e_mov(cc_t *cc, int d, int a)
{
   if (d != a)
      OP(ALWAYS | 0x01A00000 | (UINT32)d << 12 | (UINT32)a);
}

void e_mov_imm(cc_t *cc, int d, UINT32 imm)
{
   UINT32 encoded;

   if (encode(imm, &encoded))
      OP(ALWAYS | IMMEDIATE | 0x01A00000 | (UINT32)d << 12 | encoded);
   else if (encode(~imm, &encoded))
      OP(ALWAYS | IMMEDIATE | 0x01E00000 | (UINT32)d << 12 | encoded);        /* mvn */
   else
   {
      OP(ALWAYS | 0x03000000 | (imm >> 12 & 15) << 16 | (UINT32)d << 12 | (imm & 0xFFF));          /* movw */
      if (imm >> 16)
         OP(ALWAYS | 0x03400000 | imm >> 28 << 16 | (UINT32)d << 12 | (imm >> 16 & 0xFFF));        /* movt */
   }
}

void e_extend(cc_t *cc, int kind, int d, int a)
{
   static const UINT32 ops[4] = { 0x06EF0070, 0x06AF0070, 0x06FF0070, 0x06BF0070 };

   OP(ALWAYS | ops[kind] | (UINT32)d << 12 | (UINT32)a);
}

/* With the flags */
static const UINT32 operations[7] = { 0x00900000, 0x00B00000, 0x00500000, 0x00D00000, 0x00100000, 0x01900000, 0x00300000 };

void e_op(cc_t *cc, int op, int d, int a, int b)
{
   OP(ALWAYS | operations[op] | (UINT32)a << 16 | (UINT32)d << 12 | (UINT32)b);
}

/* With the value in ip, if it is none that an instruction can have */
static void immediate(cc_t *cc, UINT32 op, int d, int a, UINT32 imm)
{
   UINT32 encoded = IP;

   if (encode(imm, &encoded))
      op |= IMMEDIATE;
   else
      e_mov_imm(cc, IP, imm);
   OP(ALWAYS | op | (UINT32)a << 16 | (UINT32)d << 12 | encoded);
}

void e_op_imm(cc_t *cc, int op, int d, int a, UINT32 imm)
{
   UINT32 encoded;

   /* The flags are the same, but for 0 */
   if (op == O_ADD && (INT32)imm < 0 && encode(0u - imm, &encoded) && !encode(imm, &encoded))
      immediate(cc, operations[O_SUB], d, a, 0u - imm);
   else
      immediate(cc, operations[op], d, a, imm);
}

void e_shift(cc_t *cc, int kind, int d, int a, unsigned n)
{
   OP(ALWAYS | 0x01A00000 | (UINT32)d << 12 | n << 7 | (UINT32)kind << 5 | (UINT32)a);
}

void e_shift_by(cc_t *cc, int kind, int d, int a, int b)
{
   OP(ALWAYS | 0x02000000 | (UINT32)b << 16 | T1 << 12 | 31);                 /* and r1, b, 31 */
   OP(ALWAYS | 0x01A00010 | (UINT32)d << 12 | T1 << 8 | (UINT32)kind << 5 | (UINT32)a);
}

void e_cmp(cc_t *cc, int a, int b)
{
   OP(ALWAYS | 0x01500000 | (UINT32)a << 16 | (UINT32)b);
}

void e_cmp_imm(cc_t *cc, int a, UINT32 imm)
{
   immediate(cc, 0x01500000, 0, a, imm);
}

static const UINT8 conditions[10] = { AL, EQ, NE, LT, GE, LE, GT, CC, CS, VS };

static void set_to(cc_t *cc, unsigned condition, int d)
{
   OP(ALWAYS | IMMEDIATE | 0x01A00000 | (UINT32)d << 12);
   OP((UINT32)condition << 28 | IMMEDIATE | 0x01A00000 | (UINT32)d << 12 | 1);
}

void e_set(cc_t *cc, int condition, int d)
{
   set_to(cc, conditions[condition], d);
}

void e_mul(cc_t *cc, bool is_signed)
{
   OP(ALWAYS | (is_signed ? 0x00C00090 : 0x00800090) | T2 << 16 | T0 << 12 | T1 << 8 | T0);
}

UINT8 *e_jump(cc_t *cc, int condition)
{
   OP((UINT32)conditions[condition] << 28 | 0x0A000000);
   return cc->p - 4;
}

void r4650_host_patch(UINT8 *at, const UINT8 *to)
{
   const UINT32 distance = (UINT32)((to - (at + 8)) >> 2);
   UINT32 op;

   memcpy(&op, at, 4);
   op = (op & 0xFF000000) | (distance & 0x00FFFFFF);
   memcpy(at, &op, 4);
}

void e_jump_to(cc_t *cc, int reg)
{
   OP(ALWAYS | 0x012FFF10 | (UINT32)reg);                                     /* bx */
}

void e_call(cc_t *cc, int fn, int reg, UINT32 imm, UINT32 imm2)
{
   if (reg >= 0)
      e_mov(cc, 1, reg);
   else
      e_mov_imm(cc, 1, imm);
   e_mov_imm(cc, 2, imm2);
   e_mov(cc, 0, CPU);
   e_mov_imm(cc, IP, (UINT32)(size_t)r4650_jit_functions[fn]);
   OP(ALWAYS | 0x012FFF30 | IP);                                              /* blx */
}

/* Bits of a */
static void bits(cc_t *cc, int d, int a, unsigned low, UINT32 most)
{
   unsigned count = 0;

   while (most >> count)
      count++;
   OP(ALWAYS | 0x07E00050 | (count - 1) << 16 | (UINT32)d << 12 | low << 7 | (UINT32)a);          /* ubfx */
}

void e_find_page(cc_t *cc, bool writes)
{
   bits(cc, T1, T0, 16, cc->cpu->mask >> 16);
   OP(ALWAYS | 0x07900100 | (writes ? WRITE_PAGES : READ_PAGES) << 16 | T1 << 12 | T1);           /* ldr r1, [pages, r1, lsl 2] */
   e_cmp_imm(cc, T1, 0);
}

void e_find_line(cc_t *cc)
{
   bits(cc, T2, T0, LINE_SHIFT, cc->cpu->mask >> LINE_SHIFT);
   e_mov_imm(cc, IP, (UINT32)(size_t)cc->jit->lines);
   OP(ALWAYS | 0x00800080 | IP << 16 | IP << 12 | T2);                        /* add ip, ip, r2, lsl 1 */
   e_load(cc, M_16, T2, IP, 0);
   e_cmp_imm(cc, T2, 0);
}

/******************************************************************************
 Floating Point
******************************************************************************/

/* Numbers 0 and 1 are d0 and d1, or s0 and s2: these have the same numbers in an instruction */
#define KIND  (is_double ? 0x100u : 0u)

void e_fld(cc_t *cc, bool is_double, int n, int ofs)
{
   OP(ALWAYS | 0x0D900A00 | KIND | CPU << 16 | (UINT32)n << 12 | (UINT32)ofs / 4);
}

void e_fst(cc_t *cc, bool is_double, int ofs)
{
   OP(ALWAYS | 0x0D800A00 | KIND | CPU << 16 | (UINT32)ofs / 4);
}

void e_fop(cc_t *cc, bool is_double, int op)
{
   static const UINT32 ops[5] = { 0x0E300A01, 0x0E300A41, 0x0E200A01, 0x0E800A01, 0x0EB10AC0 };

   OP(ALWAYS | ops[op] | KIND);
}

void e_fconvert(cc_t *cc, bool to_double)
{
   OP(ALWAYS | (to_double ? 0x0EB70AC0 : 0x0EB70BC0));
}

void e_ffrom(cc_t *cc, bool to_double, int ofs)
{
   e_fld(cc, false, 0, ofs);
   OP(ALWAYS | (to_double ? 0x0EB80BC0 : 0x0EB80AC0));
}

/* What does not fit is the nearest one that does, and what is not a number is 0 */
void e_fto(cc_t *cc, bool is_double, bool truncates, UINT8 *sites[2])
{
   OP(ALWAYS | 0x0EB40A40 | KIND);                                            /* vcmp with itself */
   OP(ALWAYS | 0x0EF1FA10);                                                   /* vmrs */
   sites[0] = e_jump(cc, C_OVERFLOW);
   OP(ALWAYS | (truncates ? 0x0EBD0AC0 : 0x0EBD0A40) | KIND);
   OP(ALWAYS | 0x0E100A10 | T0 << 12);                                        /* vmov r0, s0 */
   OP(ALWAYS | 0x00200FC0 | T0 << 16 | IP << 12 | T0);                        /* eor ip, r0, r0, asr 31: 7FFFFFFF for both */
   OP(ALWAYS | 0x01E00000 | IP << 12 | IP);                                   /* mvn ip, ip */
   e_cmp_imm(cc, IP, 0x80000000);
   sites[1] = e_jump(cc, C_EQ);
}

void e_fcompare(cc_t *cc, bool is_double, unsigned condition, int ofs_a, int ofs_b)
{
   /* What the flags are then. Those that are not equal nor ordered have C and V. */
   static const UINT8 flags[8] = { AL, VS, EQ, EQ, MI, LT, LS, LE };

   e_fld(cc, is_double, 0, ofs_a);
   e_fld(cc, is_double, 1, ofs_b);
   OP(ALWAYS | 0x0EB40A41 | KIND);                                            /* vcmp */
   OP(ALWAYS | 0x0EF1FA10);                                                   /* vmrs */
   set_to(cc, flags[condition], T0);
   if (condition == 3)
      OP((UINT32)VS << 28 | IMMEDIATE | 0x01A00000 | T0 << 12 | 1);           /* or not ordered */
}

/******************************************************************************
 The Blocks
******************************************************************************/

UINT8 *r4650_host_check_time(cc_t *cc)
{
   UINT8 *cost = cc->p;
   UINT8 *no_time;

   OP(ALWAYS | 0x03000000 | IP << 12);                                        /* movw ip, cost */
   e_cmp(cc, LEFT, IP);
   no_time = e_jump(cc, C_LT);
   swap(cc);
   r4650_host_patch(no_time, cc->p);
   r4650_host_leave_to(cc, cc->pc);
   swap(cc);
   return cost;
}

/* It is less than 4096 */
void r4650_host_set_cost(UINT8 *at, int cost)
{
   UINT32 op;

   memcpy(&op, at, 4);
   op |= (UINT32)cost;
   memcpy(at, &op, 4);
}

void r4650_host_begin(jit_t *j)
{
   cc_t here;
   cc_t *cc = &here;

   memset(cc, 0, sizeof(*cc));
   cc->jit  = j;
   cc->p    = j->code;
   j->enter = cc->p;
   OP(ALWAYS | 0x092D0000 | 0x4FF8);                                          /* push {r3 to r11, lr} */
   e_mov(cc, CPU, 0);
   e_mov_imm(cc, IP, (UINT32)OFS(read_page));
   OP(ALWAYS | 0x00800000 | CPU << 16 | READ_PAGES << 12 | IP);
   e_mov_imm(cc, IP, (UINT32)OFS(write_page));
   OP(ALWAYS | 0x00800000 | CPU << 16 | WRITE_PAGES << 12 | IP);
   e_ld(cc, LEFT, OFS(cycles));
   e_ld(cc, IP, OFS(stop));
   e_op(cc, O_SUB, LEFT, LEFT, IP);
   e_jump_to(cc, 1);

   j->exit_cycles = cc->p;
   e_ld(cc, IP, OFS(stop));
   e_op(cc, O_ADD, LEFT, LEFT, IP);
   e_st(cc, OFS(cycles), LEFT);
   j->exit_pc     = cc->p;
   e_ld(cc, T0, OFS(pc));
   e_op_imm(cc, O_ADD, T0, T0, 4);
   e_st(cc, OFS(next_pc), T0);
   e_st8_imm(cc, OFS(in_delay), 0);
   j->exit_raw    = cc->p;
   OP(ALWAYS | 0x08BD0000 | 0x8FF8);                                          /* pop {r3 to r11, pc} */
}

void r4650_host_end(jit_t *j)
{
   (void)j;
}

void r4650_host_enter(r4650_t *c, const UINT8 *code)
{
   enter_t enter;

   memcpy(&enter, &c->jit->enter, sizeof(enter));
   enter(c, code);
}

void r4650_host_publish(const jit_t *j, UINT8 *start, UINT8 *end)
{
   (void)j;
   __builtin___clear_cache((char *)start, (char *)end);
}

bool r4650_host_supported(void)
{
   return true;
}

#endif  /* R4650_JIT_ARM32 */
