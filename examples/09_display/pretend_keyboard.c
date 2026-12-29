/* ============================================================
 *  pretend_keyboard.c — see pretend_keyboard.h.
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#include "pretend_keyboard.h"

#include "usb/usb_host.h"

#include <stddef.h>

static UsbSim             g_port;
static UsbHost            g_usb;
static UsbKeyboard        g_keyboard;
static const InputLayout *g_layout;
static const char        *g_type;

UsbSim *pretend_keyboard_init(const UsbKeyboardEvents *events, const InputLayout *layout, bool plugged_in) {
    g_layout = layout;
    usb_sim_init(&g_port);
    usb_keyboard_init(&g_keyboard, events, NULL);
    usb_host_init(&g_usb, &usb_sim, &g_port);
    usb_host_add_class(&g_usb, &usb_keyboard_class, &g_keyboard);
    if (plugged_in) usb_sim_plug(&g_port, true);
    return &g_port;
}

void pretend_keyboard_type(const char *text) { g_type = text; }

/* The key that types c, and whether with Shift. */
static uint8_t key_for(char c, bool *shift) {
    const InputLayout *l = g_layout;
    for (int k = 0; k < INPUT_LAYOUT_KEYS; k++) {
        *shift = l->shift[k] == c && l->plain[k] != c;
        if (*shift || l->plain[k] == c) return (uint8_t)(INPUT_LAYOUT_FIRST + k);
    }
    return 0;
}

static void type_next(uint32_t now) {
    static uint32_t next;
    if (!g_type || !*g_type || g_usb.state != USB_READY) return;
    if (!next) next = now + 500;
    if ((int32_t)(now - next) < 0) return;
    next = now + 50;
    char c = *g_type++;
    bool    shift = false;
    uint8_t usage = 0;
    if (c == '\\' && *g_type) {        /* a key that isn't a letter */
        c = *g_type++;
        switch (c) {
        case 'n': usage = INPUT_KEY_ENTER; break;
        case 't': usage = INPUT_KEY_TAB; break;
        case 'e': usage = INPUT_KEY_ESCAPE; break;
        case 'b': usage = INPUT_KEY_BACKSPACE; break;
        case 'u': usage = INPUT_KEY_UP; break;
        case 'd': usage = INPUT_KEY_DOWN; break;
        case 'l': usage = INPUT_KEY_LEFT; break;
        case 'r': usage = INPUT_KEY_RIGHT; break;
        default: break;
        }
    }
    if (!usage) usage = key_for(c, &shift);
    if (!usage) return;
    if (shift) usb_sim_key(&g_port, INPUT_KEY_LEFT_SHIFT, true);
    usb_sim_key(&g_port, usage, true);
    usb_sim_key(&g_port, usage, false);
    if (shift) usb_sim_key(&g_port, INPUT_KEY_LEFT_SHIFT, false);
}

void pretend_keyboard_poll(uint32_t now, uint8_t leds) {
    static uint32_t last;
    if (now == last) return;
    last = now;
    type_next(now);
    usb_host_poll(&g_usb, now);
    usb_keyboard_leds(&g_keyboard, leds);
}
