/*
 * The communication board of Model 1 cabinets that are linked: how the master finds the others
 * and what the games get, over the link bus and over netplay.
 */

#include <stdio.h>
#include <string.h>

#include "Model1/Model1Comm.h"

static int failures;

#define CHECK(condition) \
   do { if (!(condition)) { printf("model1_link_test.c:%d: %s\n", __LINE__, #condition); failures++; } } while (0)

#define CABINETS 5
#define PART_MOST MODEL1_COMM_BLOCK

#include "fake_network.h"

static model1_comm_t comms[CABINETS];
static unsigned frame;
static UINT8 states[CABINETS][1 << 16];

static void exchange_board(unsigned cabinet)
{
   model1_comm_run(&comms[cabinet]);
}

static bool is_linked(unsigned cabinet)
{
   return comms[cabinet].ring.state.is_linked != 0;
}

static UINT8 *ram(unsigned cabinet)
{
   return comms[cabinet].state.ram;
}

/* What a game does before the board has its frame */
static void write_part(unsigned cabinet)
{
   UINT8 *r = ram(cabinet);
   unsigned i;

   for (i = 0; i < MODEL1_COMM_PART; i++)
      r[0x10 + i] = (UINT8)(r[2] * 16 + (i & 1 ? frame >> 8 : frame) + i / 2);
   r[4]           = 1;
   if (r[1] == 1)
      for (i = 0; i < 10; i++)
         r[6 + i] = (UINT8)(frame + i);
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
   const UINT8 *part = &ram(cabinet)[0x10 + id * MODEL1_COMM_PART];
   unsigned back, i;

   for (back = 0; back < 8; back++)
   {
      const unsigned then = frame - 1 - back;

      for (i = 0; i < MODEL1_COMM_PART && part[i] == (UINT8)(id * 16 + (i & 1 ? then >> 8 : then) + i / 2); i++);
      if (i == MODEL1_COMM_PART)
         return (int)back;
   }
   return -1;
}

/* @roles: 1 the master, 2 a slave, 0 one that only watches */
static void start(bool link, unsigned number, const UINT8 *roles)
{
   unsigned i;

   memset(comms, 0, sizeof(comms));
   start_network(link, number);
   for (self = 0; self < number; self++)
   {
      model1_comm_connect(&comms[self], model1_comm_family("wingwaru", "wingwar"), number);
      model1_comm_reset(&comms[self]);
   }
   /* The games are not ready at the same time */
   for (i = 0; i < number; i++)
   {
      run(30);
      ram(i)[1] = roles[i];
      model1_comm_write(&comms[i], 0, 1);
   }
}

static void check_parts(unsigned machines, unsigned oldest)
{
   unsigned i, id;

   for (i = 0; i < cabinets; i++)
   {
      const UINT8 *r = ram(i);

      CHECK(r[0] == 1 && r[3] == machines && r[5] == 0);
      CHECK(r[1] ? r[2] >= 1 && r[2] <= machines : !r[2]);
      for (id = 1; id <= machines; id++)
         CHECK(age(i, id) >= 0 && age(i, id) <= (int)(id == r[2] ? 0 : oldest));
      CHECK(r[6] == (UINT8)(frame - 1) || r[6] == (UINT8)(frame - 2) || r[1] == 1);
      CHECK((UINT8)(r[6] + 9) == r[15]);
   }
}

static void test_ring(bool link)
{
   static const UINT8 roles[3][CABINETS] = { { 1, 2 }, { 2, 2, 1, 2 }, { 1, 2, 0, 2, 2 } };
   static const unsigned numbers[3]      = { 2, 4, 5 };
   static const unsigned machines[3]     = { 2, 4, 4 };
   blockfile_t file;
   unsigned i, k;

   for (i = 0; i < 3; i++)
   {
      start(link, numbers[i], roles[i]);
      CHECK(ram(0)[0] == 5);
      run(300);
      check_parts(machines[i], 1);
      /* In the order of the ring from the master on */
      if (i == 1)
         CHECK(ram(2)[2] == 1 && ram(3)[2] == 2 && ram(0)[2] == 3 && ram(1)[2] == 4);
      run(100);
      check_parts(machines[i], 1);

      if (link)
      {
         static UINT8 after[CABINETS][MODEL1_COMM_RAM];
         const unsigned then = frame;

         for (k = 0; k < cabinets; k++)
         {
            blockfile_open_write(&file, states[k], sizeof(states[k]));
            model1_comm_save_state(&comms[k], &file);
            CHECK(blockfile_finish(&file));
         }
         run(5);
         for (k = 0; k < cabinets; k++)
         {
            memcpy(after[k], ram(k), MODEL1_COMM_RAM);
            blockfile_open_read(&file, states[k], sizeof(states[k]));
            model1_comm_load_state(&comms[k], &file);
         }
         frame = then;
         run(5);
         for (k = 0; k < cabinets; k++)
            CHECK(!memcmp(after[k], ram(k), MODEL1_COMM_RAM));
      }
   }
}

static void test_leaving(void)
{
   static const UINT8 roles[3] = { 1, 2, 2 };
   unsigned i;

   start(false, 3, roles);
   run(300);
   check_parts(3, 1);

   /* The others go on with what they have, and then get what is new */
   is_late[2] = true;
   run(50);
   CHECK(ram(0)[0] == 1 && ram(1)[0] == 1);
   is_late[2] = false;
   run(10);
   check_parts(3, 1);

   /* The cable is pulled, until the games turn the board on again */
   is_gone[2] = true;
   run(700);
   CHECK(ram(0)[0] == 0xFF && ram(1)[0] == 0xFF);
   is_gone[2] = false;
   run(50);
   CHECK(is_linked(0) && is_linked(1) && is_linked(2) && ram(0)[0] == 0xFF);
   for (i = 0; i < 3; i++)
   {
      model1_comm_write(&comms[i], 0, 0);
      model1_comm_write(&comms[i], 0, 1);
   }
   run(300);
   check_parts(3, 1);
}

int main(void)
{
   CHECK(!strcmp(model1_comm_family("vformula", "vr"), "vformula") && !model1_comm_family("vf", ""));
   test_ring(true);
   test_ring(false);
   test_leaving();
   if (!failures)
      printf("model1_link_test: ok\n");
   return failures != 0;
}
