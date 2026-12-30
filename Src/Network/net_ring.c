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
 * net_ring.c
 *
 * See net_ring.h. The messages are little endian:
 *
 *    0  SNRG
 *    4  the version of the protocol
 *    5  what it is
 *    6  hello: the sender knows of all
 *    8  the family of games
 *   12  the sender's ring, which is another one when it has started to look for others again
 *   16  hello: the number of cabinets; part: which frame it is of
 *   20  the size of what follows
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "net_port.h"
#include "net_ring.h"
#include "OSD/Logger.h"
#include "OSD/libretro/board_thread.h"
#include "OSD/libretro/net_link.h"
#include "OSD/libretro/net_packet.h"

#define PROTOCOL       1
#define HEADER_SIZE    24
#define MESSAGE_SIZE   0x3000         /* the most of one */

enum message_type
{
   MESSAGE_HELLO = 1,                 /* netplay: often, until all are there */
   MESSAGE_PART
};

#define HELLO_FRAMES   8              /* from one to the next */
#define NODE_AGE       60             /* it is forgotten without one for so long */

/* Waiting for another cabinet is bounded by the number of polls. If that was not enough, nobody waits any more until
 * its part is in, for some seconds at most. */
#define WAIT_POLLS     250
#define WAIT_POLL_US   1000
#define LATE_FRAMES    600

static void put32(UINT8 *to, UINT32 value)
{
   to[0] = (UINT8)value;
   to[1] = (UINT8)(value >> 8);
   to[2] = (UINT8)(value >> 16);
   to[3] = (UINT8)(value >> 24);
}

static UINT32 get32(const UINT8 *from)
{
   return from[0] | ((UINT32)from[1] << 8) | ((UINT32)from[2] << 16) | ((UINT32)from[3] << 24);
}

static void make_header(const net_ring_t *ring, UINT8 *header, enum message_type type, UINT32 number, UINT32 size)
{
   memcpy(header, "SNRG", 4);
   header[4] = PROTOCOL;
   header[5] = (UINT8)type;
   header[6] = ring->state.num_nodes == ring->cabinets - 1;
   header[7] = 0;
   put32(header + 8, ring->family);
   put32(header + 12, ring->state.ring);
   put32(header + 16, number);
   put32(header + 20, size);
}

static bool is_message(const net_ring_t *ring, const UINT8 *data, size_t size)
{
   return size >= HEADER_SIZE && !memcmp(data, "SNRG", 4) && data[4] == PROTOCOL && get32(data + 8) == ring->family;
}

static void send(const net_ring_t *ring, enum message_type type, UINT32 number, const UINT8 *data, UINT32 size)
{
   UINT8 packet[MESSAGE_SIZE];

   make_header(ring, packet, type, number, size);
   if (size)
      memcpy(packet + HEADER_SIZE, data, size);
   net_packet_send(packet, HEADER_SIZE + size);
}

/* It is as if it had not been there. The others hear of it by the number. */
void net_ring_unplug(net_ring_t *ring, const char *why)
{
   net_ring_state_t *s = &ring->state;

   if (s->is_linked)
   {
      InfoLog("%s: %s, looking for the others again.", ring->name, why);
      ring->was_lost   = true;
   }
   s->is_linked        = 0;
   s->said_complete    = 0;
   s->is_given         = 0;
   s->late             = 0;
   s->num_nodes        = 0;
   s->have[0]          = 0;
   s->have[1]          = 0;
   s->hello_timer      = 0;
   s->exchanges        = 0;
   s->ring++;
}

/******************************************************************************
 Whose parts there are
******************************************************************************/

#define NO_SLOT 0xFFFFFFFF

static unsigned slots(const net_ring_t *ring)
{
   return ring->wiring == NET_RING_ALL ? NET_RING_CABINETS - 1 : 1;
}

/* Where the part of a node goes, or NO_SLOT if this one does not get it */
static unsigned find_slot(const net_ring_t *ring, unsigned node, bool is_first, bool is_previous)
{
   switch (ring->wiring)
   {
      case NET_RING_ALL:   return node;
      case NET_RING_FIRST: return is_first ? 0 : NO_SLOT;
      default:             return is_previous ? 0 : NO_SLOT;
   }
}

static unsigned find_node(const net_ring_state_t *s, UINT32 id)
{
   unsigned i;

   for (i = 0; i < s->num_nodes && s->nodes[i].id != id; i++);
   return i;
}

static bool is_first(const net_ring_t *ring, UINT32 id)
{
   unsigned i;

   for (i = 0; i < ring->state.num_nodes; i++)
      if (ring->state.nodes[i].id < id)
         return false;
   return ring->self > id;
}

static bool is_previous(const net_ring_t *ring, UINT32 id)
{
   const net_ring_state_t *s = &ring->state;
   UINT32 last   = 0;
   UINT32 before = 0;
   bool is_there = false;
   unsigned i;

   for (i = 0; i < s->num_nodes; i++)
   {
      const UINT32 other = s->nodes[i].id;

      last               = MAX(last, other);
      if (other < ring->self)
      {
         before          = is_there ? MAX(before, other) : other;
         is_there        = true;
      }
   }
   return id == (is_there ? before : last);
}

/******************************************************************************
 Netplay
******************************************************************************/

static void receive_hello(net_ring_t *ring, const UINT8 *data, UINT16 sender)
{
   net_ring_state_t *s     = &ring->state;
   const UINT32 number     = get32(data + 12);
   unsigned node           = find_node(s, sender);

   if (get32(data + 16) != ring->cabinets)
      return;
   if (s->is_linked)
   {
      if (node == s->num_nodes || s->nodes[node].ring == number)
         return;
      net_ring_unplug(ring, "another cabinet has started again");
      node                 = 0;
   }
   if (node == s->num_nodes)
   {
      if (node == ring->cabinets - 1)
         return;
      s->num_nodes++;
      s->nodes[node].id    = sender;
      s->nodes[node].ring  = number + 1;
   }
   if (s->nodes[node].ring != number)
   {
      s->nodes[node].ring  = number;
      s->have[0]          &= ~(1u << node);
      s->have[1]          &= ~(1u << node);
   }
   s->nodes[node].is_complete = data[6];
   s->nodes[node].age         = 0;
}

/* Another one may have everybody's and send its next while this one still waits, or has not heard yet that all are
 * there */
static void receive_part(net_ring_t *ring, const UINT8 *data, UINT32 size, UINT16 sender)
{
   net_ring_state_t *s     = &ring->state;
   const unsigned node     = find_node(s, sender);
   const UINT32 next       = get32(data + 16) - s->exchanges;
   unsigned slot;

   if (node == s->num_nodes || s->nodes[node].ring != get32(data + 12) || next > 1 || size > ring->part_most)
      return;
   slot                    = find_slot(ring, node, is_first(ring, sender), is_previous(ring, sender));
   if (slot != NO_SLOT)
   {
      slot                    += next * slots(ring);
      memcpy(ring->parts + slot * ring->part_most, data + HEADER_SIZE, size);
      ring->part_sizes[slot]   = size;
   }
   s->have[next]             |= 1u << node;
   s->nodes[node].is_complete = 1;
   s->nodes[node].age         = 0;
}

static void receive(void *object, const UINT8 *data, size_t size, UINT16 sender)
{
   net_ring_t *ring = (net_ring_t *)object;

   if (!is_message(ring, data, size) || get32(data + 20) != size - HEADER_SIZE)
      return;
   ring->self       = net_packet_local_id();
   if (sender == ring->self)
      return;
   if (data[5] == MESSAGE_HELLO)
      receive_hello(ring, data, sender);
   else if (data[5] == MESSAGE_PART)
      receive_part(ring, data, (UINT32)size - HEADER_SIZE, sender);
}

/* All start with the same frame once each of them has said that it knows of all */
static void look_for_others(net_ring_t *ring)
{
   net_ring_state_t *s = &ring->state;
   bool is_complete;
   unsigned i, k;

   for (i = 0; i < s->num_nodes; )
      if (++s->nodes[i].age > NODE_AGE)
      {
         s->num_nodes--;
         for (k = i; k < s->num_nodes; k++)
            s->nodes[k]  = s->nodes[k + 1];
         s->have[0]      = 0;
         s->have[1]      = 0;
      }
      else
         i++;
   is_complete           = s->num_nodes == ring->cabinets - 1;
   if (is_complete != (s->said_complete != 0) || !s->hello_timer--)
   {
      s->hello_timer     = HELLO_FRAMES - 1;
      s->said_complete   = is_complete;
      send(ring, MESSAGE_HELLO, ring->cabinets, NULL, 0);
   }
   for (i = 0; i < s->num_nodes; i++)
      is_complete       &= s->nodes[i].is_complete != 0;
   if (!is_complete)
      return;
   s->is_linked          = 1;
   ring->was_lost        = false;
   InfoLog("%s: %u cabinets are linked.", ring->name, ring->cabinets);
}

static bool wait_for_parts(net_ring_t *ring)
{
   net_ring_state_t *s = &ring->state;
   const UINT32 all    = (1u << (ring->cabinets - 1)) - 1;
   const unsigned most = s->late ? 0 : WAIT_POLLS;
   unsigned poll;

   for (poll = 0; s->is_linked; poll++)
   {
      if (s->have[0] == all)
         return true;
      if (poll == most || !net_packet_active())
         break;
      if (poll)
         board_thread_pause(WAIT_POLL_US);
      net_packet_poll();
   }
   return false;
}

static void exchange_parts(net_ring_t *ring)
{
   net_ring_state_t *s  = &ring->state;
   const unsigned count = slots(ring);
   unsigned i;

   if (!s->is_given)
   {
      UINT32 size;
      const UINT8 *data = ring->calls->give(ring->board, &size);

      send(ring, MESSAGE_PART, s->exchanges, data, size);
      s->is_given       = 1;
   }
   if (!wait_for_parts(ring))
   {
      /* Or it was heard of, and is unplugged already */
      if (s->is_linked && (++s->late > LATE_FRAMES || !net_packet_active()))
         net_ring_unplug(ring, "another cabinet is gone");
      return;
   }
   s->is_given          = 0;
   s->late              = 0;
   for (i = 0; i < s->num_nodes; i++)
   {
      const bool previous = is_previous(ring, s->nodes[i].id);
      const unsigned slot = find_slot(ring, i, is_first(ring, s->nodes[i].id), previous);
      UINT8 *part;

      if (slot == NO_SLOT)
         continue;
      part                = ring->parts + slot * ring->part_most;
      ring->calls->take(ring->board, part, ring->part_sizes[slot], previous);
      if (s->have[1] & (1u << i))
      {
         ring->part_sizes[slot] = ring->part_sizes[count + slot];
         memcpy(part, ring->parts + (count + slot) * ring->part_most, ring->part_sizes[slot]);
      }
   }
   s->have[0]             = s->have[1];
   s->have[1]             = 0;
   s->exchanges++;
}

void net_ring_exchange(net_ring_t *ring)
{
   net_ring_state_t *s = &ring->state;
   UINT32 size;

   if (ring->cabinets > 1 && !ring->is_netplay)
      return;                         /* it is still to go to the bus */
   if (ring->cabinets > 1 && net_packet_active())
   {
      ring->self       = net_packet_local_id();
      net_packet_poll();
      if (!s->is_linked)
         look_for_others(ring);
      if (s->is_linked)
      {
         exchange_parts(ring);
         return;
      }
   }
   else if (s->is_linked)
      net_ring_unplug(ring, "the session has ended");
   ring->calls->give(ring->board, &size);
}

/******************************************************************************
 The link bus
******************************************************************************/

/* All send and listen between the same two frames, so that there is nothing to agree on */
static size_t link_begin(void *object, unsigned cabinets, unsigned index, UINT8 *header, const UINT8 **segment, size_t *size)
{
   net_ring_t *ring = (net_ring_t *)object;
   UINT32 part_size;

   *segment         = ring->calls->give(ring->board, &part_size);
   *size            = 0;
   ring->piece_left = 0;
   if (cabinets != ring->cabinets || index != ring->self)
   {
      if (ring->state.is_linked)
         net_ring_unplug(ring, "a cabinet has left the link");
      return 0;
   }
   ring->state.is_linked = 1;
   make_header(ring, header, MESSAGE_PART, 0, part_size);
   *size            = part_size;
   return HEADER_SIZE;
}

static UINT8 *link_take(void *object, const UINT8 *data, size_t size, UINT16 sender)
{
   net_ring_t *ring    = (net_ring_t *)object;
   const bool previous = sender == (ring->self + ring->cabinets - 1) % ring->cabinets;
   UINT8 *part;
   unsigned slot;

   if (sender == ring->self || sender >= ring->cabinets || !ring->state.is_linked)
      return NULL;
   slot                = find_slot(ring, sender < ring->self ? sender : sender - 1u, !sender, previous);
   if (slot == NO_SLOT)
      return NULL;
   part                = ring->parts + slot * ring->part_most;
   if (ring->piece_left)
   {
      if (size > ring->piece_left)
      {
         ring->piece_left = 0;
         return NULL;
      }
      memcpy(part + ring->piece_at, data, size);
      ring->piece_at     += (unsigned)size;
      ring->piece_left   -= (unsigned)size;
      if (!ring->piece_left)
         ring->calls->take(ring->board, part, ring->piece_at, previous);
   }
   else if (is_message(ring, data, size) && data[5] == MESSAGE_PART && get32(data + 20) <= ring->part_most)
   {
      ring->piece_at      = 0;
      ring->piece_left    = get32(data + 20);
   }
   return NULL;
}

/* Nobody has to wait until it does not come back */
static void leave(void *object, UINT16 cabinet)
{
   net_ring_t *ring = (net_ring_t *)object;

   if (ring->state.is_linked && find_node(&ring->state, cabinet) < ring->state.num_nodes)
      net_ring_unplug(ring, "another cabinet has left");
}

static void link_end(void *object)
{
   (void)object;
}

static bool is_ready(const void *ring)
{
   return ((const net_ring_t *)ring)->state.is_linked != 0;
}

/* It looks for the others again by itself but on the bus, where they are there or not */
static bool has_failed(const void *ring)
{
   const net_ring_t *r = (const net_ring_t *)ring;
   return r->was_lost && !r->is_netplay;
}

static const net_port_t port =
{
   receive, leave, link_begin, link_take, link_end, is_ready, has_failed
};

/******************************************************************************
 Setup and states
******************************************************************************/

void net_ring_connect(net_ring_t *ring, const char *family, unsigned cabinets)
{
   const unsigned on_link = net_link_cabinets();

   ring->cabinets         = 1;
   ring->is_netplay       = false;
   ring->was_lost         = false;
   ring->self             = 0;
   ring->family           = 2166136261u;
   if (family && cabinets >= 2 && (on_link >= 2 || net_packet_supported()))
   {
      ring->is_netplay    = on_link < 2;
      ring->cabinets      = MIN(ring->is_netplay ? cabinets : on_link, NET_RING_CABINETS);
      ring->self          = (UINT16)(ring->is_netplay ? 0 : net_link_index());
      for (; *family; family++)
         ring->family     = (ring->family ^ (UINT8)*family) * 16777619u;
      InfoLog("%s: %u cabinets, %s.", ring->name, ring->cabinets, ring->is_netplay ? "netplay" : "link cable");
   }
   net_link_connect(&port, ring->cabinets > 1 && !ring->is_netplay ? ring : NULL);
   net_packet_connect(&port, ring->cabinets > 1 && ring->is_netplay ? ring : NULL, ring->cabinets);
}

void net_ring_disconnect(void)
{
   net_link_connect(NULL, NULL);
   net_packet_connect(NULL, NULL, 1);
}

unsigned net_ring_number(const net_ring_t *ring)
{
   if (ring->cabinets < 2)
      return 0;
   return ring->is_netplay ? (net_packet_active() ? net_packet_local_id() : 0) : ring->self;
}

void net_ring_check_state(net_ring_t *ring, UINT32 number)
{
   net_ring_state_t *s = &ring->state;
   unsigned i;

   s->num_nodes        = MIN(s->num_nodes, ring->cabinets - 1);
   for (i = 0; i < 2 * slots(ring); i++)
      ring->part_sizes[i] = MIN(ring->part_sizes[i], ring->part_most);
   if (ring->cabinets < 2)
      s->is_linked     = 0;
   else if (ring->is_netplay)
   {
      s->ring          = number;
      net_ring_unplug(ring, "a state was loaded");
   }
}
