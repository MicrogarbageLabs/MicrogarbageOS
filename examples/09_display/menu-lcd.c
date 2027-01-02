/* 09_display/menu-lcd.c — a device's settings menu on a character LCD, such as
 * a 16x2 with an HD44780. It's menu.c for those: its name ends in -lcd, so a
 * host with such a display runs it when it's asked for "menu" (docs/text-lcd.md).
 *
 * Five keys work it. Up and down pick a setting, left and right change it, and
 * Enter edits text, flips a switch or does what it says. In text, Enter keeps
 * what was typed and Escape doesn't.
 *
 * With one row, a setting's value shows while it's being changed. With two, it's
 * under the name. With more, and 20 columns, there's a setting to a row.
 *
 * Public domain (CC0). No warranty.
 */

#include "input.h"
#include "text_lcd.h"
#include "vm_runtime.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

enum { TURN_MS = 25, PEEK = 60, STEPS = 5, TEXT = 32, NAME = 6 };     /* NAME: the longest */

/* ---- the settings ---- */

typedef enum { TEXTS, LEVEL, CHOICE, SWITCH, SECONDS, ACTION } Kind;
typedef struct {
    const char        *name;
    Kind               kind;
    int               *value;
    char              *text;
    int                size;           /* of the text, or how many choices */
    const char        *accept;         /* the characters it takes; NULL for any */
    const char *const *choices;
} Setting;

static char g_name[17] = "LCD demo", g_address[16] = "192.168.1.20";
static int  g_volume = 40, g_tone, g_mute, g_light = 1, g_seconds;
static const char *const k_tones[] = { "Beep", "Chime", "Buzz" };

static const Setting k_settings[] = {
    { .name = "Name",    .kind = TEXTS,   .text = g_name, .size = sizeof g_name },
    { .name = "IP",      .kind = TEXTS,   .text = g_address, .size = sizeof g_address, .accept = "0123456789." },
    { .name = "Volume",  .kind = LEVEL,   .value = &g_volume },
    { .name = "Tone",    .kind = CHOICE,  .value = &g_tone, .choices = k_tones, .size = 3 },
    { .name = "Mute",    .kind = SWITCH,  .value = &g_mute },
    { .name = "Uptime",  .kind = SECONDS, .value = &g_seconds },
    { .name = "Quit",    .kind = ACTION },
    { .name = "Light",   .kind = SWITCH,  .value = &g_light },     /* last: some have none */
};
static int  g_count, g_at, g_top;
static int  g_peek;                    /* turns left of showing the value, in one row */
static bool g_editing;
static char g_before[TEXT];            /* the text, for Escape */

/* ---- drawing ---- */

static int g_bar[STEPS + 1];           /* what to put for 0 to 5 columns of dots */

static void make_characters(void) {
    g_bar[0] = ' ';
    for (int i = 1; i <= STEPS; i++) {
        uint8_t rows[8];
        for (int r = 0; r < 8; r++) rows[r] = (uint8_t)(0x1F << (STEPS - i));
        g_bar[i] = lcd_glyph(i - 1, rows, i >= 3 ? '#' : ' ');
    }
}

/* Exactly `width` characters: what's under them is gone, with no blank between. */
static void put(int col, int row, int width, const char *text) { lcd_printf(col, row, "%-*.*s", width, width, text); }

static void draw_text(const Setting *s, int col, int row, int width, bool editing) {
    const int length = (int)strlen(s->text);
    if (!editing) {
        put(col, row, width, s->text);
        if (length > width) lcd_put(col + width - 1, row, '>');        /* there's more */
        return;
    }
    const int from = length >= width ? length - width + 1 : 0;     /* the end, and the cursor after it */
    put(col, row, width, s->text + from);
    if (lcd_info.flags & (TEXT_LCD_LINE | TEXT_LCD_BLOCK)) lcd_cursor(col + length - from, row, TEXT_LCD_CURSOR_LINE);
    else lcd_put(col + length - from, row, '_');
}

static void draw_value(const Setting *s, int col, int row, int width, bool editing) {
    char number[16];
    switch (s->kind) {
    case TEXTS:  draw_text(s, col, row, width, editing); break;
    case CHOICE: put(col, row, width, s->choices[*s->value]); break;
    case SWITCH: put(col, row, width, *s->value ? "On" : "Off"); break;
    case ACTION: put(col, row, width, width >= 11 ? "Press Enter" : "Enter"); break;
    case SECONDS:
        snprintf(number, sizeof number, "%d s", *s->value);
        put(col, row, width, number);
        break;
    case LEVEL: {
        const int bar = width - 4;
        int       dots = (*s->value * bar * STEPS + 50) / 100;
        for (int i = 0; i < bar; i++, dots -= STEPS)
            lcd_put(col + i, row, g_bar[dots < 0 ? 0 : dots > STEPS ? STEPS : dots]);
        lcd_printf(col + bar, row, "%4d", *s->value);
        break;
    }
    }
}

static void draw(void) {
    const int cols = lcd_info.cols, rows = lcd_info.rows;
    const Setting *s = &k_settings[g_at];
    if (!g_editing) lcd_cursor(0, 0, TEXT_LCD_NO_CURSOR);
    if (rows > 2 && cols >= 20) {
        if (g_at < g_top) g_top = g_at;
        if (g_at >= g_top + rows) g_top = g_at - rows + 1;
        for (int row = 0; row < rows; row++) {
            const int i = g_top + row;
            if (i >= g_count) { lcd_clear_row(row); continue; }
            lcd_put(0, row, i == g_at ? '>' : ' ');
            put(1, row, NAME + 1, k_settings[i].name);
            draw_value(&k_settings[i], NAME + 2, row, cols - NAME - 2, g_editing && i == g_at);
        }
        return;
    }
    if (rows == 1 && (g_editing || g_peek)) { draw_value(s, 0, 0, cols, g_editing); return; }
    char place[8] = "";
    if (cols >= 12) snprintf(place, sizeof place, "%d/%d", g_at + 1, g_count);
    const int width = cols - (int)strlen(place);
    put(0, 0, width, s->name);
    lcd_print(width, 0, place);
    if (rows > 1) draw_value(s, 0, 1, cols, g_editing);
}

/* ---- the keys ---- */

static void change(const Setting *s, int by) {
    switch (s->kind) {
    case LEVEL:
        *s->value += by * 5;
        if (*s->value < 0) *s->value = 0;
        if (*s->value > 100) *s->value = 100;
        break;
    case CHOICE: *s->value = (*s->value + by + s->size) % s->size; break;
    case SWITCH:
        *s->value = !*s->value;
        if (s->value == &g_light) lcd_light(g_light);
        break;
    default: break;
    }
}

static void edit(const Setting *s, const InputEvent *e) {
    const size_t length = strlen(s->text);
    if (e->key == INPUT_KEY_ENTER) g_editing = false;
    else if (e->key == INPUT_KEY_ESCAPE) { strcpy(s->text, g_before); g_editing = false; }
    else if (e->key == INPUT_KEY_BACKSPACE) { if (length) s->text[length - 1] = '\0'; }
    else if (e->text >= ' ' && e->text <= '~' && (int)length + 1 < s->size &&
             (!s->accept || strchr(s->accept, (int)e->text))) {
        s->text[length] = (char)e->text;
        s->text[length + 1] = '\0';
    }
}

/* False: that was Quit. */
static bool key(const InputEvent *e) {
    const Setting *s = &k_settings[g_at];
    if (g_editing) { edit(s, e); g_peek = PEEK; return true; }
    switch (e->key) {
    case INPUT_KEY_UP:    g_at = (g_at + g_count - 1) % g_count; g_peek = 0; break;
    case INPUT_KEY_DOWN:  g_at = (g_at + 1) % g_count; g_peek = 0; break;
    case INPUT_KEY_LEFT:  change(s, -1); g_peek = PEEK; break;
    case INPUT_KEY_RIGHT: change(s, 1); g_peek = PEEK; break;
    case INPUT_KEY_ENTER:
        if (e->kind == INPUT_REPEAT) break;                /* held: once is enough */
        if (s->kind == ACTION) return false;
        if (s->kind == TEXTS) { strcpy(g_before, s->text); g_editing = true; }
        else if (s->kind != LEVEL) change(s, 1);
        g_peek = PEEK;
        break;
    default: break;
    }
    return true;
}

int main(void) {
    int error = lcd_open();
    if (error < 0) {
        printf("No character LCD here (%d).\n", error);
        return 1;
    }
    if (input_open() < 0) { lcd_print(0, 0, "No keys"); return 1; }
    g_count = (int)(sizeof k_settings / sizeof k_settings[0]) - !(lcd_info.flags & TEXT_LCD_LIGHT);
    make_characters();
    const uint32_t start = _vm_sys0(SYS_TICKS_NOW);
    for (;;) {
        InputEvent e;
        while (input_poll(&e))
            if ((e.kind == INPUT_DOWN || e.kind == INPUT_REPEAT) && !key(&e)) return 0;
        g_seconds = (int)((_vm_sys0(SYS_TICKS_NOW) - start) / 1000u);
        draw();
        if (g_peek) g_peek--;
        _vm_sys1(SYS_SLEEP_TICKS, TURN_MS);
    }
}
