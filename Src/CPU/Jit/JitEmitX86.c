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
 * JitEmitX86.c
 *
 * JitEmit.h for x86. rbx is the CPU + 128, for short offsets. T0 to T2 are eax, ecx and edx, and K0 to K2 r12d, r13d and ebp,
 * or esi, edi and ebp with 32 bits, where the arguments of functions are on the stack.
 */

#include "JitEmit.h"

#ifdef JIT_EMIT_X86

#include <string.h>

#ifdef _WIN64
#include <windows.h>
#endif

#if defined(_WIN64) || defined(JIT_TEST_WIN64_ABI)
#define JIT_WIN64
#endif

enum { RAX = 0, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15 };

#define BIAS 128

#ifdef JIT_EMIT_X64
#define WIDE 1                               /* pointers */
static const UINT8 registers[6] = { RAX, RCX, RDX, R12, R13, RBP };
#else
#define WIDE 0
static const UINT8 registers[6] = { RAX, RCX, RDX, RSI, RDI, RBP };
#endif
#define R(n) registers[n]

typedef void (JIT_CALL *enter_t)(void *cpu, const UINT8 *code);

#define E8(v)           (*e->p++ = (UINT8)(v))
#define E2(a, b)        (E8(a), E8(b))
#define E3(a, b, c)     (E8(a), E8(b), E8(c))
#define E4(a, b, c, d)  (E8(a), E8(b), E8(c), E8(d))

static void e32(emit_t *e, UINT32 v)
{
   memcpy(e->p, &v, 4);
   e->p += 4;
}

static void e_pointer(emit_t *e, size_t v)
{
   memcpy(e->p, &v, sizeof(v));
   e->p += sizeof(v);
}

/* @op: from 100 on with 0F in front. There is no prefix with 32 bits, as no register is above 7. */
static void opcode(emit_t *e, int wide, int op, int reg, int base)
{
   const int rex = wide << 3 | (reg >> 3) << 2 | base >> 3;

   if (rex)
      E8(0x40 | rex);
   if (op >= 0x100)
      E8(0x0F);
   E8(op);
}

/* With [rbx + ofs] */
static void op_mem(emit_t *e, int wide, int op, int reg, int ofs)
{
   opcode(e, wide, op, reg, 0);
   ofs -= BIAS;
   reg &= 7;
   if (ofs >= -128 && ofs <= 127)
      E2(0x43 | reg << 3, ofs);
   else
   {
      E8(0x83 | reg << 3);
      e32(e, (UINT32)ofs);
   }
}

static void op_mem16(emit_t *e, int op, int reg, int ofs)
{
   E8(0x66);
   op_mem(e, 0, op, reg, ofs);
}

static void op_reg(emit_t *e, int wide, int op, int reg, int src)
{
   opcode(e, wide, op, reg, src);
   E8(0xC0 | (reg & 7) << 3 | (src & 7));
}

/* movzx, movzx, movsx and mov */
static const UINT16 loads[4] = { 0x1B6, 0x1B7, 0x1BF, 0x8B };

void emit_ld(emit_t *e, int size, int d, int ofs)
{
   op_mem(e, 0, loads[size], R(d), ofs);
}

void emit_st(emit_t *e, int size, int ofs, int reg)
{
   if (size == M_U16 || size == M_S16)
      E8(0x66);
   op_mem(e, 0, size == M_U8 ? 0x88 : 0x89, R(reg), ofs);
}

void emit_st_imm(emit_t *e, int size, int ofs, UINT32 imm)
{
   if (size == M_U16 || size == M_S16)
      E8(0x66);
   op_mem(e, 0, size == M_U8 ? 0xC6 : 0xC7, 0, ofs);
   if (size == M_32)
      e32(e, imm);
   else
   {
      E8(imm);
      if (size != M_U8)
         E8(imm >> 8);
   }
}

void emit_ld_pointer(emit_t *e, int d, int ofs)
{
   op_mem(e, WIDE, 0x8B, R(d), ofs);
}


void emit_or_to(emit_t *e, int size, int ofs, int reg)
{
   if (size == M_32)
      op_mem(e, 0, 0x09, R(reg), ofs);
   else
      op_mem16(e, 0x09, R(reg), ofs);
}

void emit_add16_to(emit_t *e, int ofs, int reg)
{
   op_mem16(e, 0x01, R(reg), ofs);
}

void emit_sub16_to(emit_t *e, int ofs, int reg)
{
   op_mem16(e, 0x29, R(reg), ofs);
}

/* With 16 bits of immediate value an instruction is slow to decode, and a part that is stored alone is slow to load with the
 * rest. So these are a load, an operation and a store where there is a register for it, which is esi. */
static void op16_imm_to(emit_t *e, int kind, int ofs, UINT32 imm)
{
   if ((INT16)imm >= -128 && (INT16)imm <= 127)
   {
      op_mem16(e, 0x83, kind, ofs);
      E8(imm);
      return;
   }
#ifdef JIT_EMIT_X64
   op_mem(e, 0, 0x1B7, RSI, ofs);
   E2(0x81, 0xC0 | kind << 3 | RSI);
   e32(e, imm & 0xFFFF);
   op_mem16(e, 0x89, RSI, ofs);
#else
   op_mem16(e, 0x81, kind, ofs);
   E2(imm, imm >> 8);
#endif
}

void emit_add16_imm_to(emit_t *e, int ofs, int imm)
{
   op16_imm_to(e, 0, ofs, (UINT32)imm);
}

void emit_change16(emit_t *e, int ofs, UINT32 clear, UINT32 set)
{
#ifdef JIT_EMIT_X64
   if (clear && set)
   {
      op_mem(e, 0, 0x1B7, RSI, ofs);
      E2(0x81, 0xE6);                                               /* and esi, ... */
      e32(e, ~clear & 0xFFFF);
      E2(0x81, 0xCE);                                               /* or esi, ... */
      e32(e, set);
      op_mem16(e, 0x89, RSI, ofs);
      return;
   }
#endif
   if (clear)
      op16_imm_to(e, 4, ofs, ~clear);
   if (set)
      op16_imm_to(e, 1, ofs, set);
}

void emit_test16(emit_t *e, int ofs, UINT32 bits)
{
   if (!(bits & 0xFF))                                              /* of the upper byte */
   {
      ofs++;
      bits >>= 8;
   }
   op_mem(e, 0, 0xF6, 0, ofs);
   E8(bits);
}

void emit_load(emit_t *e, int size, int d, int base, unsigned index)
{
   opcode(e, 0, loads[size], R(d), 0);
   E8(0x80 | R(d) << 3 | R(base));
   e32(e, 2 * index);
}

void emit_store16(emit_t *e, int reg, int base, unsigned index)
{
   E8(0x66);
   opcode(e, 0, 0x89, R(reg), 0);
   E8(0x80 | (R(reg) & 7) << 3 | R(base));
   e32(e, 2 * index);
}

void emit_index(emit_t *e, int base, int reg)
{
   opcode(e, WIDE, 0x8D, 0, 0);                                     /* lea base, [base + reg * 2] */
   E8(0x04 | R(base) << 3);
   E8(0x40 | R(reg) << 3 | R(base));
}

void emit_mov(emit_t *e, int d, int a)
{
   if (d != a)
      op_reg(e, 0, 0x8B, R(d), R(a));
}

void emit_mov_imm(emit_t *e, int d, UINT32 imm)
{
   opcode(e, 0, 0xB8 | (R(d) & 7), 0, R(d));
   e32(e, imm);
}

void emit_pointer(emit_t *e, int d, const void *to)
{
   opcode(e, WIDE, 0xB8 | (R(d) & 7), 0, R(d));
   e_pointer(e, (size_t)to);
}

void emit_extend(emit_t *e, int size, int d, int a)
{
   op_reg(e, 0, loads[size], R(d), R(a));
}

/* As their opcode with a register as the destination. Those with an immediate value have the bits above the lowest 3. */
static const UINT8 operations[5] = { 0x03, 0x2B, 0x23, 0x0B, 0x33 };

void emit_op(emit_t *e, int op, int d, int a, int b)
{
   emit_mov(e, d, a);
   op_reg(e, 0, operations[op], R(d), R(b));
}

static void immediate(emit_t *e, int number, int d, UINT32 imm)
{
   const bool is_short = (INT32)imm >= -128 && (INT32)imm <= 127;

   opcode(e, 0, is_short ? 0x83 : 0x81, 0, d);
   E8(0xC0 | number << 3 | (d & 7));
   if (is_short)
      E8(imm);
   else
      e32(e, imm);
}

void emit_op_imm(emit_t *e, int op, int d, int a, UINT32 imm)
{
   emit_mov(e, d, a);
   immediate(e, operations[op] >> 3, R(d), imm);
}

void emit_shift(emit_t *e, int kind, int d, int a, unsigned n)
{
   static const UINT8 shifts[3] = { 4, 5, 7 };

   emit_mov(e, d, a);
   if (!n)
      return;
   opcode(e, 0, 0xC1, 0, R(d));
   E2(0xC0 | shifts[kind] << 3 | (R(d) & 7), n);
}

void emit_mul(emit_t *e, int d, int a)
{
   op_reg(e, 0, 0x1AF, R(d), R(a));
}

void emit_cmp(emit_t *e, int a, int b)
{
   op_reg(e, 0, 0x3B, R(a), R(b));
}

void emit_cmp_imm(emit_t *e, int a, UINT32 imm)
{
   if (imm)
      immediate(e, 7, R(a), imm);
   else
      op_reg(e, 0, 0x85, R(a), R(a));                               /* test */
}

/* After C_ALWAYS */
static const UINT8 conditions[11] = { 0, 0x4, 0x5, 0xC, 0xD, 0xE, 0xF, 0x2, 0x2, 0x3, 0x0 };

void emit_set(emit_t *e, int condition, int d)
{
   E3(0x0F, 0x90 | conditions[condition], 0xC0 | R(d));
   emit_extend(e, M_U8, d, d);
}

UINT8 *emit_find_page(emit_t *e, int d, int ofs)
{
   opcode(e, WIDE, 0x8B, 0, 0);                                     /* mov d, [rbx + d * 8 + ofs], or * 4 */
   E2(0x84 | R(d) << 3, (WIDE ? 0xC3 : 0x83) | R(d) << 3);
   e32(e, (UINT32)(ofs - BIAS));
   return emit_jump_null(e, d);
}

UINT8 *emit_jump_null(emit_t *e, int pointer)
{
   op_reg(e, WIDE, 0x85, R(pointer), R(pointer));
   return emit_jump(e, C_EQ);
}

UINT8 *emit_jump(emit_t *e, int condition)
{
   if (condition == C_ALWAYS)
      E8(0xE9);
   else
      E2(0x0F, 0x80 | conditions[condition]);
   e32(e, 0);
   return e->p - 4;
}

void emit_jump_pointer(emit_t *e, int pointer)
{
   E2(0xFF, 0xE0 | R(pointer));
}

void emit_patch(UINT8 *at, const UINT8 *to)
{
   const INT32 distance = (INT32)(to - (at + 4));
   memcpy(at, &distance, 4);
}

UINT8 *emit_check_limit(emit_t *e, UINT8 **limit)
{
   E2(0x81, 0xFD);                                                  /* cmp ebp, ... */
   *limit = e->p;
   e32(e, 0);
   return emit_jump(e, C_LT);
}

void emit_set_limit(UINT8 *at, int limit)
{
   memcpy(at, &limit, 4);
}

#ifdef JIT_EMIT_X64
static void argument(emit_t *e, int reg, int from, INT64 imm)
{
   if (imm < 0)
      op_reg(e, 0, 0x8B, reg, from);
   else
   {
      opcode(e, 0, 0xB8 | (reg & 7), 0, reg);
      e32(e, (UINT32)imm);
   }
}

void emit_call(emit_t *e, emit_function_t function, INT64 a, INT64 b)
{
#ifdef JIT_WIN64
   argument(e, R8, RDX, b);
   argument(e, RDX, RAX, a);
   E4(0x48, 0x8D, 0x4B, -BIAS);                                     /* lea rcx, [rbx - BIAS] */
#else
   argument(e, RSI, RAX, a);
   argument(e, RDX, RDX, b);
   E4(0x48, 0x8D, 0x7B, -BIAS);                                     /* lea rdi, [rbx - BIAS] */
#endif
   E2(0x48, 0xB8);                                                  /* mov rax, ... */
   e_pointer(e, (size_t)function);
   E2(0xFF, 0xD0);                                                  /* call rax */
}

void emit_begin(emit_t *e)
{
   static const UINT8 code[] =
   {
      0x53,                                  /* push rbx */
      0x55,                                  /* push rbp */
      0x56,                                  /* push rsi */
      0x57,                                  /* push rdi */
      0x41, 0x54,                            /* push r12 */
      0x41, 0x55,                            /* push r13 */
      0x41, 0x56,                            /* push r14 */
      0x41, 0x57,                            /* push r15 */
      0x48, 0x83, 0xEC, 0x28,                /* sub rsp, 40 */
#ifdef JIT_WIN64
      0x48, 0x8D, 0x99, BIAS, 0, 0, 0,       /* lea rbx, [rcx + BIAS] */
      0xFF, 0xE2                             /* jmp rdx */
#else
      0x48, 0x8D, 0x9F, BIAS, 0, 0, 0,       /* lea rbx, [rdi + BIAS] */
      0xFF, 0xE6                             /* jmp rsi */
#endif
   };

   memcpy(e->p, code, sizeof(code));
   e->p += sizeof(code);
}

void emit_end(emit_t *e)
{
   static const UINT8 code[] =
   {
      0x48, 0x83, 0xC4, 0x28,                /* add rsp, 40 */
      0x41, 0x5F,                            /* pop r15 */
      0x41, 0x5E,                            /* pop r14 */
      0x41, 0x5D,                            /* pop r13 */
      0x41, 0x5C,                            /* pop r12 */
      0x5F,                                  /* pop rdi */
      0x5E,                                  /* pop rsi */
      0x5D,                                  /* pop rbp */
      0x5B,                                  /* pop rbx */
      0xC3                                   /* ret */
   };

   memcpy(e->p, code, sizeof(code));
   e->p += sizeof(code);
}
#else
/* To [esp + at] */
static void argument(emit_t *e, int at, int from, INT64 imm)
{
   if (imm < 0)
      E4(0x89, 0x44 | from << 3, 0x24, at);
   else
   {
      E4(0xC7, 0x44, 0x24, at);
      e32(e, (UINT32)imm);
   }
}

void emit_call(emit_t *e, emit_function_t function, INT64 a, INT64 b)
{
   argument(e, 4, RAX, a);
   argument(e, 8, RDX, b);
   E3(0x8D, 0x43, -BIAS);                                           /* lea eax, [ebx - BIAS] */
   E3(0x89, 0x04, 0x24);                                            /* mov [esp], eax */
   E8(0xE8);                                                        /* call */
   e32(e, 0);
   emit_patch(e->p - 4, (const UINT8 *)(size_t)function);
}

void emit_begin(emit_t *e)
{
   static const UINT8 code[] =
   {
      0x53,                                  /* push ebx */
      0x56,                                  /* push esi */
      0x57,                                  /* push edi */
      0x55,                                  /* push ebp */
      0x83, 0xEC, 0x1C,                      /* sub esp, 28 */
      0x8B, 0x5C, 0x24, 0x30,                /* mov ebx, [esp + 48] */
      0x83, 0xEB, 0x80,                      /* sub ebx, -BIAS */
      0xFF, 0x64, 0x24, 0x34                 /* jmp [esp + 52] */
   };

   memcpy(e->p, code, sizeof(code));
   e->p += sizeof(code);
}

void emit_end(emit_t *e)
{
   static const UINT8 code[] =
   {
      0x83, 0xC4, 0x1C,                      /* add esp, 28 */
      0x5D,                                  /* pop ebp */
      0x5F,                                  /* pop edi */
      0x5E,                                  /* pop esi */
      0x5B,                                  /* pop ebx */
      0xC3                                   /* ret */
   };

   memcpy(e->p, code, sizeof(code));
   e->p += sizeof(code);
}
#endif

void emit_enter(const UINT8 *begin, void *cpu, const UINT8 *code)
{
   enter_t enter;

   memcpy(&enter, &begin, sizeof(enter));
   enter(cpu, code);
}

#ifdef _WIN64
typedef struct
{
   RUNTIME_FUNCTION function;
   UINT8 version;
   UINT8 prolog_size;
   UINT8 code_count;
   UINT8 frame;
   UINT8 codes[10][2];                       /* where the instruction ends, what it does */
} unwind_t;
#endif

void emit_add_unwind(UINT8 *code, size_t size, const UINT8 *begin)
{
#ifdef _WIN64
   static const UINT8 codes[10][2] =
   {
      { 16, (40 / 8 - 1) << 4 | 2 },         /* sub rsp, 40 */
      { 12, 15 << 4 },                       /* push r15 */
      { 10, 14 << 4 },                       /* push r14 */
      { 8, 13 << 4 },                        /* push r13 */
      { 6, 12 << 4 },                        /* push r12 */
      { 4, 7 << 4 },                         /* push rdi */
      { 3, 6 << 4 },                         /* push rsi */
      { 2, 5 << 4 },                         /* push rbp */
      { 1, 3 << 4 },                         /* push rbx */
      { 0, 0 }
   };
   unwind_t *unwind = (unwind_t *)code;

   unwind->version     = 1;
   unwind->prolog_size = 16;
   unwind->code_count  = 9;
   unwind->frame       = 0;
   memcpy(unwind->codes, codes, sizeof(codes));
   unwind->function.BeginAddress = (DWORD)(begin - code);
   unwind->function.EndAddress   = (DWORD)size;
   unwind->function.UnwindData   = (DWORD)(&unwind->version - code);
   RtlAddFunctionTable(&unwind->function, 1, (DWORD64)(size_t)code);
#else
   (void)code;
   (void)size;
   (void)begin;
#endif
}

void emit_remove_unwind(UINT8 *code)
{
#ifdef _WIN64
   RtlDeleteFunctionTable(&((unwind_t *)code)->function);
#else
   (void)code;
#endif
}

#endif  /* JIT_EMIT_X86 */
