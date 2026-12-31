/* ============================================================
 *  usb_cdc.h — USB_PORTS serial ports on the Nucleo's user USB (CN13):
 *  one device with as many CDC ACM functions, each of which Linux shows
 *  as a /dev/ttyACMn and Windows as a COM port, with no driver to
 *  install. Four is all the core has endpoints for. One that isn't open
 *  takes no processor time: the core turns the host's polls away itself.
 *
 *  Full speed, on the H745's USB2 OTG_FS core and its internal PHY,
 *  clocked by PLL3 from the ST-LINK's 8 MHz; or without that, by the HSI48,
 *  which the CRS keeps trimmed to the host's start-of-frame packets. The
 *  rest of the board sees these as ports (ports.h). The USB ID is pid.codes's test ID
 *  (1209:0001), which is only for testing on your own desk.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef BOARD_USB_CDC_H
#define BOARD_USB_CDC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { USB_PORTS = 4 };                    /* the ports below: 0 to 3 */

/* The clock, the transceiver and the core, then it connects to the
 * host. NULL, or why it couldn't. */
const char *usb_cdc_init(void);

/* Whether a terminal has the port open: the host configured the device
 * and set DTR, which terminals (PuTTY included) do when they open it. */
bool usb_cdc_open(unsigned port);

/* Queues what there's room for, and says how much that was; it never waits.
 * None of it while no terminal has the port open. */
size_t usb_cdc_write(unsigned port, const char *data, size_t len);

/* How many bytes usb_cdc_write can take right now. */
size_t usb_cdc_tx_room(unsigned port);

/* Forgets what's queued and not yet on its way. */
void usb_cdc_tx_drop(unsigned port);

/* How many times the port has been opened: one that was closed and opened
 * again between two looks at usb_cdc_open shows here. */
uint32_t usb_cdc_opens(unsigned port);

/* A byte from the host, or -1 if none has come. */
int usb_cdc_getc(unsigned port);

typedef struct {
    bool     configured;     /* the host set configuration 1 */
    bool     dtr;
    uint32_t baud;           /* what the terminal set; the link ignores it */
    uint32_t resets;         /* bus resets seen, by them all */
    uint32_t crs_isr;        /* the CRS's status: SYNCOKF [0] once it trims */
} UsbCdcStatus;
UsbCdcStatus usb_cdc_status(unsigned port);

void OTG_FS_IRQHandler(void);

#endif /* BOARD_USB_CDC_H */
