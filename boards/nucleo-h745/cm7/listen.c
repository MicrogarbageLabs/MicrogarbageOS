/* ============================================================
 *  listen.c — see listen.h. Public domain (CC0). No warranty.
 * ============================================================ */
#include "listen.h"

#include <stdio.h>

/* More than the port's driver holds, so that a hello or a query behind bytes
 * that nobody read still gets here after listen_reset. */
enum { TYPED = 1024 };

static struct {
    LinkListener listener;
    uint32_t     opens;                    /* the opening of the port this is about */
    bool         asked;                    /* a query waits for its answer */
    /* The main loop puts bytes in and a guest's task takes them out, each with
     * an index of its own: the loop can come between any two instructions. */
    volatile uint32_t in, out;
    uint8_t      typed[TYPED];
} g_ports[PORT_COUNT];

/* The ports' filter (ports.h): a byte typed on a terminal, or -1. */
static int typed(PortId p) {
    uint32_t out = g_ports[p].out;
    if (out == g_ports[p].in) return -1;
    int c = g_ports[p].typed[out % TYPED];
    g_ports[p].out = out + 1u;
    return c;
}

void listen_init(void) {
    for (PortId p = 0; p < PORT_COUNT; p++) port_filter(p, typed);
}

void listen_reset(PortId p, uint32_t opens) {
    g_ports[p].opens = opens;
    g_ports[p].listener.n = 0;
    g_ports[p].asked = false;
    g_ports[p].out = g_ports[p].in;
}

/* All of it or none yet: a guest may be writing on the port too. */
static void answer(PortId p) {
    LinkPort port = { .fast = port_fast(p), .screen = p == PORT_SCREEN, .bits_per_second = port_bits_per_second(p),
                      .board = "Nucleo-H745ZI-Q" };
    uint8_t packet[LINK_PORT_BYTES];
    if (port_room(p) < sizeof packet) return;
    snprintf(port.name, sizeof port.name, "%s", port_name(p));
    port_write(p, (const char *)packet, link_port(packet, &port));
    g_ports[p].asked = false;
}

bool listen_poll(PortId p, LinkHello *hello) {
    int c;
    if (port_opens(p) != g_ports[p].opens) return false;
    while (TYPED - (g_ports[p].in - g_ports[p].out) >= LINK_HELLO_BYTES && (c = port_getc_raw(p)) >= 0) {
        uint8_t   out[LINK_HELLO_BYTES];
        LinkHeard heard;
        unsigned  n = link_listen(&g_ports[p].listener, (uint8_t)c, out, hello, &heard);
        uint32_t  in = g_ports[p].in;
        for (unsigned i = 0; i < n; i++) g_ports[p].typed[in++ % TYPED] = out[i];
        __asm__ volatile("" ::: "memory");
        g_ports[p].in = in;
        if (heard == LINK_HEARD_QUERY) g_ports[p].asked = true;
        if (heard == LINK_HEARD_HELLO) return true;
    }
    if (g_ports[p].asked) answer(p);
    return false;
}
