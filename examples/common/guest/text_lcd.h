/* ============================================================
 *  text_lcd.h — a character LCD (16x2, 20x4...) from a guest
 *
 *  printf is enough to show lines on one: it's the console when the
 *  host has no other screen. This is for putting text in its place.
 *
 *      if (lcd_open() < 0) return 1;           // none, or taken
 *      lcd_print(0, 0, "Temperature");
 *      lcd_printf(0, 1, "%3d C", t);
 *
 *  lcd_info says what it is, so a program fits itself to it. Count on
 *  text and nothing else: some have no characters of their own to draw
 *  (lcd_info.glyphs is 0), no cursor and no light.
 *
 *      static const uint8_t bell[] = { 4, 14, 14, 14, 31, 0, 4, 0 };
 *      int c = lcd_glyph(0, bell, '!');        // the bell, or else '!'
 *      lcd_put(15, 0, c);
 *
 *  Writing the same text again costs next to nothing. A loop should
 *  sleep on its own: none of these waits for the display.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef MICROGARBAGE_GUEST_TEXT_LCD_H
#define MICROGARBAGE_GUEST_TEXT_LCD_H

#include "gfx/text_lcd_info.h"

#include <stdint.h>

extern TextLcdInfo lcd_info;           /* once lcd_open or lcd_find has returned 0 */

int  lcd_find(void);                   /* what there is, without taking it: 0, or -errno */
int  lcd_open(void);                   /* 0, or -errno: blank, lit, no cursor */
void lcd_close(void);                  /* the last text stays up */

/* From (col, row) on, both from 0; what doesn't fit in the row is left out.
 * Returns the column after it. */
int  lcd_print(int col, int row, const char *text);
int  lcd_printf(int col, int row, const char *format, ...) __attribute__((format(printf, 3, 4)));
void lcd_put(int col, int row, int c);
void lcd_clear(void);
void lcd_clear_row(int row);

/* Draws the nth character of your own: lcd_info.cell_h rows, in each the
 * leftmost dot in bit cell_w - 1. Returns what to lcd_put for it:
 * TEXT_LCD_GLYPH(n), or `instead` if this display hasn't got an nth, or its
 * characters aren't of 5x8 dots, which these tables are for. */
int  lcd_glyph(int n, const uint8_t rows[8], int instead);

void lcd_cursor(int col, int row, TextLcdCursor cursor);
void lcd_light(int on);

#endif /* MICROGARBAGE_GUEST_TEXT_LCD_H */
