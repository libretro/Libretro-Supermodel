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
 * UART.h
 *
 * Intel 8251. A pair of them is the serial link to the sound board of the Sega Model 2.
 *
 * How it works is from MAME's i8251. Portions Copyright (c) smf and Robbbert,
 * used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * What goes over the link are characters, not bits: one that is sent is handed over
 * with its start bit, and one that is received has been there as long as it takes.
 *
 * Not emulated: synchronous modes, parity and framing errors, and breaks.
 */

#ifndef INCLUDED_UART_H
#define INCLUDED_UART_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UART_LINE_SIZE 256            /* characters that are on their way here, a power of 2 */

/* All that changes */
typedef struct uart_state
{
   UINT32 clock;                      /* of the bit being sent */
   UINT32 clocks_per_bit;
   UINT32 bits_to_send;               /* of the character, 0 if there is none */
   UINT32 arrival;                    /* clocks until the character is there, 0 if there is none */
   UINT32 line_busy;                  /* clocks until the next can begin */
   UINT32 line_first, line_count;
   UINT8 line[UART_LINE_SIZE];
   UINT8 status;
   UINT8 command;
   UINT8 data_bits;
   UINT8 frame_bits;                  /* with start, parity and stop bits */
   UINT8 sample_bits;                 /* what is received of them but for the start bit */
   UINT8 next;                        /* what is written to the control register */
   UINT8 received;
   UINT8 to_send;                     /* the next one */
   UINT8 sending;
   UINT8 arriving;
   UINT8 late_enable;                 /* sending was enabled as the last one was written */
   UINT8 started;                     /* the character has its first bit to be sent */
   UINT8 unused;
} uart_state_t;

typedef struct uart
{
   uart_state_t state;
   void *object;                      /* what the handlers are called with */
   void (*transmit)(void *object, UINT8 data);
   /* Whether it is ready to send or has received something may have changed */
   void (*ready)(void *object);
} uart_t;

void uart_init(uart_t *uart, void *object, void (*transmit)(void *object, UINT8 data), void (*ready)(void *object));
void uart_reset(uart_t *uart);

/* @reg: 0 for data, 1 for status and control */
UINT8 uart_read(uart_t *uart, unsigned reg);
void uart_write(uart_t *uart, unsigned reg, UINT8 data);

bool uart_can_send(const uart_t *uart);
bool uart_has_received(const uart_t *uart);

/* A character begins to arrive once those before it have */
void uart_receive(uart_t *uart, UINT8 data);

void uart_run(uart_t *uart, unsigned clocks);

void uart_save_state(const uart_t *uart, blockfile_t *file, const char *name);
void uart_load_state(uart_t *uart, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_UART_H */
