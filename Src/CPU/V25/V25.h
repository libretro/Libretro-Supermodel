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
 * V25.h
 *
 * NEC V25, a microcontroller: a V20, which is much like an 80186, with eight banks of registers in RAM of its own,
 * timers, and interrupts that have priorities. One that is "secure" has opcodes that a table in it stands for.
 *
 * Based on original work by Bryan McPhail and Alex W. Jackson in MAME. Portions Copyright (c) Bryan McPhail and Alex W.
 * Jackson, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * Not emulated: its serial ports, macro services, and DMA that a device asks for.
 */

#ifndef INCLUDED_V25_H
#define INCLUDED_V25_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define V25_TIMERS 4

/* Lines that ask for an interrupt */
enum v25_line
{
   V25_INT = 0, V25_NMI, V25_INTP0, V25_INTP1, V25_INTP2
};

typedef struct v25_timer
{
   INT64 left;                           /* clocks, if it is on */
   INT64 period;                         /* 0 if it does that once */
   INT64 passed;                         /* since it was set */
   UINT32 source;                        /* of the interrupt */
   UINT32 on;
} v25_timer_t;

typedef struct v25
{
   /* What a state has comes first */
   v25_timer_t timers[V25_TIMERS];
   INT32 sign;                           /* flags: below 0, */
   UINT32 aux, overflow, carry;          /* not 0, */
   UINT32 not_zero;                      /* 0, and */
   UINT32 parity;                        /* the lowest 8 bits of it */
   UINT32 pending, enabled;              /* interrupts, a bit for each source */
   UINT32 macro, switches;               /* these are not taken, and these get another bank */
   UINT32 registers_at;                  /* where its own RAM and registers are */
   UINT32 prefix_base;
   INT32 queue;                          /* bytes that were read ahead */
   INT32 clocks_left;                    /* less than a cycle, of the last run */
   UINT16 ip;
   UINT16 repeat_ip;                     /* past a string instruction that is not done, */
   UINT16 repeat;                        /* and which one: the opcode, if it has a prefix, and 2 bits of the repetition */
   UINT16 count0, modulo0, count1, modulo1;
   UINT16 wait_control;
   UINT8 repeats;
   UINT8 bank;                           /* in the RAM, in bytes */
   UINT8 f0, f1, trap, interrupts, down, native;   /* flags of 0 or 1 */
   UINT8 ibrk;
   UINT8 native_mode;                    /* what interrupts set that to */
   UINT8 priority[5];                    /* of timers, DMA, INTP and the serial ports */
   UINT8 requested, in_service;          /* the last interrupt's vector, and the priorities that are on their way */
   UINT8 line[5];
   UINT8 edges;
   UINT8 blocked;                        /* no interrupt before that many instructions */
   UINT8 halted;
   UINT8 control0, control1;             /* of the timers */
   UINT8 dma_control[2], dma_mode[2];
   UINT8 dma, last_dma;                  /* the channel that is on, 2 for none */
   UINT8 ram_enabled, time_base, divider;
   UINT8 refresh;
   UINT8 flushed;                        /* what was read ahead is no use */
   UINT8 prefixed;
   UINT8 serial[2][8];
   UINT8 services[8];
   UINT8 unused[7];
   UINT8 ram[0x100];

   const bus_t *bus;
   const UINT8 *pages[16];               /* of 64 KB, that are read from here and not from the bus. NULL if not. */
   const UINT8 *table;                   /* NULL if it is not secure */
   INT32 cycles;                         /* left of this run */
   INT32 spent;                          /* by this instruction */
   UINT32 ea;
   UINT16 offset;                        /* of that in its segment */
   UINT8 parity_of[256];
} v25_t;

/* @bus has to stay, as does the @table of 256 opcodes: its handlers of 8 bits are called, with addresses of 20 */
void v25_init(v25_t *cpu, const bus_t *bus, const UINT8 *table);
void v25_reset(v25_t *cpu);

/* Runs for so many of its clocks */
void v25_run(v25_t *cpu, int clocks);
void v25_set_line(v25_t *cpu, enum v25_line line, bool on);
UINT32 v25_get_pc(const v25_t *cpu);

/* @name: the block's */
void v25_save_state(const v25_t *cpu, blockfile_t *file, const char *name);
void v25_load_state(v25_t *cpu, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_V25_H */
