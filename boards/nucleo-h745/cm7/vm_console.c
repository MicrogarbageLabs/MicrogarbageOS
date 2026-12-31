/* ============================================================
 *  vm_console.c — see vm_console.h.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#include "vm_console.h"

typedef struct {
    PortId port;
    char   last;                           /* the last byte a guest wrote */
} Console;

static int console_read(VmHostTransport *t, void *buf, unsigned cap) {
    const Console *con = t->ctx;
    unsigned char *out = buf;
    unsigned n = 0;
    int c;
    while (n < cap && (c = port_getc(con->port)) >= 0) out[n++] = (unsigned char)c;
    return (int)n;
}

/* Reports every byte written, even the ones dropped: a guest has no use
 * for a short count from a terminal nobody's watching. A \n that comes
 * after a \r already (the shell writes \r\n) stays as it is. */
static int console_write(VmHostTransport *t, const void *buf, unsigned n) {
    Console *con = t->ctx;
    const char *p = buf, *run = p, *end = p + n;
    bool ok = true;
    for (; p < end && ok; p++) {
        char prev = p > (const char *)buf ? p[-1] : con->last;
        if (*p != '\n' || prev == '\r') continue;
        ok = port_send(con->port, run, (size_t)(p - run)) && port_send(con->port, "\r\n", 2);
        run = p + 1;
    }
    if (ok && run < end) port_send(con->port, run, (size_t)(end - run));
    if (n) con->last = ((const char *)buf)[n - 1];
    return (int)n;
}

/* Half of it: each byte might be a \n. */
static unsigned console_room(VmHostTransport *t) {
    const Console *con = t->ctx;
    return port_open(con->port) ? (unsigned)port_room(con->port) / 2u : 1u << 16;
}

static int console_flush(VmHostTransport *t) { (void)t; return 0; }

/* The terminal at the far end does its own line discipline: the
 * guests get bytes as they're typed already. */
static int console_set_raw(VmHostTransport *t, bool enable) { (void)t; (void)enable; return 0; }

VmHostTransport *vm_console(PortId port) {
    static Console         consoles[PORT_COUNT];
    static VmHostTransport transports[PORT_COUNT];
    if (!transports[port].ctx) {
        consoles[port] = (Console){ .port = port };
        transports[port] = (VmHostTransport){
            .read_nonblock = console_read, .write = console_write, .flush = console_flush,
            .set_raw = console_set_raw, .is_terminal = true, .ctx = &consoles[port], .room = console_room,
        };
    }
    return &transports[port];
}
