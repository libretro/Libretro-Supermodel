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
 * System32Comm.c
 *
 * The communication board of the Sega System 32: see System32Comm.h.
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "System32Comm.h"
#include "OSD/Logger.h"

#define FRAME_FIND    0xFF
#define FRAME_FOUND   0xFE
#define FRAME_STATUS  0xFD
#define FRAME_VBLANK  0xFC

/* What the master tells all */
#define STATUS        5
#define STATUS_SIZE   11

#define LINK_FRAMES   0xE8            /* the master waits so long for all to be there */

#define LOOKING_MOST  24              /* bytes of frames that look for others: there is to be room for the data */

enum { LOOKING = 0, LINKED, FAILED };

/* Where the program of a board has what in its RAM */
typedef struct system32_comm_program
{
   UINT8 linked;                      /* 1 when it is, */
   UINT8 failed;                      /* and FF there when it is not any more */
   UINT8 looking;                     /* what is at the former until then */
   UINT8 role;                        /* which the game sets to one of these: */
   UINT8 master, slave, relay;
   UINT8 id, machines;
   UINT8 ready;                       /* there is something to be sent */
   UINT8 has_greeting;                /* the game wants to hear a "Z80" when it says "V70" */
   UINT8 part_size;
   UINT16 part;                       /* the cabinet's own, */
   UINT16 parts;                      /* and that of the first cabinet */
} system32_comm_program_t;

enum { RAD_RALLY = 0, OUTRUNNERS, SUPER_LAP };

static const system32_comm_program_t programs[] =
{
   { 4, 4, 0, 2, 1, 0, 0xFF, 1, 0, 3, 0, 0x80, 0x480, 0x080 },   /* EPR-14084 */
   { 4, 0, 0, 2, 1, 0, 0x02, 1, 0, 3, 1, 0xE0, 0x710, 0x010 },   /* EPR-15033 */
   { 0, 0, 5, 1, 1, 2, 0x00, 2, 3, 4, 0, 0xE0, 0x010, 0x0F0 }    /* EPR-15612 */
};

/* How much of a frame there is, without the first byte */
static unsigned frame_size(const system32_comm_program_t *p, UINT8 kind)
{
   switch (kind)
   {
      case FRAME_FIND:
      case FRAME_FOUND:
      case FRAME_VBLANK: return 1;
      case FRAME_STATUS: return STATUS_SIZE;
      default:           return p->part_size;
   }
}

/* To the others, or back to this one if it is alone */
static void send_frame(system32_comm_t *comm)
{
   system32_comm_state_t *s = &comm->state;
   const unsigned size    = 1 + frame_size(comm->program, s->frame[0]);

   if (comm->ring.cabinets < 2)
   {
      if (s->count < SYSTEM32_COMM_QUEUE)
         memcpy(s->queue[(s->first + s->count++) & (SYSTEM32_COMM_QUEUE - 1)], s->frame, sizeof(s->frame));
   }
   else if (s->sent_size + size <= sizeof(s->sent))
   {
      memcpy(&s->sent[s->sent_size], s->frame, size);
      s->sent_size       += size;
   }
}

static void receive_frame(system32_comm_state_t *s)
{
   memcpy(s->frame, s->queue[s->first], sizeof(s->frame));
   s->first = (s->first + 1) & (SYSTEM32_COMM_QUEUE - 1);
   s->count--;
}

static void send_data(system32_comm_t *comm, UINT8 kind, unsigned from)
{
   comm->state.frame[0] = kind;
   memcpy(&comm->state.frame[1], &comm->state.ram[from], frame_size(comm->program, kind));
   send_frame(comm);
}

static void establish(system32_comm_t *comm)
{
   const system32_comm_program_t *p = comm->program;
   system32_comm_state_t *s         = &comm->state;

   s->linked            = LINKED;
   s->ram[p->linked]    = 1;
   s->ram[p->id]        = s->id;
   s->ram[p->machines]  = s->machines;
   InfoLog("System 32 communication board: linked, number %u of %u.", s->id, s->machines);
}

/* Where the part of a cabinet is */
static void keep_part(system32_comm_t *comm, unsigned id, const UINT8 *part)
{
   const unsigned size  = comm->program->part_size;
   UINT8 *ram           = comm->state.ram;
   unsigned i;

   for (i = 0; i < size; i++)
      ram[(comm->program->parts + (id - 1) * size + i) & (SYSTEM32_COMM_RAM - 1)] = part[i];
}

/* A frame while the ring is not complete */
static void find_link(system32_comm_t *comm)
{
   system32_comm_state_t *s = &comm->state;
   const system32_comm_program_t *p = comm->program;
   const UINT8 role       = s->ram[p->role];

   if (s->frame[0] == FRAME_FIND)
   {
      if (role == p->master)          /* it has been all the way around */
      {
         s->id       = 1;
         s->machines = s->frame[1];
         s->timer    = 0;
         return;
      }
      if (role == p->slave)
         s->id       = ++s->frame[1];
      send_frame(comm);
   }
   else if (s->frame[0] == FRAME_FOUND)
   {
      if (role == p->slave || role == p->relay)
      {
         s->machines = s->frame[1];
         send_frame(comm);
      }
      establish(comm);
   }
}

/* A frame of another cabinet once it is. False if it is for none but this one, or from it. */
static bool exchange(system32_comm_t *comm, const UINT8 *frame)
{
   system32_comm_state_t *s = &comm->state;
   const UINT8 kind         = frame[0];

   if (kind && kind <= s->machines)
   {
      if (kind == s->id)
         return false;
      keep_part(comm, kind, &frame[1]);
   }
   else if (s->ram[comm->program->role] == comm->program->master || (kind != FRAME_VBLANK && kind != FRAME_STATUS))
      return false;
   else if (kind == FRAME_STATUS)
      memcpy(&s->ram[STATUS], &frame[1], STATUS_SIZE);
   return true;
}

/* Without a link, or with one that is no more */
static void look_for_others(system32_comm_t *comm)
{
   system32_comm_state_t *s = &comm->state;
   unsigned left;

   if (comm->program->has_greeting && s->ram[0] == 'V' && s->ram[1] == '7' && s->ram[2] == '0')
   {
      memset(&s->ram[3], 0, sizeof(s->ram) - 3);
      memcpy(&s->ram[8], "Z80", 3);
   }
   s->ram[comm->program->linked] = comm->program->looking;
   /* One that is sent on comes back in the next frame */
   for (left = s->count; left && !s->linked; left--)
   {
      receive_frame(s);
      find_link(comm);
   }
   if (s->ram[comm->program->role] != comm->program->master || s->linked)
      return;
   if (s->timer > 1)
      s->timer--;
   else if (comm->ring.cabinets < 2 || comm->ring.state.is_linked)
   {
      s->frame[0]         = s->timer ? FRAME_FIND : FRAME_FOUND;
      s->frame[1]         = s->timer ? 1 : s->machines;
      send_frame(comm);
      if (!s->timer)
         establish(comm);
   }
}

/* The same with what is to be sent to others in mind */
static void look(system32_comm_t *comm)
{
   system32_comm_state_t *s = &comm->state;

   if (s->looking_size > LOOKING_MOST)
      s->looking_size     = 0;        /* the master sends it again and again */
   s->sent_size           = s->looking_size;
   look_for_others(comm);
   s->looking_size        = s->sent_size;
}

static void run_linked(system32_comm_t *comm)
{
   system32_comm_state_t *s = &comm->state;
   unsigned left;

   /* If another one is late what has not gone out is old */
   s->sent_size           = s->looking_size;
   for (left = s->count; left; left--)
   {
      receive_frame(s);
      if (comm->ring.cabinets < 2 && exchange(comm, s->frame))
         send_frame(comm);
   }
   if (s->id)
   {
      if (s->ram[comm->program->ready])
      {
         send_data(comm, s->id, comm->program->part);
         keep_part(comm, s->id, &s->frame[1]);
      }
      if (s->ram[comm->program->role] == comm->program->master)
      {
         send_data(comm, FRAME_STATUS, STATUS);
         s->frame[0]      = FRAME_VBLANK;
         s->frame[1]      = 1;
         send_frame(comm);
      }
   }
   s->ram[comm->program->ready] = 0;
}

static void run_board(system32_comm_t *comm)
{
   system32_comm_state_t *s = &comm->state;

   if (s->enabled)
   {
      if (s->linked == LINKED && comm->ring.cabinets > 1 && !comm->ring.state.is_linked)
      {
         ErrorLog("System 32 communication board: the link is lost.");
         s->linked        = FAILED;
      }
      if (s->linked == FAILED)
         s->ram[comm->program->failed] = 0xFF;
      else
      {
         if (s->linked == LOOKING)
            look(comm);
         if (s->linked == LINKED)
            run_linked(comm);
      }
   }
}

void system32_comm_run(system32_comm_t *comm)
{
   if (!comm->program)
      return;
   run_board(comm);
   net_ring_exchange(&comm->ring);
}

static const UINT8 *give(void *object, UINT32 *size)
{
   system32_comm_state_t *s = &((system32_comm_t *)object)->state;

   *size                  = s->sent_size;
   s->sent_size           = 0;
   s->looking_size        = 0;
   return s->sent;
}

/* What looks for others goes from one to the next, and the rest is for everybody */
static void take(void *object, const UINT8 *data, UINT32 size, bool is_previous)
{
   system32_comm_t *comm    = (system32_comm_t *)object;
   system32_comm_state_t *s = &comm->state;
   UINT32 at, length;

   if (!s->enabled)
      return;
   for (at = 0; at < size; at += length)
   {
      const UINT8 *frame  = &data[at];

      length              = 1 + frame_size(comm->program, frame[0]);
      if (length > size - at)
         return;
      if (s->linked == LINKED)
         exchange(comm, frame);
      else if (s->linked == LOOKING && is_previous && (frame[0] == FRAME_FIND || frame[0] == FRAME_FOUND)
            && s->count < SYSTEM32_COMM_QUEUE)
         memcpy(s->queue[(s->first + s->count++) & (SYSTEM32_COMM_QUEUE - 1)], frame, length);
   }
}

UINT8 system32_comm_read(const system32_comm_t *comm, unsigned reg)
{
   const system32_comm_state_t *s = &comm->state;

   return reg ? (UINT8)(s->side | 0xFE) : (UINT8)(s->enabled | 0xFE);
}

void system32_comm_write(system32_comm_t *comm, unsigned reg, UINT8 data)
{
   system32_comm_state_t *s = &comm->state;

   if (reg)
   {
      if (s->enabled)
         s->side           = data & 1;
      return;
   }
   /* Nothing comes of it to turn it on twice */
   if (s->enabled == (data & 1))
      return;
   s->enabled             = data & 1;
   if (!s->enabled)
      return;
   s->linked              = LOOKING;
   s->id                  = 0;
   s->machines            = 0;
   s->timer               = LINK_FRAMES;
   /* Others go on sending until it is there */
   if (comm->ring.cabinets > 1)
      s->count            = 0;
   if (comm->program)
      run_board(comm);
}

static const struct { const char *name; int program; } families[] =
{
   /* The other versions of Stadium Cross never look for others */
   { "radr", RAD_RALLY }, { "scrossa", OUTRUNNERS }, { "orunners", OUTRUNNERS }, { "f1lap", SUPER_LAP }
};

const char *system32_comm_family(const char *name, const char *parent)
{
   unsigned i;

   for (i = 0; i < ARRAY_SIZE(families); i++)
      if (!strcmp(name, families[i].name) || !strcmp(parent, families[i].name))
         return families[i].name;
   return NULL;
}

void system32_comm_connect(system32_comm_t *comm, const char *family, unsigned cabinets)
{
   static const net_ring_calls_t calls = { give, take };
   unsigned i;

   comm->program          = NULL;
   if (!family)
      return;
   for (i = 0; i < ARRAY_SIZE(families); i++)
      if (!strcmp(family, families[i].name))
         comm->program    = &programs[families[i].program];
   comm->ring.calls       = &calls;
   comm->ring.board       = comm;
   comm->ring.name        = "System 32 communication board";
   comm->ring.wiring      = NET_RING_ALL;
   comm->ring.part_most   = SYSTEM32_COMM_BLOCK;
   comm->ring.parts       = comm->state.parts[0];
   comm->ring.part_sizes  = comm->state.part_sizes;
   net_ring_connect(&comm->ring, family, cabinets);
}

void system32_comm_reset(system32_comm_t *comm)
{
   system32_comm_state_t *s = &comm->state;

   s->enabled             = 0;
   s->linked              = LOOKING;
   s->side                = 0;
   s->timer               = 0;
   s->count               = 0;
   s->sent_size           = 0;
   s->looking_size        = 0;
   if (!comm->program)
      return;
   comm->ring.state.is_linked = 0;
   net_ring_unplug(&comm->ring, "");
}

void system32_comm_save_state(const system32_comm_t *comm, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, &comm->state, sizeof(comm->state));
   blockfile_write(file, &comm->ring.state, sizeof(comm->ring.state));
}

void system32_comm_load_state(system32_comm_t *comm, blockfile_t *file, const char *name)
{
   system32_comm_state_t *s = &comm->state;
   const UINT32 number    = comm->ring.state.ring;

   if (!blockfile_find_block(file, name))
   {
      ErrorLog("Unable to load the System 32 communication board. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, s, sizeof(*s));
   blockfile_read(file, &comm->ring.state, sizeof(comm->ring.state));
   s->first              &= SYSTEM32_COMM_QUEUE - 1;
   if (s->count > SYSTEM32_COMM_QUEUE)
      s->count            = 0;
   s->sent_size           = MIN(s->sent_size, sizeof(s->sent));
   s->looking_size        = MIN(s->looking_size, s->sent_size);
   if (comm->program)
      net_ring_check_state(&comm->ring, number);
}
