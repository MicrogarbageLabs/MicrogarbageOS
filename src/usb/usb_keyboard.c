/* ============================================================
 *  usb_keyboard.c — USB keyboards, through HID's boot protocol
 *  See usb/usb_keyboard.h. Public domain (CC0). No warranty.
 * ============================================================ */

#include "usb/usb_keyboard.h"

#include <string.h>

enum { SET_REPORT = 9, SET_IDLE = 10, SET_PROTOCOL = 11 };
enum { FIRST_MODIFIER = 0xE0, TOO_MANY_KEYS = 1, FIRST_KEY = 4 };
enum { ASK_BOOT_PROTOCOL, ASK_NO_IDLE, SET_UP };

void usb_keyboard_init(UsbKeyboard *k, const UsbKeyboardEvents *events, void *ctx) {
    memset(k, 0, sizeof *k);
    k->events = events;
    k->ctx = ctx;
}

void usb_keyboard_leds(UsbKeyboard *k, uint8_t leds) { k->leds = leds; }

static bool probe(void *ctx, UsbHost *h, const uint8_t *d, unsigned bytes) {
    UsbKeyboard *k = ctx;
    (void)h;
    if (d[5] != 3 || d[6] != 1 || d[7] != 1) return false;   /* HID, boot, keyboard */
    for (unsigned at = d[0]; at + 7 <= bytes; at += d[at]) {
        const uint8_t *e = d + at;
        if (e[0] < 2) break;
        if (e[0] < 7 || e[1] != 5 || !(e[2] & 0x80) || (e[3] & 3) != 3) continue;
        unsigned size = (e[4] | (unsigned)e[5] << 8) & 0x7FFu;
        if (size < 8 || size > USB_PIPE_MAX) continue;
        k->interface = d[2];
        k->endpoint = e[2];
        k->max_packet = (uint8_t)size;
        k->interval = e[6];
        return true;
    }
    return false;
}

static void start(void *ctx, UsbHost *h) {
    UsbKeyboard *k = ctx;
    (void)h;
    k->here = true;
    k->setting_up = ASK_BOOT_PROTOCOL;
    k->mods = 0;
    memset(k->keys, 0, sizeof k->keys);
    k->leds_known = k->leds_busy = false;
    if (k->events->plugged) k->events->plugged(k->ctx, true);
}

/* ---- reports ---- */

static bool holds(const uint8_t keys[6], uint8_t usage) {
    for (int i = 0; i < 6; i++) if (keys[i] == usage) return true;
    return false;
}

static void set_mods(UsbKeyboard *k, uint8_t mods) {
    uint8_t changed = k->mods ^ mods;
    k->mods = mods;
    for (int i = 0; i < 8; i++)
        if (changed & (1u << i))
            k->events->key(k->ctx, (uint8_t)(FIRST_MODIFIER + i), (mods >> i) & 1);
}

static void set_keys(UsbKeyboard *k, const uint8_t keys[6]) {
    uint8_t was[6];
    memcpy(was, k->keys, 6);
    memcpy(k->keys, keys, 6);
    for (int i = 0; i < 6; i++)
        if (was[i] >= FIRST_KEY && !holds(keys, was[i])) k->events->key(k->ctx, was[i], false);
    for (int i = 0; i < 6; i++) {
        bool again = false;                          /* listed twice: once is enough */
        for (int j = 0; j < i; j++) again |= keys[j] == keys[i];
        if (keys[i] >= FIRST_KEY && !again && !holds(was, keys[i]))
            k->events->key(k->ctx, keys[i], true);
    }
}

static void report(void *ctx, UsbHost *h, const uint8_t *data, unsigned bytes) {
    UsbKeyboard *k = ctx;
    uint8_t      keys[6];
    (void)h;
    if (bytes < 8) return;
    memcpy(keys, data + 2, 6);
    /* The modifiers first, so a key comes with the ones it was struck with. */
    set_mods(k, data[0]);
    /* More keys held than it can tell apart: it says so in every place, and
     * what is held stays as it was. */
    if (keys[0] != TOO_MANY_KEYS) set_keys(k, keys);
}

/* ---- requests ---- */

static void asked(void *ctx, UsbHost *h, UsbStatus status, unsigned actual) {
    UsbKeyboard *k = ctx;
    (void)h; (void)status; (void)actual;             /* some refuse one or both, and work */
    k->setting_up++;
}

static void lit(void *ctx, UsbHost *h, UsbStatus status, unsigned actual) {
    UsbKeyboard *k = ctx;
    (void)h; (void)status; (void)actual;             /* one with no lights may refuse */
    k->leds_busy = false;
    k->leds_known = true;
}

static void poll(void *ctx, UsbHost *h, uint32_t now_ms) {
    UsbKeyboard *k = ctx;
    (void)now_ms;
    if (h->control.active) return;
    if (k->setting_up == ASK_BOOT_PROTOCOL) {
        usb_host_control(h, 0x21, SET_PROTOCOL, 0, k->interface, NULL, 0, asked, k);
    } else if (k->setting_up == ASK_NO_IDLE) {       /* report only when something changes */
        usb_host_control(h, 0x21, SET_IDLE, 0, k->interface, NULL, 0, asked, k);
    } else if (k->setting_up == SET_UP) {
        if (usb_host_open_pipe(h, k->endpoint, k->max_packet, k->interval, report, k))
            k->setting_up++;
    } else if (!k->leds_busy && (!k->leds_known || k->leds != k->leds_sent)) {
        k->report[0] = k->leds_sent = k->leds;
        k->leds_busy = usb_host_control(h, 0x21, SET_REPORT, 0x0200, k->interface,
                                        k->report, 1, lit, k);
    }
}

static void gone(void *ctx, UsbHost *h) {
    static const uint8_t none[6] = { 0 };
    UsbKeyboard *k = ctx;
    (void)h;
    if (!k->here) return;                            /* taken, but never configured */
    k->here = false;
    set_keys(k, none);
    set_mods(k, 0);
    if (k->events->plugged) k->events->plugged(k->ctx, false);
}

const UsbClass usb_keyboard_class = { probe, start, poll, gone };
