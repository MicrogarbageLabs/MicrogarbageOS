/* ============================================================
 *  usb_sim.h — a pretend USB port with a pretend keyboard
 *
 *  A UsbController for machines whose real USB belongs to their
 *  operating system. A PC's window gives its keys to the keyboard
 *  here, and they come out of the host stack as they would on a
 *  device: plugged in, reset, read, configured, polled.
 *
 *  The keyboard is strict where real ones are: it answers only at
 *  its address, after a reset, with the right toggles, and speaks
 *  its own report format until told to use the boot protocol. It
 *  can also misbehave, for tests.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef USB_SIM_H
#define USB_SIM_H

#include "usb/usb_host.h"

#include <stdint.h>      /* first: newlib's stdatomic.h needs it */
#include <stdatomic.h>
#include <stdbool.h>

#define USB_SIM_QUEUE 256

typedef struct {
    /* What the other thread asks for: keys and plugging. A single writer
     * and a single reader (the thread that polls the host). */
    _Atomic uint16_t asked[USB_SIM_QUEUE];
    atomic_uint      asked_head, asked_tail;

    /* The port and the device: the host's thread only. */
    bool     connected, resetting, enabled;
    uint32_t changes;
    uint8_t  address, next_address, configured, boot;
    uint8_t  leds;
    uint8_t  held[256 / 8];
    uint8_t  report[8];
    bool     report_new, toggle;
    struct { const uint8_t *data; uint8_t small[2]; unsigned bytes; bool in, stall; uint8_t request; } reply;

    /* Misbehaviour, for tests. */
    unsigned fail;             /* this many stages get no answer */
    bool     silent;           /* stages never finish */
    bool     refuse_hid;       /* stalls SET_PROTOCOL, SET_IDLE and SET_REPORT */
    bool     halt;             /* stalls the interrupt endpoint until it's cleared */
    unsigned junk_configs;     /* this many configuration reads come out as rubbish */
    const uint8_t *device, *config;    /* instead of the keyboard's own */
    unsigned stages, cancels;  /* counted */
    unsigned dropped;          /* reports lost to a wrong toggle */
} UsbSim;

extern const UsbController usb_sim;            /* ctx: a UsbSim */

void usb_sim_init(UsbSim *s);

/* From any one thread. False: too many are waiting, and it was dropped. */
bool usb_sim_plug(UsbSim *s, bool in);
bool usb_sim_key(UsbSim *s, uint8_t usage, bool down);

#endif /* USB_SIM_H */
