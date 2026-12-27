/* ============================================================
 *  input_events.h — what a key press looks like to a program
 *
 *  Shared by host and guest, so it needs nothing but <stdint.h>.
 *
 *  `key` says which key, by its place on the keyboard: a USB HID
 *  usage. `text` is what it types with the modifiers and locks as
 *  they are, in Unicode, or 0. Use `text` for typing and `key` for
 *  everything else.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef INPUT_EVENTS_H
#define INPUT_EVENTS_H

#include <stdint.h>

enum {
    INPUT_DOWN = 1,
    INPUT_REPEAT,            /* held: again, with its text */
    INPUT_UP,                /* not from every source; don't depend on it */
    INPUT_KEYBOARD_IN,       /* a keyboard was plugged in, or there is one */
    INPUT_KEYBOARD_OUT,      /* unplugged; its held keys came up first */
    INPUT_LOST               /* the reader was too slow: events are missing here,
                              * and keys thought held may not be */
};

typedef struct {
    uint8_t  kind;
    uint8_t  mods;           /* INPUT_SHIFT... */
    uint16_t key;            /* INPUT_KEY_... */
    uint32_t text;           /* Unicode, or 0 */
    uint32_t time_ms;
} InputEvent;

#define INPUT_CTRL   0x01u
#define INPUT_SHIFT  0x02u
#define INPUT_ALT    0x04u
#define INPUT_GUI    0x08u
#define INPUT_ALTGR  0x10u   /* the right Alt */
#define INPUT_CAPS   0x20u   /* locked */
#define INPUT_NUM    0x40u

/* Letters are INPUT_KEY_A + 0..25, digits INPUT_KEY_1 + 0..8 and _0,
 * function keys INPUT_KEY_F1 + 0..11. */
enum {
    INPUT_KEY_A = 0x04, INPUT_KEY_1 = 0x1E, INPUT_KEY_0 = 0x27,
    INPUT_KEY_ENTER = 0x28, INPUT_KEY_ESCAPE, INPUT_KEY_BACKSPACE, INPUT_KEY_TAB, INPUT_KEY_SPACE,
    INPUT_KEY_CAPS_LOCK = 0x39, INPUT_KEY_F1 = 0x3A,
    INPUT_KEY_PRINT_SCREEN = 0x46, INPUT_KEY_SCROLL_LOCK, INPUT_KEY_PAUSE, INPUT_KEY_INSERT,
    INPUT_KEY_HOME, INPUT_KEY_PAGE_UP, INPUT_KEY_DELETE, INPUT_KEY_END, INPUT_KEY_PAGE_DOWN,
    INPUT_KEY_RIGHT, INPUT_KEY_LEFT, INPUT_KEY_DOWN, INPUT_KEY_UP,
    INPUT_KEY_NUM_LOCK, INPUT_KEY_PAD_DIVIDE, INPUT_KEY_PAD_TIMES, INPUT_KEY_PAD_MINUS,
    INPUT_KEY_PAD_PLUS, INPUT_KEY_PAD_ENTER, INPUT_KEY_PAD_1, INPUT_KEY_PAD_0 = 0x62,
    INPUT_KEY_PAD_POINT, INPUT_KEY_MENU = 0x65,
    INPUT_KEY_LEFT_CTRL = 0xE0, INPUT_KEY_LEFT_SHIFT, INPUT_KEY_LEFT_ALT, INPUT_KEY_LEFT_GUI,
    INPUT_KEY_RIGHT_CTRL, INPUT_KEY_RIGHT_SHIFT, INPUT_KEY_RIGHT_ALT, INPUT_KEY_RIGHT_GUI
};

#endif /* INPUT_EVENTS_H */
