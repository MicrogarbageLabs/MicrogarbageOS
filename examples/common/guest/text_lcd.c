/* ============================================================
 *  text_lcd.c — a character LCD from a guest. See text_lcd.h.
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#include "text_lcd.h"
#include "vm_runtime.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

TextLcdInfo lcd_info;

int lcd_find(void) { return (int)_vm_sys1(SYS_LCD_INFO, (uint32_t)(uintptr_t)&lcd_info); }

int lcd_open(void) {
    int r = lcd_find();
    return r < 0 ? r : (int)_vm_sys0(SYS_LCD_OPEN);
}

void lcd_close(void) { _vm_sys0(SYS_LCD_CLOSE); }

static int put(int col, int row, const char *text, int n) {
    if (col < 0) { text -= col; n += col; col = 0; }       /* the part that's on it */
    if (n > 0 && row >= 0)
        _vm_sys4(SYS_LCD_WRITE, (uint32_t)col, (uint32_t)row, (uint32_t)(uintptr_t)text, (uint32_t)n);
    return col + (n > 0 ? n : 0);
}

int lcd_print(int col, int row, const char *text) { return put(col, row, text, (int)strlen(text)); }

int lcd_printf(int col, int row, const char *format, ...) {
    char    line[TEXT_LCD_COLS + 1];
    va_list ap;
    va_start(ap, format);
    vsnprintf(line, sizeof line, format, ap);
    va_end(ap);
    return lcd_print(col, row, line);
}

void lcd_put(int col, int row, int c) {
    char one = (char)c;
    put(col, row, &one, 1);
}

void lcd_clear_row(int row) {
    char blank[TEXT_LCD_COLS];
    memset(blank, ' ', sizeof blank);
    put(0, row, blank, lcd_info.cols);
}

void lcd_clear(void) { for (int row = 0; row < lcd_info.rows; row++) lcd_clear_row(row); }

int lcd_glyph(int n, const uint8_t rows[8], int instead) {
    if (n < 0 || n >= lcd_info.glyphs || lcd_info.cell_w != 5 || lcd_info.cell_h < 8) return instead;
    uint8_t all[TEXT_LCD_CELL_H] = { 0 };
    memcpy(all, rows, 8);
    return _vm_sys2(SYS_LCD_GLYPH, (uint32_t)n, (uint32_t)(uintptr_t)all) == 0 ? TEXT_LCD_GLYPH(n) : instead;
}

void lcd_cursor(int col, int row, TextLcdCursor cursor) {
    _vm_sys3(SYS_LCD_CURSOR, (uint32_t)col, (uint32_t)row, (uint32_t)cursor);
}

void lcd_light(int on) { _vm_sys1(SYS_LCD_LIGHT, (uint32_t)on); }
