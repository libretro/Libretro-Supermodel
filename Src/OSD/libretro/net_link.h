#ifndef NET_LINK_H
#define NET_LINK_H

/*
 * The network board's way to the cabinets that run in the same session of the
 * frontend, over its link bus.
 *
 * All cabinets of a family of games are on one bus. They meet once a frame,
 * before their machines run: each sends its segment and takes those of the
 * others. Nothing is under way between two frames.
 */

#include <stdint.h>
#include <boolean.h>
#include <retro_common_api.h>
#include <libretro.h>

RETRO_BEGIN_DECLS

struct net_port;

/* In retro_load_game. @family: what the games are called that can be linked, after the machine.
 * @frame_rate: in millionths of a Hz. Does nothing without a session. */
void net_link_open(retro_environment_t environ_cb, const char *family, uint64_t frame_rate,
      unsigned max_cabinets);
void net_link_close(void);

/* The board that is linked, or NULL */
void net_link_connect(const struct net_port *calls, void *board);

/* Around everything retro_run does */
void net_link_begin_frame(void);
void net_link_end_frame(void);

/* On the bus, this one included: 0 if there is none. Brings it up to date when
 * called from elsewhere than retro_run. */
unsigned net_link_cabinets(void);
void net_link_refresh(void);
/* This cabinet's number, from 0 */
unsigned net_link_index(void);

/* The board exchanges segments with the others */
bool net_link_ready(void);
/* It did and does not any more. Says so once. */
bool net_link_failed(void);

/* The clock, for save states */
uint64_t net_link_tick(void);
void net_link_set_tick(uint64_t tick);

RETRO_END_DECLS

#endif
