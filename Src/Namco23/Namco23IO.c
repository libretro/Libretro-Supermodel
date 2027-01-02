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
 * Namco23IO.c
 *
 * See Namco23IO.h.
 */

#include <stddef.h>
#include <string.h>

#include <retro_miscellaneous.h>

#include "Namco23IO.h"

#define RAM 0xC000

/******************************************************************************
 The Boards with a Program

 There is its program from 0, RAM from C000, and between them the inputs, of which a switch that is
 on reads 0. A TSS-I/O has at 7000 where the gun saw the beam: x and the first and last line, their
 low bytes and then the high ones. An ASCA has at 6004 its outputs and at 6006 what turned since
 that was read.
******************************************************************************/

static UINT8 read_tssio(const namco23_io_t *io, UINT32 addr)
{
   const namco23_controls_t *c = &io->controls;
   const UINT32 s              = c->switches;

   switch (addr)
   {
      case 0x6000:                       /* 04: something counts the coins */
         return (UINT8)~((s & NAMCO23_SW_ENTER ? 0x80 : 0) | (s & NAMCO23_SW_UP ? 0x40 : 0) | (s & NAMCO23_SW_DOWN ? 0x20 : 0)
            | (s & NAMCO23_SW_TEST ? 0x10 : 0) | 0x04 | (s & NAMCO23_SW_COIN1 ? 0x01 : 0));
      case 0x6001:
         return (UINT8)~((s & NAMCO23_SW_MOTOR ? 0x08 : 0) | (s & NAMCO23_SW_LINK_RIGHT ? 0x04 : 0)
            | (s & NAMCO23_SW_PEDAL ? 0x02 : 0) | (s & NAMCO23_SW_TRIGGER ? 0x01 : 0));
      case 0x7000: case 0x7001: case 0x7002: case 0x7003: case 0x7004: case 0x7005:
      {
         const unsigned at    = addr - 0x7000;
         const unsigned value = at % 3 ? c->gun_y + (at % 3 - 1u) : c->gun_x;
         if (!(s & NAMCO23_SW_GUN))
            return 0;
         return (UINT8)(at < 3 ? value : value >> 8);
      }
      case 0x7007:
         return 0;
   }
   return 0xFF;
}

static UINT8 read_asca(namco23_io_t *io, UINT32 addr)
{
   const UINT32 s = io->controls.switches;

   switch (addr)
   {
      case 0x6000:
         return (UINT8)~((s & NAMCO23_SW_START2 ? 0x20 : 0) | (s & NAMCO23_SW_START1 ? 0x10 : 0) | (s & NAMCO23_SW_ENTER ? 0x08 : 0)
            | (s & NAMCO23_SW_DOWN ? 0x04 : 0) | (s & NAMCO23_SW_UP ? 0x02 : 0) | (s & NAMCO23_SW_TEST ? 0x01 : 0));
      case 0x6001:
         return (UINT8)~((s & NAMCO23_SW_START ? 0x02 : 0) | (s & NAMCO23_SW_BRAKE_LEFT ? 0x01 : 0));
      case 0x6002:
         return (UINT8)~((s & NAMCO23_SW_COIN1 ? 0x08 : 0) | (s & NAMCO23_SW_BRAKE_RIGHT ? 0x04 : 0));
      case 0x6003:                       /* 03: something counts the coins */
         return (UINT8)~((s & NAMCO23_SW_COIN2 ? 0x08 : 0) | 0x03);
      case 0x6006: case 0x6007:
      {
         const unsigned i  = addr - 0x6006;
         const UINT8 count = (UINT8)io->controls.counters[i];
         const UINT8 since = (UINT8)(count - io->counted[i]);
         io->counted[i]    = count;
         return since;
      }
   }
   return 0xFF;
}

/* The controls are the same for a frame, but for the counters */
static bool io_steady(void *object, UINT32 addr)
{
   const namco23_io_t *io = (const namco23_io_t *)object;
   return addr >= RAM || io->board == NAMCO23_BOARD_TSSIO || (addr != 0x6006 && addr != 0x6007);
}

static UINT8 io_read8(void *object, UINT32 addr)
{
   namco23_io_t *io = (namco23_io_t *)object;

   if (addr >= RAM)
      return io->ram[addr - RAM];
   return io->board == NAMCO23_BOARD_TSSIO ? read_tssio(io, addr) : read_asca(io, addr);
}

static void io_write8(void *object, UINT32 addr, UINT8 data)
{
   namco23_io_t *io = (namco23_io_t *)object;

   if (addr >= RAM)
      io->ram[addr - RAM] = data;
   else if (io->board == NAMCO23_BOARD_TSSIO)
   {
      if (addr == 0x6002)
         io->lamps = data;
   }
   else if (addr == 0x6004 || addr == 0x6005)
   {
      const unsigned shift = (addr & 1) * 8;
      unsigned turned      = 0;          /* the first is the high bit */
      int i;
      for (i = 0; i < 8; i++)
         turned |= ((unsigned)data >> i & 1) << (7 - i);
      io->outputs = (UINT16)(((io->outputs & ~(0xFFu << shift)) | turned << shift) & 0xF8FF);
   }
}

/* The DIP switches are off. Port 4 has the wire of a board after this one, 6 the service switch. */
static UINT8 read_port(void *object, unsigned port)
{
   const namco23_io_t *io = (const namco23_io_t *)object;

   if (port == 4)                        /* bits 3 and 4 are about the next board: it has no address yet, and it is there */
      return (UINT8)(0xE7 | (io->has_next ? 0x10 : 0) | (io->next_ready ? 0 : 0x08));
   if (port == 6)
      return io->controls.switches & NAMCO23_SW_SERVICE ? 0xEF : 0xFF;
   return 0xFF;
}

static void write_port(void *object, unsigned port, UINT8 data)
{
   namco23_io_t *io = (namco23_io_t *)object;

   if (port == 4)
      io->ready  = data >> 2 & 1;
   else if (port == 5)
      io->drives = data >> 2 & 1;
}

static UINT16 read_analog(void *object, unsigned channel)
{
   const namco23_io_t *io = (const namco23_io_t *)object;
   return io->board != NAMCO23_BOARD_TSSIO && channel < 8 ? io->controls.analog[channel] : 0;
}

static void serial_out(void *object, unsigned channel, UINT8 data)
{
   namco23_io_t *io = (namco23_io_t *)object;

   if (!channel && io->drives)
      io->send(io->object, data);
}

static UINT8 serial_clocked(void *object, unsigned channel, int data)
{
   (void)object;
   (void)channel;
   (void)data;
   return 0xFF;
}

/******************************************************************************
 The FCA-1

 A packet is E0, the address, a length that has the checksum in it, commands, and the checksum. D0
 comes before a byte that is one more than it is sent as, where that would be E0 or D0. The answer
 has the same, with a status and a report for each command.
******************************************************************************/

#define SYNC            0xE0
#define ESCAPE          0xD0

#define STATUS_NORMAL   1
#define STATUS_UNKNOWN  2
#define STATUS_CHECKSUM 3
#define STATUS_OVERFLOW 4
#define REPORT_NORMAL   1
#define REPORT_COUNT    2
#define REPORT_INVALID  3

#define FCA_COINS       2
#define FCA_ANALOG      7
#define FCA_COUNTERS    2
#define FCA_OUTPUTS     6
#define FCA_ANALOG_OUT  4

/* An answer while it is made */
typedef struct answer
{
   UINT8 bytes[0x102];                   /* status in 2, then the reports */
   int length, safe_length;              /* the latter before this command */
   const UINT8 *in;                      /* what is left of the packet, up to the checksum */
   int left;
} answer_t;

static void reset_fca(namco23_io_t *io)
{
   namco23_fca_t *f = &io->fca;
   UINT8 coin_down[2];

   memcpy(coin_down, f->coin_down, sizeof(coin_down));
   memset(f, 0, sizeof(*f));
   memcpy(f->coin_down, coin_down, sizeof(coin_down));
   f->address      = 0xFF;
   f->again[2]     = STATUS_NORMAL;
   f->again_length = 3;
   io->outputs     = 0;
   io->drives      = false;
   io->ready       = false;
}

/* Room for more, or NULL */
static UINT8 *report(answer_t *a, int size, UINT8 what)
{
   UINT8 *at;

   if (a->bytes[2] != STATUS_NORMAL)
      return NULL;
   if (a->length + size >= (int)sizeof(a->bytes))
   {
      a->bytes[2] = STATUS_OVERFLOW;
      a->length   = a->safe_length;
      return NULL;
   }
   at         = &a->bytes[a->length];
   at[0]      = what;
   a->length += size;
   return at;
}

/* Parameters, or NULL if there are not enough */
static const UINT8 *take(answer_t *a, int size)
{
   const UINT8 *at = a->in;

   if (size > a->left)
   {
      report(a, 1, REPORT_COUNT);
      a->left = 0;
      return NULL;
   }
   a->in   += size;
   a->left -= size;
   return at;
}

/* As many values of 16 bits as are asked for */
static void report_values(answer_t *a, const UINT16 *values, int most, UINT16 mask)
{
   const UINT8 *p = take(a, 1);
   UINT8 *to;
   int i;

   if (!p)
      return;
   if (p[0] > most)
   {
      report(a, 1, REPORT_INVALID);
      return;
   }
   to = report(a, 1 + 2 * p[0], REPORT_NORMAL);
   for (i = 0; to && i < p[0]; i++)
   {
      to[1 + 2 * i] = (UINT8)((values[i] & mask) >> 8);
      to[2 + 2 * i] = (UINT8)values[i];
   }
}

static void run_fca_command(namco23_io_t *io, answer_t *a)
{
   static const char id[]            = "namco ltd.;FCA-1;Ver1.00;JPN,Multipurpose + Rotary Encoder";
   static const UINT8 features[]     =
   {
      0x01, 1, 16, 0, 0x02, FCA_COINS, 0, 0, 0x03, FCA_ANALOG, 0, 0, 0x04, FCA_COUNTERS, 0, 0,
      0x12, FCA_OUTPUTS, 0, 0, 0x13, FCA_ANALOG_OUT, 0, 0, 0x00
   };
   static const UINT8 program_date[] = { 0x19, 0x98, 0x04, 0x01, 0x03, 0x12, 0x00, 0x00 };
   namco23_fca_t *f                  = &io->fca;
   const UINT32 s                    = io->controls.switches;
   const UINT8 command               = a->in[0];
   const UINT8 *p;
   UINT8 *to;
   int i;

   a->in++;
   a->left--;
   switch (command)
   {
      case 0xF0:                         /* reset, with no answer */
         p = take(a, 1);
         if (p && p[0] == 0xD9)
         {
            reset_fca(io);
            a->length = 3;
            a->left   = 0;
         }
         break;
      case 0xF1:                         /* the address */
         p = take(a, 1);
         if (p && f->address == 0xFF && report(a, 1, REPORT_NORMAL))
            f->address = p[0];
         break;
      case 0x10:                         /* who it is */
         to = report(a, 1 + (int)sizeof(id), REPORT_NORMAL);
         if (to)
            memcpy(&to[1], id, sizeof(id));
         break;
      case 0x11: case 0x12: case 0x13:   /* versions */
         to = report(a, 2, REPORT_NORMAL);
         if (to)
            to[1] = command == 0x11 ? 0x13 : command == 0x12 ? 0x30 : 0x10;
         break;
      case 0x14:                         /* what it has */
         to = report(a, 1 + (int)sizeof(features), REPORT_NORMAL);
         if (to)
            memcpy(&to[1], features, sizeof(features));
         break;
      case 0x15:                         /* who the other one is */
         for (i = 0; i < a->left && a->in[i]; i++)
            ;
         if (take(a, i + 1))
            report(a, 1, REPORT_NORMAL);
         break;
      case 0x20:                         /* the switches */
         p = take(a, 2);
         if (!p)
            break;
         if (p[0] > 1 || p[1] > 2)
         {
            report(a, 1, REPORT_INVALID);
            break;
         }
         to = report(a, 2 + p[0] * p[1], REPORT_NORMAL);
         if (!to)
            break;
         to[1] = s & NAMCO23_SW_TEST ? 0x80 : 0;
         if (p[0] && p[1])
            to[2] = (UINT8)((s & NAMCO23_SW_START1 ? 0x02 : 0) | (s & NAMCO23_SW_CAST ? 0x04 : 0)
               | (s & NAMCO23_SW_DOWN ? 0x10 : 0) | (s & NAMCO23_SW_UP ? 0x20 : 0) | (s & NAMCO23_SW_SERVICE ? 0x40 : 0));
         if (p[0] && p[1] == 2)
            to[3] = (UINT8)((s & NAMCO23_SW_VIEW ? 0x02 : 0) | (s & NAMCO23_SW_START2 ? 0x01 : 0));
         break;
      case 0x21:
         report_values(a, f->coins, FCA_COINS, 0x3FFF);
         break;
      case 0x22:
         report_values(a, io->controls.analog, FCA_ANALOG, 0xFFFF);
         break;
      case 0x23:
         report_values(a, io->controls.counters, FCA_COUNTERS, 0xFFFF);
         break;
      case 0x2F:                         /* the last answer again */
         memcpy(a->bytes, f->again, sizeof(a->bytes));
         a->length = f->again_length;
         break;
      case 0x30: case 0x35:              /* coins are taken or added */
         p = take(a, 3);
         if (!p)
            break;
         i = p[0] - 1;
         if (i < 0 || i >= FCA_COINS)
            report(a, 1, REPORT_INVALID);
         else if (report(a, 1, REPORT_NORMAL))
         {
            const unsigned amount = (unsigned)(p[1] << 8) | p[2];
            if (command == 0x35)
               f->coins[i] = (UINT16)((f->coins[i] + amount) & 0x3FFF);
            else
               f->coins[i] = (UINT16)(f->coins[i] < amount ? 0 : f->coins[i] - amount);
         }
         break;
      case 0x32:                         /* outputs, as bytes */
         p = take(a, 1);
         i = p ? p[0] : 0;
         if (p)
            p = take(a, i);
         if (!p)
            break;
         if (i > 1)
            report(a, 1, REPORT_INVALID);
         else if (report(a, 1, REPORT_NORMAL) && i)
            io->outputs = p[0] & 0xFC;
         break;
      case 0x33:                         /* analog ones, which nothing is connected to */
         p = take(a, 1);
         i = p ? p[0] : 0;
         if (p && take(a, 2 * i))
            report(a, 1, i > FCA_ANALOG_OUT ? REPORT_INVALID : REPORT_NORMAL);
         break;
      case 0x37:                         /* one byte of outputs */
         p = take(a, 2);
         if (!p)
            break;
         if (p[0] != 1)
            report(a, 1, REPORT_INVALID);
         else if (report(a, 1, REPORT_NORMAL))
            io->outputs = p[1] & 0xFC;
         break;
      case 0x38:                         /* or one of them: off, on, the other way */
         p = take(a, 2);
         if (!p)
            break;
         if (p[0] >= FCA_OUTPUTS || p[1] > 2)
            report(a, 1, REPORT_INVALID);
         else if (report(a, 1, REPORT_NORMAL))
         {
            const UINT16 bit = (UINT16)(0x80 >> p[0]);
            if (p[1] == 2)
               io->outputs ^= bit;
            else
               io->outputs  = (UINT16)(p[1] ? io->outputs | bit : io->outputs & ~bit);
         }
         break;
      case 0x70:                         /* Namco's own */
         p = take(a, 1);
         if (!p)
            break;
         switch (p[0])
         {
            case 0x02:                   /* when its program was made */
               to = report(a, 1 + (int)sizeof(program_date), REPORT_NORMAL);
               if (to)
                  memcpy(&to[1], program_date, sizeof(program_date));
               break;
            case 0x04:
               to = report(a, 3, REPORT_NORMAL);
               if (to)
               {
                  to[1] = 0xFF;
                  to[2] = 0xFF;
               }
               break;
            case 0x18:
               to = take(a, 4) ? report(a, 2, REPORT_NORMAL) : NULL;
               if (to)
                  to[1] = 1;
               break;
            default:
               a->bytes[2] = STATUS_UNKNOWN;
               break;
         }
         break;
      default:
         a->bytes[2] = STATUS_UNKNOWN;
         break;
   }
}

static UINT8 add_up(const UINT8 *bytes, int count)
{
   unsigned sum = 0;

   while (count-- > 0)
      sum += *bytes++;
   return (UINT8)sum;
}

static void answer_packet(namco23_io_t *io)
{
   namco23_fca_t *f = &io->fca;
   const int length = f->in_length;
   answer_t a;
   int i;

   memset(&a, 0, sizeof(a));
   f->wire_length   = 0;
   f->wire_position = 0;
   io->drives       = false;
   if (length < 4 || (f->in[0] != 0xFF && f->in[0] != f->address))
      return;
   a.length = 3;
   if (f->in[length - 1] != add_up(f->in, length - 1))
   {
      if (f->in[0] == 0xFF)
         return;
      a.bytes[2] = STATUS_CHECKSUM;
   }
   else
   {
      a.bytes[2] = STATUS_NORMAL;
      a.in       = &f->in[2];
      a.left     = length - 3;
      while (a.bytes[2] == STATUS_NORMAL && a.left > 0)
      {
         a.safe_length = a.length;
         run_fca_command(io, &a);
      }
      if (a.length == 3 && a.bytes[2] == STATUS_NORMAL)
         return;                         /* there is nothing to be said */
      memcpy(f->again, a.bytes, sizeof(f->again));
      f->again_length = (UINT16)a.length;
   }
   a.bytes[1]        = (UINT8)(a.length - 1);
   a.bytes[a.length] = add_up(a.bytes, a.length);
   a.length++;
   f->wire[f->wire_length++] = SYNC;
   for (i = 0; i < a.length; i++)
   {
      UINT8 byte = a.bytes[i];
      if (byte == SYNC || byte == ESCAPE)
      {
         f->wire[f->wire_length++] = ESCAPE;
         byte--;
      }
      f->wire[f->wire_length++] = byte;
   }
   f->bits = 10;
}

static void receive_fca(namco23_io_t *io, UINT8 data)
{
   namco23_fca_t *f = &io->fca;

   if (data == SYNC)
   {
      f->in_length    = 0;
      f->synchronized = true;
      f->escaped      = false;
      return;
   }
   if (!f->synchronized)
      return;
   if (data == ESCAPE)
   {
      f->escaped = true;
      return;
   }
   f->in[f->in_length++] = (UINT8)(data + f->escaped);
   f->escaped            = false;
   if (f->in_length >= 2 && f->in_length == f->in[1] + 2)
   {
      f->synchronized = false;
      answer_packet(io);
      f->in_length    = 0;
   }
   else if (f->in_length == sizeof(f->in))
   {
      f->synchronized = false;
      f->in_length    = 0;
   }
}

/* An answer starts 10 bits after the packet, and a byte has 10 */
static void run_fca(namco23_io_t *io, int bits)
{
   namco23_fca_t *f = &io->fca;

   while (bits > 0 && f->wire_position < f->wire_length)
   {
      const int step = MIN(bits, f->bits);

      f->bits = (INT16)(f->bits - step);
      bits   -= step;
      if (f->bits > 0)
         return;
      f->bits = 10;
      if (!io->drives)
      {
         io->drives = true;
         continue;
      }
      io->send(io->object, f->wire[f->wire_position++]);
      if (f->wire_position == f->wire_length)
      {
         f->wire_position = 0;
         f->wire_length   = 0;
         io->drives       = false;
         io->ready        = true;
      }
   }
}

/******************************************************************************
 Interface
******************************************************************************/

void namco23_io_init(namco23_io_t *io, enum namco23_board board, const UINT8 *rom,
      void *object, void (*send)(void *object, UINT8 data))
{
   memset(io, 0, sizeof(*io));
   io->board               = board;
   io->object              = object;
   io->send                = send;
   bus_init(&io->bus, io);
   io->bus.read8           = io_read8;
   io->bus.write8          = io_write8;
   io->pins.object         = io;
   io->pins.read_port      = read_port;
   io->pins.write_port     = write_port;
   io->pins.read_analog    = read_analog;
   io->pins.serial_out     = serial_out;
   io->pins.serial_clocked = serial_clocked;
   h83334_init(&io->cpu, &io->bus, &io->pins, rom, NAMCO23_IO_ROM);
   h83334_skip_idle(&io->cpu, io_steady);
}

void namco23_io_reset(namco23_io_t *io)
{
   memset(io->ram, 0, sizeof(io->ram));
   io->outputs    = 0;
   io->counted[0] = 0;
   io->counted[1] = 0;
   io->lamps      = 0;
   io->drives     = false;
   io->ready      = false;
   if (io->board == NAMCO23_BOARD_FCA1)
      reset_fca(io);
   else if (io->board != NAMCO23_BOARD_NONE)
      h83334_reset(&io->cpu);
}

void namco23_io_set_controls(namco23_io_t *io, const namco23_controls_t *controls)
{
   namco23_fca_t *f = &io->fca;
   int i;

   io->controls = *controls;
   for (i = 0; i < FCA_COINS; i++)
   {
      const UINT8 down = (controls->switches & (i ? NAMCO23_SW_COIN2 : NAMCO23_SW_COIN1)) != 0;
      if (down && !f->coin_down[i])
         f->coins[i] = (f->coins[i] + 1) & 0x3FFF;
      f->coin_down[i] = down;
   }
}

int namco23_io_run(namco23_io_t *io, int time)
{
   if (io->board == NAMCO23_BOARD_FCA1)
      run_fca(io, time);
   else if (io->board != NAMCO23_BOARD_NONE)
      return h83334_run(&io->cpu, time);
   return time;
}

void namco23_io_receive(namco23_io_t *io, UINT8 data)
{
   if (io->board == NAMCO23_BOARD_FCA1)
      receive_fca(io, data);
   else if (io->board != NAMCO23_BOARD_NONE && !io->drives)
      h83334_serial_in(&io->cpu, 0, data);
}

void namco23_io_save_state(const namco23_io_t *io, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 23 I/O", "");
   blockfile_write(file, io, offsetof(namco23_io_t, cpu));
   h83334_save_state(&io->cpu, file, "Namco System 23 I/O CPU");
}

void namco23_io_load_state(namco23_io_t *io, blockfile_t *file)
{
   namco23_fca_t *f = &io->fca;

   if (blockfile_find_block(file, "Namco System 23 I/O"))
      blockfile_read(file, io, offsetof(namco23_io_t, cpu));
   h83334_load_state(&io->cpu, file, "Namco System 23 I/O CPU");
   /* nothing in a state that is damaged leads out of these */
   f->in_length     = MIN(f->in_length, sizeof(f->in) - 1);
   f->again_length  = MIN(f->again_length, sizeof(f->again) - 1);
   f->wire_length   = MIN(f->wire_length, sizeof(f->wire));
   f->wire_position = MIN(f->wire_position, f->wire_length);
}
