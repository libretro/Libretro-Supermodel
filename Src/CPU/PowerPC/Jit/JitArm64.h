#ifndef INCLUDED_JITARM64_H
#define INCLUDED_JITARM64_H

/* PowerPC to ARM64 recompiler */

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
/* The block at pc, compiled if it has not been yet; NULL if it cannot be */
jit_block_fn jit_get_block(UINT32 pc);

/* What the recompiler and its blocks use of the interpreter (ppc.c) */
void   ppc_dispatch_opcode(UINT32 opcode);
UINT32 ppc_read_opcode_at(UINT32 pc);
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

#endif	/* INCLUDED_JITARM64_H */
