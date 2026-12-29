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
 * Model2Drive.h
 *
 * The boards behind the wheels of the Model 2 racing games. Both are a Z80 with a
 * program that takes the commands of the game and drives the motor of the wheel itself,
 * where the boards of the Model 3 have a servo in between.
 *
 * What is on them is from Supermodel's emulation, which has it from MAME and from the
 * programs.
 */

#ifndef INCLUDED_MODEL2DRIVE_H
#define INCLUDED_MODEL2DRIVE_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "CPU/Z80/Z80.h"
#include "Model3/DriveBoard/DriveBoard.h"
#include "Model3/DriveBoard/Z80CTC.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MODEL2_DRIVE_ROM_SIZE 0x10000
#define MODEL2_DRIVE_RAM_SIZE 0x2000
#define MODEL2_DRIVE_COMMANDS 16

enum model2_drive_type
{
   MODEL2_DRIVE_TIMED = 0,  /* 838-10646: Daytona USA and Sega Rally */
   MODEL2_DRIVE_CTC         /* the program EPR-18261: Indy 500, Over Rev, Super GT 24h, Touring Car */
};

/* All that changes, and what save states have */
typedef struct model2_drive_state
{
   z80ctc_t ctc;
   INT32 timer;             /* cycles until the next interrupt */
   INT32 wheel;             /* where it is, in 1/64 of what the ADC has */
   UINT8 commands[MODEL2_DRIVE_COMMANDS];   /* not shown to the Z80 yet, the oldest first */
   UINT8 pending;           /* how many */
   UINT8 last_command;
   UINT8 command;           /* the one that it sees */
   UINT8 reply;
   UINT8 motor[2];          /* as written: power and direction, or left and right */
   UINT8 adc_value;
   UINT8 adc_bits;          /* not read yet */
   UINT8 timer_runs;
   INT8 force;              /* of the last frame */
   UINT8 unused[2];
   UINT8 ram[MODEL2_DRIVE_RAM_SIZE];
} model2_drive_state_t;

typedef struct model2_drive
{
   z80_t z80;
   bus_t bus;
   drive_board_host_t host;
   int type;
   bool is_daytona;         /* the program */
   bool on;                 /* there is force feedback */
   UINT8 dip;
   model2_drive_state_t state;
   UINT8 rom[MODEL2_DRIVE_ROM_SIZE];
} model2_drive_t;

/* The program goes into rom first */
void model2_drive_init(model2_drive_t *drive, int type, const drive_board_host_t *host);

/* @strength: 1 to 8, by the DIP switches. Without force feedback the board is off, as if
 * there were none. */
void model2_drive_reset(model2_drive_t *drive, bool force_feedback, unsigned strength);

/* A command of the game. Only the CTC boards have their reply connected. */
void model2_drive_write(model2_drive_t *drive, UINT8 command);
#define model2_drive_replies(drive) ((drive)->on && (drive)->type == MODEL2_DRIVE_CTC)
#define model2_drive_read(drive)    ((drive)->state.reply)

void model2_drive_run_frame(model2_drive_t *drive);

void model2_drive_save_state(model2_drive_t *drive, blockfile_t *file);
/* Without the board in the state, or with one that was off, it goes on as it is */
void model2_drive_load_state(model2_drive_t *drive, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL2DRIVE_H */
