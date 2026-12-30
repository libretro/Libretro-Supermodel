/*
 * The serial chip of Namco cabinets that are linked: how they find each other and what the
 * games get, over the link bus and over netplay.
 */

#include <stdio.h>
#include <string.h>

#include "Namco22/Namco22Link.h"
#include "Network/net_port.h"
#include "OSD/Logger.h"
#include "board_thread.h"
#include "net_link.h"
#include "net_packet.h"

static int failures;

#define CHECK(condition) \
   do { if (!(condition)) { printf("namco22_link_test.c:%d: %s\n", __LINE__, #condition); failures++; } } while (0)

#define CABINETS 4
#define PACKETS  64
#define LINES    525
#define RING     0x1000
#define WORDS    20
#define SEEN     4000

typedef struct packet
{
   size_t size;
   UINT8 data[NET_PORT_HEADER_SIZE + NAMCO22_LINK_BLOCK];
} packet_t;

/* A cabinet's game: every frame it sends a block with who it is and a number, and passes on those of others */
typedef struct game
{
   unsigned numbers[CABINETS];        /* of the last block that came from each, */
   unsigned blocks[CABINETS];
   unsigned number;                   /* and of its own */
   unsigned tx, rx;
   bool is_gone;
} game_t;

static namco22_link_t links[CABINETS];
static game_t games[CABINETS];
static const net_port_t *ports[CABINETS];
static void *boards[CABINETS];
/* From one to another, in the order they were sent */
static packet_t packets[CABINETS][CABINETS][PACKETS];
static unsigned first[CABINETS][CABINETS], count[CABINETS][CABINETS];
static unsigned cabinets, self;
static bool on_link, has_run[CABINETS], is_busy[CABINETS], is_active, may_miss;
static UINT8 states[CABINETS][1 << 18];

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

      if (to == self || games[to].is_gone)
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
   namco22_link_exchange(&links[cabinet]);
   is_busy[cabinet]      = false;
   self                  = before;
}

/* While one waits the next one runs, or goes on to look for others */
void board_thread_pause(int64_t timeout_us)
{
   unsigned i;

   (void)timeout_us;
   for (i = 0; i < cabinets; i++)
      if ((!has_run[i] || !links[i].state.is_linked) && !is_busy[i] && !games[i].is_gone)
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
   static UINT8 headers[CABINETS][NET_PORT_HEADER_SIZE], parts[CABINETS][NAMCO22_LINK_BLOCK];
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

static void start_one(const char *name, const char *parent)
{
   namco22_link_connect(&links[self], name, parent, cabinets);
   namco22_link_reset(&links[self]);
   games[self].tx = 0;
   games[self].rx = 0;
   /* Interrupts for what comes in only */
   namco22_link_write(&links[self], 1, 4, 0xFFFF);
   namco22_link_write(&links[self], 6, RING, 0xFFFF);
}

static void start(bool link, unsigned number, const char *name, const char *parent)
{
   cabinets  = number;
   on_link   = link;
   is_active = true;
   memset(first, 0, sizeof(first));
   memset(count, 0, sizeof(count));
   memset(games, 0, sizeof(games));
   for (self = 0; self < cabinets; self++)
      start_one(name, parent);
}

/* A block starts near the end of the lower half now and then, which goes on at its start */
static void send(unsigned cabinet, const UINT16 *words)
{
   namco22_link_t *link = &links[cabinet];
   unsigned i;

   CHECK(namco22_link_read(link, 0) & 4);
   for (i = 0; i < WORDS; i++)
      namco22_link_write_ram(link, (games[cabinet].tx + i) & (RING - 1), words[i], 0xFFFF);
   /* It moves on by itself */
   if (!games[cabinet].tx)
      namco22_link_write(link, 7, 0, 0xFFFF);
   CHECK(namco22_link_read(link, 7) == games[cabinet].tx);
   namco22_link_write(link, 5, WORDS, 0xFFFF);
   CHECK(!(namco22_link_read(link, 0) & 4) && namco22_link_read(link, 5) == WORDS);
   games[cabinet].tx = (games[cabinet].tx + WORDS) & (RING - 1);
}

static void receive(unsigned cabinet, bool passes_on)
{
   namco22_link_t *link = &links[cabinet];
   game_t *game         = &games[cabinet];
   UINT16 words[WORDS];
   unsigned i;

   CHECK(namco22_link_read(link, 0) & 2);
   for (i = 0; i < WORDS; i++)
      words[i] = namco22_link_read_ram(link, RING | ((game->rx + i) & (RING - 1)));
   game->rx    = (game->rx + WORDS) & (RING - 1);
   CHECK(namco22_link_read(link, 6) == (RING | game->rx));
   CHECK(words[0] < CABINETS && words[0] != cabinet);
   for (i = 3; i < WORDS; i++)
      CHECK(words[i] == ((words[2] + i) & 0x1FF));
   if (words[0] < CABINETS)
   {
      const unsigned number = words[1] << 9 | words[2];
      /* None is lost or comes twice */
      if (game->blocks[words[0]]++ && !may_miss)
         CHECK(number == game->numbers[words[0]] + 1);
      game->numbers[words[0]] = number;
   }
   CHECK(namco22_link_requests(link));
   namco22_link_write(link, 0, 0, 0xFFFF);
   namco22_link_write(link, 1, 4, 0xFFFF);
   CHECK(!namco22_link_requests(link) && !(namco22_link_read(link, 0) & 2));
   /* What it has sent itself has gone round */
   if (passes_on && words[0] != (cabinet + 1) % cabinets)
      send(cabinet, words);
}

static void run_game(unsigned cabinet, bool passes_on)
{
   game_t *game = &games[cabinet];
   unsigned line, i;

   for (line = 0; line < LINES; line++)
   {
      if (namco22_link_run(&links[cabinet], true))
         receive(cabinet, passes_on);
      if (line == 300)
      {
         UINT16 words[WORDS];

         words[0]    = (UINT16)cabinet;
         words[1]    = (UINT16)(game->number >> 9);
         words[2]    = (UINT16)(game->number++ & 0x1FF);
         for (i = 3; i < WORDS; i++)
            words[i] = (UINT16)((words[2] + i) & 0x1FF);
         send(cabinet, words);
      }
   }
}

static void run(unsigned frames, bool passes_on)
{
   unsigned i;

   for (; frames--; )
   {
      if (on_link)
         link_frame();
      for (i = 0; i < cabinets; i++)
         if (!games[i].is_gone)
            run_game(i, passes_on);
      memset(has_run, 0, sizeof(has_run));
      for (i = 0; i < cabinets; i++)
         if (!has_run[i] && !games[i].is_gone)
            exchange(i);
   }
}

static void test_ring(bool link)
{
   blockfile_t file;
   unsigned number, i, k;

   for (number = 2; number <= CABINETS; number++)
   {
      memset(links, 0, sizeof(links));
      start(link, number, "raveracej", "raverace");
      run(SEEN, true);
      for (i = 0; i < number; i++)
      {
         CHECK(links[i].state.is_linked && !namco22_link_place(&links[i]) && !namco22_link_has_moved(&links[i]));
         for (k = 0; k < number; k++)
            CHECK(i == k ? !games[i].blocks[k] : games[i].blocks[k] >= SEEN - 20);
      }

      /* States over the link bus go on where they were */
      if (link)
      {
         static game_t before[CABINETS], after[CABINETS];

         for (i = 0; i < number; i++)
         {
            blockfile_open_write(&file, states[i], sizeof(states[i]));
            namco22_link_save_state(&links[i], &file);
            CHECK(blockfile_finish(&file));
         }
         memcpy(before, games, sizeof(games));
         run(5, true);
         memcpy(after, games, sizeof(games));
         for (i = 0; i < number; i++)
         {
            blockfile_open_read(&file, states[i], sizeof(states[i]));
            namco22_link_load_state(&links[i], &file);
         }
         memcpy(games, before, sizeof(games));
         run(5, true);
         CHECK(!memcmp(after, games, sizeof(games)));
      }
   }
}

/* The one in the middle sends, and the sides only listen: to it */
static void test_screens(bool link)
{
   unsigned i;

   memset(links, 0, sizeof(links));
   start(link, 3, "ridgerac3m", "ridgerac");
   run(100, false);
   for (i = 0; i < 3; i++)
   {
      CHECK(links[i].state.is_linked && namco22_link_place(&links[i]) == i);
      CHECK(i ? games[i].blocks[0] > 80 : !games[i].blocks[0]);
      CHECK(!games[i].blocks[1] && !games[i].blocks[2]);
   }

   /* Which screen it is only gets known with the session */
   if (!link)
   {
      is_active = false;
      self      = 2;
      CHECK(namco22_link_has_moved(&links[2]));
      start_one("ridgerac3m", "ridgerac");
      CHECK(!namco22_link_place(&links[2]) && !namco22_link_has_moved(&links[2]));
      is_active = true;
      CHECK(namco22_link_has_moved(&links[2]));
   }
}

/* One that is gone is waited for no longer than for a moment, and can come back */
static void test_leaving(void)
{
   unsigned blocks, i;

   memset(links, 0, sizeof(links));
   start(false, 3, "tokyowarj", "tokyowar");
   run(50, true);
   CHECK(links[0].state.is_linked && links[1].state.is_linked && links[2].state.is_linked);
   may_miss         = true;
   games[1].is_gone = true;
   run(3, true);
   CHECK(!links[0].state.is_linked && !links[2].state.is_linked);
   run(100, true);
   CHECK(links[0].state.num_nodes == 1 && links[2].state.num_nodes == 1);
   memset(count, 0, sizeof(count));
   games[1].is_gone = false;
   self             = 1;
   start_one("tokyowarj", "tokyowar");
   run(60, true);
   may_miss         = false;
   for (i = 0; i < 3; i++)
      CHECK(links[i].state.is_linked);
   blocks           = games[0].blocks[1];
   run(50, true);
   CHECK(games[0].blocks[1] == blocks + 50);

   /* As with a state: the others have not gone back */
   {
      blockfile_t file;

      blockfile_open_write(&file, states[0], sizeof(states[0]));
      namco22_link_save_state(&links[0], &file);
      CHECK(blockfile_finish(&file));
      run(3, true);
      blockfile_open_read(&file, states[0], sizeof(states[0]));
      namco22_link_load_state(&links[0], &file);
      CHECK(!links[0].state.is_linked);
      games[0].rx = links[0].state.reg[6] & (RING - 1);
      games[0].tx = 0;
      may_miss    = true;
      run(60, true);
      may_miss    = false;
      run(10, true);
      for (i = 0; i < 3; i++)
         CHECK(links[i].state.is_linked);
   }
}

/* Without others all goes nowhere */
static void test_alone(void)
{
   unsigned i;

   memset(links, 0, sizeof(links));
   start(false, 1, "raverace", "");
   run(20, true);
   CHECK(!links[0].state.is_linked && !links[0].state.sent_size && !boards[0]);
   for (i = 0; i < CABINETS; i++)
      CHECK(!games[0].blocks[i]);
   CHECK(!namco22_link_family("ridgerac", "") && !strcmp(namco22_link_family("timecrs2v1b", "timecrs2v2b"), "timecrs2"));

   /* More than can be sent in a frame: the oldest are lost */
   namco22_link_write(&links[0], 1, 0xF, 0xFFFF);
   for (i = 0; i < 100; i++)
   {
      namco22_link_write(&links[0], 5, 0x1FF, 0xFFFF);
      while (!(namco22_link_read(&links[0], 0) & 4))
         namco22_link_run(&links[0], true);
   }
   CHECK(links[0].state.sent_size == 8 * (2 + 2 * 0x1FF));
}

int main(void)
{
   test_alone();
   test_ring(true);
   test_ring(false);
   test_screens(true);
   test_screens(false);
   test_leaving();
   if (!failures)
      printf("namco22_link_test: ok\n");
   return failures != 0;
}
