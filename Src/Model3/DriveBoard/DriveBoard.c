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
 * DriveBoard.c
 *
 * Drive board (force feedback) emulation: the wheel, joystick and ski boards
 * and the billboard.
 *
 * NOTE: Simulation does not yet work for the wheel and the joystick. Drive
 * board ROMs are required.
 *
 * State Management:
 * -----------------
 * - attached: whether the drive board is present for the game and should be
 *   emulated, if possible. It is determined by the type at initialization
 *   and never changes afterwards.
 * - disabled: emulation should not proceed. Force feedback must be completely
 *   halted. This is used only to disable the board due to run-time errors and
 *   must *not* be re-enabled; it must not be used to "temporarily" disable
 *   the board. Only a reset enables emulation and then only if the board is
 *   attached. A valid reason for disabling the board during run-time is e.g.,
 *   if a loaded save state is incompatible (wrong format or because it was
 *   saved while the board was disabled, rendering its state data invalid).
 * - is_disabled(): whether emulation should occur, the combination of
 *   attachment and enabled state.
 * - disable(): stops the motors and sets the disabled flag.
 */

#include <stdlib.h>
#include <string.h>

#include "DriveBoard.h"
#include "OSD/Logger.h"

#define ROM_SIZE 0x9000
#define RAM_SIZE 0x2000  /* Z80 RAM */

#define is_disabled(board)   (!((board)->attached && !(board)->disabled))
#define is_direct(board)     ((board)->type == DRIVE_BOARD_TYPE_DIRECT_WHEEL)
#define is_wheel(board)      ((board)->type == DRIVE_BOARD_TYPE_WHEEL || is_direct(board))
#define is_joystick(board)   ((board)->type == DRIVE_BOARD_TYPE_JOYSTICK)

/*
 * Force feedback
 */

static void send(drive_board_t *board, unsigned axis, int effect, float force)
{
   if (board->host.effect && (board->force_feedback || effect == DRIVE_EFFECT_STOP))
      board->host.effect(board->host.object, axis, effect, force);
}

static UINT8 position(const drive_board_t *board, unsigned axis)
{
   return board->host.position ? board->host.position(board->host.object, axis) : 0x80;
}

static void send_stop_all(drive_board_t *board)
{
   send(board, DRIVE_AXIS_X, DRIVE_EFFECT_STOP, 0.0f);
   if (is_joystick(board))
      send(board, DRIVE_AXIS_Y, DRIVE_EFFECT_STOP, 0.0f);
   else
   {
      board->const_force = 0;
      board->vibrate     = 0;
   }
   board->last_const_force   = 0;
   board->last_const_force_y = 0;
   board->last_self_center   = 0;
   board->last_friction      = 0;
   board->last_vibrate       = 0;
}

static void send_constant_force(drive_board_t *board, INT8 val)
{
   if (val == board->last_const_force)
      return;
   send(board, DRIVE_AXIS_X, DRIVE_EFFECT_CONSTANT_FORCE, (float)val / (val >= 0 || is_direct(board) ? 127.0f : 128.0f));
   board->last_const_force = val;
}

static void send_constant_force_y(drive_board_t *board, INT8 val)
{
   if (val == board->last_const_force_y)
      return;
   send(board, DRIVE_AXIS_Y, DRIVE_EFFECT_CONSTANT_FORCE, (float)val / (val >= 0 ? 127.0f : 128.0f));
   board->last_const_force_y = val;
}

static void send_self_center(drive_board_t *board, UINT8 val)
{
   if (val == board->last_self_center)
      return;
   send(board, DRIVE_AXIS_X, DRIVE_EFFECT_SELF_CENTER, (float)val / 255.0f);
   if (is_joystick(board))
      send(board, DRIVE_AXIS_Y, DRIVE_EFFECT_SELF_CENTER, (float)val / 255.0f);
   board->last_self_center = val;
}

static void send_friction(drive_board_t *board, UINT8 val)
{
   if (val == board->last_friction)
      return;
   send(board, DRIVE_AXIS_X, DRIVE_EFFECT_FRICTION, (float)val / 255.0f);
   board->last_friction = val;
}

static void send_vibrate(drive_board_t *board, UINT8 val)
{
   if (val == board->last_vibrate)
      return;
   send(board, DRIVE_AXIS_X, DRIVE_EFFECT_VIBRATE, (float)val / 255.0f);
   board->last_vibrate = val;
}

/* Stops the motors and the emulation, until the next reset */
static void disable(drive_board_t *board)
{
   switch (board->type)
   {
      case DRIVE_BOARD_TYPE_WHEEL:
      case DRIVE_BOARD_TYPE_DIRECT_WHEEL:
      case DRIVE_BOARD_TYPE_JOYSTICK:
         send_stop_all(board);
         break;
      case DRIVE_BOARD_TYPE_SKI:
         send_vibrate(board, 0);
         break;
      default:
         break;
   }
   board->disabled = true;
}

unsigned drive_board_force_feedback_strength(const drive_board_t *board)
{
   if (board->type == DRIVE_BOARD_TYPE_SKI || board->type == DRIVE_BOARD_TYPE_BILLBOARD)
      return 0;
   return ((~(board->dip1 >> (is_direct(board) ? 5 : 2))) & 7) + 1;
}

void drive_board_set_force_feedback_strength(drive_board_t *board, unsigned strength)
{
   if (board->type == DRIVE_BOARD_TYPE_SKI || board->type == DRIVE_BOARD_TYPE_BILLBOARD)
      return;
   if (is_direct(board))
   {
      strength    = strength < 1 ? 1 : strength > 8 ? 8 : strength;
      board->dip1 = (UINT8)(0x1F | (8 - strength) << 5);
      return;
   }
   board->dip1 = (UINT8)((board->dip1 & 0xE3) | (((~(strength - 1)) & 7) << 2));
}

/*
 * The servo board of the wheel and of the joystick
 */

static void wheel_encoder_command(drive_board_t *board)
{
   if (board->prev42_out == board->port42_out && board->prev46_out == board->port46_out)
      return;

   switch (board->port46_out)
   {
      case 0xFB:  /* torque gain */
         if (board->port42_out & 0x80)
            board->servo_gain = board->port42_out & 0x7F;
         break;
      case 0xFC:
         if (board->port42_out & 0x04)
         {
            /* Self-centering */
            if (board->port42_out & 0x80)
               send_self_center(board, 0);
            else
               send_self_center(board, (UINT8)(((board->port42_out & 0x78) >> 3) * 0x10 + 0xF));
         }
         else
         {
            /* Vibration, a nibble at a time into two bytes */
            const UINT8 sub_register = board->port42_out & 0x03;
            const UINT8 nibble       = board->port42_out >> 4;
            UINT8 *param             = (sub_register & 2) ? &board->uncenter_val2 : &board->uncenter_val1;

            if (sub_register & 1)
               *param = (UINT8)((*param & 0x0F) | (nibble << 4));
            else
               *param = (*param & 0xF0) | nibble;
            if (sub_register == 3)
            {
               if (board->uncenter_val1 == 0 || board->uncenter_val2 == 0)
                  board->vibrate = 0;
               else
               {
                  const int strength = ((board->uncenter_val1 >> 1) - 7) * 0x50
                        + ((board->uncenter_val2 >> 1) - 5) * 0x10 + 0xF;
                  board->vibrate = (UINT8)(strength < 0 ? 0 : strength > 0xFF ? 0xFF : strength);
               }
            }
         }
         break;
      case 0xFD:
         break;
      case 0xFE:  /* torque */
         if (board->port42_out > 0x81)
         {
            if (board->port42_out <= 0xC0)
               board->const_force = (INT8)(2 * (0x81 - board->port42_out));
            else
               board->const_force = -0x80;
         }
         else if (board->port42_out < 0x7F)
         {
            if (board->port42_out >= 0x40)
               board->const_force = (INT8)(2 * (0x7F - board->port42_out));
            else
               board->const_force = 0x7F;
         }
         else
            board->const_force = 0;
         break;
      case 0xFF:
         send_stop_all(board);
         break;
      default:
         break;
   }
   board->prev42_out = board->port42_out;
   board->prev46_out = board->port46_out;
}

static void joystick_encoder_command(drive_board_t *board)
{
   const UINT8 x = board->port42_out;
   const UINT8 y = board->port45_out;

   if (board->prev42_out == x && board->prev46_out == board->port46_out && board->prev45_out == y)
      return;

   switch (board->port46_out)
   {
      case 0xEE:
         send_constant_force(board, (INT8)(2 * (x - 0x7f)));
         send_constant_force_y(board, (INT8)(-2 * (y - 0x7f)));
         send_self_center(board, x == 0x7f && y == 0x81 ? 255 : 0);
         break;
      case 0xFF:
         if (x == 0xFF && y == 0xFF)
            send_stop_all(board);
         break;
      case 0xCE:
         if (x == 0x7f && y != 0x81)
            send_constant_force(board, (INT8)(2 * y));
         if (x == 0x7f && y == 0x81)
            send_self_center(board, 255);
         break;
      case 0xEC:
         if (y == 0x81 && x != 0x7f)
            send_constant_force_y(board, (INT8)(2 * x));
         if (x == 0x7f && y == 0x81)
            send_self_center(board, 255);
         break;
      default:    /* 0xCC, 0xDD, 0x00, 0x99: initialization */
         break;
   }
   board->prev42_out = x;
   board->prev46_out = board->port46_out;
   board->prev45_out = y;
}

/*
 * Simulation, when there is no program to run
 */

static UINT8 simulate_start(drive_board_t *board)
{
   switch (board->init_state / 5)
   {
      case 0:  return 0xCF;   /* initiate start */
      case 1:  return 0xCE;
      case 2:  return 0xCD;
      case 3:  return 0xCC;   /* centering wheel */
      default:
         board->initialized = true;
         return 0x80;
   }
}

static UINT8 simulate_read(drive_board_t *board)
{
   if (!board->initialized)
      return simulate_start(board);

   if (board->type == DRIVE_BOARD_TYPE_SKI)
   {
      switch (board->read_mode)
      {
         case 0x0: return board->status_flags++;   /* status flags: incremented every time to bypass the drive board error */
         case 0x1: return board->dip1;
         case 0x4: return 0xFF;                    /* foot sensor: left 0xf0, right 0x0f, both 0xff */
         default:  return 0xFF;
      }
   }
   switch (board->read_mode)
   {
      case 0x0: return board->status_flags;
      case 0x1: return board->dip1;
      case 0x2: return board->dip2;
      case 0x3: return board->wheel_center;
      case 0x4: return 0x80;                          /* cockpit banking center */
      case 0x5: return position(board, DRIVE_AXIS_X); /* wheel position */
      case 0x6: return 0x80;                          /* cockpit banking position */
      case 0x7: return board->echo_val;               /* init status/echo test */
      default:  return 0xFF;
   }
}

static void simulate_write(drive_board_t *board, UINT8 cmd)
{
   const UINT8 type = cmd >> 4;
   const UINT8 val  = cmd & 0xF;

   if (board->type == DRIVE_BOARD_TYPE_SKI)
   {
      switch (type)
      {
         case 0x1:   /* full stop? */
            if (val == 0)
               send_vibrate(board, 0);
            break;
         case 0x4:
            send_vibrate(board, (UINT8)(val * 0x11));
            break;
         case 0xA:   /* only when testing in the service menu */
            if (val == 5)        /* motor test */
               send_vibrate(board, (UINT8)(val * 0x11));
            else if (val == 6)   /* end of it */
               send_vibrate(board, 0);
            break;
         case 0xD:   /* set read mode */
            board->read_mode = val & 0x7;
            break;
         default:    /* 0x0 nothing to do? 0x8; 0xC game state or reset? */
            break;
      }
      return;
   }

   switch (type)
   {
      case 0x1:   /* 0x10-1F Set centering strength */
         send_self_center(board, (UINT8)(val * 0x11));
         break;
      case 0x2:   /* 0x20-2F Friction strength */
         send_friction(board, (UINT8)(val * 0x11));
         break;
      case 0x3:   /* 0x30-3F Uncentering (vibrate) */
         send_vibrate(board, (UINT8)(val * 0x11));
         break;
      case 0x5:   /* 0x50-5F Rotate wheel right */
         send_constant_force(board, (INT8)((val + 1) * 0x5));
         break;
      case 0x6:   /* 0x60-6F Rotate wheel left */
         send_constant_force(board, (INT8)(-(val + 1) * 0x5));
         break;
      case 0x8:   /* 0x80-8F Test Mode */
         switch (val & 0x7)
         {
            case 0: send_stop_all(board);                                 break;  /* 0x80 Stop motor */
            case 1: send_constant_force(board, 20);                       break;  /* 0x81 Roll wheel right */
            case 2: send_constant_force(board, -20);                      break;  /* 0x82 Roll wheel left */
            case 5: board->wheel_center = position(board, DRIVE_AXIS_X);  break;  /* 0x85 Set wheel center position */
            default:                                                      break;  /* clutch, cockpit banking, lamp */
         }
         break;
      case 0xC:   /* 0xC0-CF Set board mode (0xCB = reset board) */
         send_stop_all(board);
         if (val >= 0xB)
         {
            board->initialized = false;
            board->init_state  = 0;
         }
         else
            board->board_mode = val;
         break;
      case 0xD:   /* 0xD0-DF Set read mode */
         board->read_mode = val & 0x7;
         break;
      case 0xF:   /* 0xF0-FF Echo test */
         board->echo_val = val;
         break;
      default:
         /* 0x00-0F Play sequence, 0x40-4F Play power-slide sequence, 0x70-7F Set
          * steering parameters, 0x90-AF no effect seen with Scud Race, 0xB0-BF
          * reserved for the PowerPC to send the cabinet type during
          * initialization, 0xE0-EF invalid */
         break;
   }
}

/*
 * The Z80's memory and ports
 */

static UINT8 drive_read8(void *object, UINT32 addr)
{
   const drive_board_t *board = (const drive_board_t *)object;

   if (board->type == DRIVE_BOARD_TYPE_SKI)
      return 0xFF;
   if (addr < ROM_SIZE)       /* ROM is 0x0000-0x8FFF */
      return board->rom[addr];
   if (addr >= 0xE000)        /* RAM is 0xE000-0xFFFF */
      return board->ram[(addr - 0xE000) & 0x1FFF];
   return 0xFF;
}

static void drive_write8(void *object, UINT32 addr, UINT8 data)
{
   drive_board_t *board = (drive_board_t *)object;

   if (board->type != DRIVE_BOARD_TYPE_SKI && addr >= 0xE000)
      board->ram[(addr - 0xE000) & 0x1FFF] = data;
}

static UINT8 read_adc(const drive_board_t *board, UINT32 port)
{
   if (is_direct(board))
      return board->wheel_center;
   switch (port)
   {
      case 0x24:  /* Y analog axis for joystick */
         if (is_joystick(board))
            return board->initialized ? position(board, DRIVE_AXIS_Y) : 0x80;
         return 0x00;
      case 0x25:  /* steering wheel, X analog axis for joystick. Before the board is
                   * initialized 0x80, so that its centering test does not fail */
         return board->initialized ? position(board, DRIVE_AXIS_X) : 0x80;
      case 0x26:  /* cockpit bank position for deluxe racing cabinets */
         return 0x80;
      default:    /* not connected */
         return is_joystick(board) ? 0x80 : 0x00;
   }
}

static UINT8 drive_io_read8(void *object, UINT32 port)
{
   drive_board_t *board = (drive_board_t *)object;

   if (board->type == DRIVE_BOARD_TYPE_BILLBOARD)
   {
      switch (port)
      {
         case 0x20: return board->dip1;
         case 0x21: return board->data_sent;
         default:   return 0xff;
      }
   }
   if (!is_wheel(board) && !is_joystick(board))
      return 0xff;

   switch (port)
   {
      case 0x20:  /* DIP 1 value */
         return board->dip1;
      case 0x21:  /* DIP 2 value */
         return board->dip2;
      case 0x24:  /* ADC channels 1 to 4, a bit at a time */
      case 0x25:
      case 0x26:
      case 0x27:
         if (port == board->adc_port_read && board->adc_port_bit > 0)
            return (read_adc(board, port) >> --board->adc_port_bit) & 0x01;
         return 0xFF;
      case 0x28:  /* PPC command */
         return board->data_sent;
      case 0x2c:  /* Encoder error reporting (kept at 0x00 for no error) */
         return 0x00;
      default:
         return 0xFF;
   }
}

static void ctc_write(drive_board_t *board, UINT32 port, UINT8 data)
{
   const unsigned channel = port & 3;

   if (port < 0x10 || port > 0x13)   /* 0xF0, 0xF1: watchdog timer */
      return;
   z80ctc_write(&board->ctc, channel, data);
   if (channel != 1)
      return;
   if (z80ctc_running(&board->ctc, channel))
   {
      const unsigned frequency = (unsigned)(board->z80_clock * 1000000.0f);
      const unsigned rate      = z80ctc_frequency(&board->ctc, channel, frequency);
      board->nmi_timer         = (int)(frequency / (rate ? rate : 1));
      board->allow_nmi         = true;
   }
   else
      board->allow_nmi = false;
}

static void drive_io_write8(void *object, UINT32 port, UINT8 data)
{
   drive_board_t *board = (drive_board_t *)object;

   if (board->type == DRIVE_BOARD_TYPE_BILLBOARD)
   {
      switch (port)
      {
         case 0x22:  /* P1 digits 1 and 2, P2 digits 1 and 2, lamps of P1 and P2 */
         case 0x23:
         case 0x24:
         case 0x25:
         case 0x26:
            if (board->host.digit)
               board->host.digit(board->host.object, port - 0x22, data);
            board->data_received = data;
            break;
         case 0x28:
            if (data == 0x03)
               board->allow_interrupts = true;
            break;
         case 0x2e:
            if (data == 0x00)
               board->initialized = true;
            break;
         default:
            break;
      }
      return;
   }

   ctc_write(board, port, data);
   if (!is_wheel(board) && !is_joystick(board))
      return;

   switch (port)
   {
      case 0x20:  /* Left digit of 7-segment display 1 */
         board->seg1_digit1 = data;
         break;
      case 0x21:  /* Right digit of 7-segment display 1 */
         board->seg1_digit2 = data;
         break;
      case 0x22:  /* Left digit of 7-segment display 2 */
         board->seg2_digit1 = data;
         break;
      case 0x23:  /* Right digit of 7-segment display 2 */
         board->seg2_digit2 = data;
         break;
      case 0x24:  /* ADC channel 1 to 4 control */
      case 0x25:
      case 0x26:
      case 0x27:
         board->adc_port_read = (UINT16)port;
         board->adc_port_bit  = 8;
         /* What is read is from here on: the wheel, and nothing is connected to the others. It is kept in a place that
          * only a simulated board would need, and that states have already. */
         if (is_direct(board))
            board->wheel_center = port == 0x24 ? position(board, DRIVE_AXIS_X) : 0x80;
         break;
      case 0x29:  /* Reply for PPC */
         board->data_received = data;
         if (data == (is_wheel(board) ? 0xCC : 0xCB))
            board->initialized = true;
         break;
      case 0x2a:  /* Encoder motor data (x axis) */
         board->port42_out = data;
         if (is_direct(board))   /* the power to the right, and port 2Eh is that to the left */
            break;
         if (is_wheel(board))
            wheel_encoder_command(board);
         else
            joystick_encoder_command(board);
         break;
      case 0x2d:  /* Clutch/lamp control (deluxe cabinets), or y axis */
         if (is_joystick(board))
         {
            board->port45_out = data;
            joystick_encoder_command(board);
         }
         break;
      case 0x2e:  /* Encoder motor control */
         board->port46_out = data;
         break;
      default:    /* 0x1c-0x1f: parallel I/O A and B, data and command */
         break;
   }
}

/*
 * The main board's side
 */

UINT8 drive_board_read(drive_board_t *board)
{
   if (is_disabled(board))
      return 0xFF;
   if (board->type == DRIVE_BOARD_TYPE_SKI
         || ((is_wheel(board) || is_joystick(board)) && board->simulated))
      return simulate_read(board);
   return board->data_received;
}

void drive_board_write(drive_board_t *board, UINT8 data)
{
   switch (board->type)
   {
      case DRIVE_BOARD_TYPE_SKI:
         if (!is_disabled(board) && board->simulated)
            simulate_write(board, data);
         return;
      case DRIVE_BOARD_TYPE_WHEEL:
      case DRIVE_BOARD_TYPE_DIRECT_WHEEL:
      case DRIVE_BOARD_TYPE_JOYSTICK:
         if (is_disabled(board))
            return;
         if (board->simulated)
         {
            simulate_write(board, data);
            return;
         }
         break;
      default:
         break;
   }

   /* Only changes matter, and the board is to see each of them */
   if (data != board->last_command)
   {
      const unsigned written = (unsigned)retro_atomic_load_relaxed_int(&board->commands_written);
      retro_atomic_store_relaxed_int(&board->commands[written % DRIVE_BOARD_COMMAND_RING_SIZE], data);
      retro_atomic_store_release_int(&board->commands_written, (int)(written + 1));
      board->last_command = data;
   }
   if (data == 0xCB && board->type != DRIVE_BOARD_TYPE_BILLBOARD && board->type != DRIVE_BOARD_TYPE_NONE)
      board->initialized = false;
}

/* In the upper 6 bits, inverted and the wrong way round. What Indy 500 asks for goes from 6 to 34, and the DIP switches
 * add up to 7. */
int drive_board_motor_power(UINT8 port)
{
   int power = 0;
   int i;

   for (i = 0; i < 6; i++)
      if (!(port & 0x80 >> i))
         power |= 1 << i;
   return power;
}

/* The Z80 for a frame of the Model 3 */
static void run_z80(drive_board_t *board)
{
   const unsigned frequency = (unsigned)(board->z80_clock * 1000000.0f);
   const unsigned written   = (unsigned)retro_atomic_load_acquire_int(&board->commands_written);
   int frame_cycles         = (int)((float)(int)frequency / 57.524160f);
   int power                = 0;         /* of a direct motor: the sum for all NMIs */
   int count                = 0;

   if (is_disabled(board))
      return;

   /* The next command, if there is one: the oldest not yet shown. Fallen too
    * far behind (the board being run less often than it is written to), the
    * ones in between are dropped */
   if (written != (unsigned)board->commands_read)
   {
      if (written - (unsigned)board->commands_read > DRIVE_BOARD_MAX_PENDING_COMMANDS)
         board->commands_read = (int)(written - DRIVE_BOARD_MAX_PENDING_COMMANDS);
      board->data_sent     = (UINT8)retro_atomic_load_relaxed_int(
            &board->commands[(unsigned)board->commands_read % DRIVE_BOARD_COMMAND_RING_SIZE]);
      board->commands_read = (int)((unsigned)board->commands_read + 1);
   }

   while (frame_cycles > 0)
   {
      if (board->allow_nmi)
      {
         const int cycles = z80_run(&board->z80, frame_cycles < board->nmi_timer ? frame_cycles : board->nmi_timer);
         frame_cycles     -= cycles;
         board->nmi_timer -= cycles;
      }
      else
         frame_cycles -= z80_run(&board->z80, frame_cycles);

      if (board->allow_nmi && board->nmi_timer <= 0)
      {
         /* Reload it from the CTC channel 1 frequency */
         const unsigned rate = z80ctc_frequency(&board->ctc, 1, frequency);
         z80_trigger_nmi(&board->z80);
         board->nmi_timer = (int)(frequency / (rate ? rate : 1));
         power           += drive_board_motor_power(board->port42_out) - drive_board_motor_power(board->port46_out);
         count++;
      }
      if (board->allow_interrupts)
         z80_set_int(&board->z80, true);
   }
   /* What the program switches on and off within a frame is felt as the average */
   if (is_direct(board) && count)
      send_constant_force(board, (INT8)(power * 127 / (DRIVE_BOARD_FULL_POWER * count)));
}

void drive_board_run_frame(drive_board_t *board)
{
   switch (board->type)
   {
      case DRIVE_BOARD_TYPE_SKI:
         if (board->simulated && !board->initialized)
            board->init_state++;
         break;
      case DRIVE_BOARD_TYPE_WHEEL:
      case DRIVE_BOARD_TYPE_DIRECT_WHEEL:
         if (is_disabled(board))
            break;
         if (board->simulated)
         {
            if (!board->initialized)
               board->init_state++;
            break;
         }
         run_z80(board);
         if (is_direct(board))
            break;
         /* Torque and vibration, each times the gain */
         send_constant_force(board, (INT8)(board->const_force * board->servo_gain / 0x7F));
         send_vibrate(board, (UINT8)(board->vibrate * board->servo_gain / 0x7F));
         break;
      case DRIVE_BOARD_TYPE_JOYSTICK:
         if (board->simulated)
         {
            if (!board->initialized)
               board->init_state++;
            break;
         }
         run_z80(board);
         break;
      default:
         run_z80(board);
         break;
   }
}

/*
 * Save states
 */

#define MORE_BLOCK "DriveBoard.3"
/* Of the emulated boards' first block, after the two flags */
#define BASE_SIZE  (RAM_SIZE + 5 + sizeof(int) + sizeof(z80ctc_t))

/* Whether the board is one that runs. The games with a wheel do without if there is no force
 * feedback. The others wait for an answer or stop with an error, so only the motors are off. */
#define can_run(board) ((board)->attached && ((board)->force_feedback || !is_wheel(board)))

/* The size is the same whether the board is running or not */
static void save_base(drive_board_t *board, blockfile_t *file)
{
   const UINT8 enabled = !is_disabled(board);

   blockfile_new_block(file, "DriveBoard.2", "Src/Model3/DriveBoard/DriveBoard.cpp");
   blockfile_write(file, &enabled, 1);
   blockfile_write(file, &board->simulated, 1);
   if (board->simulated)
      return;   /* the rest is with what the boards have in common */
   blockfile_write(file, board->ram, RAM_SIZE);
   blockfile_write(file, &board->initialized, 1);
   blockfile_write(file, &board->allow_nmi, 1);
   blockfile_write(file, &board->allow_interrupts, 1);
   blockfile_write(file, &board->data_sent, 1);
   blockfile_write(file, &board->data_received, 1);
   blockfile_write(file, &board->nmi_timer, sizeof(board->nmi_timer));
   z80ctc_save_state(&board->ctc, file);
   z80_save_state(&board->z80, file, "DriveBoard Z80");
}

static void load_base(drive_board_t *board, blockfile_t *file)
{
   UINT8 was_enabled   = false;
   UINT8 was_simulated = false;

   if (!blockfile_find_block(file, "DriveBoard.2"))
   {
      ErrorLog("Unable to load base drive board state. Save state file is corrupt.");
      disable(board);
      return;
   }

   /* The block ends after a flag that says that there is no more */
   blockfile_read(file, &was_enabled, 1);
   if (blockfile_left(file))
      blockfile_read(file, &was_simulated, 1);
   if (!was_simulated && !board->simulated && blockfile_left(file) == BASE_SIZE)
   {
      blockfile_read(file, board->ram, RAM_SIZE);
      blockfile_read(file, &board->initialized, 1);
      blockfile_read(file, &board->allow_nmi, 1);
      blockfile_read(file, &board->allow_interrupts, 1);
      blockfile_read(file, &board->data_sent, 1);
      blockfile_read(file, &board->data_received, 1);
      blockfile_read(file, &board->nmi_timer, sizeof(board->nmi_timer));
      z80ctc_load_state(&board->ctc, file);
      z80_load_state(&board->z80, file, "DriveBoard Z80");
   }
   else if (!was_simulated)
      was_enabled = false;

   /* The state has the command that was being shown. Those written since are of before it
    * was loaded. */
   board->commands_read = retro_atomic_load_acquire_int(&board->commands_written);
   board->last_command  = board->data_sent;

   /* A board goes on if it did when the state was made. Otherwise it stays off until the
    * next reset or another state. */
   if (was_enabled && can_run(board) && (was_simulated != 0) == (board->simulated != 0))
      board->disabled = false;
   else
   {
      if (!is_disabled(board) || (was_enabled && can_run(board)))
         ErrorLog("Halting drive board emulation due to mismatch in active and restored states.");
      disable(board);
   }
}

#define TRANSFER(field) blockfile_transfer(file, &board->field, 1)

/* What there is besides: the commands that have not been shown to the Z80, the state of a
 * simulated board, the ports of the motors, and what these were made to do last */
static void transfer_more(drive_board_t *board, blockfile_t *file, UINT8 *commands, UINT8 *forces)
{
   blockfile_transfer(file, commands, 1 + DRIVE_BOARD_MAX_PENDING_COMMANDS);
   TRANSFER(last_command);
   TRANSFER(init_state);
   TRANSFER(initialized);
   TRANSFER(status_flags);
   TRANSFER(board_mode);
   TRANSFER(read_mode);
   TRANSFER(wheel_center);
   TRANSFER(echo_val);
   TRANSFER(seg1_digit1);
   TRANSFER(seg1_digit2);
   TRANSFER(seg2_digit1);
   TRANSFER(seg2_digit2);
   TRANSFER(port42_out);
   TRANSFER(port45_out);
   TRANSFER(port46_out);
   TRANSFER(prev42_out);
   TRANSFER(prev45_out);
   TRANSFER(prev46_out);
   TRANSFER(const_force);
   TRANSFER(vibrate);
   blockfile_transfer(file, forces, 5);
}

#undef TRANSFER

static void save_more(drive_board_t *board, blockfile_t *file)
{
   const unsigned written = (unsigned)retro_atomic_load_acquire_int(&board->commands_written);
   unsigned count         = written - (unsigned)board->commands_read;
   UINT8 commands[1 + DRIVE_BOARD_MAX_PENDING_COMMANDS];
   UINT8 forces[5];
   unsigned i;

   /* The oldest ones over that are dropped when the board runs */
   if (count > DRIVE_BOARD_MAX_PENDING_COMMANDS)
      count = DRIVE_BOARD_MAX_PENDING_COMMANDS;
   memset(commands, 0, sizeof(commands));
   commands[0] = (UINT8)count;
   for (i = 0; i < count; i++)
      commands[1 + i] = (UINT8)retro_atomic_load_relaxed_int(
            &board->commands[(written - count + i) % DRIVE_BOARD_COMMAND_RING_SIZE]);
   forces[0] = (UINT8)board->last_const_force;
   forces[1] = (UINT8)board->last_const_force_y;
   forces[2] = board->last_self_center;
   forces[3] = board->last_friction;
   forces[4] = board->last_vibrate;

   blockfile_new_block(file, MORE_BLOCK, "Src/Model3/DriveBoard/DriveBoard.c");
   transfer_more(board, file, commands, forces);
}

static void load_more(drive_board_t *board, blockfile_t *file)
{
   unsigned written = (unsigned)retro_atomic_load_relaxed_int(&board->commands_written);
   UINT8 commands[1 + DRIVE_BOARD_MAX_PENDING_COMMANDS];
   UINT8 forces[5];
   unsigned i;

   if (!blockfile_find_block(file, MORE_BLOCK))
   {
      if (!is_disabled(board) && board->type == DRIVE_BOARD_TYPE_SKI)
         send_vibrate(board, 0);
      return;
   }
   transfer_more(board, file, commands, forces);
   if (file->error)
      return;
   for (i = 0; i < commands[0] && i < DRIVE_BOARD_MAX_PENDING_COMMANDS; i++)
      retro_atomic_store_relaxed_int(&board->commands[written++ % DRIVE_BOARD_COMMAND_RING_SIZE],
            commands[1 + i]);
   retro_atomic_store_release_int(&board->commands_written, (int)written);

   /* The motors do what they did then */
   if (is_disabled(board) || board->type == DRIVE_BOARD_TYPE_BILLBOARD)
      return;
   send_vibrate(board, forces[4]);
   if (board->type == DRIVE_BOARD_TYPE_SKI)
      return;
   send_constant_force(board, (INT8)forces[0]);
   send_constant_force_y(board, (INT8)forces[1]);
   send_self_center(board, forces[2]);
   send_friction(board, forces[3]);
}

static void save_motor(drive_board_t *board, blockfile_t *file, const char *name, const char *source)
{
   blockfile_new_block(file, name, source);
   blockfile_write(file, &board->simulated, 1);
   if (board->simulated)
      return;   /* nothing yet */
   blockfile_write(file, &board->dip1, 1);
   blockfile_write(file, &board->dip2, 1);
   blockfile_write(file, &board->adc_port_read, sizeof(board->adc_port_read));
   blockfile_write(file, &board->adc_port_bit, 1);
   blockfile_write(file, &board->uncenter_val1, 1);
   blockfile_write(file, &board->uncenter_val2, 1);
}

/* False if there is no such block, or not one to go on with */
static bool load_motor(drive_board_t *board, blockfile_t *file, const char *name, const char *what)
{
   UINT8 was_simulated;

   if (!blockfile_find_block(file, name))
   {
      ErrorLog("Unable to load %s drive board state. Save state file is corrupt.", what);
      disable(board);
      return false;
   }
   blockfile_read(file, &was_simulated, 1);
   if (was_simulated)
   {
      /* Simulation has yet to be supported, and so has its state */
      ErrorLog("Save state contains unexpected data. Halting drive board emulation.");
      disable(board);
      return false;
   }
   blockfile_read(file, &board->dip1, 1);
   blockfile_read(file, &board->dip2, 1);
   blockfile_read(file, &board->adc_port_read, sizeof(board->adc_port_read));
   blockfile_read(file, &board->adc_port_bit, 1);
   blockfile_read(file, &board->uncenter_val1, 1);
   blockfile_read(file, &board->uncenter_val2, 1);
   if (board->adc_port_bit > 8)
      board->adc_port_bit = 8;
   return true;
}

void drive_board_save_state(drive_board_t *board, blockfile_t *file)
{
   save_base(board, file);
   switch (board->type)
   {
      case DRIVE_BOARD_TYPE_WHEEL:
      case DRIVE_BOARD_TYPE_DIRECT_WHEEL:
         save_motor(board, file, "WheelBoard", "Src/Model3/DriveBoard/WheelBoard.cpp");
         if (!board->simulated)
         {
            /* A block of its own, optional, so that older save states still load */
            blockfile_new_block(file, "WheelBoardServo", "Src/Model3/DriveBoard/WheelBoard.cpp");
            blockfile_write(file, &board->servo_gain, 1);
         }
         break;
      case DRIVE_BOARD_TYPE_JOYSTICK:
         save_motor(board, file, "JoystickBoard", "Src/Model3/DriveBoard/JoystickBoard.cpp");
         break;
      case DRIVE_BOARD_TYPE_BILLBOARD:
         blockfile_new_block(file, "BillBoard", "Src/Model3/DriveBoard/BillBoard.cpp");
         blockfile_write(file, &board->dip1, 1);
         break;
      default:
         break;
   }
   if (board->attached)
      save_more(board, file);
}

void drive_board_load_state(drive_board_t *board, blockfile_t *file)
{
   load_base(board, file);
   switch (board->type)
   {
      case DRIVE_BOARD_TYPE_WHEEL:
      case DRIVE_BOARD_TYPE_DIRECT_WHEEL:
         if (!load_motor(board, file, "WheelBoard", "wheel"))
            return;
         if (blockfile_find_block(file, "WheelBoardServo"))
            blockfile_read(file, &board->servo_gain, 1);
         else
            board->servo_gain = 0x7F;
         /* A state can be from when this was taken for a board with a servo, which has other switches */
         if (is_direct(board))
            drive_board_set_force_feedback_strength(board, board->strength);
         break;
      case DRIVE_BOARD_TYPE_JOYSTICK:
         if (!load_motor(board, file, "JoystickBoard", "joystick"))
            return;
         break;
      case DRIVE_BOARD_TYPE_BILLBOARD:
         if (!blockfile_find_block(file, "BillBoard"))
         {
            ErrorLog("Unable to load billboard state. Save state file is corrupt.");
            return;
         }
         blockfile_read(file, &board->dip1, 1);
         break;
      default:
         break;
   }
   if (board->attached)
      load_more(board, file);
}

/*
 * Set up
 */

void drive_board_configure(drive_board_t *board, bool force_feedback, unsigned strength)
{
   board->force_feedback = force_feedback;
   board->strength       = strength;
}

void drive_board_reset(drive_board_t *board)
{
   board->initialized      = false;
   board->init_state       = 0;
   board->read_mode        = 0;
   board->board_mode       = 0;
   board->wheel_center     = 0x80;
   board->allow_interrupts = false;
   board->allow_nmi        = false;
   board->data_sent        = 0;
   board->data_received    = 0;
   board->commands_read    = retro_atomic_load_acquire_int(&board->commands_written);
   board->last_command     = 0;
   z80_reset(&board->z80);    /* always, to provide a valid Z80 state */
   z80ctc_reset(&board->ctc);

   /* Configure options (cannot be done in init() because the command line
    * settings were not yet parsed) */
   drive_board_set_force_feedback_strength(board, board->strength);

   if (board->attached)
      board->disabled = false;

   switch (board->type)
   {
      case DRIVE_BOARD_TYPE_WHEEL:
      case DRIVE_BOARD_TYPE_DIRECT_WHEEL:
      case DRIVE_BOARD_TYPE_JOYSTICK:
         board->seg1_digit1   = 0xFF;
         board->seg1_digit2   = 0xFF;
         board->seg2_digit1   = 0xFF;
         board->seg2_digit2   = 0xFF;
         board->adc_port_read = 0;
         board->adc_port_bit  = 0;
         board->port42_out    = 0;
         board->port45_out    = 0;
         board->port46_out    = 0;
         board->prev42_out    = 0;
         board->prev45_out    = 0;
         board->prev46_out    = 0;
         board->uncenter_val1 = 0;
         board->uncenter_val2 = 0;
         if (is_wheel(board))
         {
            board->servo_gain  = 0x7F;
            board->const_force = 0;
            board->vibrate     = 0;
         }
         if (is_direct(board))
         {
            board->port42_out  = 0xFF;   /* no power */
            board->port46_out  = 0xFF;
         }
         board->last_const_force   = 0;
         board->last_const_force_y = 0;
         board->last_self_center   = 0;
         board->last_friction      = 0;
         board->last_vibrate       = 0;
         board->simulated          = false;   /* TODO: make this run-time configurable when simulation mode is supported */

         if (!can_run(board))
            disable(board);
         /* Stop any effects that may still be playing */
         if (!is_disabled(board))
            send_stop_all(board);
         break;
      case DRIVE_BOARD_TYPE_SKI:
         board->last_vibrate = 0;
         if (!is_disabled(board))
            send_vibrate(board, 0);
         break;
      default:
         break;
   }
}

bool drive_board_init(drive_board_t *board, int type, const UINT8 *rom, const drive_board_host_t *host)
{
   memset(board, 0, sizeof(*board));
   board->type      = type;
   board->disabled  = true;    /* until attached and reset */
   board->z80_clock = 8.0f;
   board->z80_nmi   = true;
   board->strength  = 5;
   if (host)
      board->host = *host;

   switch (type)
   {
      case DRIVE_BOARD_TYPE_WHEEL:
      case DRIVE_BOARD_TYPE_DIRECT_WHEEL:
      case DRIVE_BOARD_TYPE_JOYSTICK:
         board->dip1 = 0xCF;
         board->dip2 = 0xFF;
         break;
      case DRIVE_BOARD_TYPE_SKI:
         board->dip1      = 0xCF;
         board->simulated = true;
         break;
      case DRIVE_BOARD_TYPE_BILLBOARD:
         board->dip1    = 0x0f;
         board->z80_nmi = false;
         break;
      default:
         /* A board there is not: a program of nothing, so that the Z80 has one */
         board->dummy_rom = (UINT8 *)malloc(ROM_SIZE);
         if (!board->dummy_rom)
         {
            ErrorLog("Insufficient memory for drive board.");
            return false;
         }
         memset(board->dummy_rom, 0xFF, ROM_SIZE);
         rom = board->dummy_rom;
         break;
   }

   if (!rom)
   {
      ErrorLog("Internal error: no drive board ROM supplied.");
      return false;
   }
   board->rom = rom;
   board->ram = (UINT8 *)calloc(1, RAM_SIZE);
   if (!board->ram)
   {
      ErrorLog("Insufficient memory for drive board (needs %1.1f MB).", (float)RAM_SIZE / (float)0x100000);
      return false;
   }

   bus_init(&board->bus, board);
   board->bus.read8     = drive_read8;
   board->bus.write8    = drive_write8;
   board->bus.io_read8  = drive_io_read8;
   board->bus.io_write8 = drive_io_write8;
   if (type != DRIVE_BOARD_TYPE_SKI)
   {
      board->bus.rom      = rom;
      board->bus.rom_size = ROM_SIZE;
   }
   z80_init(&board->z80, &board->bus, NULL);

   board->attached = type != DRIVE_BOARD_TYPE_NONE;
   return true;
}

void drive_board_free(drive_board_t *board)
{
   free(board->ram);
   free(board->dummy_rom);
   board->ram       = NULL;
   board->dummy_rom = NULL;
   board->rom       = NULL;
   memset(&board->host, 0, sizeof(board->host));
}
