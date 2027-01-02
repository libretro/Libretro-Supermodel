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
 * H8.h
 *
 * The CPU of Hitachi's H8/300H, as in the H8/3002, and with 16-bit addresses that of the H8/300, as in the
 * H8/3334: its instructions are a part of the others', with the same codes. What else is on the chips is their
 * owners' (H83002.h, H83334.h).
 *
 * A word of an instruction takes 2 states, as does an access to data, and there are those that multiplying and
 * dividing take.
 *
 * Based on original work by Olivier Galibert in MAME. Portions Copyright (c) Olivier Galibert, used under the
 * BSD 3-Clause License.
 */

#ifndef INCLUDED_H8_H
#define INCLUDED_H8_H

#include <boolean.h>

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define H8_FLAG_C  0x01
#define H8_FLAG_V  0x02
#define H8_FLAG_Z  0x04
#define H8_FLAG_N  0x08
#define H8_FLAG_H  0x20
#define H8_FLAG_UI 0x40
#define H8_FLAG_I  0x80

typedef struct h8_bus
{
   void *object;                /* what the handlers are called with */
   UINT8 (*read8)(void *object, UINT32 addr);
   UINT16 (*read16)(void *object, UINT32 addr);          /* even addresses */
   void (*write8)(void *object, UINT32 addr, UINT8 data);
   void (*write16)(void *object, UINT32 addr, UINT16 data);
   /* The vector of the interrupt to take now, or -1. It is taken then. */
   int (*take_irq)(void *object, UINT8 ccr);
} h8_bus_t;

/* The state at the last branch back. A loop that waits for something that only comes from outside is found by
 * what a pass does: if the registers are as they were a pass before, and nothing was done that can make the next one
 * another, all of them are the same until there is an interrupt or the end of the run, and only counted. A pass can write
 * to memory, if that is the same as what the one before has written: then it was there already. */
typedef struct h8_idle
{
   UINT64 written;              /* in this pass, as one number, */
   UINT64 written_before;       /* and in the last one */
   UINT32 er[8];
   UINT32 pc;
   UINT32 time;
   UINT8 ccr;
   bool known;                  /* there is one, */
   bool spoiled;                /* but something was done since that can make the next pass another */
} h8_idle_t;

typedef struct h8
{
   /* What a state has comes first */
   UINT32 er[8];
   UINT32 pc;
   UINT8 ccr;
   UINT8 sleeping;
   UINT8 exception_mask;        /* the flags that an exception sets */
   UINT8 reserved;

   h8_bus_t bus;
   const UINT8 *rom;            /* from address 0, in the order of its bytes */
   UINT32 rom_size;
   UINT32 mask;                 /* of addresses */
   int states;                  /* of this run, */
   int before;                  /* without those of the instruction that is on */
   int wanted;                  /* Handlers can change it. */
   UINT32 time;                 /* states up to this run */
   bool wide;                   /* 24-bit addresses */
   bool check_irq;
   bool skips;                  /* loops that wait. Then the handlers have to set idle.spoiled where a read could
                                 * give something else the next time, and for a write but to memory, for which there is
                                 * h8_wrote(). Or they let the run end where it does. */
   h8_idle_t idle;
} h8_t;

/* @rom stays where it is. It can be NULL. */
void h8_init(h8_t *cpu, const h8_bus_t *bus, const UINT8 *rom, UINT32 rom_size, bool wide);
void h8_reset(h8_t *cpu);

/* Returns the states used: some more than asked for */
int h8_run(h8_t *cpu, int states);

/* To be called when something else could have changed what is read */
#define h8_forget_idle(cpu) ((cpu)->idle.known = false)

#define h8_wrote(cpu, addr, data) \
   ((cpu)->idle.written = ((cpu)->idle.written ^ ((UINT64)(addr) << 16 | (data)) ^ ((UINT64)1 << 48)) * ((UINT64)0x9E3779B9 << 32 | 0x7F4A7C15))

/* The bus is to be asked for an interrupt */
#define h8_check_irq(cpu) ((cpu)->check_irq = true)

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_H8_H */
