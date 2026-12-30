/* The network board's way to other cabinets over the frontend's netplay */

#include "net_packet.h"
#include "Network/net_board.h"
#include "Network/net_port.h"
#include "OSD/Logger.h"

#define MAX_CLIENTS (NET_BOARD_MAX_CABINETS - 1)

static struct
{
   retro_netpacket_send_t send;                  /* NULL without a session */
   retro_netpacket_poll_receive_t poll_receive;
   const net_port_t *calls;
   void *board;
   unsigned cabinets;                            /* configured */
   unsigned client_count;
   uint16_t clients[MAX_CLIENTS];                /* of a host */
   uint16_t local_id;                            /* the host is 0 */
   bool supported;
} session;

static void RETRO_CALLCONV netpacket_start(uint16_t client_id, retro_netpacket_send_t send,
      retro_netpacket_poll_receive_t poll_receive)
{
   session.send         = send;
   session.poll_receive = poll_receive;
   session.client_count = 0;
   session.local_id     = client_id;
   InfoLog("Netpacket %s session started", client_id ? "client" : "host");
}

static void RETRO_CALLCONV netpacket_receive(const void *data, size_t size, uint16_t client_id)
{
   if (data && session.board)
      session.calls->receive(session.board, (const UINT8 *)data, size, client_id);
}

static void RETRO_CALLCONV netpacket_stop(void)
{
   session.send         = NULL;
   session.poll_receive = NULL;
   session.client_count = 0;
   InfoLog("Netpacket session stopped");
}

static unsigned find_client(uint16_t client_id)
{
   unsigned i;
   for (i = 0; i < session.client_count && session.clients[i] != client_id; i++);
   return i;
}

/* The lobby takes whoever fits, whatever the number of cabinets is set to now */
static bool RETRO_CALLCONV netpacket_connected(uint16_t client_id)
{
   const unsigned i = find_client(client_id);

   if (!session.send || session.local_id != 0 || client_id == 0 || i == MAX_CLIENTS)
      return false;
   if (i == session.client_count)
      session.clients[session.client_count++] = client_id;
   InfoLog("Network client %u connected (%u/%u cabinets)", client_id, session.client_count + 1,
         session.cabinets);
   return true;
}

static void RETRO_CALLCONV netpacket_disconnected(uint16_t client_id)
{
   const unsigned i = find_client(client_id);

   if (i < session.client_count)
      session.clients[i] = session.clients[--session.client_count];
   InfoLog("Network client %u disconnected", client_id);
   if (session.board && session.calls->leave)
      session.calls->leave(session.board, client_id);
}

static const struct retro_netpacket_callback callbacks = {
   netpacket_start,
   netpacket_receive,
   netpacket_stop,
   NULL,
   netpacket_connected,
   netpacket_disconnected,
   "Supermodel Model 3 NetBoard v3"
};

bool net_packet_register(retro_environment_t environ_cb)
{
   session.cabinets  = 1;
   session.supported = environ_cb(RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE, (void *)&callbacks);
   return session.supported;
}

bool net_packet_supported(void)
{
   return session.supported;
}

void net_packet_deinit(void)
{
   session.send         = NULL;
   session.poll_receive = NULL;
   session.board        = NULL;
   session.client_count = 0;
}

void net_packet_connect(const net_port_t *calls, void *board, unsigned cabinets)
{
   session.calls    = calls;
   session.board    = board;
   session.cabinets = cabinets;
}

bool net_packet_active(void)
{
   return session.send != NULL;
}

uint16_t net_packet_local_id(void)
{
   return session.local_id;
}

void net_packet_send(const void *data, size_t size)
{
   if (session.send)
      session.send(RETRO_NETPACKET_RELIABLE | RETRO_NETPACKET_FLUSH_HINT, data, size,
            RETRO_NETPACKET_BROADCAST);
}

void net_packet_poll(void)
{
   if (session.poll_receive)
      session.poll_receive();
}
