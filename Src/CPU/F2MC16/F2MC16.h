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
 * F2MC16.h
 *
 * Fujitsu F2MC-16L: 16 bits, with 24 bits of address in banks of 64 KB.
 *
 * Its registers for general use are in RAM, in one of 32 banks of 16 bytes from 0180 on: RW0 to RW3 and then RW4 to
 * RW7, whose bytes are R0 to R7. Two of the RWs are an RL.
 *
 * Some instructions are missing: a CPU that gets to one stops, with an error in the log. The cycles, and what a prefix
 * does, are those of the manual of the F2MC-16LX, for memory without wait states. Taking an interrupt has none.
 *
 * Based on original work by R. Belmont in MAME. Portions Copyright (c) R. Belmont, used under the BSD 3-Clause
 * License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_F2MC16_H
#define INCLUDED_F2MC16_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The RAM of the chip that it is in */
#define F2MC16_RAM_START 0x100
#define F2MC16_RAM_SIZE  0x400

typedef struct f2mc16_bus
{
   void *object;                         /* what the handlers are called with */
   UINT8 *ram;                           /* F2MC16_RAM_SIZE */
   const UINT8 *rom;                     /* from rom_start to the end of the addresses */
   UINT32 rom_start;
   /* The rest */
   UINT8 (*read)(void *object, UINT32 addr);
   void (*write)(void *object, UINT32 addr, UINT8 data);
   /* An interrupt is taken. The number of its vector, or 0 if all there is to do for it is done already. */
   UINT8 (*acknowledge)(void *object);
} f2mc16_bus_t;

typedef struct f2mc16
{
   /* What a state has comes first */
   UINT32 a;                             /* AH and AL */
   UINT16 pc, usp, ssp;
   UINT16 ps;                            /* the level, the bank of registers and the flags */
   UINT8 pcb, dtb, usb, ssb, adb;        /* the banks */
   UINT8 dpr;
   UINT8 prefix;                         /* a bank for the next instruction, */
   UINT8 has_prefix;                     /* if there is one */
   UINT8 irq_level;
   UINT8 is_stopped;
   UINT8 holds_irqs;                     /* the next instruction comes before an interrupt */
   UINT8 unused;

   const f2mc16_bus_t *bus;
   int cycles;                           /* of the instruction */
   bool modifies;                        /* it reads to write to the same address, which some registers see */
} f2mc16_t;

/* @bus has to stay */
void f2mc16_init(f2mc16_t *cpu, const f2mc16_bus_t *bus);
void f2mc16_reset(f2mc16_t *cpu);

/* An instruction. Returns its cycles, one at least. */
int f2mc16_step(f2mc16_t *cpu);

/* The lowest of the levels that are asked for, 7 for none */
#define f2mc16_set_irq_level(cpu, level) ((cpu)->irq_level = (UINT8)(level))

/* As the CPU does */
UINT8 f2mc16_read(const f2mc16_t *cpu, UINT32 addr);
void f2mc16_write(const f2mc16_t *cpu, UINT32 addr, UINT8 data);

/* @name: the block's */
void f2mc16_save_state(const f2mc16_t *cpu, blockfile_t *file, const char *name);
void f2mc16_load_state(f2mc16_t *cpu, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_F2MC16_H */
