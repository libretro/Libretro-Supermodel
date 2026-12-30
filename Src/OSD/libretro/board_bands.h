#ifndef BOARD_BANDS_H
#define BOARD_BANDS_H

/*
 * Work that can be done in parts, in any order and several at a time: the bands
 * of lines of a picture. The owner does parts too, and is back when all are
 * done, so that nothing comes later than it would with one thread, or another way.
 *
 * As with board_thread.h no side takes a lock. The parts are handed out by a counter.
 */

#include <boolean.h>
#include <retro_common_api.h>
#include <retro_atomic.h>

#include "board_thread.h"

RETRO_BEGIN_DECLS

#define BOARD_BANDS_HELPERS 3
#define BOARD_BANDS_THREADS (BOARD_BANDS_HELPERS + 1)

/* @thread: below BOARD_BANDS_THREADS, for what each has to have for itself */
typedef void (*board_bands_run_t)(void *data, int band, int thread);

struct board_bands;

typedef struct board_bands_helper
{
   board_thread_t      thread;
   struct board_bands *owner;
   int                 number;    /* from 1 on */
} board_bands_helper_t;

typedef struct board_bands
{
   board_bands_helper_t helpers[BOARD_BANDS_HELPERS];
   int                 count;     /* of helpers that run */
   retro_atomic_int_t  next;      /* the first band that nobody has */
   int                 bands;
   board_bands_run_t   run;
   void               *data;
} board_bands_t;

/* The object has to be zeroed before its first start. @helpers: up to
 * BOARD_BANDS_HELPERS, or -1 for as many as there are other cores. That there
 * are fewer or none is no error. */
void board_bands_start(board_bands_t *bands, int helpers);
void board_bands_stop(board_bands_t *bands);

/* Every one from 0 to before @count. @bands: NULL for no helpers. */
void board_bands_run(board_bands_t *bands, board_bands_run_t run, void *data, int count);

RETRO_END_DECLS

#endif
