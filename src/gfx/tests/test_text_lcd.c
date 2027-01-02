/* ============================================================
 *  test_text_lcd.c — a character LCD, its backends, and the link
 *
 *  The pretend hardware here keeps what it was told, and may be busy
 *  at any moment or take only part of a text. After random writing it
 *  must show what was written. Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "text_lcd"
#include "hxtests.h"

#include "gfx/display_link.h"
#include "gfx/text_lcd.h"

#include <stdint.h>
#include <string.h>

static uint32_t g_rng = 11;
static uint32_t rnd(uint32_t n) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng % n;
}

/* ---- pretend hardware ---- */

typedef struct {
    TextLcdInfo info;
    uint8_t  text[TEXT_LCD_CELLS], glyphs[TEXT_LCD_GLYPHS][TEXT_LCD_CELL_H];
    unsigned col, row, cursor, calls, chars, shows;
    bool     light, busy;              /* busy: now and then */
} Hard;

static unsigned hard_text(void *ctx, unsigned col, unsigned row, const uint8_t *text, unsigned n) {
    Hard *h = ctx;
    HXREQUIRE(n && row < h->info.rows && col + n <= h->info.cols);
    if (h->busy && rnd(3) == 0) return 0;
    if (h->busy) n = 1 + rnd(n);
    memcpy(h->text + row * h->info.cols + col, text, n);
    h->calls++;
    h->chars += n;
    return n;
}
static bool hard_glyph(void *ctx, unsigned n, const uint8_t *rows) {
    Hard *h = ctx;
    HXREQUIRE(n < h->info.glyphs);
    if (h->busy && rnd(2)) return false;
    memcpy(h->glyphs[n], rows, h->info.cell_h);
    return true;
}
static bool hard_control(void *ctx, unsigned col, unsigned row, TextLcdCursor cursor, bool light) {
    Hard *h = ctx;
    if (h->busy && rnd(2)) return false;
    h->col = col; h->row = row; h->cursor = cursor; h->light = light;
    return true;
}
static bool hard_show(void *ctx) { ((Hard *)ctx)->shows++; return true; }
static const TextLcdBackend k_hard = { hard_text, hard_glyph, hard_control, hard_show };
static const TextLcdBackend k_plain = { .text = hard_text };

#define ALL (TEXT_LCD_LINE | TEXT_LCD_BLOCK | TEXT_LCD_LIGHT)
static TextLcdInfo info_of(unsigned cols, unsigned rows, unsigned glyphs, unsigned flags) {
    return (TextLcdInfo){ .cols = (uint8_t)cols, .rows = (uint8_t)rows, .cell_w = 5, .cell_h = 8,
                          .glyphs = (uint8_t)glyphs, .flags = (uint8_t)flags };
}

static TextLcd g_lcd;
static Hard    g_hard;
static void start(TextLcdInfo info, const TextLcdBackend *backend) {
    memset(&g_hard, 0, sizeof g_hard);
    g_hard.info = info;
    HXREQUIRE(text_lcd_init(&g_lcd, &info, backend, &g_hard));
}

HXTEST(text_is_all_it_takes) {
    start(info_of(16, 2, 0, 0), &k_plain);
    HXCHECK_EQ_INT(5, text_lcd_write(&g_lcd, 0, 1, "hello", 5));
    HXCHECK(!text_lcd_poll(&g_lcd));
    HXCHECK_EQ_MEM("                hello           ", g_hard.text, 32);
    /* What it hasn't got does no harm. */
    HXCHECK(!text_lcd_glyph(&g_lcd, 0, (const uint8_t[8]){ 1 }));
    text_lcd_cursor(&g_lcd, 1, 1, TEXT_LCD_CURSOR_BLOCK);
    text_lcd_light(&g_lcd, false);
    HXCHECK_EQ_INT(TEXT_LCD_NO_CURSOR, g_lcd.cursor);
    HXCHECK(g_lcd.light);
    HXCHECK(!text_lcd_poll(&g_lcd));
}

HXTEST(only_what_changed_is_sent) {
    start(info_of(20, 4, 8, ALL), &k_hard);
    (void)text_lcd_poll(&g_lcd);
    unsigned calls = g_hard.calls, chars = g_hard.chars, shows = g_hard.shows;
    text_lcd_write(&g_lcd, 3, 2, "count 41", 8);
    (void)text_lcd_poll(&g_lcd);
    HXCHECK_EQ_INT((int)calls + 1, (int)g_hard.calls);
    HXCHECK_EQ_INT((int)chars + 8, (int)g_hard.chars);
    HXCHECK_EQ_INT((int)shows + 1, (int)g_hard.shows);
    text_lcd_write(&g_lcd, 3, 2, "count 42", 8);
    (void)text_lcd_poll(&g_lcd);
    HXCHECK_EQ_INT((int)chars + 9, (int)g_hard.chars);
    text_lcd_write(&g_lcd, 3, 2, "count 42", 8);
    (void)text_lcd_poll(&g_lcd);
    HXCHECK_EQ_INT((int)chars + 9, (int)g_hard.chars);
    HXCHECK_EQ_INT((int)shows + 2, (int)g_hard.shows);
}

HXTEST(what_doesnt_fit_or_isnt_there) {
    start(info_of(8, 1, 2, ALL), &k_hard);
    HXCHECK_EQ_INT(2, text_lcd_write(&g_lcd, 6, 0, "abcd", 4));
    HXCHECK_EQ_INT(0, text_lcd_write(&g_lcd, 8, 0, "x", 1));
    HXCHECK_EQ_INT(0, text_lcd_write(&g_lcd, 0, 1, "x", 1));
    HXCHECK_EQ_INT(5, text_lcd_write(&g_lcd, 0, 0, "\x81\x82\n\xFF~", 5));
    (void)text_lcd_poll(&g_lcd);
    HXCHECK_EQ_MEM("\x81???~ ab", g_hard.text, 8);
}

HXTEST(a_cursor_it_hasnt_got_becomes_the_other) {
    start(info_of(16, 2, 0, TEXT_LCD_BLOCK), &k_hard);
    text_lcd_cursor(&g_lcd, 4, 1, TEXT_LCD_CURSOR_LINE);
    (void)text_lcd_poll(&g_lcd);
    HXCHECK_EQ_INT(TEXT_LCD_CURSOR_BLOCK, (int)g_hard.cursor);
    HXCHECK_EQ_INT(4, (int)g_hard.col);
    text_lcd_cursor(&g_lcd, 16, 1, TEXT_LCD_CURSOR_BLOCK);
    (void)text_lcd_poll(&g_lcd);
    HXCHECK_EQ_INT(TEXT_LCD_NO_CURSOR, (int)g_hard.cursor);
}

HXTEST(infos_that_make_no_sense) {
    TextLcdInfo i = info_of(81, 1, 0, 0);
    HXCHECK(!text_lcd_init(&g_lcd, &i, &k_hard, &g_hard));
    i = info_of(80, 5, 0, 0);   HXCHECK(!text_lcd_init(&g_lcd, &i, &k_hard, &g_hard));
    i = info_of(0, 2, 0, 0);    HXCHECK(!text_lcd_init(&g_lcd, &i, &k_hard, &g_hard));
    i = info_of(16, 2, 17, 0);  HXCHECK(!text_lcd_init(&g_lcd, &i, &k_hard, &g_hard));
    i = info_of(16, 2, 8, 0);   HXCHECK(!text_lcd_init(&g_lcd, &i, &k_plain, &g_hard));     /* it can't */
    i = info_of(16, 2, 0, ALL); HXCHECK(!text_lcd_init(&g_lcd, &i, &k_plain, &g_hard));
    i = info_of(16, 2, 0, 0);
    i.cell_w = 9;               HXCHECK(!text_lcd_init(&g_lcd, &i, &k_hard, &g_hard));
    i.cell_w = i.cell_h = 0;    HXCHECK(text_lcd_init(&g_lcd, &i, &k_plain, &g_hard));      /* segments */
}

static void scribble(TextLcd *l) {
    uint8_t text[TEXT_LCD_COLS + 4], rows[TEXT_LCD_CELL_H];
    unsigned n = 1 + rnd(sizeof text);
    for (unsigned i = 0; i < n; i++) text[i] = (uint8_t)(rnd(4) ? 'a' + rnd(3) : rnd(256));
    (void)text_lcd_write(l, rnd(l->info.cols), rnd(l->info.rows), text, n);
    for (unsigned i = 0; i < sizeof rows; i++) rows[i] = (uint8_t)rnd(256);
    if (rnd(3) == 0) (void)text_lcd_glyph(l, rnd(TEXT_LCD_GLYPHS), rows);
    if (rnd(3) == 0) text_lcd_cursor(l, rnd(l->info.cols + 1u), rnd(l->info.rows), (TextLcdCursor)rnd(3));
    if (rnd(5) == 0) text_lcd_light(l, rnd(2));
    if (rnd(40) == 0) text_lcd_reset(l);
}

static void check_same(const TextLcd *l, const Hard *h) {
    HXCHECK_EQ_MEM(l->want, h->text, (size_t)l->info.cols * l->info.rows);
    HXCHECK_EQ_MEM(l->glyphs, h->glyphs, sizeof h->glyphs);
    HXCHECK_EQ_INT(l->cursor, (int)h->cursor);
    HXCHECK_EQ_INT(l->col, (int)h->col);
    HXCHECK_EQ_INT(l->row, (int)h->row);
    HXCHECK_EQ_INT(l->light, h->light);
}

static const uint8_t k_sizes[][3] = { { 16, 2, 8 }, { 8, 1, 0 }, { 20, 4, 8 }, { 40, 4, 16 }, { 80, 4, 1 } };

HXTEST(a_busy_display_catches_up) {
    for (unsigned s = 0; s < 5; s++) {
        start(info_of(k_sizes[s][0], k_sizes[s][1], k_sizes[s][2], ALL), &k_hard);
        g_hard.busy = true;
        for (int i = 0; i < 400; i++) {
            scribble(&g_lcd);
            (void)text_lcd_poll(&g_lcd);
            if (i % 8) continue;
            int tries = 0;
            while (text_lcd_poll(&g_lcd)) HXREQUIRE(++tries < 5000);
            check_same(&g_lcd, &g_hard);
        }
    }
}

/* ---- over the link ---- */

static struct { uint8_t bytes[1 << 14]; uint32_t n, room; } g_pipe;
static uint32_t pipe_room(void *ctx) { (void)ctx; return g_pipe.room; }
static void pipe_write(void *ctx, const uint8_t *data, uint32_t n) {
    (void)ctx;
    HXREQUIRE(n <= g_pipe.room && g_pipe.n + n <= sizeof g_pipe.bytes);
    memcpy(g_pipe.bytes + g_pipe.n, data, n);
    g_pipe.n += n;
    g_pipe.room -= n;
}

HXTEST(over_the_link) {
    static TextLcdLink link;
    static TextLcd     pc;
    static LinkReader  reader;
    for (unsigned s = 0; s < 5; s++) {
        LinkHello   hello = { .width = k_sizes[s][0], .height = k_sizes[s][1], .format = LINK_TEXT, .grey = k_sizes[s][2] }, heard;
        uint8_t     packet[LINK_HELLO_BYTES];
        TextLcdInfo want, got = { 0 };
        bool        welcome = false, ended = false;
        (void)link_hello(packet, &hello);
        HXREQUIRE(link_read_hello(packet + LINK_HEADER, LINK_HELLO_BYTES - LINK_HEADER, &heard));
        HXREQUIRE(link_hello_text(&heard, &want));
        memset(&g_pipe, 0, sizeof g_pipe);
        memset(&reader, 0, sizeof reader);
        text_lcd_link_init(&link, &want, pipe_room, pipe_write, NULL);
        HXREQUIRE(text_lcd_init(&g_lcd, &want, &text_lcd_link, &link));
        for (int i = 0; i < 1200 && !ended; i++) {
            if (i < 900) scribble(&g_lcd);
            if (i == 950) text_lcd_link_ended(&link);
            g_pipe.room = rnd(i < 900 ? 200 : 2000);
            (void)text_lcd_link_poll(&link, &g_lcd);
            for (uint32_t b = 0; b < g_pipe.n; b++) {
                if (!link_read(&reader, g_pipe.bytes[b])) continue;
                if (reader.type == LINK_TEXT_WELCOME) {
                    HXREQUIRE(!welcome && link_read_text_welcome(reader.data, reader.bytes, &got));
                    HXCHECK_EQ_MEM(&want, &got, sizeof got);
                    memset(&g_hard, 0, sizeof g_hard);
                    g_hard.info = got;
                    g_hard.busy = true;
                    HXREQUIRE(text_lcd_init(&pc, &got, &k_hard, &g_hard));
                    welcome = true;
                    continue;
                }
                HXREQUIRE(welcome);                       /* it comes first */
                ended |= reader.type == LINK_ENDED;
                LinkViewResult r;
                while ((r = link_text_packet(&pc, reader.type, reader.data, reader.bytes)) == LINK_VIEW_BUSY) {}
                HXREQUIRE_EQ_INT(LINK_VIEW_OK, r);
            }
            g_pipe.n = 0;
        }
        HXCHECK(ended);
        HXCHECK_EQ_INT(0, (int)reader.skipped);
        check_same(&g_lcd, &g_hard);
    }
}

HXTEST(packets_that_make_no_sense) {
    start(info_of(16, 2, 2, ALL), &k_hard);
    HXCHECK_EQ_INT(LINK_VIEW_BAD, link_text_packet(&g_lcd, LINK_TEXT_LINE, (const uint8_t *)"\x0E\x00" "abc", 5));
    HXCHECK_EQ_INT(LINK_VIEW_BAD, link_text_packet(&g_lcd, LINK_TEXT_LINE, (const uint8_t *)"\x00\x02" "a", 3));
    HXCHECK_EQ_INT(LINK_VIEW_BAD, link_text_packet(&g_lcd, LINK_TEXT_LINE, (const uint8_t *)"\x00", 1));
    HXCHECK_EQ_INT(LINK_VIEW_BAD, link_text_packet(&g_lcd, LINK_TEXT_GLYPH, (const uint8_t *)"\x02" "12345678", 9));
    HXCHECK_EQ_INT(LINK_VIEW_BAD, link_text_packet(&g_lcd, LINK_TEXT_GLYPH, (const uint8_t *)"\x01" "1234567", 8));
    HXCHECK_EQ_INT(LINK_VIEW_BAD, link_text_packet(&g_lcd, LINK_TEXT_CURSOR, (const uint8_t *)"\x00\x00\x03\x01", 4));
    LinkHello pixels = { .width = 320, .height = 240, .format = GFX_8BIT }, own = { 0 };
    TextLcdInfo i;
    HXCHECK(!link_hello_text(&pixels, &i));
    HXCHECK(!link_hello_text(&own, &i));
    pixels.format = LINK_TEXT;                            /* too many: refused, not cut down to what fits */
    HXCHECK(link_hello_text(&pixels, &i));
    HXCHECK(!text_lcd_init(&g_lcd, &i, &text_lcd_link, NULL));
}

/* ---- drawn ---- */

/* After random changes the picture is what drawing it all at once gives. */
HXTEST(the_picture_of_one) {
    enum { MOST = 640 * 200 };
    static uint8_t     buf[4][GFX_BYTES(640, 200, 8)], panel[2][GFX_BYTES(640, 200, 8)];
    static Display     d[2];
    static DisplayDump dump[2];
    static TextLcdView view[2];
    static TextLcd     fresh;
    for (unsigned s = 0; s < 3; s++)
        for (unsigned kind = 0; kind < 3; kind++) {
            TextLcdInfo i = info_of(k_sizes[s][0], k_sizes[s][1], k_sizes[s][2], ALL);
            DisplayInfo p = { .format = kind ? GFX_8BIT : GFX_1BIT, .grey = kind == 2 ? 8 : 0 };
            int w, h;
            text_lcd_view_size(&i, 1 + (int)kind, &w, &h);
            p.width = (uint16_t)(w + 9);
            p.height = (uint16_t)(h + 2);
            HXREQUIRE(p.width <= 640 && p.height <= 200);
            for (int k = 0; k < 2; k++) {
                dump[k] = (DisplayDump){ .panel = panel[k], .width = p.width, .height = p.height, .format = p.format };
                HXREQUIRE(display_init(&d[k], &p, &display_dump, &dump[k], buf[k * 2], buf[k * 2 + 1]));
            }
            HXREQUIRE(text_lcd_view_init(&view[0], &i, &d[0], 1 + (int)kind));
            HXREQUIRE(text_lcd_init(&g_lcd, &i, &text_lcd_view, &view[0]));
            for (int n = 0; n < 60; n++) {
                scribble(&g_lcd);
                HXREQUIRE(!text_lcd_poll(&g_lcd));
            }
            HXREQUIRE(text_lcd_view_init(&view[1], &i, &d[1], 1 + (int)kind));
            fresh = g_lcd;
            fresh.ctx = &view[1];
            memset(fresh.shown, 0, sizeof fresh.shown);
            fresh.new_glyphs = (1u << i.glyphs) - 1u;
            fresh.new_control = true;
            HXREQUIRE(!text_lcd_poll(&fresh));
            HXCHECK_EQ_MEM(panel[1], panel[0], GFX_BYTES(p.width, p.height, p.format));
        }
    HXCHECK(!text_lcd_view_init(&view[0], &g_lcd.info, &d[0], 40));
}

HXTEST(the_name_of_a_programs_version_for_one) {
    static const struct { const char *name, *lcd; } k[] = {
        { "menu", "menu-lcd.elf" }, { "menu.elf", "menu-lcd.elf" }, { "/host/menu.elf", "/host/menu-lcd.elf" },
        { "a", "a-lcd.elf" }, { "lcd", "lcd-lcd.elf" },
        { "menu-lcd", NULL }, { "menu-lcd.elf", NULL }, { "", NULL }, { ".elf", NULL }, { "/host/", NULL },
    };
    char out[32];
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        HXCHECK(text_lcd_program(out, sizeof out, k[i].name) == (k[i].lcd != NULL));
        if (k[i].lcd) HXCHECK(!strcmp(out, k[i].lcd));
    }
    HXCHECK(text_lcd_program(out, 13, "menu"));
    HXCHECK(!text_lcd_program(out, 12, "menu"));
}

HXTESTS_MAIN()
