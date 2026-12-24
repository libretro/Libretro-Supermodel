#include "board_thread.h"

static void board_thread_loop(void *userdata)
{
   board_thread_t *board = (board_thread_t*)userdata;
   int finished          = 0;

   for (;;)
   {
      int posted = retro_atomic_load_acquire_int(&board->posted);

      if (posted == finished)
      {
         int key;

         if (retro_atomic_load_acquire_int(&board->quit))
            break;

         key = retro_eventcount_prepare_wait(&board->wake);
         if (     retro_atomic_load_acquire_int(&board->posted) != finished
               || retro_atomic_load_acquire_int(&board->quit))
            retro_eventcount_cancel_wait(&board->wake);
         else
            retro_eventcount_commit_wait(&board->wake, key);
         continue;
      }

      board->run(board->data);

      finished = posted;
      retro_atomic_store_release_int(&board->finished, finished);
      retro_eventcount_notify(&board->idle);
   }

   retro_eventcount_thread_cleanup();
}

bool board_thread_start(board_thread_t *board, board_thread_run_t run, void *data)
{
   if (board->thread)
      return true;

   if (!retro_eventcount_init_lock_free(&board->wake))
      return false;
   if (!retro_eventcount_init_lock_free(&board->idle))
   {
      retro_eventcount_free(&board->wake);
      return false;
   }

   board->run  = run;
   board->data = data;
   retro_atomic_int_init(&board->posted, 0);
   retro_atomic_int_init(&board->finished, 0);
   retro_atomic_int_init(&board->quit, 0);

   board->thread = sthread_create(board_thread_loop, board);
   if (!board->thread)
   {
      retro_eventcount_free(&board->wake);
      retro_eventcount_free(&board->idle);
      return false;
   }
   return true;
}

void board_thread_stop(board_thread_t *board)
{
   if (!board->thread)
      return;

   retro_atomic_store_release_int(&board->quit, 1);
   retro_eventcount_notify(&board->wake);
   sthread_join(board->thread);
   board->thread = NULL;

   retro_eventcount_free(&board->wake);
   retro_eventcount_free(&board->idle);
}

void board_thread_post(board_thread_t *board)
{
   int posted;

   if (!board->thread)
      return;

   /* Only the owner writes this, unsigned so that it may wrap */
   posted = (int)((unsigned)retro_atomic_load_relaxed_int(&board->posted) + 1);
   retro_atomic_store_release_int(&board->posted, posted);
   retro_eventcount_notify(&board->wake);
}

void board_thread_wait(board_thread_t *board)
{
   int posted;

   if (!board->thread)
      return;

   posted = retro_atomic_load_relaxed_int(&board->posted);

   while (retro_atomic_load_acquire_int(&board->finished) != posted)
   {
      int key = retro_eventcount_prepare_wait(&board->idle);

      if (retro_atomic_load_acquire_int(&board->finished) == posted)
         retro_eventcount_cancel_wait(&board->idle);
      else
         retro_eventcount_commit_wait(&board->idle, key);
   }
}

void board_thread_pause(int64_t timeout_us)
{
   retro_eventcount_t ec;

   if (retro_eventcount_init_lock_free(&ec))
   {
      /* Nobody notifies this one, so the bound is what ends the wait */
      int key = retro_eventcount_prepare_wait(&ec);
      retro_eventcount_commit_wait_deadline(&ec, key, timeout_us);
      retro_eventcount_free(&ec);
   }
}
