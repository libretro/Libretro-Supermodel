/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011-2021 Bart Trzynadlowski, Nik Henson, Ian Curtis,
 **                     Harry Tuttle, and Spindizzi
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
 * DriveBoard.h
 *
 * The drive boards: force feedback for the wheel (Scud Race, Daytona 2, the
 * Sega Rally 2 and Le Mans 24 cabinets with it), for the joystick (Star Wars
 * Trilogy), the simulated one of Ski Champ, and the billboard of the twin
 * cabinets, which is the same hardware driving 7-segment digits.
 */

#ifndef INCLUDED_DRIVEBOARD_H
#define INCLUDED_DRIVEBOARD_H

#include <boolean.h>
#include <retro_atomic.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "CPU/Z80/Z80.h"
#include "Types.h"
#include "Z80CTC.h"

#ifdef __cplusplus
extern "C" {
#endif

enum drive_board_type
{
   DRIVE_BOARD_TYPE_NONE = 0,   /* nothing attached */
   DRIVE_BOARD_TYPE_WHEEL,
   DRIVE_BOARD_TYPE_JOYSTICK,
   DRIVE_BOARD_TYPE_SKI,
   DRIVE_BOARD_TYPE_BILLBOARD,
   DRIVE_BOARD_TYPE_DIRECT_WHEEL   /* a wheel with the motor of Indy 500's instead of a servo board: Le Mans 24 */
};

/* The CRC of the program for that, EPR-18261, all of 64 KB */
#define DRIVE_BOARD_DIRECT_CRC 0x0C7FAC58

/* The wheel and the ski poles have the first axis only */
enum { DRIVE_AXIS_X = 0, DRIVE_AXIS_Y };

enum drive_effect
{
   DRIVE_EFFECT_STOP = -1,
   DRIVE_EFFECT_CONSTANT_FORCE,   /* force is -1 (left, up) to 1 */
   DRIVE_EFFECT_SELF_CENTER,      /* this and the next ones: force is 0 to 1 */
   DRIVE_EFFECT_FRICTION,
   DRIVE_EFFECT_VIBRATE
};

/* What a board needs of the machine around it. Called from the thread that
 * runs the board, which may be its own. */
typedef struct drive_board_host
{
   void *object;
   UINT8 (*position)(void *object, unsigned axis);   /* 0x80 is the centre */
   void  (*effect)(void *object, unsigned axis, int effect, float force);
   void  (*digit)(void *object, unsigned index, UINT8 data);   /* billboard: 0 to 3 the digits, 4 the lamps */
} drive_board_host_t;

#define DRIVE_BOARD_MAX_PENDING_COMMANDS  16
#define DRIVE_BOARD_COMMAND_RING_SIZE     256   /* larger, so that the writer stays clear of what is being read */

typedef struct drive_board
{
   z80_t z80;
   bus_t bus;                    /* the Z80's */
   z80ctc_t ctc;
   drive_board_host_t host;

   const UINT8 *rom;             /* 36 KB program */
   UINT8 *ram;                   /* 8 KB */
   UINT8 *dummy_rom;

   /* Commands written by the main board, each shown to the Z80 for a whole
    * frame: the drive board runs its frame in one go, in its own thread when
    * multi-threaded, and a command changing during it could be seen for
    * fewer NMIs than the program needs to take it (Scud Race's: 4) */
   retro_atomic_int_t commands[DRIVE_BOARD_COMMAND_RING_SIZE];
   retro_atomic_int_t commands_written;   /* belongs to the main board's thread */
   int commands_read;                     /* belongs to the drive board's thread */

   int type;
   UINT16 adc_port_read;         /* ADC port currently reading from (2 bytes in save states) */
   int nmi_timer;                /* cycles remaining until the next CTC-driven NMI */
   float z80_clock;              /* MHz */

   bool force_feedback;          /* settings, taken at reset */
   unsigned strength;

   /* These are 1 byte each in save states */
   UINT8 attached;               /* there is a board, to be emulated */
   UINT8 disabled;               /* emulation is off until the next reset (e.g. after an incompatible state) */
   UINT8 simulated;              /* rather than emulated */
   UINT8 initialized;            /* the board has finished its initialization */
   UINT8 allow_interrupts;
   UINT8 allow_nmi;
   UINT8 z80_nmi;
   UINT8 data_sent;              /* command of the main board the Z80 sees */
   UINT8 data_received;          /* reply to the main board */
   UINT8 last_command;
   UINT8 dip1, dip2;

   /* Simulation */
   UINT8 init_state;
   UINT8 status_flags;
   UINT8 board_mode;
   UINT8 read_mode;
   UINT8 wheel_center;
   UINT8 cockpit_center;
   UINT8 echo_val;

   /* Wheel and joystick */
   UINT8 seg1_digit1, seg1_digit2;   /* 7-segment displays on the board */
   UINT8 seg2_digit1, seg2_digit2;
   UINT8 adc_port_bit;           /* its bit number */
   UINT8 port42_out;             /* last values sent to the Z80's ports: encoder motor data, */
   UINT8 port45_out;             /* up-down motor data (joystick), */
   UINT8 port46_out;             /* encoder motor control */
   UINT8 prev42_out, prev45_out, prev46_out;
   UINT8 uncenter_val1;          /* vibration: servo board sub-registers FC 0 (low nibble) and 1 (high), */
   UINT8 uncenter_val2;          /* 2 and 3 */
   UINT8 servo_gain;             /* servo board torque gain (register FB), 0-127 */
   INT8  const_force;            /* torque, before the gain */
   UINT8 vibrate;                /* vibration, before the gain */
   INT8  last_const_force;       /* last commands sent */
   INT8  last_const_force_y;
   UINT8 last_self_center;
   UINT8 last_friction;
   UINT8 last_vibrate;
} drive_board_t;

/* A board of @type with the Z80 program @rom, which the ski board does not
 * use. DRIVE_BOARD_TYPE_NONE gives one that says it is not attached. False if
 * there is no memory. */
bool  drive_board_init(drive_board_t *board, int type, const UINT8 *rom, const drive_board_host_t *host);
void  drive_board_free(drive_board_t *board);

/* For the next reset: whether there is force feedback at all (without, the
 * board is off), and its strength 1 to 8, which goes into the DIP switches */
void  drive_board_configure(drive_board_t *board, bool force_feedback, unsigned strength);
void  drive_board_reset(drive_board_t *board);

/* The main board's side */
UINT8 drive_board_read(drive_board_t *board);
void  drive_board_write(drive_board_t *board, UINT8 data);

/* The power of a motor without a servo board, 0 to DRIVE_BOARD_FULL_POWER, from what is written to its port */
#define DRIVE_BOARD_FULL_POWER 63
int   drive_board_motor_power(UINT8 port);

void  drive_board_run_frame(drive_board_t *board);

void  drive_board_save_state(drive_board_t *board, blockfile_t *file);
void  drive_board_load_state(drive_board_t *board, blockfile_t *file);

#define drive_board_attached(board)     ((board)->attached != 0)
#define drive_board_simulated(board)    ((board)->simulated != 0)

/* Strength of the force feedback from the DIP switches, 1 to 8; 0 for the
 * boards that have none to set */
unsigned drive_board_force_feedback_strength(const drive_board_t *board);
void     drive_board_set_force_feedback_strength(drive_board_t *board, unsigned strength);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_DRIVEBOARD_H */
