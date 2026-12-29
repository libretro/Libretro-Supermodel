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
 * Model1Comm.c
 *
 * The communication board of the Sega Model 1: see Model1Comm.h.
 */

#include <string.h>

#include "Model1Comm.h"
#include "OSD/Logger.h"

#define FRAME_FIND    0xFF
#define FRAME_FOUND   0xFE
#define FRAME_STATUS  0xFD
#define FRAME_VBLANK  0xFC

/* In the RAM */
#define REG_LINKED    0
#define REG_ROLE      1
#define REG_ID        2
#define REG_MACHINES  3
#define REG_READY     4               /* there is something to be sent */
#define REG_SENT      5
#define REG_STATUS    6               /* what the master tells all, */
#define STATUS_SIZE   10
#define PARTS         0x10            /* and the parts: that to be sent, then those of cabinet 1, 2 ... */

#define NOT_LINKED    5
#define LINK_FRAMES   0xE8            /* the master waits so long for all to be there */

#define ROLE_RELAY    0
#define ROLE_MASTER   1
#define ROLE_SLAVE    2

static void send_frame(model1_comm_t *comm)
{
   if (comm->count < MODEL1_COMM_QUEUE)
      memcpy(comm->queue[(comm->first + comm->count++) & (MODEL1_COMM_QUEUE - 1)], comm->frame, sizeof(comm->frame));
}

static void receive_frame(model1_comm_t *comm)
{
   memcpy(comm->frame, comm->queue[comm->first], sizeof(comm->frame));
   comm->first = (comm->first + 1) & (MODEL1_COMM_QUEUE - 1);
   comm->count--;
}

static void send_data(model1_comm_t *comm, UINT8 kind, unsigned from, unsigned size)
{
   comm->frame[0] = kind;
   memcpy(&comm->frame[1], &comm->ram[from], size);
   send_frame(comm);
}

static void establish(model1_comm_t *comm)
{
   comm->linked            = 1;
   comm->board_side        = 1;
   comm->ram[REG_LINKED]   = 1;
   comm->ram[REG_ID]       = comm->id;
   comm->ram[REG_MACHINES] = comm->machines;
}

/* Where the part of a cabinet is */
static void keep_part(model1_comm_t *comm, unsigned id)
{
   unsigned i;

   for (i = 0; i < MODEL1_COMM_PART; i++)
      comm->ram[(PARTS + id * MODEL1_COMM_PART + i) & (MODEL1_COMM_RAM - 1)] = comm->frame[1 + i];
}

/* A frame while the ring is not complete */
static void find_link(model1_comm_t *comm)
{
   const UINT8 role = comm->ram[REG_ROLE];

   if (comm->frame[0] == FRAME_FIND)
   {
      if (role == ROLE_MASTER)        /* it has been all the way around */
      {
         comm->id       = 1;
         comm->machines = comm->frame[1];
         comm->timer    = 0;
         return;
      }
      if (role == ROLE_SLAVE)
         comm->id       = ++comm->frame[1];
      send_frame(comm);
   }
   else if (comm->frame[0] == FRAME_FOUND)
   {
      if (role == ROLE_SLAVE || role == ROLE_RELAY)
      {
         comm->machines = comm->frame[1];
         send_frame(comm);
      }
      establish(comm);
   }
}

/* A frame once it is */
static void exchange(model1_comm_t *comm)
{
   const UINT8 kind = comm->frame[0];

   if (kind && kind <= comm->machines)
   {
      if (kind == comm->id)
         return;
      keep_part(comm, kind);
   }
   else if (comm->ram[REG_ROLE] == ROLE_MASTER || (kind != FRAME_VBLANK && kind != FRAME_STATUS))
      return;
   else if (kind == FRAME_STATUS)
      memcpy(&comm->ram[REG_STATUS], &comm->frame[1], STATUS_SIZE);
   send_frame(comm);
}

void model1_comm_run(model1_comm_t *comm)
{
   const bool is_master = comm->ram[REG_ROLE] == ROLE_MASTER;
   unsigned left;

   if (!comm->enabled)
      return;
   if (!comm->linked)
   {
      comm->ram[REG_LINKED] = NOT_LINKED;
      /* One that is sent on comes back in the next frame */
      for (left = comm->count; left && !comm->linked; left--)
      {
         receive_frame(comm);
         find_link(comm);
      }
      if (is_master && !comm->linked)
      {
         if (comm->timer > 1)
            comm->timer--;
         else
         {
            comm->frame[0] = comm->timer ? FRAME_FIND : FRAME_FOUND;
            comm->frame[1] = comm->timer ? 1 : comm->machines;
            send_frame(comm);
            if (!comm->timer)
               establish(comm);
         }
      }
   }
   if (!comm->linked)
      return;

   for (left = comm->count; left; left--)
   {
      receive_frame(comm);
      exchange(comm);
   }
   if (comm->id)
   {
      if (comm->ram[REG_READY])
      {
         send_data(comm, comm->id, PARTS, MODEL1_COMM_PART);
         keep_part(comm, comm->id);
      }
      if (is_master)
      {
         send_data(comm, FRAME_STATUS, REG_STATUS, STATUS_SIZE);
         comm->frame[0] = FRAME_VBLANK;
         comm->frame[1] = 1;
         send_frame(comm);
      }
   }
   comm->ram[REG_SENT] = 0;
}

UINT8 model1_comm_read(const model1_comm_t *comm, unsigned reg)
{
   return reg ? (UINT8)(comm->game_side | (comm->board_side ? 0 : 0x80) | 0x7E) : (UINT8)(comm->enabled | 0xFE);
}

void model1_comm_write(model1_comm_t *comm, unsigned reg, UINT8 data)
{
   if (reg)
   {
      if (comm->enabled)
         comm->game_side = data & 1;
      return;
   }
   comm->enabled         = data & 1;
   if (!comm->enabled)
   {
      comm->board_side   = 0;
      return;
   }
   comm->linked          = 0;
   comm->id              = 0;
   comm->machines        = 0;
   comm->timer           = LINK_FRAMES;
}

/* The RAM stays */
void model1_comm_reset(model1_comm_t *comm)
{
   comm->enabled    = 0;
   comm->linked     = 0;
   comm->game_side  = 0;
   comm->board_side = 0;
   comm->timer      = 0;
   comm->count      = 0;
}

void model1_comm_save_state(const model1_comm_t *comm, blockfile_t *file)
{
   blockfile_new_block(file, "Model 1 Comm", "");
   blockfile_write(file, comm, sizeof(*comm));
}

void model1_comm_load_state(model1_comm_t *comm, blockfile_t *file)
{
   if (!blockfile_find_block(file, "Model 1 Comm"))
   {
      ErrorLog("Unable to load the Model 1 communication board. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, comm, sizeof(*comm));
   comm->first &= MODEL1_COMM_QUEUE - 1;
   if (comm->count > MODEL1_COMM_QUEUE)
      comm->count = 0;
}
