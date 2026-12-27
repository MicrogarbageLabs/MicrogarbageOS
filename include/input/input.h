/* ============================================================
 *  input.h — keys going down and up, made into events
 *
 *  Between the things that have keys (a USB keyboard, buttons) and
 *  the program that reads them: keeps the modifiers and locks,
 *  finds what each key types on the layout in use, repeats a key
 *  that's held, and queues the events.
 *
 *  All from one thread. Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef INPUT_H
#define INPUT_H

#include "input/input_events.h"

#include <stdbool.h>
#include <stdint.h>

/* What the keys type: for usages 0x04 to 0x38, plain and with Shift; and
 * the key ISO keyboards have beside the left Shift (0x64). 0: nothing. */
#define INPUT_LAYOUT_FIRST  0x04
#define INPUT_LAYOUT_KEYS   (0x38 - 0x04 + 1)
typedef struct {
    const char *name;
    uint16_t    plain[INPUT_LAYOUT_KEYS], shift[INPUT_LAYOUT_KEYS];
    uint16_t    iso_plain, iso_shift;
} InputLayout;
extern const InputLayout input_layout_us, input_layout_uk;

#ifndef INPUT_QUEUE
#define INPUT_QUEUE 64
#endif
#define INPUT_DELAY_MS   400     /* before a held key repeats */
#define INPUT_REPEAT_MS  33

typedef struct {
    const InputLayout *layout;
    uint8_t    held_mods;        /* a bit each for usages 0xE0..0xE7 */
    uint8_t    locks;            /* INPUT_CAPS, INPUT_NUM */
    uint8_t    held;             /* the key that's repeating, or 0 */
    uint32_t   repeat_at;
    unsigned   keyboards;
    uint32_t   now;              /* the last time given */
    bool       lost;
    unsigned   head, count;
    InputEvent queue[INPUT_QUEUE];
} Input;

/* NULL: the US layout. Num Lock starts on. */
void input_init(Input *in, const InputLayout *layout);

void input_key(Input *in, uint8_t usage, bool down, uint32_t now_ms);
void input_keyboard(Input *in, bool plugged_in, uint32_t now_ms);
/* Repeats a held key: call it every few milliseconds. */
void input_poll(Input *in, uint32_t now_ms);

bool input_read(Input *in, InputEvent *out);
/* For a new reader: nothing from before, but INPUT_KEYBOARD_IN if there is
 * one. A key already held doesn't repeat. */
void input_restart(Input *in);

/* The lights to show: as usb_keyboard_leds takes them. */
uint8_t input_leds(const Input *in);

#endif /* INPUT_H */
