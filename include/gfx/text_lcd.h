/* ============================================================
 *  text_lcd.h — a character LCD, and the hardware behind it
 *
 *  A TextLcd keeps what should be on the display and what is. Writing
 *  to it only changes the first; text_lcd_poll hands the difference
 *  to the backend, as much as it takes. So a program may write the
 *  same lines again and again, and a slow bus gets only what changed.
 *
 *  A backend for a new display is a TextLcdInfo and one function,
 *  text(). The others are for what it has besides. None of them
 *  waits: each says it took nothing, and is asked again.
 *
 *    static const TextLcdInfo k_info = { .cols = 16, .rows = 2, .cell_w = 5, .cell_h = 8 };
 *    static const TextLcdBackend k_lcd = { .text = put };
 *    text_lcd_init(&lcd, &k_info, &k_lcd, ctx);
 *    ...
 *    every few ms:  text_lcd_poll(&lcd);
 *
 *  Plain C: no OS calls and no allocation. All from one thread, or
 *  under one lock. Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef GFX_TEXT_LCD_H
#define GFX_TEXT_LCD_H

#include "gfx/display.h"
#include "gfx/text_lcd_info.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    /* Show these characters from (col, row) on: all in that row, and only
     * ASCII or TEXT_LCD_GLYPH(n). Returns how many it took, from the first
     * on; 0: busy. */
    unsigned (*text)(void *ctx, unsigned col, unsigned row, const uint8_t *text, unsigned n);

    /* The nth of the program's own characters: cell_h rows, in each the
     * leftmost dot in bit cell_w - 1, as an HD44780 has them. It changes where
     * it's shown too. NULL if info.glyphs is 0. False: busy. */
    bool (*glyph)(void *ctx, unsigned n, const uint8_t *rows);

    /* The cursor and the light. NULL if it has neither. False: busy. */
    bool (*control)(void *ctx, unsigned col, unsigned row, TextLcdCursor cursor, bool light);

    /* All that changed has been handed over. NULL if there's nothing to do
     * about that. False: busy. */
    bool (*show)(void *ctx);
} TextLcdBackend;

typedef struct {
    TextLcdInfo           info;
    const TextLcdBackend *backend;
    void                 *ctx;
    uint8_t  want[TEXT_LCD_CELLS];
    uint8_t  shown[TEXT_LCD_CELLS];        /* 0: not known */
    uint8_t  glyphs[TEXT_LCD_GLYPHS][TEXT_LCD_CELL_H];
    uint32_t new_glyphs;                   /* a bit each: still to be handed over */
    uint8_t  col, row, cursor;
    bool     light, new_control, to_show;
} TextLcd;

/* Blank, lit, no cursor. False if the info makes no sense, or the backend
 * lacks a function for what it promises. */
bool text_lcd_init(TextLcd *l, const TextLcdInfo *info, const TextLcdBackend *backend, void *ctx);
/* The same again, for a new owner. */
void text_lcd_reset(TextLcd *l);

/* What's beyond the row's end isn't shown. Returns how many characters are. */
unsigned text_lcd_write(TextLcd *l, unsigned col, unsigned row, const void *text, unsigned n);
/* cell_h rows, as the backend has them. False: it has no such character. */
bool text_lcd_glyph(TextLcd *l, unsigned n, const uint8_t *rows);
/* A kind of cursor that it hasn't got becomes the other, or none. */
void text_lcd_cursor(TextLcd *l, unsigned col, unsigned row, TextLcdCursor cursor);
void text_lcd_light(TextLcd *l, bool on);

/* Hands over what changed. True while there's more: the backend was busy. */
bool text_lcd_poll(TextLcd *l);

/* ---- programs made for one ---- */

/* The file of a program's version for character LCDs: NAME-lcd.elf for NAME or
 * NAME.elf, in the same folder. A host with such a display looks for that one
 * first, and runs the other if there's none. False: it's that version already,
 * there is no name, or `out` is too small. */
bool text_lcd_program(char *out, unsigned size, const char *name);

/* ---- a backend that draws one on a display with pixels ---- */

/* As a real one looks, each dot `dot` pixels wide with a gap after it (none at
 * 1), for a window on a PC or a program that wants lines of text. The display
 * is its own. */
typedef struct {
    Display    *display;
    TextLcdInfo info;
    int         x, y, dot;
    uint8_t     paper, off, ink;           /* colours: bare, a dot that's off, one that's on */
    uint8_t     text[TEXT_LCD_CELLS];
    uint8_t     glyphs[TEXT_LCD_GLYPHS][TEXT_LCD_CELL_H];
    uint8_t     col, row, cursor;
    bool        light, blank;
} TextLcdView;

/* The pixels it takes, with a margin. */
void text_lcd_view_size(const TextLcdInfo *info, int dot, int *width, int *height);
/* In the middle of the display. False if it doesn't fit. */
bool text_lcd_view_init(TextLcdView *v, const TextLcdInfo *info, Display *display, int dot);
extern const TextLcdBackend text_lcd_view;      /* ctx: a TextLcdView */

#endif /* GFX_TEXT_LCD_H */
