/* ============================================================
 *  vm_console.c — see vm_console.h.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#include "vm_console.h"
#include "board.h"
#include "lcdlink.h"
#include "usb_cdc.h"
#include "vm/host_platform.h"

#include <stdint.h>

enum { WAIT_MS = 50 };

typedef struct {
    bool   (*open)(void);
    size_t (*room)(void);
    void   (*write)(const char *data, size_t len);
    int    (*getc)(void);
    char     last;                         /* the last byte a guest wrote */
} Port;

/* Queues all of data, waiting for room; false if the port closed or
 * the host stopped reading for WAIT_MS. */
static bool send(const Port *p, const char *data, size_t len) {
    uint32_t start = host_platform_monotonic_ms(NULL);
    while (len) {
        if (!p->open()) return false;
        size_t room = p->room();
        if (!room) {
            if (host_platform_monotonic_ms(NULL) - start > WAIT_MS) return false;
            board_pause();
            continue;
        }
        if (room > len) room = len;
        p->write(data, room);
        data += room;
        len -= room;
        start = host_platform_monotonic_ms(NULL);
    }
    return true;
}

static int console_read(VmHostTransport *t, void *buf, unsigned cap) {
    const Port *port = t->ctx;
    unsigned char *out = buf;
    unsigned n = 0;
    int c;
    while (n < cap && (c = port->getc()) >= 0) out[n++] = (unsigned char)c;
    return (int)n;
}

/* Reports every byte written, even the ones dropped: a guest has no use
 * for a short count from a terminal nobody's watching. A \n that comes
 * after a \r already (the shell writes \r\n) stays as it is. */
static int console_write(VmHostTransport *t, const void *buf, unsigned n) {
    Port *port = t->ctx;
    const char *p = buf, *run = p, *end = p + n;
    bool ok = true;
    for (; p < end && ok; p++) {
        char prev = p > (const char *)buf ? p[-1] : port->last;
        if (*p != '\n' || prev == '\r') continue;
        ok = send(port, run, (size_t)(p - run)) && send(port, "\r\n", 2);
        run = p + 1;
    }
    if (ok && run < end) send(port, run, (size_t)(end - run));
    if (n) port->last = ((const char *)buf)[n - 1];
    return (int)n;
}

/* Half of it: each byte might be a \n. */
static unsigned console_room(VmHostTransport *t) {
    const Port *port = t->ctx;
    return port->open() ? (unsigned)port->room() / 2u : 1u << 16;
}

static int console_flush(VmHostTransport *t) { (void)t; return 0; }

/* The terminal at the far end does its own line discipline: the
 * guests get bytes as they're typed already. */
static int console_set_raw(VmHostTransport *t, bool enable) { (void)t; (void)enable; return 0; }

static bool always(void) { return true; }

static Port g_usb  = { usb_cdc_open, usb_cdc_tx_room, usb_cdc_write, lcdlink_getc, 0 };
static Port g_uart = { always, board_uart_room, board_uart_write, board_uart_getc, 0 };

#define CONSOLE(port) { .read_nonblock = console_read, .write = console_write, .flush = console_flush, \
                        .set_raw = console_set_raw, .is_terminal = true, .ctx = &(port), .room = console_room }
static VmHostTransport g_usb_console = CONSOLE(g_usb), g_uart_console = CONSOLE(g_uart);

VmHostTransport *vm_console_usb(void) { return &g_usb_console; }
VmHostTransport *vm_console_uart(void) { return &g_uart_console; }
