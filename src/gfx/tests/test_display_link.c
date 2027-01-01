/* ============================================================
 *  test_display_link.c — a display and a keyboard over a byte stream
 *
 *  A device's display and a PC's, with a pipe between them that takes
 *  a random few bytes at a time. After random drawing the PC's panel
 *  must show what was drawn. Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "display_link"
#include "hxtests.h"

#include "gfx/display_link.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define W 300
#define H 70
#define BYTES GFX_BYTES(W, H, 8)

static uint32_t g_rng = 7;
static uint32_t rnd(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng;
}
static int between(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }

/* ---- the pipe ---- */

static struct { uint8_t bytes[1 << 16]; uint32_t n, room; uint64_t all; } g_pipe;

static uint32_t pipe_room(void *ctx) { (void)ctx; return g_pipe.room; }
static void pipe_write(void *ctx, const uint8_t *data, uint32_t n) {
    (void)ctx;
    HXREQUIRE(n <= g_pipe.room && g_pipe.n + n <= sizeof g_pipe.bytes);
    memcpy(g_pipe.bytes + g_pipe.n, data, n);
    g_pipe.n += n;
    g_pipe.room -= n;
    g_pipe.all += n;
}

/* ---- both ends ---- */

static Display     g_device, g_pc;
static DisplayLink g_link;
static LinkReader  g_reader;
static LinkView    g_view;
static DisplayDump g_panel;
static uint8_t     g_buf[4][BYTES], g_picture[BYTES];
static int         g_shown, g_welcomes, g_ends;
static bool        g_wait;                     /* the PC's panel is slow */

static bool pc_present(void *ctx, Display *d, const uint8_t *px, uint32_t stride,
                       const GfxRect *r, unsigned n) {
    if (!g_wait) return display_dump.present(ctx, d, px, stride, r, n);
    (void)display_dump.present(ctx, d, px, stride, r, n);
    atomic_store(&d->sending, true);           /* until pump lets it go */
    return true;
}
static void pc_palette(void *ctx, const uint32_t *rgb) { display_dump.palette(ctx, rgb); }
static const DisplayBackend k_pc = { pc_present, pc_palette, NULL };

static void start(unsigned format, unsigned grey, int buffers) {
    DisplayInfo info = { W, H, (uint8_t)format, 0, 1, 1, 0, (uint8_t)grey };
    memset(&g_pipe, 0, sizeof g_pipe);
    memset(&g_reader, 0, sizeof g_reader);
    memset(&g_panel, 0, sizeof g_panel);
    g_shown = g_welcomes = g_ends = 0;
    g_panel = (DisplayDump){ .panel = g_picture, .width = W, .height = H, .format = (uint8_t)format };
    display_link_init(&g_link, &info, pipe_room, pipe_write, NULL);
    HXREQUIRE(display_init(&g_device, &info, &display_link, &g_link, g_buf[0], buffers == 2 ? g_buf[1] : NULL));
    HXREQUIRE(display_init(&g_pc, &info, &k_pc, &g_panel, g_buf[2], g_buf[3]));
    link_view_init(&g_view, &g_pc);
}

/* A few bytes from one end to the other. */
static void pump(void) {
    g_pipe.room = rnd() % 700u;
    (void)display_link_poll(&g_link);
    for (uint32_t i = 0; i < g_pipe.n; i++) {
        if (!link_read(&g_reader, g_pipe.bytes[i])) continue;
        if (g_reader.type == LINK_WELCOME) {
            DisplayInfo in = { 0 };
            HXCHECK(link_read_welcome(g_reader.data, g_reader.bytes, &in));
            HXCHECK_EQ_INT(W, in.width);
            HXCHECK_EQ_INT(H, in.height);
            HXCHECK_EQ_INT(g_pc.info.format, in.format);
            HXCHECK_EQ_INT(g_pc.info.grey, in.grey);
            g_welcomes++;
            continue;
        }
        HXCHECK_EQ_INT(1, g_welcomes);         /* it comes first */
        g_ends += g_reader.type == LINK_ENDED;
        g_shown += g_reader.type == LINK_SHOW;
        LinkViewResult r;
        while ((r = link_view_packet(&g_view, g_reader.type, g_reader.data, g_reader.bytes)) == LINK_VIEW_BUSY)
            display_sent(&g_pc);
        HXREQUIRE_EQ_INT(LINK_VIEW_OK, r);
    }
    g_pipe.n = 0;
}

static void finish(void) {
    for (int i = 0; i < 4000 && (g_link.display || g_link.colours || g_link.sent < g_link.bytes || i < 2); i++) pump();
    display_sent(&g_pc);
}

static void scribble(GfxSurface *s) {
    int most = s->format == GFX_1BIT ? 1 : 255;
    for (int i = between(1, 5); i; i--) {
        uint8_t c = (uint8_t)between(0, most);
        switch (rnd() % 4u) {
        case 0: gfx_fill(s, between(-20, W), between(-20, H), between(1, 200), between(1, 60), c); break;
        case 1: gfx_line(s, between(0, W), between(0, H), between(0, W), between(0, H), c); break;
        case 2: gfx_text(s, between(-9, W), between(-9, H), "Noise & text", 12, 0, between(1, 3), c, 0, false); break;
        default:                                /* nothing repeats */
            for (int k = 0; k < 150; k++) gfx_fill(s, between(0, W), between(0, 9), 1, 1, (uint8_t)between(0, most));
        }
    }
}

static void draw_and_compare(unsigned format, unsigned grey, int buffers, bool slow) {
    g_wait = slow;
    start(format, grey, buffers);
    for (int frame = 0; frame < 150; frame++) {
        GfxSurface *s;
        while (!(s = display_draw(&g_device))) pump();
        scribble(s);
        if (format == GFX_8BIT && !grey && rnd() % 9u == 0) {
            uint32_t rgb[3] = { rnd() & 0xFFFFFFu, rnd() & 0xFFFFFFu, rnd() & 0xFFFFFFu };
            HXCHECK(display_palette(&g_device, rgb, rnd() % 254u, 3));
        }
        while (display_present(&g_device, 0) == DISPLAY_BUSY) pump();
        if (rnd() % 3u) continue;               /* or draw on, while that's sent */
        finish();
        while (!(s = display_draw(&g_device))) pump();
        HXREQUIRE(memcmp(s->pixels, g_picture, GFX_BYTES(W, H, format)) == 0);
        if (format == GFX_8BIT) HXREQUIRE(memcmp(g_device.palette, g_panel.rgb, sizeof g_panel.rgb) == 0);
    }
    HXCHECK_EQ_INT(0, (int)g_reader.skipped);
}

HXTEST(the_pc_shows_what_was_drawn_1bit)  { draw_and_compare(GFX_1BIT, 0, 1, false); draw_and_compare(GFX_1BIT, 0, 2, true); }
HXTEST(the_pc_shows_what_was_drawn_8bit)  { draw_and_compare(GFX_8BIT, 0, 1, true); draw_and_compare(GFX_8BIT, 0, 2, false); }
HXTEST(the_pc_shows_what_was_drawn_grey)  { draw_and_compare(GFX_8BIT, 4, 2, true); }

HXTEST(a_blank_screen_is_a_few_bytes) {
    start(GFX_8BIT, 0, 2);
    finish();
    g_pipe.all = 0;
    GfxSurface *s = display_draw(&g_device);
    gfx_clear(s, 9);
    HXCHECK_EQ_INT(DISPLAY_OK, display_present(&g_device, 0));
    finish();
    /* The colours are 256 * 3 of it, and the picture 21,000 as it is. */
    HXCHECK((int)g_pipe.all > 768 && (int)g_pipe.all < 768 + 150);
}

HXTEST(the_end_comes_after_the_last_frame) {
    start(GFX_1BIT, 0, 2);
    gfx_fill(display_draw(&g_device), 0, 0, 50, 50, 1);
    HXCHECK_EQ_INT(DISPLAY_OK, display_present(&g_device, 0));
    display_link_ended(&g_link);
    while (g_link.ended) { HXCHECK_EQ_INT(0, g_ends); pump(); }
    finish();
    HXCHECK_EQ_INT(1, g_shown);
    HXCHECK_EQ_INT(1, g_ends);
}

/* ---- the hello ---- */

static const LinkHello k_hello = { 320, 240, GFX_8BIT, 4, 2, 1, "panel" };

HXTEST(a_hello_is_found_among_what_is_typed) {
    uint8_t      stream[200], out[LINK_HELLO_BYTES], typed[200], hello[LINK_HELLO_BYTES];
    unsigned     n = 0, got = 0;
    int          heard_at = -1;
    LinkListener l = { 0 };
    LinkHello    h;
    HXREQUIRE_EQ_INT(LINK_HELLO_BYTES, link_hello(hello, &k_hello));
    memcpy(stream, "ls\r\xFF", 4); n = 4;                    /* a lone 0xFF, */
    memcpy(stream + n, hello, 9); n += 9;                    /* half a hello, */
    memcpy(stream + n, hello, sizeof hello); n += sizeof hello;     /* and a whole one */
    memcpy(stream + n, "x", 1); n += 1;
    for (unsigned i = 0; i < n; i++) {
        LinkHeard heard;
        unsigned k = link_listen(&l, stream[i], out, &h, &heard);
        memcpy(typed + got, out, k);
        got += k;
        if (heard == LINK_HEARD_HELLO) heard_at = (int)i;
    }
    HXCHECK_EQ_INT((int)n - 2, heard_at);
    HXCHECK_EQ_INT(4 + 9 + 1, (int)got);
    HXCHECK(memcmp(typed, stream, 13) == 0 && typed[13] == 'x');
    HXCHECK_EQ_INT(320, h.width);
    HXCHECK_EQ_INT(240, h.height);
    HXCHECK_EQ_INT(GFX_8BIT, h.format);
    HXCHECK_EQ_INT(4, h.grey);
    HXCHECK_EQ_INT(2, h.letters);
    HXCHECK_EQ_INT(1, h.uk);
    HXCHECK(strcmp("panel", h.program) == 0);
}

HXTEST(typing_is_never_held_back) {
    LinkListener l = { 0 };
    for (int c = 0; c < 255; c++) {                          /* 0xFF alone starts a hello */
        uint8_t   out[LINK_HELLO_BYTES];
        LinkHeard heard;
        LinkHello h;
        HXCHECK_EQ_INT(1, (int)link_listen(&l, (uint8_t)c, out, &h, &heard));
        HXCHECK_EQ_INT(c, out[0]);
    }
}

/* Typing, half a query, a whole one in the middle of a word, half a hello,
 * a query straight after it, and a hello. */
HXTEST(a_query_is_heard_among_typing) {
    uint8_t      stream[200], out[LINK_HELLO_BYTES], typed[200], query[LINK_QUERY_BYTES], hello[LINK_HELLO_BYTES];
    unsigned     n = 0, got = 0, queries = 0, hellos = 0;
    LinkListener l = { 0 };
    LinkHello    h;
    HXREQUIRE_EQ_INT(LINK_QUERY_BYTES, link_query(query));
    link_hello(hello, &k_hello);
    memcpy(stream + n, "l", 1); n += 1;
    memcpy(stream + n, query, 9); n += 9;
    memcpy(stream + n, query, sizeof query); n += sizeof query;
    memcpy(stream + n, "s\r", 2); n += 2;
    memcpy(stream + n, hello, 9); n += 9;
    memcpy(stream + n, query, sizeof query); n += sizeof query;
    memcpy(stream + n, hello, sizeof hello); n += sizeof hello;
    for (unsigned i = 0; i < n; i++) {
        LinkHeard heard;
        unsigned  k = link_listen(&l, stream[i], out, &h, &heard);
        memcpy(typed + got, out, k);
        got += k;
        queries += heard == LINK_HEARD_QUERY;
        hellos += heard == LINK_HEARD_HELLO;
    }
    HXCHECK_EQ_INT(2, (int)queries);
    HXCHECK_EQ_INT(1, (int)hellos);
    HXREQUIRE_EQ_INT(1 + 9 + 2 + 9, (int)got);
    HXCHECK(memcmp(typed, stream, 10) == 0 && memcmp(typed + 10, "s\r", 2) == 0 && memcmp(typed + 12, hello, 9) == 0);
}

HXTEST(a_port_says_what_it_is) {
    const LinkPort p = { .fast = true, .screen = false, .bits_per_second = 12000000,
                         .name = "usb2", .board = "a board whose name is to" };      /* no room for a 0 */
    uint8_t    out[LINK_PORT_BYTES];
    LinkPort   back = { .screen = true };
    LinkReader r = { 0 };
    bool       whole = false;
    HXREQUIRE_EQ_INT(LINK_PORT_BYTES, link_port(out, &p));
    for (const char *t = "\x1b[2J$ \xFF"; *t; t++) HXCHECK(!link_read(&r, (uint8_t)*t));   /* a shell's, before it */
    for (unsigned i = 0; i < sizeof out; i++) whole = link_read(&r, out[i]);
    HXREQUIRE(whole && r.type == LINK_PORT);
    HXCHECK(!link_read_port(r.data, r.bytes - 1u, &back));
    HXREQUIRE(link_read_port(r.data, r.bytes, &back));
    HXCHECK(back.fast && !back.screen);
    HXCHECK_EQ_INT(12000000, (int)back.bits_per_second);
    HXCHECK(strcmp("usb2", back.name) == 0);
    HXCHECK(strcmp("a board whose name is t", back.board) == 0);
}

HXTEST(a_name_too_long_is_cut) {
    LinkHello  h = k_hello, back;
    uint8_t    out[LINK_HELLO_BYTES];
    LinkReader r = { 0 };
    bool       whole = false;
    memset(h.program, 'a', sizeof h.program);
    link_hello(out, &h);
    for (unsigned i = 0; i < sizeof out; i++) whole = link_read(&r, out[i]);
    HXREQUIRE(whole && link_read_hello(r.data, r.bytes, &back));
    HXCHECK_EQ_INT(LINK_NAME - 1, (int)strlen(back.program));
}

/* ---- rubbish ---- */

HXTEST(text_before_a_packet_is_skipped) {
    uint8_t    p[LINK_HEADER + 2], key[2] = { 0x04, 1 };
    LinkReader r = { 0 };
    const char *text = "Welcome\r\n\xFF\xFFM";              /* and nearly a header */
    for (; *text; text++) HXCHECK(!link_read(&r, (uint8_t)*text));
    unsigned n = link_packet(p, LINK_KEY, key, 2);
    for (unsigned i = 0; i < n; i++) HXCHECK_EQ_INT(i == n - 1, link_read(&r, p[i]));
    HXCHECK_EQ_INT(LINK_KEY, r.type);
    HXCHECK_EQ_INT(2, r.bytes);
    HXCHECK_EQ_INT(12, (int)r.skipped);
}

HXTEST(broken_packets_never_write_outside_the_picture) {
    static const uint8_t k_types[] = { LINK_COLOURS, LINK_RECT, LINK_PIXELS, LINK_PIXELS, LINK_SHOW };
    int bad = 0;
    g_wait = false;
    for (int turn = 0; turn < 20000; turn++) {
        /* exactly as big as it is, for the sanitizer */
        unsigned n = rnd() % 60u;
        uint8_t *data = malloc(n ? n : 1);
        uint8_t  type = k_types[rnd() % 5u];
        if (turn % 50 == 0) start(turn % 100 ? GFX_1BIT : GFX_8BIT, 0, 2);
        for (unsigned i = 0; i < n; i++) data[i] = (uint8_t)rnd();
        if (type == LINK_RECT && n >= 8 && rnd() % 2u) {     /* one that may fit */
            n = 8;
            data[1] = data[3] = data[5] = data[7] = 0;
        }
        bad += link_view_packet(&g_view, type, data, n) == LINK_VIEW_BAD;
        free(data);
    }
    HXCHECK(bad > 1000 && bad < 20000);
}

HXTESTS_MAIN()
