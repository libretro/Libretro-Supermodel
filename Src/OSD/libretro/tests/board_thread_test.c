/* Checks what the machine relies on: that waiting really covers everything
 * posted, that nothing runs once a wait has returned, that a board which
 * runs at its own pace can be interrupted, that threads can be stopped and
 * started again, and that each band of a picture is done, once. Counts, never clocks: a lost wake-up hangs the test. */

#include <stdio.h>
#include <string.h>

#include "board_bands.h"
#include "board_thread.h"

#define FRAMES 20000

static int failures;

#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", msg); failures++; } } while (0)

struct board
{
   board_thread_t     thread;
   int                runs;     /* plain on purpose, the posts and waits order it */
   retro_atomic_int_t pause;
   retro_atomic_int_t chunks;
};

static void run_frame(void *data)
{
   struct board *board = (struct board*)data;
   board->runs++;
}

/* Never done by itself, like a sound board with a queue that never fills */
static void run_until_paused(void *data)
{
   struct board *board = (struct board*)data;
   while (!retro_atomic_load_acquire_int(&board->pause))
      retro_atomic_inc_int(&board->chunks);
}

static void test_frames(void)
{
   static struct board a, b;
   int i;

   CHECK(board_thread_start(&a.thread, run_frame, &a), "start");
   CHECK(board_thread_start(&b.thread, run_frame, &b), "start second");
   for (i = 1; i <= FRAMES; i++)
   {
      board_thread_post(&a.thread);
      board_thread_post(&b.thread);
      board_thread_wait(&a.thread);
      board_thread_wait(&b.thread);
      if (a.runs != i || b.runs != i)
         break;
   }
   CHECK(a.runs == FRAMES && b.runs == FRAMES, "one run for each frame");

   /* Not waited for, but stopping has to finish it */
   board_thread_post(&a.thread);
   board_thread_stop(&a.thread);
   board_thread_stop(&b.thread);
   CHECK(a.runs == FRAMES + 1, "stopping finishes what was posted");

   /* Stopped threads ignore everything */
   board_thread_post(&a.thread);
   board_thread_wait(&a.thread);
   board_thread_stop(&a.thread);
   CHECK(a.runs == FRAMES + 1, "nothing runs after stopping");
}

static void test_pause(void)
{
   static struct board c;
   int i;

   retro_atomic_int_init(&c.pause, 0);
   retro_atomic_int_init(&c.chunks, 0);

   for (i = 0; i < 200; i++)
   {
      int chunks;

      if (!c.thread.thread)
         CHECK(board_thread_start(&c.thread, run_until_paused, &c), "restart");

      board_thread_post(&c.thread);
      board_thread_post(&c.thread);

      retro_atomic_store_release_int(&c.pause, 1);
      board_thread_wait(&c.thread);
      chunks = retro_atomic_load_acquire_int(&c.chunks);
      board_thread_pause(100);
      CHECK(retro_atomic_load_acquire_int(&c.chunks) == chunks, "nothing runs while paused");
      retro_atomic_store_release_int(&c.pause, 0);

      if (i % 10 == 0)
         board_thread_stop(&c.thread);
   }
   board_thread_stop(&c.thread);
}

#define BANDS 15

struct picture
{
   int done[BANDS];                       /* plain as well */
   int by_thread[BOARD_BANDS_THREADS];
};

static void do_band(void *data, int band, int thread)
{
   struct picture *p = (struct picture*)data;
   p->done[band]++;
   p->by_thread[thread]++;
}

static void test_bands(int helpers)
{
   static board_bands_t bands;
   struct picture p;
   int i, k, sum;

   memset(&p, 0, sizeof(p));
   board_bands_start(&bands, helpers);
   CHECK(helpers < 0 || bands.count == helpers, "all helpers run");
   for (i = 1; i <= FRAMES; i++)
   {
      board_bands_run(&bands, do_band, &p, BANDS);
      for (k = 0; k < BANDS && p.done[k] == i; k++) ;
      if (k < BANDS)
         break;
   }
   CHECK(i > FRAMES, "each band once in each frame");
   for (sum = k = 0; k < BOARD_BANDS_THREADS; k++)
      sum += p.by_thread[k];
   CHECK(sum == FRAMES * BANDS, "no thread has the number of another");
   board_bands_run(&bands, do_band, &p, 0);
   board_bands_stop(&bands);
   board_bands_run(&bands, do_band, &p, BANDS);
   board_bands_run(NULL, do_band, &p, BANDS);
   CHECK(p.done[0] == FRAMES + 2 && p.done[BANDS - 1] == FRAMES + 2, "bands without helpers");
   CHECK(sum + 2 * BANDS == p.by_thread[0] + p.by_thread[1] + p.by_thread[2] + p.by_thread[3], "all by the owner then");
}

int main(void)
{
   test_frames();
   test_pause();
   test_bands(0);
   test_bands(1);
   test_bands(BOARD_BANDS_HELPERS);
   test_bands(-1);
   printf("%s (%s)\n", failures ? "FAILED" : "OK", retro_eventcount_backend_name());
   return failures ? 1 : 0;
}
