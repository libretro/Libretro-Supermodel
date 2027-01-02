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
 * H83002.h
 *
 * Hitachi's H8/3002: an H8/300H with 512 bytes of RAM, an interrupt controller, 5 timers of 16 bits, 2 serial
 * ports, an A/D converter and ports. The DMA controller, the watchdog and the refresh controller only keep what
 * is written to them.
 *
 * Based on original work by Olivier Galibert in MAME. Portions Copyright (c) Olivier Galibert, used under the
 * BSD 3-Clause License.
 */

#ifndef INCLUDED_H83002_H
#define INCLUDED_H83002_H

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "H8.h"
#include "H8Periph.h"

#ifdef __cplusplus
extern "C" {
#endif

#define H83002_PORTS 7

typedef struct h83002
{
   /* What a state has comes first, and the CPU's last of that */
   h8_sci_t sci[2];
   h8_timer16_t timer[5];
   h8_adc_t adc;
   h8_port_t port[H83002_PORTS];                         /* 4, 6, 7, 8, 9, A and B */
   UINT16 driven[H83002_PORTS];
   UINT8 iscr, ier, isr, isr_read, icra, icrb;
   UINT8 irq_pins;                                       /* those that are low */
   UINT8 syscr;
   UINT8 tstr, tsnc, tmdr, tfcr, toer, tocr;
   UINT8 other[0x100];                                   /* registers that only keep it */
   UINT8 ram[0x200];
   h8_t cpu;

   const bus_t *bus;
   const h8_pins_t *pins;
   bool (*steady)(void *object, UINT32 addr);
   int serial_bit[2];
   int elapsed;                                          /* of this run, up to the CPU's last one, */
   int wanted;                                           /* and of all of it */
   int synced;                                           /* of the CPU's run: how far the timers and so on are */
} h83002_t;

/* @bus: what is outside of the chip, asked for 8 bits and for 16 at even addresses. It has to stay, as have
 * @pins and @rom, which is read without it. @serial_bit: the states of a bit where the clock comes from
 * outside, 0 without one. */
void h83002_init(h83002_t *chip, const bus_t *bus, const h8_pins_t *pins, const UINT8 *rom, UINT32 rom_size,
      int serial_bit0, int serial_bit1);
/* @steady: whether nothing but the chip itself changes what is read from the bus at an address while it runs, and
 * reading does nothing, nor does writing what is there. The pins have to be so, too. Then loops that wait for something there, in
 * its own RAM or from one of its parts are skipped, with the same result. */
void h83002_skip_idle(h83002_t *chip, bool (*steady)(void *object, UINT32 addr));
void h83002_reset(h83002_t *chip);

/* Returns the states used: some more than asked for */
int h83002_run(h83002_t *chip, int states);

/* Within a handler: the states of this run up to the instruction */
#define h83002_elapsed(chip) ((chip)->elapsed + (chip)->cpu.before)

void h83002_set_irq(h83002_t *chip, unsigned line, bool low);           /* IRQ0 to IRQ5 */
void h83002_trigger_adc(h83002_t *chip);
void h83002_serial_in(h83002_t *chip, unsigned channel, UINT8 data);

/* @name: the block's */
void h83002_save_state(const h83002_t *chip, blockfile_t *file, const char *name);
void h83002_load_state(h83002_t *chip, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_H83002_H */
