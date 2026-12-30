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
 * MB90611A.h
 *
 * The Fujitsu MB90611A: an F2MC-16L with 1 KB of RAM and without a ROM. It has three UARTs, two reload timers, an
 * analog to digital converter, two pulse generators, a timebase timer with a watchdog, and ten ports.
 *
 * What a pulse generator has is how much of the time its output is on. Not here are its interrupts, those of the
 * pins, the input pins of the timers, and synchronous modes and external clocks of the UARTs. The registers for the
 * bus only hold what is written.
 *
 * Based on original work by smf in MAME and on Supermodel's MB90611A. Portions Copyright (c) smf, used under the BSD
 * 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_MB90611A_H
#define INCLUDED_MB90611A_H

#include <boolean.h>

#include "BlockFile.h"
#include "F2MC16.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MB90611A_PORTS  10
#define MB90611A_UARTS  3
#define MB90611A_TIMERS 2
#define MB90611A_PULSES 2

/* What it is connected to */
typedef struct mb90611a_pins
{
   void *object;                         /* what the handlers are called with */
   /* Memory that is not in the chip, but for its program */
   UINT8 (*read)(void *object, UINT32 addr);
   void (*write)(void *object, UINT32 addr, UINT8 data);
   /* Ports 1 to 10. A pin that is an input is written as a 1. */
   UINT8 (*read_port)(void *object, unsigned port);
   void (*write_port)(void *object, unsigned port, UINT8 data);
   void (*serial_out)(void *object, unsigned channel, UINT8 data);   /* a byte has gone */
   UINT16 (*read_analog)(void *object, unsigned channel);            /* 10 bits */
} mb90611a_pins_t;

typedef struct mb90611a_uart
{
   UINT8 mode, control, status, divider;
   UINT8 received;
   UINT8 next, shifted;                  /* the byte to send, and what is on the line */
   UINT8 unused;
   INT32 left;                           /* cycles until that has gone, 0 for none */
} mb90611a_uart_t;

typedef struct mb90611a_timer
{
   UINT16 control, reload, count;
   UINT8 runs;
   UINT8 output;                         /* turned over when it runs out */
   INT32 cycles;                         /* since it last counted */
} mb90611a_timer_t;

/* All of it is the state */
typedef struct mb90611a_state
{
   mb90611a_uart_t uarts[MB90611A_UARTS];
   mb90611a_timer_t timers[MB90611A_TIMERS];
   INT32 analog_left;                    /* cycles until it is converted, 0 for none */
   UINT16 analog_control, analog_data;
   UINT8 analog_channel;

   /* 0 is not used */
   UINT8 port_data[MB90611A_PORTS + 1], port_outputs[MB90611A_PORTS + 1], port_pins[MB90611A_PORTS + 1];

   UINT8 pulse_control[MB90611A_PULSES], pulse_low[MB90611A_PULSES], pulse_high[MB90611A_PULSES];
   UINT8 bus_registers[8];

   UINT8 clock_control, power_control, timebase_control, watchdog_control;
   UINT8 watchdog_on, watchdog_interval, watchdog_count;
   UINT8 sleeps, resets;

   UINT8 irq_control[16], descriptors[16];
   UINT8 irq;                            /* the one that goes first */
   UINT8 delayed_irq, external_irqs;
   UINT32 irqs;                          /* a bit for each that is asked for */

   UINT32 timebase;                      /* cycles of the clock that goes in */
   INT32 owed;                           /* cycles of the CPU, below 0 for those that were too many */
   INT32 part;                           /* of a cycle of the clock that goes in */
} mb90611a_state_t;

typedef struct mb90611a
{
   mb90611a_state_t state;
   UINT8 ram[F2MC16_RAM_SIZE];

   f2mc16_t cpu;
   f2mc16_bus_t bus;
   const mb90611a_pins_t *pins;
} mb90611a_t;

/* @rom: @rom_size bytes at the end of the addresses. It and @pins have to stay. */
void mb90611a_init(mb90611a_t *chip, const mb90611a_pins_t *pins, const UINT8 *rom, UINT32 rom_size);
/* What was written to some of the ports stays */
void mb90611a_reset(mb90611a_t *chip);

/* Cycles of the clock that goes in. What is run too much is taken off the next time. */
void mb90611a_run(mb90611a_t *chip, int cycles);

void mb90611a_serial_in(mb90611a_t *chip, unsigned channel, UINT8 data);

/* How much of the time a pulse generator's output is on, in 64ths */
unsigned mb90611a_get_pulse(const mb90611a_t *chip, unsigned channel);

void mb90611a_save_state(const mb90611a_t *chip, blockfile_t *file);
void mb90611a_load_state(mb90611a_t *chip, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MB90611A_H */
