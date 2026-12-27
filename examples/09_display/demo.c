/* 09_display/demo.c — shapes, text and vectors that move, from a guest.
 *
 * Draws the whole picture again every frame, the simple way. The host sends
 * the panel only what came out different. It lays itself out for whatever
 * screen it's given, 1-bit or colour.
 *
 * Public domain (CC0). No warranty.
 */

#include "gfx.h"
#include "vm_runtime.h"

#include <stdio.h>

/* An angle's sine, 65536 = 1, to within 1 in 600 (Bhaskara's formula). */
static int32_t sine(int degrees) {
    int d = degrees % 360;
    if (d < 0) d += 360;
    int half = d % 180, p = half * (180 - half);
    int32_t v = (int32_t)(65536u * (unsigned)p / ((40500u - (unsigned)p) / 4u));
    return d < 180 ? v : -v;
}

static int32_t cosine(int degrees) { return sine(degrees + 90); }

/* A colour on an 8-bit screen, ink on a 1-bit one. */
static int hue(int c) { return gfx_screen.format == GFX_8BIT ? c : 1; }

typedef struct { int x, y, dx, dy, r, color; } Ball;     /* 1/16 pixels */

static void move_ball(Ball *b, int x0, int y0, int x1, int y1) {
    b->x += b->dx;
    b->y += b->dy;
    if (b->x < (x0 + b->r) * 16 || b->x > (x1 - 1 - b->r) * 16) { b->dx = -b->dx; b->x += 2 * b->dx; }
    if (b->y < (y0 + b->r) * 16 || b->y > (y1 - 1 - b->r) * 16) { b->dy = -b->dy; b->y += 2 * b->dy; }
}

/* A cube's edges, turned about two axes and seen in perspective. */
static void draw_cube(int cx, int cy, int size, int a, int b, int color) {
    int32_t  sa = sine(a), ca = cosine(a), sb = sine(b), cb = cosine(b);
    GfxPoint p[8];
    for (int i = 0; i < 8; i++) {
        int32_t x = i & 1 ? 65536 : -65536, y = i & 2 ? 65536 : -65536, z = i & 4 ? 65536 : -65536;
        int32_t x1 = (int32_t)(((int64_t)x * ca - (int64_t)z * sa) >> 16);
        int32_t z1 = (int32_t)(((int64_t)x * sa + (int64_t)z * ca) >> 16);
        int32_t y1 = (int32_t)(((int64_t)y * cb - (int64_t)z1 * sb) >> 16);
        int32_t z2 = (int32_t)(((int64_t)y * sb + (int64_t)z1 * cb) >> 16);
        int32_t far = (4 * 65536 + z2) >> 8;                /* 2.3 to 5.7, in q8 */
        p[i].x = (int16_t)(cx + (x1 >> 8) * size * 2 / far);
        p[i].y = (int16_t)(cy + (y1 >> 8) * size * 2 / far);
    }
    for (int i = 0; i < 8; i++)
        for (int bit = 1; bit < 8; bit <<= 1)
            if (!(i & bit)) gfx_line(p[i].x, p[i].y, p[i | bit].x, p[i | bit].y, color);
}

int main(void) {
    static const GfxPoint k_star[10] = {
        { 0, -100 }, { 24, -32 }, { 95, -31 }, { 38, 12 }, { 59, 81 },
        { 0, 40 }, { -59, 81 }, { -38, 12 }, { -95, -31 }, { -24, -32 },
    };
    static const uint8_t k_grey[8] = { 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 };

    int r = gfx_open();
    if (r < 0) {
        printf("no display (%d)\n", r);
        return 1;
    }
    int w = gfx_screen.width, h = gfx_screen.height;
    int top = 11, bottom = h - 9;                        /* the title, the bar */
    int mid = (top + bottom) / 2, unit = (bottom - top) / 2;
    int wide = w / 6 < unit ? w / 6 : unit;               /* room for three across */
    Ball ball[3] = {
        { w * 4, mid * 16, 17, 11, unit / 4 + 1, 208 },
        { w * 8, mid * 16, -13, 19, unit / 6 + 1, 46 },
        { w * 12, mid * 16, 23, -14, unit / 8 + 1, 51 },
    };
    uint32_t next = _vm_sys0(SYS_TICKS_NOW);

    for (unsigned frame = 0; ; frame++) {
        char     text[16];
        GfxPoint star[10];
        int      a = (int)(frame % 360u);

        gfx_clear(0);

        /* The title: a filled bar, its text in the paper's colour. */
        gfx_fill_round_rect(0, 0, w, 10, 3, hue(25));
        gfx_text(4, 1, "microgarbage", GFX_FONT_PROP, 1, gfx_screen.format == GFX_8BIT ? 15 : 0, -1);
        snprintf(text, sizeof text, "%05u", frame % 100000u);
        gfx_text(w - 34, 1, text, GFX_FONT_MONO, 1, gfx_screen.format == GFX_8BIT ? 15 : 0, -1);

        /* A filled star, a wire cube, an ellipse that breathes. */
        int32_t s = cosine(a), t = sine(a);
        gfx_place(star, k_star, 10, s / 110 * wide, t / 110 * wide, w / 5, mid);
        gfx_fill_polygon(star, 10, hue(220));
        draw_cube(w / 2, mid, wide, a, 2 * a, hue(120));
        gfx_ellipse(w * 4 / 5, mid, wide * 3 / 4 + (int)((int64_t)t * (wide / 4) >> 16), unit / 2, hue(141));

        for (int i = 0; i < 3; i++) {
            move_ball(&ball[i], 0, top, w, bottom);
            gfx_fill_circle(ball[i].x / 16, ball[i].y / 16, ball[i].r, hue(ball[i].color));
        }

        /* A progress bar: an outline, solid so far, a pattern for the rest. */
        int full = w - 4, now = (int)(frame % 300u) * full / 300;
        gfx_rect(0, h - 8, w, 8, hue(250));
        gfx_fill_rect(2, h - 6, now, 4, hue(34));
        gfx_pattern(2 + now, h - 6, full - now, 4, k_grey, hue(240), 0);

        /* Everything is drawn again next time: no need to keep this one. */
        r = gfx_present(GFX_PRESENT_REDRAW);
        if (r < 0) {
            printf("display error %d\n", r);
            return 1;
        }
        next += 16 + (frame % 3u != 0);                  /* 60 a second, if the panel can */
        if ((int32_t)(next - _vm_sys0(SYS_TICKS_NOW)) < 0) next = _vm_sys0(SYS_TICKS_NOW);
        _vm_sys1(SYS_SLEEP_UNTIL, next);
    }
}
