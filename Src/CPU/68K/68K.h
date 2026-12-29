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
 * 68K.h
 *
 * 68K CPU interface: the Musashi core with a bus. There is one active context,
 * which everything here works on; several CPUs take turns with it.
 */

#ifndef INCLUDED_68K_H
#define INCLUDED_68K_H

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "Types.h"
#include "Musashi/m68k.h"
#include "Musashi/m68kctx.h"

#ifdef __cplusplus
extern "C" {
#endif

/* IRQ callback special return values */
#define M68K_IRQ_AUTOVECTOR	M68K_INT_ACK_AUTOVECTOR	/* signals an autovectored interrupt */
#define M68K_IRQ_SPURIOUS	M68K_INT_ACK_SPURIOUS	/* signals a spurious interrupt */

/* Acknowledges an interrupt: its vector or one of the above. Without a callback
 * interrupts are autovectored and clear the line. */
typedef int (*m68k_irq_ack_t)(int irq);

typedef struct SM68KCtx
{
	m68ki_cpu_core	musashiCtx;
	const bus_t		*bus;
	m68k_irq_ack_t	irq_ack;
} M68KCtx;

/* Makes the active context a new CPU, to be stored with M68KGetContext */
void M68KInit(const bus_t *bus, m68k_irq_ack_t irq_ack);
/* One of m68k.h's, after that. Without it it is a 68000. */
void M68KSetCPUType(unsigned type);
void M68KReset(void);

/* Runs for at least @cycles. Returns how many it were. */
int M68KRun(int cycles);
/* From within M68KRun: this is the last instruction of it */
void M68KEndTimeslice(void);
void M68KSetIRQ(int level);

/* Store and activate a context */
void M68KGetContext(M68KCtx *ctx);
void M68KSetContext(const M68KCtx *ctx);

/* @name: the block's */
void M68KSaveState(blockfile_t *file, const char *name);
void M68KLoadState(blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_68K_H */
