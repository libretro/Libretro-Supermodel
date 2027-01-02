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
 * H8Periph.c
 *
 * See H8Periph.h.
 *
 * Based on original work by Olivier Galibert in MAME. Portions Copyright (c) Olivier Galibert, used under the
 * BSD 3-Clause License.
 */

#include <string.h>

#include "H8Periph.h"

/******************************************************************************
 The Serial Port

 A bit takes 32 states times 4^CKS and BRR + 1, or 8 with a clock. A byte is sent once TDRE is
 written as 0 after it was read as 1: it goes on to the shift register, and TDRE is set again.
 With a clock and no transmitter bytes are received one after the other, until there is an error.
******************************************************************************/

enum { SMR_CA = 0x80, SMR_CHR = 0x40, SMR_PE = 0x20, SMR_STOP = 0x08, SMR_MP = 0x04 };
enum { SCR_TIE = 0x80, SCR_RIE = 0x40, SCR_TE = 0x20, SCR_RE = 0x10, SCR_TEIE = 0x04, SCR_CKE1 = 0x02 };
enum { SSR_TDRE = 0x80, SSR_RDRF = 0x40, SSR_ORER = 0x20, SSR_FER = 0x10, SSR_PER = 0x08, SSR_TEND = 0x04, SSR_MPB = 0x02, SSR_MPBT = 0x01 };
#define SSR_ERRORS (SSR_ORER | SSR_FER | SSR_PER)

void h8_sci_reset(h8_sci_t *s)
{
   memset(s, 0, sizeof(*s));
   s->brr = 0xFF;
   s->tdr = 0xFF;
   s->ssr = SSR_TDRE | SSR_TEND;
}

/* What a byte takes */
static INT32 sci_byte(const h8_sci_t *s, int bit)
{
   const INT32 clock = (1 << (2 * (s->smr & 3))) * (s->brr + 1);
   int bits;

   if (s->smr & SMR_CA)
      return clock * 8 * 8;
   bits = 1 + (s->smr & SMR_CHR ? 7 : 8) + (s->smr & SMR_PE ? 1 : 0) + (s->smr & SMR_MP ? 1 : 0) + (s->smr & SMR_STOP ? 2 : 1);
   return bits * ((s->scr & SCR_CKE1) && bit ? bit : clock * 32);
}

static void sci_receive_clocked(h8_sci_t *s, int bit)
{
   if (!s->rx_busy && (s->smr & SMR_CA) && (s->scr & SCR_RE) && !(s->scr & SCR_TE) && !(s->ssr & SSR_ERRORS))
   {
      s->rx_busy = true;
      s->rx_left = sci_byte(s, bit);
   }
}

static void sci_transmit(h8_sci_t *s, int bit)
{
   s->ssr    |= SSR_TDRE;
   s->tsr     = s->tdr;
   s->tx_busy = true;
   s->tx_left += sci_byte(s, bit);
   if (s->tx_left < 1)
      s->tx_left = sci_byte(s, bit);
   /* the receiver has the clock of the transmitter */
   if ((s->smr & SMR_CA) && (s->scr & SCR_RE) && !(s->ssr & SSR_ERRORS))
      s->rx_busy = false;
}

static void sci_received(h8_sci_t *s, UINT8 data)
{
   if (s->ssr & SSR_RDRF)
      s->ssr |= SSR_ORER;
   else
   {
      s->ssr |= SSR_RDRF;
      s->rdr  = data;
   }
}

UINT8 h8_sci_read(h8_sci_t *s, unsigned reg)
{
   switch (reg)
   {
      case 0:  return s->smr;
      case 1:  return s->brr;
      case 2:  return s->scr;
      case 3:  return s->tdr;
      case 4:  s->ssr_read = s->ssr; return s->ssr;
      default: return s->rdr;
   }
}

void h8_sci_write(h8_sci_t *s, unsigned reg, UINT8 data, int bit)
{
   UINT8 changed;

   switch (reg)
   {
      case 0:
         s->smr = data;
         sci_receive_clocked(s, bit);
         break;
      case 1:
         s->brr = data;
         break;
      case 2:
         changed = s->scr ^ data;
         s->scr  = data;
         if (changed & ~data & SCR_RE)
            s->rx_busy = false;
         if (changed & (SCR_RE | SCR_TE))
            sci_receive_clocked(s, bit);
         break;
      case 3:
         s->tdr = data;
         break;
      case 4:
         if ((s->scr & SCR_TE) && (s->ssr & s->ssr_read & SSR_TDRE) && !(data & SSR_TDRE))
            s->ssr &= (UINT8)~(SSR_TDRE | SSR_TEND);
         s->ssr       = (UINT8)((s->ssr & (~s->ssr_read | data | SSR_TDRE | SSR_TEND | SSR_MPB) & ~SSR_MPBT) | (data & SSR_MPBT));
         s->ssr_read &= s->ssr;
         if (!s->tx_busy && !(s->ssr & SSR_TDRE))
            sci_transmit(s, bit);
         sci_receive_clocked(s, bit);
         break;
   }
}

void h8_sci_receive(h8_sci_t *s, UINT8 data)
{
   if ((s->scr & SCR_RE) && !(s->smr & SMR_CA))
      sci_received(s, data);
}

void h8_sci_advance(h8_sci_t *s, unsigned channel, const h8_pins_t *pins, int states, int bit)
{
   if (s->tx_busy)
   {
      s->tx_left -= states;
      while (s->tx_busy && s->tx_left <= 0)
      {
         if (s->smr & SMR_CA)
         {
            const UINT8 in = pins->serial_clocked(pins->object, channel, s->tsr);
            if (s->scr & SCR_RE)
               sci_received(s, in);
         }
         else
            pins->serial_out(pins->object, channel, s->tsr);
         if (!(s->ssr & SSR_TDRE) && (s->scr & SCR_TE))
            sci_transmit(s, bit);
         else
         {
            s->tx_busy = false;
            s->tx_left = 0;
            s->ssr    |= SSR_TEND;
         }
      }
   }
   if (s->rx_busy)
   {
      s->rx_left -= states;
      if (s->rx_left <= 0)
      {
         s->rx_busy = false;
         sci_received(s, pins->serial_clocked(pins->object, channel, -1));
         sci_receive_clocked(s, bit);
      }
   }
}

int h8_sci_next(const h8_sci_t *s)
{
   int next = H8_NEVER;

   if (s->tx_busy)
      next  = MAX(s->tx_left, 1);
   if (s->rx_busy && s->rx_left < next)
      next  = MAX(s->rx_left, 1);
   return next;
}

unsigned h8_sci_requests(const h8_sci_t *s)
{
   unsigned requests = 0;

   if (s->scr & SCR_RIE)
      requests |= (s->ssr & SSR_ERRORS ? 1 : 0) | (s->ssr & SSR_RDRF ? 2 : 0);
   if ((s->scr & SCR_TIE) && (s->ssr & SSR_TDRE))
      requests |= 4;
   if ((s->scr & SCR_TEIE) && (s->ssr & SSR_TEND))
      requests |= 8;
   return requests;
}

/******************************************************************************
 16-bit Timers

 A flag is set when TCNT comes to its register, and cleared by writing 0 after it was read as 1.
 Where that clears TCNT too, it does so with the count after. External clocks are not counted.
******************************************************************************/

void h8_timer16_reset(h8_timer16_t *t)
{
   memset(t, 0, sizeof(*t));
   memset(t->gr, 0xFF, sizeof(t->gr));
   t->tcr  = 0x80;
   t->tior = 0x88;
   t->tier = 0xF8;
   t->tsr  = 0xF8;
}

UINT8 h8_timer16_read8(h8_timer16_t *t, unsigned reg)
{
   switch (reg & 3)
   {
      case 0:  return t->tcr;
      case 1:  return t->tior;
      case 2:  return t->tier;
      default: t->tsr_read = t->tsr; return t->tsr;
   }
}

void h8_timer16_write8(h8_timer16_t *t, unsigned reg, UINT8 data)
{
   switch (reg & 3)
   {
      case 0:
         t->tcr  = data | 0x80;
         break;
      case 1:
         t->tior = data | 0x88;
         break;
      case 2:
         t->tier = data | 0xF8;
         break;
      default:
         t->tsr      &= (UINT8)(data | ~t->tsr_read | 0xF8);
         t->tsr_read &= t->tsr;
         break;
   }
}

void h8_timer16_advance(h8_timer16_t *t, int states)
{
   const int clear  = (t->tcr >> 5) & 3;                 /* by GRA, by GRB */
   const UINT32 top = clear == 1 ? t->gr[0] : clear == 2 ? t->gr[1] : 0xFFFF;
   UINT32 ticks;

   if (t->tcr & 4)
      return;
   t->prescale += (UINT32)states;
   ticks        = t->prescale >> (t->tcr & 3);
   t->prescale &= (1u << (t->tcr & 3)) - 1;

   while (ticks)
   {
      /* up to the next thing that happens */
      const UINT32 now = t->tcnt;
      UINT32 distance  = now <= top ? top - now + 1 : 0x10000 - now;
      if (t->gr[0] > now && t->gr[0] - now < distance)
         distance = t->gr[0] - now;
      if (t->gr[1] > now && t->gr[1] - now < distance)
         distance = t->gr[1] - now;
      if (ticks < distance)
      {
         t->tcnt = (UINT16)(now + ticks);
         return;
      }
      ticks  -= distance;
      t->tcnt = (UINT16)(now + distance);
      if (now + distance - 1 == top && (clear == 1 || clear == 2))
         t->tcnt = 0;
      else if (!t->tcnt)
         t->tsr |= 4;
      if (t->tcnt == t->gr[0])
         t->tsr |= 1;
      if (t->tcnt == t->gr[1])
         t->tsr |= 2;
   }
}

int h8_timer16_next(const h8_timer16_t *t, unsigned flags)
{
   const unsigned wanted = flags & ~(unsigned)t->tsr & 7u;            /* one that is set already is nothing new */
   const int clear       = (t->tcr >> 5) & 3;
   const UINT32 top      = clear == 1 ? t->gr[0] : clear == 2 ? t->gr[1] : 0xFFFF;
   const UINT32 now      = t->tcnt;
   UINT32 distance;

   if (!wanted || (t->tcr & 4))
      return H8_NEVER;
   /* It starts again at the top at the latest, and what is there is looked at then */
   distance    = now <= top ? top - now + 1 : 0x10000 - now;
   if ((wanted & 1) && t->gr[0] > now && t->gr[0] - now < distance)
      distance = t->gr[0] - now;
   if ((wanted & 2) && t->gr[1] > now && t->gr[1] - now < distance)
      distance = t->gr[1] - now;
   return (int)((distance << (t->tcr & 3)) - t->prescale);
}

/******************************************************************************
 8-bit Timers
******************************************************************************/

void h8_timer8_reset(h8_timer8_t *t)
{
   memset(t, 0, sizeof(*t));
   t->tcsr    = 0x10;
   t->tcor[0] = 0xFF;
   t->tcor[1] = 0xFF;
}

UINT8 h8_timer8_read(h8_timer8_t *t, unsigned reg)
{
   switch (reg)
   {
      case 0:  return t->tcr;
      case 1:  t->tcsr_read = t->tcsr & 0xE0; return t->tcsr;
      case 2:  return t->tcor[0];
      case 3:  return t->tcor[1];
      default: return t->tcnt;
   }
}

void h8_timer8_write(h8_timer8_t *t, unsigned reg, UINT8 data)
{
   switch (reg)
   {
      case 0:
         t->tcr = data;
         break;
      case 1:                   /* flags are cleared as those of the others are */
         t->tcsr      = (UINT8)((t->tcsr & 0xE0 & (data | ~t->tcsr_read)) | 0x10 | (data & 0x0F));
         t->tcsr_read = 0;
         break;
      case 2:
         t->tcor[0] = data;
         break;
      case 3:
         t->tcor[1] = data;
         break;
      default:
         t->tcnt = data;
         break;
   }
}

void h8_timer8_advance(h8_timer8_t *t, const UINT16 dividers[6], int states)
{
   const int clock = t->tcr & 7;
   const int clear = (t->tcr >> 3) & 3;                  /* by TCORA, by TCORB */
   UINT32 divider;

   if (clock < 1 || clock > 3)                           /* stopped, or not one of the chip's */
      return;
   divider      = dividers[(clock - 1) * 2 + t->extra];
   t->prescale += (UINT32)states;
   for (; t->prescale >= divider; t->prescale -= divider)
   {
      if (t->tcnt == t->tcor[0])
      {
         t->tcsr |= 0x40;
         if (clear == 1)
         {
            t->tcnt = 0;
            continue;
         }
      }
      if (t->tcnt == t->tcor[1])
      {
         t->tcsr |= 0x80;
         if (clear == 2)
         {
            t->tcnt = 0;
            continue;
         }
      }
      if (!++t->tcnt)
         t->tcsr |= 0x20;
   }
}

int h8_timer8_next(const h8_timer8_t *t, const UINT16 dividers[6], unsigned flags)
{
   const int clock       = t->tcr & 7;
   const unsigned wanted = flags & ~(unsigned)t->tcsr & 0xE0u;
   UINT32 ticks          = 0x100u - t->tcnt;

   if (!wanted || clock < 1 || clock > 3)
      return H8_NEVER;
   ticks = MIN(ticks, (UINT32)(UINT8)(t->tcor[0] - t->tcnt) + 1);
   ticks = MIN(ticks, (UINT32)(UINT8)(t->tcor[1] - t->tcnt) + 1);
   return (int)(ticks * dividers[(clock - 1) * 2 + t->extra] - t->prescale);
}

unsigned h8_timer8_requests(const h8_timer8_t *t)
{
   const unsigned both = t->tcr & t->tcsr;
   return ((both >> 6) & 3) | ((both >> 3) & 4);
}

/******************************************************************************
 The A/D Converter

 A channel takes 134 or 266 states. It does one of them, or all up to one of a group of 4, again
 and again.
******************************************************************************/

void h8_adc_reset(h8_adc_t *a)
{
   memset(a, 0, sizeof(*a));
   a->adcr = 0x7F;
}

static void adc_start(h8_adc_t *a)
{
   a->busy    = true;
   a->channel = a->adcsr & (a->adcsr & 0x10 ? 4 : 7);
   a->left    = a->adcsr & 8 ? 134 : 266;
}

UINT8 h8_adc_read(h8_adc_t *a, unsigned reg)
{
   if (reg < 8)
   {
      const UINT16 value = (UINT16)(a->addr[reg >> 1] << 6);
      return (UINT8)(reg & 1 ? value : value >> 8);
   }
   if (reg == 8)
   {
      a->adcsr_read = a->adcsr;
      return a->adcsr;
   }
   return a->adcr;
}

void h8_adc_write(h8_adc_t *a, unsigned reg, UINT8 data)
{
   if (reg == 8)
   {
      a->adcsr       = (UINT8)((data & 0x7F) | (a->adcsr & 0x80 & (data | ~a->adcsr_read)));
      a->adcsr_read &= a->adcsr;
      if (!(a->adcsr & 0x20))
         a->busy = false;
      else if (!a->busy)
         adc_start(a);
   }
   else if (reg == 9)
      a->adcr = data | 0x7F;
}

void h8_adc_trigger(h8_adc_t *a)
{
   if (!(a->adcr & 0x80) || a->busy)
      return;
   a->adcsr |= 0x20;
   adc_start(a);
}

void h8_adc_advance(h8_adc_t *a, const h8_pins_t *pins, int states)
{
   if (!a->busy)
      return;
   a->left -= states;
   while (a->left <= 0)
   {
      a->addr[a->channel & 3] = pins->read_analog(pins->object, a->channel) & 0x3FF;
      if (!(a->adcsr & 0x10))
      {
         a->adcsr = (UINT8)((a->adcsr | 0x80) & ~0x20);
         a->busy  = false;
         return;
      }
      if (a->channel == (a->adcsr & 7))
      {
         a->adcsr  |= 0x80;
         a->channel = a->adcsr & 4;
      }
      else
         a->channel = (a->channel + 1) & 7;
      a->left += a->adcsr & 8 ? 134 : 266;
   }
}

/******************************************************************************
 Ports
******************************************************************************/

UINT8 h8_port_read(const h8_port_t *port, const h8_pins_t *pins, unsigned number)
{
   UINT8 value = port->mask | (port->dr & port->ddr);

   if ((port->ddr | port->mask) != 0xFF)
      value |= (UINT8)(pins->read_port(pins->object, number) & ~port->ddr);
   return value;
}

void h8_port_drive(const h8_port_t *port, const h8_pins_t *pins, unsigned number, UINT16 *last)
{
   const UINT8 data = (UINT8)((port->dr | ~port->ddr) & ~port->mask);
   const UINT8 ddr  = (UINT8)(port->ddr & ~port->mask);
   const UINT16 out = (UINT16)((ddr << 8) | data);

   if (out == *last)
      return;
   *last = out;
   pins->write_port(pins->object, number, data);
}
