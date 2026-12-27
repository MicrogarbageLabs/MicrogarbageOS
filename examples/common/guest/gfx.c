/* ============================================================
 *  gfx.c — draw on the pixel display from a guest
 *  See gfx.h. Builds lists of commands (gfx/gfx_list.h) and sends
 *  them. Public domain (CC0). No warranty.
 * ============================================================ */

#include "gfx.h"
#include "gfx/gfx_widths.h"
#include "vm_runtime.h"

#define EAGAIN_ 11

GfxScreenInfo gfx_screen;

/* Enough for the longest command, a polygon of GFX_MAX_POINTS. */
static uint32_t g_list[128];
static unsigned g_used;                /* words */
static int      g_error;               /* the first since the last flush */

/* Calls again after a tick while the panel has the buffer. */
static int wait_for(uint32_t call, uint32_t a0, uint32_t a1) {
    for (;;) {
        int r = (int)_vm_sys2(call, a0, a1);
        if (r != -EAGAIN_) return r;
        _vm_sys1(SYS_SLEEP_TICKS, 1);
    }
}

static void send(void) {
    unsigned at = 0;
    while (at < g_used * 4u) {
        int r = wait_for(SYS_GFX_DRAW, (uint32_t)(uintptr_t)g_list + at, g_used * 4u - at);
        if (r <= 0) {
            if (!g_error) g_error = r ? r : -22;
            break;
        }
        at += (unsigned)r;             /* less than all: the host let others run */
    }
    g_used = 0;
}

/* Room for a command of `bytes`, its header written, the rest zero. */
static void *add(unsigned op, unsigned bytes) {
    unsigned words = (bytes + 3u) / 4u;
    if (g_used + words > sizeof g_list / sizeof g_list[0]) send();
    uint32_t *at = &g_list[g_used];
    g_used += words;
    for (unsigned i = 1; i < words; i++) at[i] = 0;
    at[0] = op | (words * 4u) << 16;
    return at;
}

int gfx_open(void) {
    g_used = 0;
    g_error = 0;
    return wait_for(SYS_GFX_OPEN, (uint32_t)(uintptr_t)&gfx_screen, 0);
}

void gfx_close(void) {
    send();
    _vm_sys0(SYS_GFX_CLOSE);
}

int gfx_flush(void) {
    send();
    int r = g_error;
    g_error = 0;
    return r;
}

int gfx_present(uint32_t flags) {
    int r = gfx_flush();
    int p = wait_for(SYS_GFX_PRESENT, flags, 0);
    return r ? r : p;
}

int gfx_palette(const uint32_t *rgb, unsigned first, unsigned count) {
    return (int)_vm_sys3(SYS_GFX_PALETTE, (uint32_t)(uintptr_t)rgb, first, count);
}

/* ---- the commands ---- */

/* Coordinates are 16-bit in a command: further out is off the screen
 * whichever way. */
static int16_t s16(int v) {
    return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

static void rect(unsigned op, int x, int y, int w, int h, int color) {
    GfxCmdRect *c = add(op, sizeof *c);
    c->x = s16(x); c->y = s16(y); c->w = s16(w); c->h_ = s16(h);
    c->color = (uint8_t)color;
}

void gfx_clip(int x, int y, int w, int h) { rect(GFX_OP_CLIP, x, y, w, h, 0); }
void gfx_unclip(void) { rect(GFX_OP_CLIP, 0, 0, 32767, 32767, 0); }
void gfx_rect(int x, int y, int w, int h, int color) { rect(GFX_OP_RECT, x, y, w, h, color); }
void gfx_fill_rect(int x, int y, int w, int h, int color) { rect(GFX_OP_FILL, x, y, w, h, color); }
void gfx_invert(int x, int y, int w, int h) { rect(GFX_OP_INVERT, x, y, w, h, 0xFF); }
void gfx_pixel(int x, int y, int color) { rect(GFX_OP_FILL, x, y, 1, 1, color); }

void gfx_clear(int color) {
    GfxCmdClear *c = add(GFX_OP_CLEAR, sizeof *c);
    c->color = (uint8_t)color;
}

void gfx_line(int x0, int y0, int x1, int y1, int color) {
    GfxCmdLine *c = add(GFX_OP_LINE, sizeof *c);
    c->x0 = s16(x0); c->y0 = s16(y0); c->x1 = s16(x1); c->y1 = s16(y1);
    c->color = (uint8_t)color;
}

static void round_rect(int x, int y, int w, int h, int radius, int color, int filled) {
    GfxCmdRound *c = add(GFX_OP_ROUND, sizeof *c);
    c->x = s16(x); c->y = s16(y); c->w = s16(w); c->h_ = s16(h);
    c->radius = (uint16_t)(radius < 0 ? 0 : radius > GFX_MAX_RADIUS ? GFX_MAX_RADIUS : radius);
    c->color = (uint8_t)color;
    c->filled = (uint8_t)filled;
}

void gfx_round_rect(int x, int y, int w, int h, int radius, int color) {
    round_rect(x, y, w, h, radius, color, 0);
}

void gfx_fill_round_rect(int x, int y, int w, int h, int radius, int color) {
    round_rect(x, y, w, h, radius, color, 1);
}

static void oval(int cx, int cy, int rx, int ry, int color, int filled) {
    if (rx < 0 || ry < 0 || rx > GFX_MAX_RADIUS || ry > GFX_MAX_RADIUS) return;
    GfxCmdEllipse *c = add(GFX_OP_ELLIPSE, sizeof *c);
    c->cx = s16(cx); c->cy = s16(cy);
    c->rx = (uint16_t)rx; c->ry = (uint16_t)ry;
    c->color = (uint8_t)color;
    c->filled = (uint8_t)filled;
}

void gfx_circle(int cx, int cy, int r, int color) { oval(cx, cy, r, r, color, 0); }
void gfx_fill_circle(int cx, int cy, int r, int color) { oval(cx, cy, r, r, color, 1); }
void gfx_ellipse(int cx, int cy, int rx, int ry, int color) { oval(cx, cy, rx, ry, color, 0); }
void gfx_fill_ellipse(int cx, int cy, int rx, int ry, int color) { oval(cx, cy, rx, ry, color, 1); }

void gfx_pattern(int x, int y, int w, int h, const uint8_t rows[8], int fg, int bg) {
    GfxCmdPattern *c = add(GFX_OP_PATTERN, sizeof *c);
    c->x = s16(x); c->y = s16(y); c->w = s16(w); c->h_ = s16(h);
    c->fg = (uint8_t)fg; c->bg = (uint8_t)bg;
    for (int i = 0; i < 8; i++) c->rows[i] = rows[i];
}

static void poly(const GfxPoint *p, unsigned count, int kind, int color) {
    if (count > GFX_MAX_POINTS) count = GFX_MAX_POINTS;
    if (!count) return;
    GfxCmdPoly *c = add(GFX_OP_POLY, (unsigned)sizeof *c + count * (unsigned)sizeof *p);
    GfxPoint   *to = (GfxPoint *)(c + 1);
    c->count = (uint16_t)count;
    c->kind = (uint8_t)kind;
    c->color = (uint8_t)color;
    for (unsigned i = 0; i < count; i++) to[i] = p[i];
}

void gfx_polyline(const GfxPoint *p, unsigned count, int color) { poly(p, count, GFX_POLY_OPEN, color); }
void gfx_polygon(const GfxPoint *p, unsigned count, int color) { poly(p, count, GFX_POLY_CLOSED, color); }
void gfx_fill_polygon(const GfxPoint *p, unsigned count, int color) { poly(p, count, GFX_POLY_FILLED, color); }

void gfx_place(GfxPoint *out, const GfxPoint *in, unsigned count,
               int32_t cos_q16, int32_t sin_q16, int x, int y) {
    for (unsigned i = 0; i < count; i++) {
        int px = in[i].x, py = in[i].y;
        int64_t rx = (int64_t)px * cos_q16 - (int64_t)py * sin_q16;
        int64_t ry = (int64_t)px * sin_q16 + (int64_t)py * cos_q16;
        out[i].x = s16(x + (int)((rx + 32768) >> 16));
        out[i].y = s16(y + (int)((ry + 32768) >> 16));
    }
}

int gfx_text(int x, int y, const char *text, int font, int scale, int fg, int bg) {
    unsigned left = 0;
    while (text[left]) left++;
    while (left) {
        unsigned n = left > GFX_MAX_TEXT ? GFX_MAX_TEXT : left;
        GfxCmdText *c = add(GFX_OP_TEXT, (unsigned)sizeof *c + n);
        char *to = (char *)(c + 1);
        c->x = s16(x); c->y = s16(y);
        c->count = (uint16_t)n;
        c->font = (uint8_t)font;
        c->scale = (uint8_t)scale;
        c->fg = (uint8_t)fg;
        c->bg = (uint8_t)bg;
        c->opaque = bg >= 0;
        for (unsigned i = 0; i < n; i++) to[i] = text[i];
        x += gfx_widths_sum(text, n, font, scale);
        text += n;
        left -= n;
    }
    return x;
}

int gfx_text_size(const char *text, int font, int scale) {
    unsigned n = 0;
    while (text[n]) n++;
    return gfx_widths_sum(text, n, font, scale);
}

void gfx_stamp(int x, int y, const GfxPicture *pic, int sx, int sy, int w, int h,
               int mode, int fg, int bg, int key) {
    if (sx < 0 || sy < 0 || w <= 0 || h <= 0) return;
    GfxCmdStamp *c = add(GFX_OP_STAMP, sizeof *c);
    c->addr = (uint32_t)(uintptr_t)pic->pixels;
    c->stride = pic->stride;
    c->format = pic->format;
    c->x = s16(x); c->y = s16(y);
    c->sx = (uint16_t)sx; c->sy = (uint16_t)sy;
    c->w = (uint16_t)w; c->h_ = (uint16_t)h;
    c->mode = (uint8_t)mode;
    c->fg = (uint8_t)fg; c->bg = (uint8_t)bg; c->key = (uint8_t)key;
}
