/* ============================================================
 *  gfx_list.c — runs a list of drawing commands
 *  See gfx/gfx_list.h for the format, gfx/gfx.h for the contract.
 *
 *  The list may come from a guest: nothing in it is believed.
 *  Each command is copied out before it is checked, so it can't
 *  change in between.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#include "gfx/gfx.h"

#include <string.h>

typedef union {
    GfxCmd        h;
    GfxCmdClear   clear;
    GfxCmdRect    rect;
    GfxCmdPattern pattern;
    GfxCmdRound   round;
    GfxCmdEllipse ellipse;
    GfxCmdLine    line;
    GfxCmdPoly    poly;
    GfxCmdText    text;
    GfxCmdStamp   stamp;
} AnyCmd;

static uint32_t fixed_size(unsigned op) {
    switch (op) {
    case GFX_OP_CLEAR:   return sizeof(GfxCmdClear);
    case GFX_OP_CLIP:
    case GFX_OP_FILL:
    case GFX_OP_INVERT:
    case GFX_OP_RECT:    return sizeof(GfxCmdRect);
    case GFX_OP_PATTERN: return sizeof(GfxCmdPattern);
    case GFX_OP_ROUND:   return sizeof(GfxCmdRound);
    case GFX_OP_ELLIPSE: return sizeof(GfxCmdEllipse);
    case GFX_OP_LINE:    return sizeof(GfxCmdLine);
    case GFX_OP_POLY:    return sizeof(GfxCmdPoly);
    case GFX_OP_TEXT:    return sizeof(GfxCmdText);
    case GFX_OP_STAMP:   return sizeof(GfxCmdStamp);
    default:             return 0;
    }
}

static GfxListResult run_stamp(GfxSurface *s, const GfxCmdStamp *c,
                               GfxResolve resolve, void *ctx) {
    if (c->format != GFX_1BIT && c->format != GFX_8BIT) return GFX_LIST_BAD;
    if (c->mode >= GFX_MODE_COUNT) return GFX_LIST_BAD;
    uint32_t right = (uint32_t)c->sx + c->w;           /* the last column, + 1 */
    if (right > 65535u) return GFX_LIST_BAD;
    if (!c->w || !c->h_) return GFX_LIST_OK;

    /* From the part's first row to the last byte of its last. */
    uint64_t first = c->addr + (uint64_t)c->sy * c->stride;
    uint64_t bytes = (uint64_t)(c->h_ - 1u) * c->stride
                   + (c->format == GFX_8BIT ? right : (right + 7u) / 8u);
    if (first + bytes > 0x100000000ull || bytes > 0xFFFFFFFFull) return GFX_LIST_FAULT;
    GfxImage img = {
        .pixels = resolve ? resolve(ctx, (uint32_t)first, (uint32_t)bytes) : NULL,
        .stride = c->stride,
        .width  = (uint16_t)right,
        .height = c->h_,
        .format = c->format,
    };
    if (!img.pixels) return GFX_LIST_FAULT;
    return gfx_stamp(s, c->x, c->y, &img, c->sx, 0, c->w, c->h_, c->mode,
                     c->fg, c->bg, c->key) ? GFX_LIST_OK : GFX_LIST_BAD;
}

static GfxListResult run_one(GfxSurface *s, const AnyCmd *c, const uint8_t *more,
                             uint32_t more_bytes, GfxResolve resolve, void *ctx) {
    const GfxCmdRect *r = &c->rect;
    switch (c->h.op) {
    case GFX_OP_CLEAR:  gfx_clear(s, c->clear.color); break;
    case GFX_OP_CLIP:   gfx_clip(s, r->x, r->y, r->w, r->h_); break;
    case GFX_OP_FILL:   gfx_fill(s, r->x, r->y, r->w, r->h_, r->color); break;
    case GFX_OP_INVERT: gfx_invert(s, r->x, r->y, r->w, r->h_, r->color); break;
    case GFX_OP_RECT:   gfx_rect(s, r->x, r->y, r->w, r->h_, r->color); break;
    case GFX_OP_PATTERN:
        gfx_pattern(s, c->pattern.x, c->pattern.y, c->pattern.w, c->pattern.h_,
                    c->pattern.rows, c->pattern.fg, c->pattern.bg);
        break;
    case GFX_OP_ROUND:
        (c->round.filled ? gfx_round_fill : gfx_round)(
            s, c->round.x, c->round.y, c->round.w, c->round.h_,
            c->round.radius, c->round.color);
        break;
    case GFX_OP_ELLIPSE:
        if (c->ellipse.rx > GFX_MAX_RADIUS || c->ellipse.ry > GFX_MAX_RADIUS)
            return GFX_LIST_BAD;
        (c->ellipse.filled ? gfx_ellipse_fill : gfx_ellipse)(
            s, c->ellipse.cx, c->ellipse.cy, c->ellipse.rx, c->ellipse.ry,
            c->ellipse.color);
        break;
    case GFX_OP_LINE:
        gfx_line(s, c->line.x0, c->line.y0, c->line.x1, c->line.y1, c->line.color);
        break;
    case GFX_OP_POLY: {
        GfxPoint p[GFX_MAX_POINTS];
        uint32_t n = c->poly.count;
        if (n > GFX_MAX_POINTS || n * sizeof p[0] > more_bytes) return GFX_LIST_BAD;
        if (c->poly.kind > GFX_POLY_FILLED) return GFX_LIST_BAD;
        memcpy(p, more, n * sizeof p[0]);
        gfx_poly(s, p, n, c->poly.kind, c->poly.color);
        break;
    }
    case GFX_OP_TEXT: {
        char     t[GFX_MAX_TEXT];
        uint32_t n = c->text.count;
        if (n > GFX_MAX_TEXT || n > more_bytes) return GFX_LIST_BAD;
        if (c->text.font >= GFX_FONT_COUNT) return GFX_LIST_BAD;
        if (c->text.scale < 1 || c->text.scale > GFX_MAX_SCALE) return GFX_LIST_BAD;
        memcpy(t, more, n);
        gfx_text(s, c->text.x, c->text.y, t, n, c->text.font, c->text.scale,
                 c->text.fg, c->text.bg, c->text.opaque != 0);
        break;
    }
    case GFX_OP_STAMP:
        return run_stamp(s, &c->stamp, resolve, ctx);
    default:
        return GFX_LIST_BAD;
    }
    return GFX_LIST_OK;
}

GfxListResult gfx_list_run(GfxSurface *s, const void *list, uint32_t bytes,
                           uint32_t max_cost, GfxResolve resolve, void *ctx,
                           uint32_t *done) {
    const uint8_t *p = list;
    uint32_t       at = 0;
    GfxListResult  r = GFX_LIST_OK;
    s->cost = 0;
    while (at < bytes) {
        AnyCmd   c;
        uint32_t left = bytes - at, fixed;
        r = GFX_LIST_BAD;
        if (left < sizeof c.h) break;
        memset(&c, 0, sizeof c);
        memcpy(&c.h, p + at, sizeof c.h);
        uint32_t len = c.h.bytes;
        fixed = fixed_size(c.h.op);
        if (!fixed || len < fixed || len > left || (len & 3u)) break;
        memcpy((uint8_t *)&c + sizeof c.h, p + at + sizeof c.h, fixed - sizeof c.h);
        r = run_one(s, &c, p + at + fixed, len - fixed, resolve, ctx);
        if (r != GFX_LIST_OK) break;
        at += len;
        s->cost += 16u;
        if (max_cost && s->cost >= max_cost) break;
    }
    if (done) *done = at;
    return r;
}
