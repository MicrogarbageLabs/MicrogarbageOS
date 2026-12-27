/* 09_display/keys.c — a notepad: a small screen with a full-sized keyboard.
 *
 * Type; the arrows, Home and End move; Backspace and Delete rub out; Ctrl+L
 * clears; Escape ends. Says when the keyboard is unplugged. It draws only
 * when something has happened, and sleeps in between.
 *
 * Public domain (CC0). No warranty.
 */

#include "gfx.h"
#include "input.h"

#include <stdio.h>
#include <string.h>

#define CELL_W 6
#define CELL_H 9
#define MAX_TEXT 2000

static char g_text[MAX_TEXT + 1];
static int  g_length, g_at;
static int  g_cols, g_rows;
static int  g_keyboard;
static char g_last[24] = "type something";

static int hue(int c) { return gfx_screen.format == GFX_8BIT ? c : 1; }

static void insert(char c) {
    if (g_length == MAX_TEXT) return;
    memmove(g_text + g_at + 1, g_text + g_at, (size_t)(g_length - g_at));
    g_text[g_at++] = c;
    g_length++;
}

static void rub_out(int at) {
    if (at < 0 || at >= g_length) return;
    memmove(g_text + at, g_text + at + 1, (size_t)(g_length - at - 1));
    g_length--;
    g_at = at;
}

/* Where each character goes: calls once a character, and once for the end. */
static void lay_out(int *cursor_row, int *cursor_col, int first_row, int draw) {
    int row = 0, col = 0;
    char line[2] = { 0, 0 };
    for (int i = 0; i <= g_length; i++) {
        if (col == g_cols) { col = 0; row++; }
        if (i == g_at) { *cursor_row = row; *cursor_col = col; }
        if (i == g_length) break;
        if (g_text[i] == '\n') { row++; col = 0; continue; }
        line[0] = g_text[i];
        if (draw && row >= first_row && row < first_row + g_rows)
            gfx_text(2 + col * CELL_W, 1 + (row - first_row) * CELL_H, line, GFX_FONT_MONO, 1, hue(252), -1);
        col++;
    }
}

static void draw(void) {
    int row = 0, col = 0, bar = gfx_screen.height - 10;
    gfx_clear(0);
    lay_out(&row, &col, 0, 0);
    int first = row < g_rows ? 0 : row - g_rows + 1;     /* keep the cursor in view */
    lay_out(&row, &col, first, 1);
    if (g_keyboard) gfx_fill_rect(1 + col * CELL_W, 1 + (row - first) * CELL_H, 1, 8, hue(46));
    gfx_fill_rect(0, bar, gfx_screen.width, 10, hue(g_keyboard ? 25 : 124));
    gfx_text(3, bar + 1, g_keyboard ? g_last : "plug in a keyboard", GFX_FONT_PROP, 1,
             gfx_screen.format == GFX_8BIT ? 15 : 0, -1);
    gfx_present(GFX_PRESENT_REDRAW);
}

/* False: time to end. */
static int handle(const InputEvent *e) {
    if (e->kind == INPUT_KEYBOARD_IN || e->kind == INPUT_KEYBOARD_OUT) {
        g_keyboard = e->kind == INPUT_KEYBOARD_IN;
        return 1;
    }
    if (e->kind != INPUT_DOWN && e->kind != INPUT_REPEAT) return 1;

    snprintf(g_last, sizeof g_last, "key %02x%s%s%s%s", e->key, e->mods & INPUT_SHIFT ? " shift" : "",
             e->mods & INPUT_CTRL ? " ctrl" : "", e->mods & INPUT_ALT ? " alt" : "",
             e->mods & INPUT_CAPS ? " caps" : "");
    switch (e->key) {
    case INPUT_KEY_ESCAPE:    return 0;
    case INPUT_KEY_BACKSPACE: rub_out(g_at - 1); return 1;
    case INPUT_KEY_DELETE:    rub_out(g_at); return 1;
    case INPUT_KEY_LEFT:      if (g_at > 0) g_at--; return 1;
    case INPUT_KEY_RIGHT:     if (g_at < g_length) g_at++; return 1;
    case INPUT_KEY_UP:        g_at = g_at > g_cols ? g_at - g_cols : 0; return 1;
    case INPUT_KEY_DOWN:      g_at = g_at + g_cols < g_length ? g_at + g_cols : g_length; return 1;
    case INPUT_KEY_HOME:      g_at = 0; return 1;
    case INPUT_KEY_END:       g_at = g_length; return 1;
    default: break;
    }
    if (e->key == INPUT_KEY_A + ('l' - 'a') && (e->mods & INPUT_CTRL)) g_length = g_at = 0;
    if (e->text == '\t') insert(' ');
    else if (e->text == '\n' || (e->text >= ' ' && e->text < 127)) insert((char)e->text);
    return 1;
}

int main(void) {
    InputEvent e;
    int r = gfx_open();
    if (r < 0) { printf("no display (%d)\n", r); return 1; }
    r = input_open();
    if (r < 0) { printf("no input (%d)\n", r); return 1; }
    g_cols = (gfx_screen.width - 3) / CELL_W;
    g_rows = (gfx_screen.height - 11) / CELL_H;
    draw();
    while (input_wait(&e)) {
        int go_on = 1;
        do go_on = handle(&e); while (go_on && input_poll(&e));
        if (!go_on) break;
        draw();
    }
    gfx_clear(0);
    gfx_text(4, 4, "bye", GFX_FONT_PROP, 2, hue(46), -1);
    gfx_present(0);
    input_close();
    gfx_close();
    return 0;
}
