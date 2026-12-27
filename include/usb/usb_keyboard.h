/* ============================================================
 *  usb_keyboard.h — USB keyboards, through HID's boot protocol
 *
 *  A class driver for usb_host.h. Almost every keyboard has the
 *  boot protocol: a report of 8 bytes, the modifiers and up to six
 *  keys. The driver turns reports into keys going down and up, and
 *  sets the lock lights.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef USB_KEYBOARD_H
#define USB_KEYBOARD_H

#include "usb/usb_host.h"

typedef struct {
    /* A key, by its HID usage (0x04 is A, 0xE0..0xE7 the modifiers), went
     * down or up. Keys still held when it's unplugged come up first. */
    void (*key)(void *ctx, uint8_t usage, bool down);
    void (*plugged)(void *ctx, bool in);      /* may be NULL */
} UsbKeyboardEvents;

/* The lights, as in the report: Num Lock 1, Caps Lock 2, Scroll Lock 4. */
typedef struct {
    const UsbKeyboardEvents *events;
    void    *ctx;
    uint8_t  interface, endpoint, max_packet, interval;
    bool     here;
    int      setting_up;                      /* which request is next */
    uint8_t  mods, keys[6];                   /* the last report */
    uint8_t  leds, leds_sent;
    bool     leds_known, leds_busy;
    _Alignas(4) uint8_t report[4];
} UsbKeyboard;

extern const UsbClass usb_keyboard_class;     /* ctx: a UsbKeyboard */

void usb_keyboard_init(UsbKeyboard *k, const UsbKeyboardEvents *events, void *ctx);
/* Kept, and set again on a keyboard plugged in later. */
void usb_keyboard_leds(UsbKeyboard *k, uint8_t leds);

#endif /* USB_KEYBOARD_H */
