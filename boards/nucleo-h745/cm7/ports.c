/* ============================================================
 *  ports.c — see ports.h.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#include "ports.h"
#include "board.h"
#include "usb_cdc.h"
#include "vm/host_platform.h"

#include <string.h>

enum { WAIT_MS = 50 };

static const PortDriver k_usb = {
    12000000, true,
    usb_cdc_open, usb_cdc_opens, usb_cdc_getc, usb_cdc_write, usb_cdc_tx_room, usb_cdc_tx_drop,
};

/* Nothing says when a terminal opens the UART: it always is, since reset. */
static bool     uart_open(unsigned n)  { (void)n; return true; }
static uint32_t uart_opens(unsigned n) { (void)n; return 1; }
static int      uart_getc(unsigned n)  { (void)n; return board_uart_getc(); }
static size_t   uart_write(unsigned n, const char *data, size_t len) { (void)n; return board_uart_write(data, len); }
static size_t   uart_room(unsigned n)  { (void)n; return board_uart_room(); }
static void     uart_drop(unsigned n)  { (void)n; board_uart_drop(); }
static const PortDriver k_uart = { 115200, false, uart_open, uart_opens, uart_getc, uart_write, uart_room, uart_drop };

static const struct { const char *name; const PortDriver *driver; unsigned unit; } k_ports[] = {
    [PORT_USB1] = { "usb1", &k_usb,  0 },
    [PORT_USB2] = { "usb2", &k_usb,  1 },
    [PORT_USB3] = { "usb3", &k_usb,  2 },
    [PORT_USB4] = { "usb4", &k_usb,  3 },
    [PORT_UART] = { "uart", &k_uart, 0 },
};
_Static_assert(sizeof k_ports / sizeof k_ports[0] == PORT_COUNT, "every port has a driver");
_Static_assert(PORT_USB4 - PORT_USB1 + 1 == USB_PORTS, "every USB port is here");

static struct {
    int    (*filter)(PortId);
    uint32_t opens;                        /* these two as port_event last saw them */
    bool     open;
    volatile bool stalled;                 /* the far end stopped taking what's sent */
} g_ports[PORT_COUNT];

const char *port_name(PortId p) { return k_ports[p].name; }

const char *port_names(void) {
    static char list[PORT_COUNT * 8];
    if (!*list)
        for (PortId p = 0; p < PORT_COUNT; p++) {
            if (p) strncat(list, "|", sizeof list - strlen(list) - 1);
            strncat(list, k_ports[p].name, sizeof list - strlen(list) - 1);
        }
    return list;
}

int port_named(const char *name) {
    for (PortId p = 0; p < PORT_COUNT; p++)
        if (!strcmp(name, k_ports[p].name)) return (int)p;
    return -1;
}

bool     port_fast(PortId p)     { return k_ports[p].driver->fast; }
uint32_t port_bits_per_second(PortId p) { return k_ports[p].driver->bits_per_second; }
bool     port_open(PortId p)     { return k_ports[p].driver->open(k_ports[p].unit); }
uint32_t port_opens(PortId p)    { return k_ports[p].driver->opens(k_ports[p].unit); }
size_t   port_room(PortId p)     { return k_ports[p].driver->room(k_ports[p].unit); }
void     port_drop(PortId p)     { k_ports[p].driver->drop(k_ports[p].unit); }
int      port_getc_raw(PortId p) { return k_ports[p].driver->getc(k_ports[p].unit); }
size_t   port_write(PortId p, const char *data, size_t len) {
    return k_ports[p].driver->write(k_ports[p].unit, data, len);
}

int  port_getc(PortId p) { return g_ports[p].filter ? g_ports[p].filter(p) : port_getc_raw(p); }
void port_filter(PortId p, int (*getc)(PortId)) { g_ports[p].filter = getc; }

bool port_send(PortId p, const char *data, size_t len) {
    uint32_t start = host_platform_monotonic_ms(NULL);
    while (len) {
        if (!port_open(p)) return false;
        size_t n = port_write(p, data, len);
        if (n) {
            g_ports[p].stalled = false;
            data += n;
            len -= n;
            start = host_platform_monotonic_ms(NULL);
            continue;
        }
        if (g_ports[p].stalled) return false;
        if (host_platform_monotonic_ms(NULL) - start > WAIT_MS) {
            g_ports[p].stalled = true;
            return false;
        }
        board_pause();
    }
    return true;
}

PortEvent port_event(PortId p, uint32_t *opens) {
    uint32_t count = port_opens(p);
    bool open = port_open(p), again = count != g_ports[p].opens, was = g_ports[p].open;
    *opens = g_ports[p].opens = count;
    g_ports[p].open = open;
    if (open && (!was || again)) return PORT_OPENED;
    return open != was || again ? PORT_CLOSED : PORT_SAME;
}
