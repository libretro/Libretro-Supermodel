/* The network board's way to other cabinets over the frontend's link bus */

#include <stdio.h>
#include <string.h>

#include "net_link.h"
#include "Network/net_board.h"
#include "OSD/Logger.h"

#define PORT         0
/* The clock runs at a million times the frame rate */
#define FRAME_TICKS  1000000

static struct
{
   struct retro_link_interface bus;
   uint64_t tick;
   retro_link_port_t *port;     /* NULL without a session */
   net_board_t *board;
   unsigned cabinets;
   unsigned index;
   bool was_ready;
} net_link;

void net_link_open(retro_environment_t environ_cb, const char *family, uint64_t frame_rate,
      unsigned max_cabinets)
{
   char id[32];
   struct retro_link_port_info info;
   const struct retro_link_port_info *ports[2];

   if (net_link.port)
      return;
   snprintf(id, sizeof(id), "model3-net-%s", family);
   memset(&info, 0, sizeof(info));
   info.port        = PORT;
   info.protocol_id = id;
   info.desc        = "Network Board";
   info.clock_rate  = frame_rate;
   info.max_ports   = max_cabinets;
   info.flags       = RETRO_LINK_PORT_SHARED_MEDIUM;
   ports[0]         = &info;
   ports[1]         = NULL;

   memset(&net_link.bus, 0, sizeof(net_link.bus));
   net_link.bus.interface_version = RETRO_LINK_INTERFACE_VERSION;
   net_link.bus.ports             = ports;
   net_link.tick                  = 0;
   if (!environ_cb(RETRO_ENVIRONMENT_GET_LINK_INTERFACE, &net_link.bus))
      return;
   net_link.bus.ports = NULL;
   net_link.port      = net_link.bus.attach(PORT, id, frame_rate);
   if (net_link.port)
      InfoLog("Network Board can be linked to other cabinets of the session (%s)", id);
}

void net_link_close(void)
{
   if (net_link.port)
      net_link.bus.detach(net_link.port);
   net_link.port     = NULL;
   net_link.cabinets = 0;
   net_link.index    = 0;
   net_link.was_ready = false;
}

void net_link_connect(net_board_t *board)
{
   net_link.board = board;
}

void net_link_refresh(void)
{
   unsigned count = 0;
   int index      = net_link.port ? net_link.bus.peers(net_link.port, &count) : -1;

   net_link.cabinets = index < 0 ? 0 : count;
   net_link.index    = index < 0 ? 0 : (unsigned)index;
}

unsigned net_link_cabinets(void)
{
   return net_link.cabinets;
}

unsigned net_link_index(void)
{
   return net_link.index;
}

uint64_t net_link_tick(void)
{
   return net_link.tick;
}

void net_link_set_tick(uint64_t tick)
{
   net_link.tick = tick;
}

static net_board_t *linked_board(void)
{
   net_board_t *board = net_link.board;
   return board && board->transport == NET_BOARD_LINK ? board : NULL;
}

bool net_link_ready(void)
{
   const net_board_t *board = linked_board();
   return board && net_board_running(board) && board->state == NET_BOARD_READY;
}

bool net_link_failed(void)
{
   const net_board_t *board = linked_board();
   const bool failed        = net_link.was_ready && board && board->state == NET_BOARD_ERROR;

   net_link.was_ready = net_link_ready();
   return failed;
}

static void send_segment(net_board_t *board)
{
   UINT8 header[NET_BOARD_HEADER_SIZE];
   const UINT8 *segment;
   size_t left, piece;
   const size_t size = net_board_link_begin(board, header, &segment, &left);

   if (size)
      net_link.bus.send_msg(net_link.port, net_link.tick, RETRO_LINK_BROADCAST, header, size);
   for (; left; segment += piece, left -= piece)
   {
      piece = left < RETRO_LINK_MAX_PAYLOAD ? left : RETRO_LINK_MAX_PAYLOAD;
      net_link.bus.send_msg(net_link.port, net_link.tick, RETRO_LINK_BROADCAST, segment, piece);
   }
}

void net_link_begin_frame(void)
{
   const void *data;
   size_t size;
   unsigned from;
   const uint64_t tick = net_link.tick;
   net_board_t *board  = linked_board();

   if (!net_link.port)
      return;
   net_link.bus.advance(net_link.port, tick, tick, tick, NULL);
   net_link_refresh();
   if (board)
   {
      if (net_link.cabinets != board->cabinets || net_link.index != board->id)
         net_board_link_lost(board);
      send_segment(board);
   }

   /* Everybody has sent once this returns. Other cabinets may run in it. */
   net_link.bus.advance(net_link.port, tick, tick + FRAME_TICKS, tick + FRAME_TICKS, NULL);
   while ((data = net_link.bus.peek(net_link.port, NULL, &from, &size)))
   {
      UINT8 *place = board
         ? net_board_link_receive(board, (const UINT8 *)data, size, (UINT16)from) : NULL;
      if (!net_link.bus.recv_msg(net_link.port, NULL, NULL, place, place ? &size : NULL))
         break;
   }
}

void net_link_end_frame(void)
{
   net_board_t *board = linked_board();

   if (!net_link.port)
      return;
   /* The others count on this cabinet's exchange, whether its machine has run
    * in this frame or not */
   if (board && !board->stepped)
      net_board_run_frame(board);
   net_link.tick += FRAME_TICKS;
   net_link.bus.advance(net_link.port, net_link.tick, net_link.tick, net_link.tick, NULL);
}
