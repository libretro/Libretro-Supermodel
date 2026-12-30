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
 * Namco22Link.c
 *
 * The C139: see Namco22Link.h. Its registers:
 *
 *    0   read: bit 1 something came in, bit 2 nothing is being sent. Written: an interrupt is
 *        acknowledged, and without bit 1 what came in is seen.
 *    1   interrupts that are off: bit 1 for what comes in, bit 2 for what is sent. One that
 *        there was is off after it.
 *    2   bit 0: words of the RAM get bit 1 as their ninth
 *    5   words to be sent, which starts it. When it is done this is 0.
 *    6   where in the ring what comes in goes, and
 *    7   what is sent is. Both move on, and stay in their half of the RAM.
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "Namco22Link.h"
#include "Network/net_port.h"
#include "OSD/Logger.h"
#include "OSD/libretro/board_thread.h"
#include "OSD/libretro/net_link.h"
#include "OSD/libretro/net_packet.h"

#define IRQ_RECEIVED 2
#define IRQ_SENT     4

#define HALF         (NAMCO22_LINK_WORDS / 2)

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

/******************************************************************************
 The chip
******************************************************************************/

UINT16 namco22_link_read_ram(const namco22_link_t *link, unsigned index)
{
   return link->state.ram[index & (NAMCO22_LINK_WORDS - 1)];
}

void namco22_link_write_ram(namco22_link_t *link, unsigned index, UINT32 data, UINT32 mask)
{
   const UINT16 *reg = link->state.reg;
   UINT16 *word      = &link->state.ram[index & (NAMCO22_LINK_WORDS - 1)];

   *word = (UINT16)((*word & ~(mask & 0x1FF)) | (data & mask & 0x1FF));
   if ((reg[2] & 1) && (mask & 0xFF))
      *word = (UINT16)((*word & 0xFF) | (reg[2] & 2) << 7);
}

UINT16 namco22_link_read(const namco22_link_t *link, unsigned reg)
{
   const namco22_link_state_t *s = &link->state;

   reg &= 7;
   if (reg == 0)
      return (UINT16)((s->received ? 2 : 0) | (s->sending ? 0 : 4));
   if (reg == 5 && !s->sending)
      return 0;
   return s->reg[reg];
}

/* How many bytes at the start of @data the oldest blocks have, of which there are to be @room less */
static UINT32 oldest(const UINT8 *data, UINT32 size, UINT32 room)
{
   UINT32 at = 0;

   while (at < room && at < size)
      at += 2 + 2 * get16(&data[at]);
   return MIN(at, size);
}

static void transmit(namco22_link_state_t *s)
{
   const UINT32 count = s->reg[5] & 0x1FF;
   const UINT32 half  = s->reg[7] & HALF;
   const UINT32 size  = 2 + 2 * count;
   UINT8 *to;
   UINT32 i;

   if (s->sent_size + size > NAMCO22_LINK_BLOCK)
   {
      const UINT32 lost = oldest(s->sent, s->sent_size, s->sent_size + size - NAMCO22_LINK_BLOCK);
      s->sent_size     -= lost;
      memmove(s->sent, s->sent + lost, s->sent_size);
   }
   to            = &s->sent[s->sent_size];
   s->sent_size += size;
   put16(to, count);
   for (i = 0; i < count; i++)
      put16(&to[2 + 2 * i], s->ram[half | ((s->reg[7] + i) & (HALF - 1))]);
   /* Time Crisis II sets it for the first piece of a long message only */
   s->reg[7]     = (UINT16)((s->reg[7] & ~(HALF - 1)) | ((s->reg[7] + count) & (HALF - 1)));
}

/* The next one of those that wait goes to the ring in the RAM */
static void receive_block(namco22_link_state_t *s)
{
   const UINT8 *from  = &s->waiting[s->waiting_from];
   const UINT32 count = get16(from);
   UINT32 i;

   for (i = 0; i < count; i++)
      s->ram[HALF | ((s->reg[6] + i) & (HALF - 1))] = (UINT16)(get16(&from[2 + 2 * i]) & 0x1FF);
   s->reg[6]        = (UINT16)((s->reg[6] & ~(HALF - 1)) | ((s->reg[6] + count) & (HALF - 1)));
   s->received      = 1;
   s->waiting_from += 2 + 2 * count;
   s->waiting_size -= 2 + 2 * count;
   if (!s->waiting_size)
      s->waiting_from = 0;
}

void namco22_link_write(namco22_link_t *link, unsigned reg, UINT32 data, UINT32 mask)
{
   namco22_link_state_t *s = &link->state;

   reg &= 7;
   s->reg[reg] = (UINT16)((s->reg[reg] & ~mask) | (data & mask));
   if (reg == 0)
   {
      s->requests = 0;
      if (!(s->reg[0] & 2))
         s->received = 0;
   }
   else if (reg == 1)
      s->reg[1] &= 0xF;
   else if (reg == 5 && (s->reg[5] & 0x1FF) && !s->sending)
   {
      transmit(s);
      s->sending = 1;
   }
}

bool namco22_link_run(namco22_link_t *link, bool irq_enabled)
{
   namco22_link_state_t *s = &link->state;
   unsigned causes         = 0;

   if (s->sending)
      s->sending--;
   if (!s->received && s->waiting_size)
      receive_block(s);
   if (s->received)
      causes |= IRQ_RECEIVED;
   if (!s->sending)
      causes |= IRQ_SENT;
   causes &= ~(unsigned)s->reg[1];
   if (!causes || !irq_enabled)
      return false;
   s->reg[1]  |= (UINT16)causes;
   s->requests = 1;
   return true;
}

/******************************************************************************
 Messages

 They are little endian:

    0  SN22
    4  the version of the protocol
    5  what it is
    6  hello: the sender knows of all
    8  the family of games
   12  the sender's ring, which is another one when it has started to look for others again
   16  hello: the number of cabinets; part: which frame it is of
   20  the size of what follows
******************************************************************************/

#define PROTOCOL       1
#define HEADER_SIZE    24

enum message_type
{
   MESSAGE_HELLO = 1,                 /* netplay: often, until all are there */
   MESSAGE_PART
};

#define HELLO_FRAMES   8              /* from one to the next */
#define NODE_AGE       60             /* it is forgotten without one for so long */

/* Waiting for another cabinet is bounded by the number of polls */
#define WAIT_POLLS     250
#define WAIT_POLL_US   1000

static void make_header(const namco22_link_t *link, UINT8 *header, enum message_type type, UINT32 number, UINT32 size)
{
   memcpy(header, "SN22", 4);
   header[4] = PROTOCOL;
   header[5] = (UINT8)type;
   header[6] = link->state.num_nodes == link->cabinets - 1;
   header[7] = 0;
   put32(header + 8, link->family);
   put32(header + 12, link->state.ring);
   put32(header + 16, number);
   put32(header + 20, size);
}

static bool is_message(const namco22_link_t *link, const UINT8 *data, size_t size)
{
   return size >= HEADER_SIZE && !memcmp(data, "SN22", 4) && data[4] == PROTOCOL && get32(data + 8) == link->family;
}

static void send(const namco22_link_t *link, enum message_type type, UINT32 number, const UINT8 *data, UINT32 size)
{
   UINT8 packet[HEADER_SIZE + NAMCO22_LINK_BLOCK];

   make_header(link, packet, type, number, size);
   if (size)
      memcpy(packet + HEADER_SIZE, data, size);
   net_packet_send(packet, HEADER_SIZE + size);
}

/******************************************************************************
 The cable
******************************************************************************/

/* It is as if it had not been there. The others hear of it by the number. */
static void unplug(namco22_link_t *link, const char *why)
{
   namco22_link_state_t *s = &link->state;

   if (s->is_linked)
   {
      InfoLog("C139: %s, looking for the others again.", why);
      link->was_lost = true;
   }
   s->is_linked     = 0;
   s->said_complete = 0;
   s->num_nodes     = 0;
   s->have[0]       = 0;
   s->have[1]       = 0;
   s->hello_timer   = 0;
   s->exchanges     = 0;
   s->ring++;
}

/* Whether data that are complete have come in, for the chip to receive */
static bool is_data(const UINT8 *data, UINT32 size)
{
   UINT32 at = 0;

   while (at + 2 <= size && get16(&data[at]) < 0x200)
      at += 2 + 2 * get16(&data[at]);
   return at == size;
}

static void take_data(namco22_link_state_t *s, const UINT8 *data, UINT32 size)
{
   if (!size || size > NAMCO22_LINK_BLOCK || !is_data(data, size))
      return;
   if (s->waiting_from + s->waiting_size + size > sizeof(s->waiting))
   {
      UINT32 lost = 0;
      if (s->waiting_size + size > sizeof(s->waiting))
         lost            = oldest(&s->waiting[s->waiting_from], s->waiting_size, s->waiting_size + size - sizeof(s->waiting));
      s->waiting_size   -= lost;
      memmove(s->waiting, &s->waiting[s->waiting_from + lost], s->waiting_size);
      s->waiting_from    = 0;
   }
   memcpy(&s->waiting[s->waiting_from + s->waiting_size], data, size);
   s->waiting_size      += size;
}

static unsigned find_node(const namco22_link_state_t *s, UINT32 id)
{
   unsigned i;

   for (i = 0; i < s->num_nodes && s->nodes[i].id != id; i++);
   return i;
}

/* The one before this one in the ring, or the first one. False if it is not the one with this id, or if this one
 * does not listen. */
static bool listens_to(const namco22_link_t *link, UINT32 id)
{
   const namco22_link_state_t *s = &link->state;
   UINT32 lowest = link->self;
   UINT32 last   = link->self;
   UINT32 before = 0xFFFFFFFF;
   unsigned i;

   for (i = 0; i < s->num_nodes; i++)
   {
      const UINT32 other = s->nodes[i].id;
      lowest             = MIN(lowest, other);
      last               = MAX(last, other);
      if (other < link->self && (before == 0xFFFFFFFF || other > before))
         before          = other;
   }
   if (link->wiring == NAMCO22_LINK_SCREENS)
      return lowest != link->self && lowest == id;
   return id == (before == 0xFFFFFFFF ? last : before);
}

/******************************************************************************
 Netplay
******************************************************************************/

static void receive_hello(namco22_link_t *link, const UINT8 *data, UINT16 sender)
{
   namco22_link_state_t *s = &link->state;
   const UINT32 ring       = get32(data + 12);
   unsigned node           = find_node(s, sender);

   if (get32(data + 16) != link->cabinets)
      return;
   if (s->is_linked)
   {
      if (node == s->num_nodes || s->nodes[node].ring == ring)
         return;
      unplug(link, "another cabinet has started again");
      node                 = 0;
   }
   if (node == s->num_nodes)
   {
      if (node == link->cabinets - 1)
         return;
      s->num_nodes++;
      s->nodes[node].id    = sender;
      s->nodes[node].ring  = ring;
      s->have[0]          &= ~(1u << node);
      s->have[1]          &= ~(1u << node);
   }
   if (s->nodes[node].ring != ring)
   {
      s->nodes[node].ring  = ring;
      s->have[0]          &= ~(1u << node);
      s->have[1]          &= ~(1u << node);
   }
   s->nodes[node].is_complete = data[6];
   s->nodes[node].age         = 0;
}

/* Another one may have everybody's and send its next while this one still waits, or has not heard yet that all are
 * there */
static void receive_part(namco22_link_t *link, const UINT8 *data, UINT32 size, UINT16 sender)
{
   namco22_link_state_t *s = &link->state;
   const unsigned node     = find_node(s, sender);
   const UINT32 next       = get32(data + 16) - s->exchanges;

   if (node == s->num_nodes || s->nodes[node].ring != get32(data + 12) || next > 1 || size > NAMCO22_LINK_BLOCK)
      return;
   if (listens_to(link, sender))
   {
      memcpy(s->parts[next], data + HEADER_SIZE, size);
      s->part_size[next]      = size;
   }
   s->have[next]             |= 1u << node;
   s->nodes[node].is_complete = 1;
   s->nodes[node].age         = 0;
}

static void receive(void *object, const UINT8 *data, size_t size, UINT16 sender)
{
   namco22_link_t *link = (namco22_link_t *)object;

   if (!is_message(link, data, size) || get32(data + 20) != size - HEADER_SIZE)
      return;
   link->self           = net_packet_local_id();
   if (sender == link->self)
      return;
   if (data[5] == MESSAGE_HELLO)
      receive_hello(link, data, sender);
   else if (data[5] == MESSAGE_PART)
      receive_part(link, data, (UINT32)size - HEADER_SIZE, sender);
}

/* All start with the same frame once each of them has said that it knows of all */
static void look_for_others(namco22_link_t *link)
{
   namco22_link_state_t *s = &link->state;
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
   is_complete           = s->num_nodes == link->cabinets - 1;
   if (is_complete != (s->said_complete != 0) || !s->hello_timer--)
   {
      s->hello_timer     = HELLO_FRAMES - 1;
      s->said_complete   = is_complete;
      send(link, MESSAGE_HELLO, link->cabinets, NULL, 0);
   }
   for (i = 0; i < s->num_nodes; i++)
      is_complete       &= s->nodes[i].is_complete != 0;
   if (!is_complete)
      return;
   s->is_linked          = 1;
   link->was_lost        = false;
   InfoLog("C139: %u cabinets are linked.", link->cabinets);
}

static bool wait_for_parts(namco22_link_t *link)
{
   namco22_link_state_t *s = &link->state;
   const UINT32 all        = (1u << (link->cabinets - 1)) - 1;
   unsigned poll;

   for (poll = 0; s->is_linked; poll++)
   {
      if (s->have[0] == all)
         return true;
      if (poll == WAIT_POLLS || !net_packet_active())
         break;
      if (poll)
         board_thread_pause(WAIT_POLL_US);
      net_packet_poll();
   }
   return false;
}

static void exchange_parts(namco22_link_t *link)
{
   namco22_link_state_t *s = &link->state;

   send(link, MESSAGE_PART, s->exchanges, s->sent, s->sent_size);
   if (!wait_for_parts(link))
   {
      /* Or it was heard of, and is unplugged already */
      if (s->is_linked)
         unplug(link, "another cabinet is gone");
      return;
   }
   take_data(s, s->parts[0], s->part_size[0]);
   memcpy(s->parts[0], s->parts[1], s->part_size[1]);
   s->part_size[0]         = s->part_size[1];
   s->part_size[1]         = 0;
   s->have[0]              = s->have[1];
   s->have[1]              = 0;
   s->exchanges++;
}

void namco22_link_exchange(namco22_link_t *link)
{
   namco22_link_state_t *s = &link->state;

   if (link->cabinets > 1 && !link->is_netplay)
      return;                         /* it is still to go to the bus */
   if (link->cabinets > 1 && net_packet_active())
   {
      link->self           = net_packet_local_id();
      net_packet_poll();
      if (!s->is_linked)
         look_for_others(link);
      if (s->is_linked)
         exchange_parts(link);
   }
   else if (s->is_linked)
      unplug(link, "the session has ended");
   s->sent_size            = 0;
}

/******************************************************************************
 The link bus
******************************************************************************/

/* All send and listen between the same two frames, so that there is nothing to agree on */
static size_t link_begin(void *object, unsigned cabinets, unsigned index, UINT8 *header, const UINT8 **segment, size_t *size)
{
   namco22_link_t *link    = (namco22_link_t *)object;
   namco22_link_state_t *s = &link->state;

   *size                   = 0;
   link->piece_left        = 0;
   s->out_size             = s->sent_size;
   s->sent_size            = 0;
   if (cabinets != link->cabinets || index != link->self)
   {
      if (s->is_linked)
         unplug(link, "a cabinet has left the link");
      return 0;
   }
   s->is_linked            = 1;
   memcpy(s->out, s->sent, s->out_size);
   make_header(link, header, MESSAGE_PART, 0, s->out_size);
   *segment                = s->out;
   *size                   = s->out_size;
   return HEADER_SIZE;
}

static UINT8 *link_take(void *object, const UINT8 *data, size_t size, UINT16 sender)
{
   namco22_link_t *link    = (namco22_link_t *)object;
   namco22_link_state_t *s = &link->state;
   const unsigned from     = link->wiring == NAMCO22_LINK_SCREENS ? 0 : (link->self + link->cabinets - 1) % link->cabinets;

   if (sender != from || sender == link->self || !s->is_linked)
      return NULL;
   if (link->piece_left)
   {
      if (size > link->piece_left)
      {
         link->piece_left  = 0;
         return NULL;
      }
      memcpy(&s->parts[0][link->piece_at], data, size);
      link->piece_at      += (unsigned)size;
      link->piece_left    -= (unsigned)size;
      if (!link->piece_left)
         take_data(s, s->parts[0], link->piece_at);
   }
   else if (is_message(link, data, size) && data[5] == MESSAGE_PART && get32(data + 20) <= NAMCO22_LINK_BLOCK)
   {
      link->piece_at       = 0;
      link->piece_left     = get32(data + 20);
   }
   return NULL;
}

static void link_end(void *object)
{
   (void)object;
}

static bool is_ready(const void *link)
{
   return ((const namco22_link_t *)link)->state.is_linked != 0;
}

/* It looks for the others again by itself but on the bus, where they are there or not */
static bool has_failed(const void *link)
{
   const namco22_link_t *l = (const namco22_link_t *)link;
   return l->was_lost && !l->is_netplay;
}

static const net_port_t port =
{
   receive, link_begin, link_take, link_end, is_ready, has_failed
};

/******************************************************************************
 Setup and states
******************************************************************************/

typedef struct game_link
{
   const char *name;
   const char *family;
   enum namco22_link_wiring wiring;
} game_link_t;

static const game_link_t games[] =
{
   { "acedrive",    "acedrive",    NAMCO22_LINK_RING },
   { "victlap",     "victlap",     NAMCO22_LINK_RING },
   { "cybrcomm",    "cybrcomm",    NAMCO22_LINK_RING },
   { "cybrcycc",    "cybrcycc",    NAMCO22_LINK_RING },
   { "raverace",    "raverace",    NAMCO22_LINK_RING },
   { "ridgera2",    "ridgera2",    NAMCO22_LINK_RING },
   { "tokyowar",    "tokyowar",    NAMCO22_LINK_RING },
   { "ridgerac3m",  "ridgerac3m",  NAMCO22_LINK_SCREENS },
   { "driveyes",    "driveyes",    NAMCO22_LINK_SCREENS },
   { "timecrs2",    "timecrs2",    NAMCO22_LINK_SIDES },
   { "timecrs2v2b", "timecrs2",    NAMCO22_LINK_SIDES }
};

static const game_link_t *find_game(const char *name, const char *parent)
{
   unsigned i;

   for (i = 0; i < ARRAY_SIZE(games); i++)
      if (!strcmp(name, games[i].name))
         return &games[i];
   for (i = 0; i < ARRAY_SIZE(games); i++)
      if (!strcmp(parent, games[i].name))
         return &games[i];
   return NULL;
}

const char *namco22_link_family(const char *name, const char *parent)
{
   const game_link_t *game = find_game(name, parent);
   return game ? game->family : NULL;
}

/* The host of netplay has the number 0, and the others theirs in the order that they came. Those who watch have it
 * as well. */
static unsigned find_place(const namco22_link_t *link)
{
   const UINT32 number = link->is_netplay ? (net_packet_active() ? net_packet_local_id() : 0) : link->self;

   if (link->wiring == NAMCO22_LINK_RING || link->cabinets < 2)
      return 0;
   return MIN(number, link->cabinets - 1);
}

void namco22_link_connect(namco22_link_t *link, const char *name, const char *parent, unsigned cabinets)
{
   const game_link_t *game = find_game(name, parent);
   const unsigned on_link  = net_link_cabinets();
   const char *letter;

   link->cabinets          = 1;
   link->is_netplay        = false;
   link->was_lost          = false;
   link->self              = 0;
   link->wiring            = game ? game->wiring : NAMCO22_LINK_RING;
   link->family            = 2166136261u;
   if (game && cabinets >= 2 && (on_link >= 2 || net_packet_supported()))
   {
      link->is_netplay     = on_link < 2;
      link->cabinets       = MIN(link->is_netplay ? cabinets : on_link, NAMCO22_LINK_CABINETS);
      link->self           = (UINT16)(link->is_netplay ? 0 : net_link_index());
      for (letter = game->family; *letter; letter++)
         link->family      = (link->family ^ (UINT8)*letter) * 16777619u;
      InfoLog("C139: %u cabinets, %s.", link->cabinets, link->is_netplay ? "netplay" : "link cable");
   }
   link->place             = find_place(link);
   net_link_connect(&port, link->cabinets > 1 && !link->is_netplay ? link : NULL);
   net_packet_connect(&port, link->cabinets > 1 && link->is_netplay ? link : NULL, link->cabinets);
}

void namco22_link_disconnect(void)
{
   net_link_connect(NULL, NULL);
   net_packet_connect(NULL, NULL, 1);
}

bool namco22_link_has_moved(const namco22_link_t *link)
{
   return link->place != find_place(link);
}

void namco22_link_reset(namco22_link_t *link)
{
   namco22_link_state_t *s = &link->state;

   memset(s->reg, 0, sizeof(s->reg));
   s->reg[1]       = 0xF;
   s->received     = 0;
   s->sending      = 0;
   s->requests     = 0;
   s->sent_size    = 0;
   s->waiting_from = 0;
   s->waiting_size = 0;
   s->is_linked    = 0;
   unplug(link, "");
}

void namco22_link_save_state(const namco22_link_t *link, blockfile_t *file)
{
   blockfile_new_block(file, "Namco C139", "");
   blockfile_write(file, &link->state, sizeof(link->state));
}

void namco22_link_load_state(namco22_link_t *link, blockfile_t *file)
{
   namco22_link_state_t *s = &link->state;
   const UINT32 ring       = s->ring;
   unsigned i;

   if (!blockfile_find_block(file, "Namco C139"))
   {
      namco22_link_reset(link);
      return;
   }
   blockfile_read(file, s, sizeof(*s));
   /* It could come from elsewhere */
   s->num_nodes            = MIN(s->num_nodes, link->cabinets - 1);
   s->sent_size            = MIN(s->sent_size, sizeof(s->sent));
   s->out_size             = MIN(s->out_size, sizeof(s->out));
   for (i = 0; i < 2; i++)
      s->part_size[i]      = MIN(s->part_size[i], sizeof(s->parts[i]));
   s->waiting_from         = MIN(s->waiting_from, sizeof(s->waiting));
   s->waiting_size         = MIN(s->waiting_size, sizeof(s->waiting) - s->waiting_from);
   if (!is_data(&s->waiting[s->waiting_from], s->waiting_size))
      s->waiting_size      = 0;
   if (!is_data(s->sent, s->sent_size))
      s->sent_size         = 0;
   if (link->cabinets < 2)
      s->is_linked         = 0;
   /* Nobody over netplay has gone back with it */
   if (link->cabinets > 1 && link->is_netplay)
   {
      s->ring              = ring;
      unplug(link, "a state was loaded");
   }
}
