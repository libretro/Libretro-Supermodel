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
 * R4650JitX86_32.c
 *
 * The R4650's recompiler for x86 of 32 bits: what R4650Jit32.c needs of the processor.
 *
 * ebx is the CPU (r4650_t + 128, for short offsets), ebp what was left of the time where the block began, and esi and
 * edi have registers of the CPU. eax, ecx and edx are scratch. The arguments of functions are on the stack.
 */

#include "R4650Jit32.h"

#ifdef R4650_JIT_X86_32

#include <string.h>

#include <features/features_cpu.h>

enum { EBX = 3, ESP = 4, EBP = 5, ESI = 6, EDI = 7 };

const UINT8 r4650_hosts[NUM_HOSTS] = { ESI, EDI };

#define BIAS  128

typedef void (JIT_ABI *enter_t)(r4650_t *c, const UINT8 *code);

#define E8(v)           (*cc->p++ = (UINT8)(v))
#define E2(a, b)        (E8(a), E8(b))
#define E3(a, b, c)     (E8(a), E8(b), E8(c))
#define E4(a, b, c, d)  (E8(a), E8(b), E8(c), E8(d))

static void e32(cc_t *cc, UINT32 v)
{
   memcpy(cc->p, &v, 4);
   cc->p += 4;
}

/* ModRM for [ebx + ofs] */
static void mem(cc_t *cc, int reg, int ofs)
{
   ofs -= BIAS;
   if (ofs >= -128 && ofs <= 127)
      E2(0x43 | reg << 3, ofs);
   else
   {
      E8(0x83 | reg << 3);
      e32(cc, (UINT32)ofs);
   }
}

#define MODRM(reg, rm)  E8(0xC0 | (reg) << 3 | (rm))

/******************************************************************************
 Operations
******************************************************************************/

void e_ld(cc_t *cc, int d, int ofs)
{
   E8(0x8B);
   mem(cc, d, ofs);
}

void e_st(cc_t *cc, int ofs, int reg)
{
   E8(0x89);
   mem(cc, reg, ofs);
}

void e_st_imm(cc_t *cc, int ofs, UINT32 imm)
{
   E8(0xC7);
   mem(cc, 0, ofs);
   e32(cc, imm);
}

void e_st8_imm(cc_t *cc, int ofs, UINT32 imm)
{
   E8(0xC6);
   mem(cc, 0, ofs);
   E8(imm);
}

void e_xor_from(cc_t *cc, int d, int ofs)
{
   E8(0x33);
   mem(cc, d, ofs);
}

void e_or_to(cc_t *cc, int ofs, int reg)
{
   E8(0x09);
   mem(cc, reg, ofs);
}

void e_load(cc_t *cc, int kind, int d, int base, int distance)
{
   static const UINT8 opcodes[4] = { 0xB6, 0xBE, 0xB7, 0xBF };      /* movzx and movsx */

   if (kind == M_32)
      E8(0x8B);
   else
      E2(0x0F, opcodes[kind]);
   E2(0x40 | d << 3 | base, distance);
}

void e_store(cc_t *cc, int kind, int reg, int base, int distance)
{
   if (kind == M_16)
      E8(0x66);
   E8(kind == M_8 ? 0x88 : 0x89);
   E2(0x40 | reg << 3 | base, distance);
}

void e_mov(cc_t *cc, int d, int a)
{
   if (d != a)
   {
      E8(0x8B);
      MODRM(d, a);
   }
}

void e_mov_imm(cc_t *cc, int d, UINT32 imm)
{
   E8(0xB8 | d);
   e32(cc, imm);
}

void e_extend(cc_t *cc, int kind, int d, int a)
{
   static const UINT8 opcodes[4] = { 0xB6, 0xBE, 0xB7, 0xBF };

   E2(0x0F, opcodes[kind]);
   MODRM(d, a);
}

/* As their opcode with a register as the destination. Those with an immediate value have the bits above the lowest 3. */
static const UINT8 operations[7] = { 0x03, 0x13, 0x2B, 0x1B, 0x23, 0x0B, 0x33 };

void e_op(cc_t *cc, int op, int d, int a, int b)
{
   e_mov(cc, d, a);
   E8(operations[op]);
   MODRM(d, b);
}

static void immediate(cc_t *cc, int number, int d, UINT32 imm)
{
   const bool is_short = (INT32)imm >= -128 && (INT32)imm <= 127;

   E8(is_short ? 0x83 : 0x81);
   MODRM(number, d);
   if (is_short)
      E8(imm);
   else
      e32(cc, imm);
}

void e_op_imm(cc_t *cc, int op, int d, int a, UINT32 imm)
{
   e_mov(cc, d, a);
   immediate(cc, operations[op] >> 3, d, imm);
}

static const UINT8 shifts[3] = { 4, 5, 7 };

void e_shift(cc_t *cc, int kind, int d, int a, unsigned n)
{
   e_mov(cc, d, a);
   E8(0xC1);
   MODRM(shifts[kind], d);
   E8(n);
}

void e_shift_by(cc_t *cc, int kind, int d, int a, int b)
{
   e_mov(cc, d, a);
   e_mov(cc, T1, b);
   E8(0xD3);
   MODRM(shifts[kind], d);
}

void e_cmp(cc_t *cc, int a, int b)
{
   E8(0x3B);
   MODRM(a, b);
}

void e_cmp_imm(cc_t *cc, int a, UINT32 imm)
{
   immediate(cc, 7, a, imm);
}

/* After C_ALWAYS */
static const UINT8 conditions[10] = { 0, 0x4, 0x5, 0xC, 0xD, 0xE, 0xF, 0x2, 0x3, 0x0 };

void e_set(cc_t *cc, int condition, int d)
{
   E2(0x0F, 0x90 | conditions[condition]);
   MODRM(0, d);
   e_extend(cc, M_8, d, d);
}

void e_mul(cc_t *cc, bool is_signed)
{
   E8(0xF7);
   MODRM(is_signed ? 5 : 4, T1);
}

UINT8 *e_jump(cc_t *cc, int condition)
{
   if (condition == C_ALWAYS)
      E8(0xE9);
   else
      E2(0x0F, 0x80 | conditions[condition]);
   e32(cc, 0);
   return cc->p - 4;
}

void r4650_host_patch(UINT8 *at, const UINT8 *to)
{
   const INT32 distance = (INT32)(to - (at + 4));
   memcpy(at, &distance, 4);
}

void e_jump_to(cc_t *cc, int reg)
{
   E8(0xFF);
   MODRM(4, reg);
}

static void argument(cc_t *cc, int at, UINT32 imm)
{
   E4(0xC7, 0x44, 0x24, at);                                        /* mov dword [esp + at], imm */
   e32(cc, imm);
}

void e_call(cc_t *cc, int fn, int reg, UINT32 imm, UINT32 imm2)
{
   const size_t function = (size_t)r4650_jit_functions[fn];

   if (reg >= 0)
      E4(0x89, 0x44 | reg << 3, 0x24, 4);                           /* mov [esp + 4], reg */
   else
      argument(cc, 4, imm);
   argument(cc, 8, imm2);
   E3(0x8D, 0x43, -BIAS);                                           /* lea eax, [ebx - BIAS] */
   E3(0x89, 0x04, 0x24);                                            /* mov [esp], eax */
   E8(0xE8);
   e32(cc, 0);
   r4650_host_patch(cc->p - 4, (const UINT8 *)function);
}

void e_find_page(cc_t *cc, bool writes)
{
   e_shift(cc, K_SHR, T1, T0, 16);
   e_op_imm(cc, O_AND, T1, T1, cc->cpu->mask >> 16);
   E3(0x8B, 0x8C, 0x8B);                                            /* mov ecx, [ebx + ecx * 4 + pages] */
   e32(cc, (UINT32)((writes ? OFS(write_page) : OFS(read_page)) - BIAS));
   E2(0x85, 0xC9);                                                  /* test ecx, ecx */
}

void e_find_line(cc_t *cc)
{
   e_shift(cc, K_SHR, T2, T0, LINE_SHIFT);
   e_op_imm(cc, O_AND, T2, T2, cc->cpu->mask >> LINE_SHIFT);
   E4(0x66, 0x83, 0x3C, 0x55);                                      /* cmp word [edx * 2 + lines], 0 */
   e32(cc, (UINT32)(size_t)cc->jit->lines);
   E8(0);
}

/******************************************************************************
 Floating Point
******************************************************************************/

#ifdef HAVE_JIT_FPU
enum { X_LD = 0x10, X_ST = 0x11, X_FROM = 0x2A, X_CVTT = 0x2C, X_CVT = 0x2D, X_UCOMI = 0x2E };

static void sse(cc_t *cc, int prefix, int op)
{
   if (prefix)
      E8(prefix);
   E2(0x0F, op);
}

#define KIND  (is_double ? 0xF2 : 0xF3)

void e_fld(cc_t *cc, bool is_double, int n, int ofs)
{
   sse(cc, KIND, X_LD);
   mem(cc, n, ofs);
}

void e_fst(cc_t *cc, bool is_double, int ofs)
{
   sse(cc, KIND, X_ST);
   mem(cc, 0, ofs);
}

void e_fop(cc_t *cc, bool is_double, int op)
{
   static const UINT8 opcodes[5] = { 0x58, 0x5C, 0x59, 0x5E, 0x51 };

   sse(cc, KIND, opcodes[op]);
   MODRM(0, op == F_SQRT ? 0 : 1);
}

void e_fconvert(cc_t *cc, bool to_double)
{
   sse(cc, to_double ? 0xF3 : 0xF2, 0x5A);
   MODRM(0, 0);
}

void e_ffrom(cc_t *cc, bool to_double, int ofs)
{
   E3(0x0F, 0x57, 0xC0);                                            /* xorps xmm0, xmm0 */
   sse(cc, to_double ? 0xF2 : 0xF3, X_FROM);
   mem(cc, 0, ofs);
}

void e_fto(cc_t *cc, bool is_double, bool truncates, UINT8 *sites[2])
{
   sse(cc, KIND, truncates ? X_CVTT : X_CVT);
   MODRM(T0, 0);
   e_cmp_imm(cc, T0, 0x80000000);
   sites[0] = e_jump(cc, C_EQ);
   sites[1] = NULL;
}

void e_fcompare(cc_t *cc, bool is_double, unsigned condition, int ofs_a, int ofs_b)
{
   /* What the flags are then, of the numbers the other way round for 4 and 6. Not ordered is as below and equal. */
   static const UINT8 flags[8] = { 0, 0xA, 0x4, 0x4, 0x7, 0x2, 0x3, 0x6 };
   const bool swapped          = condition == 4 || condition == 6;

   e_fld(cc, is_double, 0, swapped ? ofs_b : ofs_a);
   sse(cc, is_double ? 0x66 : 0, X_UCOMI);
   mem(cc, 0, swapped ? ofs_a : ofs_b);
   E2(0x0F, 0x90 | flags[condition]);
   MODRM(0, T0);
   if (condition == 2)
   {
      E2(0x0F, 0x9B);                                               /* setnp cl */
      MODRM(0, T1);
      E2(0x22, 0xC1);                                               /* and al, cl */
   }
   e_extend(cc, M_8, T0, T0);
}
#endif

/******************************************************************************
 The Blocks
******************************************************************************/

UINT8 *r4650_host_check_time(cc_t *cc)
{
   UINT8 *cost, *no_time;

   E2(0x81, 0xFD);                                                  /* cmp ebp, cost */
   cost    = cc->p;
   e32(cc, 0);
   no_time = e_jump(cc, C_LT);
   swap(cc);
   r4650_host_patch(no_time, cc->p);
   r4650_host_leave_to(cc, cc->pc);
   swap(cc);
   return cost;
}

void r4650_host_set_cost(UINT8 *at, int cost)
{
   memcpy(at, &cost, 4);
}

void r4650_host_begin(jit_t *j)
{
   static const UINT8 enter_code[] =
   {
      0x53,                                  /* push ebx */
      0x56,                                  /* push esi */
      0x57,                                  /* push edi */
      0x55,                                  /* push ebp */
      0x83, 0xEC, 0x1C,                      /* sub esp, 28 */
      0x8B, 0x5C, 0x24, 0x30,                /* mov ebx, [esp + 48] */
      0x83, 0xEB, 0x80                       /* sub ebx, -BIAS */
   };
   static const UINT8 exit_code[] =
   {
      0x83, 0xC4, 0x1C,                      /* add esp, 28 */
      0x5D,                                  /* pop ebp */
      0x5F,                                  /* pop edi */
      0x5E,                                  /* pop esi */
      0x5B,                                  /* pop ebx */
      0xC3                                   /* ret */
   };
   cc_t here;
   cc_t *cc = &here;

   memset(cc, 0, sizeof(*cc));
   cc->jit  = j;
   cc->p    = j->code;
   j->enter = cc->p;
   memcpy(cc->p, enter_code, sizeof(enter_code));
   cc->p   += sizeof(enter_code);
   e_ld(cc, LEFT, OFS(cycles));
   e_ld(cc, T0, OFS(stop));
   e_op(cc, O_SUB, LEFT, LEFT, T0);
   E4(0xFF, 0x64, 0x24, 0x34);               /* jmp [esp + 52] */

   j->exit_cycles = cc->p;
   e_ld(cc, T0, OFS(stop));
   e_op(cc, O_ADD, LEFT, LEFT, T0);
   e_st(cc, OFS(cycles), LEFT);
   j->exit_pc     = cc->p;
   e_ld(cc, T0, OFS(pc));
   e_op_imm(cc, O_ADD, T0, T0, 4);
   e_st(cc, OFS(next_pc), T0);
   e_st8_imm(cc, OFS(in_delay), 0);
   j->exit_raw    = cc->p;
   memcpy(cc->p, exit_code, sizeof(exit_code));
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
   (void)start;
   (void)end;
}

bool r4650_host_supported(void)
{
#ifdef HAVE_JIT_FPU
   return (cpu_features_get() & RETRO_SIMD_SSE2) != 0;
#else
   return true;
#endif
}

#endif  /* R4650_JIT_X86_32 */
