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
 * Model2Comm.c
 *
 * The communication board of the Sega Model 2: see Model2Comm.h.
 */

#include <string.h>

#include "Model2Comm.h"
#include "OSD/Logger.h"

#define FRAME_FIND   0xFF
#define FRAME_FOUND  0xFE
#define FRAME_VBLANK 0xFC

/* In the RAM */
#define REG_LINKED   0
#define REG_ROLE     1
#define REG_ID       2
#define REG_MACHINES 3
#define REG_SIZE     0x12             /* of the data of a frame */
#define REG_OFFSET   0x14             /* from what a cabinet sends to what it gets */
#define SHARED       0x2000

#define LINK_FRAMES  0xE8             /* the master waits so long for all to be there */

#define ROLE_MASTER  1
#define ROLE_SLAVE   2
#define ROLE_RELAY   0

static int role(const model2_comm_t *comm)
{
   if (comm->game_side == 1 || comm->ram[REG_ROLE] == ROLE_MASTER)
      return ROLE_MASTER;
   return comm->ram[REG_ROLE] == ROLE_SLAVE ? ROLE_SLAVE : comm->ram[REG_ROLE] ? -1 : ROLE_RELAY;
}

static unsigned data_size(const model2_comm_t *comm)
{
   const unsigned size = comm->ram[REG_SIZE] | ((unsigned)comm->ram[REG_SIZE + 1] << 8);

   return size < MODEL2_COMM_FRAME - 1 ? size : MODEL2_COMM_FRAME - 1;
}

static void send_frame(model2_comm_t *comm)
{
   if (comm->count < MODEL2_COMM_QUEUE)
      memcpy(comm->queue[(comm->first + comm->count++) & (MODEL2_COMM_QUEUE - 1)], comm->frame, data_size(comm) + 1);
}

static bool receive_frame(model2_comm_t *comm)
{
   if (!comm->count)
      return false;
   memcpy(comm->frame, comm->queue[comm->first], data_size(comm) + 1);
   comm->first = (comm->first + 1) & (MODEL2_COMM_QUEUE - 1);
   comm->count--;
   return true;
}

static void send_data(model2_comm_t *comm)
{
   comm->frame[0] = comm->id;
   memcpy(&comm->frame[1], &comm->ram[SHARED], data_size(comm));
   send_frame(comm);
}

static void establish(model2_comm_t *comm)
{
   comm->linked            = true;
   comm->ram[REG_LINKED]   = 1;
   comm->ram[REG_ID]       = comm->id;
   comm->ram[REG_MACHINES] = comm->machines;
}

/* A frame while the ring is not complete */
static void find_link(model2_comm_t *comm)
{
   const int me = role(comm);

   if (comm->frame[0] == FRAME_FIND)
   {
      if (me == ROLE_MASTER)          /* it has been all the way around */
      {
         comm->id       = 1;
         comm->machines = comm->frame[1];
         comm->timer    = 0;
         return;
      }
      if (me == ROLE_SLAVE)
         comm->frame[1]++;
      send_frame(comm);
   }
   else if (comm->frame[0] == FRAME_FOUND)
   {
      if (me == ROLE_SLAVE)
      {
         comm->id       = comm->frame[1]--;
         comm->machines = comm->frame[2];
         send_frame(comm);
      }
      else if (me == ROLE_RELAY)
      {
         comm->id       = 0;
         comm->machines = comm->frame[2];
         send_frame(comm);
      }
      establish(comm);
   }
}

/* The frames that are there once it is */
static void exchange(model2_comm_t *comm)
{
   const int me = role(comm);
   int left     = MODEL2_COMM_QUEUE;  /* one that passes on what it has sent itself would never end */

   while (left-- && receive_frame(comm))
   {
      if (comm->frame[0] <= comm->machines)
      {
         const unsigned size   = data_size(comm);
         const unsigned offset = SHARED | comm->ram[REG_OFFSET] | ((unsigned)comm->ram[REG_OFFSET + 1] << 8);
         unsigned i;

         for (i = 0; i < size; i++)
            comm->ram[(offset + i) & (MODEL2_COMM_RAM - 1)] = comm->frame[1 + i];
         comm->board_side ^= 1;
         if (me == ROLE_SLAVE)
            send_data(comm);
         else if (me == ROLE_RELAY)
            send_frame(comm);
      }
      else if (comm->frame[0] == FRAME_VBLANK && me != ROLE_MASTER)
         send_frame(comm);
   }
}

void model2_comm_run(model2_comm_t *comm)
{
   if (!comm->enabled)
      return;
   if (!comm->linked)
   {
      comm->ram[REG_LINKED]   = 0;
      comm->ram[REG_ID]       = 0xFF;
      comm->ram[REG_MACHINES] = 0xFF;
      comm->board_side       ^= 1;
      while (!comm->linked && receive_frame(comm))
         find_link(comm);
      if (!comm->linked && role(comm) == ROLE_MASTER)
      {
         if (comm->timer > 1)
            comm->timer--;
         else
         {
            comm->frame[0] = comm->timer ? FRAME_FIND : FRAME_FOUND;
            comm->frame[1] = comm->timer ? 1 : comm->machines;
            comm->frame[2] = comm->timer ? 0 : comm->machines;
            send_frame(comm);
            if (!comm->timer)
               establish(comm);
         }
      }
   }
   if (!comm->linked)
      return;
   exchange(comm);
   if (role(comm) == ROLE_MASTER)
   {
      send_data(comm);
      comm->frame[0] = FRAME_VBLANK;
      comm->frame[1] = 1;
      send_frame(comm);
   }
   comm->read_delay = 2;
}

UINT8 model2_comm_read(model2_comm_t *comm, unsigned reg)
{
   if (!reg)
      return comm->enabled | 0xFE;
   if (comm->read_delay)
      comm->read_delay--;
   else if (comm->linked)
      exchange(comm);
   return comm->game_side | 0x7E | (comm->board_side ? 0 : 0x80);
}

void model2_comm_write(model2_comm_t *comm, unsigned reg, UINT8 data)
{
   if (reg)
   {
      comm->game_side      = data & 1;
      return;
   }
   comm->enabled           = data & 1;
   if (!comm->enabled)
   {
      comm->game_side      = 0;
      comm->board_side     = 0;
      return;
   }
   comm->id                = 0;
   comm->machines          = 0;
   comm->linked            = false;
   comm->timer             = LINK_FRAMES;
   memset(comm->ram, 0, sizeof(comm->ram));
   comm->ram[REG_ROLE]     = ROLE_SLAVE;
   comm->ram[REG_SIZE]     = 0;
   comm->ram[REG_SIZE + 1] = 0x0E;
   comm->ram[REG_OFFSET]     = 0xC0;  /* 180 in Power Sled */
   comm->ram[REG_OFFSET + 1] = 1;
   model2_comm_run(comm);
}

void model2_comm_reset(model2_comm_t *comm)
{
   comm->first      = 0;
   comm->count      = 0;
   comm->timer      = 0;
   comm->enabled    = 0;
   comm->linked     = 0;
   comm->game_side  = 0;
   comm->board_side = 0;
   comm->read_delay = 0;
}

void model2_comm_save_state(const model2_comm_t *comm, blockfile_t *file)
{
   blockfile_new_block(file, "Model 2 Communication", "");
   blockfile_write(file, comm, sizeof(*comm));
}

void model2_comm_load_state(model2_comm_t *comm, blockfile_t *file)
{
   if (!blockfile_find_block(file, "Model 2 Communication"))
   {
      ErrorLog("Unable to load Model 2 communication board state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, comm, sizeof(*comm));
   comm->first &= MODEL2_COMM_QUEUE - 1;
   if (comm->count > MODEL2_COMM_QUEUE)
      comm->count = 0;
}
