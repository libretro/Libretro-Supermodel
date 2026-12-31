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
 * Namco23IO.h
 *
 * The boards that the controls of the Namco System 23 are connected to. They talk to the sub CPU over JVS, a serial
 * line of 115200 bits a second. Most of them have an H8/3334 with a program: the TSS-I/O has a gun, and the ASCA
 * boards have switches and analog inputs. That of the FCA-1 is not known, so that its answers are made here.
 *
 * How the hardware works is what MAME found out (windyfairy and others), with the corrections of Supermodel's port
 * of it. Used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_NAMCO23IO_H
#define INCLUDED_NAMCO23IO_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "CPU/H8/H83334.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAMCO23_IO_ROM    0x4000         /* bytes of the program that the CPU sees */
#define NAMCO23_JVS_BITS  115200

enum namco23_board
{
   NAMCO23_BOARD_NONE = 0,
   NAMCO23_BOARD_TSSIO,                  /* Time Crisis II, and with another program Crisis Zone */
   NAMCO23_BOARD_ASCA,                   /* the ASCA-1, 3A and 5 */
   NAMCO23_BOARD_ASCA3,                  /* with counters for what turns: Downhill Bikers */
   NAMCO23_BOARD_FCA1                    /* 500 GP and Angler King */
};

/* The switches, a bit each */
enum namco23_switch
{
   NAMCO23_SW_COIN1       = 0x00001,
   NAMCO23_SW_COIN2       = 0x00002,
   NAMCO23_SW_TEST        = 0x00004,
   NAMCO23_SW_SERVICE     = 0x00008,
   NAMCO23_SW_ENTER       = 0x00010,     /* the operator's */
   NAMCO23_SW_UP          = 0x00020,
   NAMCO23_SW_DOWN        = 0x00040,
   NAMCO23_SW_START1      = 0x00080,
   NAMCO23_SW_START2      = 0x00100,
   NAMCO23_SW_START       = 0x00200,     /* Downhill Bikers', */
   NAMCO23_SW_BRAKE_LEFT  = 0x00400,     /* with these */
   NAMCO23_SW_BRAKE_RIGHT = 0x00800,
   NAMCO23_SW_TRIGGER     = 0x01000,
   NAMCO23_SW_PEDAL       = 0x02000,
   NAMCO23_SW_LINK_RIGHT  = 0x04000,     /* wired in the harness of the right one of two cabinets */
   NAMCO23_SW_MOTOR       = 0x08000,     /* of the gun: it turns */
   NAMCO23_SW_GUN         = 0x10000,     /* it sees the screen */
   NAMCO23_SW_VIEW        = 0x20000,
   NAMCO23_SW_CAST        = 0x40000      /* the one button of Angler King's player */
};

typedef struct namco23_controls
{
   UINT32 switches;
   UINT16 gun_x, gun_y;                  /* where the board counts the beam to be */
   UINT16 analog[8];                     /* 10 bits, and of an FCA-1 16 */
   UINT16 counters[2];                   /* of what turns */
} namco23_controls_t;

/* What an FCA-1 has instead of a program */
typedef struct namco23_fca
{
   UINT8 coin_down[2];
   UINT16 coins[2];
   UINT8 address;                        /* FF without one */
   UINT8 synchronized, escaped;
   UINT8 unused;
   UINT16 again_length;
   UINT16 in_length;                     /* of what has come */
   UINT16 wire_length, wire_position;    /* of what goes out */
   INT16 bits;                           /* until the next byte has gone */
   UINT8 in[0x102];                      /* from the address on */
   UINT8 again[0x102];                   /* the last answer, that can be asked for again */
   UINT8 wire[0x210];
} namco23_fca_t;

typedef struct namco23_io
{
   /* What a state has comes first */
   namco23_fca_t fca;
   UINT8 ram[0x3B80];                    /* C000 to FB7F */
   UINT16 outputs;                       /* of an ASCA */
   UINT8 counted[2];                     /* what the counters were when they were read */
   UINT8 lamps;
   UINT8 drives;                         /* it has the line to itself */
   UINT8 ready;                          /* it has an address, as another wire shows */
   UINT8 unused;

   h83334_t cpu;
   bus_t bus;
   h8_pins_t pins;
   namco23_controls_t controls;
   bool has_next, next_ready;            /* another board behind it on the line, and what its wire shows */
   enum namco23_board board;
   void *object;                         /* what this is called with, for each byte that is sent */
   void (*send)(void *object, UINT8 data);
} namco23_io_t;

/* @rom: NAMCO23_IO_ROM bytes, but for an FCA-1. It has to stay. */
void namco23_io_init(namco23_io_t *io, enum namco23_board board, const UINT8 *rom,
      void *object, void (*send)(void *object, UINT8 data));
void namco23_io_reset(namco23_io_t *io);

/* Once a frame. Coins are counted here. */
void namco23_io_set_controls(namco23_io_t *io, const namco23_controls_t *controls);

/* A unit of time is a cycle of the CPU, or for an FCA-1 a bit of the line. Returns those used: some more than asked
 * for. */
#define NAMCO23_IO_CLOCK 14745600
int namco23_io_run(namco23_io_t *io, int time);

void namco23_io_receive(namco23_io_t *io, UINT8 data);

void namco23_io_save_state(const namco23_io_t *io, blockfile_t *file);
void namco23_io_load_state(namco23_io_t *io, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO23IO_H */
