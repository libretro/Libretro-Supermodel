#ifndef BOARD_THREAD_H
#define BOARD_THREAD_H

/*
 * A thread that runs one of the machine's boards whenever it is told to.
 *
 * One thread, the owner, starts, posts to, waits for and stops the board
 * thread. Neither side takes a lock: the counters below say what is to be
 * done and what has been, and the eventcounts only put an idle side to sleep.
 */

#include <stdint.h>
#include <boolean.h>
#include <retro_common_api.h>
#include <retro_atomic.h>
#include <rthreads/rthreads.h>
#include <rthreads/retro_eventcount.h>

RETRO_BEGIN_DECLS

typedef void (*board_thread_run_t)(void *data);

typedef struct board_thread
{
   retro_eventcount_t  wake;      /* the board thread sleeps on this         */
   retro_eventcount_t  idle;      /* the owner sleeps on this                */
   sthread_t          *thread;    /* NULL while stopped                      */
   board_thread_run_t  run;
   void               *data;
   retro_atomic_int_t  posted;    /* runs asked for, written by the owner    */
   retro_atomic_int_t  finished;  /* the last one run, written by the thread */
   retro_atomic_int_t  quit;
} board_thread_t;

/* The object has to be zeroed before its first start. Fails, leaving it
 * stopped, if there is no thread or no way to sleep without a lock. */
bool board_thread_start(board_thread_t *board, board_thread_run_t run, void *data);

/* Waits for the current run to finish and ends the thread. Does nothing
 * if it is not running. */
void board_thread_stop(board_thread_t *board);

/* Asks for a run. Posts that come in before the thread gets to them are
 * served by one run. */
void board_thread_post(board_thread_t *board);

/* Sleeps until everything posted has been run. */
void board_thread_wait(board_thread_t *board);

/* Gives up the CPU for a bounded time, for retrying something that gives no
 * notification of its own. Callers bound it by the number of retries. */
void board_thread_pause(int64_t timeout_us);

RETRO_END_DECLS

#endif
