#include <features/features_cpu.h>

#include "board_bands.h"

static void do_bands(board_bands_t *bands, int thread)
{
   int band;

   while ((band = retro_atomic_fetch_add_int(&bands->next, 1)) < bands->bands)
      bands->run(bands->data, band, thread);
}

static void help(void *data)
{
   board_bands_helper_t *helper = (board_bands_helper_t*)data;
   do_bands(helper->owner, helper->number);
}

void board_bands_start(board_bands_t *bands, int helpers)
{
   if (helpers < 0)
      helpers = (int)cpu_features_get_core_amount() - 1;
   if (helpers > BOARD_BANDS_HELPERS)
      helpers = BOARD_BANDS_HELPERS;
   while (bands->count < helpers)
   {
      board_bands_helper_t *helper = &bands->helpers[bands->count];

      helper->owner  = bands;
      helper->number = bands->count + 1;
      if (!board_thread_start(&helper->thread, help, helper))
         break;
      bands->count++;
   }
}

void board_bands_stop(board_bands_t *bands)
{
   while (bands->count)
      board_thread_stop(&bands->helpers[--bands->count].thread);
}

void board_bands_run(board_bands_t *bands, board_bands_run_t run, void *data, int count)
{
   int i;

   if (!bands || !bands->count)
   {
      for (i = 0; i < count; i++)
         run(data, i, 0);
      return;
   }
   /* The helpers see these once they are posted to */
   bands->run   = run;
   bands->data  = data;
   bands->bands = count;
   retro_atomic_int_init(&bands->next, 0);
   for (i = 0; i < bands->count; i++)
      board_thread_post(&bands->helpers[i].thread);
   do_bands(bands, 0);
   for (i = 0; i < bands->count; i++)
      board_thread_wait(&bands->helpers[i].thread);
}
