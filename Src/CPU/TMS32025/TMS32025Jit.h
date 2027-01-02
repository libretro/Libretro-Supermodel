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
 * TMS32025Jit.h
 *
 * What the TMS32025's interpreter and its recompiler use of each other.
 */

#ifndef INCLUDED_TMS32025JIT_H
#define INCLUDED_TMS32025JIT_H

#include "CPU/Jit/JitEmit.h"
#include "TMS32025.h"

/* st0 */
#define ARP_REG   0xE000            /* which address register is used */
#define OV_FLAG   0x1000            /* there was an overflow */
#define OVM_FLAG  0x0800            /* overflows saturate */
#define ST0_ONES  0x0400
#define INTM_FLAG 0x0200            /* no interrupts */
#define DP_REG    0x01FF            /* page of direct addresses */

/* st1 */
#define ARB_REG   0xE000            /* what ARP was before */
#define CNF_FLAG  0x1000            /* B0 is program memory */
#define TC_FLAG   0x0800            /* result of tests */
#define SXM_FLAG  0x0400            /* operands have a sign */
#define C_FLAG    0x0200
#define ST1_ONES  0x0180
#define HM_FLAG   0x0040
#define FSM_FLAG  0x0020            /* the serial port waits for frames */
#define XF_FLAG   0x0010
#define FO_FLAG   0x0008
#define TXM_FLAG  0x0004            /* and the chip begins them */
#define PM_REG    0x0003            /* how products are shifted */

#ifdef JIT_EMIT
#define TMS32025_JIT

/* False if there is no memory for it */
bool tms32025_jit_create(tms32025_t *c);
void tms32025_jit_free(tms32025_t *c);
void tms32025_jit_flush(tms32025_t *c);
/* A word of program memory was written */
void tms32025_jit_written(tms32025_t *c, UINT32 addr);
/* and one of data memory in a page of the bus */
void tms32025_jit_data_written(tms32025_t *c, UINT32 addr);
/* As run_until_limit() */
void tms32025_jit_run(tms32025_t *c);

/*
 * Of the interpreter
 */

/* Up to the limit, or where a short loop has come to its end */
void   tms32025_interpret(tms32025_t *c);
/* One instruction, after an interrupt if there is one */
void   tms32025_step(tms32025_t *c);
/* One that only works on registers and data, whose cycles are always the same, and which its own are added for afterwards */
void   tms32025_operate(tms32025_t *c, UINT32 op);
UINT32 tms32025_read(tms32025_t *c, UINT32 addr);
void   tms32025_write(tms32025_t *c, UINT32 addr, UINT32 value);
void   tms32025_push(tms32025_t *c, UINT32 value);
UINT32 tms32025_pop(tms32025_t *c);
/* @count times SUBC with an operand that is shifted already */
void   tms32025_divide(tms32025_t *c, UINT32 value, unsigned count);
#endif

#endif  /* INCLUDED_TMS32025JIT_H */
