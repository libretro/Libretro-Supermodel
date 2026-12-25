#ifndef INCLUDED_JIT_H
#define INCLUDED_JIT_H

/* The PowerPC recompilers: for 64-bit and 32-bit ARM, and for x86 with 64 and 32 bits */

#include <boolean.h>

#include "../ppc_regs.h"

typedef void (*jit_block_fn)(PPC_REGS *);

/* Whether there is a recompiler; allocates the code buffer the first time */
bool jit_init(void);
/* Gives the code buffer back */
void jit_shutdown(void);
/* Forgets all blocks (on reset) */
void jit_flush(void);
/* Forgets the blocks if addr is in a page that has any. For every write to memory. */
void jit_smc_write(UINT32 addr);
#ifdef PPC_JIT_ARM64
/* The block at pc, compiled if it has not been yet; NULL if it cannot be */
jit_block_fn jit_get_block(UINT32 pc);
#else
/* Runs blocks from npc on for as long as whole blocks fit in what is left of
 * the time slice, instruction for instruction as the interpreter would. Comes
 * back when the slice is over or the interpreter has to do the next
 * instruction; false if there was no block to run at all. */
bool jit_run(PPC_REGS *ppc);
#endif

/* What the recompiler and its blocks use of the interpreter (ppc.c) */
PPC_REGS *ppc_get_state(void);
void   ppc_dispatch_opcode(UINT32 opcode);
UINT32 ppc_read_opcode_at(UINT32 pc);
bool   ppc_fetch_continues(UINT32 pc);  /* whether the instruction after the one at pc is in the same region of memory */
void   jit_sync_fetch(UINT32 pc);
UINT32 jit_read8(UINT32 addr);
UINT32 jit_read16(UINT32 addr);
UINT32 jit_read32(UINT32 addr);
UINT64 jit_read64(UINT32 addr);
UINT32 jit_read_tbl(void);
UINT32 jit_read_tbu(void);
void   jit_write8(UINT32 addr, UINT32 data);
void   jit_write16(UINT32 addr, UINT32 data);
void   jit_write32(UINT32 addr, UINT32 data);
void   jit_write64(UINT32 addr, UINT64 data);
double jit_fres(double x);
double jit_frsqrte(double x);
double jit_frsp(double x);
void   jit_set_fprf(UINT32 rD);

#endif	/* INCLUDED_JIT_H */
