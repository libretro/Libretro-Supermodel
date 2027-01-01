/*
 * The communication board of System 32 cabinets that are linked: how the master finds the others
 * and what the games get, over the link bus and over netplay. With each of its three programs.
 */

#include <stdio.h>
#include <string.h>

#include "System32/System32Comm.h"

static int failures;

#define CHECK(condition) \
   do { if (!(condition)) { printf("system32_link_test.c:%d: %s\n", __LINE__, #condition); failures++; } } while (0)

#define CABINETS 5
#define PART_MOST SYSTEM32_COMM_BLOCK

#include "fake_network.h"

/* Where the programs have what in the RAM: see system32_comm_program_t */
typedef struct
{
   const char *family;
   unsigned linked, failed, role, master, slave, id, machines, ready, part_size, part, parts;
} program_t;

static const program_t programs[] =
{
   { "radr",     4, 4, 2, 1, 0, 1, 0, 3, 0x80, 0x480, 0x080 },
   { "orunners", 4, 0, 2, 1, 0, 1, 0, 3, 0xE0, 0x710, 0x010 },
   { "f1lap",    0, 0, 1, 1, 2, 2, 3, 4, 0xE0, 0x010, 0x0F0 }
};

static const program_t *program;
static system32_comm_t comms[CABINETS];
static unsigned frame;
static UINT8 states[CABINETS][1 << 16];

static void exchange_board(unsigned cabinet)
{
   system32_comm_run(&comms[cabinet]);
}

static bool is_linked(unsigned cabinet)
{
   return comms[cabinet].ring.state.is_linked != 0;
}

static UINT8 *ram(unsigned cabinet)
{
   return comms[cabinet].state.ram;
}

static UINT8 part_byte(unsigned id, unsigned then, unsigned i)
{
   return (UINT8)(id * 16 + (i & 1 ? then >> 8 : then) + i / 2);
}

/* What a game does before the board has its frame */
static void write_part(unsigned cabinet)
{
   UINT8 *r = ram(cabinet);
   unsigned i;

   if (r[program->linked] != 1)
      return;
   for (i = 0; i < program->part_size; i++)
      r[program->part + i] = part_byte(r[program->id], frame, i);
   r[program->ready]       = 1;
   if (r[program->role] == program->master)
      for (i = 0; i < 10; i++)
         r[6 + i]          = (UINT8)(frame + i);
}

static void run(unsigned frames)
{
   unsigned i;

   for (; frames--; frame++)
   {
      if (on_link)
         link_frame();
      for (i = 0; i < cabinets; i++)
         if (!is_gone[i] && !is_late[i])
            write_part(i);
      exchange_all();
   }
}

/* How many frames old the part of number @id is, or -1 if it is none */
static int age(unsigned cabinet, unsigned id)
{
   const UINT8 *part = &ram(cabinet)[program->parts + (id - 1) * program->part_size];
   unsigned back, i;

   for (back = 0; back < 8; back++)
   {
      for (i = 0; i < program->part_size && part[i] == part_byte(id, frame - 1 - back, i); i++);
      if (i == program->part_size)
         return (int)back;
   }
   return -1;
}

/* @master: which of them is it */
static void start(bool link, unsigned number, unsigned master)
{
   unsigned i;

   memset(comms, 0, sizeof(comms));
   start_network(link, number);
   for (self = 0; self < number; self++)
   {
      system32_comm_connect(&comms[self], program->family, number);
      system32_comm_reset(&comms[self]);
   }
   /* The games are not ready at the same time */
   for (i = 0; i < number; i++)
   {
      run(30);
      ram(i)[program->role] = (UINT8)(i == master ? program->master : program->slave);
      system32_comm_write(&comms[i], 0, 1);
   }
}

static void check_parts(unsigned oldest)
{
   unsigned i, id;

   for (i = 0; i < cabinets; i++)
   {
      const UINT8 *r = ram(i);

      CHECK(r[program->linked] == 1 && r[program->machines] == cabinets);
      CHECK(r[program->id] >= 1 && r[program->id] <= cabinets);
      for (id = 1; id <= cabinets; id++)
         CHECK(age(i, id) >= 0 && age(i, id) <= (int)(id == r[program->id] ? 0 : oldest));
      CHECK(r[6] == (UINT8)(frame - 1) || r[6] == (UINT8)(frame - 2));
      CHECK((UINT8)(r[6] + 9) == r[15]);
   }
}

static void test_ring(bool link)
{
   static const unsigned numbers[3] = { 2, 4, 3 };
   static const unsigned masters[3] = { 0, 2, 0 };
   blockfile_t file;
   unsigned i, k;

   for (i = 0; i < 3; i++)
   {
      start(link, numbers[i], masters[i]);
      run(700);
      check_parts(1);
      /* In the order of the ring from the master on */
      for (k = 0; k < cabinets; k++)
         CHECK(ram(k)[program->id] == (k + cabinets - masters[i]) % cabinets + 1);
      run(100);
      check_parts(1);

      if (link)
      {
         static UINT8 after[CABINETS][SYSTEM32_COMM_RAM];
         const unsigned then = frame;

         for (k = 0; k < cabinets; k++)
         {
            blockfile_open_write(&file, states[k], sizeof(states[k]));
            system32_comm_save_state(&comms[k], &file, "Link");
            CHECK(blockfile_finish(&file));
         }
         run(5);
         for (k = 0; k < cabinets; k++)
         {
            memcpy(after[k], ram(k), SYSTEM32_COMM_RAM);
            blockfile_open_read(&file, states[k], sizeof(states[k]));
            system32_comm_load_state(&comms[k], &file, "Link");
         }
         frame = then;
         run(5);
         for (k = 0; k < cabinets; k++)
            CHECK(!memcmp(after[k], ram(k), SYSTEM32_COMM_RAM));
      }
   }
}

static void test_leaving(void)
{
   unsigned i;

   start(false, 3, 0);
   run(700);
   check_parts(1);

   /* The others go on with what they have, and then get what is new */
   is_late[2] = true;
   run(50);
   CHECK(ram(0)[program->linked] == 1 && ram(1)[program->linked] == 1);
   is_late[2] = false;
   run(10);
   check_parts(1);

   /* The cable is pulled, until the games turn the board on again */
   is_gone[2] = true;
   run(700);
   CHECK(ram(0)[program->failed] == 0xFF && ram(1)[program->failed] == 0xFF);
   is_gone[2] = false;
   run(50);
   CHECK(is_linked(0) && is_linked(1) && is_linked(2) && ram(0)[program->failed] == 0xFF);
   for (i = 0; i < 3; i++)
   {
      system32_comm_write(&comms[i], 0, 0);
      system32_comm_write(&comms[i], 0, 1);
   }
   run(700);
   check_parts(1);
}

int main(void)
{
   unsigned i;

   CHECK(!strcmp(system32_comm_family("orunnersu", "orunners"), "orunners") && !system32_comm_family("ga2", ""));
   CHECK(!strcmp(system32_comm_family("scrossa", "scross"), "scrossa") && !system32_comm_family("scross", ""));
   for (i = 0; i < 3; i++)
   {
      program = &programs[i];
      test_ring(true);
      test_ring(false);
      test_leaving();
   }
   if (!failures)
      printf("system32_link_test: ok\n");
   return failures != 0;
}
