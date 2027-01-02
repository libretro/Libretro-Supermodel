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
 * R4650Jit32.h
 *
 * The R4650's recompiler for hosts of 32 bits: R4650Jit32.c has what the instructions do, in terms of a few
 * operations that R4650JitX86_32.c and R4650JitArm32.c have for their processors.
 *
 * The registers of the host have the lower halves of the CPU's. The upper ones are in memory. Most are only the sign of the
 * lower half, and where a block knows that it does not look at them.
 */

#ifndef INCLUDED_R4650JIT32_H
#define INCLUDED_R4650JIT32_H

#include "R4650JitBlocks.h"

#ifdef R4650_JIT_32

/* The registers that are scratch, the one with what was left of the time where the block began, and those
 * with registers of the CPU, which functions leave alone. */
#ifdef R4650_JIT_X86_32
enum { T0 = 0, T1 = 1, T2 = 2, LEFT = 5 };         /* eax, ecx, edx, ebp */
#else
enum { T0 = 0, T1 = 1, T2 = 2, LEFT = 5 };         /* r0, r1, r2, r5 */
#endif
extern const UINT8 r4650_hosts[NUM_HOSTS];

/* Whether floating point can be the same as the interpreter's, and the processor has it */
#if defined(R4650_JIT_ARM32) || defined(__SSE2_MATH__) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define HAVE_JIT_FPU
#endif

#define OFS(field)   ((int)offsetof(r4650_t, field))

/* Operations, and conditions after them. Those after a subtraction are right after one of two halves, too. */
enum { O_ADD = 0, O_ADC, O_SUB, O_SBC, O_AND, O_OR, O_XOR };
enum { K_SHL = 0, K_SHR, K_SAR };
enum { C_ALWAYS = 0, C_EQ, C_NE, C_LT, C_GE, C_LE, C_GT, C_BELOW, C_NOT_BELOW, C_OVERFLOW };
enum { M_8 = 0, M_8S, M_16, M_16S, M_32 };

/* All but those of arithmetic leave the flags alone: loads, stores, moves and extensions */
void e_ld(cc_t *cc, int d, int ofs);                     /* of the CPU */
void e_st(cc_t *cc, int ofs, int reg);
void e_st_imm(cc_t *cc, int ofs, UINT32 imm);
void e_st8_imm(cc_t *cc, int ofs, UINT32 imm);
void e_xor_from(cc_t *cc, int d, int ofs);               /* d ^= [ofs] */
void e_or_to(cc_t *cc, int ofs, int reg);                /* [ofs] |= reg */
void e_load(cc_t *cc, int kind, int d, int base, int distance);
void e_store(cc_t *cc, int kind, int reg, int base, int distance);          /* @reg: T0 to T2 */
void e_mov(cc_t *cc, int d, int a);
void e_mov_imm(cc_t *cc, int d, UINT32 imm);
void e_extend(cc_t *cc, int kind, int d, int a);         /* @a: T0 to T2 */
/* d = a op b. @d is not @b, but it can be @a. */
void e_op(cc_t *cc, int op, int d, int a, int b);
void e_op_imm(cc_t *cc, int op, int d, int a, UINT32 imm);
void e_shift(cc_t *cc, int kind, int d, int a, unsigned n);                 /* by 1 to 31 */
void e_shift_by(cc_t *cc, int kind, int d, int a, int b);                   /* @d: T0. T1 is lost. */
void e_cmp(cc_t *cc, int a, int b);
void e_cmp_imm(cc_t *cc, int a, UINT32 imm);
void e_set(cc_t *cc, int condition, int d);              /* @d, of T0 to T2, is 1 or 0 */
void e_mul(cc_t *cc, bool is_signed);                    /* T2 and T0 = T0 * T1 */
UINT8 *e_jump(cc_t *cc, int condition);
void e_jump_to(cc_t *cc, int reg);
/* The function with the CPU, @reg or if that is -1 @imm, and @imm2. What it returns is in T0. */
void e_call(cc_t *cc, int fn, int reg, UINT32 imm, UINT32 imm2);
/* T1 = the page of the address in T0, which is without the mask, and the flags are of whether it is 0 */
void e_find_page(cc_t *cc, bool writes);
/* The flags are of whether its line has anything of a block. T2 is lost. */
void e_find_line(cc_t *cc);

#ifdef HAVE_JIT_FPU
/* Numbers 0 and 1 of the FPU */
enum { F_ADD = 0, F_SUB, F_MUL, F_DIV, F_SQRT };
void e_fld(cc_t *cc, bool is_double, int n, int ofs);
void e_fst(cc_t *cc, bool is_double, int ofs);           /* of 0 */
void e_fop(cc_t *cc, bool is_double, int op);            /* 0 = 0 op 1, or the root of 0 */
void e_fconvert(cc_t *cc, bool to_double);               /* 0, from the other kind */
void e_ffrom(cc_t *cc, bool to_double, int ofs);         /* 0 = the integer of 32 bits */
/* T0 = 0 as an integer, to the nearest or towards 0. @sites: where it jumps if it may not fit, or NULL. */
void e_fto(cc_t *cc, bool is_double, bool truncates, UINT8 *sites[2]);
/* T0 = whether 0 and 1, which it loads, are as the lowest 3 bits of a C.cond say */
void e_fcompare(cc_t *cc, bool is_double, unsigned condition, int ofs_a, int ofs_b);
#endif

/* The functions for R4650Jit32.c's r4650_host_begin(): what e_call() calls, in this order */
enum { X_STEP = 0, X_STEP_IN_BLOCK, X_LOOPED, X_COMPUTE, X_FLUSH, X_LOAD, X_STORE, X_WRITTEN, X_COUNT };
#if defined(_MSC_VER) && defined(R4650_JIT_X86_32)
#define JIT_ABI __cdecl
#else
#define JIT_ABI
#endif
typedef UINT32 (JIT_ABI *jit_function_t)(r4650_t *c, UINT32 a, UINT32 b);
extern const jit_function_t r4650_jit_functions[X_COUNT];

#endif  /* R4650_JIT_32 */

#endif  /* INCLUDED_R4650JIT32_H */
