/* 09_display/lcd.c — a level meter for a character LCD, whatever it can do.
 *
 * It asks the display for its size and what it has, and fits itself to that:
 * from 8x1 to 40x4. With characters of its own to draw, the bar goes up a dot at
 * a time and a heart beats, by drawing that one again; without, the bar is
 * '#'s and the heart a '*'.
 *
 * Left and right change the level; L turns the light off and on; C changes the
 * cursor; Escape ends. With no keyboard it goes up and down on its own.
 *
 * Public domain (CC0). No warranty.
 */

#include "input.h"
#include "text_lcd.h"
#include "vm_runtime.h"

#include <stdbool.h>
#include <stdio.h>

enum { HEART = 5, STEPS = 5 };

static const uint8_t k_heart[2][8] = {
    { 0, 10, 31, 31, 14, 4, 0, 0 },
    { 0, 0, 10, 14, 4, 0, 0, 0 },
};
static int g_bar[STEPS + 1];           /* what to put for 0 to 5 columns of dots */

static void make_characters(void) {
    g_bar[0] = ' ';
    for (int i = 1; i <= STEPS; i++) {
        uint8_t rows[8];
        for (int r = 0; r < 8; r++) rows[r] = (uint8_t)(0x1F << (STEPS - i));
        g_bar[i] = lcd_glyph(i - 1, rows, i >= 3 ? '#' : ' ');
    }
}

/* level is 0 to 100. */
static void draw_bar(int col, int row, int width, int level) {
    int dots = (level * width * STEPS + 50) / 100;
    for (int i = 0; i < width; i++, dots -= STEPS)
        lcd_put(col + i, row, g_bar[dots < 0 ? 0 : dots > STEPS ? STEPS : dots]);
}

int main(void) {
    int error = lcd_open();
    if (error < 0) {
        printf("No character LCD here (%d).\n", error);
        return 1;
    }
    const int  cols = lcd_info.cols, rows = lcd_info.rows, last = rows > 1 ? 1 : 0;
    const bool keys = input_open() == 0;
    int        level = 40, step = 1, light = 1, cursor = TEXT_LCD_NO_CURSOR;
    uint32_t   touched = 0;            /* the turn after a key, 0 for none yet */
    make_characters();

    if (rows > 2) lcd_printf(0, 2, "%dx%d, %d own chars", cols, rows, lcd_info.glyphs);
    if (rows > 3) lcd_print(0, 3, "<> level  L light");
    for (uint32_t turn = 1;; turn++) {
        InputEvent e;
        while (keys && input_poll(&e)) {
            if (e.kind != INPUT_DOWN && e.kind != INPUT_REPEAT) continue;
            touched = turn;
            if (e.key == INPUT_KEY_ESCAPE) { lcd_clear(); lcd_print(0, 0, "Bye"); lcd_light(1); return 0; }
            if (e.key == INPUT_KEY_RIGHT && level < 100) level++;
            if (e.key == INPUT_KEY_LEFT && level > 0) level--;
            if (e.text == 'l' || e.text == 'L') lcd_light(light = !light);
            if (e.text == 'c' || e.text == 'C') cursor = (cursor + 1) % 3;
        }
        if (!touched && turn % 4 == 0) {
            level += step;
            if (level == 0 || level == 100) step = -step;
        }
        if (last) {
            int heart = lcd_glyph(HEART, k_heart[turn / 20 % 2], turn / 20 % 2 ? '*' : ' ');
            lcd_print(0, 0, "Level");
            lcd_put(cols - 1, 0, heart);
        }
        const int value = cols >= 8 ? 4 : 0;       /* the number's place, after the bar */
        draw_bar(0, last, cols - value, level);
        if (value) lcd_printf(cols - value, last, "%4d", level);
        lcd_cursor(cols - 1, last, (TextLcdCursor)cursor);
        _vm_sys1(SYS_SLEEP_TICKS, 25);
    }
}
