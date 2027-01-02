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
 * H83334.h
 *
 * Hitachi's H8/3334: an H8/300 with 1 KB of RAM, two timers of 8 bits and one of 16 that only counts, 2 serial
 * ports, an A/D converter and ports 1 to 9. The watchdog and IRQ0 to IRQ7 only keep what is written to them.
 *
 * Based on original work by Olivier Galibert in MAME. Portions Copyright (c) Olivier Galibert, used under the
 * BSD 3-Clause License.
 */

#ifndef INCLUDED_H83334_H
#define INCLUDED_H83334_H

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "H8.h"
#include "H8Periph.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct h83334
{
   /* What a state has comes first, and the CPU's last of that */
   h8_sci_t sci[2];
   h8_timer8_t timer[2];
   h8_adc_t adc;
   h8_port_t port[9];                                    /* 1 to 9 */
   UINT32 frt_prescale;                                  /* the timer of 16 bits */
   UINT16 driven[9];
   UINT16 frc, ocr[2];
   UINT8 frt_latch, frt_tcsr, frt_tcsr_read, frt_tcr, frt_tocr;
   UINT8 stcr, syscr, iscr, ier;
   UINT8 reserved[3];
   UINT8 other[0x80];                                    /* registers that only keep it */
   UINT8 ram[0x400];
   h8_t cpu;

   const bus_t *bus;
   const h8_pins_t *pins;
   bool (*steady)(void *object, UINT32 addr);
   int left;                                             /* of this run, at the start of the CPU's last one, */
   int synced;                                           /* and how far the timers and so on are in that */
} h83334_t;

/* @bus: what is outside of the chip, asked for 8 bits. It has to stay, as have @pins and @rom, which is read
 * without it. */
void h83334_init(h83334_t *chip, const bus_t *bus, const h8_pins_t *pins, const UINT8 *rom, UINT32 rom_size);
/* As h83002_skip_idle() */
void h83334_skip_idle(h83334_t *chip, bool (*steady)(void *object, UINT32 addr));
void h83334_reset(h83334_t *chip);

/* Returns the states used: some more than asked for */
int h83334_run(h83334_t *chip, int states);

void h83334_serial_in(h83334_t *chip, unsigned channel, UINT8 data);

/* @name: the block's */
void h83334_save_state(const h83334_t *chip, blockfile_t *file, const char *name);
void h83334_load_state(h83334_t *chip, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_H83334_H */
