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
 * JitEmit.h
 *
 * A few operations of 32 bits that recompilers make their code of, for x86 and ARM of 32 and 64 bits: JitEmitX86.c,
 * JitEmitArm64.c and JitEmitArm32.c.
 *
 * The code works on a structure, the CPU, whose fields it reads and writes by their offset. Most of them have to be in the first
 * 4 KB of it.
 */

#ifndef INCLUDED_JITEMIT_H
#define INCLUDED_JITEMIT_H

#include <stddef.h>

#include <boolean.h>

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* For the same systems as the PowerPC's recompiler: see ppc_regs.h */
#if defined(HAVE_PPC_JIT) && defined(__aarch64__)
#define JIT_EMIT_ARM64
#elif !defined(NO_PPC_JIT)
#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__)
#if defined(__x86_64__) || defined(_M_X64)
#define JIT_EMIT_X86
#define JIT_EMIT_X64
#elif defined(__i386__) || defined(_M_IX86)
#define JIT_EMIT_X86
#endif
#endif
#if defined(__arm__) && defined(__ARM_ARCH) && __ARM_ARCH >= 7 && defined(__VFP_FP__) && defined(__linux__)
#define JIT_EMIT_ARM32
#endif
#endif
#if defined(JIT_EMIT_ARM64) || defined(JIT_EMIT_X86) || defined(JIT_EMIT_ARM32)
#define JIT_EMIT
#endif

/* Functions that code calls have the convention of the system. A test can ask for the Windows one elsewhere. */
#if defined(JIT_TEST_WIN64_ABI) && !defined(_WIN32)
#define JIT_CALL __attribute__((ms_abi))
#elif defined(_MSC_VER) && defined(_M_IX86)
#define JIT_CALL __cdecl
#else
#define JIT_CALL
#endif

/* Jumps with a condition reach no further than this on ARM of 64 bits: the code of a block that rarely runs has to be so near */
#define JIT_WINDOW (1024 * 1024)

typedef struct emit
{
   UINT8 *p;                                 /* where code goes now */
   UINT8 *other;                             /* the place of the other kind, which runs rarely or often */
} emit_t;

typedef UINT32 (JIT_CALL *emit_function_t)(void *cpu, UINT32 a, UINT32 b);

/* Registers: three that are scratch and that a call changes, and three that stay */
enum { T0 = 0, T1, T2, K0, K1, K2 };

enum { M_U8 = 0, M_U16, M_S16, M_32 };
enum { O_ADD = 0, O_SUB, O_AND, O_OR, O_XOR };
enum { K_SHL = 0, K_SHR, K_SAR };
/* Conditions after an addition, subtraction, comparison or AND. C_CARRY is for the first, and C_BELOW for the others. */
enum { C_ALWAYS = 0, C_EQ, C_NE, C_LT, C_GE, C_LE, C_GT, C_CARRY, C_BELOW, C_NOT_BELOW, C_OVERFLOW };

/* Flags are only changed by the operations, and where it is said */
void emit_ld(emit_t *e, int size, int d, int ofs);
void emit_st(emit_t *e, int size, int ofs, int reg);
void emit_st_imm(emit_t *e, int size, int ofs, UINT32 imm);
void emit_ld_pointer(emit_t *e, int d, int ofs);
void emit_or_to(emit_t *e, int size, int ofs, int reg);              /* [ofs] |= reg. Flags change. */
void emit_add16_to(emit_t *e, int ofs, int reg);                     /* These, too */
void emit_sub16_to(emit_t *e, int ofs, int reg);
void emit_add16_imm_to(emit_t *e, int ofs, int imm);
void emit_change16(emit_t *e, int ofs, UINT32 clear, UINT32 set);    /* bits. Flags change. */
void emit_test16(emit_t *e, int ofs, UINT32 bits);                   /* for C_EQ if none is set */
/* [base + 2 * index], for a word of a pointer in @base */
void emit_load(emit_t *e, int size, int d, int base, unsigned index);
void emit_store16(emit_t *e, int reg, int base, unsigned index);
void emit_index(emit_t *e, int base, int reg);                       /* base += reg * 2, a pointer */
void emit_mov(emit_t *e, int d, int a);
void emit_mov_imm(emit_t *e, int d, UINT32 imm);
void emit_pointer(emit_t *e, int d, const void *to);
void emit_extend(emit_t *e, int size, int d, int a);                 /* @a: T0 to T2 */
/* d = a op b. @d is not @b, but it can be @a. O_OR and O_XOR have no flags. */
void emit_op(emit_t *e, int op, int d, int a, int b);
void emit_op_imm(emit_t *e, int op, int d, int a, UINT32 imm);
void emit_shift(emit_t *e, int kind, int d, int a, unsigned n);      /* by 0 to 31. No flags. */
void emit_mul(emit_t *e, int d, int a);                              /* d *= a. No flags. */
void emit_cmp(emit_t *e, int a, int b);
void emit_cmp_imm(emit_t *e, int a, UINT32 imm);
void emit_set(emit_t *e, int condition, int d);                      /* @d, of T0 to T2, is 1 or 0 */
/* d = the one at the offset of pointers that has @d as its number, and a jump if that is NULL */
UINT8 *emit_find_page(emit_t *e, int d, int ofs);
UINT8 *emit_jump_null(emit_t *e, int pointer);
UINT8 *emit_jump(emit_t *e, int condition);
void emit_jump_pointer(emit_t *e, int pointer);                      /* to where that is */
void emit_patch(UINT8 *at, const UINT8 *to);
/* K2 is compared with a number that emit_set_limit() puts there later, up to 4095, and it jumps if it is less */
UINT8 *emit_check_limit(emit_t *e, UINT8 **limit);
void emit_set_limit(UINT8 *at, int limit);
/* The function with the CPU, T0 or @a, and T2 or @b: -1 is for the register. What it returns is in T0. */
void emit_call(emit_t *e, emit_function_t function, INT64 a, INT64 b);

/* The way in, for emit_enter(), and the one out */
void emit_begin(emit_t *e);
void emit_end(emit_t *e);
/* Both where they run */
void emit_enter(const UINT8 *begin, void *cpu, const UINT8 *code);

/* What Windows has to know of the buffer, 128 bytes at its start: every place from @begin on has the stack as the way in leaves it */
#define JIT_UNWIND_SIZE 128
void emit_add_unwind(UINT8 *code, size_t size, const UINT8 *begin);
void emit_remove_unwind(UINT8 *code);

/* To the code that rarely runs, and back from it */
#define EMIT_SWAP(e) \
   do \
   { \
      UINT8 *to  = (e)->other; \
      (e)->other = (e)->p; \
      (e)->p     = to; \
   } while (0)

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_JITEMIT_H */
