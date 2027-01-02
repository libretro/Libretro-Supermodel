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
 * H8Periph.h
 *
 * What the H8 chips have beside the CPU: serial ports (SCI), the 16-bit timers of the H8/300H, the 8-bit ones of
 * the H8/300, the A/D converter and ports. Time is counted in states. Requests of interrupts are levels.
 *
 * A serial port takes and gives whole bytes, when their last bit has gone.
 *
 * Based on original work by Olivier Galibert in MAME. Portions Copyright (c) Olivier Galibert, used under the
 * BSD 3-Clause License.
 */

#ifndef INCLUDED_H8PERIPH_H
#define INCLUDED_H8PERIPH_H

#include <boolean.h>
#include <retro_miscellaneous.h>

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The states up to where something happens that the CPU can see without looking at a register: an interrupt, or what goes
 * out of the chip. Registers are up to date if h8_*_advance() is called before they are read or written. */
#define H8_NEVER 0x7FFFFFFF

/* What the pins are connected to */
typedef struct h8_pins
{
   void *object;                /* what the handlers are called with */
   UINT8 (*read_port)(void *object, unsigned port);
   void (*write_port)(void *object, unsigned port, UINT8 data);
   UINT16 (*read_analog)(void *object, unsigned channel);        /* 10 bits */
   void (*serial_out)(void *object, unsigned channel, UINT8 data);
   /* With a clock: 8 bits go out, -1 without a transmitter, while 8 come in */
   UINT8 (*serial_clocked)(void *object, unsigned channel, int data);
} h8_pins_t;

typedef struct h8_sci
{
   INT32 tx_left, rx_left;      /* states */
   UINT8 smr, brr, scr, tdr, ssr, rdr;
   UINT8 ssr_read;              /* the flags that have been seen */
   UINT8 tsr;
   UINT8 tx_busy, rx_busy;
   UINT8 reserved[2];
} h8_sci_t;

typedef struct h8_timer16
{
   UINT32 prescale;
   UINT16 tcnt;
   UINT16 gr[4];                /* GRA, GRB, BRA, BRB */
   UINT8 tcr, tior, tier, tsr;
   UINT8 tsr_read;
   UINT8 reserved;
} h8_timer16_t;

typedef struct h8_timer8
{
   UINT32 prescale;
   UINT8 tcr, tcsr, tcor[2], tcnt;
   UINT8 tcsr_read;
   UINT8 extra;                 /* another bit that chooses the clock */
   UINT8 reserved;
} h8_timer8_t;

typedef struct h8_adc
{
   INT32 left;
   UINT16 addr[4];
   UINT8 adcsr, adcr;
   UINT8 adcsr_read;
   UINT8 busy;
   UINT8 channel;
   UINT8 reserved[3];
} h8_adc_t;

typedef struct h8_port
{
   UINT8 ddr, dr;
   UINT8 mask;                  /* bits that there are none of. They read 1. */
   UINT8 reserved;
} h8_port_t;

/* @bit: the states that a bit takes with the clock at SCK, 0 if there is none */
void h8_sci_reset(h8_sci_t *sci);
UINT8 h8_sci_read(h8_sci_t *sci, unsigned reg);          /* SMR, BRR, SCR, TDR, SSR, RDR */
void h8_sci_write(h8_sci_t *sci, unsigned reg, UINT8 data, int bit);
void h8_sci_advance(h8_sci_t *sci, unsigned channel, const h8_pins_t *pins, int states, int bit);
int h8_sci_next(const h8_sci_t *sci);
void h8_sci_receive(h8_sci_t *sci, UINT8 data);
unsigned h8_sci_requests(const h8_sci_t *sci);           /* ERI, RXI, TXI and TEI, from bit 0 up */

void h8_timer16_reset(h8_timer16_t *t);
UINT8 h8_timer16_read8(h8_timer16_t *t, unsigned reg);   /* TCR, TIOR, TIER, TSR */
void h8_timer16_write8(h8_timer16_t *t, unsigned reg, UINT8 data);
/* 16 bits: TCNT, GRA, GRB, BRA, BRB */
#define h8_timer16_word(t, reg) ((reg) ? &(t)->gr[((reg) - 1) & 3] : &(t)->tcnt)
void h8_timer16_advance(h8_timer16_t *t, int states);
/* @flags: those of TSR that matter */
int h8_timer16_next(const h8_timer16_t *t, unsigned flags);
#define h8_timer16_requests(t) ((unsigned)((t)->tier & (t)->tsr & 7))    /* IMIA, IMIB and OVI */

void h8_timer8_reset(h8_timer8_t *t);
UINT8 h8_timer8_read(h8_timer8_t *t, unsigned reg);      /* TCR, TCSR, TCORA, TCORB, TCNT */
void h8_timer8_write(h8_timer8_t *t, unsigned reg, UINT8 data);
/* @dividers: for each of the 3 clocks, and the extra bit */
void h8_timer8_advance(h8_timer8_t *t, const UINT16 dividers[6], int states);
int h8_timer8_next(const h8_timer8_t *t, const UINT16 dividers[6], unsigned flags);
unsigned h8_timer8_requests(const h8_timer8_t *t);       /* CMIA, CMIB and OVI */

void h8_adc_reset(h8_adc_t *adc);
UINT8 h8_adc_read(h8_adc_t *adc, unsigned reg);          /* the results from 0, ADCSR 8, ADCR 9 */
void h8_adc_write(h8_adc_t *adc, unsigned reg, UINT8 data);
void h8_adc_trigger(h8_adc_t *adc);                      /* the pin ADTRG */
void h8_adc_advance(h8_adc_t *adc, const h8_pins_t *pins, int states);
#define h8_adc_next(adc) ((adc)->busy ? MAX((int)(adc)->left, 1) : H8_NEVER)
#define h8_adc_requests(adc) (((adc)->adcsr & 0xC0) == 0xC0)

UINT8 h8_port_read(const h8_port_t *port, const h8_pins_t *pins, unsigned number);
/* What comes out of it. @last: what did, to hear only of changes */
void h8_port_drive(const h8_port_t *port, const h8_pins_t *pins, unsigned number, UINT16 *last);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_H8PERIPH_H */
