/* ============================================================
 *  test_gfx_draw.c — the drawing library against slow references
 *
 *  Random drawing on 1-bit and 8-bit surfaces, each shape checked
 *  pixel by pixel against its definition, and for every operation:
 *  clipping only leaves pixels out, what changed is inside the
 *  dirty rectangles, and nothing is written outside the buffer.
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "gfx_draw"
#include "hxtests.h"

#include "gfx/gfx.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HXFAIL(...) do { printf(__VA_ARGS__); printf("\n"); HXREQUIRE(!"see above"); } while (0)

#define W 75
#define H 41

static uint32_t g_rng = 1;
static uint32_t rnd(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng;
}
static int between(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }

/* A surface with guard bytes round its buffer. */
typedef struct {
    uint8_t    mem[16 + GFX_BYTES(W, H, 8) + 16];
    GfxSurface s;
    GfxDirty   dirty;
} Screen;

static void screen_init(Screen *t, int format) {
    memset(t->mem, 0xA5, sizeof t->mem);
    if (!gfx_surface_init(&t->s, t->mem + 16, W, H, (unsigned)format)) abort();
    memset(t->mem + 16, 0, GFX_BYTES(W, H, format));
    t->dirty.count = 0;
    t->s.dirty = &t->dirty;
}

static bool guards_ok(const Screen *t) {
    size_t used = GFX_BYTES(W, H, t->s.format);
    for (size_t i = 0; i < 16; i++) if (t->mem[i] != 0xA5) return false;
    for (size_t i = 16 + used; i < sizeof t->mem; i++) if (t->mem[i] != 0xA5) return false;
    return true;
}

static void noise(Screen *t) {
    t->s.dirty = NULL;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            gfx_pixel(&t->s, x, y, (uint8_t)(t->s.format == 8 ? rnd() : rnd() & 1));
    t->s.dirty = &t->dirty;
}

static bool in_rect(GfxRect r, int x, int y) {
    return x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1;
}

static bool in_dirty(const GfxDirty *d, int x, int y) {
    for (unsigned i = 0; i < d->count; i++) if (in_rect(d->r[i], x, y)) return true;
    return false;
}

/* ---- every operation, at random ---- */

static uint8_t g_image[64 * 64];

static void random_op(GfxSurface *s, uint32_t seed) {
    uint32_t keep = g_rng;
    g_rng = seed;
    int x = between(-30, W + 10), y = between(-30, H + 10);
    int w = between(-2, 60), h = between(-2, 50);
    uint8_t c = (uint8_t)(rnd() & 1), c2 = (uint8_t)(rnd() & 1);
    if (rnd() % 16 == 0) { x *= 400; w *= 400; }          /* far out */
    switch (rnd() % 14) {
    case 0: gfx_fill(s, x, y, w, h, c); break;
    case 1: gfx_rect(s, x, y, w, h, c); break;
    case 2: gfx_invert(s, x, y, w, h, 1); break;
    case 3: {
        uint8_t p[8];
        for (int i = 0; i < 8; i++) p[i] = (uint8_t)rnd();
        gfx_pattern(s, x, y, w, h, p, c, c2);
        break;
    }
    case 4: case 5:
        gfx_line(s, x, y, between(-40, W + 40), between(-40, H + 40), c); break;
    case 6: gfx_round(s, x, y, w, h, between(-1, 30), c); break;
    case 7: gfx_round_fill(s, x, y, w, h, between(-1, 30), c); break;
    case 8: gfx_ellipse(s, x, y, between(0, 40), between(0, 30), c); break;
    case 9: gfx_ellipse_fill(s, x, y, between(0, 40), between(0, 30), c); break;
    case 10: {
        GfxPoint p[9];
        unsigned n = (unsigned)between(1, 9);
        for (unsigned i = 0; i < n; i++)
            p[i] = (GfxPoint){ (int16_t)between(-30, W + 30), (int16_t)between(-30, H + 30) };
        gfx_poly(s, p, n, between(0, 2), c);
        break;
    }
    case 11: {
        char t[12];
        for (int i = 0; i < 12; i++) t[i] = (char)rnd();
        gfx_text(s, x, y, t, 12, between(0, 1), between(1, 4), c, c2, rnd() & 1);
        break;
    }
    case 12: {
        GfxImage img = { g_image, 8, 64, 64, GFX_1BIT };
        gfx_stamp(s, x, y, &img, between(-5, 40), between(-5, 40), w, h,
                  rnd() & 1 ? GFX_MASK : GFX_OPAQUE, c, c2, 0);
        break;
    }
    default: gfx_clear(s, c); break;
    }
    g_rng = keep;
}

HXTEST(clipping_marking_and_both_formats_agree) {
    static Screen one, eight, clipped, before;
    for (unsigned i = 0; i < sizeof g_image; i++) g_image[i] = (uint8_t)rnd();
    screen_init(&one, 1);
    screen_init(&eight, 8);
    one.s.dirty = eight.s.dirty = NULL;
    for (int round = 0; round < 20000; round++) {
        if (round % 50 == 0)
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    uint8_t v = rnd() & 1;
                    gfx_pixel(&one.s, x, y, v);
                    gfx_pixel(&eight.s, x, y, v);
                }
        int  format = rnd() & 1 ? 1 : 8;
        Screen *from = format == 1 ? &one : &eight;
        before = *from;
        clipped = *from;
        before.s.pixels = before.mem + 16;
        clipped.s.pixels = clipped.mem + 16;
        clipped.s.dirty = &clipped.dirty;
        clipped.dirty.count = 0;
        gfx_clip(&clipped.s, between(-10, W), between(-10, H), between(0, 60), between(0, 40));
        GfxRect clip = clipped.s.clip;

        uint32_t seed = rnd() | 1u;
        random_op(&one.s, seed);
        random_op(&eight.s, seed);
        random_op(&clipped.s, seed);
        HXREQUIRE(guards_ok(&one) && guards_ok(&eight) && guards_ok(&clipped));
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                uint8_t was = gfx_get(&before.s, x, y), full = gfx_get(&from->s, x, y);
                uint8_t got = gfx_get(&clipped.s, x, y);
                /* A clear fills the clip rectangle, so it agrees too. */
                uint8_t want = in_rect(clip, x, y) ? full : was;
                if (got != want || gfx_get(&one.s, x, y) != gfx_get(&eight.s, x, y) ||
                    (got != was && !in_dirty(&clipped.dirty, x, y)))
                    HXFAIL("seed %u at %d,%d: was %d full %d clipped %d", seed, x, y, was, full, got);
            }
        }
    }
}

/* ---- shapes against their definitions ---- */

/* Inside the ellipse centred on (0, 0): the half pixel makes it round. */
static bool in_oval(int x, int y, int rx, int ry) {
    double a = rx + 0.5, b = ry + 0.5;
    return x * x / (a * a) + y * y / (b * b) <= 1.0;
}

static bool in_round(int x, int y, int w, int h, int r) {
    if (x < 0 || y < 0 || x >= w || y >= h) return false;
    int dx = x < r ? r - x : x > w - 1 - r ? x - (w - 1 - r) : 0;
    int dy = y < r ? r - y : y > h - 1 - r ? y - (h - 1 - r) : 0;
    return !dx || !dy || in_oval(dx, dy, r, r);
}

HXTEST(ellipses_and_round_boxes_are_what_they_say) {
    static Screen f, o;
    for (int rx = 0; rx <= 18; rx++) {
        for (int ry = 0; ry <= 18; ry++) {
            screen_init(&f, rx & 1 ? 1 : 8);
            screen_init(&o, ry & 1 ? 1 : 8);
            gfx_ellipse_fill(&f.s, 20, 20, rx, ry, 1);
            gfx_ellipse(&o.s, 20, 20, rx, ry, 1);
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    bool in = in_oval(x - 20, y - 20, rx, ry);
                    /* The outline is the inside's edge. */
                    bool edge = in && !(in_oval(x - 21, y - 20, rx, ry) && in_oval(x - 19, y - 20, rx, ry) &&
                                        in_oval(x - 20, y - 21, rx, ry) && in_oval(x - 20, y - 19, rx, ry));
                    if (gfx_get(&f.s, x, y) != in || gfx_get(&o.s, x, y) != edge)
                        HXFAIL("ellipse %dx%d at %d,%d", rx, ry, x, y);
                }
        }
    }
    for (int w = 1; w <= 24; w++) {
        for (int h = 1; h <= 24; h++) {
            for (int r = 0; r <= 13; r++) {
                int fit = r, small = w < h ? w : h;
                if (fit > (small - 1) / 2) fit = (small - 1) / 2;
                screen_init(&f, 1);
                screen_init(&o, 8);
                gfx_round_fill(&f.s, 3, 4, w, h, r, 1);
                gfx_round(&o.s, 3, 4, w, h, r, 1);
                for (int y = 0; y < H; y++)
                    for (int x = 0; x < W; x++) {
                        int  i = x - 3, j = y - 4;
                        bool in = in_round(i, j, w, h, fit);
                        bool edge = in && !(in_round(i - 1, j, w, h, fit) && in_round(i + 1, j, w, h, fit) &&
                                            in_round(i, j - 1, w, h, fit) && in_round(i, j + 1, w, h, fit));
                        if (gfx_get(&f.s, x, y) != in || gfx_get(&o.s, x, y) != edge)
                            HXFAIL("round %dx%d r%d at %d,%d", w, h, r, i, j);
                    }
            }
        }
    }
}

HXTEST(lines_are_one_pixel_a_step_and_within_half_of_the_true_one) {
    static Screen t;
    for (int i = 0; i < 4000; i++) {
        int x0 = between(0, W - 1), y0 = between(0, H - 1);
        int x1 = between(0, W - 1), y1 = between(0, H - 1), n = 0;
        screen_init(&t, i & 1 ? 1 : 8);
        gfx_line(&t.s, x0, y0, x1, y1, 1);
        int dx = abs(x1 - x0), dy = abs(y1 - y0), steps = dx > dy ? dx : dy;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                if (!gfx_get(&t.s, x, y)) continue;
                n++;
                /* Distance along the shorter axis, times the longer length. */
                int off = abs((x - x0) * (y1 - y0) - (y - y0) * (x1 - x0));
                HXREQUIRE(2 * off <= steps);
            }
        HXREQUIRE_EQ_INT(steps + 1, n);
        HXREQUIRE(gfx_get(&t.s, x0, y0) && gfx_get(&t.s, x1, y1));
    }
}

HXTEST(filled_polygons_hold_every_pixel_inside_and_their_outline) {
    static Screen f, o;
    for (int i = 0; i < 4000; i++) {
        GfxPoint p[7];
        unsigned n = (unsigned)between(3, 7);
        for (unsigned k = 0; k < n; k++)
            p[k] = (GfxPoint){ (int16_t)between(0, W - 1), (int16_t)between(0, H - 1) };
        screen_init(&f, i & 1 ? 1 : 8);
        screen_init(&o, 8);
        gfx_poly(&f.s, p, n, GFX_POLY_FILLED, 1);
        gfx_poly(&o.s, p, n, GFX_POLY_CLOSED, 1);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                bool in = false;
                for (unsigned a = 0, b = n - 1; a < n; b = a++) {
                    if ((p[a].y > y) == (p[b].y > y)) continue;
                    double cx = p[a].x + (double)(y - p[a].y) * (p[b].x - p[a].x) / (p[b].y - p[a].y);
                    if (x < cx) in = !in;
                }
                bool edge = gfx_get(&o.s, x, y) != 0;
                if (gfx_get(&f.s, x, y) != (in || edge))
                    HXFAIL("polygon %d at %d,%d: inside %d edge %d", i, x, y, in, edge);
            }
    }
}

/* ---- stamps, one pixel at a time ---- */

HXTEST(stamps_match_a_pixel_at_a_time_in_every_mode) {
    static Screen t, was;
    int counted[GFX_MODE_COUNT] = { 0 };
    for (int i = 0; i < 15000; i++) {
        int to = rnd() & 1 ? 1 : 8, from = rnd() & 1 ? 1 : 8;
        int mode = between(0, GFX_MODE_COUNT - 1);
        uint8_t fg = (uint8_t)rnd(), bg = (uint8_t)rnd(), key = (uint8_t)(rnd() & 3);
        if (from == 1) key &= 1;
        if (to == 1 && (rnd() & 1)) fg = 0;
        if (to == 1 && (rnd() & 1)) bg = 0;
        int iw = between(1, 60), ih = between(1, 30);
        uint32_t stride = (uint32_t)(from == 1 ? (iw + 7) / 8 : iw) + rnd() % 3;
        /* Exactly the image: the sanitizer sees a byte read past it. */
        size_t bytes = stride * (size_t)(ih - 1) + (size_t)(from == 1 ? (iw + 7) / 8 : iw);
        uint8_t *px = malloc(bytes);
        HXREQUIRE(px != NULL);
        for (size_t b = 0; b < bytes; b++) px[b] = (uint8_t)(from == 8 ? rnd() & 3 : rnd());
        GfxImage img = { px, stride, (uint16_t)iw, (uint16_t)ih, (uint8_t)from };

        screen_init(&t, to);
        noise(&t);
        was = t;
        was.s.pixels = was.mem + 16;
        int x = between(-20, W), y = between(-20, H), sx = between(-4, 30), sy = between(-4, 20);
        int w = between(0, 70), h = between(0, 40);
        bool can = mode == GFX_MASK || mode == GFX_OPAQUE ? from == 1 : from == to;
        bool ok = gfx_stamp(&t.s, x, y, &img, sx, sy, w, h, mode, fg, bg, key);
        HXREQUIRE_EQ_INT(can, ok);
        counted[mode] += ok;
        for (int py = 0; py < H; py++)
            for (int pxl = 0; pxl < W; pxl++) {
                int     u = pxl - x + sx, v = py - y + sy;
                uint8_t d = gfx_get(&was.s, pxl, py), want = d;
                if (can && pxl >= x && pxl < x + w && py >= y && py < y + h &&
                    u >= 0 && v >= 0 && u < iw && v < ih) {
                    const uint8_t *row = px + (size_t)v * stride;
                    uint8_t s = from == 8 ? row[u] : (row[u >> 3] >> (7 - (u & 7))) & 1;
                    switch (mode) {
                    case GFX_COPY:   want = s; break;
                    case GFX_KEYED:  want = s == key ? d : s; break;
                    case GFX_MASK:   want = s ? fg : d; break;
                    case GFX_OPAQUE: want = s ? fg : bg; break;
                    case GFX_OR:     want = d | s; break;
                    case GFX_AND:    want = d & s; break;
                    default:         want = d ^ s; break;
                    }
                    if (to == 1) want = want != 0;
                }
                if (gfx_get(&t.s, pxl, py) != want)
                    HXFAIL("stamp %d: mode %d, %d to %d bits, at %d,%d", i, mode, from, to, pxl, py);
            }
        HXREQUIRE(guards_ok(&t));
        free(px);
    }
    for (int m = 0; m < GFX_MODE_COUNT; m++) HXCHECK(counted[m] > 500);
}

/* ---- text ---- */

HXTEST(text_is_where_its_width_says) {
    static Screen t;
    const char *s = "Ag|i";
    for (int font = 0; font < GFX_FONT_COUNT; font++) {
        for (int scale = 1; scale <= 3; scale++) {
            screen_init(&t, 1);
            int w = gfx_text_width(s, 4, font, scale);
            HXREQUIRE_EQ_INT(5 + w, gfx_text(&t.s, 5, 3, s, 4, font, scale, 1, 0, false));
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++)
                    if (gfx_get(&t.s, x, y))
                        HXREQUIRE(x >= 5 && x < 5 + w && y >= 3 && y < 3 + 8 * scale);
        }
    }
    HXCHECK_EQ_INT(24, gfx_text_width(s, 4, GFX_FONT_MONO, 1));
    HXCHECK(gfx_text_width("iii", 3, GFX_FONT_PROP, 1) < gfx_text_width("MMM", 3, GFX_FONT_PROP, 1));
}

HXTEST(a_glyph_is_its_drawing) {
    static const char *k_a[8] = { ".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#", "....." };
    static Screen t;
    screen_init(&t, 8);
    gfx_text(&t.s, 1, 2, "A", 1, GFX_FONT_MONO, 1, 7, 3, true);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 5; x++)
            HXCHECK_EQ_INT(k_a[y][x] == '#' ? 7 : 3, gfx_get(&t.s, 1 + x, 2 + y));
        HXCHECK_EQ_INT(3, gfx_get(&t.s, 6, 2 + y));     /* the gap, opaque */
        HXCHECK_EQ_INT(0, gfx_get(&t.s, 7, 2 + y));
    }
}

/* Whether pixel (x, y) of a glyph is ink. */
static bool ink(const uint8_t *g, int x, int y) { return x >= 0 && x < 8 && y >= 0 && y < 8 && (g[y] >> (7 - x) & 1); }

/* The quarter of pixel (x, y) towards (dx, dy), at twice the size: a step
 * between two diagonal pixels is filled, and the outside of a diagonal's
 * corner is cut. */
static bool quarter(const uint8_t *g, int x, int y, int dx, int dy) {
    bool here = ink(g, x, y), above = ink(g, x, y + dy), beside = ink(g, x + dx, y);
    if (above != beside || above == ink(g, x, y - dy) || beside == ink(g, x - dx, y)) return here;
    if (!here && above && !ink(g, x + dx, y + dy)) return true;
    if (here && !above && (ink(g, x - dx, y + dy) || ink(g, x + dx, y - dy))) return false;
    return here;
}

HXTEST(big_letters_are_smoothed) {
    static Screen t;
    int changed = 0;
    for (int font = 0; font < GFX_FONT_COUNT; font++)
        for (int c = 32; c < 127; c++)
            for (int scale = 1; scale <= 4; scale++) {
                char s[1] = { (char)c };
                int  w, dot = scale / 2;
                const uint8_t *g = gfx_font_glyph(font, (unsigned char)c, &w);
                screen_init(&t, 1);
                gfx_text(&t.s, 2, 1, s, 1, font, scale, 1, 0, false);
                for (int y = 0; y < 8 * scale; y++)
                    for (int x = 0; x < 8 * scale; x++) {
                        bool plain = ink(g, x / scale, y / scale), is = gfx_get(&t.s, 2 + x, 1 + y) != 0;
                        if (scale % 2) { HXREQUIRE(is == plain); continue; }
                        int dx = x / dot % 2 ? 1 : -1, dy = y / dot % 2 ? 1 : -1;
                        HXREQUIRE(is == quarter(g, x / scale, y / scale, dx, dy));
                        changed += is != plain;
                    }
                HXREQUIRE(guards_ok(&t));
            }
    HXCHECK(changed > 1000);
}

HXTEST(square_corners_and_crossings_stay_square) {
    static const char k_square[] = "+-_.:|[]EFHILT";
    static Screen t;
    for (const char *s = k_square; *s; s++) {
        int w;
        const uint8_t *g = gfx_font_glyph(GFX_FONT_MONO, (unsigned char)*s, &w);
        screen_init(&t, 1);
        gfx_text(&t.s, 0, 0, s, 1, GFX_FONT_MONO, 2, 1, 0, false);
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) HXREQUIRE((gfx_get(&t.s, x, y) != 0) == ink(g, x / 2, y / 2));
    }
}

/* ---- the list of changed rectangles ---- */

HXTEST(dirty_list_never_says_too_little) {
    static uint8_t map[200][200];
    for (int round = 0; round < 3000; round++) {
        GfxDirty d = { .count = 0 };
        memset(map, 0, sizeof map);
        int n = between(1, 40);
        for (int i = 0; i < n; i++) {
            int x = between(0, 199), y = between(0, 199);
            GfxRect r = { (int16_t)x, (int16_t)y, (int16_t)(x + between(0, 200 - x)),
                          (int16_t)(y + between(0, 200 - y)) };
            if (round & 1) { r.x1 = (int16_t)(x + 1); r.y1 = (int16_t)(y + 1); }
            gfx_dirty_add(&d, r);
            HXREQUIRE(d.count <= GFX_DIRTY_MAX);
            for (int j = r.y0; j < r.y1; j++) memset(&map[j][r.x0], 1, (size_t)(r.x1 - r.x0));
        }
        for (int y = 0; y < 200; y++)
            for (int x = 0; x < 200; x++)
                if (map[y][x] && !in_dirty(&d, x, y)) HXFAIL("round %d lost %d,%d", round, x, y);
    }
}

HXTEST(far_apart_changes_stay_apart) {
    GfxDirty d = { .count = 0 };
    gfx_dirty_add(&d, (GfxRect){ 0, 0, 10, 10 });
    gfx_dirty_add(&d, (GfxRect){ 180, 100, 190, 110 });
    gfx_dirty_add(&d, (GfxRect){ 2, 2, 8, 8 });
    HXCHECK_EQ_INT(2, (int)d.count);
    HXCHECK_EQ_INT(200, (int)gfx_dirty_area(&d));
    gfx_dirty_add(&d, (GfxRect){ 5, 5, 5, 50 });      /* empty */
    HXCHECK_EQ_INT(2, (int)d.count);
}

HXTEST(surfaces_it_cant_do_are_refused) {
    GfxSurface s;
    uint8_t    b[64];
    HXCHECK(!gfx_surface_init(&s, NULL, 8, 8, 1));
    HXCHECK(!gfx_surface_init(&s, b, 0, 8, 1));
    HXCHECK(!gfx_surface_init(&s, b, 8, 40000, 1));
    HXCHECK(!gfx_surface_init(&s, b, 8, 8, 4));
    HXCHECK(gfx_surface_init(&s, b, 33, 8, 1));
    HXCHECK_EQ_INT(8, (int)s.stride);
}

HXTESTS_MAIN()
