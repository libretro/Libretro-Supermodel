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
 * M37710.c
 *
 * Mitsubishi M37702 and M37710. See M37710.h.
 *
 * Based on original work by R. Belmont and Karl Stenerud in MAME. Portions Copyright
 * (c) R. Belmont and Karl Stenerud, used under the BSD 3-Clause License.
 *
 * As in MAME: timers only have their timer mode, and count pulses without ever being
 * through, a timer that runs is stopped by nothing but a reset, and there is no
 * watchdog. The serial ports are registers and nothing more. Interrupts are requested
 * when a pin is set, never by its level.
 */

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>

#include "M37710.h"
#include "OSD/Logger.h"

#define NEVER    (~(UINT64)0)
#define EVENT_AD 8

/* Interrupts, of which the last are not masked. Those of timers go down from A0 to B2. */
#define IRQ_ADC          4
#define IRQ_TIMERA0      16
#define IRQ_INT2         17
#define IRQ_INT0         19
#define IRQ_COUNT        25
#define VECTOR_ZERODIV   0xFFFC
#define VECTOR_RESET     0xFFFE

typedef m37710_opcode_t opcode_t;

static const UINT16 irq_vectors[IRQ_COUNT] =
{
   0xFFCE, 0xFFD0, 0xFFD2, 0xFFD4,                    /* DMA 3 to 0 */
   0xFFD6,                                            /* A/D converter */
   0xFFD8, 0xFFDA, 0xFFDC, 0xFFDE,                    /* UART 1 out and in, UART 0 */
   0xFFE0, 0xFFE2, 0xFFE4,                            /* timers B2 to B0, */
   0xFFE6, 0xFFE8, 0xFFEA, 0xFFEC, 0xFFEE,            /* A4 to A0 */
   0xFFF0, 0xFFF2, 0xFFF4,                            /* INT2 to INT0 */
   0xFFF6, 0xFFF8, 0xFFFA, VECTOR_ZERODIV, VECTOR_RESET   /* watchdog, debugger, BRK */
};

static UINT8 read_register(m37710_t *c, UINT32 a);
static void write_register(m37710_t *c, UINT32 a, UINT8 d);
static void set_execution_mode(m37710_t *c, UINT32 mode);
static void update_irqs(m37710_t *c);
static void interrupt_software(m37710_t *c, UINT32 vector);

/******************************************************************************
 Memory
******************************************************************************/

/* Whether an address is in the chip, all of whose parts begin and end at even ones */
static INLINE bool is_register(const m37710_t *c, UINT32 a)
{
   return a < 0x80 && (c->model != M37710_M37710S4 || a < 0x02 || a > 0x09);
}

static INLINE bool is_internal(const m37710_t *c, UINT32 a)
{
   return is_register(c, a) || (a >= 0x80 && a < c->ram_end)
      || (c->rom && a >= 0xC000 && a <= 0xFFFF);
}

static UINT8 read_byte(m37710_t *c, UINT32 a)
{
   a &= 0xFFFFFF;
   if (c->rom && a >= 0xC000 && a <= 0xFFFF)
      return c->rom[a - 0xC000];
   if (a >= 0x80 && a < c->ram_end)
      return c->ram[a - 0x80];
   if (is_register(c, a))
      return read_register(c, a);
   return c->bus->read8(c->bus->object, a);
}

static void write_byte(m37710_t *c, UINT32 a, UINT8 d)
{
   a &= 0xFFFFFF;
   if (a >= 0x80 && a < c->ram_end)
      c->ram[a - 0x80] = d;
   else if (is_register(c, a))
      write_register(c, a, d);
   else if (!is_internal(c, a))
      c->bus->write8(c->bus->object, a, d);
}

/* At an even address */
static UINT32 read_word(m37710_t *c, UINT32 a)
{
   UINT32 value;
   a &= 0xFFFFFE;
   if (!is_internal(c, a))
      return c->bus->read16(c->bus->object, a);
   value = read_byte(c, a);
   return value | (UINT32)read_byte(c, a + 1) << 8;
}

static UINT32 read_unaligned(m37710_t *c, UINT32 a)
{
   UINT32 value;
   if (!(a & 1))
      return read_word(c, a);
   value = read_byte(c, a);
   return value | (UINT32)read_byte(c, a + 1) << 8;
}

static void write_unaligned(m37710_t *c, UINT32 a, UINT16 d)
{
   a &= 0xFFFFFF;
   if ((a & 1) || is_internal(c, a))
   {
      write_byte(c, a, (UINT8)d);
      write_byte(c, a + 1, (UINT8)(d >> 8));
   }
   else
      c->bus->write16(c->bus->object, a, d);
}

#include "M37710Core.h"

/******************************************************************************
 Time
******************************************************************************/

/* icount is 0 outside of m37710_run() */
UINT64 m37710_time(const m37710_t *c)
{
   return c->total + (UINT64)(INT64)(c->requested - c->icount);
}

/* What is left of the run when the next event is due, or nothing if it is later */
static void find_next_event(m37710_t *c)
{
   INT64 left;
   int i;

   c->next_event = NEVER;
   for (i = 0; i < M37710_EVENTS; i++)
      if (c->event_time[i] < c->next_event)
         c->next_event = c->event_time[i];
   c->icount_stop = 0;
   if (c->next_event == NEVER)
      return;
   left = (INT64)c->requested - (INT64)(c->next_event - c->total);
   if (left > 0)
      c->icount_stop = left > 0x7FFFFFFF ? 0x7FFFFFFF : (int)left;
}

static void schedule(m37710_t *c, unsigned event, UINT64 when)
{
   c->event_time[event] = when;
   find_next_event(c);
}

/******************************************************************************
 Timers, A/D Converter
******************************************************************************/

static void request_irq(m37710_t *c, unsigned irq, bool state)
{
   if (state)
   {
      c->line_irq         |= 1u << irq;
      c->int_control[irq] |= 8;
   }
   else
   {
      c->line_irq         &= ~(1u << irq);
      c->int_control[irq] &= (UINT8)~8;
   }
}

static void start_timer(m37710_t *c, unsigned timer)
{
   static const UINT16 dividers[4] = { 1, 8, 32, 256 };
   const unsigned mode = c->timer_mode[timer];

   /* One that is through every cycle is left out, for speed */
   if ((mode & 3) || (!c->timer_reg[timer] && !(mode & 0xC0)))
      return;
   c->reload[timer] = (UINT64)dividers[mode >> 6] * (c->timer_reg[timer] + 1u);
   schedule(c, timer, m37710_time(c) + c->reload[timer]);
}

/* A pulse at the input of a timer that counts them */
static void count_pulse(m37710_t *c, unsigned timer)
{
   const unsigned mode = c->timer_mode[timer];
   bool up             = false;

   if (!(c->count_start >> timer & 1) || (mode & 3) != 1)
      return;
   if (timer < 5)
      up = (mode & 0x10) ? c->timer_out[timer] != 0 : (c->up_down_reg >> timer & 1) != 0;
   c->timer_reg[timer] = (UINT16)(c->timer_reg[timer] + (up ? 1 : -1));
}

#define CONVERSION(control) (57u * ((control) & 0x80 ? 2 : 4))

static void write_ad_control(m37710_t *c, UINT8 data)
{
   if ((data & 0x40) && !(c->ad_control & 0x40))
   {
      schedule(c, EVENT_AD, m37710_time(c) + CONVERSION(data));
      if (data & 0x10)
         data &= 0xF8;
   }
   else if (!(data & 0x40))
      schedule(c, EVENT_AD, NEVER);
   c->ad_control = data;
}

static void finish_conversion(m37710_t *c)
{
   const unsigned line = c->ad_control & 7;

   c->ad_result[line] = c->ports->read_analog
      ? c->ports->read_analog(c->ports->object, line) : 0;
   if (c->ad_control & 0x10)
      c->ad_control = (UINT8)((c->ad_control & 0xF8) | ((line + 1) & 7));

   /* once more, or the next of a sweep */
   if (     (c->ad_control & 0x08)
         || ((c->ad_control & 0x10) && line != (c->ad_sweep & 3u) * 2 + 1))
      schedule(c, EVENT_AD, c->event_now + CONVERSION(c->ad_control));
   else
   {
      request_irq(c, IRQ_ADC, true);
      c->ad_control &= 0xBF;
   }
}

/* All that is due, in order */
static void run_events(m37710_t *c)
{
   const UINT64 now = m37710_time(c);

   while (c->next_event <= now)
   {
      unsigned event = 0;
      while (c->event_time[event] != c->next_event)
         event++;
      c->event_now = c->next_event;
      if (event == EVENT_AD)
      {
         c->event_time[event] = NEVER;
         finish_conversion(c);
      }
      else
      {
         c->event_time[event] = c->reload[event] ? c->event_now + c->reload[event] : NEVER;
         request_irq(c, IRQ_TIMERA0 - event, true);
      }
      find_next_event(c);
   }
}

/******************************************************************************
 Registers in the Chip
******************************************************************************/

/* Interrupts of the registers at 70 */
static const UINT8 control_irqs[16] =
{
   IRQ_ADC, 7, 8, 5, 6, 16, 15, 14, 13, 12, 11, 10, 9, 19, 18, 17
};

/* Ports have a register each, with their direction 2 bytes after it: 0 and 1 at 2 and 3,
 * 2 and 3 at 6 and 7, and so on up to 8 */
#define IS_PORT(a)      ((a) >= 0x02 && (a) <= 0x15 && (!((a) & 1) || (a) <= 0x11))
#define PORT(a)         (((((a) - 2) >> 1) & ~1u) + ((a) & 1))
#define IS_DIRECTION(a) (((a) - 2) & 2)

static UINT8 read_register(m37710_t *c, UINT32 a)
{
   if (a >= 0x02 && a <= 0x15)
   {
      const unsigned port = PORT(a);
      UINT8 outputs;
      UINT8 input;

      if (!IS_PORT(a))
         return 0;
      outputs = c->port_dir[port];
      if (IS_DIRECTION(a))
         return outputs;
      if (outputs == 0xFF)
         return c->port_regs[port];
      input = c->ports->read ? c->ports->read(c->ports->object, port) : 0xFF;
      return (UINT8)((input & ~outputs) | (c->port_regs[port] & outputs));
   }
   if (a >= 0x20 && a <= 0x2F)
      return (UINT8)(c->ad_result[(a - 0x20) >> 1] >> ((a & 1) * 8));
   if (a >= 0x46 && a <= 0x55)
      return (UINT8)(c->timer_reg[(a - 0x46) >> 1] >> ((a & 1) * 8));
   if (a >= 0x56 && a <= 0x5D)
      return c->timer_mode[a - 0x56];
   if (a >= 0x70)
      return c->int_control[control_irqs[a - 0x70]];
   switch (a)
   {
      case 0x1E: return c->ad_control;
      case 0x1F: return c->ad_sweep;
      case 0x30: return c->uart_mode[0];
      case 0x34: return c->uart_ctrl_reg0[0];
      case 0x35: return c->uart_ctrl_reg1[0];
      case 0x38: return c->uart_mode[1];
      case 0x3C: return c->uart_ctrl_reg0[1];
      case 0x3D: return c->uart_ctrl_reg1[1];
      case 0x40: return c->count_start;
      case 0x44: return c->up_down_reg & 0x1F;
      case 0x5E: return c->proc_mode & 0xF7;
      case 0x61: return c->watchdog_freq;
   }
   return 0;
}

static void write_register(m37710_t *c, UINT32 a, UINT8 d)
{
   unsigned n;

   if (a >= 0x02 && a <= 0x15)
   {
      if (!IS_PORT(a))
         return;
      n = PORT(a);
      if (IS_DIRECTION(a))
      {
         c->port_dir[n] = d;
         return;
      }
      if (c->port_dir[n] && c->ports->write)
         c->ports->write(c->ports->object, n, d & c->port_dir[n]);
      c->port_regs[n] = d;
      return;
   }
   if (a >= 0x46 && a <= 0x55)
   {
      n = (a - 0x46) >> 1;
      if (a & 1)
         c->timer_reg[n] = (UINT16)((c->timer_reg[n] & 0x00FF) | d << 8);
      else
         c->timer_reg[n] = (UINT16)((c->timer_reg[n] & 0xFF00) | d);
      return;
   }
   if (a >= 0x56 && a <= 0x5D)
   {
      c->timer_mode[a - 0x56] = d;
      return;
   }
   if (a >= 0x70)
   {
      c->int_control[control_irqs[a - 0x70]] = d;
      update_irqs(c);
      return;
   }
   n = (a >> 3) & 1;                /* the UART */
   switch (a)
   {
      case 0x1E:
         write_ad_control(c, d);
         break;
      case 0x1F:
         c->ad_sweep = d;
         break;
      case 0x30:
      case 0x38:
         c->uart_mode[n] = d;
         break;
      case 0x31:
      case 0x39:
         c->uart_baud[n] = d;
         break;
      case 0x32:
      case 0x3A:
         if (c->ports->send)
            c->ports->send(c->ports->object, n, d);
         break;
      case 0x34:
      case 0x3C:
         c->uart_ctrl_reg0[n] = (UINT8)((d & ~8) | (c->uart_ctrl_reg0[n] & 8));
         break;
      case 0x35:
      case 0x3D:
         c->uart_ctrl_reg1[n] = (UINT8)((c->uart_ctrl_reg1[n] & ((d & 4) ? 0xFA : 0x0A))
               | (d & 0x05));
         break;
      case 0x40:
      {
         const unsigned started = d & ~(unsigned)c->count_start;
         c->count_start = d;
         for (n = 0; n < 8; n++)
            if (started >> n & 1)
               start_timer(c, n);
         break;
      }
      case 0x42:
         c->one_shot_start = d;
         break;
      case 0x44:
         c->up_down_reg = d;
         break;
      case 0x5E:
         c->proc_mode = d;
         break;
      case 0x61:
         c->watchdog_freq = d;
         break;
   }
}

/******************************************************************************
 Instructions
******************************************************************************/

#define EXECUTION_MODE 0
#include "M37710Ops.h"
#undef EXECUTION_MODE
#define EXECUTION_MODE 1
#include "M37710Ops.h"
#undef EXECUTION_MODE
#define EXECUTION_MODE 2
#include "M37710Ops.h"
#undef EXECUTION_MODE
#define EXECUTION_MODE 3
#include "M37710Ops.h"

static void set_execution_mode(m37710_t *c, UINT32 mode)
{
   static const opcode_t *const tables[4][3] =
   {
      { opcodes_m0x0, opcodes_42_m0x0, opcodes_89_m0x0 },
      { opcodes_m0x1, opcodes_42_m0x1, opcodes_89_m0x1 },
      { opcodes_m1x0, opcodes_42_m1x0, opcodes_89_m1x0 },
      { opcodes_m1x1, opcodes_42_m1x1, opcodes_89_m1x1 }
   };
   c->opcodes    = tables[mode][0];
   c->opcodes_42 = tables[mode][1];
   c->opcodes_89 = tables[mode][2];
}

/******************************************************************************
 Interrupts
******************************************************************************/

static void interrupt_software(m37710_t *c, UINT32 vector)
{
   CLK(13);
   push_8(c, REG_PG >> 16);
   push_16(c, REG_PC);
   push_8(c, c->ipl);
   push_8(c, get_reg_ps(c));
   FLAG_I = IFLAG_SET;
   REG_PG = 0;
   REG_PC = read_unaligned(c, vector);
}

/* Takes the one with the highest level that is above the processor's */
static void update_irqs(m37710_t *c)
{
   UINT32 level = c->ipl;
   int taken    = -1;
   int irq;

   if (!c->line_irq || FLAG_I)
      return;
   for (irq = M37710_IRQS - 1; irq >= 0; irq--)
   {
      const UINT32 its = c->int_control[irq] & 7u;
      if ((c->line_irq >> irq & 1) && its > level)
      {
         taken = irq;
         level = its;
      }
   }
   if (taken < 0)
      return;
   c->stopped &= ~(UINT32)STOP_LEVEL_WAI;
   request_irq(c, (unsigned)taken, false);
   interrupt_software(c, irq_vectors[taken]);
   c->ipl = level;
}

void m37710_set_line(m37710_t *c, enum m37710_line line, bool state)
{
   if (line <= M37710_INT2)
      request_irq(c, (unsigned)(IRQ_INT0 - line), state);
   else if (line >= M37710_TA0OUT)
      c->timer_out[line - M37710_TA0OUT] = state;
   else if (state)
      count_pulse(c, (unsigned)(line - M37710_TA0IN));
}

/******************************************************************************
 Running
******************************************************************************/

int m37710_run(m37710_t *c, int cycles)
{
   int used = cycles;

   if (cycles <= 0)
      return 0;
   if (!c->in_reset)
   {
      c->icount    = cycles;
      c->requested = cycles;
      find_next_event(c);
      run_events(c);
      update_irqs(c);

      while (c->icount > 0)
      {
         if (c->icount <= c->icount_stop)
         {
            run_events(c);
            update_irqs(c);
            continue;
         }
         if (c->stopped)
         {
            c->icount = c->icount_stop;
            continue;
         }
         do
         {
            REG_PPC = REG_PC;
            REG_PC++;
            REG_IR  = read_byte(c, REG_PG | REG_PPC);
            c->opcodes[REG_IR](c);
         } while (c->icount > c->icount_stop);
      }
      used = cycles - c->icount;
   }
   c->total    += (UINT64)used;
   c->requested = 0;
   c->icount    = 0;
   return used;
}

void m37710_hold_reset(m37710_t *c, bool hold)
{
   const bool held = c->in_reset != 0;
   c->in_reset = hold;
   if (held && !hold)
      m37710_reset(c);
}

/******************************************************************************
 Setup
******************************************************************************/

void m37710_init(m37710_t *c, enum m37710_model model, const bus_t *bus,
      const m37710_ports_t *ports, const UINT8 *rom)
{
   int i;

   memset(c, 0, sizeof(*c));
   c->model   = model;
   c->bus     = bus;
   c->ports   = ports;
   c->rom     = model == M37710_M37702M2 ? rom : NULL;
   c->ram_end = model == M37710_M37702M2 ? 0x280 : 0x880;
   for (i = 0; i < M37710_EVENTS; i++)
      c->event_time[i] = NEVER;
   find_next_event(c);
   set_execution_mode(c, 0);
}

void m37710_reset(m37710_t *c)
{
   int i;

   for (i = 0; i < M37710_EVENTS; i++)
      c->event_time[i] = NEVER;
   find_next_event(c);
   memset(c->reload, 0, sizeof(c->reload));
   memset(c->port_dir, 0, sizeof(c->port_dir));
   memset(c->timer_mode, 0, sizeof(c->timer_mode));

   c->ad_control &= 7;
   c->ad_sweep    = (UINT8)((c->ad_sweep & ~0xDC) | 3);
   for (i = 0; i < 2; i++)
   {
      c->uart_mode[i]      = 0;
      c->uart_ctrl_reg0[i] = (UINT8)((c->uart_ctrl_reg0[i] & 0xE0) | 8);
      c->uart_ctrl_reg1[i] = 2;
   }
   c->count_start     = 0;
   c->one_shot_start &= (UINT8)~0x1F;
   c->up_down_reg     = 0;
   c->proc_mode       = 0;
   c->watchdog_freq  &= (UINT8)~1;
   for (i = 0; i < M37710_IRQS; i++)
      c->int_control[i] &= (UINT8)(i < IRQ_INT2 ? ~0x0F : ~0x3F);

   c->stopped  = 0;
   c->line_irq = 0;
   c->ipl      = 0;
   c->flag_m   = 0;
   c->flag_x   = 0;
   c->flag_d   = 0;
   c->flag_i   = IFLAG_SET;
   c->dpr      = 0;
   c->pg       = 0;
   c->dt       = 0;
   c->s        = (c->s & 0xFF) | 0x100;
   c->xh       = c->x & 0xFF00;
   c->x       &= 0xFF;
   c->yh       = c->y & 0xFF00;
   c->y       &= 0xFF;
   c->b        = c->a & 0xFF00;
   c->a       &= 0xFF;
   c->bb       = c->ba & 0xFF00;
   c->ba      &= 0xFF;
   set_execution_mode(c, 0);
   c->pc       = read_unaligned(c, VECTOR_RESET);
}

/******************************************************************************
 States
******************************************************************************/

void m37710_save_state(const m37710_t *c, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, c, offsetof(m37710_t, bus));
}

void m37710_load_state(m37710_t *c, blockfile_t *file, const char *name)
{
   if (!blockfile_find_block(file, name) || !blockfile_read(file, c, offsetof(m37710_t, bus)))
      return;
   find_next_event(c);
   set_execution_mode(c, ((c->flag_m >> 4) | (c->flag_x >> 4)) & 3);
}
