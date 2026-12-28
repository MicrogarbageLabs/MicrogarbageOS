/* ============================================================
 *  gfx_draw.c — 2D drawing into a 1-bit or 8-bit buffer
 *  See gfx/gfx.h for the public contract.
 *
 *  Everything solid comes down to span(): part of one row in one
 *  colour. Each call marks what it may have changed once, clipped,
 *  and draws without marking again.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#include "gfx/gfx.h"

#include <string.h>

static int min_i(int a, int b) { return a < b ? a : b; }
static int max_i(int a, int b) { return a > b ? a : b; }
static int abs_i(int a) { return a < 0 ? -a : a; }

/* ---- surfaces, clipping, marking ---- */

bool gfx_surface_init(GfxSurface *s, void *pixels, unsigned width,
                      unsigned height, unsigned format) {
    if (!s || !pixels || (format != GFX_1BIT && format != GFX_8BIT)) return false;
    if (!width || !height || width > 32767u || height > 32767u) return false;
    memset(s, 0, sizeof *s);
    s->pixels = pixels;
    s->stride = GFX_STRIDE(width, format);
    s->width  = (uint16_t)width;
    s->height = (uint16_t)height;
    s->format = (uint8_t)format;
    gfx_unclip(s);
    return true;
}

void gfx_unclip(GfxSurface *s) {
    s->clip = (GfxRect){ 0, 0, (int16_t)s->width, (int16_t)s->height };
}

/* [x0, x1) by [y0, y1) within the clip rectangle; false if nothing is left. */
static bool clip_box(const GfxSurface *s, int *x0, int *y0, int *x1, int *y1) {
    *x0 = max_i(*x0, s->clip.x0);
    *y0 = max_i(*y0, s->clip.y0);
    *x1 = min_i(*x1, s->clip.x1);
    *y1 = min_i(*y1, s->clip.y1);
    return *x0 < *x1 && *y0 < *y1;
}

void gfx_clip(GfxSurface *s, int x, int y, int w, int h) {
    int x1 = x + max_i(w, 0), y1 = y + max_i(h, 0);
    gfx_unclip(s);
    if (clip_box(s, &x, &y, &x1, &y1))
        s->clip = (GfxRect){ (int16_t)x, (int16_t)y, (int16_t)x1, (int16_t)y1 };
    else
        s->clip = (GfxRect){ 0, 0, 0, 0 };
}

static void mark(GfxSurface *s, int x0, int y0, int x1, int y1) {
    if (s->dirty && clip_box(s, &x0, &y0, &x1, &y1))
        gfx_dirty_add(s->dirty, (GfxRect){ (int16_t)x0, (int16_t)y0,
                                           (int16_t)x1, (int16_t)y1 });
}

/* ---- rows ---- */

static uint8_t *row_at(const GfxSurface *s, int y) {
    return s->pixels + (uint32_t)y * s->stride;
}

/* The bits of a 1-bit row's byte b that lie in [x0, x1). */
static uint8_t bits_in(int b, int x0, int x1) {
    uint8_t m = 0xFF;
    if (b == x0 >> 3) m &= (uint8_t)(0xFF >> (x0 & 7));
    if (b == (x1 - 1) >> 3) m &= (uint8_t)(0xFF << (7 - ((x1 - 1) & 7)));
    return m;
}

/* A 1-bit row's [x0, x1) from a byte that repeats. */
static void bits_fill(uint8_t *row, int x0, int x1, uint8_t v) {
    int b0 = x0 >> 3, b1 = (x1 - 1) >> 3;
    uint8_t m = bits_in(b0, x0, x1);
    row[b0] = (uint8_t)((row[b0] & ~m) | (v & m));
    if (b1 == b0) return;
    if (b1 - b0 > 1) memset(row + b0 + 1, v, (size_t)(b1 - b0 - 1));
    m = bits_in(b1, x0, x1);
    row[b1] = (uint8_t)((row[b1] & ~m) | (v & m));
}

static void span_raw(GfxSurface *s, int y, int x0, int x1, uint8_t color) {
    uint8_t *row = row_at(s, y);
    if (s->format == GFX_8BIT) memset(row + x0, color, (size_t)(x1 - x0));
    else bits_fill(row, x0, x1, color ? 0xFF : 0);
    s->cost += (uint32_t)(x1 - x0) / 8u + 2u;
}

static void span(GfxSurface *s, int y, int x0, int x1, uint8_t color) {
    if (y < s->clip.y0 || y >= s->clip.y1) return;
    x0 = max_i(x0, s->clip.x0);
    x1 = min_i(x1, s->clip.x1);
    if (x0 < x1) span_raw(s, y, x0, x1, color);
}

static void box(GfxSurface *s, int x0, int y0, int x1, int y1, uint8_t color) {
    if (!clip_box(s, &x0, &y0, &x1, &y1)) return;
    for (int y = y0; y < y1; y++) span_raw(s, y, x0, x1, color);
}

static void put(GfxSurface *s, int x, int y, uint8_t color) {
    uint8_t *row = row_at(s, y);
    if (s->format == GFX_8BIT) {
        row[x] = color;
    } else {
        uint8_t m = (uint8_t)(0x80 >> (x & 7));
        if (color) row[x >> 3] |= m;
        else       row[x >> 3] &= (uint8_t)~m;
    }
}

/* ---- pixels, rectangles, patterns ---- */

void gfx_pixel(GfxSurface *s, int x, int y, uint8_t color) {
    if (x < s->clip.x0 || x >= s->clip.x1 || y < s->clip.y0 || y >= s->clip.y1) return;
    mark(s, x, y, x + 1, y + 1);
    put(s, x, y, color);
}

uint8_t gfx_get(const GfxSurface *s, int x, int y) {
    if (x < 0 || y < 0 || x >= s->width || y >= s->height) return 0;
    const uint8_t *row = row_at(s, y);
    if (s->format == GFX_8BIT) return row[x];
    return (row[x >> 3] >> (7 - (x & 7))) & 1;
}

void gfx_fill(GfxSurface *s, int x, int y, int w, int h, uint8_t color) {
    if (w <= 0 || h <= 0) return;
    mark(s, x, y, x + w, y + h);
    box(s, x, y, x + w, y + h, color);
}

void gfx_clear(GfxSurface *s, uint8_t color) {
    gfx_fill(s, s->clip.x0, s->clip.y0, s->clip.x1 - s->clip.x0,
             s->clip.y1 - s->clip.y0, color);
}

void gfx_rect(GfxSurface *s, int x, int y, int w, int h, uint8_t color) {
    if (w <= 0 || h <= 0) return;
    gfx_fill(s, x, y, w, 1, color);
    if (h > 1) gfx_fill(s, x, y + h - 1, w, 1, color);
    if (h > 2) {
        gfx_fill(s, x, y + 1, 1, h - 2, color);
        if (w > 1) gfx_fill(s, x + w - 1, y + 1, 1, h - 2, color);
    }
}

void gfx_invert(GfxSurface *s, int x, int y, int w, int h, uint8_t with) {
    int x1 = x + max_i(w, 0), y1 = y + max_i(h, 0);
    if (!with || !clip_box(s, &x, &y, &x1, &y1)) return;
    mark(s, x, y, x1, y1);
    for (; y < y1; y++) {
        uint8_t *row = row_at(s, y);
        if (s->format == GFX_8BIT) {
            for (int i = x; i < x1; i++) row[i] ^= with;
        } else {
            for (int b = x >> 3; b <= (x1 - 1) >> 3; b++) row[b] ^= bits_in(b, x, x1);
        }
        s->cost += (uint32_t)(x1 - x) / 2u + 2u;
    }
}

void gfx_pattern(GfxSurface *s, int x, int y, int w, int h,
                 const uint8_t rows[8], uint8_t fg, uint8_t bg) {
    int x1 = x + max_i(w, 0), y1 = y + max_i(h, 0);
    if (!clip_box(s, &x, &y, &x1, &y1)) return;
    mark(s, x, y, x1, y1);
    for (; y < y1; y++) {
        uint8_t *row = row_at(s, y);
        uint8_t  p = rows[y & 7];
        if (s->format == GFX_8BIT) {
            for (int i = x; i < x1; i++) row[i] = (p << (i & 7)) & 0x80 ? fg : bg;
        } else {
            bits_fill(row, x, x1, (uint8_t)((fg ? p : 0) | (bg ? ~p : 0)));
        }
        s->cost += (uint32_t)(x1 - x) / 2u + 2u;
    }
}

/* ---- lines ---- */

/* Marked in pieces this long, so a diagonal doesn't mark a big square. */
#define LINE_PIECE 32

void gfx_line(GfxSurface *s, int x0, int y0, int x1, int y1, uint8_t color) {
    if (y0 == y1 || x0 == x1) {
        gfx_fill(s, min_i(x0, x1), min_i(y0, y1),
                 abs_i(x1 - x0) + 1, abs_i(y1 - y0) + 1, color);
        return;
    }
    /* Step i along the longer axis (a), from 0 to n; the other (b) has
     * then moved by i * m / n, rounded. The steps outside the clip
     * rectangle's a are skipped, not walked. */
    bool steep = abs_i(y1 - y0) > abs_i(x1 - x0);
    int a0 = steep ? y0 : x0, b0 = steep ? x0 : y0;
    int da = steep ? y1 - y0 : x1 - x0, db = steep ? x1 - x0 : y1 - y0;
    int n = abs_i(da), m = abs_i(db);
    int sa = da < 0 ? -1 : 1, sb = db < 0 ? -1 : 1;
    int alo = steep ? s->clip.y0 : s->clip.x0, ahi = steep ? s->clip.y1 : s->clip.x1;
    int blo = steep ? s->clip.x0 : s->clip.y0, bhi = steep ? s->clip.x1 : s->clip.y1;
    if (alo >= ahi || blo >= bhi) return;

    int i    = max_i(0, sa > 0 ? alo - a0 : a0 - (ahi - 1));
    int last = min_i(n, sa > 0 ? ahi - 1 - a0 : a0 - alo);
    if (i > last) return;

    int64_t t   = 2 * (int64_t)i * m + n;
    int     b   = b0 + sb * (int)(t / (2 * (int64_t)n));
    int64_t err = t % (2 * (int64_t)n);
    int     a   = a0 + sa * i;
    int     pa = a, pb = b;                      /* where this piece began */

    s->cost += (uint32_t)(last - i) + 1u;
    for (;; i++) {
        if (b >= blo && b < bhi) put(s, steep ? b : a, steep ? a : b, color);
        if (i == last || (i & (LINE_PIECE - 1)) == LINE_PIECE - 1) {
            int ax = min_i(pa, a), ay = max_i(pa, a) + 1;
            int bx = min_i(pb, b), by = max_i(pb, b) + 1;
            if (steep) mark(s, bx, ax, by, ay);
            else       mark(s, ax, bx, ay, by);
            if (i == last) return;
            pa = a + sa;
            pb = b;
        }
        a += sa;
        err += 2 * (int64_t)m;
        if (err >= 2 * (int64_t)n) { err -= 2 * (int64_t)n; b += sb; }
    }
}

/* ---- round corners and ellipses ---- */

/* A box whose corners are quarter ellipses of radii rx, ry. An ellipse is
 * the box that is all corners. The corners' width on the row dy from their
 * centre is the largest hx with (hx/a)^2 + (dy/b)^2 <= 1, a = rx + 1/2 and
 * b = ry + 1/2: the half makes small circles round. */
static void rounded(GfxSurface *s, int x, int y, int w, int h, int rx, int ry,
                    uint8_t color, bool filled) {
    if (w <= 0 || h <= 0 || s->clip.x0 >= s->clip.x1) return;
    if (filled) {
        mark(s, x, y, x + w, y + h);
    } else {
        mark(s, x, y, x + w, y + ry + 1);
        mark(s, x, y + h - 1 - ry, x + w, y + h);
        mark(s, x, y + ry, x + 1, y + h - ry);
        mark(s, x + w - 1, y + ry, x + w, y + h - ry);
    }

    int64_t a2 = (int64_t)(2 * rx + 1) * (2 * rx + 1);
    int64_t b2 = (int64_t)(2 * ry + 1) * (2 * ry + 1);
    int xl = x + rx, xr = x + w - 1 - rx;         /* the corners' centres */
    int yt = y + ry, yb = y + h - 1 - ry;
    int hx = rx;

    s->cost += (uint32_t)ry;
    for (int dy = 0; dy <= ry; dy++) {
        /* hx is this row's; next is the one further out, -1 past the last. */
        int next = hx;
        if (dy == ry) {
            next = -1;
        } else {
            int64_t left = a2 * b2 - 4 * (int64_t)(dy + 1) * (dy + 1) * a2;
            while (next > 0 && 4 * (int64_t)next * next * b2 > left) next--;
        }
        if (filled) {
            if (dy > 0) {
                span(s, yt - dy, xl - hx, xr + hx + 1, color);
                span(s, yb + dy, xl - hx, xr + hx + 1, color);
            }
        } else if (dy == ry) {
            span(s, yt - dy, xl - hx, xr + hx + 1, color);
            span(s, yb + dy, xl - hx, xr + hx + 1, color);
        } else {
            int in = min_i(next + 1, hx);
            span(s, yt - dy, xl - hx, xl - in + 1, color);
            span(s, yt - dy, xr + in, xr + hx + 1, color);
            span(s, yb + dy, xl - hx, xl - in + 1, color);
            span(s, yb + dy, xr + in, xr + hx + 1, color);
        }
        hx = next;
    }
    if (filled) {
        box(s, x, yt, x + w, yb + 1, color);
    } else {
        box(s, x, yt + 1, x + 1, yb, color);
        box(s, x + w - 1, yt + 1, x + w, yb, color);
    }
}

static void round_box(GfxSurface *s, int x, int y, int w, int h, int r,
                      uint8_t color, bool filled) {
    r = min_i(max_i(r, 0), GFX_MAX_RADIUS);
    r = min_i(r, (min_i(w, h) - 1) / 2);
    rounded(s, x, y, w, h, r, r, color, filled);
}

void gfx_round(GfxSurface *s, int x, int y, int w, int h, int radius, uint8_t color) {
    round_box(s, x, y, w, h, radius, color, false);
}

void gfx_round_fill(GfxSurface *s, int x, int y, int w, int h, int radius, uint8_t color) {
    round_box(s, x, y, w, h, radius, color, true);
}

static void oval(GfxSurface *s, int cx, int cy, int rx, int ry, uint8_t color, bool filled) {
    if (rx < 0 || ry < 0 || rx > GFX_MAX_RADIUS || ry > GFX_MAX_RADIUS) return;
    rounded(s, cx - rx, cy - ry, 2 * rx + 1, 2 * ry + 1, rx, ry, color, filled);
}

void gfx_ellipse(GfxSurface *s, int cx, int cy, int rx, int ry, uint8_t color) {
    oval(s, cx, cy, rx, ry, color, false);
}

void gfx_ellipse_fill(GfxSurface *s, int cx, int cy, int rx, int ry, uint8_t color) {
    oval(s, cx, cy, rx, ry, color, true);
}

/* ---- polygons ---- */

/* The rows between the edges, even-odd. What the rounding leaves out at
 * the sides is the outline, drawn after. */
static void poly_inside(GfxSurface *s, const GfxPoint *p, unsigned n, uint8_t color) {
    int x0 = p[0].x, x1 = p[0].x, y0 = p[0].y, y1 = p[0].y;
    for (unsigned i = 1; i < n; i++) {
        x0 = min_i(x0, p[i].x); x1 = max_i(x1, p[i].x);
        y0 = min_i(y0, p[i].y); y1 = max_i(y1, p[i].y);
    }
    x1++; y1++;
    if (!clip_box(s, &x0, &y0, &x1, &y1)) return;
    mark(s, x0, y0, x1, y1);
    s->cost += (uint32_t)(y1 - y0) * n;

    for (int y = y0; y < y1; y++) {
        /* Each edge's crossing: the pixels at and right of it from lo, at
         * and left of it up to hi. */
        int lo[GFX_MAX_POINTS], hi[GFX_MAX_POINTS];
        unsigned c = 0;
        for (unsigned i = 0; i < n; i++) {
            GfxPoint a = p[i], b = p[i + 1 == n ? 0 : i + 1];
            if (a.y > b.y) { GfxPoint t = a; a = b; b = t; }
            if (y < a.y || y >= b.y) continue;
            int64_t num = (int64_t)(y - a.y) * (b.x - a.x);
            int     den = b.y - a.y;
            int     q = (int)(num / den), r = (int)(num % den);
            int     l = a.x + q + (r > 0), h = a.x + q - (r < 0);
            unsigned j = c++;
            for (; j > 0 && lo[j - 1] + hi[j - 1] > l + h; j--) {
                lo[j] = lo[j - 1];
                hi[j] = hi[j - 1];
            }
            lo[j] = l;
            hi[j] = h;
        }
        for (unsigned i = 0; i + 1 < c; i += 2) span(s, y, lo[i], hi[i + 1] + 1, color);
    }
}

void gfx_poly(GfxSurface *s, const GfxPoint *p, unsigned count, int kind, uint8_t color) {
    if (count > GFX_MAX_POINTS) count = GFX_MAX_POINTS;
    if (!count) return;
    if (count == 1) { gfx_pixel(s, p[0].x, p[0].y, color); return; }
    if (kind == GFX_POLY_FILLED && count > 2) poly_inside(s, p, count, color);
    for (unsigned i = 0; i + 1 < count; i++)
        gfx_line(s, p[i].x, p[i].y, p[i + 1].x, p[i + 1].y, color);
    if (kind != GFX_POLY_OPEN && count > 2)
        gfx_line(s, p[count - 1].x, p[count - 1].y, p[0].x, p[0].y, color);
}

/* ---- text ---- */

/* A glyph's eight rows are worked on together, a byte each, the top one
 * lowest: a row's neighbours are a shift by 8 away, a pixel's by 1. */
#define EACH_ROW 0x0101010101010101u

/* One quarter of every pixel of a glyph p, for the glyph at twice the size:
 * the quarter towards the rows v and towards the pixels beside. `v2` is the
 * rows the other way; `out` holds a row's neighbours on the quarter's side, and
 * `in` those on the other. A staircase gets its steps filled and its corners
 * cut, and comes out as a slope; square corners and crossings stay. */
#define QUARTER(quarter, p, v, v2, out, in)                                      \
    do {                                                                         \
        uint64_t turn = ~((v) ^ out(p)) & ((v) ^ (v2)) & (out(p) ^ in(p));       \
        quarter = ((p) & ~(turn & ~(v) & (in(v) | out(v2)))) |                   \
                  (~(p) & turn & (v) & ~out(v));                                 \
    } while (0)
#define ON_LEFT(rows)  ((rows) >> 1 & 0x7Fu * EACH_ROW)
#define ON_RIGHT(rows) ((rows) << 1 & 0xFEu * EACH_ROW)

/* The bits of l and r in turn, l's first. */
static uint16_t alternate(unsigned l, unsigned r) {
    uint32_t v = l << 16 | r;                              /* both at once */
    v = (v | v << 4) & 0x0F0F0F0Fu;
    v = (v | v << 2) & 0x33333333u;
    v = (v | v << 1) & 0x55555555u;
    return (uint16_t)(v >> 15 | v);
}

static void smooth(const uint8_t g[GFX_FONT_HEIGHT], uint16_t rows[2 * GFX_FONT_HEIGHT]) {
    uint64_t p = 0;
    for (int r = 0; r < GFX_FONT_HEIGHT; r++) p |= (uint64_t)g[r] << (8 * r);
    for (int half = 0; half < 2; half++) {
        uint64_t v = half ? p >> 8 : p << 8, v2 = half ? p << 8 : p >> 8, left, right;
        QUARTER(left, p, v, v2, ON_LEFT, ON_RIGHT);
        QUARTER(right, p, v, v2, ON_RIGHT, ON_LEFT);
        for (int r = 0; r < GFX_FONT_HEIGHT; r++, left >>= 8, right >>= 8)
            rows[2 * r + half] = alternate((unsigned)left & 0xFFu, (unsigned)right & 0xFFu);
    }
}

/* A glyph on a 1-bit surface, a pixel a bit: rows of up to 16, the leftmost in
 * the high bit. A row covers three bytes at most. */
static void letter_1bit(GfxSurface *s, int x, int y, const uint16_t *bits, int rows, uint8_t color) {
    unsigned show = 0xFFFFu, sh = (unsigned)x & 7u;        /* the columns in the clip rectangle */
    if (s->clip.x0 > x) show &= 0xFFFFu >> (s->clip.x0 - x);
    if (s->clip.x1 < x + 16) show &= 0xFFFFu << (x + 16 - s->clip.x1);
    int r = max_i(0, s->clip.y0 - y), last = min_i(rows, s->clip.y1 - y);
    if (r >= last) return;
    uint8_t *d = row_at(s, y + r);
    int      b = (x - (int)sh) / 8;                        /* before the row, if x is: nothing shows there */
    uint8_t  ink = color ? 0xFF : 0;
    for (; r < last; r++, d += s->stride) {
        uint32_t v = (uint32_t)(bits[r] & show) << 8 >> sh;
        uint8_t  m = (uint8_t)(v >> 16);
        if (m) d[b] = (uint8_t)((d[b] & ~m) | (ink & m));
        m = (uint8_t)(v >> 8);
        if (m) d[b + 1] = (uint8_t)((d[b + 1] & ~m) | (ink & m));
        m = (uint8_t)v;
        if (m) d[b + 2] = (uint8_t)((d[b + 2] & ~m) | (ink & m));
    }
    s->cost += (uint32_t)rows;
}

int gfx_text(GfxSurface *s, int x, int y, const char *text, unsigned count,
             int font, int scale, uint8_t fg, uint8_t bg, bool opaque) {
    if (scale < 1) scale = 1;
    if (scale > GFX_MAX_SCALE) scale = GFX_MAX_SCALE;
    int end = x + gfx_text_width(text, count, font, scale);
    int bottom = y + GFX_FONT_HEIGHT * scale;
    mark(s, x, y, end, bottom);
    if (opaque) box(s, x, y, end, bottom, bg);
    s->cost += count * 4u;
    if (y >= s->clip.y1 || bottom <= s->clip.y0) return end;

    int fine = scale % 2 == 0, rows = fine ? 2 * GFX_FONT_HEIGHT : GFX_FONT_HEIGHT;
    int dot = fine ? scale / 2 : scale;

    for (unsigned i = 0; i < count; i++) {
        int w;
        const uint8_t *g = gfx_font_glyph(font, (unsigned char)text[i], &w);
        if (x < s->clip.x1 && x + w * scale > s->clip.x0) {
            uint16_t big[2 * GFX_FONT_HEIGHT];
            if (fine) smooth(g, big);
            else for (int r = 0; r < rows; r++) big[r] = (uint16_t)(g[r] << 8);
            if (dot == 1 && s->format == GFX_1BIT) {
                letter_1bit(s, x, y, big, rows, fg);
                x += w * scale;
                continue;
            }
            for (int r = 0; r < rows; r++) {
                unsigned bits = big[r];
                for (int c = 0; bits & 0xFFFF; ) {    /* each run of ink */
                    int from;
                    while (!(bits & 0x8000)) { bits <<= 1; c++; }
                    from = c;
                    while (bits & 0x8000) { bits <<= 1; c++; }
                    box(s, x + from * dot, y + r * dot,
                        x + c * dot, y + (r + 1) * dot, fg);
                }
            }
        }
        x += w * scale;
    }
    return end;
}

/* ---- stamps ---- */

/* Eight pixels of a 1-bit row from pixel `at`, reading only bytes lo..hi:
 * the edges' missing pixels come out 0 and are masked off by the caller. */
static uint8_t eight(const uint8_t *row, int at, int lo, int hi) {
    int b = at >> 3, sh = at & 7;
    unsigned v = (b >= lo && b <= hi) ? (unsigned)row[b] << 8 : 0u;
    if (sh && b + 1 >= lo && b + 1 <= hi) v |= row[b + 1];
    return (uint8_t)(v >> (8 - sh));
}

static void stamp_1_to_1(uint8_t *d, int dx, const uint8_t *src, int sx, int w,
                         int mode, uint8_t fg, uint8_t bg, uint8_t key) {
    int lo = sx >> 3, hi = (sx + w - 1) >> 3;
    for (int b = dx >> 3; b <= (dx + w - 1) >> 3; b++) {
        uint8_t m = bits_in(b, dx, dx + w);
        uint8_t v = eight(src, sx + b * 8 - dx, lo, hi);
        switch (mode) {
        case GFX_KEYED:  m &= key ? (uint8_t)~v : v; v = key ? 0 : 0xFF; break;
        case GFX_MASK:   m &= v; v = fg ? 0xFF : 0; break;
        case GFX_OPAQUE: v = (uint8_t)((fg ? v : 0) | (bg ? ~v : 0)); break;
        case GFX_OR:     v |= d[b]; break;
        case GFX_AND:    v &= d[b]; break;
        case GFX_XOR:    v ^= d[b]; break;
        default: break;                                    /* GFX_COPY */
        }
        d[b] = (uint8_t)((d[b] & ~m) | (v & m));
    }
}

static void stamp_1_to_8(uint8_t *d, const uint8_t *src, int sx, int w,
                         int mode, uint8_t fg, uint8_t bg) {
    for (int i = 0; i < w; i++, sx++) {
        if ((src[sx >> 3] << (sx & 7)) & 0x80) d[i] = fg;
        else if (mode == GFX_OPAQUE) d[i] = bg;
    }
}

static void stamp_8_to_8(uint8_t *d, const uint8_t *src, int w, int mode, uint8_t key) {
    switch (mode) {
    case GFX_KEYED: for (int i = 0; i < w; i++) if (src[i] != key) d[i] = src[i]; break;
    case GFX_OR:    for (int i = 0; i < w; i++) d[i] |= src[i]; break;
    case GFX_AND:   for (int i = 0; i < w; i++) d[i] &= src[i]; break;
    case GFX_XOR:   for (int i = 0; i < w; i++) d[i] ^= src[i]; break;
    default:        memmove(d, src, (size_t)w); break;     /* GFX_COPY */
    }
}

bool gfx_stamp(GfxSurface *s, int x, int y, const GfxImage *src,
               int sx, int sy, int w, int h, int mode,
               uint8_t fg, uint8_t bg, uint8_t key) {
    bool one = src->format == GFX_1BIT;
    if (mode < 0 || mode >= GFX_MODE_COUNT) return false;
    if (!one && src->format != GFX_8BIT) return false;
    if (mode == GFX_MASK || mode == GFX_OPAQUE) {
        if (!one) return false;
    } else if (src->format != s->format) {
        return false;
    }

    /* To the image, then to the clip rectangle. */
    if (sx < 0) { x -= sx; w += sx; sx = 0; }
    if (sy < 0) { y -= sy; h += sy; sy = 0; }
    w = min_i(w, src->width - sx);
    h = min_i(h, src->height - sy);
    if (w <= 0 || h <= 0) return true;
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (!clip_box(s, &x0, &y0, &x1, &y1)) return true;
    sx += x0 - x;
    sy += y0 - y;
    w = x1 - x0;

    mark(s, x0, y0, x1, y1);
    const uint8_t *from = src->pixels + (size_t)sy * src->stride;
    for (y = y0; y < y1; y++, from += src->stride) {
        uint8_t *d = row_at(s, y);
        if (s->format == GFX_1BIT) stamp_1_to_1(d, x0, from, sx, w, mode, fg, bg, key);
        else if (one)              stamp_1_to_8(d + x0, from, sx, w, mode, fg, bg);
        else                       stamp_8_to_8(d + x0, from + sx, w, mode, key);
        s->cost += (uint32_t)w / (mode == GFX_COPY ? 8u : 2u) + 2u;
    }
    return true;
}
