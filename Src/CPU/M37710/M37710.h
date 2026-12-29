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
 * M37710.h
 *
 * Mitsubishi M37702 and M37710, microcontrollers of the 7700 series. Namco's C74 is an
 * M37702M2 with a program of theirs in the 16 KB of ROM in the chip.
 *
 * Based on original work by R. Belmont and Karl Stenerud in MAME. Portions Copyright
 * (c) R. Belmont and Karl Stenerud, used under the BSD 3-Clause License.
 */

#ifndef INCLUDED_M37710_H
#define INCLUDED_M37710_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define M37710_ROM_SIZE 0x4000      /* at C000 */

enum m37710_model
{
   M37710_M37702M2,                 /* 512 bytes of RAM at 80, and ROM */
   M37710_M37710S4                  /* 2048 bytes of RAM, no ROM, and ports from 4 up */
};

/* Pins */
enum m37710_line
{
   M37710_INT0, M37710_INT1, M37710_INT2,
   /* what timers count, */
   M37710_TA0IN, M37710_TA1IN, M37710_TA2IN, M37710_TA3IN, M37710_TA4IN,
   M37710_TB0IN, M37710_TB1IN, M37710_TB2IN,
   /* and whether they do it up */
   M37710_TA0OUT, M37710_TA1OUT, M37710_TA2OUT, M37710_TA3OUT, M37710_TA4OUT,
   M37710_TB0OUT, M37710_TB1OUT, M37710_TB2OUT
};

typedef struct m37710_ports
{
   void *object;                    /* what the handlers are called with. They can be NULL. */
   UINT8 (*read)(void *object, unsigned port);                 /* 0 to 8 */
   void (*write)(void *object, unsigned port, UINT8 data);
   UINT16 (*read_analog)(void *object, unsigned channel);      /* 0 to 7 */
   void (*send)(void *object, unsigned uart, UINT8 data);      /* 0 or 1, at once */
} m37710_ports_t;

struct m37710;
typedef void (*m37710_opcode_t)(struct m37710 *mcu);

#define M37710_EVENTS 9             /* timers A0 to A4 and B0 to B2, the A/D converter */
#define M37710_IRQS   20            /* that can be masked */

typedef struct m37710
{
   /* What a state has comes first */
   UINT64 total;                    /* cycles, up to the start of this run */
   UINT64 event_time[M37710_EVENTS];
   UINT64 reload[8];                /* cycles that a timer takes */
   UINT32 a, ba;                    /* accumulators, */
   UINT32 b, bb;                    /* and their high bytes while they are of 8 bits */
   UINT32 x, y, xh, yh;             /* the same for index registers */
   UINT32 s;
   UINT32 pc, ppc;                  /* the next instruction and this one */
   UINT32 pg, dt;                   /* banks of program and data */
   UINT32 dpr;                      /* where the direct page starts */
   UINT32 flag_m, flag_x, flag_n, flag_v, flag_d, flag_i, flag_z, flag_c;
   UINT32 ipl;                      /* interrupts up to this level wait */
   UINT32 line_irq;                 /* those that do */
   UINT32 stopped;
   UINT32 ir;                       /* the rest are of an instruction */
   UINT32 im, im2;
   UINT32 source, destination;
   UINT16 ad_result[8];
   UINT16 timer_reg[8];
   UINT8 timer_mode[8];
   UINT8 timer_out[8];
   UINT8 port_regs[11], port_dir[11];
   UINT8 int_control[M37710_IRQS];
   UINT8 uart_mode[2], uart_baud[2], uart_ctrl_reg0[2], uart_ctrl_reg1[2];
   UINT8 ad_control, ad_sweep;
   UINT8 count_start, one_shot_start, up_down_reg;
   UINT8 proc_mode, watchdog_freq;
   UINT8 in_reset;
   UINT8 ram[0x800];

   const bus_t *bus;
   const m37710_ports_t *ports;
   const UINT8 *rom;                /* in the chip, or NULL */
   const m37710_opcode_t *opcodes;  /* for the sizes of the registers, */
   const m37710_opcode_t *opcodes_42;                          /* and after a prefix */
   const m37710_opcode_t *opcodes_89;
   UINT64 next_event;
   UINT64 event_now;                /* the time of the one that is on */
   UINT32 ram_end;
   enum m37710_model model;
   int icount;
   int icount_stop;                 /* what is left of it at the next event */
   int requested;                   /* by m37710_run(), 0 outside of it */
} m37710_t;

/* @rom: M37710_ROM_SIZE bytes in the chip, or NULL. It has to stay, as have @bus and
 * @ports. The bus is asked for 8 bits, and for 16 bits at even addresses. */
void m37710_init(m37710_t *mcu, enum m37710_model model, const bus_t *bus,
      const m37710_ports_t *ports, const UINT8 *rom);
void m37710_reset(m37710_t *mcu);

/* While it is held in reset, time goes by for the chip and nothing else */
void m37710_hold_reset(m37710_t *mcu, bool hold);

/* Returns the cycles used: some more than asked for. A cycle takes two clocks. */
int m37710_run(m37710_t *mcu, int cycles);

/* Cycles since m37710_init(), within m37710_run() too */
UINT64 m37710_time(const m37710_t *mcu);

/* An interrupt is requested, and a timer counts, whenever a pin is set, also if it was.
 * Not from a handler. */
void m37710_set_line(m37710_t *mcu, enum m37710_line line, bool state);

/* @name: the block's */
void m37710_save_state(const m37710_t *mcu, blockfile_t *file, const char *name);
void m37710_load_state(m37710_t *mcu, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_M37710_H */
