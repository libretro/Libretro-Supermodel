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
 * Namco23Camera.c
 *
 * See Namco23Camera.h. In the RAM, as addresses of bytes: 0 counts up while the board waits for its program, 4
 * says that there is a new picture and 6 which of the two it is, 8 that the game has the last one, or while it
 * loads that there is a block, 10 is the answer to the command in 20 with its parameters from 24 on. The pictures
 * are at 8000. From 40 on each cabinet has 16 bytes: 0 counts frames, for which the game waits before the music of its
 * select screens, and 6 is the clock of the FireWire, 8 kHz, which it takes random numbers from.
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "Namco23Camera.h"

#define START        0x0E400000          /* it starts, */
#define DOORBELL     0x0E600000          /* or there is a command, when these are read */
#define RAM          0x0E700000

#define WORD(offset) (c->ram[(offset) >> 1])
#define READY        0x04
#define WHICH        0x06
#define TAKEN        0x08
#define ANSWER       0x10
#define COMMAND      0x20
#define PARAMETER    0x24
#define CABINETS     0x40
#define CABINET_SIZE 0x10
#define CABINET_TIME 0x06
#define MOST_CABINETS 10
#define PICTURES     0x8000
#define GREY         0x39CE

/* 64ths of a cycle of 8 kHz in a frame, which has 814 * 525 pixels of 25.6 MHz */
#define FRAME_CLOCK  8547

enum { CAMERA_OFF = 0, CAMERA_ON = 3, CAMERA_SHOOT = 4 };
enum { FRAME = 0x02, SET_CAMERA = 0x20, GET_CAMERA = 0x21, SET_CABINET = 0x40 };

void namco23_camera_reset(namco23_camera_t *c)
{
   memset(c, 0, sizeof(*c));
}

void namco23_camera_vblank(namco23_camera_t *c)
{
   if (!c->loading)
      c->clock += FRAME_CLOCK;
   if (c->loading || c->mode != CAMERA_ON)
      return;
   WORD(TAKEN) = 0;
   if (!WORD(READY))
   {
      WORD(WHICH) ^= 1;
      WORD(READY)  = 1;
   }
}

static void run_command(namco23_camera_t *c)
{
   UINT16 answer = 0;
   unsigned i;

   if (WORD(COMMAND) == FRAME)
   {
      const unsigned cabinet = CABINETS + c->cabinet * CABINET_SIZE;
      WORD(0)++;
      WORD(cabinet)++;
      WORD(cabinet + CABINET_TIME) = (UINT16)(c->clock / 64);
   }
   else if (WORD(COMMAND) == SET_CABINET)
      c->cabinet = MIN(WORD(PARAMETER + 2), MOST_CABINETS - 1);
   else if (WORD(COMMAND) == SET_CAMERA)
   {
      c->mode = WORD(PARAMETER + 2);
      if (c->mode == CAMERA_SHOOT)
         c->mode = CAMERA_OFF;
      if (c->mode == CAMERA_ON)
         for (i = PICTURES; i < 0x10000; i += 2)
            WORD(i) = GREY;
   }
   else if (WORD(COMMAND) == GET_CAMERA)
      answer = c->mode;
   WORD(ANSWER)     = 0;
   WORD(ANSWER + 2) = answer;
   WORD(COMMAND)    = 0;
}

UINT16 namco23_camera_read(namco23_camera_t *c, UINT32 addr)
{
   if (addr >= RAM && addr < RAM + 0x10000)
   {
      if (c->loading && addr == RAM + 2)
         WORD(2)++;
      return WORD(addr - RAM);
   }
   if (addr == DOORBELL)
   {
      run_command(c);
      return 1;
   }
   if (addr == START)
   {
      memset(c->ram, 0, 0x100);          /* there was a program where they talk */
      c->loading = true;
      c->mode    = CAMERA_OFF;
      c->clock   = 0;
      c->cabinet = 0;
   }
   return 0;
}

void namco23_camera_write(namco23_camera_t *c, UINT32 addr, UINT16 data, UINT16 mask)
{
   if (addr < RAM || addr >= RAM + 0x10000)
      return;
   WORD(addr - RAM) = (UINT16)((WORD(addr - RAM) & ~mask) | (data & mask));
   if (c->loading && addr == RAM + TAKEN + 2)
   {
      c->loading      = WORD(TAKEN) != 0xFFFF;           /* the last block has this */
      WORD(TAKEN)     = 0;
      WORD(TAKEN + 2) = 0;
   }
}

void namco23_camera_save_state(const namco23_camera_t *c, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 23 Camera 2", "");
   blockfile_write(file, c, sizeof(*c));
}

void namco23_camera_load_state(namco23_camera_t *c, blockfile_t *file)
{
   if (blockfile_find_block(file, "Namco System 23 Camera 2"))
      blockfile_read(file, c, sizeof(*c));
   c->cabinet = MIN(c->cabinet, MOST_CABINETS - 1);
}
