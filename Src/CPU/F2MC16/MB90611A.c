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
 * MB90611A.c
 *
 * See MB90611A.h
 */

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "MB90611A.h"

/* The first vector that the controller has an interrupt for, and the numbers of some from there on */
#define FIRST_VECTOR 0x0B

enum
{
   IRQ_TIMER    = 0x1D - FIRST_VECTOR,   /* and the next one */
   IRQ_ANALOG   = 0x1F - FIRST_VECTOR,
   IRQ_TIMEBASE = 0x22 - FIRST_VECTOR,
   IRQ_DELAYED  = 0x2A - FIRST_VECTOR
};

static const UINT8 receive_irqs[MB90611A_UARTS] = { 0x27 - FIRST_VECTOR, 0x25 - FIRST_VECTOR, 0x23 - FIRST_VECTOR };
static const UINT8 send_irqs[MB90611A_UARTS]    = { 0x18 - FIRST_VECTOR, 0x1A - FIRST_VECTOR, 0x21 - FIRST_VECTOR };

/* The pins that the ports have */
static const UINT8 port_masks[MB90611A_PORTS + 1] =
{
   0, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F, 0xFF, 0x7F, 0x7F, 0x3F, 0xFE
};

#define ANALOG_PORT 6                    /* a pin whose output bit is on is an analog input, and reads as 0 */

enum
{
   /* UARTs */
   MODE_OUTPUT       = 0x01,
   CONTROL_PARITY    = 0x80,
   CONTROL_TWO_STOPS = 0x20,
   CONTROL_8_BITS    = 0x10,
   CONTROL_KEEP      = 0x04,             /* 0 clears the errors */
   CONTROL_RECEIVE   = 0x02,
   CONTROL_SEND      = 0x01,
   STATUS_ERRORS     = 0xE0,
   STATUS_OVERRUN    = 0x40,
   STATUS_FULL       = 0x10,             /* it has received a byte */
   STATUS_EMPTY      = 0x08,             /* there is room for one to send */
   STATUS_IRQS       = 0x03,
   STATUS_FULL_IRQ   = 0x02,
   STATUS_EMPTY_IRQ  = 0x01,

   /* Timers */
   TIMER_RELOADS     = 0x10,
   TIMER_IRQ         = 0x08,
   TIMER_RAN_OUT     = 0x04,
   TIMER_ON          = 0x02,
   TIMER_START       = 0x01,

   /* The converter */
   ANALOG_BUSY       = 0x8000,
   ANALOG_DONE       = 0x4000,
   ANALOG_IRQ        = 0x2000,
   ANALOG_PAUSED     = 0x1000,
   ANALOG_BY_TIMER   = 0x0800,
   ANALOG_START      = 0x0200,
   ANALOG_8_BITS     = 0x8000,           /* in the data */
   ANALOG_CYCLES     = 98,

   /* Pulse generators */
   PULSE_ON          = 0x80,
   PULSE_OUTPUT      = 0x20,
   PULSE_RAN_OUT     = 0x08,

   /* The clock, the timebase timer and the watchdog */
   CLOCK_STATUS      = 0x40,             /* 0: the CPU is on the multiplied one */
   CLOCK_SELECT      = 0x04,
   POWER_STOP        = 0x80,
   POWER_SLEEP       = 0x40,
   POWER_KEEP        = 0x10,             /* 0 is a reset */
   TIMEBASE_IRQ      = 0x10,
   TIMEBASE_RAN_OUT  = 0x08,
   TIMEBASE_KEEP     = 0x04,             /* 0 starts it again */
   RESET_BY_POWER    = 0x80,
   RESET_BY_WATCHDOG = 0x20,
   RESET_BY_PROGRAM  = 0x08,
   WATCHDOG_KEEP     = 0x04,             /* 0 starts it, or again */
   WATCHDOG_COUNT    = 4,

   /* Interrupts, and what is in the descriptor of one that moves a byte or a word by itself */
   IRQ_LEVEL         = 0x07,
   IRQ_MOVES         = 0x08,
   IRQ_STATUS        = 0x30,
   IRQ_COUNTED       = 0x10,
   IRQ_ENDED         = 0x30,
   MOVE_KEEPS_IO     = 0x10,
   MOVE_WORDS        = 0x08,
   MOVE_KEEPS_BUFFER = 0x04,
   MOVE_FROM_BUFFER  = 0x02,
   MOVE_CAN_END      = 0x01
};

static const UINT8 timebase_bits[4] = { 12, 14, 16, 19 };

static INLINE UINT8 byte_of(UINT16 word, unsigned high)
{
   return (UINT8)(high ? word >> 8 : word);
}

static INLINE UINT16 with_byte(UINT16 word, unsigned high, UINT8 data)
{
   return (UINT16)(high ? (word & 0x00FF) | data << 8 : (word & 0xFF00) | data);
}

/******************************************************************************
 Interrupts
******************************************************************************/

/* The lowest level goes first, and of those the lowest vector */
static void update_irqs(mb90611a_t *chip)
{
   mb90611a_state_t *s = &chip->state;
   unsigned level      = 7;
   unsigned i;
   UINT32 left;

   for (i = 0, left = s->irqs; left; i++, left >>= 1)
      if ((left & 1) && (s->irq_control[i / 2] & IRQ_LEVEL) < level)
      {
         level         = s->irq_control[i / 2] & IRQ_LEVEL;
         s->irq        = (UINT8)i;
      }
   f2mc16_set_irq_level(&chip->cpu, level);
}

static void set_irq(mb90611a_t *chip, unsigned irq, bool on)
{
   const UINT32 irqs = on ? chip->state.irqs | (UINT32)1 << irq : chip->state.irqs & ~((UINT32)1 << irq);

   if (irqs == chip->state.irqs)
      return;
   chip->state.irqs  = irqs;
   update_irqs(chip);
}

/******************************************************************************
 Ports
******************************************************************************/

static UINT8 read_port(const mb90611a_t *chip, unsigned port)
{
   const mb90611a_state_t *s = &chip->state;
   const UINT8 data          = s->port_data[port];
   const UINT8 inputs        = (UINT8)(~s->port_outputs[port] & (port == ANALOG_PORT ? data : port_masks[port]));

   if (port == ANALOG_PORT)
   {
      if (chip->cpu.modifies)
         return data;
      return inputs ? chip->pins->read_port(chip->pins->object, port) & inputs : 0;
   }
   if (!inputs)
      return data;
   return (UINT8)((chip->pins->read_port(chip->pins->object, port) & inputs) | (data & s->port_outputs[port]));
}

static void update_port(mb90611a_t *chip, unsigned port, bool always)
{
   mb90611a_state_t *s = &chip->state;
   const UINT8 inputs  = port == ANALOG_PORT ? 0 : (UINT8)(~s->port_outputs[port] & port_masks[port]);
   const UINT8 pins    = s->port_data[port] | inputs;

   if (pins == s->port_pins[port] && !always)
      return;
   s->port_pins[port]  = pins;
   chip->pins->write_port(chip->pins->object, port, pins);
}

/******************************************************************************
 Reload timers
******************************************************************************/

static void start_analog(mb90611a_t *chip);

/* 0: it counts a pin */
static int timer_divider(const mb90611a_timer_t *t)
{
   static const UINT8 dividers[4] = { 2, 8, 32, 0 };
   return dividers[t->control >> 10 & 3];
}

static void update_timer(mb90611a_t *chip, unsigned n)
{
   const UINT16 both = TIMER_IRQ | TIMER_RAN_OUT;
   set_irq(chip, IRQ_TIMER + n, (chip->state.timers[n].control & both) == both);
}

static void run_timer(mb90611a_t *chip, unsigned n, int cycles)
{
   mb90611a_timer_t *t = &chip->state.timers[n];
   const int divider   = timer_divider(t);

   if (!divider)
      return;
   t->cycles          += cycles;
   while (t->cycles >= divider)
   {
      t->cycles       -= divider;
      if (t->count--)
         continue;
      t->control      |= TIMER_RAN_OUT;
      t->output        = !t->output;
      if (t->control & TIMER_RELOADS)
      {
         t->count      = t->reload;
         if (n == 1 && t->output && (chip->state.analog_control & ANALOG_BY_TIMER))
            start_analog(chip);
      }
      else
      {
         t->runs       = false;
         t->cycles     = 0;
      }
      update_timer(chip, n);
      if (!t->runs)
         return;
   }
}

static void write_timer(mb90611a_t *chip, unsigned n, unsigned reg, UINT8 data)
{
   mb90611a_timer_t *t = &chip->state.timers[n];
   const unsigned high = reg & 1;
   bool ran_out;

   if (reg & 2)
   {
      t->reload        = with_byte(t->reload, high, data);
      return;
   }
   ran_out             = (t->control & TIMER_RAN_OUT) && (high || (data & TIMER_RAN_OUT));   /* it can only be cleared */
   t->control          = (UINT16)(with_byte(t->control, high, data) & 0x0FFF & ~TIMER_RAN_OUT);
   if (ran_out)
      t->control      |= TIMER_RAN_OUT;
   if (!(t->control & TIMER_ON))
      t->runs          = false;
   else if (t->control & TIMER_START)
   {
      t->count         = t->reload;
      t->cycles        = 0;
      t->runs          = true;
   }
   t->control         &= ~TIMER_START;
   update_timer(chip, n);
}

/******************************************************************************
 UARTs, a byte at a time
******************************************************************************/

/* The cycles of a bit, 0 for a clock that is not here */
static int uart_bit(const mb90611a_state_t *s, const mb90611a_uart_t *u)
{
   static const UINT8 dividers[5] = { 13, 4, 26, 52, 104 };
   const unsigned clock           = u->mode >> 3 & 7;

   if (clock < 5)
      return (16 - u->divider) * dividers[clock] * 16;
   if (clock == 6)                       /* the output of the first timer */
      return timer_divider(&s->timers[0]) * (s->timers[0].reload + 1) * 2 * 16;
   return 0;
}

static void start_uart(const mb90611a_state_t *s, mb90611a_uart_t *u)
{
   const bool addressed = (u->mode >> 6 & 3) == 1;
   const bool is_long   = addressed || (u->control & CONTROL_8_BITS);
   const int bit        = uart_bit(s, u);

   if (!bit || !(u->control & CONTROL_SEND))
      return;
   u->shifted           = is_long ? u->next : u->next & 0x7F;
   u->left              = bit * (9 + is_long + (addressed || (u->control & CONTROL_PARITY))
      + ((u->control & CONTROL_TWO_STOPS) != 0));
   u->status           |= STATUS_EMPTY;
}

static void update_uart(mb90611a_t *chip, unsigned channel)
{
   mb90611a_uart_t *u = &chip->state.uarts[channel];

   if (!u->left && !(u->status & STATUS_EMPTY))
      start_uart(&chip->state, u);
   set_irq(chip, send_irqs[channel], (u->status & STATUS_EMPTY_IRQ) && (u->status & STATUS_EMPTY));
   set_irq(chip, receive_irqs[channel], (u->status & STATUS_FULL_IRQ) && (u->status & (STATUS_FULL | STATUS_ERRORS)));
}

static void finish_uart(mb90611a_t *chip, unsigned channel)
{
   mb90611a_uart_t *u = &chip->state.uarts[channel];
   const INT32 over   = u->left;
   const UINT8 data   = u->shifted;

   u->left            = 0;
   if (!(u->status & STATUS_EMPTY))
   {
      start_uart(&chip->state, u);
      u->left         = MAX(1, u->left + over);
   }
   if (u->mode & MODE_OUTPUT)
      chip->pins->serial_out(chip->pins->object, channel, data);
   update_uart(chip, channel);
}

static UINT8 read_uart(mb90611a_t *chip, unsigned channel, unsigned reg)
{
   mb90611a_uart_t *u = &chip->state.uarts[channel];

   switch (reg)
   {
      case 0:  return u->mode;
      case 1:  return u->control;
      case 3:  return u->status;
      default: break;
   }
   u->status         &= ~STATUS_FULL;
   update_uart(chip, channel);
   return u->received;
}

static void write_uart(mb90611a_t *chip, unsigned channel, unsigned reg, UINT8 data)
{
   mb90611a_uart_t *u = &chip->state.uarts[channel];

   switch (reg)
   {
      case 0:
         u->mode      = data;
         break;
      case 1:
         if (!(data & CONTROL_KEEP))
            u->status &= ~STATUS_ERRORS;
         u->control   = data | CONTROL_KEEP;
         break;
      case 2:
         u->next      = data;
         u->status   &= ~STATUS_EMPTY;
         break;
      default:
         u->status    = (UINT8)((u->status & ~STATUS_IRQS) | (data & STATUS_IRQS));
         break;
   }
   update_uart(chip, channel);
}

void mb90611a_serial_in(mb90611a_t *chip, unsigned channel, UINT8 data)
{
   mb90611a_uart_t *u = &chip->state.uarts[channel];

   if (!(u->control & CONTROL_RECEIVE))
      return;
   if (u->status & STATUS_FULL)
      u->status      |= STATUS_OVERRUN;
   else
   {
      u->status      |= STATUS_FULL;
      u->received     = data;
   }
   update_uart(chip, channel);
}

/******************************************************************************
 The analog to digital converter
******************************************************************************/

/* 0 and 1 go through the channels once, and 0 can be started again before it is done. 2 goes on, and 3 waits for a
 * start before each. */
static INLINE unsigned analog_mode(const mb90611a_state_t *s)
{
   return s->analog_control >> 6 & 3;
}

static INLINE UINT8 first_channel(const mb90611a_state_t *s)
{
   return (UINT8)(s->analog_control >> 3 & 7);
}

static void start_analog(mb90611a_t *chip)
{
   mb90611a_state_t *s   = &chip->state;
   const bool is_busy    = (s->analog_control & ANALOG_BUSY) != 0;

   if (!is_busy || !analog_mode(s))
   {
      s->analog_channel  = first_channel(s);
      s->analog_control |= ANALOG_BUSY;
   }
   else if (analog_mode(s) != 3)
      return;
   s->analog_left        = ANALOG_CYCLES;
}

static void update_analog(mb90611a_t *chip)
{
   mb90611a_state_t *s = &chip->state;

   if (!(s->analog_control & ANALOG_BUSY))
      s->analog_left   = 0;
   set_irq(chip, IRQ_ANALOG, (s->analog_control & ANALOG_IRQ) && (s->analog_control & ANALOG_DONE));
}

static void finish_analog(mb90611a_t *chip)
{
   mb90611a_state_t *s   = &chip->state;
   const UINT16 data     = chip->pins->read_analog(chip->pins->object, s->analog_channel) & 0x3FF;

   s->analog_left        = 0;
   s->analog_data        = (UINT16)(s->analog_data & ANALOG_8_BITS ? ANALOG_8_BITS | data >> 2 : data);
   s->analog_control    |= ANALOG_PAUSED | ANALOG_DONE;
   if (s->analog_channel != (s->analog_control & 7))
      s->analog_channel  = (s->analog_channel + 1) & 7;
   else if (analog_mode(s) >= 2)
      s->analog_channel  = first_channel(s);
   else
      s->analog_control &= ~ANALOG_BUSY;
   update_analog(chip);
}

/* The next one waits until this one is read */
static UINT8 read_analog_data(mb90611a_t *chip)
{
   mb90611a_state_t *s = &chip->state;

   s->analog_control  &= ~ANALOG_PAUSED;
   if ((s->analog_control & ANALOG_BUSY) && analog_mode(s) != 3 && !s->analog_left)
      s->analog_left   = ANALOG_CYCLES;
   return (UINT8)s->analog_data;
}

/* The flags can only be cleared */
static void write_analog_control(mb90611a_t *chip, UINT8 data)
{
   mb90611a_state_t *s   = &chip->state;
   const UINT16 flags    = (UINT16)(ANALOG_BUSY | ANALOG_DONE | ANALOG_PAUSED);
   const UINT16 high     = (UINT16)(data << 8);

   s->analog_control     = (UINT16)((s->analog_control & (0x00FF | (flags & high))) | (high & ~(flags | ANALOG_START)));
   if (high & ANALOG_START)
      start_analog(chip);
   update_analog(chip);
}

/******************************************************************************
 Pulse generators
******************************************************************************/

unsigned mb90611a_get_pulse(const mb90611a_t *chip, unsigned channel)
{
   const mb90611a_state_t *s = &chip->state;
   UINT32 low                = s->pulse_low[channel] + 1u;
   UINT32 high               = s->pulse_high[channel] + 1u;

   if (!(s->pulse_control[channel] & PULSE_ON) || !(s->pulse_control[channel] & PULSE_OUTPUT))
      return 0;
   if ((s->pulse_control[1] & 6) == 6)   /* the two are one of 16 bits */
   {
      low                    = ((UINT32)s->pulse_low[1] << 8 | s->pulse_low[0]) + 1;
      high                   = ((UINT32)s->pulse_high[1] << 8 | s->pulse_high[0]) + 1;
   }
   return high * 64 / (low + high);
}

/******************************************************************************
 The timebase timer and the watchdog
******************************************************************************/

static void update_timebase(mb90611a_t *chip)
{
   const UINT8 both = TIMEBASE_IRQ | TIMEBASE_RAN_OUT;
   set_irq(chip, IRQ_TIMEBASE, (chip->state.timebase_control & both) == both);
}

static void run_timebase(mb90611a_t *chip, int cycles)
{
   mb90611a_state_t *s  = &chip->state;
   const UINT32 changed = s->timebase ^ (s->timebase + (UINT32)cycles);

   s->timebase         += (UINT32)cycles;
   if (changed >> timebase_bits[s->timebase_control & 3])
   {
      s->timebase_control |= TIMEBASE_RAN_OUT;
      update_timebase(chip);
   }
   if (s->watchdog_on && changed >> timebase_bits[s->watchdog_interval] && ++s->watchdog_count == WATCHDOG_COUNT)
   {
      s->watchdog_control |= RESET_BY_WATCHDOG;
      s->resets            = true;
   }
}

/******************************************************************************
 Registers
******************************************************************************/

static UINT8 read_register(void *object, UINT32 addr)
{
   mb90611a_t *chip    = (mb90611a_t *)object;
   mb90611a_state_t *s = &chip->state;
   const bool modifies = chip->cpu.modifies;   /* what a 0 clears reads as a 1 then */
   UINT8 data;

   if (addr >= 0xC0)
      return chip->pins->read(chip->pins->object, addr);
   if (addr >= 0x01 && addr <= MB90611A_PORTS)
      return read_port(chip, addr);
   if (addr >= 0x11 && addr <= 0x10 + MB90611A_PORTS)
      return s->port_outputs[addr - 0x10];
   if (addr >= 0xB0)
      return s->irq_control[addr - 0xB0];

   switch (addr)
   {
      case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
         return read_uart(chip, addr >> 2 & 1, addr & 3);
      case 0x44: case 0x45: case 0x46: case 0x47:
         return read_uart(chip, 2, addr & 3);
      case 0x28:
         return s->external_irqs;
      case 0x2C:
      case 0x2D:
         return byte_of(s->analog_control, addr & 1);
      case 0x2E:
         return read_analog_data(chip);
      case 0x2F:
         return byte_of(s->analog_data, 1);
      case 0x30:
      case 0x31:
         return s->pulse_control[addr & 1] | (modifies ? PULSE_RAN_OUT : 0);
      case 0x34:
      case 0x36:
         return s->pulse_low[addr >> 1 & 1];
      case 0x35:
      case 0x37:
         return s->pulse_high[addr >> 1 & 1];
      case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F:
      {
         const mb90611a_timer_t *t = &s->timers[addr >> 2 & 1];
         return byte_of((UINT16)(addr & 2 ? t->count : t->control | (modifies ? TIMER_RAN_OUT : 0)), addr & 1);
      }
      case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
         return s->bus_registers[addr & 7];
      case 0x9F:
         return s->delayed_irq;
      case 0xA0:
         return s->power_control & 0x26;
      case 0xA1:
         return s->clock_control;
      case 0xA8:                          /* why it was reset, which is cleared then */
         data                = s->watchdog_control | WATCHDOG_KEEP | 0x03;
         s->watchdog_control &= 0x07;
         return data;
      case 0xA9:
         return s->timebase_control | (modifies ? TIMEBASE_RAN_OUT : 0);
      default:
         return 0xFF;
   }
}

static void write_power(mb90611a_t *chip, UINT8 data)
{
   mb90611a_state_t *s = &chip->state;

   s->power_control    = data;
   if (!(data & POWER_KEEP))
   {
      s->watchdog_control |= RESET_BY_PROGRAM;
      s->resets            = true;
   }
   else if (data & (POWER_SLEEP | POWER_STOP))
      s->sleeps        = true;
}

/* Starting it again clears that it ran out too, which the program of Namco's AMC relies on */
static void write_timebase(mb90611a_t *chip, UINT8 data)
{
   mb90611a_state_t *s = &chip->state;
   const UINT8 kept    = data & TIMEBASE_KEEP ? s->timebase_control & data & TIMEBASE_RAN_OUT : 0;

   s->timebase_control = (UINT8)((data & ~TIMEBASE_RAN_OUT) | kept | TIMEBASE_KEEP);
   if (!(data & TIMEBASE_KEEP))
      s->timebase      = 0;
   update_timebase(chip);
}

static void write_register(void *object, UINT32 addr, UINT8 data)
{
   mb90611a_t *chip    = (mb90611a_t *)object;
   mb90611a_state_t *s = &chip->state;

   if (addr >= 0xC0)
   {
      chip->pins->write(chip->pins->object, addr, data);
      return;
   }
   if (addr >= 0x01 && addr <= MB90611A_PORTS)
   {
      s->port_data[addr]           = data & port_masks[addr];
      update_port(chip, addr, false);
      return;
   }
   if (addr >= 0x11 && addr <= 0x10 + MB90611A_PORTS)
   {
      s->port_outputs[addr - 0x10] = data & port_masks[addr - 0x10];
      update_port(chip, addr - 0x10, false);
      return;
   }
   if (addr >= 0xB0)
   {
      /* The upper bits are the number of the descriptor here, but its status when they are read */
      s->descriptors[addr - 0xB0]  = data >> 4;
      s->irq_control[addr - 0xB0]  = (UINT8)((s->irq_control[addr - 0xB0] & 0xF0) | (data & 0x0F));
      update_irqs(chip);
      return;
   }

   switch (addr)
   {
      case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
         write_uart(chip, addr >> 2 & 1, addr & 3, data);
         break;
      case 0x44: case 0x45: case 0x46: case 0x47:
         write_uart(chip, 2, addr & 3, data);
         break;
      case 0x51:
      case 0x53:
      case 0x55:
         s->uarts[(addr - 0x51) >> 1].divider = data & 0x0F;
         break;
      case 0x28:
         s->external_irqs           = data;
         break;
      case 0x2C:
         s->analog_control          = with_byte(s->analog_control, 0, data);
         break;
      case 0x2D:
         write_analog_control(chip, data);
         break;
      case 0x2F:
         s->analog_data             = (UINT16)((s->analog_data & ~ANALOG_8_BITS) | (data << 8 & ANALOG_8_BITS));
         break;
      case 0x30:
      case 0x31:
         s->pulse_control[addr & 1] = (UINT8)(data & ~PULSE_RAN_OUT);
         break;
      case 0x34:
      case 0x36:
         s->pulse_low[addr >> 1 & 1]  = data;
         break;
      case 0x35:
      case 0x37:
         s->pulse_high[addr >> 1 & 1] = data;
         break;
      case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F:
         write_timer(chip, addr >> 2 & 1, addr & 3, data);
         break;
      case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
         s->bus_registers[addr & 7] = data;
         break;
      case 0x9F:
         s->delayed_irq             = data & 1;
         set_irq(chip, IRQ_DELAYED, s->delayed_irq != 0);
         break;
      case 0xA0:
         write_power(chip, data);
         break;
      case 0xA1:                          /* a multiplied clock is there at once */
         s->clock_control           = (UINT8)((s->clock_control & 0x88) | (data & 0x37)
               | (data & CLOCK_SELECT ? CLOCK_STATUS : 0));
         break;
      case 0xA8:
         if (data & WATCHDOG_KEEP)
            break;
         if (!s->watchdog_on)
            s->watchdog_interval    = data & 3;
         s->watchdog_on             = true;
         s->watchdog_count          = 0;
         break;
      case 0xA9:
         write_timebase(chip, data);
         break;
      default:
         break;
   }
}

/******************************************************************************
 Interrupts that the CPU takes
******************************************************************************/

static UINT32 read_word(const f2mc16_t *cpu, UINT32 addr)
{
   const UINT32 low = f2mc16_read(cpu, addr);
   return low | (UINT32)f2mc16_read(cpu, addr + 1) << 8;
}

static void write_word(const f2mc16_t *cpu, UINT32 addr, UINT32 data)
{
   f2mc16_write(cpu, addr, (UINT8)data);
   f2mc16_write(cpu, addr + 1, (UINT8)(data >> 8));
}

/* It can have the controller move something between a register and memory. The CPU has nothing to do with it then until
 * the last one, or an error of a UART. */
static UINT8 acknowledge(void *object)
{
   mb90611a_t *chip      = (mb90611a_t *)object;
   mb90611a_state_t *s   = &chip->state;
   const f2mc16_t *cpu   = &chip->cpu;
   const unsigned irq    = s->irq;
   const UINT8 vector    = (UINT8)(irq + FIRST_VECTOR);
   UINT8 *control        = &s->irq_control[irq / 2];
   const UINT32 at       = F2MC16_RAM_START + s->descriptors[irq / 2] * 8u;
   UINT32 buffer, bank, io, count, from, to;
   unsigned size, i;
   UINT8 mode;

   if (!(*control & IRQ_MOVES))
      return vector;
   mode                  = f2mc16_read(cpu, at + 3);
   *control             &= ~IRQ_STATUS;
   for (i = 0; i < MB90611A_UARTS; i++)
      if (irq == receive_irqs[i] && (s->uarts[i].status & STATUS_ERRORS) && (mode & MOVE_CAN_END))
      {
         *control        = (UINT8)((*control & ~IRQ_MOVES) | IRQ_ENDED);
         return vector;
      }

   buffer                = read_word(cpu, at);
   bank                  = (UINT32)f2mc16_read(cpu, at + 2) << 16;
   io                    = read_word(cpu, at + 4);
   count                 = (read_word(cpu, at + 6) - 1) & 0xFFFF;
   from                  = mode & MOVE_FROM_BUFFER ? bank | buffer : io;
   to                    = mode & MOVE_FROM_BUFFER ? io : bank | buffer;
   size                  = mode & MOVE_WORDS ? 2 : 1;
   if (size == 2)
      write_word(cpu, to, read_word(cpu, from));
   else
      f2mc16_write(cpu, to, f2mc16_read(cpu, from));
   if (!(mode & MOVE_KEEPS_BUFFER))
      write_word(cpu, at, buffer + size);
   if (!(mode & MOVE_KEEPS_IO))
      write_word(cpu, at + 4, io + size);
   write_word(cpu, at + 6, count);

   if (irq == IRQ_ANALOG)
   {
      s->analog_control &= ~ANALOG_DONE;
      update_analog(chip);
   }
   else if (irq - IRQ_TIMER < MB90611A_TIMERS)
   {
      s->timers[irq - IRQ_TIMER].control &= ~TIMER_RAN_OUT;
      update_timer(chip, irq - IRQ_TIMER);
   }
   if (count)
      return 0;
   *control              = (UINT8)((*control & ~IRQ_MOVES) | IRQ_COUNTED);
   return vector;
}

/******************************************************************************
 Running
******************************************************************************/

/* The CPU has the clock that goes in, or up to 4 times it */
static int clock_multiplier(const mb90611a_state_t *s)
{
   return s->clock_control & CLOCK_SELECT ? 1 : (s->clock_control & 3) + 1;
}

static void run_devices(mb90611a_t *chip, int cycles)
{
   mb90611a_state_t *s = &chip->state;
   unsigned i;

   for (i = 0; i < MB90611A_UARTS; i++)
      if (s->uarts[i].left && (s->uarts[i].left -= cycles) <= 0)
         finish_uart(chip, i);
   for (i = 0; i < MB90611A_TIMERS; i++)
      if (s->timers[i].runs)
         run_timer(chip, i, cycles);
   if (s->analog_left && (s->analog_left -= cycles) <= 0)
      finish_analog(chip);
}

/* Asleep it can be run up to the last cycle before something happens. What a timer starts then has all of its time. */
static int sleep_cycles(const mb90611a_state_t *s, int multiplier)
{
   const UINT32 lowest = (UINT32)1 << timebase_bits[0];
   INT32 cycles        = MIN(s->owed, (INT32)(lowest - (s->timebase & (lowest - 1))) * multiplier - s->part);
   unsigned i;

   for (i = 0; i < MB90611A_UARTS; i++)
      if (s->uarts[i].left)
         cycles        = MIN(cycles, s->uarts[i].left);
   for (i = 0; i < MB90611A_TIMERS; i++)
      if (s->timers[i].runs && timer_divider(&s->timers[i]))
         cycles        = MIN(cycles, timer_divider(&s->timers[i]) * (s->timers[i].count + 1) - s->timers[i].cycles);
   if (s->analog_left)
      cycles           = MIN(cycles, s->analog_left);
   return MAX(1, cycles - 1);
}

void mb90611a_run(mb90611a_t *chip, int cycles)
{
   mb90611a_state_t *s = &chip->state;
   int multiplier      = clock_multiplier(s);

   s->owed            += cycles * multiplier;
   while (s->owed > 0)
   {
      int done         = 1;
      int now;

      if (s->sleeps)
      {
         s->sleeps     = chip->cpu.irq_level == 7;
         if (s->sleeps)
            done       = sleep_cycles(s, multiplier);
      }
      else
         done          = f2mc16_step(&chip->cpu);
      s->owed         -= done;
      run_devices(chip, done);
      s->part         += done;
      if (s->part >= multiplier)
      {
         run_timebase(chip, s->part / multiplier);
         s->part      %= multiplier;
      }

      if (s->resets)
      {
         const INT32 owed = s->owed / multiplier;
         mb90611a_reset(chip);
         s->owed       = owed;
         multiplier    = clock_multiplier(s);
      }
      now              = clock_multiplier(s);
      if (now != multiplier)
      {
         s->part       = 0;
         s->owed       = s->owed * now / multiplier;
         multiplier    = now;
      }
   }
}

/******************************************************************************
 Reset and states
******************************************************************************/

void mb90611a_init(mb90611a_t *chip, const mb90611a_pins_t *pins, const UINT8 *rom, UINT32 rom_size)
{
   memset(chip, 0, sizeof(*chip));
   chip->pins                   = pins;
   chip->bus.object             = chip;
   chip->bus.ram                = chip->ram;
   chip->bus.rom                = rom;
   chip->bus.rom_start          = 0x1000000 - rom_size;
   chip->bus.read               = read_register;
   chip->bus.write              = write_register;
   chip->bus.acknowledge        = acknowledge;
   chip->state.watchdog_control = RESET_BY_POWER;
   memset(chip->state.port_data, 0xFF, sizeof(chip->state.port_data));
   f2mc16_init(&chip->cpu, &chip->bus);
}

void mb90611a_reset(mb90611a_t *chip)
{
   mb90611a_state_t *s = &chip->state;
   const UINT8 cause   = s->watchdog_control;
   UINT8 port_data[MB90611A_PORTS + 1], bus_registers[8];
   UINT8 pulse_low[MB90611A_PULSES], pulse_high[MB90611A_PULSES];
   unsigned i;

   memcpy(port_data, s->port_data, sizeof(port_data));
   memcpy(bus_registers, s->bus_registers, sizeof(bus_registers));
   memcpy(pulse_low, s->pulse_low, sizeof(pulse_low));
   memcpy(pulse_high, s->pulse_high, sizeof(pulse_high));
   memset(s, 0, sizeof(*s));
   memcpy(s->port_data, port_data, sizeof(port_data));
   memcpy(s->bus_registers, bus_registers, sizeof(bus_registers));
   memcpy(s->pulse_low, pulse_low, sizeof(pulse_low));
   memcpy(s->pulse_high, pulse_high, sizeof(pulse_high));

   s->port_data[ANALOG_PORT]    = 0xFF;
   s->port_outputs[ANALOG_PORT] = 0xFF;
   for (i = 0; i < MB90611A_UARTS; i++)
   {
      s->uarts[i].control       = CONTROL_KEEP;
      s->uarts[i].status        = STATUS_EMPTY;
      s->uarts[i].divider       = 0x0F;
   }
   for (i = 0; i < MB90611A_PULSES; i++)
      s->pulse_control[i]       = 0x01;
   s->clock_control             = 0xFC;
   s->power_control             = 0x19;
   s->timebase_control          = 0x80 | TIMEBASE_KEEP;
   s->watchdog_control          = cause | WATCHDOG_KEEP | 0x03;
   memset(s->irq_control, IRQ_LEVEL, sizeof(s->irq_control));
   update_irqs(chip);
   for (i = 1; i <= MB90611A_PORTS; i++)
      update_port(chip, i, true);
   f2mc16_reset(&chip->cpu);
}

void mb90611a_save_state(const mb90611a_t *chip, blockfile_t *file)
{
   f2mc16_save_state(&chip->cpu, file, "MB90611A CPU");
   blockfile_new_block(file, "MB90611A", "");
   blockfile_write(file, &chip->state, sizeof(chip->state));
   blockfile_write(file, chip->ram, sizeof(chip->ram));
}

void mb90611a_load_state(mb90611a_t *chip, blockfile_t *file)
{
   mb90611a_state_t *s = &chip->state;
   unsigned i;

   f2mc16_load_state(&chip->cpu, file, "MB90611A CPU");
   if (!blockfile_find_block(file, "MB90611A"))
      return;
   blockfile_read(file, s, sizeof(*s));
   blockfile_read(file, chip->ram, sizeof(chip->ram));
   /* nothing in a state that is damaged leads out of these */
   s->irq               &= 31;
   s->analog_channel    &= 7;
   s->watchdog_interval &= 3;
   s->owed               = MAX(-1000000, MIN(1000000, s->owed));
   s->part              &= 3;
   for (i = 0; i < MB90611A_TIMERS; i++)
      s->timers[i].cycles &= 31;
   for (i = 0; i < MB90611A_UARTS; i++)
      s->uarts[i].divider &= 15;
   for (i = 0; i < 16; i++)
      s->descriptors[i]   &= 15;
}
