/*
 * The communication boards of Model 2 cabinets that are linked: how they find each other and
 * what the games get, over the link bus and over netplay.
 */

#include <stdio.h>
#include <string.h>

#include "Model2/Model2Comm.h"
#include "Network/net_port.h"
#include "OSD/Logger.h"
#include "board_thread.h"
#include "net_link.h"
#include "net_packet.h"

static int failures;

#define CHECK(condition) \
   do { if (!(condition)) { printf("model2_comm_test.c:%d: %s\n", __LINE__, #condition); failures++; } } while (0)

#define CABINETS 4
#define PACKETS  64
#define PART     0x1C0
#define SHARED   0x2000

typedef struct packet
{
   size_t size;
   UINT8 data[1100];
} packet_t;

static model2_comm_t comms[CABINETS];
static const net_port_t *ports[CABINETS];
static void *boards[CABINETS];
/* From one to another, in the order they were sent */
static packet_t packets[CABINETS][CABINETS][PACKETS];
static unsigned first[CABINETS][CABINETS], count[CABINETS][CABINETS];
static unsigned cabinets, self;
static bool on_link;
static UINT8 state[1 << 20];

void InfoLog(const char *format, ...) { (void)format; }
enum Result ErrorLog(const char *format, ...) { (void)format; return FAIL; }
unsigned net_link_cabinets(void) { return on_link ? cabinets : 0; }
unsigned net_link_index(void) { return self; }
uint64_t net_link_tick(void) { return 7; }
void net_link_set_tick(uint64_t tick) { CHECK(tick == 7); }
bool net_packet_supported(void) { return !on_link; }
bool net_packet_active(void) { return true; }
uint16_t net_packet_local_id(void) { return (uint16_t)self; }
void board_thread_pause(int64_t timeout_us) { (void)timeout_us; }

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

      if (to == self)
         continue;
      CHECK(count[self][to] < PACKETS && size <= sizeof(packet->data));
      packet       = &packets[self][to][(first[self][to] + count[self][to]++) % PACKETS];
      packet->size = size;
      memcpy(packet->data, data, size);
   }
}

static void deliver(unsigned from, unsigned to)
{
   while (count[from][to])
   {
      const packet_t *packet = &packets[from][to][first[from][to]];

      first[from][to]        = (first[from][to] + 1) % PACKETS;
      count[from][to]--;
      if (boards[to])
         ports[to]->receive(boards[to], packet->data, packet->size, (UINT16)from);
   }
}

void net_packet_poll(void)
{
   unsigned from;

   for (from = cabinets; from--; )
      if (from != self)
         deliver(from, self);
}

/* What all send before the machines run, over the link */
static void link_frame(void)
{
   static UINT8 headers[CABINETS][NET_PORT_HEADER_SIZE], parts[CABINETS][MODEL2_COMM_PART];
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
               UINT8 *place;

               size  = part_size[from] - at < 100 ? part_size[from] - at : 100;
               place = ports[to]->take(boards[to], parts[from] + at, size, (UINT16)from);
               if (place)
                  memcpy(place, parts[from] + at, size);
            }
         }
}

static void start(bool link, unsigned number, const UINT8 *roles)
{
   cabinets = number;
   on_link  = link;
   memset(first, 0, sizeof(first));
   memset(count, 0, sizeof(count));
   for (self = 0; self < cabinets; self++)
   {
      model2_comm_connect(&comms[self], model2_comm_family("daytona93", "daytona"), cabinets);
      model2_comm_reset(&comms[self]);
      model2_comm_write(&comms[self], 0, 1);
      comms[self].state.ram[1] = roles[self];
   }
}

/* What a game does: writes its part, waits for the sides to change, and looks at the others */
static UINT8 mark(unsigned cabinet, unsigned frame)
{
   return (UINT8)(cabinet * 64 + (frame & 63));
}

static unsigned slot(unsigned cabinet, unsigned number)
{
   return comms[cabinet].state.ram[SHARED + number * PART + 5];
}

static void run(unsigned frames, unsigned *frame)
{
   unsigned i;

   for (; frames--; ++*frame)
   {
      if (on_link)
         link_frame();
      /* Over netplay all have sent before the first waits: the one that waits can't let the others run here */
      for (self = 0; self < cabinets; self++)
         model2_comm_run(&comms[self]);
      for (self = 0; self < cabinets; self++)
      {
         for (i = 0; i < 3; i++)
            model2_comm_read(&comms[self], 1);
         memset(&comms[self].state.ram[SHARED], mark(self, *frame), PART);
      }
   }
}

static void test_link(void)
{
   static const UINT8 roles[] = { 2, 1, 2 };
   /* Who is number 1, 2 and 3 */
   static const unsigned players[] = { 1, 0, 2 };
   unsigned frame = 0;
   unsigned i, k;
   blockfile_t file;

   start(true, 3, roles);
   run(10, &frame);
   CHECK(comms[1].state.linked == MODEL2_COMM_LOOKING && comms[1].state.ram[0] == 0);
   run(60, &frame);
   for (i = 0; i < 3; i++)
   {
      const UINT8 *ram = comms[players[i]].state.ram;

      CHECK(ram[0] == 1 && ram[2] == i + 1 && ram[3] == 3);
      /* The cabinet before it in the ring is the next number, and all are of the same frame */
      for (k = 1; k < 3; k++)
         CHECK(slot(players[i], k) == mark(players[(i + k) % 3], frame - 2));
      /* What it has sent itself comes back */
      CHECK(slot(players[i], 3) == mark(players[i], frame - 2));
   }

   blockfile_open_write(&file, state, sizeof(state));
   self = 0;
   model2_comm_save_state(&comms[0], &file);
   CHECK(blockfile_finish(&file));
   model2_comm_connect(&comms[0], "daytona", 3);
   model2_comm_reset(&comms[0]);
   blockfile_open_read(&file, state, sizeof(state));
   model2_comm_load_state(&comms[0], &file);
   run(10, &frame);
   CHECK(ports[0]->is_ready(boards[0]) && slot(0, 1) == mark(2, frame - 2));

   /* One starts over soon: they find each other again */
   self = 2;
   model2_comm_write(&comms[2], 0, 0);
   run(5, &frame);
   CHECK(comms[0].state.linked == MODEL2_COMM_LOOKING && comms[1].state.ram[0] == 0);
   model2_comm_write(&comms[2], 0, 1);
   run(40, &frame);
   for (i = 0; i < 3; i++)
      CHECK(ports[i]->is_ready(boards[i]) && comms[i].state.ram[3] == 3);

   /* It is turned off later, and the games see that */
   run(1000, &frame);
   self = 2;
   model2_comm_write(&comms[2], 0, 0);
   run(2, &frame);
   CHECK(ports[0]->has_failed(boards[0]) && comms[0].state.ram[0] == 0xFF && comms[1].state.ram[0] == 0xFF);
   /* and starts over */
   for (self = 0; self < 3; self++)
   {
      model2_comm_write(&comms[self], 0, 1);
      comms[self].state.ram[1] = roles[self];
   }
   run(260, &frame);
   CHECK(comms[0].state.ram[0] == 1 && comms[2].state.ram[3] == 3);
}

/* Two masters, or one that is not there, are no ring */
static void test_incomplete(void)
{
   static const UINT8 masters[] = { 1, 1 };
   static const UINT8 slaves[]  = { 2, 2 };
   unsigned frame = 0;

   start(true, 2, masters);
   run(300, &frame);
   CHECK(comms[0].state.linked == MODEL2_COMM_LOOKING);
   start(true, 2, slaves);
   run(300, &frame);
   CHECK(comms[0].state.linked == MODEL2_COMM_LOOKING);
}

static void test_relay(void)
{
   static const UINT8 roles[] = { 0, 2, 1 };
   unsigned frame = 0;

   start(true, 3, roles);
   run(260, &frame);
   /* It has no number, and the players in their order */
   CHECK(comms[0].state.ram[0] == 1 && comms[0].state.ram[2] == 0 && comms[0].state.ram[3] == 2);
   CHECK(slot(0, 1) == mark(2, frame - 2) && slot(0, 2) == mark(1, frame - 2));
   CHECK(slot(2, 1) == mark(1, frame - 2) && comms[1].state.ram[2] == 2);
}

/* The part that comes last in a frame is waited for: here all send first, one exchange ahead */
static void test_netplay(void)
{
   static const UINT8 roles[] = { 1, 2, 2, 2 };
   unsigned frame = 0;
   unsigned i;

   start(false, 4, roles);
   for (i = 0; i < 400 && comms[0].state.linked != MODEL2_COMM_JOINING; i++)
      run(1, &frame);
   CHECK(i > 10 && i < 40);
   CHECK(comms[3].state.nodes[3].id == 3 && comms[3].state.linked == MODEL2_COMM_JOINING);
   /* None sends a part before he knows that all have a place for it */
   CHECK(comms[1].state.exchanges == 0);
   self = 1;
   model2_comm_write(&comms[1], 0, 0);
   self = 0;
   net_packet_poll();
   CHECK(comms[0].state.linked == MODEL2_COMM_LOOKING && !comms[0].state.num_nodes);
}

static void test_alone(void)
{
   static const UINT8 roles[] = { 1 };
   unsigned frame = 0;

   start(true, 1, roles);
   CHECK(!boards[0] && comms[0].cabinets == 1);
   for (; frame < 260; frame++)
   {
      model2_comm_run(&comms[0]);
      model2_comm_read(&comms[0], 1);
      model2_comm_read(&comms[0], 1);
      model2_comm_read(&comms[0], 1);
      memset(&comms[0].state.ram[SHARED], mark(0, frame), PART);
   }
   CHECK(comms[0].state.ram[0] == 1 && comms[0].state.ram[2] == 1 && comms[0].state.ram[3] == 1);
   CHECK(slot(0, 1) == mark(0, frame - 2));
   CHECK(!model2_comm_family("vf2", "") && !strcmp(model2_comm_family("von", ""), "von"));
}

int main(void)
{
   test_alone();
   test_link();
   test_incomplete();
   test_relay();
   test_netplay();
   printf("model2_comm_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
