/* ============================================================
 *  text_lcd_info.h — what a character LCD can do
 *
 *  For a display that shows lines of characters and not pixels, such
 *  as a 16x2 with an HD44780. Every one shows plain ASCII; the rest it
 *  may or may not have, and says here. Host and guest both include
 *  this, so it needs nothing but <stdint.h>.
 *
 *  Characters: 32 to 126 are ASCII. TEXT_LCD_GLYPH(n) is the nth that
 *  programs draw themselves, on a display that has those. Any other
 *  is shown as '?'.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef TEXT_LCD_INFO_H
#define TEXT_LCD_INFO_H

#include <stdint.h>

/* The most of each there can be. */
#define TEXT_LCD_COLS    80
#define TEXT_LCD_CELLS   320          /* columns times rows */
#define TEXT_LCD_GLYPHS  16
#define TEXT_LCD_CELL_W  8
#define TEXT_LCD_CELL_H  16

#define TEXT_LCD_GLYPH(n) (0x80 + (n))

/* flags: what else it has. Without one, asking for it does nothing. */
#define TEXT_LCD_LINE    1u           /* a cursor that's a line under the character */
#define TEXT_LCD_BLOCK   2u           /* a cursor that blinks over all of it */
#define TEXT_LCD_LIGHT   4u           /* a light that can be turned off */

typedef struct {
    uint8_t cols, rows;
    uint8_t cell_w, cell_h;           /* a character in dots, 5x8 mostly; 0: not made of dots */
    uint8_t glyphs;                   /* how many characters programs can draw, and draw again
                                       * while they're shown. 0: what it has is all there is */
    uint8_t flags;
    uint8_t zero[2];
} TextLcdInfo;

typedef enum { TEXT_LCD_NO_CURSOR = 0, TEXT_LCD_CURSOR_LINE, TEXT_LCD_CURSOR_BLOCK } TextLcdCursor;

#endif /* TEXT_LCD_INFO_H */
