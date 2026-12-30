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
 * Namco23Wheel.h
 *
 * The STR board of Race On!, for the motor of its steering wheel, and the serial port that the main CPU has it on, a
 * 6850. The program of the board, for an MB90242A, does not run: its sums are done here, with the tables that are in
 * its ROM.
 *
 * The game sends FF FF and 8 bytes: where the middle of the wheel is, the low byte first, a spring to there, a damper
 * and a push for a tenth of a second, each with a 0 behind it. It gets back H and where the wheel is, the high byte
 * first. An output of the I/O board is the power line. The board tests itself when that is on for the first time, and
 * then says E00. Later it says C01 when it goes on and C06 when it goes off, each twice.
 *
 * Every 8192 cycles it adds up the spring and the damper, each by a table for how strong it is and one for where the
 * wheel is or how fast it turns, and the push. The unit of the CPU that does so drops 12 bits of the sum. That it is
 * 12, and that the line has 9600 bits a second, is not certain.
 *
 * Based on Supermodel's NamcoSTR.
 */

#ifndef INCLUDED_NAMCO23WHEEL_H
#define INCLUDED_NAMCO23WHEEL_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAMCO23_WHEEL_ROM     0x80000
#define NAMCO23_WHEEL_CLOCK   32000000
#define NAMCO23_WHEEL_BITS    9600        /* a second, of the serial line */
#define NAMCO23_WHEEL_FORCE   0xBC        /* the most */
#define NAMCO23_WHEEL_REPLIES 64          /* bytes that wait, a power of 2 */

/* All of it is the state */
typedef struct namco23_wheel_state
{
   /* The 6850 */
   UINT8 control;
   UINT8 received, is_full;
   UINT8 transmit, is_empty;
   UINT8 shifted, is_shifting;            /* what is on the line */
   UINT8 unused;
   INT32 bits_left;                       /* of that */

   /* The board */
   UINT8 mode;
   UINT8 power;
   UINT8 k, d;                            /* the spring and the damper */
   INT32 r, last_r;                       /* the push */
   INT32 push_ticks;                      /* since it began */
   INT32 test_ticks;
   INT32 middle;
   UINT8 message[8];
   UINT32 marks, message_size;            /* FFs before it, and what is there of it */
   UINT8 replies[NAMCO23_WHEEL_REPLIES];
   UINT32 first_reply, num_replies;
   INT32 reply_bits;                      /* since the last one, a byte's at most */

   INT32 cycles;                          /* since the last tick */
   INT32 wheel, wheel_step, wheel_ticks;  /* 65536ths of where it is, and of a tick, and the ticks to where it goes */
   INT32 last_position, moved;
   INT32 speed, speed_ticks;
   INT32 force_sum, force_ticks;

   INT32 bit_credit, cycle_credit;        /* parts of them that are left, for who runs it */
} namco23_wheel_state_t;

typedef struct namco23_wheel
{
   namco23_wheel_state_t state;
   const UINT8 *rom;                      /* NULL: there is no board */
} namco23_wheel_t;

void namco23_wheel_reset(namco23_wheel_t *wheel);

/* The registers: 0 the control or the status, 1 the data */
UINT8 namco23_wheel_read(namco23_wheel_t *wheel, unsigned reg);
void namco23_wheel_write(namco23_wheel_t *wheel, unsigned reg, UINT8 data);
bool namco23_wheel_irq(const namco23_wheel_t *wheel);

/* Where the wheel is to be in a frame: 0 to 3FF, with 3FF to the right */
void namco23_wheel_turn(namco23_wheel_t *wheel, int position);

/* @bits: of the serial line. @cycles: of the board. @power: its power line. */
void namco23_wheel_run(namco23_wheel_t *wheel, int bits, int cycles, bool power);

/* Of the motor since the last call, to the right if it is above 0 */
int namco23_wheel_take_force(namco23_wheel_t *wheel);

void namco23_wheel_save_state(const namco23_wheel_t *wheel, blockfile_t *file);
/* Resets it if there is none */
void namco23_wheel_load_state(namco23_wheel_t *wheel, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO23WHEEL_H */
