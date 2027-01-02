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
 * R4650Jit.h
 *
 * What the R4650's interpreter and its recompiler use of each other.
 */

#ifndef INCLUDED_R4650JIT_H
#define INCLUDED_R4650JIT_H

#include "R4650.h"

/* Which one there is, for the same systems as the PowerPC's: see ppc_regs.h */
#if defined(HAVE_PPC_JIT) && defined(__aarch64__)
#define R4650_JIT_ARM64
#elif !defined(NO_PPC_JIT)
#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__)
#if defined(__x86_64__) || defined(_M_X64)
#define R4650_JIT_X86
#elif defined(__i386__) || defined(_M_IX86)
#define R4650_JIT_X86_32
#endif
#endif
#if defined(__arm__) && defined(__ARM_ARCH) && __ARM_ARCH >= 7 && defined(__VFP_FP__) && defined(__linux__)
#define R4650_JIT_ARM32
#endif
#endif
/* Those of 32 bits have the translation in common: R4650Jit32.h */
#if defined(R4650_JIT_X86_32) || defined(R4650_JIT_ARM32)
#define R4650_JIT_32
#endif
#if defined(R4650_JIT_X86) || defined(R4650_JIT_ARM64) || defined(R4650_JIT_32)
#define R4650_JIT
#endif

/* The loop is left after this instruction, to look at what it goes on with */
#define R4650_LEAVE 0x7FFFFFFF

#ifdef R4650_JIT
/* False if there is no memory that can be run */
bool r4650_jit_create(r4650_t *c);
void r4650_jit_free(r4650_t *c);
/* Forgets all blocks */
void r4650_jit_flush(r4650_t *c);
/* Up to c->stop, as the interpreter does */
void r4650_jit_run(r4650_t *c);
/* @addr: with the mask */
void r4650_jit_written(r4650_t *c, UINT32 addr, UINT32 size);

/*
 * What the recompiler has of the interpreter
 */

/* Status */
#define R4650_SR    12
#define R4650_FR    0x04000000
#define R4650_CU1   0x20000000

void   r4650_interpret(r4650_t *c);
/* An instruction */
void   r4650_step(r4650_t *c);
/* One in a block, that is in no delay slot. False if it does not go on with the next one. */
bool   r4650_step_in_block(r4650_t *c, UINT32 pc);
/* At a taken branch back at @c->this_pc. False if there is no time left for the delay slot. */
bool   r4650_looped(r4650_t *c);
/* One of the FPU's that there is */
void   r4650_compute(r4650_t *c, UINT32 op);
/* What a number that is not 0 and has no exponent is as a result */
UINT32 r4650_flush32(const r4650_t *c, UINT32 v);
UINT64 r4650_flush64(const r4650_t *c, UINT64 v);
/* The instruction @op, with an aligned address that has the mask: what it loads, as its register has it */
UINT64 r4650_load(r4650_t *c, UINT32 addr, UINT32 op);
void   r4650_store(r4650_t *c, UINT32 addr, UINT64 value, UINT32 op);
#endif

#endif  /* INCLUDED_R4650JIT_H */
