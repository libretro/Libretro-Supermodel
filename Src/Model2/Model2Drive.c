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
 * Model2Drive.c
 *
 * The boards behind the wheels of the Model 2 racing games.
 */

#include <string.h>

#include <encodings/crc32.h>

#include "Model2Drive.h"

#define STATE_BLOCK       "Model 2 Drive"
#define Z80_BLOCK         "Model 2 Drive Z80"

#define TIMED_CYCLES      69536     /* of a frame, at 4 MHz */
#define TIMED_INTERRUPT   4096
#define CTC_CLOCK         8000000
#define CTC_CYCLES        139072

#define TIMED_FULL_POWER  63
#define CTC_FULL_POWER    16        /* what the games use: their 0 to 7 and what the board adds */

#define WHEEL_UNIT        64
#define WHEEL_CENTRE      0x80
/* EPR-16488A only has the centre of the wheel, to which its springs pull, from the measurement when it is turned on. A
 * DIP switch has it leave that out, and then they would pull to the left all the time. */
#define DAYTONA_CRC       0x546C5D1A
#define DAYTONA_CENTRE    0x122     /* in the RAM */
#define WHEEL_REST        8         /* a stick that is let go is at most this far off */

/*
 * The wheel
 *
 * When it is turned on, the timed board turns the wheel to either end to find out where
 * its centre is, and drives no force if the wheel does not move. The stick of a pad can't,
 * so this has the wheel turn by the motor for as long as nobody holds it.
 */

static UINT8 stick(const model2_drive_t *drive)
{
   return drive->host.position ? drive->host.position(drive->host.object, DRIVE_AXIS_X) : WHEEL_CENTRE;
}

static void turn_wheel(model2_drive_state_t *s, int held_at, int power)
{
   const int off = held_at - WHEEL_CENTRE;

   if (off > WHEEL_REST || off < -WHEEL_REST)
      s->wheel = held_at * WHEEL_UNIT;
   else
   {
      s->wheel += power * 2;
      if (s->wheel < 0)
         s->wheel = 0;
      else if (s->wheel > 0xFF * WHEEL_UNIT)
         s->wheel = 0xFF * WHEEL_UNIT;
   }
}

static void send_force(model2_drive_t *drive, int effect, INT8 force)
{
   drive->state.force = force;
   if (drive->host.effect)
      drive->host.effect(drive->host.object, DRIVE_AXIS_X, effect, (float)force / 127.0f);
}

/* @power: the sum of @count times */
static void change_force(model2_drive_t *drive, int power, int count, int full_power)
{
   int force;

   if (!count)
      return;
   force = power * 127 / (full_power * count);
   if (force > 127)
      force = 127;
   else if (force < -127)
      force = -127;
   if (force != drive->state.force)
      send_force(drive, DRIVE_EFFECT_CONSTANT_FORCE, (INT8)force);
}

/* What the motor does: to the right if it is positive */
static int timed_power(const model2_drive_state_t *s)
{
   const int power = ~s->motor[0] & 0x3F;

   if (!(s->motor[0] & 0x80))
      return -power;
   return s->motor[0] & 0x40 ? 0 : power;
}

/* 6 bits, inverted and the wrong way round */
static int ctc_power(UINT8 port)
{
   int power = 0;
   int i;

   for (i = 0; i < 6; i++)
      if (!(port & 1 << i))
         power |= 0x20 >> i;
   return power;
}

/*
 * The Z80's memory and ports
 */

static UINT8 read_memory(void *object, UINT32 addr)
{
   const model2_drive_t *drive = (const model2_drive_t*)object;

   if (addr >= 0xE000)
      return drive->state.ram[addr & (MODEL2_DRIVE_RAM_SIZE - 1)];
   return addr < (drive->type == MODEL2_DRIVE_CTC ? 0x9000u : 0x8000u) ? drive->rom[addr] : 0xFF;
}

static void write_memory(void *object, UINT32 addr, UINT8 data)
{
   model2_drive_t *drive = (model2_drive_t*)object;

   if (addr >= 0xE000)
      drive->state.ram[addr & (MODEL2_DRIVE_RAM_SIZE - 1)] = data;
   /* It is ready */
   if (addr == 0xE001 && data == 1 && drive->is_daytona)
      drive->state.ram[DAYTONA_CENTRE] = WHEEL_CENTRE;
}

/* The ADC gives its value one bit at a time */
static UINT8 read_adc(model2_drive_state_t *s)
{
   if (!s->adc_bits)
      return 0xFF;
   s->adc_bits--;
   return (UINT8)(s->adc_value >> s->adc_bits & 1);
}

static void select_adc(model2_drive_state_t *s, UINT8 value)
{
   s->adc_value = value;
   s->adc_bits  = 8;
}

static UINT8 timed_read_port(void *object, UINT32 port)
{
   static const UINT8 id[4] = { 'S', 'E', 'G', 'A' };   /* of the I/O chips */
   model2_drive_t *drive    = (model2_drive_t*)object;

   port &= 0xFF;
   switch (port & 0xFC)
   {
      case 0x24:
         if (port == 0x26)
            return drive->dip;
         return port == 0x27 ? drive->state.command : 0xFF;
      case 0x28:
      case 0x48:
         return id[port & 3];
      case 0x80:
         return read_adc(&drive->state);
      default:
         return 0xFF;
   }
}

static void timed_write_port(void *object, UINT32 port, UINT8 data)
{
   model2_drive_state_t *s = &((model2_drive_t*)object)->state;

   switch (port & 0xFF)
   {
      case 0x23:
         s->reply    = data;
         break;
      case 0x46:
         s->motor[0] = data;
         break;
      case 0x80:
         select_adc(s, (UINT8)(s->wheel / WHEEL_UNIT));
         break;
      case 0x81:                    /* nothing is connected to the others */
      case 0x82:
      case 0x83:
         select_adc(s, WHEEL_CENTRE);
         break;
      default:                      /* 42h and 43h: a display */
         break;
   }
}

static UINT8 ctc_read_port(void *object, UINT32 port)
{
   model2_drive_t *drive = (model2_drive_t*)object;

   switch (port & 0xFF)
   {
      case 0x20:
         return drive->dip;
      case 0x24:
      case 0x25:
      case 0x26:
      case 0x27:
         return read_adc(&drive->state);
      case 0x28:
         return drive->state.command;
      case 0x2C:                    /* the motor has no errors */
         return 0;
      default:                      /* 21h: DIP switches that are off */
         return 0xFF;
   }
}

static int ctc_interval(const z80ctc_t *ctc)
{
   const UINT32 rate = z80ctc_frequency(ctc, 1, CTC_CLOCK);

   return (int)(CTC_CLOCK / (rate ? rate : 1));
}

static void ctc_write_port(void *object, UINT32 port, UINT8 data)
{
   model2_drive_t *drive   = (model2_drive_t*)object;
   model2_drive_state_t *s = &drive->state;

   port &= 0xFF;
   switch (port)
   {
      case 0x10:
      case 0x11:
      case 0x12:
      case 0x13:
         z80ctc_write(&s->ctc, port & 3, data);
         if (port != 0x11)
            break;
         s->timer_runs = z80ctc_running(&s->ctc, 1);
         if (s->timer_runs)
            s->timer   = ctc_interval(&s->ctc);
         break;
      case 0x24:
         select_adc(s, stick(drive));
         break;
      case 0x25:                    /* nothing is connected to the others */
      case 0x26:
      case 0x27:
         select_adc(s, WHEEL_CENTRE);
         break;
      case 0x29:
         s->reply    = data;
         break;
      case 0x2A:
         s->motor[1] = data;
         break;
      case 0x2E:
         s->motor[0] = data;
         break;
      default:
         break;
   }
}

/*
 * The game's side
 */

void model2_drive_write(model2_drive_t *drive, UINT8 command)
{
   model2_drive_state_t *s = &drive->state;

   if (!drive->on || command == s->last_command)
      return;
   if (s->pending == MODEL2_DRIVE_COMMANDS)
   {
      s->pending--;
      memmove(s->commands, s->commands + 1, s->pending);
   }
   s->commands[s->pending++] = command;
   s->last_command           = command;
}

static void run_timed(model2_drive_t *drive)
{
   model2_drive_state_t *s = &drive->state;
   const int held_at       = stick(drive);
   int left                = TIMED_CYCLES;
   int power               = 0;
   int count               = 0;

   turn_wheel(s, held_at, 0);
   while (left > 0)
   {
      const int cycles = z80_run(&drive->z80, left < s->timer ? left : s->timer);

      left     -= cycles;
      s->timer -= cycles;
      if (s->timer <= 0)
      {
         const int now  = timed_power(s);

         s->timer      += TIMED_INTERRUPT;
         z80_set_int(&drive->z80, true);
         turn_wheel(s, held_at, now);
         power         += now;
         count++;
      }
   }
   change_force(drive, power, count, TIMED_FULL_POWER);
}

static void run_ctc(model2_drive_t *drive)
{
   model2_drive_state_t *s = &drive->state;
   int left                = CTC_CYCLES;
   int power               = 0;
   int count               = 0;

   while (left > 0)
   {
      const bool timed = s->timer_runs != 0;
      const int cycles = z80_run(&drive->z80, timed && s->timer < left ? s->timer : left);

      left -= cycles;
      if (!timed)
         continue;
      s->timer -= cycles;
      if (s->timer <= 0)
      {
         z80_trigger_nmi(&drive->z80);
         s->timer = ctc_interval(&s->ctc);
         power   += ctc_power(s->motor[1]) - ctc_power(s->motor[0]);
         count++;
      }
   }
   change_force(drive, power, count, CTC_FULL_POWER);
}

void model2_drive_run_frame(model2_drive_t *drive)
{
   model2_drive_state_t *s = &drive->state;

   if (!drive->on)
      return;
   /* The Z80 sees each command for a frame: it only believes what it has read twice */
   if (s->pending)
   {
      s->command = s->commands[0];
      s->pending--;
      memmove(s->commands, s->commands + 1, s->pending);
   }
   if (drive->type == MODEL2_DRIVE_CTC)
      run_ctc(drive);
   else
      run_timed(drive);
}

/*
 * Save states
 */

void model2_drive_save_state(model2_drive_t *drive, blockfile_t *file)
{
   const UINT8 on = drive->on;

   blockfile_new_block(file, STATE_BLOCK, "");
   blockfile_write(file, &on, 1);
   blockfile_write(file, &drive->state, sizeof(drive->state));
   z80_save_state(&drive->z80, file, Z80_BLOCK);
}

void model2_drive_load_state(model2_drive_t *drive, blockfile_t *file)
{
   model2_drive_state_t *s = &drive->state;
   UINT8 on                = false;

   if (!drive->on || !blockfile_find_block(file, STATE_BLOCK) || !blockfile_read(file, &on, 1) || !on)
      return;
   blockfile_read(file, s, sizeof(*s));
   z80_load_state(&drive->z80, file, Z80_BLOCK);
   if (s->pending > MODEL2_DRIVE_COMMANDS)
      s->pending  = MODEL2_DRIVE_COMMANDS;
   if (s->adc_bits > 8)
      s->adc_bits = 8;
   if (s->timer <= 0)
      s->timer    = 1;
   if (s->wheel < 0 || s->wheel > 0xFF * WHEEL_UNIT)
      s->wheel    = WHEEL_CENTRE * WHEEL_UNIT;
   send_force(drive, DRIVE_EFFECT_CONSTANT_FORCE, s->force);
}

/*
 * Set up
 */

void model2_drive_reset(model2_drive_t *drive, bool force_feedback, unsigned strength)
{
   model2_drive_state_t *s = &drive->state;

   memset(s, 0, sizeof(*s));
   memset(s->motor, 0xFF, sizeof(s->motor));
   s->adc_value = WHEEL_CENTRE;
   s->wheel     = WHEEL_CENTRE * WHEEL_UNIT;
   s->timer     = TIMED_INTERRUPT;
   z80_reset(&drive->z80);
   z80ctc_reset(&s->ctc);
   strength     = strength < 1 ? 1 : strength > 8 ? 8 : strength;
   /* The strength, and on the timed board to find the wheel's centre when it is turned on */
   drive->dip   = (UINT8)(drive->type == MODEL2_DRIVE_CTC ? 0xE3 | (8 - strength) << 2 : 0xF8 | (8 - strength));
   drive->on    = force_feedback;
   if (drive->on)
      send_force(drive, DRIVE_EFFECT_STOP, 0);
}

void model2_drive_init(model2_drive_t *drive, int type, const drive_board_host_t *host)
{
   drive->type          = type;
   drive->on            = false;
   drive->host          = *host;
   bus_init(&drive->bus, drive);
   drive->bus.read8     = read_memory;
   drive->bus.write8    = write_memory;
   drive->bus.io_read8  = type == MODEL2_DRIVE_CTC ? ctc_read_port : timed_read_port;
   drive->bus.io_write8 = type == MODEL2_DRIVE_CTC ? ctc_write_port : timed_write_port;
   drive->is_daytona    = encoding_crc32(0, drive->rom, sizeof(drive->rom)) == DAYTONA_CRC;
   drive->bus.rom       = drive->rom;
   drive->bus.rom_size  = type == MODEL2_DRIVE_CTC ? 0x9000 : 0x8000;
   z80_init(&drive->z80, &drive->bus, NULL);
}
