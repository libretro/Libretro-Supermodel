/* Checks the network board against cabinets that are scripted here: the
 * handshake, where the segments of a ring end up, and what ends a link. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "Network/net_board.h"
#include "Network/net_port.h"
#include "OSD/Logger.h"
#include "board_thread.h"
#include "net_link.h"
#include "net_packet.h"

#define HEADER   18
#define SEGMENT  0x40
#define CABINETS 3
#define SELF     1

static int failures;
static net_board_t board;
static UINT16 ram[0x8000];
static UINT16 buffer[0x10000];
static UINT8 hello[HEADER];        /* the board's own, to answer with */
static UINT8 sent[HEADER + SEGMENT];
static size_t sent_size;
static UINT32 sent_frame;          /* that peers have not answered; 0 is none */
static UINT32 last_frame;
static int hello_asked;
static bool answer = true;
static bool ahead;                 /* cabinet 0 is one exchange ahead of the other */

#define CHECK(x) \
   do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failures++; } } while (0)

void InfoLog(const char *fmt, ...) { (void)fmt; }
enum Result ErrorLog(const char *fmt, ...) { (void)fmt; return FAIL; }
void DebugLogMessage(const char *fmt, ...) { (void)fmt; }
void board_thread_pause(int64_t timeout_us) { (void)timeout_us; }

/* What cabinet @id has at @at of its segment for @frame */
static UINT8 pattern(unsigned id, UINT32 frame, unsigned at)
{
   return (UINT8)(id * 59 + frame * 7 + at);
}

static void deliver(unsigned id, UINT8 type, UINT16 role, UINT32 frame, unsigned size)
{
   UINT8 packet[HEADER + SEGMENT + 8];
   unsigned i;

   memcpy(packet, hello, HEADER);
   packet[5]  = type;
   packet[6]  = (UINT8)role;
   packet[7]  = (UINT8)(role >> 8);
   packet[12] = (UINT8)frame;
   packet[13] = (UINT8)(frame >> 8);
   packet[16] = (UINT8)size;
   packet[17] = 0;
   for (i = 0; i < size; i++)
      packet[HEADER + i] = pattern(id, frame, i);
   if (type != 2)
   {
      packet[HEADER]     = CABINETS;
      packet[HEADER + 1] = 0;
   }
   net_board_receive(&board, packet, HEADER + size, (UINT16)id);
}

bool net_packet_supported(void) { return true; }
bool net_packet_active(void) { return true; }
uint16_t net_packet_local_id(void) { return SELF; }

/* The bus the boards below are initialised on */
static unsigned link_count, link_self;
unsigned net_link_cabinets(void) { return link_count; }
unsigned net_link_index(void) { return link_self; }
void net_link_connect(const struct net_port *calls, void *b) { (void)calls; (void)b; }
uint64_t net_link_tick(void) { return 0; }
void net_link_set_tick(uint64_t tick) { (void)tick; }
void net_packet_connect(const struct net_port *calls, void *b, unsigned cabinets) { (void)calls; (void)b; (void)cabinets; }

void net_packet_send(const void *data, size_t size)
{
   const UINT8 *packet = (const UINT8 *)data;

   memcpy(hello, packet, HEADER);
   if (packet[5] == 3)
      hello_asked++;
   if (packet[5] == 2)
   {
      memcpy(sent, packet, size);
      sent_size  = size;
      sent_frame = packet[12] | (packet[13] << 8);
      last_frame = sent_frame;
      if (!sent_frame)
         sent_frame = 0x10000;
   }
}

void net_packet_poll(void)
{
   if (!answer)
      return;
   if (hello_asked)
   {
      hello_asked = 0;
      deliver(0, 1, 1, 0, 2);
      deliver(2, 1, 0, 0, 2);    /* the master */
   }
   if (sent_frame)
   {
      const UINT32 frame = sent_frame & 0xffff;

      sent_frame = 0;
      if (!ahead || frame == 1)
         deliver(0, 2, 1, frame, SEGMENT);
      if (ahead)
         deliver(0, 2, 1, (frame + 1) & 0xffff, SEGMENT);
      deliver(2, 2, 0, frame, SEGMENT);
   }
}

static void link_up(void)
{
   unsigned i;

   memset(ram, 0, sizeof(ram));
   memset(hello, 0, sizeof(hello));
   ram[0x400 / 2] = 1;           /* a slave */
   ram[0x402 / 2] = 0x2000;
   ram[0x404 / 2] = SEGMENT;
   answer      = true;
   hello_asked = 0;
   sent_frame  = 0;
   net_board_init(&board, (UINT8 *)ram, (UINT8 *)buffer, "clone", "scud", true, CABINETS);
   CHECK(board.attached && !net_board_running(&board));
   net_board_write_register(&board, 0xc0, 1);
   net_board_run_frame(&board);
   CHECK(net_board_read_register(&board, 0x8a) == 0xe000);
   net_board_write_register(&board, 0x88, 0xf000);
   for (i = 0; i < 20 && board.state != NET_BOARD_READY; i++)
      net_board_run_frame(&board);
   /* the ring is 2, 0, 1 */
   CHECK(board.state == NET_BOARD_READY);
   CHECK(net_board_read_register(&board, 0x8a) == 0x2021 + 2 * 0x20 + 2);
   while (board.ready_delay)
      net_board_run_frame(&board);
}

static bool segment_is(unsigned slot, unsigned id, UINT32 frame)
{
   unsigned i;

   for (i = 0; i < SEGMENT; i++)
      if (board.external[0x100 + slot * SEGMENT + i] != pattern(id, frame, i))
         return false;
   return true;
}

static void run(UINT32 frames)
{
   UINT32 n;
   unsigned i;
   int bad = 0;

   for (n = 1; n <= frames && !bad; n++)
   {
      /* what the game writes now goes out in the next exchange but one */
      for (i = 0; i < SEGMENT; i++)
         board.external[0x100 + i] = pattern(SELF, n + 1, i);
      net_board_run_frame(&board);
      bad += board.state != NET_BOARD_READY || last_frame != (n & 0xffff)
         || board.external[6] != (UINT8)(n >> 8) || board.external[7] != (UINT8)n
         || sent_size != HEADER + SEGMENT
         || !segment_is(1, 0, n & 0xffff) || !segment_is(2, 2, n & 0xffff);
      if (n > 1)
         bad += !segment_is(0, SELF, n) || !segment_is(3, SELF, n)
            || memcmp(sent + HEADER, board.external + 0x100, SEGMENT);
      if (bad)
         printf("exchange %lu\n", (unsigned long)n);
   }
   CHECK(!bad);
}

static UINT8 state[0x40000];

static size_t save(void)
{
   blockfile_t file;

   blockfile_open_write(&file, state, sizeof(state));
   net_board_save_state(&board, &file);
   CHECK(blockfile_finish(&file));
   return file.offset;
}

static void load(size_t size)
{
   blockfile_t file;

   blockfile_open_read(&file, state, size);
   net_board_load_state(&board, &file);
}

/* A cabinet whose ring is only itself comes back as it was. One that had
 * others when the state was made does not wait for them. */
static void test_state(void)
{
   size_t size, i;

   link_up();
   run(5);
   size = save();
   net_board_init(&board, (UINT8 *)ram, (UINT8 *)buffer, "scud", "", true, 1);
   load(size);
   CHECK(board.state == NET_BOARD_ERROR && board.running);
   load(0);
   CHECK(board.state == NET_BOARD_START && !board.running);
   net_board_init(&board, (UINT8 *)ram, (UINT8 *)buffer, "scud", "", false, 1);
   CHECK(save() == size);
   load(size);
   CHECK(!net_board_running(&board));

   net_board_init(&board, (UINT8 *)ram, (UINT8 *)buffer, "scud", "", true, 1);
   ram[0x400 / 2] = 0;
   net_board_write_register(&board, 0xc0, 1);
   net_board_run_frame(&board);
   net_board_write_register(&board, 0x88, 0xf000);
   for (i = 0; i < 9; i++)
      net_board_run_frame(&board);
   CHECK(board.state == NET_BOARD_READY && board.counter == 3);
   board.external[0x100] = 0x5a;
   CHECK(save() == size);
   net_board_run_frame(&board);
   board.comm[0x100] = 0;
   ram[0x402 / 2] = 0;
   load(size);
   CHECK(board.state == NET_BOARD_READY && board.counter == 3 && ram[0x402 / 2] == 0x2000);
   CHECK(board.external[0x100] == 0x5a && board.external == (UINT8 *)buffer);
   net_board_run_frame(&board);
   net_board_run_frame(&board);
   CHECK(board.external[0x100 + SEGMENT] == 0x5a);
   /* Cut off */
   load(size / 2);
   CHECK(board.state <= NET_BOARD_ERROR);
}

#define LINKED 4

static net_board_t boards[LINKED];
static UINT16 rams[LINKED][0x8000];
static UINT16 buffers[LINKED][0x10000];

/* What the link driver does at the start of a frame, for all cabinets, in
 * pieces of @piece bytes. Those from @present on are not there. */
static void link_frame(unsigned present, size_t piece)
{
   UINT8 header[LINKED][NET_PORT_HEADER_SIZE];
   const UINT8 *segment[LINKED];
   size_t size[LINKED], left[LINKED];
   unsigned from, to;

   for (from = 0; from < present; from++)
      size[from] = net_board_link_begin(&boards[from], header[from], &segment[from],
            &left[from]);
   for (to = 0; to < present; to++)
      for (from = 0; from < present; from++)
      {
         size_t at, n;

         if (from == to || !size[from])
            continue;
         CHECK(!net_board_link_receive(&boards[to], header[from], size[from], (UINT16)from));
         for (at = 0; at < left[from]; at += n)
         {
            UINT8 *place;

            n     = left[from] - at < piece ? left[from] - at : piece;
            place = net_board_link_receive(&boards[to], segment[from] + at, n, (UINT16)from);
            if (place)
               memcpy(place, segment[from] + at, n);
         }
      }
}

static void link_start(unsigned id)
{
   memset(rams[id], 0, sizeof(rams[id]));
   rams[id][0x400 / 2] = id != 0;
   rams[id][0x402 / 2] = 0x2000;
   rams[id][0x404 / 2] = SEGMENT;
   link_self           = id;
   net_board_init(&boards[id], (UINT8 *)rams[id], (UINT8 *)buffers[id], "scud", "", true, 2);
   CHECK(boards[id].transport == NET_BOARD_LINK && boards[id].cabinets == LINKED);
   net_board_write_register(&boards[id], 0xc0, 1);
}

static void test_link(void)
{
   unsigned frame, id, slot, i, ready;

   link_count = LINKED;
   for (frame = 0; frame < 60; frame++)
   {
      /* They are switched on one after the other */
      for (id = 0; id < LINKED; id++)
         if (frame == id * 5)
            link_start(id);
      link_frame(LINKED, 24);
      ready = 0;
      for (id = 0; id < LINKED; id++)
      {
         net_board_t *b = &boards[id];
         int bad        = 0;

         if (net_board_read_register(b, 0x8a) == 0xe000)
            net_board_write_register(b, 0x88, 0xf000);
         if (b->state != NET_BOARD_READY)
         {
            if (b->running)
               net_board_run_frame(b);
            continue;
         }
         ready++;
         if (b->counter > 3)
            for (slot = 1; slot < LINKED; slot++)
               for (i = 0; i < SEGMENT; i++)
                  bad += b->external[0x100 + slot * SEGMENT + i]
                     != pattern((id + LINKED - slot) % LINKED, frame - 2, i);
         CHECK(!bad);
         for (i = 0; i < SEGMENT; i++)
            b->external[0x100 + i] = pattern(id, frame, i);
         net_board_run_frame(b);
      }
      /* All or nobody */
      CHECK(ready == 0 || ready == LINKED);
   }
   CHECK(ready == LINKED);

   /* One does not send its frame */
   net_board_write_register(&boards[2], 0xc0, 0);
   link_frame(LINKED, 4096);
   for (id = 0; id < LINKED; id++)
      net_board_run_frame(&boards[id]);
   CHECK(boards[0].state == NET_BOARD_ERROR && boards[3].state == NET_BOARD_ERROR);
   CHECK(boards[2].state == NET_BOARD_START);
   link_count = 0;
}

int main(void)
{
   /* The counter of exchanges has 16 bits */
   link_up();
   run(0x10010);
   ahead = true;
   link_up();
   run(0x10010);
   ahead = false;

   /* Peers that go quiet, change their role or their segment */
   answer = false;
   net_board_run_frame(&board);
   CHECK(board.state == NET_BOARD_ERROR && net_board_read_register(&board, 0x8a) == 0x40);
   link_up();
   deliver(0, 2, 0, 1, SEGMENT);
   CHECK(board.state == NET_BOARD_ERROR);
   link_up();
   deliver(0, 2, 1, 1, SEGMENT - 2);
   CHECK(board.state == NET_BOARD_ERROR);

   /* The game starts over */
   net_board_write_register(&board, 0xc0, 0);
   CHECK(!net_board_running(&board) && net_board_read_register(&board, 0x8a) == 0);

   /* Loopback, a game without a board, and one that is not connected */
   net_board_init(&board, (UINT8 *)ram, (UINT8 *)buffer, "scud", "", true, 1);
   CHECK(board.attached && !board.transport);
   net_board_init(&board, (UINT8 *)ram, (UINT8 *)buffer, "other", "", true, 2);
   CHECK(!board.attached);
   net_board_init(&board, (UINT8 *)ram, (UINT8 *)buffer, "scud", "", false, 2);
   CHECK(!board.attached);

   test_state();
   test_link();

   printf("net_board_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
