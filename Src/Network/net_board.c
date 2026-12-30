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
 * net_board.c
 *
 * The network board, simulated. See net_board.h.
 *
 * Communication RAM has two banks, one with the board and one with the main
 * board, which swap at the end of every exchange. From 0x100 on a bank has the
 * segments: the cabinet's own, then those of the cabinets before it in the
 * ring, nearest first, and last its own again.
 */

#include <string.h>

#include <retro_endianness.h>
#include <retro_miscellaneous.h>

#include "OSD/Logger.h"
#include "OSD/libretro/board_thread.h"
#include "OSD/libretro/net_link.h"
#include "OSD/libretro/net_packet.h"
#include "net_board.h"
#include "net_port.h"

#define PROTOCOL_VERSION      3
#define PACKET_HELLO          1
#define PACKET_FRAME          2
#define PACKET_HELLO_REQUEST  3
#define PACKET_HEADER_SIZE    18
/* Over the link the messages have the same header. A hello says the size of the
 * segments, too, and a segment follows its header in messages of its own. */
#define LINK_HELLO_SIZE       (PACKET_HEADER_SIZE + 4)

/* Waiting for a peer's segment is bounded by the number of polls */
#define FRAME_WAIT_POLLS      250
#define FRAME_WAIT_POLL_US    1000

#define SEGMENTS              0x100
#define BANK_SIZE             0x10000
#define RAM_SIZE              0x10000

enum board_type
{
   BOARD_TYPE1 = 0,
   BOARD_TYPE2             /* also has relays, which are in the ring but do not play */
};

struct net_board_family
{
   const char *name;
   enum board_type type;
   bool dirtdvls;          /* has status values of its own */
};

static const struct net_board_family families[] = {
   { "daytona2", BOARD_TYPE1, false },
   { "dirtdvls", BOARD_TYPE2, true  },
   { "harley",   BOARD_TYPE1, false },
   { "lemans24", BOARD_TYPE2, false },
   { "scud",     BOARD_TYPE1, false },
   { "skichamp", BOARD_TYPE1, false },
   { "spikeofe", BOARD_TYPE1, false },
   { "spikeout", BOARD_TYPE1, false },
   { "srally2",  BOARD_TYPE1, false },
   { "von2",     BOARD_TYPE2, false }
};

#define IS_RELAY(board, role) ((board)->family->type == BOARD_TYPE2 && (role) >= 0x8000)

static const char *role_name(const net_board_t *board, UINT16 role)
{
   if (role == 0)
      return "Master";
   return IS_RELAY(board, role) ? "Relay/Satellite" : "Slave";
}

/* Packets are little endian */
static UINT16 read16(const UINT8 *data)
{
   return (UINT16)(data[0] | (data[1] << 8));
}

static UINT32 read32(const UINT8 *data)
{
   return data[0] | (data[1] << 8) | (data[2] << 16) | ((UINT32)data[3] << 24);
}

static void write16(UINT8 *data, UINT16 value)
{
   data[0] = (UINT8)value;
   data[1] = (UINT8)(value >> 8);
}

static void write32(UINT8 *data, UINT32 value)
{
   write16(data, (UINT16)value);
   write16(data + 2, (UINT16)(value >> 16));
}

/* Both RAMs are in the host's byte order */
static UINT16 ram16(const net_board_t *board, unsigned offset)
{
   return *(const UINT16 *)&board->ram[offset];
}

static void comm16(net_board_t *board, unsigned offset, UINT16 value)
{
   *(UINT16 *)&board->comm[offset] = value;
}

static UINT32 family_hash(const struct net_board_family *family)
{
   const char *c;
   UINT32 hash = 2166136261u;

   for (c = family->name; *c; c++)
      hash = (hash ^ (UINT8)*c) * 16777619u;
   return hash;
}

static void enter_error(net_board_t *board, const char *message)
{
   if (board->state != NET_BOARD_ERROR)
      ErrorLog("Network Board: %s", message);
   if (board->family->type == BOARD_TYPE1)
      board->status1 = 0x40;
   else if (board->family->dirtdvls)
      board->status1 = 0x8085;
   board->state = NET_BOARD_ERROR;
}

static const struct net_board_family *find_family(const char *name, const char *parent)
{
   unsigned i;

   for (i = 0; i < sizeof(families) / sizeof(families[0]); i++)
      if (!strcmp(name, families[i].name) || !strcmp(parent, families[i].name))
         return &families[i];
   return NULL;
}

const char *net_board_family_name(const char *name, const char *parent)
{
   const struct net_board_family *family = find_family(name, parent);
   return family ? family->name : NULL;
}

/******************************************************************************
 The frontend's side
******************************************************************************/

static void port_receive(void *board, const UINT8 *data, size_t size, UINT16 sender)
{
   net_board_receive((net_board_t *)board, data, size, sender);
}

static size_t port_begin(void *object, unsigned cabinets, unsigned index, UINT8 *header,
      const UINT8 **segment, size_t *size)
{
   net_board_t *board = (net_board_t *)object;

   if (cabinets != board->cabinets || index != board->id)
      net_board_link_lost(board);
   return net_board_link_begin(board, header, segment, size);
}

static UINT8 *port_take(void *board, const UINT8 *data, size_t size, UINT16 sender)
{
   return net_board_link_receive((net_board_t *)board, data, size, sender);
}

/* The others count on this cabinet's exchange, whether its machine has run in
 * this frame or not */
static void port_end(void *object)
{
   net_board_t *board = (net_board_t *)object;

   if (!board->stepped)
      net_board_run_frame(board);
}

static bool port_is_ready(const void *object)
{
   const net_board_t *board = (const net_board_t *)object;

   return net_board_running(board) && board->state == NET_BOARD_READY;
}

static bool port_has_failed(const void *board)
{
   return ((const net_board_t *)board)->state == NET_BOARD_ERROR;
}

static const net_port_t port =
{
   port_receive, NULL, port_begin, port_take, port_end, port_is_ready, port_has_failed
};

/******************************************************************************
 The board
******************************************************************************/

void net_board_init(net_board_t *board, UINT8 *ram, UINT8 *buffer, const char *name,
      const char *parent, bool connected, unsigned cabinets)
{
   static const char *const transports[] = { "not connected to others", "netplay", "link cable" };

   board->ram      = ram;
   board->buffer   = buffer;
   board->family   = find_family(name, parent);
   board->cabinets = MAX(1, MIN(NET_BOARD_MAX_CABINETS, cabinets));
   board->id       = 0;
   if (connected && !board->family)
      InfoLog("Network Board is not recognized for %s; ignoring the request", name);

   board->attached  = connected && board->family;
   board->transport = NET_BOARD_NO_TRANSPORT;
   if (board->attached && board->cabinets >= 2)
   {
      if (net_link_cabinets() >= 2)
      {
         board->transport = NET_BOARD_LINK;
         board->cabinets  = net_link_cabinets();
         board->id        = (UINT16)net_link_index();
      }
      else if (net_packet_supported())
         board->transport = NET_BOARD_NETPACKET;
   }
   net_board_reset(board);
   net_link_connect(&port, board->transport == NET_BOARD_LINK ? board : NULL);
   net_packet_connect(&port, board->transport == NET_BOARD_NETPACKET ? board : NULL, board->cabinets);
   if (board->attached)
      InfoLog("Network Board connected (%s family; %u cabinets, %s)", board->family->name,
            board->cabinets, transports[board->transport]);
}

void net_board_reset(net_board_t *board)
{
   board->comm           = board->buffer;
   board->external       = board->buffer + BANK_SIZE;
   board->received[0]    = 0;
   board->received[1]    = 0;
   board->node_count     = 0;
   board->hello_interval = 0;
   board->ready_delay    = 0;
   board->state          = NET_BOARD_START;
   board->irq2_ack       = 0;
   board->status0        = 0;
   board->status1        = 0;
   board->counter        = 0;
   board->segment_size   = 0;
   board->role           = 0;
   board->index          = 0;
   board->running        = false;
   board->hello_reply    = false;
   board->hello_due      = false;
   board->hello_sent     = false;
   board->piece_left     = 0;
}

static void build_header(const net_board_t *board, UINT8 *packet, UINT8 type, UINT32 frame,
      unsigned payload)
{
   packet[0] = 'S';
   packet[1] = 'M';
   packet[2] = '3';
   packet[3] = 'N';
   packet[4] = PROTOCOL_VERSION;
   packet[5] = type;
   write16(packet + 6, board->role);
   write32(packet + 8, family_hash(board->family));
   write32(packet + 12, frame);
   write16(packet + 16, (UINT16)payload);
}

static UINT16 segment_setting(const net_board_t *board)
{
   return ram16(board, board->family->type == BOARD_TYPE1 ? 0x404 : 0x204);
}

static void send_hello(net_board_t *board, UINT8 type)
{
   UINT8 packet[PACKET_HEADER_SIZE + 2];

   board->hello_reply = false;
   build_header(board, packet, type, 0, 2);
   write16(packet + PACKET_HEADER_SIZE, (UINT16)board->cabinets);
   net_packet_send(packet, sizeof(packet));
}

static void enter_ready(net_board_t *board)
{
   unsigned i;
   const UINT16 others = (UINT16)(board->cabinets - 1);

   board->segment_size = segment_setting(board);
   if (!board->segment_size
         || SEGMENTS + (board->cabinets + 1) * board->segment_size > BANK_SIZE)
   {
      enter_error(board, "The game reported an invalid network segment size");
      return;
   }

   if (board->family->type == BOARD_TYPE1)
   {
      const UINT16 end = (UINT16)(ram16(board, 0x402) - board->segment_size);

      board->status0 = 0;
      board->status1 = (UINT16)(0x2021 + others * 0x20 + board->index);
      comm16(board, 0x0, ram16(board, 0x400));
      comm16(board, 0x2, others);
      comm16(board, 0x4, board->index);
      comm16(board, 0xa, SWAP16((UINT16)(end - 1)));
      comm16(board, 0xe, SWAP16((UINT16)(end + 0x200)));
   }
   else
   {
      const UINT16 end   = ram16(board, 0x206);
      unsigned playing   = 0;    /* cabinets that do */
      unsigned player    = 0;    /* this one's number among them */

      for (i = 0; i < board->cabinets; i++)
      {
         if (i == board->index)
            player = playing;
         if (!IS_RELAY(board, board->nodes[i].role))
            playing++;
      }
      if (IS_RELAY(board, board->role) && !board->family->dirtdvls)
         player |= 0x80;
      playing--;

      board->status0 = 5;
      board->status1 = (UINT16)(board->family->dirtdvls
            ? 0x7400 | (playing << 4) | player : (playing << 8) | player);
      comm16(board, 0x0, ram16(board, 0x200));
      comm16(board, 0x2, (UINT16)((playing << 8) | others));
      comm16(board, 0x4, (UINT16)((player << 8) | board->index));
      comm16(board, 0xa, SWAP16(end));
      comm16(board, 0xe, SWAP16((UINT16)(end + 0x80)));
   }
   comm16(board, 0x6, 0);
   comm16(board, 0x8, SWAP16((UINT16)(SEGMENTS + board->segment_size)));
   comm16(board, 0xc, SWAP16(SEGMENTS));

   board->counter     = 0;
   board->received[0] = 0;
   board->received[1] = 0;
   /* Lets the other cabinets finish the frame in which they become ready
    * before one of them starts to wait for them in an exchange. Over the
    * link they all become ready in the same frame. */
   board->ready_delay = board->transport == NET_BOARD_LINK ? 0 : 4;
   board->state       = NET_BOARD_READY;
   InfoLog("Network Board link ready: %s, cabinet %u of %u, segment 0x%X bytes",
         role_name(board, board->role), board->index + 1, board->cabinets, board->segment_size);
}

/* The ring is complete once all cabinets have said hello and exactly one is
 * the master. Until then the players may still be setting up their games. */
static void try_ready(net_board_t *board)
{
   unsigned i, j;
   unsigned masters = board->role == 0;
   net_board_node_t node;

   if (board->node_count < board->cabinets - 1)
      return;
   if (board->cabinets == 1 && board->role != 0)
   {
      enter_error(board, "Local loopback requires a native initiating role");
      return;
   }
   for (i = 0; i < board->node_count; i++)
      masters += board->nodes[i].role == 0;
   if (masters != 1)
      return;

   if (board->transport == NET_BOARD_NETPACKET)
      board->id = net_packet_local_id();
   node.id   = board->id;
   node.role = board->role;
   board->nodes[board->node_count++] = node;

   /* The master leads the ring, then it goes by id */
   for (i = 1; i < board->node_count; i++)
   {
      node = board->nodes[i];
      for (j = i; j && (node.role == 0
               || (board->nodes[j - 1].role != 0 && node.id < board->nodes[j - 1].id)); j--)
         board->nodes[j] = board->nodes[j - 1];
      board->nodes[j] = node;
   }
   board->index = 0;
   for (i = 0; i < board->node_count; i++)
      if (board->nodes[i].id == board->id)
         board->index = (UINT16)i;
   enter_ready(board);
}

static void receive_hello(net_board_t *board, UINT8 type, UINT16 role, unsigned cabinets,
      UINT16 sender)
{
   unsigned i;

   /* A game that has not set up its board yet has no role to answer with.
    * Peers repeat their hello while they are testing. Those with another
    * number of cabinets may still change it. */
   if (board->state != NET_BOARD_TESTING && board->state != NET_BOARD_READY)
      return;
   if ((board->family->type == BOARD_TYPE2 && !board->segment_size)
         || cabinets != board->cabinets)
      return;

   if (type == PACKET_HELLO_REQUEST)
      board->hello_reply = true;
   if (board->state == NET_BOARD_READY)
      return;

   for (i = 0; i < board->node_count && board->nodes[i].id != sender; i++);
   if (i == board->node_count)
   {
      if (i == board->cabinets - 1)
      {
         enter_error(board, "More linked cabinets responded than configured");
         return;
      }
      board->nodes[i].id = sender;
      board->node_count++;
      InfoLog("Network Board received peer hello: client=%u, role=%s (%u cabinets expected)",
            sender, role_name(board, role), cabinets);
   }
   board->nodes[i].role = role;
   try_ready(board);
}

static void receive_segment(net_board_t *board, UINT32 frame, UINT16 role, const UINT8 *segment,
      size_t size, UINT16 sender)
{
   unsigned i, next, step;

   if (board->state != NET_BOARD_READY || sender == board->id)
      return;
   for (i = 0; i < board->cabinets && board->nodes[i].id != sender; i++);
   if (i == board->cabinets)
      return;
   if (role != board->nodes[i].role)
   {
      enter_error(board, "A linked cabinet changed Link Mode during play");
      return;
   }

   /* A peer that already has everybody's segment sends its next one while
    * this cabinet still waits. The main board is then done with its bank. */
   next = (UINT16)(frame - board->counter - 1);
   if (next > 1)
      return;
   if (size != board->segment_size)
   {
      enter_error(board, "A peer sent a network segment of the wrong size");
      return;
   }
   step = (board->index + board->cabinets - i) % board->cabinets;
   memcpy((next ? board->external : board->comm) + SEGMENTS + step * size, segment, size);
   board->received[next] |= 1u << i;
}

static bool is_packet(const net_board_t *board, const UINT8 *data, size_t size)
{
   return board->running && size >= PACKET_HEADER_SIZE && !memcmp(data, "SM3N", 4)
      && data[4] == PROTOCOL_VERSION && read32(data + 8) == family_hash(board->family);
}

void net_board_receive(net_board_t *board, const UINT8 *data, size_t size, UINT16 sender)
{
   const UINT8 *payload = data + PACKET_HEADER_SIZE;

   if (!is_packet(board, data, size))
      return;
   if (size != PACKET_HEADER_SIZE + (size_t)read16(data + 16))
      return;
   size -= PACKET_HEADER_SIZE;

   if (data[5] == PACKET_FRAME)
      receive_segment(board, read32(data + 12), read16(data + 6), payload, size, sender);
   else if ((data[5] == PACKET_HELLO || data[5] == PACKET_HELLO_REQUEST) && size == 2)
      receive_hello(board, data[5], read16(data + 6), read16(payload), sender);
}

/* Takes the packets that are there and answers them */
static void poll_peers(net_board_t *board)
{
   net_packet_poll();
   if (board->hello_reply)
      send_hello(board, PACKET_HELLO);
}

static void send_segment(net_board_t *board, UINT32 frame)
{
   /* The header goes in front of the segment for as long as it takes */
   UINT8 saved[PACKET_HEADER_SIZE];
   UINT8 *packet = board->comm + SEGMENTS - PACKET_HEADER_SIZE;

   memcpy(saved, packet, sizeof(saved));
   build_header(board, packet, PACKET_FRAME, frame, board->segment_size);
   net_packet_send(packet, PACKET_HEADER_SIZE + (size_t)board->segment_size);
   memcpy(packet, saved, sizeof(saved));
}

static void exchange(net_board_t *board)
{
   UINT8 *swap;
   UINT8 *segments      = board->comm + SEGMENTS;
   const UINT16 frame   = (UINT16)(board->counter + 1);
   const UINT32 peers   = ((1u << board->cabinets) - 1) & ~(1u << board->index);
   unsigned poll;

   comm16(board, 0x6, SWAP16(frame));
   if (board->transport == NET_BOARD_LINK)
   {
      if (board->received[0] != peers)
      {
         enter_error(board, "A linked cabinet did not send its frame");
         return;
      }
   }
   else if (peers)
   {
      if (!net_packet_active())
      {
         enter_error(board, "Netpacket session ended while the cabinet link was active");
         return;
      }
      send_segment(board, frame);
      for (poll = 0; ; poll++)
      {
         poll_peers(board);
         if (board->state != NET_BOARD_READY)
            return;
         if (board->received[0] == peers)
            break;
         if (poll == FRAME_WAIT_POLLS - 1 || !net_packet_active())
         {
            enter_error(board, "Timed out waiting for the linked-cabinet peer frame");
            return;
         }
         board_thread_pause(FRAME_WAIT_POLL_US);
      }
   }
   memcpy(segments + board->cabinets * board->segment_size, segments, board->segment_size);

   board->counter     = frame;
   board->received[0] = board->received[1];
   board->received[1] = 0;
   swap               = board->comm;
   board->comm        = board->external;
   board->external    = swap;
}

size_t net_board_link_begin(net_board_t *board, UINT8 *header, const UINT8 **segment,
      size_t *size)
{
   *size              = 0;
   board->stepped     = false;
   board->piece_left  = 0;
   board->received[0] = 0;
   board->hello_sent  = false;
   if (!net_board_running(board))
      return 0;
   if (board->state == NET_BOARD_READY)
   {
      /* The game has written it in the frame before the last one */
      build_header(board, header, PACKET_FRAME, (UINT16)(board->counter + 1),
            board->segment_size);
      *segment = board->comm + SEGMENTS;
      *size    = board->segment_size;
      return PACKET_HEADER_SIZE;
   }
   if (board->state == NET_BOARD_TESTING)
   {
      /* Whoever is there says hello in every frame */
      board->node_count = 0;
      if (board->hello_due)
      {
         board->hello_due  = false;
         board->hello_sent = true;
         build_header(board, header, PACKET_HELLO, 0, LINK_HELLO_SIZE - PACKET_HEADER_SIZE);
         write16(header + PACKET_HEADER_SIZE, (UINT16)board->cabinets);
         write16(header + PACKET_HEADER_SIZE + 2, segment_setting(board));
         return LINK_HELLO_SIZE;
      }
   }
   return 0;
}

UINT8 *net_board_link_receive(net_board_t *board, const UINT8 *data, size_t size, UINT16 sender)
{
   unsigned i;

   if (board->piece_left)
   {
      UINT8 *piece = board->piece;

      if (size > board->piece_left)
      {
         board->piece_left = 0;
         return NULL;
      }
      board->piece_left -= (unsigned)size;
      if (!piece)
         return NULL;
      board->piece += size;
      if (!board->piece_left)
         for (i = 0; i < board->cabinets; i++)
            if (board->nodes[i].id == sender)
               board->received[0] |= 1u << i;
      return piece;
   }

   if (size < PACKET_HEADER_SIZE)
      return NULL;
   if (data[5] == PACKET_FRAME)
   {
      /* Its pieces follow, whether there is a place for them or not */
      board->piece      = NULL;
      board->piece_left = read16(data + 16);
      if (!is_packet(board, data, size) || board->state != NET_BOARD_READY
            || board->piece_left != board->segment_size
            || (UINT16)read32(data + 12) != (UINT16)(board->counter + 1))
         return NULL;
      for (i = 0; i < board->cabinets; i++)
         if (i != board->index && board->nodes[i].id == sender
               && board->nodes[i].role == read16(data + 6))
            board->piece = board->comm + SEGMENTS + board->segment_size
               * ((board->index + board->cabinets - i) % board->cabinets);
   }
   /* All cabinets have to know the same peers, so one that has not said hello
    * in this frame does not listen either */
   else if (is_packet(board, data, size) && size == LINK_HELLO_SIZE && board->hello_sent
         && read16(data + PACKET_HEADER_SIZE) == board->cabinets
         && read16(data + PACKET_HEADER_SIZE + 2) == segment_setting(board)
         && board->node_count < board->cabinets - 1)
   {
      board->nodes[board->node_count].id     = sender;
      board->nodes[board->node_count++].role = read16(data + 6);
   }
   return NULL;
}

void net_board_link_lost(net_board_t *board)
{
   if (net_board_running(board) && board->state == NET_BOARD_READY)
      enter_error(board, "A cabinet has left the link");
}

void net_board_run_frame(net_board_t *board)
{
   board->stepped = true;
   if (!net_board_running(board) || board->state == NET_BOARD_ERROR)
      return;
   if (board->transport == NET_BOARD_NETPACKET)
      poll_peers(board);

   switch (board->state)
   {
      case NET_BOARD_START:
         board->status0 = 0;
         board->status1 = board->family->dirtdvls ? 0x4004 : 0xe000;
         board->state   = NET_BOARD_INIT;
         break;

      case NET_BOARD_INIT:
         memset(board->buffer, 0, 2 * BANK_SIZE);
         if (board->family->type == BOARD_TYPE2)
         {
            board->status1 = 0;
            board->counter = 0;
            board->state   = NET_BOARD_TESTING;
         }
         else if (board->status0 & 0x8000)
         {
            board->irq2_ack |= 0x01;
            if (board->status0 == 0xf000)
            {
               board->status1 = 0;
               comm16(board, 0x72, SWAP16(0x1));
               board->role  = ram16(board, 0x400) != 0;
               board->state = NET_BOARD_TESTING;
               InfoLog("Network Board link request: role=%s "
                     "(RAM[400]=0x%04X, RAM[402]=0x%04X, RAM[404]=0x%04X)",
                     role_name(board, board->role), ram16(board, 0x400), ram16(board, 0x402),
                     ram16(board, 0x404));
            }
            board->status0 = 0;
         }
         break;

      case NET_BOARD_TESTING:
         if (board->family->type == BOARD_TYPE1)
            board->status0++;
         else if (!board->segment_size)
         {
            board->segment_size = ram16(board, 0x204);
            if (!board->segment_size)
               break;
            board->role = ram16(board, 0x200);
            InfoLog("Network Board link request: role=%s "
                  "(RAM[200]=0x%04X, RAM[204]=0x%04X, RAM[206]=0x%04X)",
                  role_name(board, board->role), board->role, board->segment_size,
                  ram16(board, 0x206));
         }
         if (board->cabinets == 1)
            try_ready(board);
         else if (board->transport == NET_BOARD_LINK)
         {
            if (board->hello_sent)
               try_ready(board);
            board->hello_due = true;
         }
         else if (board->transport && net_packet_active())
         {
            if (board->hello_interval++ == 0 || board->hello_interval >= 15)
            {
               board->hello_interval = 0;
               send_hello(board, PACKET_HELLO_REQUEST);
            }
            /* The answer may be there already */
            poll_peers(board);
         }
         break;

      case NET_BOARD_READY:
         if (board->ready_delay)
            board->ready_delay--;
         else
            exchange(board);
         break;

      case NET_BOARD_ERROR:
         break;
   }
}

UINT16 net_board_read_register(net_board_t *board, unsigned reg)
{
   if (!net_board_running(board))
      return 0;
   switch (reg)
   {
      case 0x00:
         return board->irq2_ack;
      case 0x88:
         return board->status0;
      case 0x8a:
         return board->status1;
      default:
         ErrorLog("Network Board read from unknown IO register 0x%02X", reg);
         return 0;
   }
}

void net_board_write_register(net_board_t *board, unsigned reg, UINT16 data)
{
   switch (reg)
   {
      case 0x00:
         board->irq2_ack = data;
         break;
      case 0x88:
         board->status0 = data;
         break;
      case 0x8a:
         board->status1 = data;
         break;
      case 0xc0:
         if (data)
            board->running = true;
         else
            net_board_reset(board);
         break;
      default:
         ErrorLog("Network Board write to unknown IO register 0x%02X", reg);
         break;
   }
}

/* The words of a state: these, then the id and role of every node */
enum
{
   STATE_STATE = 0,
   STATE_BANK,             /* the one the board has */
   STATE_RUNNING,
   STATE_TRANSPORT,
   STATE_CABINETS,
   STATE_ID,
   STATE_NODE_COUNT,
   STATE_IRQ2_ACK,
   STATE_STATUS0,
   STATE_STATUS1,
   STATE_COUNTER,
   STATE_SEGMENT_SIZE,
   STATE_ROLE,
   STATE_INDEX,
   STATE_HELLO_INTERVAL,
   STATE_READY_DELAY,
   STATE_HELLO_DUE,
   STATE_LINK_TICK_LOW,    /* the link's clock */
   STATE_LINK_TICK_HIGH,
   STATE_NODES
};

void net_board_save_state(const net_board_t *board, blockfile_t *file)
{
   UINT32 words[STATE_NODES + 2 * NET_BOARD_MAX_CABINETS];
   unsigned i;

   words[STATE_STATE]          = board->state;
   words[STATE_BANK]           = board->comm != board->buffer;
   words[STATE_RUNNING]        = board->running;
   words[STATE_TRANSPORT]      = board->transport;
   words[STATE_CABINETS]       = board->cabinets;
   words[STATE_ID]             = board->id;
   words[STATE_NODE_COUNT]     = board->node_count;
   words[STATE_IRQ2_ACK]       = board->irq2_ack;
   words[STATE_STATUS0]        = board->status0;
   words[STATE_STATUS1]        = board->status1;
   words[STATE_COUNTER]        = board->counter;
   words[STATE_SEGMENT_SIZE]   = board->segment_size;
   words[STATE_ROLE]           = board->role;
   words[STATE_INDEX]          = board->index;
   words[STATE_HELLO_INTERVAL] = board->hello_interval;
   words[STATE_READY_DELAY]    = board->ready_delay;
   words[STATE_HELLO_DUE]      = board->hello_due;
   words[STATE_LINK_TICK_LOW]  = (UINT32)net_link_tick();
   words[STATE_LINK_TICK_HIGH] = (UINT32)(net_link_tick() >> 32);
   for (i = 0; i < NET_BOARD_MAX_CABINETS; i++)
   {
      const bool used = i < board->node_count;
      words[STATE_NODES + 2 * i]     = used ? board->nodes[i].id : 0;
      words[STATE_NODES + 2 * i + 1] = used ? board->nodes[i].role : 0;
   }
   blockfile_new_block(file, NET_BOARD_STATE_BLOCK, "Src/Network/net_board.c");
   blockfile_write(file, words, sizeof(words));
   blockfile_write(file, board->ram, RAM_SIZE);
   blockfile_write(file, board->buffer, 2 * BANK_SIZE);
}

void net_board_load_state(net_board_t *board, blockfile_t *file)
{
   UINT32 words[STATE_NODES + 2 * NET_BOARD_MAX_CABINETS];
   unsigned i;

   if (board->transport == NET_BOARD_NETPACKET)
      return;
   net_board_reset(board);
   if (!blockfile_find_block(file, NET_BOARD_STATE_BLOCK)
         || !blockfile_read(file, words, sizeof(words))
         || words[STATE_STATE] > NET_BOARD_ERROR
         || words[STATE_NODE_COUNT] > NET_BOARD_MAX_CABINETS)
      return;
   blockfile_read(file, board->ram, RAM_SIZE);
   blockfile_read(file, board->buffer, 2 * BANK_SIZE);
   net_link_set_tick(words[STATE_LINK_TICK_LOW] | ((UINT64)words[STATE_LINK_TICK_HIGH] << 32));
   if (!board->attached)
      return;

   board->state          = (enum net_board_state)words[STATE_STATE];
   board->running        = words[STATE_RUNNING] != 0;
   board->node_count     = words[STATE_NODE_COUNT];
   board->irq2_ack       = (UINT16)words[STATE_IRQ2_ACK];
   board->status0        = (UINT16)words[STATE_STATUS0];
   board->status1        = (UINT16)words[STATE_STATUS1];
   board->counter        = (UINT16)words[STATE_COUNTER];
   board->segment_size   = (UINT16)words[STATE_SEGMENT_SIZE];
   board->role           = (UINT16)words[STATE_ROLE];
   board->index          = (UINT16)words[STATE_INDEX];
   board->hello_interval = words[STATE_HELLO_INTERVAL];
   board->ready_delay    = words[STATE_READY_DELAY];
   board->hello_due      = words[STATE_HELLO_DUE] != 0;
   if (words[STATE_BANK])
   {
      board->comm     = board->buffer + BANK_SIZE;
      board->external = board->buffer;
   }
   for (i = 0; i < board->node_count; i++)
   {
      board->nodes[i].id   = (UINT16)words[STATE_NODES + 2 * i];
      board->nodes[i].role = (UINT16)words[STATE_NODES + 2 * i + 1];
   }

   /* The ring has to be the one that is there now. While they are testing,
    * the cabinets look for each other again. */
   if (board->state == NET_BOARD_TESTING)
      board->node_count = 0;
   if (board->state == NET_BOARD_READY && (words[STATE_TRANSPORT] != (UINT32)board->transport
            || words[STATE_ID] != board->id || words[STATE_CABINETS] != board->cabinets
            || board->node_count != board->cabinets || board->index >= board->cabinets
            || SEGMENTS + (board->cabinets + 1) * board->segment_size > BANK_SIZE))
      enter_error(board, "The save state is of another cabinet link");
}
