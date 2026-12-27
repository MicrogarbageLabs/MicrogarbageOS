/* ============================================================
 *  term.h — a terminal on a small screen
 *
 *  Text and the usual escape sequences go in; a grid of characters
 *  comes out, drawn with gfx.h. Keys go in (input_events.h); the
 *  bytes a terminal would send for them come out.
 *
 *  It understands what xterm's programs commonly send: moving the
 *  cursor, erasing, scrolling, inserting and deleting, colours (16,
 *  256, and 24-bit made into the nearest of the 256), the alternate
 *  screen, and UTF-8 for box drawing, blocks and a few signs. What
 *  it doesn't know it skips. Lines that scroll off the top are kept,
 *  as many as there's room for: Shift+Page Up looks back.
 *
 *  Plain C: no OS calls and no allocation. vm/vm_host_term.h makes
 *  it the guests' console.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef TERM_H
#define TERM_H

#include "gfx/gfx.h"
#include "input/input_events.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A character on the screen, in pixels. */
#define TERM_CELL_W  6
#define TERM_CELL_H  8

typedef struct {
    uint8_t ch;              /* ASCII, or 0x80 + one of term.c's own signs */
    uint8_t fg, bg;          /* of the 256 colours */
    uint8_t attrs;           /* TERM_BOLD... */
} TermCell;

#define TERM_BOLD        0x01u   /* bright, where there's colour */
#define TERM_DIM         0x02u
#define TERM_UNDERLINE   0x04u
#define TERM_REVERSE     0x08u
#define TERM_DEFAULT_FG  0x10u   /* no colour was asked for */
#define TERM_DEFAULT_BG  0x20u
#define TERM_CURSOR      0x40u   /* only in what's drawn */

/* Cells to give term_init: the screen and `history` lines above it, the
 * alternate screen, and what was last drawn. 4 bytes each: 53x30 with 100
 * lines of history is 40 KB, 21x8 with none is 2 KB. */
#define TERM_CELLS(cols, rows, history) \
    ((size_t)(cols) * ((size_t)(rows) * 3u + (size_t)(history)))

#ifndef TERM_INPUT
#define TERM_INPUT  256      /* bytes typed and not yet read */
#endif
#define TERM_PARAMS 16

typedef struct { int16_t row, col; TermCell pen; bool wrap; } TermCursor;

typedef struct {
    int16_t    cols, rows, history;
    TermCell  *main;         /* rows + history lines, a ring */
    TermCell  *alt;          /* rows lines */
    TermCell  *shown;        /* rows lines: what's on the surface */
    int        first;        /* the ring's line at the top of the screen */
    int        kept;         /* lines above it that hold something */
    int        view;         /* lines looked back; 0 is the present */
    int16_t    top, bottom;  /* the scrolling region, bottom not included */

    TermCursor at, saved, saved_main;
    bool       on_alt, cursor_hidden, no_wrap, app_keys;
    bool       hold;         /* a program is in the middle of a frame (mode 2026) */
    bool       changed;      /* perhaps something to draw */
    bool       whole;        /* what's on the surface isn't known */

    uint8_t    state;        /* the escape sequence so far */
    uint8_t    private_mark, intermediate, param_count;
    uint16_t   param[TERM_PARAMS];
    uint32_t   unicode;
    uint8_t    more;         /* UTF-8 bytes still to come */

    uint8_t    in[TERM_INPUT];
    unsigned   in_head, in_count;
} Term;

/* False when `count` cells aren't enough (TERM_CELLS) or the size makes no
 * sense. */
bool term_init(Term *t, int cols, int rows, int history, TermCell *cells, size_t count);

/* What a program prints. A line feed starts a new line (as a tty does it). */
void term_write(Term *t, const void *text, size_t bytes);

/* An event from input.h. False: it types nothing, or there was no room. */
bool term_key(Term *t, const InputEvent *e);

/* The bytes typed, and answers to the program's questions. */
unsigned term_read(Term *t, void *out, unsigned max);

/* Look back (more than 0) or forward this many lines. */
void term_look(Term *t, int lines);

/* Draw what has changed, with the grid's top left at (x, y). False when
 * nothing needed drawing. The surface must be as the last call left it, or
 * else say term_redraw first. */
bool term_draw(Term *t, GfxSurface *s, int x, int y, int scale);
void term_redraw(Term *t);

/* The character at a place on the screen, as drawn; for tests. */
TermCell term_cell(const Term *t, int row, int col);

#endif /* TERM_H */
