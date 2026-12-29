/* ============================================================
 *  test_display.c — buffers, changed rectangles and presents
 *
 *  A pretend panel keeps a picture from the changed rectangles
 *  alone, finishes when told to, and may copy by a pretend DMA.
 *  After random drawing it must show exactly what was drawn,
 *  whatever the arrangement of buffers.
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "display"
#include "hxtests.h"

#include "gfx/display.h"
#include "test_portable.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 100
#define H 60
#define BYTES GFX_BYTES(W, H, 8)

static uint32_t g_rng = 99;
static uint32_t rnd(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng;
}
static int between(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }

typedef struct {
    Display        d;
    uint8_t        buf[2][BYTES], shot[BYTES], picture[BYTES];
    const uint8_t *sending;                /* being read until finish() */
    uint32_t       area;                   /* pixels in the last present */
    unsigned       count;
    int            presents, palettes, copies;
    uint32_t       rgb[256];
    bool           scanout, dma, late, refuse;
    uint8_t       *copy_to;
    const uint8_t *copy_from;
    GfxRect        copy_rects[GFX_DIRTY_MAX];
    unsigned       copy_count;
} Rig;

static void move(uint8_t *to, const uint8_t *from, const DisplayInfo *info,
                 const GfxRect *r, unsigned count) {
    GfxSurface s;
    GfxImage   img = { from, GFX_STRIDE(info->width, info->format), info->width, info->height, info->format };
    gfx_surface_init(&s, to, info->width, info->height, info->format);
    for (unsigned i = 0; i < count; i++)
        gfx_stamp(&s, r[i].x0, r[i].y0, &img, r[i].x0, r[i].y0,
                  r[i].x1 - r[i].x0, r[i].y1 - r[i].y0, GFX_COPY, 0, 0, 0);
}

static bool rig_present(void *ctx, Display *d, const uint8_t *px, uint32_t stride,
                        const GfxRect *r, unsigned n) {
    Rig *g = ctx;
    if (g->refuse) return false;
    HXCHECK_EQ_INT((int)GFX_STRIDE(W, d->info.format), (int)stride);
    HXCHECK(n > 0 && g->sending == NULL);
    g->presents++;
    g->count = n;
    g->area = 0;
    for (unsigned i = 0; i < n; i++) {
        HXCHECK(r[i].x0 >= 0 && r[i].y0 >= 0 && r[i].x1 <= W && r[i].y1 <= H);
        HXCHECK(r[i].x0 % d->info.align_x == 0 && r[i].y0 % d->info.align_y == 0);
        g->area += (uint32_t)((r[i].x1 - r[i].x0) * (r[i].y1 - r[i].y0));
    }
    /* A scanned-out panel shows the buffer; the other kind, what it was sent. */
    if (g->scanout) memcpy(g->picture, px, stride * H);
    else            move(g->picture, px, &d->info, r, n);
    g->sending = px;
    memcpy(g->shot, px, stride * H);
    if (!g->late) { g->sending = NULL; display_sent(d); }
    return true;
}

static void finish(Rig *g) {
    if (!g->sending) return;
    /* Nobody drew on it while it was being read. */
    HXCHECK(memcmp(g->shot, g->sending, GFX_STRIDE(W, g->d.info.format) * H) == 0);
    g->sending = NULL;
    display_sent(&g->d);
}

static void rig_palette(void *ctx, const uint32_t *rgb) {
    Rig *g = ctx;
    g->palettes++;
    memcpy(g->rgb, rgb, sizeof g->rgb);
}

static bool rig_copy(void *ctx, Display *d, uint8_t *to, const uint8_t *from,
                     uint32_t stride, const GfxRect *r, unsigned n) {
    Rig *g = ctx;
    (void)d; (void)stride;
    g->copies++;
    if (!g->dma) return false;
    g->copy_to = to;
    g->copy_from = from;
    memcpy(g->copy_rects, r, n * sizeof *r);
    g->copy_count = n;
    return true;
}

static void finish_copy(Rig *g) {
    if (!g->copy_to) return;
    move(g->copy_to, g->copy_from, &g->d.info, g->copy_rects, g->copy_count);
    g->copy_to = NULL;
    display_copied(&g->d);
}

static const DisplayBackend k_rig = { rig_present, rig_palette, rig_copy };

static void rig_open(Rig *g, int format, int buffers, unsigned flags, int ax, int ay) {
    DisplayInfo info = { W, H, (uint8_t)format, (uint8_t)flags, (uint8_t)ax, (uint8_t)ay, 0, 0 };
    memset(g, 0, sizeof *g);
    memset(g->picture, 0x5A, sizeof g->picture);        /* a panel wakes up with rubbish */
    g->scanout = (flags & DISPLAY_SCANOUT) != 0;
    if (!display_init(&g->d, &info, &k_rig, g, g->buf[0], buffers == 2 ? g->buf[1] : NULL)) abort();
}

static void scribble(GfxSurface *s, int format) {
    int     x = between(-10, W), y = between(-10, H);
    uint8_t c = (uint8_t)(format == 8 ? rnd() : rnd() & 1);
    switch (rnd() % 6) {
    case 0: gfx_fill(s, x, y, between(0, 40), between(0, 30), c); break;
    case 1: gfx_line(s, x, y, between(0, W), between(0, H), c); break;
    case 2: gfx_ellipse(s, x, y, between(0, 20), between(0, 20), c); break;
    case 3: gfx_text(s, x, y, "dirty", 5, 1, 1, c, 0, true); break;
    case 4: gfx_pixel(s, x, y, c); break;
    default: if (rnd() % 8 == 0) gfx_clear(s, c); break;
    }
}

/* What a picture's pixels are: the padding at a row's end doesn't matter. */
static bool same_picture(const uint8_t *a, const uint8_t *b, int format) {
    GfxSurface s, t;
    gfx_surface_init(&s, (void *)(uintptr_t)a, W, H, (unsigned)format);
    gfx_surface_init(&t, (void *)(uintptr_t)b, W, H, (unsigned)format);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (gfx_get(&s, x, y) != gfx_get(&t, x, y)) return false;
    return true;
}

/* `mirror` is drawn on alongside, with none of this in the way. */
static void follow(int format, int buffers, unsigned flags, int ax, int ay, bool dma, bool late) {
    static Rig        g;
    static uint8_t    mirror[BYTES];
    static GfxSurface m;
    memset(mirror, 0, sizeof mirror);
    gfx_surface_init(&m, mirror, W, H, (unsigned)format);
    rig_open(&g, format, buffers, flags, ax, ay);
    g.dma = dma;
    g.late = late;

    bool redraw = false;
    for (int frame = 0; frame < 150; frame++) {
        GfxSurface *s = display_draw(&g.d);
        for (int spins = 0; !s; spins++) {              /* in use: let it finish */
            HXREQUIRE(spins < 4);
            HXREQUIRE_EQ_INT(DISPLAY_BUSY, display_present(&g.d, 0));
            if (g.copy_to) finish_copy(&g); else finish(&g);
            s = display_draw(&g.d);
        }
        HXREQUIRE(s->pixels != g.sending);
        if (redraw) {                                   /* as promised: every pixel */
            uint8_t c = (uint8_t)(rnd() & 1);
            gfx_clear(s, c);
            gfx_clear(&m, c);
        }
        for (int n = between(0, 5); n > 0; n--) {
            uint32_t seed = g_rng;
            scribble(s, format);
            uint32_t after = g_rng;
            g_rng = seed;
            scribble(&m, format);
            HXREQUIRE_EQ_UINT(after, g_rng);
        }
        HXREQUIRE(same_picture(s->pixels, mirror, format));
        if (format == 8 && rnd() % 40 == 0) {
            uint32_t c = rnd() & 0xFFFFFF;
            HXREQUIRE(display_palette(&g.d, &c, rnd() & 255, 1));
        }
        redraw = rnd() % 4 == 0;
        DisplayResult r = display_present(&g.d, redraw ? GFX_PRESENT_REDRAW : 0);
        if (r == DISPLAY_BUSY) {                        /* the one before is still going */
            HXREQUIRE(late);
            finish(&g);
            r = display_present(&g.d, redraw ? GFX_PRESENT_REDRAW : 0);
        }
        HXREQUIRE_EQ_INT(DISPLAY_OK, r);
        if (!same_picture(g.picture, mirror, format)) {
            printf("frame %d: %d bits, %d buffers, flags %u, align %d,%d, dma %d, late %d\n",
                   frame, format, buffers, flags, ax, ay, dma, late);
            HXREQUIRE(!"the panel shows something else");
        }
        if (format == 8) HXREQUIRE(memcmp(g.rgb, g.d.palette, sizeof g.rgb) == 0);
        if (late && rnd() & 1) finish(&g);
    }
}

HXTEST(the_panel_shows_what_was_drawn_in_every_arrangement) {
    for (int format = 1; format <= 8; format += 7)
        for (int buffers = 1; buffers <= 2; buffers++)
            for (unsigned flags = 0; flags < 4; flags++)
                for (int align = 0; align < 3; align++)
                    for (int how = 0; how < 4; how++)
                        follow(format, buffers, flags, align == 1 ? 8 : align == 2 ? W : 1,
                               align == 1 ? 2 : 1, how & 1, how & 2);
}

HXTEST(a_small_change_is_a_small_send_and_a_small_copy) {
    static Rig g;
    rig_open(&g, 8, 2, DISPLAY_SCANOUT, 1, 1);
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
    HXCHECK_EQ_INT(W * H, (int)g.area);                 /* the first is everything */
    gfx_fill(display_draw(&g.d), 10, 10, 6, 5, 3);
    uint64_t copied = g.d.stats.copied;
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
    HXCHECK_EQ_INT(30, (int)g.area);
    (void)display_draw(&g.d);
    HXCHECK_EQ_INT(30, (int)(g.d.stats.copied - copied));
}

HXTEST(drawing_it_all_again_sends_only_what_came_out_different) {
    static Rig g;
    rig_open(&g, 1, 2, 0, 1, 1);
    for (int x = 0; x < 40; x++) {
        GfxSurface *s = display_draw(&g.d);
        HXREQUIRE(s != NULL);
        gfx_clear(s, 0);
        gfx_text(s, 0, 0, "still", 5, 0, 1, 1, 0, false);
        gfx_ellipse_fill(s, 20 + x, 40, 5, 5, 1);
        HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, GFX_PRESENT_REDRAW));
        if (x > 0) HXCHECK(g.area <= 32 * 24);          /* the ball's tiles, not the text's */
    }
    HXCHECK_EQ_INT(40, g.presents);
    /* The same picture again: nothing to send. */
    GfxSurface *s = display_draw(&g.d);
    gfx_clear(s, 0);
    gfx_text(s, 0, 0, "still", 5, 0, 1, 1, 0, false);
    gfx_ellipse_fill(s, 59, 40, 5, 5, 1);
    HXCHECK_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
    HXCHECK_EQ_INT(40, g.presents);
}

HXTEST(a_broken_promise_to_redraw_still_shows_the_buffer) {
    static Rig g;
    rig_open(&g, 8, 2, 0, 1, 1);
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
    gfx_fill(display_draw(&g.d), 0, 0, 20, 20, 5);
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, GFX_PRESENT_REDRAW));
    gfx_fill(display_draw(&g.d), 60, 40, 5, 5, 6);      /* and nothing else */
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
    HXCHECK(same_picture(g.picture, g.d.buffer[g.d.back ^ 1u], 8));
}

HXTEST(nothing_drawn_is_nothing_sent) {
    static Rig g;
    for (int buffers = 1; buffers <= 2; buffers++) {
        rig_open(&g, 1, buffers, 0, 1, 1);
        HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
        HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
        HXCHECK_EQ_INT(1, g.presents);
    }
}

HXTEST(two_buffers_draw_while_one_is_sent) {
    static Rig g;
    rig_open(&g, 8, 2, 0, 1, 1);
    g.late = true;
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
    HXCHECK(display_draw(&g.d) != NULL);                /* an SPI panel: go on */
    HXCHECK_EQ_INT(DISPLAY_BUSY, display_present(&g.d, 0));
    finish(&g);
    HXCHECK_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));

    rig_open(&g, 8, 2, DISPLAY_SCANOUT, 1, 1);
    g.late = true;
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
    HXCHECK(display_draw(&g.d) == NULL);                /* still on show until the flip */
    HXCHECK(!display_reset(&g.d));
    finish(&g);
    HXCHECK(display_draw(&g.d) != NULL);
}

HXTEST(a_refused_picture_is_sent_whole_next_time) {
    static Rig g;
    for (int buffers = 1; buffers <= 2; buffers++) {
        rig_open(&g, 8, buffers, 0, 1, 1);
        HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
        gfx_fill(display_draw(&g.d), 1, 1, 3, 3, 7);
        g.refuse = true;
        HXCHECK_EQ_INT(DISPLAY_FAILED, display_present(&g.d, 0));
        g.refuse = false;
        HXCHECK_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
        HXCHECK_EQ_INT(W * H, (int)g.area);
        HXCHECK(same_picture(g.picture, display_draw(&g.d)->pixels, 8));
    }
}

HXTEST(new_colours_send_the_pixels_again_unless_the_panel_looks_them_up) {
    static Rig g;
    uint32_t red = 0xFF0000;
    rig_open(&g, 8, 2, 0, 1, 1);
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
    HXCHECK(display_palette(&g.d, &red, 5, 1));
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
    HXCHECK_EQ_INT(W * H, (int)g.area);
    HXCHECK_EQ_INT(2, g.palettes);
    HXCHECK_EQ_INT(0xFF0000, (int)g.rgb[5]);

    rig_open(&g, 8, 2, DISPLAY_SCANOUT | DISPLAY_HW_PALETTE, 1, 1);
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
    HXCHECK(display_palette(&g.d, &red, 5, 1));
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&g.d, 0));
    HXCHECK(g.area < 100);
    HXCHECK_EQ_INT(2, g.palettes);
    HXCHECK(!display_palette(&g.d, &red, 256, 1));
    HXCHECK(!display_palette(&g.d, &red, 1, 0xFFFFFFFFu));
}

HXTEST(a_grey_panel_has_so_many_shades) {
    static Rig g;
    DisplayInfo info = { W, H, GFX_8BIT, 0, 1, 1, 0, 2 };
    uint32_t    red = 0xFF0000;
    memset(&g, 0, sizeof g);
    HXREQUIRE(display_init(&g.d, &info, &k_rig, &g, g.buf[0], g.buf[1]));
    HXCHECK(g.d.surface.grey);
    HXCHECK(!display_palette(&g.d, &red, 1, 1));
    for (int i = 0; i < 256; i++) {
        uint32_t want = i < 43 ? 0 : i < 128 ? 0x555555 : i < 213 ? 0xAAAAAA : 0xFFFFFF;
        HXREQUIRE_EQ_INT((int)want, (int)g.d.palette[i]);
    }
    HXREQUIRE(display_reset(&g.d));
    HXCHECK_EQ_INT(0x555555, (int)g.d.palette[85]);
    info.format = GFX_1BIT;
    HXCHECK(!display_init(&g.d, &info, &k_rig, &g, g.buf[0], g.buf[1]));
    info.format = GFX_8BIT;
    info.grey = 9;
    HXCHECK(!display_init(&g.d, &info, &k_rig, &g, g.buf[0], g.buf[1]));
}

HXTEST(the_dump_writes_what_was_drawn) {
    static uint8_t buf[GFX_BYTES(9, 5, 1)], panel[GFX_BYTES(9, 5, 1)];
    char prefix[300], path[320];
    snprintf(prefix, sizeof prefix, "%s/frame", hxtests_dir());
    DisplayDump  p = { .prefix = prefix, .panel = panel, .width = 9, .height = 5,
                       .format = 1, .paper = 0x102030, .ink = 0xFFEEDD };
    DisplayInfo  info = { 9, 5, 1, 0, 0, 0, 0, 0 };
    Display      d;
    HXREQUIRE(display_init(&d, &info, &display_dump, &p, buf, NULL));
    gfx_pixel(display_draw(&d), 8, 1, 1);
    HXREQUIRE_EQ_INT(DISPLAY_OK, display_present(&d, 0));
    snprintf(path, sizeof path, "%s00000.ppm", prefix);
    FILE *f = fopen(path, "rb");
    HXREQUIRE(f != NULL);
    uint8_t b[200];
    size_t  n = fread(b, 1, sizeof b, f);
    fclose(f);
    HXREQUIRE_EQ_INT(11 + 9 * 5 * 3, (int)n);
    HXCHECK_EQ_MEM("P6\n9 5\n255\n", b, 11);
    HXCHECK_EQ_MEM("\x10\x20\x30", b + 11, 3);
    HXCHECK_EQ_MEM("\xFF\xEE\xDD", b + 11 + (9 + 8) * 3, 3);
}

HXTESTS_MAIN()
