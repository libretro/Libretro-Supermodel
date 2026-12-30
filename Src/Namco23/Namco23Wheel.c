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
 * Namco23Wheel.c
 *
 * See Namco23Wheel.h
 */

#include <stdlib.h>
#include <string.h>

#include <retro_miscellaneous.h>

#include "Namco23Wheel.h"

#define BYTE_BITS     10                  /* with the start and the stop */
#define TICK_CYCLES   8192
#define FRAME_TICKS   65
#define TEST_TICKS    3906                /* a second: not measured */
#define PUSH_TICKS    0x182
#define PUSH_AMOUNT   0x980
#define SPEED_TICKS   15

/* In the ROM. The first two have entries before them. */
#define TABLE_POSITION 0x1816
#define TABLE_SPEED    0x1C16
#define TABLE_K        0x1E16
#define TABLE_D        0x2016
#define TABLE_R        0x2216

enum
{
   MODE_WAITS = 0,                        /* it had no power yet */
   MODE_TESTS,
   MODE_TESTED,
   MODE_OFF,
   MODE_ON
};

/******************************************************************************
 The 6850
******************************************************************************/

static void reset_port(namco23_wheel_state_t *s)
{
   s->control     = 0;
   s->received    = 0;
   s->is_full     = false;
   s->transmit    = 0;
   s->is_empty    = true;
   s->shifted     = 0;
   s->is_shifting = false;
   s->bits_left   = 0;
}

bool namco23_wheel_irq(const namco23_wheel_t *wheel)
{
   const namco23_wheel_state_t *s = &wheel->state;
   return ((s->control & 0x80) && s->is_full) || ((s->control & 0x60) == 0x20 && s->is_empty);
}

UINT8 namco23_wheel_read(namco23_wheel_t *wheel, unsigned reg)
{
   namco23_wheel_state_t *s = &wheel->state;

   if (!reg)
      return (UINT8)((s->is_full ? 1 : 0) | (s->is_empty ? 2 : 0) | (namco23_wheel_irq(wheel) ? 0x80 : 0));
   s->is_full = false;
   return s->received;
}

void namco23_wheel_write(namco23_wheel_t *wheel, unsigned reg, UINT8 data)
{
   namco23_wheel_state_t *s = &wheel->state;

   if (reg)
   {
      s->transmit = data;
      s->is_empty = false;
      return;
   }
   if ((data & 3) == 3)
      reset_port(s);
   s->control = data;
}

/******************************************************************************
 The board
******************************************************************************/

static int read_table(const namco23_wheel_t *wheel, int table, int index)
{
   const UINT8 *entry = &wheel->rom[table + 2 * index];
   return (INT16)(entry[0] | entry[1] << 8);
}

static void reply(namco23_wheel_state_t *s, UINT8 data)
{
   if (s->num_replies < NAMCO23_WHEEL_REPLIES)
      s->replies[(s->first_reply + s->num_replies++) & (NAMCO23_WHEEL_REPLIES - 1)] = data;
}

static void say(namco23_wheel_state_t *s, const char *code)
{
   unsigned i;

   for (i = 0; i < 6; i++)
      reply(s, (UINT8)code[i % 3]);
}

static void clear_command(namco23_wheel_state_t *s)
{
   s->middle = 0x1FF;
   s->k      = 0;
   s->d      = 0;
   s->r      = 0;
}

static void take_message(namco23_wheel_state_t *s)
{
   const int middle   = s->message[0] | s->message[1] << 8;
   const int position = s->wheel >> 16;

   /* One too far from the last is a mistake */
   if (abs(middle - s->middle) < 0x70)
      s->middle = middle;
   s->k         = s->message[2];
   s->d         = s->message[4];
   s->r         = (INT8)s->message[6];
   reply(s, 'H');
   reply(s, (UINT8)(position >> 8));
   reply(s, (UINT8)position);
}

static void receive(namco23_wheel_state_t *s, UINT8 data)
{
   if (s->marks < 2)
   {
      s->marks        = data == 0xFF ? s->marks + 1 : 0;
      s->message_size = 0;
      return;
   }
   s->message[s->message_size++ & 7] = data;
   if (s->message_size < 8)
      return;
   take_message(s);
   s->marks           = 0;
}

static void change_mode(namco23_wheel_state_t *s)
{
   switch (s->mode)
   {
      case MODE_WAITS:
         if (s->power)
         {
            s->mode       = MODE_TESTS;
            s->test_ticks = TEST_TICKS;
         }
         break;
      case MODE_TESTS:
         if (--s->test_ticks <= 0)
         {
            say(s, "E00");
            s->mode       = MODE_TESTED;
         }
         break;
      case MODE_OFF:
         if (s->power)
         {
            say(s, "C01");
            s->mode       = MODE_ON;
         }
         break;
      default:
         if (!s->power)
         {
            say(s, "C06");
            clear_command(s);
            s->mode       = MODE_OFF;
         }
         break;
   }
}

/* How far it goes in some ticks. The speed follows that by a quarter of the way each time. */
static void measure_speed(namco23_wheel_state_t *s, int position)
{
   if (--s->speed_ticks > 0)
      s->moved     += position - s->last_position;
   else
   {
      const int moved = abs(s->moved) == 1 ? 0 : s->moved;
      s->speed       += (63 * moved - s->speed) >> 2;
      s->moved        = 0;
      s->speed_ticks  = SPEED_TICKS;
   }
   s->last_position = position;
}

static int add_forces(namco23_wheel_t *wheel, int position)
{
   namco23_wheel_state_t *s = &wheel->state;
   const int push           = read_table(wheel, TABLE_R, s->r & 0xFF);
   const int away           = MAX(-0x200, MIN(0x1FF, position - s->middle)) >> 1;
   const int speed          = MAX(-0x400, MIN(0x3FF, s->speed)) >> 2;
   INT64 sum                = 0;

   /* A push to the other side is a new one */
   if (!((s->r > 0 && s->last_r >= 0) || (s->r < 0 && s->last_r < 0)))
      s->push_ticks = 0;
   s->last_r        = s->r;
   if (s->push_ticks < PUSH_TICKS)
   {
      s->push_ticks++;
      sum           = (INT64)push * PUSH_AMOUNT;
   }
   else
   {
      s->r          = 0;
      s->last_r     = 0;
   }
   if (!s->k && !s->d && !s->r)
      return 0;
   sum += (INT64)read_table(wheel, TABLE_K, MIN(s->k, 0x7F)) * read_table(wheel, TABLE_POSITION, away);
   sum += (INT64)read_table(wheel, TABLE_D, MIN(s->d, 0x7F)) * read_table(wheel, TABLE_SPEED, speed);
   sum  = (sum + 0x800) >> 12;
   sum  = MAX(-0x8000, MIN(0x7FFF, sum)) >> 6;
   return (int)MAX(-NAMCO23_WHEEL_FORCE, MIN(NAMCO23_WHEEL_FORCE, sum));
}

static void run_tick(namco23_wheel_t *wheel)
{
   namco23_wheel_state_t *s = &wheel->state;
   int position;

   change_mode(s);
   if (s->wheel_ticks > 0)
   {
      s->wheel += s->wheel_step;
      s->wheel_ticks--;
   }
   position       = s->wheel >> 16;
   measure_speed(s, position);
   if (s->mode == MODE_ON)
      s->force_sum += add_forces(wheel, position);
   s->force_ticks++;
}

void namco23_wheel_turn(namco23_wheel_t *wheel, int position)
{
   namco23_wheel_state_t *s = &wheel->state;

   /* The half is lost by the division at most */
   s->wheel_step  = (MAX(0, MIN(0x3FF, position)) * 0x10000 + 0x8000 - s->wheel) / FRAME_TICKS;
   s->wheel_ticks = FRAME_TICKS;
}

void namco23_wheel_run(namco23_wheel_t *wheel, int bits, int cycles, bool power)
{
   namco23_wheel_state_t *s = &wheel->state;

   if (s->is_shifting && (s->bits_left -= bits) <= 0)
   {
      s->is_shifting = false;
      receive(s, s->shifted);
   }
   if (!s->is_shifting && !s->is_empty)
   {
      s->shifted     = s->transmit;
      s->is_empty    = true;
      s->is_shifting = true;
      s->bits_left   = BYTE_BITS;
   }

   /* The next one waits until the last was read */
   s->reply_bits     = MIN(s->reply_bits + bits, BYTE_BITS);
   if (s->reply_bits == BYTE_BITS && s->num_replies && !s->is_full)
   {
      s->received    = s->replies[s->first_reply];
      s->is_full     = true;
      s->first_reply = (s->first_reply + 1) & (NAMCO23_WHEEL_REPLIES - 1);
      s->num_replies--;
      s->reply_bits  = 0;
   }

   s->power          = power;
   for (s->cycles += cycles; s->cycles >= TICK_CYCLES; s->cycles -= TICK_CYCLES)
      run_tick(wheel);
}

int namco23_wheel_take_force(namco23_wheel_t *wheel)
{
   namco23_wheel_state_t *s = &wheel->state;
   const int force          = s->force_ticks ? s->force_sum / s->force_ticks : 0;

   s->force_sum   = 0;
   s->force_ticks = 0;
   return force;
}

/******************************************************************************
 Reset and states
******************************************************************************/

void namco23_wheel_reset(namco23_wheel_t *wheel)
{
   namco23_wheel_state_t *s = &wheel->state;

   memset(s, 0, sizeof(*s));
   reset_port(s);
   clear_command(s);
   s->wheel         = 0x200 * 0x10000 + 0x8000;
   s->last_position = 0x200;
   s->speed_ticks   = SPEED_TICKS;
}

void namco23_wheel_save_state(const namco23_wheel_t *wheel, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 23 Wheel", "");
   blockfile_write(file, &wheel->state, sizeof(wheel->state));
}

void namco23_wheel_load_state(namco23_wheel_t *wheel, blockfile_t *file)
{
   namco23_wheel_state_t *s = &wheel->state;

   namco23_wheel_reset(wheel);
   if (!blockfile_find_block(file, "Namco System 23 Wheel"))
      return;
   blockfile_read(file, s, sizeof(*s));
   /* It could come from elsewhere */
   s->first_reply  &= NAMCO23_WHEEL_REPLIES - 1;
   s->num_replies   = MIN(s->num_replies, NAMCO23_WHEEL_REPLIES);
   s->message_size &= 7;
   s->cycles        = MAX(0, MIN(s->cycles, TICK_CYCLES - 1));
   s->wheel         = MAX(0, MIN(s->wheel, 0x3FFFFFF));
   s->wheel_step    = 0;
   s->wheel_ticks   = 0;
}
