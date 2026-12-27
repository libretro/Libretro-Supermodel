#ifndef NET_PACKET_H
#define NET_PACKET_H

/*
 * The network board's way to other cabinets over the frontend's netplay.
 *
 * The frontend makes its netpacket calls from the thread that runs the core
 * and the board only uses the session there, so nothing here is shared.
 */

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>
#include <retro_common_api.h>
#include <libretro.h>

RETRO_BEGIN_DECLS

struct net_port;

/* False if the frontend has no such interface */
bool net_packet_register(retro_environment_t environ_cb);
bool net_packet_supported(void);
void net_packet_deinit(void);

/* The board that gets the packets, or NULL */
void net_packet_connect(const struct net_port *calls, void *board, unsigned cabinets);

bool net_packet_active(void);
uint16_t net_packet_local_id(void);
/* To all other cabinets */
void net_packet_send(const void *data, size_t size);
/* Gives the board the packets that have come in */
void net_packet_poll(void);

RETRO_END_DECLS

#endif
