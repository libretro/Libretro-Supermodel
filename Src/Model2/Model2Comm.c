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

#include <retro_miscellaneous.h>

#include "Model2Comm.h"
#include "Network/net_port.h"
#include "OSD/Logger.h"
#include "OSD/libretro/board_thread.h"
#include "OSD/libretro/net_link.h"
#include "OSD/libretro/net_packet.h"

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

static int role(const model2_comm_state_t *comm)
{
   if (comm->game_side == 1 || comm->ram[REG_ROLE] == ROLE_MASTER)
      return ROLE_MASTER;
   return comm->ram[REG_ROLE] == ROLE_SLAVE ? ROLE_SLAVE : comm->ram[REG_ROLE] ? -1 : ROLE_RELAY;
}

static unsigned data_size(const model2_comm_state_t *comm)
{
   const unsigned size = comm->ram[REG_SIZE] | ((unsigned)comm->ram[REG_SIZE + 1] << 8);

   return size < MODEL2_COMM_FRAME - 1 ? size : MODEL2_COMM_FRAME - 1;
}

static void send_frame(model2_comm_state_t *comm)
{
   if (comm->count < MODEL2_COMM_QUEUE)
      memcpy(comm->queue[(comm->first + comm->count++) & (MODEL2_COMM_QUEUE - 1)], comm->frame, data_size(comm) + 1);
}

static bool receive_frame(model2_comm_state_t *comm)
{
   if (!comm->count)
      return false;
   memcpy(comm->frame, comm->queue[comm->first], data_size(comm) + 1);
   comm->first = (comm->first + 1) & (MODEL2_COMM_QUEUE - 1);
   comm->count--;
   return true;
}

static void send_data(model2_comm_state_t *comm)
{
   comm->frame[0] = comm->id;
   memcpy(&comm->frame[1], &comm->ram[SHARED], data_size(comm));
   send_frame(comm);
}

static void establish(model2_comm_state_t *comm)
{
   comm->linked            = MODEL2_COMM_LINKED;
   comm->ram[REG_LINKED]   = 1;
   comm->ram[REG_ID]       = comm->id;
   comm->ram[REG_MACHINES] = comm->machines;
}

/* A frame while the ring is not complete */
static void find_link(model2_comm_state_t *comm)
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
static void exchange(model2_comm_state_t *comm)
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

/* The vertical blank of a cabinet that is alone */
static void run_alone(model2_comm_state_t *comm)
{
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

/******************************************************************************
 Messages

 They are little endian:

    0  SM2C
    4  the version of the protocol
    5  what it is
    6  the sender's role
    7  hello: it waits for a ring
    8  the family of games
   12  the ring
   16  hello: the number of cabinets; part: which exchange it is for
   20  the size of the part
   22  the size of what follows
******************************************************************************/

#define PROTOCOL       1
#define HEADER_SIZE    24

enum message_type
{
   MESSAGE_HELLO = 1,                 /* netplay: often, until there is a ring */
   MESSAGE_RING,                      /* netplay: the master's. The ids of all follow, by their number. */
   MESSAGE_JOINED,                    /* netplay: the answer to that, to everybody */
   MESSAGE_PART,
   MESSAGE_LEAVE                      /* netplay: the game has turned the board off */
};

#define HELLO_FRAMES   8              /* netplay: from one to the next */

/* Until the game has written its settings. The master does not have to wait any longer, as
 * the number of cabinets is known. Games give up after some seconds and start over, so that
 * cabinets that have not started together might miss each other all the time. */
#define SETTLE_FRAMES  16
#define NEW_FRAMES     1000

/* Waiting for the part of another cabinet is bounded by the number of polls */
#define WAIT_POLLS     250
#define WAIT_POLL_US   1000

static void put16(UINT8 *to, UINT32 value)
{
   to[0] = (UINT8)value;
   to[1] = (UINT8)(value >> 8);
}

static void put32(UINT8 *to, UINT32 value)
{
   put16(to, value);
   put16(to + 2, value >> 16);
}

static UINT32 get16(const UINT8 *from)
{
   return from[0] | ((UINT32)from[1] << 8);
}

static UINT32 get32(const UINT8 *from)
{
   return get16(from) | (get16(from + 2) << 16);
}

/* Of the data of a frame, how much is the cabinet's own */
static UINT32 part_size(const model2_comm_state_t *s)
{
   return get16(&s->ram[REG_OFFSET]);
}

static bool is_waiting(const model2_comm_state_t *s)
{
   return s->enabled && s->linked == MODEL2_COMM_LOOKING && role(s) >= 0 && s->timer <= LINK_FRAMES - SETTLE_FRAMES;
}

static void make_header(const model2_comm_t *comm, UINT8 *header, enum message_type type, UINT32 number, unsigned size)
{
   const model2_comm_state_t *s = &comm->state;

   memcpy(header, "SM2C", 4);
   header[4] = PROTOCOL;
   header[5] = (UINT8)type;
   header[6] = (UINT8)role(s);
   header[7] = is_waiting(s);
   put32(header + 8, comm->family);
   put32(header + 12, s->ring);
   put32(header + 16, number);
   put16(header + 20, part_size(s));
   put16(header + 22, size);
}

static bool is_message(const model2_comm_t *comm, const UINT8 *data, size_t size)
{
   return size >= HEADER_SIZE && !memcmp(data, "SM2C", 4) && data[4] == PROTOCOL && get32(data + 8) == comm->family;
}

static void send(const model2_comm_t *comm, enum message_type type, UINT32 number, const UINT8 *data, unsigned size)
{
   UINT8 packet[HEADER_SIZE + MODEL2_COMM_PART];

   make_header(comm, packet, type, number, size);
   if (size)
      memcpy(packet + HEADER_SIZE, data, size);
   net_packet_send(packet, HEADER_SIZE + size);
}

/******************************************************************************
 The ring
******************************************************************************/

static void fail(model2_comm_state_t *s, const char *why)
{
   if (s->linked != MODEL2_COMM_FAILED)
      ErrorLog("Model 2 communication board: %s.", why);
   s->linked = MODEL2_COMM_FAILED;
}

/* A ring that is new is looked for again: another game may have given up on the link just
 * before there was one. It shows that for some seconds, and then starts over. */
static void lose(model2_comm_state_t *s, const char *why)
{
   if (s->linked == MODEL2_COMM_JOINING || (s->linked == MODEL2_COMM_LINKED && s->exchanges < NEW_FRAMES))
   {
      InfoLog("Model 2 communication board: %s, looking again.", why);
      s->linked      = MODEL2_COMM_LOOKING;
      s->num_nodes   = 0;
      s->is_pending  = 0;
      s->hello_timer = 0;
   }
   else
      fail(s, why);
}

static unsigned find_node(const model2_comm_state_t *s, UINT32 id)
{
   unsigned i;

   for (i = 0; i < s->num_nodes && s->nodes[i].id != id; i++);
   return i;
}

/* All are there, and one is the master */
static bool is_complete(const model2_comm_t *comm)
{
   const model2_comm_state_t *s = &comm->state;
   unsigned masters             = role(s) == ROLE_MASTER;
   unsigned i;

   if (s->num_nodes != comm->cabinets - 1 || !is_waiting(s))
      return false;
   for (i = 0; i < s->num_nodes; i++)
   {
      if (!s->nodes[i].is_waiting)
         return false;
      masters += s->nodes[i].role == ROLE_MASTER;
   }
   return masters == 1;
}

/* The master is the first, then come the others by their id, and last those that only
 * watch */
static bool comes_before(const model2_comm_node_t *a, const model2_comm_node_t *b)
{
   if ((a->role == ROLE_MASTER) != (b->role == ROLE_MASTER))
      return a->role == ROLE_MASTER;
   if ((a->role == ROLE_RELAY) != (b->role == ROLE_RELAY))
      return b->role == ROLE_RELAY;
   return a->id < b->id;
}

/* Sorts the nodes with this one among them. False if what the games want is not to be had. */
static bool make_ring(model2_comm_t *comm)
{
   model2_comm_state_t *s = &comm->state;
   model2_comm_node_t node;
   unsigned i, j;

   node.id                = comm->self;
   node.role              = (UINT8)role(s);
   node.is_waiting        = 1;
   s->nodes[s->num_nodes++] = node;
   for (i = 1; i < s->num_nodes; i++)
   {
      node                = s->nodes[i];
      for (j = i; j && comes_before(&node, &s->nodes[j - 1]); j--)
         s->nodes[j]      = s->nodes[j - 1];
      s->nodes[j]         = node;
   }
   s->position            = find_node(s, comm->self);
   s->part_size           = part_size(s);
   s->have[0]             = 0;
   s->have[1]             = 0;
   s->joined              = 1u << s->position;
   s->exchanges           = 0;
   s->is_pending          = 0;
   if (s->part_size && s->part_size <= MODEL2_COMM_PART && s->part_size + data_size(s) <= MODEL2_COMM_RAM - SHARED)
      return true;
   fail(s, "the game has asked for parts of a size that is not known");
   return false;
}

static void enter_ring(model2_comm_state_t *s)
{
   unsigned i;

   s->machines = 0;
   for (i = 0; i < s->num_nodes; i++)
      s->machines += s->nodes[i].role != ROLE_RELAY;
   s->id       = (UINT8)(role(s) == ROLE_RELAY ? 0 : s->position + 1);
   s->count    = 0;
   establish(s);
   InfoLog("Model 2 communication board: linked, number %u of %u.", s->id, s->machines);
}

/* The game sees the last exchange: the memory that it has the parts in is as if a frame of
 * the cabinet before this one had come in */
static void show_exchange(model2_comm_state_t *s)
{
   const unsigned size    = s->part_size;
   const unsigned end     = size + data_size(s);
   const unsigned players = s->machines;
   UINT8 *shared          = &s->ram[SHARED];
   unsigned i;

   s->is_pending          = 0;
   s->board_side         ^= 1;
   if (role(s) != ROLE_RELAY)
   {
      /* What is left is what they have sent a round ago */
      if (end > players * size)
         memmove(shared + players * size, shared, end - players * size);
      for (i = 1; i < players && (i + 1) * size <= end; i++)
         memcpy(shared + i * size, s->pending[(s->position + i) % players], size);
   }
   else
      for (i = 0; i < players && (i + 2) * size <= end; i++)
         memcpy(shared + (i + 1) * size, s->pending[i], size);
}

static bool wait_for_parts(model2_comm_t *comm, UINT32 all)
{
   model2_comm_state_t *s = &comm->state;
   unsigned poll;

   if (!comm->is_netplay)
      return s->have[0] == all;
   for (poll = 0; ; poll++)
   {
      net_packet_poll();
      if (s->linked != MODEL2_COMM_LINKED)
         return false;
      if (s->have[0] == all)
         return true;
      if (poll == WAIT_POLLS - 1 || !net_packet_active())
         return false;
      board_thread_pause(WAIT_POLL_US);
   }
}

static void exchange_parts(model2_comm_t *comm)
{
   model2_comm_state_t *s = &comm->state;
   const UINT32 all       = ((1u << s->num_nodes) - 1) & ~(1u << s->position);
   unsigned i;

   if (part_size(s) != s->part_size)
   {
      fail(s, "the game has changed the size of the parts");
      return;
   }
   if (s->is_pending)
      show_exchange(s);
   if (comm->is_netplay)
      send(comm, MESSAGE_PART, s->exchanges, &s->ram[SHARED], s->part_size);
   if (!wait_for_parts(comm, all))
   {
      /* Or it has said so, and is lost already */
      if (s->linked == MODEL2_COMM_LINKED)
         lose(s, "another cabinet is gone");
      return;
   }
   for (i = 0; i < s->num_nodes; i++)
      if (i != s->position)
      {
         memcpy(s->pending[i], s->parts[0][i], s->part_size);
         if (s->have[1] & (1u << i))
            memcpy(s->parts[0][i], s->parts[1][i], s->part_size);
      }
   s->have[0]             = s->have[1];
   s->have[1]             = 0;
   s->is_pending          = 1;
   s->read_delay          = 2;
   s->exchanges++;
}

/******************************************************************************
 The others
******************************************************************************/

/* The link bus: all say hello and listen in the same frame, so that all know the same */
static size_t link_begin(void *object, unsigned cabinets, unsigned index, UINT8 *header, const UINT8 **segment, size_t *size)
{
   model2_comm_t *comm    = (model2_comm_t*)object;
   model2_comm_state_t *s = &comm->state;

   *size                  = 0;
   comm->said_hello       = false;
   comm->piece_left       = 0;
   if (s->linked != MODEL2_COMM_LINKED)
      s->num_nodes        = 0;
   if (!s->enabled)
      return 0;
   if (s->linked == MODEL2_COMM_LINKED)
   {
      if (cabinets != comm->cabinets || index != comm->self)
      {
         lose(s, "a cabinet has left the link");
         return 0;
      }
      make_header(comm, header, MESSAGE_PART, s->exchanges, s->part_size);
      *segment            = &s->ram[SHARED];
      *size               = s->part_size;
      return HEADER_SIZE;
   }
   if (!is_waiting(s))
      return 0;
   comm->said_hello       = true;
   make_header(comm, header, MESSAGE_HELLO, comm->cabinets, 0);
   return HEADER_SIZE;
}

static UINT8 *link_take(void *object, const UINT8 *data, size_t size, UINT16 sender)
{
   model2_comm_t *comm    = (model2_comm_t*)object;
   model2_comm_state_t *s = &comm->state;

   if (comm->piece_left)
   {
      UINT8 *piece        = comm->piece;

      if (size > comm->piece_left)
      {
         comm->piece_left = 0;
         return NULL;
      }
      comm->piece_left   -= (unsigned)size;
      if (!piece)
         return NULL;
      comm->piece        += size;
      if (!comm->piece_left)
         s->have[0]      |= 1u << comm->piece_node;
      return piece;
   }
   if (size < HEADER_SIZE)
      return NULL;
   if (data[5] == MESSAGE_PART)
   {
      /* It follows, whether there is a place for it or not */
      const unsigned node = find_node(s, sender);

      comm->piece         = NULL;
      comm->piece_left    = get16(data + 22);
      comm->piece_node    = node;
      if (is_message(comm, data, size) && s->linked == MODEL2_COMM_LINKED && node < s->num_nodes && node != s->position
            && comm->piece_left == s->part_size && get32(data + 16) == s->exchanges)
         comm->piece      = s->parts[0][node];
   }
   else if (is_message(comm, data, size) && data[5] == MESSAGE_HELLO && comm->said_hello && get32(data + 16) == comm->cabinets
         && get16(data + 20) == part_size(s) && s->num_nodes < comm->cabinets - 1)
   {
      s->nodes[s->num_nodes].id           = sender;
      s->nodes[s->num_nodes].role         = data[6];
      s->nodes[s->num_nodes++].is_waiting = data[7];
   }
   return NULL;
}

/* A frame that the machine did not run has no exchange. The others then see that it is gone. */
static void link_end(void *object)
{
   (void)object;
}

/* The master has all: everybody is told, and tells the others that he knows. Only then the
 * first part is sent, so that nobody gets one that he has no place for yet. */
static void join_ring(model2_comm_t *comm)
{
   model2_comm_state_t *s = &comm->state;

   if (!make_ring(comm))
      return;
   s->linked              = MODEL2_COMM_JOINING;
   send(comm, MESSAGE_JOINED, 0, NULL, 0);
}

static void receive_ring(model2_comm_t *comm, const UINT8 *data, unsigned size)
{
   model2_comm_state_t *s = &comm->state;
   const unsigned count   = size / 4;
   bool is_in             = false;
   unsigned i;

   if (!is_waiting(s) || role(s) == ROLE_MASTER || count != comm->cabinets || get16(data + 20) != part_size(s))
      return;
   s->num_nodes           = 0;
   for (i = 0; i < count; i++)
   {
      const UINT8 *node   = data + HEADER_SIZE + i * 4;

      if (get16(node) == comm->self)
      {
         is_in            = node[2] == role(s);
         continue;
      }
      if (s->num_nodes == comm->cabinets - 1)
         return;
      s->nodes[s->num_nodes].id           = (UINT16)get16(node);
      s->nodes[s->num_nodes].role         = node[2];
      s->nodes[s->num_nodes++].is_waiting = 1;
   }
   if (!is_in)
      return;
   s->ring                = get32(data + 12);
   join_ring(comm);
}

static void receive(void *object, const UINT8 *data, size_t size, UINT16 sender)
{
   model2_comm_t *comm    = (model2_comm_t*)object;
   model2_comm_state_t *s = &comm->state;
   unsigned node, rest, next;

   if (!is_message(comm, data, size) || get16(data + 22) != size - HEADER_SIZE || !s->enabled)
      return;
   comm->self             = net_packet_local_id();
   if (sender == comm->self)
      return;
   node                   = find_node(s, sender);
   rest                   = (unsigned)size - HEADER_SIZE;
   switch (data[5])
   {
      case MESSAGE_HELLO:
         if (s->linked != MODEL2_COMM_LOOKING || get32(data + 16) != comm->cabinets || get16(data + 20) != part_size(s))
            break;
         if (node == s->num_nodes)
         {
            if (node == comm->cabinets - 1)
               break;
            s->nodes[node].id     = sender;
            s->num_nodes++;
         }
         s->nodes[node].role      = data[6];
         s->nodes[node].is_waiting = data[7];
         break;
      case MESSAGE_RING:
         receive_ring(comm, data, rest);
         break;
      case MESSAGE_JOINED:
         if (s->linked == MODEL2_COMM_JOINING && node < s->num_nodes && get32(data + 12) == s->ring)
            s->joined            |= 1u << node;
         break;
      case MESSAGE_PART:
         /* Another one may have everybody's and send its next while this one still waits */
         next                     = get32(data + 16) - s->exchanges;
         if ((s->linked == MODEL2_COMM_JOINING || s->linked == MODEL2_COMM_LINKED) && node < s->num_nodes
               && get32(data + 12) == s->ring && next < 2 && rest == s->part_size)
         {
            memcpy(s->parts[next][node], data + HEADER_SIZE, rest);
            s->have[next]        |= 1u << node;
            s->joined            |= 1u << node;
         }
         break;
      case MESSAGE_LEAVE:
         if (node == s->num_nodes)
            break;
         if (s->linked == MODEL2_COMM_LOOKING)
            s->nodes[node].is_waiting = 0;
         else if (get32(data + 12) == s->ring)
            lose(s, "another cabinet has left the ring");
         break;
      default:
         break;
   }
}

/* A frame without a ring over netplay */
static void look_for_others(model2_comm_t *comm)
{
   model2_comm_state_t *s = &comm->state;

   if (!net_packet_active())
      return;
   comm->self             = net_packet_local_id();
   net_packet_poll();
   if (s->linked == MODEL2_COMM_LOOKING)
   {
      if (role(s) == ROLE_MASTER && is_complete(comm))
      {
         UINT8 nodes[MODEL2_COMM_CABINETS * 4];
         unsigned i;

         s->ring++;
         for (i = 0; i < s->num_nodes; i++)
         {
            put16(&nodes[i * 4], s->nodes[i].id);
            nodes[i * 4 + 2] = s->nodes[i].role;
            nodes[i * 4 + 3] = 0;
         }
         put16(&nodes[i * 4], comm->self);
         nodes[i * 4 + 2] = ROLE_MASTER;
         nodes[i * 4 + 3] = 0;
         send(comm, MESSAGE_RING, 0, nodes, (i + 1) * 4);
         join_ring(comm);
      }
      else if (!s->hello_timer--)
      {
         s->hello_timer   = HELLO_FRAMES - 1;
         send(comm, MESSAGE_HELLO, comm->cabinets, NULL, 0);
      }
   }
   if (s->linked == MODEL2_COMM_JOINING)
   {
      if (s->joined == (1u << s->num_nodes) - 1)
         enter_ring(s);
      else if (!s->hello_timer--)
      {
         /* Somebody may have heard it before he heard of the ring */
         s->hello_timer   = HELLO_FRAMES - 1;
         send(comm, MESSAGE_JOINED, 0, NULL, 0);
      }
   }
}

/* The vertical blank */
static void run_linked(model2_comm_t *comm)
{
   model2_comm_state_t *s   = &comm->state;

   if (s->linked == MODEL2_COMM_LOOKING || s->linked == MODEL2_COMM_JOINING)
   {
      s->ram[REG_LINKED]    = 0;
      s->ram[REG_ID]        = 0xFF;
      s->ram[REG_MACHINES]  = 0xFF;
      s->board_side        ^= 1;
      if (s->timer > 1)
         s->timer--;
      if (comm->is_netplay)
         look_for_others(comm);
      else if (comm->said_hello && is_complete(comm) && make_ring(comm))
         enter_ring(s);
      /* The parts are sent at the start of a frame */
      if (!comm->is_netplay)
         return;
   }
   if (s->linked == MODEL2_COMM_LINKED)
      exchange_parts(comm);
   if (s->linked == MODEL2_COMM_FAILED)
      s->ram[REG_LINKED]    = 0xFF;
}

static bool is_ready(const void *comm)
{
   return ((const model2_comm_t*)comm)->state.linked == MODEL2_COMM_LINKED;
}

static bool has_failed(const void *comm)
{
   return ((const model2_comm_t*)comm)->state.linked == MODEL2_COMM_FAILED;
}

static const net_port_t port =
{
   receive, link_begin, link_take, link_end, is_ready, has_failed
};

/******************************************************************************
 The board
******************************************************************************/

const char *model2_comm_family(const char *name, const char *parent)
{
   static const char *const families[] =
   {
      "daytona", "desert", "indy500", "manxtt", "motoraid", "overrev", "powsled", "sgt24h", "skisuprg", "srallyc", "stcc",
      "von", "waverunr"
   };
   unsigned i;

   for (i = 0; i < ARRAY_SIZE(families); i++)
      if (!strcmp(name, families[i]) || !strcmp(parent, families[i]))
         return families[i];
   return NULL;
}

void model2_comm_connect(model2_comm_t *comm, const char *family, unsigned cabinets)
{
   const unsigned on_link = net_link_cabinets();

   comm->cabinets         = 1;
   comm->is_netplay       = false;
   comm->self             = 0;
   comm->family           = 2166136261u;
   if (family && cabinets >= 2 && (on_link >= 2 || net_packet_supported()))
   {
      comm->is_netplay    = on_link < 2;
      comm->cabinets      = MIN(comm->is_netplay ? cabinets : on_link, MODEL2_COMM_CABINETS);
      comm->self          = (UINT16)(comm->is_netplay ? 0 : net_link_index());
      for (; *family; family++)
         comm->family     = (comm->family ^ (UINT8)*family) * 16777619u;
      InfoLog("Model 2 communication board: %u cabinets, %s.", comm->cabinets, comm->is_netplay ? "netplay" : "link cable");
   }
   net_link_connect(&port, comm->cabinets > 1 && !comm->is_netplay ? comm : NULL);
   net_packet_connect(&port, comm->cabinets > 1 && comm->is_netplay ? comm : NULL, comm->cabinets);
}

void model2_comm_run(model2_comm_t *comm)
{
   if (!comm->state.enabled)
      return;
   if (comm->cabinets > 1)
      run_linked(comm);
   else
      run_alone(&comm->state);
}

UINT8 model2_comm_read(model2_comm_t *comm, unsigned reg)
{
   model2_comm_state_t *s = &comm->state;

   if (!reg)
      return s->enabled | 0xFE;
   if (s->read_delay)
      s->read_delay--;
   else if (s->is_pending)
      show_exchange(s);
   else if (s->linked == MODEL2_COMM_LINKED && comm->cabinets == 1)
      exchange(s);
   return s->game_side | 0x7E | (s->board_side ? 0 : 0x80);
}

static void leave_ring(model2_comm_t *comm)
{
   model2_comm_state_t *s = &comm->state;

   if (comm->cabinets > 1 && comm->is_netplay && s->enabled && net_packet_active())
      send(comm, MESSAGE_LEAVE, 0, NULL, 0);
   s->is_pending          = 0;
   s->num_nodes           = 0;
   s->hello_timer         = 0;
}

void model2_comm_write(model2_comm_t *comm, unsigned reg, UINT8 data)
{
   model2_comm_state_t *s = &comm->state;

   if (reg)
   {
      s->game_side        = data & 1;
      return;
   }
   leave_ring(comm);
   s->enabled             = data & 1;
   s->linked              = MODEL2_COMM_LOOKING;
   if (!s->enabled)
   {
      s->game_side        = 0;
      s->board_side       = 0;
      return;
   }
   s->id                  = 0;
   s->machines            = 0;
   s->timer               = LINK_FRAMES;
   memset(s->ram, 0, sizeof(s->ram));
   s->ram[REG_ROLE]       = ROLE_SLAVE;
   s->ram[REG_SIZE]       = 0;
   s->ram[REG_SIZE + 1]   = 0x0E;
   s->ram[REG_OFFSET]     = 0xC0;     /* 180 in Power Sled */
   s->ram[REG_OFFSET + 1] = 1;
   model2_comm_run(comm);
}

void model2_comm_reset(model2_comm_t *comm)
{
   model2_comm_state_t *s = &comm->state;
   const UINT32 ring      = s->ring;

   leave_ring(comm);
   memset(s, 0, sizeof(*s));
   s->ring                = ring;
}

void model2_comm_save_state(const model2_comm_t *comm, blockfile_t *file)
{
   UINT32 tick[2];

   blockfile_new_block(file, "Model 2 Communication", "");
   blockfile_write(file, &comm->state, sizeof(comm->state));
   /* The link's clock */
   tick[0] = (UINT32)net_link_tick();
   tick[1] = (UINT32)(net_link_tick() >> 32);
   blockfile_write(file, tick, sizeof(tick));
}

void model2_comm_load_state(model2_comm_t *comm, blockfile_t *file)
{
   model2_comm_state_t *s = &comm->state;
   UINT32 tick[2];

   if (comm->cabinets > 1 && comm->is_netplay)
      return;                         /* it stays as it is for the others */
   if (!blockfile_find_block(file, "Model 2 Communication"))
   {
      ErrorLog("Unable to load Model 2 communication board state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, s, sizeof(*s));
   if (blockfile_read(file, tick, sizeof(tick)))
      net_link_set_tick(tick[0] | ((UINT64)tick[1] << 32));
   s->first              &= MODEL2_COMM_QUEUE - 1;
   if (s->count > MODEL2_COMM_QUEUE)
      s->count            = 0;
   if (s->num_nodes > MODEL2_COMM_CABINETS || s->position >= MODEL2_COMM_CABINETS || s->part_size > MODEL2_COMM_PART
         || s->machines > MODEL2_COMM_CABINETS)
   {
      s->num_nodes        = 0;
      s->position         = 0;
      s->part_size        = 0;
      s->machines         = 1;
      s->is_pending       = 0;
   }
   /* The ring has to be the one that is there now */
   if (s->linked == MODEL2_COMM_LINKED && (comm->cabinets > 1 ? s->num_nodes != comm->cabinets : s->num_nodes != 0))
      fail(s, "the save state is of another ring");
}
