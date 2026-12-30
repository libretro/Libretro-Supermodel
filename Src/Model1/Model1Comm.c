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

#include <retro_miscellaneous.h>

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

#define LOOKING_MOST  24              /* bytes of frames that look for others: there is to be room for the data */

#define ROLE_RELAY    0
#define ROLE_MASTER   1
#define ROLE_SLAVE    2

/* How much of a frame there is, without the first byte */
static unsigned frame_size(UINT8 kind)
{
   switch (kind)
   {
      case FRAME_FIND:
      case FRAME_FOUND:
      case FRAME_VBLANK: return 1;
      case FRAME_STATUS: return STATUS_SIZE;
      default:           return MODEL1_COMM_PART;
   }
}

/* To the others, or back to this one if it is alone */
static void send_frame(model1_comm_t *comm)
{
   model1_comm_state_t *s = &comm->state;
   const unsigned size    = 1 + frame_size(s->frame[0]);

   if (comm->ring.cabinets < 2)
   {
      if (s->count < MODEL1_COMM_QUEUE)
         memcpy(s->queue[(s->first + s->count++) & (MODEL1_COMM_QUEUE - 1)], s->frame, sizeof(s->frame));
   }
   else if (s->sent_size + size <= sizeof(s->sent))
   {
      memcpy(&s->sent[s->sent_size], s->frame, size);
      s->sent_size       += size;
   }
}

static void receive_frame(model1_comm_state_t *s)
{
   memcpy(s->frame, s->queue[s->first], sizeof(s->frame));
   s->first = (s->first + 1) & (MODEL1_COMM_QUEUE - 1);
   s->count--;
}

static void send_data(model1_comm_t *comm, UINT8 kind, unsigned from)
{
   comm->state.frame[0] = kind;
   memcpy(&comm->state.frame[1], &comm->state.ram[from], frame_size(kind));
   send_frame(comm);
}

static void establish(model1_comm_state_t *s)
{
   s->linked            = MODEL1_COMM_LINKED;
   s->board_side        = 1;
   s->ram[REG_LINKED]   = 1;
   s->ram[REG_ID]       = s->id;
   s->ram[REG_MACHINES] = s->machines;
   InfoLog("Model 1 communication board: linked, number %u of %u.", s->id, s->machines);
}

/* Where the part of a cabinet is */
static void keep_part(model1_comm_state_t *s, unsigned id, const UINT8 *part)
{
   unsigned i;

   for (i = 0; i < MODEL1_COMM_PART; i++)
      s->ram[(PARTS + id * MODEL1_COMM_PART + i) & (MODEL1_COMM_RAM - 1)] = part[i];
}

/* A frame while the ring is not complete */
static void find_link(model1_comm_t *comm)
{
   model1_comm_state_t *s = &comm->state;
   const UINT8 role       = s->ram[REG_ROLE];

   if (s->frame[0] == FRAME_FIND)
   {
      if (role == ROLE_MASTER)        /* it has been all the way around */
      {
         s->id       = 1;
         s->machines = s->frame[1];
         s->timer    = 0;
         return;
      }
      if (role == ROLE_SLAVE)
         s->id       = ++s->frame[1];
      send_frame(comm);
   }
   else if (s->frame[0] == FRAME_FOUND)
   {
      if (role == ROLE_SLAVE || role == ROLE_RELAY)
      {
         s->machines = s->frame[1];
         send_frame(comm);
      }
      establish(s);
   }
}

/* A frame of another cabinet once it is. False if it is for none but this one, or from it. */
static bool exchange(model1_comm_state_t *s, const UINT8 *frame)
{
   const UINT8 kind = frame[0];

   if (kind && kind <= s->machines)
   {
      if (kind == s->id)
         return false;
      keep_part(s, kind, &frame[1]);
   }
   else if (s->ram[REG_ROLE] == ROLE_MASTER || (kind != FRAME_VBLANK && kind != FRAME_STATUS))
      return false;
   else if (kind == FRAME_STATUS)
      memcpy(&s->ram[REG_STATUS], &frame[1], STATUS_SIZE);
   return true;
}

/* Without a link, or with one that is no more */
static void look_for_others(model1_comm_t *comm)
{
   model1_comm_state_t *s = &comm->state;
   unsigned left;

   s->ram[REG_LINKED]     = NOT_LINKED;
   /* One that is sent on comes back in the next frame */
   for (left = s->count; left && !s->linked; left--)
   {
      receive_frame(s);
      find_link(comm);
   }
   if (s->ram[REG_ROLE] != ROLE_MASTER || s->linked)
      return;
   if (s->timer > 1)
      s->timer--;
   else if (comm->ring.cabinets < 2 || comm->ring.state.is_linked)
   {
      s->frame[0]         = s->timer ? FRAME_FIND : FRAME_FOUND;
      s->frame[1]         = s->timer ? 1 : s->machines;
      send_frame(comm);
      if (!s->timer)
         establish(s);
   }
}

/* The same with what is to be sent to others in mind */
static void look(model1_comm_t *comm)
{
   model1_comm_state_t *s = &comm->state;

   if (s->looking_size > LOOKING_MOST)
      s->looking_size     = 0;        /* the master sends it again and again */
   s->sent_size           = s->looking_size;
   look_for_others(comm);
   s->looking_size        = s->sent_size;
}

static void run_linked(model1_comm_t *comm)
{
   model1_comm_state_t *s = &comm->state;
   unsigned left;

   /* If another one is late what has not gone out is old */
   s->sent_size           = s->looking_size;
   for (left = s->count; left; left--)
   {
      receive_frame(s);
      if (comm->ring.cabinets < 2 && exchange(s, s->frame))
         send_frame(comm);
   }
   if (s->id)
   {
      if (s->ram[REG_READY])
      {
         send_data(comm, s->id, PARTS);
         keep_part(s, s->id, &s->frame[1]);
      }
      if (s->ram[REG_ROLE] == ROLE_MASTER)
      {
         send_data(comm, FRAME_STATUS, REG_STATUS);
         s->frame[0]      = FRAME_VBLANK;
         s->frame[1]      = 1;
         send_frame(comm);
      }
   }
   s->ram[REG_SENT]       = 0;
}

void model1_comm_run(model1_comm_t *comm)
{
   model1_comm_state_t *s = &comm->state;

   if (s->enabled)
   {
      if (s->linked == MODEL1_COMM_LINKED && comm->ring.cabinets > 1 && !comm->ring.state.is_linked)
      {
         ErrorLog("Model 1 communication board: the link is lost.");
         s->linked        = MODEL1_COMM_FAILED;
      }
      if (s->linked == MODEL1_COMM_FAILED)
         s->ram[REG_LINKED] = 0xFF;
      else
      {
         if (s->linked == MODEL1_COMM_LOOKING)
            look(comm);
         if (s->linked == MODEL1_COMM_LINKED)
            run_linked(comm);
      }
   }
   net_ring_exchange(&comm->ring);
}

static const UINT8 *give(void *object, UINT32 *size)
{
   model1_comm_state_t *s = &((model1_comm_t *)object)->state;

   *size                  = s->sent_size;
   s->sent_size           = 0;
   s->looking_size        = 0;
   return s->sent;
}

/* What looks for others goes from one to the next, and the rest is for everybody */
static void take(void *object, const UINT8 *data, UINT32 size, bool is_previous)
{
   model1_comm_state_t *s = &((model1_comm_t *)object)->state;
   UINT32 at, length;

   if (!s->enabled)
      return;
   for (at = 0; at < size; at += length)
   {
      const UINT8 *frame  = &data[at];

      length              = 1 + frame_size(frame[0]);
      if (length > size - at)
         return;
      if (s->linked == MODEL1_COMM_LINKED)
         exchange(s, frame);
      else if (s->linked == MODEL1_COMM_LOOKING && is_previous && (frame[0] == FRAME_FIND || frame[0] == FRAME_FOUND)
            && s->count < MODEL1_COMM_QUEUE)
         memcpy(s->queue[(s->first + s->count++) & (MODEL1_COMM_QUEUE - 1)], frame, length);
   }
}

UINT8 model1_comm_read(const model1_comm_t *comm, unsigned reg)
{
   const model1_comm_state_t *s = &comm->state;

   return reg ? (UINT8)(s->game_side | (s->board_side ? 0 : 0x80) | 0x7E) : (UINT8)(s->enabled | 0xFE);
}

void model1_comm_write(model1_comm_t *comm, unsigned reg, UINT8 data)
{
   model1_comm_state_t *s = &comm->state;

   if (reg)
   {
      if (s->enabled)
         s->game_side     = data & 1;
      return;
   }
   s->enabled             = data & 1;
   if (!s->enabled)
   {
      s->board_side       = 0;
      return;
   }
   s->linked              = MODEL1_COMM_LOOKING;
   s->id                  = 0;
   s->machines            = 0;
   s->timer               = LINK_FRAMES;
   /* Others go on sending until it is there */
   if (comm->ring.cabinets > 1)
      s->count            = 0;
}

const char *model1_comm_family(const char *name, const char *parent)
{
   static const char *const families[] = { "vformula", "vr", "wingwar" };
   unsigned i;

   for (i = 0; i < ARRAY_SIZE(families); i++)
      if (!strcmp(name, families[i]))
         return families[i];
   for (i = 0; i < ARRAY_SIZE(families); i++)
      if (!strcmp(parent, families[i]))
         return families[i];
   return NULL;
}

void model1_comm_connect(model1_comm_t *comm, const char *family, unsigned cabinets)
{
   static const net_ring_calls_t calls = { give, take };

   comm->ring.calls       = &calls;
   comm->ring.board       = comm;
   comm->ring.name        = "Model 1 communication board";
   comm->ring.wiring      = NET_RING_ALL;
   comm->ring.part_most   = MODEL1_COMM_BLOCK;
   comm->ring.parts       = comm->state.parts[0];
   comm->ring.part_sizes  = comm->state.part_sizes;
   net_ring_connect(&comm->ring, family, cabinets);
}

/* The RAM stays */
void model1_comm_reset(model1_comm_t *comm)
{
   model1_comm_state_t *s = &comm->state;

   s->enabled             = 0;
   s->linked              = MODEL1_COMM_LOOKING;
   s->game_side           = 0;
   s->board_side          = 0;
   s->timer               = 0;
   s->count               = 0;
   s->sent_size           = 0;
   s->looking_size        = 0;
   comm->ring.state.is_linked = 0;
   net_ring_unplug(&comm->ring, "");
}

void model1_comm_save_state(const model1_comm_t *comm, blockfile_t *file)
{
   blockfile_new_block(file, "Model 1 Comm 2", "");
   blockfile_write(file, &comm->state, sizeof(comm->state));
   blockfile_write(file, &comm->ring.state, sizeof(comm->ring.state));
}

void model1_comm_load_state(model1_comm_t *comm, blockfile_t *file)
{
   model1_comm_state_t *s = &comm->state;
   const UINT32 number    = comm->ring.state.ring;

   if (!blockfile_find_block(file, "Model 1 Comm 2"))
   {
      ErrorLog("Unable to load the Model 1 communication board. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, s, sizeof(*s));
   blockfile_read(file, &comm->ring.state, sizeof(comm->ring.state));
   s->first              &= MODEL1_COMM_QUEUE - 1;
   if (s->count > MODEL1_COMM_QUEUE)
      s->count            = 0;
   s->sent_size           = MIN(s->sent_size, sizeof(s->sent));
   s->looking_size        = MIN(s->looking_size, s->sent_size);
   net_ring_check_state(&comm->ring, number);
}
