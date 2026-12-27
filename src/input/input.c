/* ============================================================
 *  input.c — keys going down and up, made into events
 *  See input/input.h. Public domain (CC0). No warranty.
 * ============================================================ */

#include "input/input.h"

#include <string.h>

/* ---- layouts ---- */

#define LETTERS_PLAIN 'a','b','c','d','e','f','g','h','i','j','k','l','m', \
                      'n','o','p','q','r','s','t','u','v','w','x','y','z'
#define LETTERS_SHIFT 'A','B','C','D','E','F','G','H','I','J','K','L','M', \
                      'N','O','P','Q','R','S','T','U','V','W','X','Y','Z'
/* After the digits: Enter, Escape, Backspace, Tab, Space. */
#define EDITING '\n', 0, 0, '\t', ' '

const InputLayout input_layout_us = {
    "us",
    { LETTERS_PLAIN, '1','2','3','4','5','6','7','8','9','0', EDITING,
      '-','=','[',']','\\','\\',';','\'','`',',','.','/' },
    { LETTERS_SHIFT, '!','@','#','$','%','^','&','*','(',')', EDITING,
      '_','+','{','}','|','|',':','"','~','<','>','?' },
    '\\', '|'
};

const InputLayout input_layout_uk = {
    "uk",
    { LETTERS_PLAIN, '1','2','3','4','5','6','7','8','9','0', EDITING,
      '-','=','[',']','#','#',';','\'','`',',','.','/' },
    { LETTERS_SHIFT, '!','"',0xA3,'$','%','^','&','*','(',')', EDITING,
      '_','+','{','}','~','~',':','@',0xAC,'<','>','?' },
    '\\', '|'
};

/* The number pad with Num Lock on, from 0x54. */
static const char k_pad[] = "/*-+\n1234567890.";
/* And off: 1 to 9, 0 and the point move instead. 5 does nothing. */
static const uint8_t k_pad_moves[] = {
    INPUT_KEY_END, INPUT_KEY_DOWN, INPUT_KEY_PAGE_DOWN, INPUT_KEY_LEFT, 0, INPUT_KEY_RIGHT,
    INPUT_KEY_HOME, INPUT_KEY_UP, INPUT_KEY_PAGE_UP, INPUT_KEY_INSERT, INPUT_KEY_DELETE,
};

static uint8_t mods_now(const Input *in) {
    uint8_t h = in->held_mods, m = in->locks;
    if (h & 0x11) m |= INPUT_CTRL;
    if (h & 0x22) m |= INPUT_SHIFT;
    if (h & 0x04) m |= INPUT_ALT;
    if (h & 0x40) m |= INPUT_ALTGR;
    if (h & 0x88) m |= INPUT_GUI;
    return m;
}

/* What it types. A shortcut (Ctrl, Alt, GUI) types nothing. */
static uint32_t text_of(const Input *in, unsigned key, uint8_t mods) {
    if (mods & (INPUT_CTRL | INPUT_ALT | INPUT_GUI)) return 0;
    if (key >= INPUT_KEY_PAD_DIVIDE && key <= INPUT_KEY_PAD_POINT)
        return (uint8_t)k_pad[key - INPUT_KEY_PAD_DIVIDE];
    bool shift = (mods & INPUT_SHIFT) != 0;
    if (key == 0x64) return shift ? in->layout->iso_shift : in->layout->iso_plain;
    if (key < INPUT_LAYOUT_FIRST || key >= INPUT_LAYOUT_FIRST + INPUT_LAYOUT_KEYS) return 0;
    uint16_t plain = in->layout->plain[key - INPUT_LAYOUT_FIRST];
    if (plain >= 'a' && plain <= 'z' && (mods & INPUT_CAPS)) shift = !shift;
    return shift ? in->layout->shift[key - INPUT_LAYOUT_FIRST] : plain;
}

/* ---- the queue ---- */

static void push(Input *in, uint8_t kind, unsigned key, uint32_t now) {
    if (in->lost) {
        if (in->count > INPUT_QUEUE / 2) return;         /* let it catch up first */
        in->lost = false;
        push(in, INPUT_LOST, 0, now);
    }
    if (in->count == INPUT_QUEUE) { in->lost = true; return; }
    uint8_t mods = mods_now(in);
    in->queue[(in->head + in->count++) % INPUT_QUEUE] = (InputEvent){
        .kind = kind, .mods = mods, .key = (uint16_t)key, .time_ms = now,
        .text = kind == INPUT_DOWN || kind == INPUT_REPEAT ? text_of(in, key, mods) : 0,
    };
}

bool input_read(Input *in, InputEvent *out) {
    if (!in->count) return false;
    *out = in->queue[in->head];
    in->head = (in->head + 1u) % INPUT_QUEUE;
    in->count--;
    return true;
}

/* ---- keys ---- */

void input_init(Input *in, const InputLayout *layout) {
    memset(in, 0, sizeof *in);
    in->layout = layout ? layout : &input_layout_us;
    in->locks = INPUT_NUM;
}

/* The key a program sees: the number pad's moves with Num Lock off. */
static unsigned as_seen(const Input *in, uint8_t usage) {
    if (usage >= INPUT_KEY_PAD_1 && usage <= INPUT_KEY_PAD_POINT && !(in->locks & INPUT_NUM))
        return k_pad_moves[usage - INPUT_KEY_PAD_1];
    return usage;
}

static bool repeats(unsigned key) {
    return key != INPUT_KEY_CAPS_LOCK && key != INPUT_KEY_NUM_LOCK &&
           key != INPUT_KEY_SCROLL_LOCK && key != INPUT_KEY_PAUSE &&
           key != INPUT_KEY_PRINT_SCREEN && key < INPUT_KEY_LEFT_CTRL;
}

void input_key(Input *in, uint8_t usage, bool down, uint32_t now_ms) {
    if (usage >= INPUT_KEY_LEFT_CTRL && usage <= INPUT_KEY_RIGHT_GUI) {
        uint8_t bit = (uint8_t)(1u << (usage - INPUT_KEY_LEFT_CTRL));
        in->held_mods = (uint8_t)(down ? in->held_mods | bit : in->held_mods & ~bit);
    }
    if (down && usage == INPUT_KEY_CAPS_LOCK) in->locks ^= INPUT_CAPS;
    if (down && usage == INPUT_KEY_NUM_LOCK)  in->locks ^= INPUT_NUM;

    unsigned key = as_seen(in, usage);
    if (key) push(in, down ? INPUT_DOWN : INPUT_UP, key, now_ms);
    if (!down) {
        if (in->held == usage) in->held = 0;
    } else if (key && repeats(key)) {                    /* the last one struck repeats */
        in->held = usage;
        in->repeat_at = now_ms + INPUT_DELAY_MS;
    }
}

void input_poll(Input *in, uint32_t now_ms) {
    in->now = now_ms;
    if (!in->held || (int32_t)(now_ms - in->repeat_at) < 0) return;
    in->repeat_at = now_ms + INPUT_REPEAT_MS;
    /* A reader that's behind doesn't need more of the same. */
    unsigned key = as_seen(in, in->held);
    if (key && in->count < INPUT_QUEUE / 4) push(in, INPUT_REPEAT, key, now_ms);
}

void input_keyboard(Input *in, bool plugged_in, uint32_t now_ms) {
    if (plugged_in) in->keyboards++;
    else if (in->keyboards) in->keyboards--;
    push(in, plugged_in ? INPUT_KEYBOARD_IN : INPUT_KEYBOARD_OUT, 0, now_ms);
}

void input_restart(Input *in) {
    in->head = in->count = 0;
    in->lost = false;
    in->held = 0;
    if (in->keyboards) push(in, INPUT_KEYBOARD_IN, 0, in->now);
}

uint8_t input_leds(const Input *in) {
    return (uint8_t)((in->locks & INPUT_NUM ? 1u : 0u) | (in->locks & INPUT_CAPS ? 2u : 0u));
}
