/*
 * What the tests of machines have in place of the link bus and netplay: neither is there.
 */

#include "Network/net_port.h"
#include "board_thread.h"
#include "net_link.h"
#include "net_packet.h"

unsigned net_link_cabinets(void) { return 0; }
unsigned net_link_index(void) { return 0; }
bool net_packet_supported(void) { return false; }
bool net_packet_active(void) { return false; }
uint16_t net_packet_local_id(void) { return 0; }
void net_packet_send(const void *data, size_t size) { (void)data; (void)size; }
void net_packet_poll(void) { }
#ifndef HAVE_BOARD_THREAD
void board_thread_pause(int64_t timeout_us) { (void)timeout_us; }
#endif
void net_link_connect(const net_port_t *calls, void *board) { (void)calls; (void)board; }

void net_packet_connect(const net_port_t *calls, void *board, unsigned cabinets)
{
   (void)calls;
   (void)board;
   (void)cabinets;
}
