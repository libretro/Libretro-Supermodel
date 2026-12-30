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
 * UART.c
 *
 * Intel 8251: see UART.h.
 */

#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "OSD/Logger.h"
#include "UART.h"

/* Status */
#define TX_READY       0x01
#define RX_READY       0x02
#define TX_EMPTY       0x04
#define ERRORS         0x38
#define OVERRUN        0x10
#define DATA_SET_READY 0x80           /* nothing is connected to it */

/* Commands */
#define SEND_ENABLE    0x01
#define RECEIVE_ENABLE 0x04
#define CLEAR_ERRORS   0x10
#define INTERNAL_RESET 0x40

enum { NEXT_COMMAND = 0, NEXT_MODE };

bool uart_can_send(const uart_t *uart)
{
   return (uart->state.command & SEND_ENABLE) && (uart->state.status & TX_READY);
}

bool uart_has_received(const uart_t *uart)
{
   return (uart->state.command & RECEIVE_ENABLE) && (uart->state.status & RX_READY);
}

static void start_sending(uart_state_t *s)
{
   s->bits_to_send = s->frame_bits;
   s->sending      = s->to_send;
   s->started      = false;
   s->status       = (UINT8)((s->status & ~TX_EMPTY) | TX_READY);
}

static INLINE bool character_waits(const uart_state_t *s)
{
   return !(s->status & TX_READY);
}

static void write_command(uart_t *uart, UINT8 data)
{
   uart_state_t *s = &uart->state;

   s->command      = data;
   if (data & CLEAR_ERRORS)
      s->status   &= ~ERRORS;
   if (data & INTERNAL_RESET)
      s->next      = NEXT_MODE;
   if ((data & SEND_ENABLE) && !s->bits_to_send && character_waits(s))
      start_sending(s);
   uart->ready(uart->object);
}

static void write_mode(uart_state_t *s, UINT8 data)
{
   static const UINT8 factors[4]   = { 1, 1, 16, 64 };
   static const UINT8 stop_bits[4] = { 0, 1, 2, 2 };
   const UINT8 parity              = (UINT8)((data >> 4) & 1);

   if (!(data & 3))
      DebugLog("Model 2: the UART has no synchronous modes\n");
   s->data_bits      = (UINT8)(((data >> 2) & 3) + 5);
   s->frame_bits     = (UINT8)(1 + s->data_bits + parity + stop_bits[data >> 6]);
   s->sample_bits    = (UINT8)(s->data_bits + parity + (data >> 6 ? 1 : 0));
   s->clocks_per_bit = factors[data & 3];
   s->next           = NEXT_COMMAND;
   s->clock          = 0;
   s->arrival        = 0;
}

UINT8 uart_read(uart_t *uart, unsigned reg)
{
   uart_state_t *s = &uart->state;

   if (reg)
      return s->status;
   s->status      &= ~RX_READY;
   uart->ready(uart->object);
   return s->received;
}

void uart_write(uart_t *uart, unsigned reg, UINT8 data)
{
   uart_state_t *s = &uart->state;

   if (reg)
   {
      if (s->next == NEXT_MODE)
         write_mode(s, data);
      else
         write_command(uart, data);
      return;
   }
   s->to_send      = data;
   s->status      &= ~TX_READY;
   s->late_enable  = s->command & SEND_ENABLE;
   if (s->late_enable && !s->bits_to_send)
      start_sending(s);
   uart->ready(uart->object);
}

void uart_receive(uart_t *uart, UINT8 data)
{
   uart_state_t *s = &uart->state;

   if (s->line_count < UART_LINE_SIZE)
      s->line[(s->line_first + s->line_count++) & (UART_LINE_SIZE - 1)] = data;
}

static void run_receiver(uart_t *uart)
{
   uart_state_t *s = &uart->state;

   if (s->line_busy)
      s->line_busy--;
   if (s->arrival && !--s->arrival && (s->command & RECEIVE_ENABLE))
   {
      s->received   = (UINT8)(s->arriving & ((1 << s->data_bits) - 1));
      if (s->status & RX_READY)
         s->status |= OVERRUN;
      s->status    |= RX_READY;
      uart->ready(uart->object);
   }
   if (s->arrival || s->line_busy || !s->line_count)
      return;

   s->arriving   = s->line[s->line_first];
   s->line_first = (s->line_first + 1) & (UART_LINE_SIZE - 1);
   s->line_count--;
   s->line_busy  = s->frame_bits * s->clocks_per_bit;
   /* It is sampled in the middle of bits */
   if ((s->command & RECEIVE_ENABLE) && s->sample_bits)
      s->arrival = 3 * s->clocks_per_bit / 2 + (s->sample_bits - 1u) * s->clocks_per_bit;
}

static void run_transmitter(uart_t *uart)
{
   uart_state_t *s = &uart->state;

   if (++s->clock != s->clocks_per_bit)
      return;
   s->clock        = 0;
   if (!s->bits_to_send)
   {
      if (character_waits(s) && ((s->command & SEND_ENABLE) || s->late_enable))
         start_sending(s);
      else
         s->status |= TX_EMPTY;
      uart->ready(uart->object);
   }
   if (s->bits_to_send)
   {
      if (!s->started)
      {
         s->started = true;
         uart->transmit(uart->object, s->sending);
      }
      s->bits_to_send--;
   }
}

/* Up to @most clocks in which nothing happens but that they are counted. At the end of a bit while nothing is sent
 * uart->ready() is called, which is the same once for several of them. */
static unsigned skip_quiet(uart_t *uart, unsigned most)
{
   uart_state_t *s   = &uart->state;
   const UINT32 busy = MAX(s->line_busy, s->arrival);
   UINT32 clocks     = most;

   /* What is received next */
   if (s->line_count)
      clocks         = MIN(clocks, busy ? busy - 1 : 0);
   if (s->arrival)
      clocks         = MIN(clocks, s->arrival - 1);
   if (     s->bits_to_send || character_waits(s) || !(s->status & TX_EMPTY)
         || !s->clocks_per_bit || s->clock >= s->clocks_per_bit)
      clocks         = MIN(clocks, s->clocks_per_bit - s->clock - 1);
   if (!clocks)
      return 0;

   s->line_busy     -= MIN(clocks, s->line_busy);
   if (s->arrival)
      s->arrival    -= clocks;
   s->clock         += clocks;
   if (s->clocks_per_bit && s->clock >= s->clocks_per_bit)
   {
      s->clock      %= s->clocks_per_bit;
      uart->ready(uart->object);
   }
   return clocks;
}

void uart_run(uart_t *uart, unsigned clocks)
{
   for (;;)
   {
      clocks -= skip_quiet(uart, clocks);
      if (!clocks--)
         return;
      run_receiver(uart);
      run_transmitter(uart);
   }
}

void uart_reset(uart_t *uart)
{
   uart_state_t *s   = &uart->state;

   memset(s, 0, sizeof(*s));
   s->status         = DATA_SET_READY | TX_EMPTY | TX_READY;
   s->next           = NEXT_MODE;
   s->clocks_per_bit = 1;
   uart->ready(uart->object);
}

void uart_init(uart_t *uart, void *object, void (*transmit)(void *object, UINT8 data), void (*ready)(void *object))
{
   memset(uart, 0, sizeof(*uart));
   uart->object   = object;
   uart->transmit = transmit;
   uart->ready    = ready;
}

void uart_save_state(const uart_t *uart, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, &uart->state, sizeof(uart->state));
}

void uart_load_state(uart_t *uart, blockfile_t *file, const char *name)
{
   uart_state_t *s = &uart->state;

   if (!blockfile_find_block(file, name))
   {
      ErrorLog("Unable to load UART state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, s, sizeof(*s));
   s->line_first  &= UART_LINE_SIZE - 1;
   if (s->line_count > UART_LINE_SIZE)
      s->line_count = UART_LINE_SIZE;
}
