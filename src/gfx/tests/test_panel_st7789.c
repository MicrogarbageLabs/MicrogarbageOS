/* ============================================================
 *  test_panel_st7789.c — the SPI panel's driver, on a pretend panel
 *
 *  The panel here understands the commands as the controller does
 *  and keeps its own 240x320 picture, in its own upright terms.
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "panel_st7789"
#include "hxtests.h"

#include "gfx/panel_st7789.h"

#include <string.h>

enum { W = 240, H = 320 };

/* ---- the pretend panel ---- */

static struct {
    uint16_t memory[H][W];
    bool     in_reset, awake, on, inverted, lit, writing;
    uint8_t  access, bits;
    int      x0, x1, y0, y1, x, y, high;     /* high: the first byte of a pixel, or -1 */
    unsigned clock, free_at, reset_at, wake_at;
    bool     was_reset, at_once;
    const uint8_t *data;                     /* on the wire */
    uint32_t bytes, total, sends, largest;
    uint32_t sum;                            /* of data, to see it isn't touched */
    const char *wrong;
} P;
static St7789  g_panel;
static Display g_d;

static void wrong(const char *what) { if (!P.wrong) P.wrong = what; }

static uint32_t sum_of(const uint8_t *p, uint32_t n) {
    uint32_t s = 1;
    while (n--) s = s * 31u + *p++;
    return s;
}

static void wait_ms(void *ctx, unsigned ms) { (void)ctx; P.clock += ms; }

static void reset(void *ctx, bool on) {
    (void)ctx;
    if (!on && P.in_reset) {
        if (P.clock == P.reset_at) wrong("reset too short");
        P.was_reset = true;
        P.awake = P.on = P.inverted = P.writing = false;
        P.access = 0; P.bits = 0x66;
        P.free_at = P.clock + 120;
    }
    P.in_reset = on;
    P.reset_at = P.clock;
}

static void backlight(void *ctx, bool on) { (void)ctx; P.lit = on; }

static void command(void *ctx, uint8_t c, const uint8_t *d, unsigned n) {
    (void)ctx;
    if (P.data) wrong("a command while pixels are on the wire");
    if (P.in_reset || !P.was_reset) wrong("not reset");
    if ((int)(P.clock - P.free_at) < 0) wrong("too soon after reset or waking");
    if (P.high >= 0) wrong("half a pixel");
    P.writing = false;
    switch (c) {
    case 0x11: P.awake = true; P.free_at = P.clock + 120; if (n) wrong("0x11"); break;
    case 0x13: if (n) wrong("0x13"); break;
    case 0x21: P.inverted = true; if (n) wrong("0x21"); break;
    case 0x29: P.on = true; if (n) wrong("0x29"); break;
    case 0x36: P.access = d[0]; if (n != 1) wrong("0x36"); break;
    case 0x3A: P.bits = d[0]; if (n != 1) wrong("0x3A"); break;
    case 0x2A: case 0x2B: {
        int a = d[0] << 8 | d[1], b = d[2] << 8 | d[3];
        bool swapped = (P.access & 0x20) != 0;
        int  limit = (c == 0x2A) != swapped ? W : H;
        if (n != 4 || a > b || b >= limit) wrong("a window off the panel");
        if (c == 0x2A) { P.x0 = a; P.x1 = b; } else { P.y0 = a; P.y1 = b; }
        break;
    }
    case 0x2C: P.writing = true; P.x = P.x0; P.y = P.y0; if (n) wrong("0x2C"); break;
    default: wrong("an unknown command"); break;
    }
}

static void pixel(uint16_t v) {
    if (P.y > P.y1) { wrong("more pixels than the window has"); return; }
    int col = P.x, row = P.y;
    if (P.access & 0x20) { int t = col; col = row; row = t; }
    if (P.access & 0x40) col = W - 1 - col;
    if (P.access & 0x80) row = H - 1 - row;
    P.memory[row][col] = v;
    if (++P.x > P.x1) { P.x = P.x0; P.y++; }
}

/* What's on the wire has arrived. */
static void arrive(void) {
    const uint8_t *d = P.data;
    uint32_t       n = P.bytes;
    if (sum_of(d, n) != P.sum) wrong("pixels changed while they were sent");
    if (!P.writing || !P.awake || P.bits != 0x55) wrong("not ready for pixels");
    for (uint32_t i = 0; i < n; i++) {
        if (P.high < 0) P.high = d[i];
        else { pixel((uint16_t)(P.high << 8 | d[i])); P.high = -1; }
    }
    P.data = NULL;
    P.total += n;
}

static void send(void *ctx, const uint8_t *d, uint32_t n) {
    (void)ctx;
    if (P.data) wrong("two at once");
    if (!n) wrong("nothing to send");
    P.data = d; P.bytes = n; P.sum = sum_of(d, n); P.sends++;
    if (n > P.largest) P.largest = n;
    if (P.at_once) { arrive(); st7789_sent(&g_panel); }
}

static const St7789Bus k_bus = { command, send, reset, backlight, wait_ms };

/* The interrupts, until there are no more. */
static void finish(void) {
    while (P.data) { arrive(); st7789_sent(&g_panel); }
}

/* ---- */

static uint8_t g_work[2 * 640], g_buf[2][GFX_BYTES(H, H, 8)], g_all[GFX_BYTES(H, H, 8)];

static void start(unsigned turns, unsigned format, uint32_t work, bool two, bool at_once) {
    DisplayInfo info;
    memset(&P, 0, sizeof P);
    memset(P.memory, 0x5A, sizeof P.memory);
    P.high = -1;
    P.at_once = at_once;
    HXREQUIRE(st7789_init(&g_panel, &k_bus, NULL, turns, format, g_work, work));
    st7789_info(&g_panel, &info);
    HXREQUIRE_EQ_INT(turns & 1 ? 320 : 240, info.width);
    HXREQUIRE_EQ_INT(turns & 1 ? 240 : 320, info.height);
    HXREQUIRE(display_init(&g_d, &info, &st7789_backend, &g_panel, g_buf[0], two ? g_buf[1] : NULL));
}

/* Where a pixel of the picture is on the upright panel, a quarter turn at a
 * time: worked out here from the turning, not from the controller's bits. */
static uint16_t seen(int x, int y, unsigned turns) {
    switch (turns) {
    case 0:  return P.memory[y][x];
    case 1:  return P.memory[x][W - 1 - y];
    case 2:  return P.memory[H - 1 - y][W - 1 - x];
    default: return P.memory[H - 1 - x][y];
    }
}

static uint16_t rgb565(uint32_t c) {
    return (uint16_t)((c >> 19 & 31) << 11 | (c >> 10 & 63) << 5 | (c >> 3 & 31));
}

/* The panel shows what the surface holds. */
static void check(const uint8_t *pixels) {
    GfxSurface s;
    HXREQUIRE_EQ_STR("", P.wrong ? P.wrong : "");
    gfx_surface_init(&s, (void *)(uintptr_t)pixels, g_d.info.width, g_d.info.height, g_d.info.format);
    for (int y = 0; y < s.height; y++)
        for (int x = 0; x < s.width; x++) {
            uint8_t  v = gfx_get(&s, x, y);
            uint32_t c = s.format == GFX_8BIT ? g_d.palette[v] : v ? 0x000000 : 0xFFFFFF;
            HXREQUIRE_EQ_INT(rgb565(c), seen(x, y, g_panel.turns));
        }
}

HXTEST(starts_dark_and_lights_with_a_picture) {
    start(1, GFX_8BIT, sizeof g_work, true, false);
    HXCHECK_EQ_STR("", P.wrong ? P.wrong : "");
    HXCHECK(P.awake && P.inverted && !P.on && !P.lit);
    gfx_fill(display_draw(&g_d), 10, 20, 30, 40, 9);
    HXCHECK_EQ_INT(DISPLAY_OK, display_present(&g_d, 0));
    HXCHECK(!P.on && !P.lit);
    HXCHECK_EQ_INT(DISPLAY_BUSY, display_present(&g_d, 0));
    finish();
    HXCHECK(P.on && P.lit);
    HXCHECK_EQ_INT(320 * 240 * 2, (int)P.total);
    check(g_d.buffer[g_d.back ^ 1u]);
    HXCHECK_EQ_INT(0xF800, seen(10, 20, 1));             /* red, not blue or its opposite */
}

HXTEST(sends_only_what_changed) {
    start(1, GFX_8BIT, sizeof g_work, true, false);
    display_present(&g_d, 0);
    finish();
    P.total = 0;
    gfx_pixel(display_draw(&g_d), 319, 239, 15);
    display_present(&g_d, 0);
    finish();
    HXCHECK_EQ_INT(2, (int)P.total);                     /* one pixel */
    check(g_d.buffer[g_d.back ^ 1u]);
}

HXTEST(wrong_arguments) {
    St7789Bus no_wait = k_bus;
    no_wait.wait_ms = NULL;
    HXCHECK(!st7789_init(&g_panel, &no_wait, NULL, 0, GFX_8BIT, g_work, 64));
    HXCHECK(!st7789_init(&g_panel, &k_bus, NULL, 4, GFX_8BIT, g_work, 64));
    HXCHECK(!st7789_init(&g_panel, &k_bus, NULL, 0, 4, g_work, 64));
    HXCHECK(!st7789_init(&g_panel, &k_bus, NULL, 0, GFX_8BIT, g_work, 7));
    /* A display that isn't this panel's size. */
    DisplayInfo info = { 128, 64, GFX_8BIT, 0, 1, 1, 0, 0 };
    start(0, GFX_8BIT, 64, false, false);
    HXREQUIRE(display_init(&g_d, &info, &st7789_backend, &g_panel, g_buf[0], NULL));
    HXCHECK_EQ_INT(DISPLAY_FAILED, display_present(&g_d, 0));
}

HXTEST(ink_and_paper) {
    start(0, GFX_1BIT, sizeof g_work, false, true);
    st7789_ink(&g_panel, 0x00FF00, 0x0000FF);
    gfx_pixel(display_draw(&g_d), 3, 0, 1);
    display_present(&g_d, 0);
    HXCHECK_EQ_INT(0x001F, seen(2, 0, 0));
    HXCHECK_EQ_INT(0x07E0, seen(3, 0, 0));
}

/* Every byte, in rectangles that start and stop anywhere in one. In colours
 * whose bytes and pixels can't change places unseen. */
HXTEST(one_bit_from_any_pixel_to_any) {
    static const uint32_t k_work[] = { 8, 24, sizeof g_work };
    for (unsigned w = 0; w < 3; w++) {
        start(0, GFX_1BIT, k_work[w], false, true);
        st7789_ink(&g_panel, 0x123456, 0xC8E070);
        const uint16_t ink = rgb565(0x123456), paper = rgb565(0xC8E070);
        display_present(&g_d, 0);
        for (int x0 = 0; x0 < 16; x0++)
            for (int n = 1; n <= 40; n++) {
                GfxSurface *s = display_draw(&g_d);
                HXREQUIRE(s != NULL);
                for (int y = 0; y < 256; y++)            /* behind its back: not marked changed */
                    for (uint32_t i = 0; i < s->stride; i++)
                        s->pixels[(uint32_t)y * s->stride + i] = (uint8_t)((uint32_t)y * (2 * i + 1) + (unsigned)n);
                memset(P.memory, 0x5A, sizeof P.memory);
                gfx_dirty_add(s->dirty, (GfxRect){ (int16_t)x0, 0, (int16_t)(x0 + n), 256 });
                HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g_d, 0));
                HXREQUIRE_EQ_STR("", P.wrong ? P.wrong : "");
                for (int y = 0; y < 257; y++)
                    for (int x = 0; x < 60; x++) {
                        uint16_t want = y > 255 || x < x0 || x >= x0 + n ? 0x5A5A
                                      : gfx_get(s, x, y) ? ink : paper;
                        HXREQUIRE_EQ_INT(want, seen(x, y, 0));
                    }
            }
    }
}

/* Random drawing, every way up, in both formats, with one buffer or two, on a
 * bus that's done at once or later, with room to work in from next to none. */
static uint32_t g_seed;
static int R(int n) {
    g_seed = g_seed * 1664525u + 1013904223u;
    return (int)((g_seed >> 8) % (uint32_t)n);
}

HXTEST(the_picture_arrives) {
    static const uint32_t k_work[] = { 8, 15, 640, sizeof g_work };
    g_seed = 7;
    for (unsigned mix = 0; mix < 32; mix++) {
        unsigned turns = mix & 3u, format = mix & 4u ? GFX_8BIT : GFX_1BIT;
        bool     two = mix & 8u, at_once = mix & 16u;
        start(turns, format, k_work[(mix + mix / 4) % 4], two, at_once);
        for (int frame = 0; frame < 6; frame++) {
            GfxSurface *s = display_draw(&g_d);
            HXREQUIRE(s != NULL);
            for (int i = R(5); i >= 0; i--) {
                uint8_t c = (uint8_t)R(256);
                int     x = R(330) - 5, y = R(330) - 5, w = 1 + R(90), h = 1 + R(90);
                if (R(2)) gfx_fill(s, x, y, w, h, c);
                else      gfx_line(s, x, y, w * 3, h * 3, c);
            }
            if (frame == 3 && format == GFX_8BIT) {
                uint32_t rgb = 0x123456;
                display_palette(&g_d, &rgb, (unsigned)R(256), 1);
            }
            memcpy(g_all, s->pixels, sizeof g_all);
            HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g_d, 0));
            if (two && (s = display_draw(&g_d)) != NULL && P.data)
                gfx_fill(s, 0, 0, 50, 50, 1);            /* the next one, meanwhile */
            finish();
            check(g_all);
            HXREQUIRE(P.largest <= g_panel.piece_bytes);
        }
    }
}

HXTESTS_MAIN()
