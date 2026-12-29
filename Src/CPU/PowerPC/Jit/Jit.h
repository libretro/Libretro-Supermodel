#ifndef INCLUDED_JIT_H
#define INCLUDED_JIT_H

/* The PowerPC recompilers: for 64-bit and 32-bit ARM, and for x86 with 64 and 32 bits */

#include <boolean.h>

#include "../ppc_regs.h"

/* Whether there is a recompiler; allocates the code buffer the first time */
bool jit_init(void);
/* Gives the code buffer back */
void jit_shutdown(void);
/* Forgets all blocks (on reset) */
void jit_flush(void);
/* Discards them if there was code in any of it. Others may be written over with no harm. */
void jit_memory_written(UINT32 addr, UINT32 size);
/* Runs blocks from npc on for as long as whole blocks fit in what is left of
 * the time slice, instruction for instruction as the interpreter would. Comes
 * back when the slice is over or the interpreter has to do the next
 * instruction; false if there was no block to run at all. One is only made for npc
 * if a jump has @arrived there. @fits becomes false if the last one was too long for what is
 * left up to the end of the slice or the decrementer running out. */
bool jit_run(PPC_REGS *ppc, bool arrived, bool *fits);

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
void   jit_write8(UINT32 addr, UINT32 data);
void   jit_write16(UINT32 addr, UINT32 data);
void   jit_write32(UINT32 addr, UINT32 data);
void   jit_write64(UINT32 addr, UINT64 data);
void   jit_settle_fprf(void);   /* FPSCR[FPRF] from what a block has left, if it has */
void   jit_dispatch(UINT32 opcode);     /* that and ppc_dispatch_opcode() */

#endif	/* INCLUDED_JIT_H */
