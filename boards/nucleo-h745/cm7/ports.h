/* ============================================================
 *  ports.h — the board's serial ports, all behind one interface: CN13's
 *  four (usb_cdc.h) and the UART (board.h). What uses a port, the main
 *  loop, the guests' consoles, the shell and the viewer's link, knows its
 *  number and nothing of what carries it.
 *
 *  Another kind of connection takes a PortDriver, and a line in ports.c for
 *  each port it has, with its number here. The rest follows: a terminal that
 *  opens it gets a shell, and vm and stop know its name. (Each port's shell
 *  and program need their memory: vmhost.c.)
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef BOARD_PORTS_H
#define BOARD_PORTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef unsigned PortId;
enum {
    PORT_USB1, PORT_USB2, PORT_USB3, PORT_USB4, PORT_UART,
    PORT_COUNT,
    PORT_RTT    = PORT_COUNT,              /* no port: the debugger's log only (rtt.h) */
    PORT_SCREEN = PORT_USB1                /* the one that can be a screen (lcdlink.h) */
};

/* What carries a port. None of these waits. unit: which of the driver's. */
typedef struct {
    /* Of the wire. fast: USB all the way, with no UART to set the pace. */
    uint32_t bits_per_second;
    bool     fast;
    /* Whether a terminal is there. One that can't tell says yes. */
    bool     (*open)(unsigned unit);
    /* How many times one has come, so that closing and opening again between
     * two looks shows. One that can't tell says 1. */
    uint32_t (*opens)(unsigned unit);
    /* A byte from the far end, or -1. */
    int      (*getc)(unsigned unit);
    /* Queues what there's room for, and says how much that was. */
    size_t   (*write)(unsigned unit, const char *data, size_t len);
    size_t   (*room)(unsigned unit);
    /* Forgets what's queued and not yet on its way. */
    void     (*drop)(unsigned unit);
} PortDriver;

const char *port_name(PortId p);           /* "usb1" */
const char *port_names(void);              /* "usb1|usb2|..." */
int         port_named(const char *name);  /* or -1 */

bool     port_fast(PortId p);
uint32_t port_bits_per_second(PortId p);
bool     port_open(PortId p);
uint32_t port_opens(PortId p);
size_t   port_write(PortId p, const char *data, size_t len);
size_t   port_room(PortId p);
void     port_drop(PortId p);

/* Queues all of data, waiting for room. False if the port closed, or the far
 * end took nothing for 50 ms; from then on nothing waits until it does. */
bool port_send(PortId p, const char *data, size_t len);

/* A typed byte, or -1. */
int port_getc(PortId p);
/* Something that looks through what comes first, and hands on the rest: from
 * now on port_getc asks it. It reads the port itself with port_getc_raw. */
void port_filter(PortId p, int (*getc)(PortId));
int  port_getc_raw(PortId p);

/* What happened to a port since the last call, for the main loop alone. One
 * that closed and opened again was opened; *opens is port_opens then. */
typedef enum { PORT_SAME, PORT_OPENED, PORT_CLOSED } PortEvent;
PortEvent port_event(PortId p, uint32_t *opens);

#endif /* BOARD_PORTS_H */
