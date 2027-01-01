/* ============================================================
 *  listen.h — what the PC's programs say to a port, as opposed to what's
 *  typed on it (gfx/display_link.h). Every port has a listener: it answers
 *  a query, which port this is and whether it's a fast one, whatever is
 *  running there; it hands a hello to whoever can show a screen; and the
 *  rest is typing, which port_getc gives the guest or the shell as ever.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef BOARD_LISTEN_H
#define BOARD_LISTEN_H

#include "ports.h"
#include "gfx/display_link.h"

/* From now on, on every port. */
void listen_init(void);

/* The port was closed, or opened: nothing typed yet. opens: port_opens as it
 * was then. What comes after another opening waits for the next of these. */
void listen_reset(PortId p, uint32_t opens);

/* The main loop's turn: takes in what came. True: a hello did, and what
 * follows it is still in the port, for port_getc_raw. Never waits. */
bool listen_poll(PortId p, LinkHello *hello);

#endif /* BOARD_LISTEN_H */
