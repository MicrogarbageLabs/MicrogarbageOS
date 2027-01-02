/* ============================================================
 *  text_lcd.c — a character LCD, and the hardware behind it
 *  See gfx/text_lcd.h. Public domain (CC0). No warranty.
 * ============================================================ */

#include "gfx/text_lcd.h"

#include <string.h>

/* Changes this close together go out as one: moving to a place costs a
 * display about as much as a character does. */
#define NEAR 2u

static bool sensible(const TextLcdInfo *i, const TextLcdBackend *b) {
    return i->cols && i->rows && i->cols <= TEXT_LCD_COLS && i->cols * i->rows <= TEXT_LCD_CELLS &&
           i->cell_w <= TEXT_LCD_CELL_W && i->cell_h <= TEXT_LCD_CELL_H && !i->cell_w == !i->cell_h &&
           i->glyphs <= TEXT_LCD_GLYPHS && b->text && (!i->glyphs || (b->glyph && i->cell_w)) &&
           (!i->flags || b->control);
}

bool text_lcd_init(TextLcd *l, const TextLcdInfo *info, const TextLcdBackend *backend, void *ctx) {
    memset(l, 0, sizeof *l);
    if (!sensible(info, backend)) return false;
    l->info = *info;
    l->backend = backend;
    l->ctx = ctx;
    text_lcd_reset(l);
    return true;
}

void text_lcd_reset(TextLcd *l) {
    memset(l->want, ' ', sizeof l->want);
    memset(l->glyphs, 0, sizeof l->glyphs);
    l->new_glyphs = (1u << l->info.glyphs) - 1u;
    l->col = l->row = 0;
    l->cursor = TEXT_LCD_NO_CURSOR;
    l->light = l->new_control = true;
}

unsigned text_lcd_write(TextLcd *l, unsigned col, unsigned row, const void *text, unsigned n) {
    const uint8_t *from = text;
    if (row >= l->info.rows || col >= l->info.cols) return 0;
    if (n > l->info.cols - col) n = l->info.cols - col;
    uint8_t *to = l->want + row * l->info.cols + col;
    for (unsigned i = 0; i < n; i++) {
        uint8_t c = from[i];
        to[i] = (c >= ' ' && c < 127) || (c >= TEXT_LCD_GLYPH(0) && c < TEXT_LCD_GLYPH(l->info.glyphs)) ? c : '?';
    }
    return n;
}

bool text_lcd_glyph(TextLcd *l, unsigned n, const uint8_t *rows) {
    uint8_t now[TEXT_LCD_CELL_H] = { 0 };
    if (n >= l->info.glyphs) return false;
    for (unsigned r = 0; r < l->info.cell_h; r++) now[r] = rows[r] & (uint8_t)((1u << l->info.cell_w) - 1u);
    if (memcmp(now, l->glyphs[n], sizeof now) == 0) return true;
    memcpy(l->glyphs[n], now, sizeof now);
    l->new_glyphs |= 1u << n;
    return true;
}

void text_lcd_cursor(TextLcd *l, unsigned col, unsigned row, TextLcdCursor cursor) {
    const uint8_t has = l->info.flags;
    if (col >= l->info.cols || row >= l->info.rows || !(has & (TEXT_LCD_LINE | TEXT_LCD_BLOCK))) cursor = TEXT_LCD_NO_CURSOR;
    if (cursor == TEXT_LCD_CURSOR_LINE && !(has & TEXT_LCD_LINE)) cursor = TEXT_LCD_CURSOR_BLOCK;
    if (cursor == TEXT_LCD_CURSOR_BLOCK && !(has & TEXT_LCD_BLOCK)) cursor = TEXT_LCD_CURSOR_LINE;
    if (cursor == TEXT_LCD_NO_CURSOR) col = row = 0;
    if (l->cursor == cursor && l->col == col && l->row == row) return;
    l->cursor = (uint8_t)cursor;
    l->col = (uint8_t)col;
    l->row = (uint8_t)row;
    l->new_control = true;
}

void text_lcd_light(TextLcd *l, bool on) {
    if (!(l->info.flags & TEXT_LCD_LIGHT) || l->light == on) return;
    l->light = on;
    l->new_control = true;
}

static bool poll_row(TextLcd *l, unsigned row) {
    const unsigned cols = l->info.cols;
    const uint8_t *want = l->want + row * cols;
    uint8_t       *shown = l->shown + row * cols;
    for (unsigned at = 0; at < cols;) {
        if (want[at] == shown[at]) { at++; continue; }
        unsigned end = at + 1;
        for (unsigned i = end; i < cols && i <= end + NEAR; i++)
            if (want[i] != shown[i]) end = i + 1;
        unsigned took = l->backend->text(l->ctx, at, row, want + at, end - at);
        if (!took) return true;
        if (took > end - at) took = end - at;
        memcpy(shown + at, want + at, took);
        l->to_show = true;
        at += took;
    }
    return false;
}

bool text_lcd_poll(TextLcd *l) {
    /* The characters first: text that uses a new one never shows the old. */
    for (unsigned n = 0; l->new_glyphs; n++) {
        if (!(l->new_glyphs & 1u << n)) continue;
        if (!l->backend->glyph(l->ctx, n, l->glyphs[n])) return true;
        l->new_glyphs &= ~(1u << n);
        l->to_show = true;
    }
    for (unsigned row = 0; row < l->info.rows; row++)
        if (poll_row(l, row)) return true;
    if (l->new_control && l->backend->control) {
        if (!l->backend->control(l->ctx, l->col, l->row, (TextLcdCursor)l->cursor, l->light)) return true;
        l->to_show = true;
    }
    l->new_control = false;
    if (l->to_show && l->backend->show && !l->backend->show(l->ctx)) return true;
    l->to_show = false;
    return false;
}

/* ---- programs made for one ---- */

bool text_lcd_program(char *out, unsigned size, const char *name) {
    static const char k_lcd[] = "-lcd", k_elf[] = ".elf";
    size_t n = strlen(name);
    if (n >= 4 && !memcmp(name + n - 4, k_elf, 4)) n -= 4;
    if (!n || name[n - 1] == '/' || (n >= 4 && !memcmp(name + n - 4, k_lcd, 4)) ||
        n + sizeof "-lcd.elf" > size) return false;
    memcpy(out, name, n);
    memcpy(out + n, "-lcd.elf", sizeof "-lcd.elf");
    return true;
}

/* ---- drawn on a display with pixels ---- */

enum { MARGIN = 3 };                       /* dots */

static int cell_w(const TextLcdInfo *i) { return i->cell_w ? i->cell_w : 5; }
static int cell_h(const TextLcdInfo *i) { return i->cell_h ? i->cell_h : 8; }

void text_lcd_view_size(const TextLcdInfo *i, int dot, int *width, int *height) {
    *width = (i->cols * (cell_w(i) + 1) - 1 + 2 * MARGIN) * dot;
    *height = (i->rows * (cell_h(i) + 1) - 1 + 2 * MARGIN) * dot;
}

/* Grey: paper, and dots that are off just to be seen, as on a real one. */
static void colours(TextLcdView *v) {
    const DisplayInfo *d = &v->display->info;
    if (d->format == GFX_1BIT) { v->paper = v->off = 0; v->ink = 1; }
    else if (d->grey)          { v->paper = v->light ? 255 : 130; v->off = v->light ? 238 : 121; v->ink = 0; }
    else                       { v->paper = 16; v->off = v->light ? 234 : 233; v->ink = v->light ? 231 : 242; }
}

bool text_lcd_view_init(TextLcdView *v, const TextLcdInfo *info, Display *display, int dot) {
    int w, h;
    memset(v, 0, sizeof *v);
    if (dot < 1) dot = 1;
    text_lcd_view_size(info, dot, &w, &h);
    if (w > display->info.width || h > display->info.height) return false;
    v->display = display;
    v->info = *info;
    v->dot = dot;
    v->x = (display->info.width - w) / 2 + MARGIN * dot;
    v->y = (display->info.height - h) / 2 + MARGIN * dot;
    memset(v->text, ' ', sizeof v->text);
    v->light = v->blank = true;
    colours(v);
    return true;
}

/* A row of the character at a place, the leftmost dot in bit w - 1. */
static unsigned dots(const TextLcdView *v, unsigned at, int r, int w, int h) {
    const uint8_t c = v->text[at];
    unsigned bits = 0;
    int      width;
    if (c >= TEXT_LCD_GLYPH(0)) bits = v->glyphs[c - TEXT_LCD_GLYPH(0)][r];
    else if (r < GFX_FONT_HEIGHT) {
        bits = gfx_font_glyph(GFX_FONT_MONO, c, &width)[r];      /* high bit first */
        bits = w < 8 ? bits >> (8 - w) : bits;
    }
    if (v->cursor && at == (unsigned)v->row * v->info.cols + v->col && (v->cursor == TEXT_LCD_CURSOR_BLOCK || r == h - 1))
        bits = (1u << w) - 1u;
    return bits;
}

static void draw_cell(const TextLcdView *v, GfxSurface *s, unsigned at) {
    const int w = cell_w(&v->info), h = cell_h(&v->info), k = v->dot, size = k > 1 ? k - 1 : 1;
    const int x = v->x + (int)(at % v->info.cols) * (w + 1) * k, y = v->y + (int)(at / v->info.cols) * (h + 1) * k;
    for (int r = 0; r < h; r++) {
        unsigned bits = dots(v, at, r, w, h);
        for (int c = 0; c < w; c++)
            gfx_fill(s, x + c * k, y + r * k, size, size, bits >> (w - 1 - c) & 1u ? v->ink : v->off);
    }
}

/* The surface to draw on, or NULL: busy. The first time, or in another light,
 * all of it is drawn. */
static GfxSurface *surface(TextLcdView *v) {
    GfxSurface *s = display_draw(v->display);
    if (!s || !v->blank) return s;
    gfx_fill(s, 0, 0, v->display->info.width, v->display->info.height, v->paper);
    for (unsigned at = 0; at < (unsigned)v->info.cols * v->info.rows; at++) draw_cell(v, s, at);
    v->blank = false;
    return s;
}

static unsigned view_text(void *ctx, unsigned col, unsigned row, const uint8_t *text, unsigned n) {
    TextLcdView *v = ctx;
    GfxSurface  *s = surface(v);
    if (!s) return 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned at = row * v->info.cols + col + i;
        v->text[at] = text[i];
        draw_cell(v, s, at);
    }
    return n;
}

static bool view_glyph(void *ctx, unsigned n, const uint8_t *rows) {
    TextLcdView *v = ctx;
    GfxSurface  *s = surface(v);
    if (!s) return false;
    memcpy(v->glyphs[n], rows, v->info.cell_h);
    for (unsigned at = 0; at < (unsigned)v->info.cols * v->info.rows; at++)
        if (v->text[at] == TEXT_LCD_GLYPH(n)) draw_cell(v, s, at);
    return true;
}

static bool view_control(void *ctx, unsigned col, unsigned row, TextLcdCursor cursor, bool light) {
    TextLcdView   *v = ctx;
    const unsigned was = (unsigned)v->row * v->info.cols + v->col;
    GfxSurface    *s = surface(v);
    if (!s) return false;
    v->col = (uint8_t)col;
    v->row = (uint8_t)row;
    v->cursor = (uint8_t)cursor;
    draw_cell(v, s, was);
    draw_cell(v, s, row * v->info.cols + col);
    if (light != v->light) {
        v->light = light;
        v->blank = true;
        colours(v);
        (void)surface(v);
    }
    return true;
}

static bool view_show(void *ctx) { return display_present(((TextLcdView *)ctx)->display, 0) != DISPLAY_BUSY; }

const TextLcdBackend text_lcd_view = { view_text, view_glyph, view_control, view_show };
