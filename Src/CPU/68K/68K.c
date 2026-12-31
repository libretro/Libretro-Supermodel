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
 * 68K.c
 *
 * 68K CPU interface: a wrapper for the Musashi 68K core.
 *
 * To-Do List
 * ----------
 * - Registers may not completely describe the 68K state. Musashi also has
 *   additional CPU state information in the context that its MAME interface
 *   accesses (interrupts pending, halted status, etc.)
 */

#include <string.h>

#include "68K.h"
#include "68KLoops.h"
#include "m68kcpu.h"
#include "OSD/Logger.h"

static m68k_irq_ack_t	s_irq_ack = NULL;

/* After the rest of the context: it is a part of it */
static void set_bus(const bus_t *bus)
{
	m68ki_cpu.bus = bus;
	m68ki_cpu.rom = NULL;
	m68ki_cpu.rom_start = 0;
	m68ki_cpu.rom_ends = 0;
	if (bus && bus->rom_size >= 4)
	{
		m68ki_cpu.rom = bus->rom;
		m68ki_cpu.rom_start = bus->rom_start;
		m68ki_cpu.rom_ends = bus->rom_size - 3;
	}
}

/* What a save state holds after three members of the context, in order. Some of
 * these are 68010 or 68020 registers, but changing the layout would mean
 * changing the save state version. */
static const m68k_register_t m68k_state_registers[] =
{
	M68K_REG_D0, M68K_REG_D1, M68K_REG_D2, M68K_REG_D3,
	M68K_REG_D4, M68K_REG_D5, M68K_REG_D6, M68K_REG_D7,
	M68K_REG_A0, M68K_REG_A1, M68K_REG_A2, M68K_REG_A3,
	M68K_REG_A4, M68K_REG_A5, M68K_REG_A6, M68K_REG_A7,
	M68K_REG_PC, M68K_REG_SR, M68K_REG_SP, M68K_REG_USP,
	M68K_REG_ISP, M68K_REG_MSP, M68K_REG_SFC, M68K_REG_DFC,
	M68K_REG_VBR, M68K_REG_CACR, M68K_REG_CAAR, M68K_REG_PREF_ADDR,
	M68K_REG_PREF_DATA, M68K_REG_PPC, M68K_REG_IR
};

#define STATE_REGISTERS (sizeof(m68k_state_registers) / sizeof(m68k_state_registers[0]))

void M68KSaveState(blockfile_t *file, const char *name)
{
	m68ki_cpu_core	ctx;
	UINT32			data[3 + STATE_REGISTERS];
	unsigned		i;

	m68k_get_context(&ctx);
	data[0] = ctx.int_level;
	data[1] = ctx.int_cycles;
	data[2] = ctx.stopped;
	for (i = 0; i < STATE_REGISTERS; i++)
		data[3 + i] = m68k_get_reg(NULL, m68k_state_registers[i]);

	blockfile_new_block(file, name, "Src/CPU/68K/68K.cpp");
	blockfile_write(file, data, sizeof(data));
}

void M68KLoadState(blockfile_t *file, const char *name)
{
	m68ki_cpu_core	ctx;
	UINT32			data[3 + STATE_REGISTERS];
	unsigned		i;

	if (!blockfile_find_block(file, name) || !blockfile_read(file, data, sizeof(data)))
	{
		ErrorLog("Unable to load 68K state. Save state file is corrupt.");
		return;
	}

	/* These must be set first, to ensure another contexts' IRQs aren't active when PC is changed */
	m68k_get_context(&ctx);
	ctx.int_level = data[0] & 0x700;
	ctx.int_cycles = data[1] & 0xFF;
	ctx.stopped = data[2];
	m68k_set_context(&ctx);
	for (i = 0; i < STATE_REGISTERS; i++)
		m68k_set_reg(m68k_state_registers[i], data[3 + i]);
}

void M68KSetIRQ(int level)
{
	m68k_set_irq(level);
}

int M68KRun(int cycles)
{
	return m68k_execute(cycles);
}

void M68KEndTimeslice(void)
{
	m68k_end_timeslice();
}

void M68KSetCPUType(unsigned type)
{
	m68k_set_cpu_type(type);
}

void M68KReset(void)
{
	m68k_pulse_reset();
	DebugLog("68K reset\n");
}

void M68KGetContext(M68KCtx *ctx)
{
	ctx->irq_ack = s_irq_ack;
	ctx->bus = m68ki_cpu.bus;
	m68k_get_context(&ctx->musashiCtx);
}

void M68KSetContext(const M68KCtx *ctx)
{
	s_irq_ack = ctx->irq_ack;
	m68k_set_context((void *)&ctx->musashiCtx);
	set_bus(ctx->bus);
}

void M68KInit(const bus_t *bus, m68k_irq_ack_t irq_ack)
{
	m68ki_cpu_core	ctx;

	/* a reset leaves some of the context as it is */
	memset(&ctx, 0, sizeof(ctx));
	m68k_set_context(&ctx);
	m68k_init();
	m68k_forget_loops();
	m68k_set_cpu_type(M68K_CPU_TYPE_68000);
	m68k_set_int_ack_callback(M68KIRQCallback);
	set_bus(bus);
	s_irq_ack = irq_ack;
	DebugLog("Initialized 68K\n");
}

/* What Musashi/m68kconf.h has the core call */

int M68KIRQCallback(int irq)
{
	if (s_irq_ack)
		return s_irq_ack(irq);
	m68k_set_irq(0);	/* clear line */
	return M68K_IRQ_AUTOVECTOR;
}
