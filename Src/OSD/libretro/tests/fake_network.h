/*
 * The link bus and netplay between cabinets of a test, which are all in this process. The test
 * defines CHECK, CABINETS and PART_MOST, and has the functions below.
 */

#include "Network/net_port.h"
#include "OSD/Logger.h"
#include "board_thread.h"
#include "net_link.h"
#include "net_packet.h"

#define PACKETS 64

/* Once a frame */
static void exchange_board(unsigned cabinet);
/* Whether the cabinet waits for the others */
static bool is_linked(unsigned cabinet);

typedef struct packet
{
   size_t size;
   UINT8 data[NET_PORT_HEADER_SIZE + PART_MOST];
} packet_t;

static const net_port_t *ports[CABINETS];
static void *boards[CABINETS];
/* From one to another, in the order they were sent */
static packet_t packets[CABINETS][CABINETS][PACKETS];
static unsigned first[CABINETS][CABINETS], count[CABINETS][CABINETS];
static unsigned cabinets, self;
static bool on_link, has_run[CABINETS], is_busy[CABINETS], is_active;
/* One that has gone gets nothing. One that is late has not run. */
static bool is_gone[CABINETS], is_late[CABINETS];

void InfoLog(const char *format, ...) { (void)format; }
enum Result ErrorLog(const char *format, ...) { (void)format; return FAIL; }
unsigned net_link_cabinets(void) { return on_link ? cabinets : 0; }
unsigned net_link_index(void) { return self; }
bool net_packet_supported(void) { return !on_link; }
bool net_packet_active(void) { return !on_link && is_active; }
uint16_t net_packet_local_id(void) { return (uint16_t)self; }

void net_link_connect(const net_port_t *calls, void *board)
{
   if (on_link)
   {
      ports[self]  = calls;
      boards[self] = board;
   }
}

void net_packet_connect(const net_port_t *calls, void *board, unsigned number)
{
   (void)number;
   if (!on_link)
   {
      ports[self]  = calls;
      boards[self] = board;
   }
}

void net_packet_send(const void *data, size_t size)
{
   unsigned to;

   for (to = 0; to < cabinets; to++)
   {
      packet_t *packet;

      if (to == self || is_gone[to])
         continue;
      CHECK(count[self][to] < PACKETS && size <= sizeof(packet->data));
      packet       = &packets[self][to][(first[self][to] + count[self][to]++) % PACKETS];
      packet->size = size;
      memcpy(packet->data, data, size);
   }
}

static void exchange(unsigned cabinet)
{
   const unsigned before = self;

   has_run[cabinet]      = true;
   is_busy[cabinet]      = true;
   self                  = cabinet;
   exchange_board(cabinet);
   is_busy[cabinet]      = false;
   self                  = before;
}

/* While one waits the next one runs, or goes on to look for others */
void board_thread_pause(int64_t timeout_us)
{
   unsigned i;

   (void)timeout_us;
   for (i = 0; i < cabinets; i++)
      if ((!has_run[i] || !is_linked(i)) && !is_busy[i] && !is_gone[i] && !is_late[i])
      {
         exchange(i);
         break;
      }
}

void net_packet_poll(void)
{
   unsigned i;

   for (i = cabinets; i--; )
      while (i != self && count[i][self])
      {
         const packet_t *packet = &packets[i][self][first[i][self]];

         first[i][self]         = (first[i][self] + 1) % PACKETS;
         count[i][self]--;
         if (boards[self])
            ports[self]->receive(boards[self], packet->data, packet->size, (UINT16)i);
      }
}

/* What all send before the machines run, over the link bus */
static void link_frame(void)
{
   static UINT8 headers[CABINETS][NET_PORT_HEADER_SIZE], parts[CABINETS][PART_MOST];
   size_t header_size[CABINETS], part_size[CABINETS];
   unsigned from, to;

   for (from = 0; from < cabinets; from++)
   {
      const UINT8 *part = NULL;

      header_size[from] = ports[from]->begin(boards[from], cabinets, from, headers[from], &part, &part_size[from]);
      if (part_size[from])
         memcpy(parts[from], part, part_size[from]);
   }
   for (to = 0; to < cabinets; to++)
      for (from = 0; from < cabinets; from++)
         if (from != to && header_size[from])
         {
            size_t at, size;

            CHECK(!ports[to]->take(boards[to], headers[from], header_size[from], (UINT16)from));
            for (at = 0; at < part_size[from]; at += size)
            {
               size  = part_size[from] - at < 50 ? part_size[from] - at : 50;
               CHECK(!ports[to]->take(boards[to], parts[from] + at, size, (UINT16)from));
            }
         }
}

static void start_network(bool link, unsigned number)
{
   cabinets  = number;
   on_link   = link;
   is_active = true;
   memset(first, 0, sizeof(first));
   memset(count, 0, sizeof(count));
   memset(is_gone, 0, sizeof(is_gone));
   memset(is_late, 0, sizeof(is_late));
}

/* After all have run a frame */
static void exchange_all(void)
{
   unsigned i;

   memset(has_run, 0, sizeof(has_run));
   for (i = 0; i < cabinets; i++)
      if (!has_run[i] && !is_gone[i] && !is_late[i])
         exchange(i);
}
