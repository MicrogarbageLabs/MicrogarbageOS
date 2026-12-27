/* ============================================================
 *  test_input.c — keys made into events
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "input"
#include "hxtests.h"

#include "input/input.h"

#include <string.h>

static Input g;

static InputEvent next(void) {
    InputEvent e = { 0 };
    HXREQUIRE(input_read(&g, &e));
    return e;
}

static uint32_t typed(uint8_t usage) {       /* what a tap types */
    input_key(&g, usage, true, 0);
    input_key(&g, usage, false, 0);
    InputEvent down = next(), up = next();
    HXCHECK_EQ_INT(INPUT_DOWN, down.kind);
    HXCHECK_EQ_INT(INPUT_UP, up.kind);
    HXCHECK_EQ_INT(0, (int)up.text);
    return down.text;
}

static void hold(uint8_t usage, bool down) {
    InputEvent e;
    input_key(&g, usage, down, 0);
    HXREQUIRE(input_read(&g, &e));
}

/* Every printable character is somewhere on each layout, where it should be. */
HXTEST(the_layouts) {
    static const struct { const InputLayout *l; const char *plain, *shift; } k[] = {
        { &input_layout_us, "1234567890-=[]\\;'`,./", "!@#$%^&*()_+{}|:\"~<>?" },
        { &input_layout_uk, "1234567890-=[]#;'`,./", "!\"\xA3$%^&*()_+{}~:@\xAC<>?" },
    };
    static const uint8_t place[] = { 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2D,
        0x2E, 0x2F, 0x30, 0x31, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38 };
    for (int l = 0; l < 2; l++) {
        input_init(&g, k[l].l);
        HXREQUIRE_EQ_INT((int)sizeof place, (int)strlen(k[l].plain));
        for (int shift = 0; shift < 2; shift++) {
            if (shift) hold(INPUT_KEY_RIGHT_SHIFT, true);
            for (int i = 0; i < 26; i++)
                HXCHECK_EQ_INT((shift ? 'A' : 'a') + i, (int)typed((uint8_t)(INPUT_KEY_A + i)));
            for (unsigned i = 0; i < sizeof place; i++)
                HXCHECK_EQ_INT((uint8_t)(shift ? k[l].shift : k[l].plain)[i], (int)typed(place[i]));
        }
    }
}

HXTEST(caps_lock_is_for_letters) {
    input_init(&g, NULL);
    HXCHECK_EQ_INT(1, input_leds(&g));
    HXCHECK_EQ_INT(0, (int)typed(INPUT_KEY_CAPS_LOCK));
    HXCHECK_EQ_INT(3, input_leds(&g));
    HXCHECK_EQ_INT('A', (int)typed(INPUT_KEY_A));
    HXCHECK_EQ_INT('1', (int)typed(INPUT_KEY_1));
    hold(INPUT_KEY_LEFT_SHIFT, true);
    HXCHECK_EQ_INT('a', (int)typed(INPUT_KEY_A));
    HXCHECK_EQ_INT('!', (int)typed(INPUT_KEY_1));
    (void)typed(INPUT_KEY_CAPS_LOCK);
    HXCHECK_EQ_INT(1, input_leds(&g));
}

HXTEST(shortcuts_type_nothing_but_say_which_key) {
    input_init(&g, NULL);
    hold(INPUT_KEY_LEFT_CTRL, true);
    input_key(&g, INPUT_KEY_A + 2, true, 5);
    InputEvent e = next();
    HXCHECK_EQ_INT(INPUT_KEY_A + 2, e.key);
    HXCHECK_EQ_INT(INPUT_CTRL | INPUT_NUM, e.mods);
    HXCHECK_EQ_INT(0, (int)e.text);
    HXCHECK_EQ_INT(5, (int)e.time_ms);
}

HXTEST(either_shift_will_do) {
    input_init(&g, NULL);
    hold(INPUT_KEY_LEFT_SHIFT, true);
    hold(INPUT_KEY_RIGHT_SHIFT, true);
    hold(INPUT_KEY_LEFT_SHIFT, false);
    HXCHECK_EQ_INT('A', (int)typed(INPUT_KEY_A));
    hold(INPUT_KEY_RIGHT_SHIFT, false);
    HXCHECK_EQ_INT('a', (int)typed(INPUT_KEY_A));
}

HXTEST(the_number_pad) {
    input_init(&g, NULL);
    HXCHECK_EQ_INT('7', (int)typed(0x5F));
    HXCHECK_EQ_INT('.', (int)typed(INPUT_KEY_PAD_POINT));
    HXCHECK_EQ_INT('/', (int)typed(INPUT_KEY_PAD_DIVIDE));
    HXCHECK_EQ_INT('\n', (int)typed(INPUT_KEY_PAD_ENTER));
    (void)typed(INPUT_KEY_NUM_LOCK);
    input_key(&g, 0x5F, true, 0);
    InputEvent e = next();
    HXCHECK_EQ_INT(INPUT_KEY_HOME, e.key);
    HXCHECK_EQ_INT(0, (int)e.text);
    HXCHECK_EQ_INT('+', (int)typed(INPUT_KEY_PAD_PLUS));
    InputEvent none;
    input_key(&g, 0x5D, true, 0);                      /* 5: nothing to move to */
    HXCHECK(!input_read(&g, &none));
}

HXTEST(a_held_key_repeats) {
    InputEvent e;
    int n = 0;
    input_init(&g, NULL);
    input_key(&g, INPUT_KEY_A, true, 1000);
    (void)next();
    for (uint32_t t = 1000; t < 1000 + INPUT_DELAY_MS; t++) input_poll(&g, t);
    HXCHECK(!input_read(&g, &e));
    for (uint32_t t = 0; t < 10 * INPUT_REPEAT_MS; t++) {
        input_poll(&g, 1000 + INPUT_DELAY_MS + t);
        while (input_read(&g, &e)) {
            HXCHECK_EQ_INT(INPUT_REPEAT, e.kind);
            HXCHECK_EQ_INT('a', (int)e.text);
            n++;
        }
    }
    HXCHECK_EQ_INT(10, n);
    /* A second key takes over; letting go of the first doesn't stop it. */
    input_key(&g, INPUT_KEY_A + 1, true, 5000);
    input_key(&g, INPUT_KEY_A, false, 5001);
    (void)next(); (void)next();
    input_poll(&g, 6000);
    HXCHECK_EQ_INT('b', (int)next().text);
    input_key(&g, INPUT_KEY_A + 1, false, 6001);
    (void)next();
    input_poll(&g, 9000);
    HXCHECK(!input_read(&g, &e));
    input_key(&g, INPUT_KEY_LEFT_SHIFT, true, 9000);   /* modifiers don't */
    (void)next();
    input_poll(&g, 12000);
    HXCHECK(!input_read(&g, &e));
}

HXTEST(a_slow_reader_is_told) {
    InputEvent e;
    int n = 0, lost = 0;
    input_init(&g, NULL);
    for (int i = 0; i < 100; i++) {
        input_key(&g, INPUT_KEY_A, true, 0);
        input_key(&g, INPUT_KEY_A, false, 0);
    }
    while (input_read(&g, &e)) { n++; HXCHECK(e.kind != INPUT_LOST); }
    HXCHECK_EQ_INT(INPUT_QUEUE, n);
    input_key(&g, INPUT_KEY_A, true, 0);
    while (input_read(&g, &e)) lost += e.kind == INPUT_LOST;
    HXCHECK_EQ_INT(1, lost);
}

HXTEST(a_new_reader_starts_clean) {
    InputEvent e;
    input_init(&g, NULL);
    input_keyboard(&g, true, 0);
    input_key(&g, INPUT_KEY_A, true, 0);
    input_restart(&g);
    HXCHECK_EQ_INT(INPUT_KEYBOARD_IN, next().kind);
    input_poll(&g, 5000);
    HXCHECK(!input_read(&g, &e));
    input_keyboard(&g, false, 0);
    HXCHECK_EQ_INT(INPUT_KEYBOARD_OUT, next().kind);
    input_restart(&g);
    HXCHECK(!input_read(&g, &e));
}

HXTESTS_MAIN()
