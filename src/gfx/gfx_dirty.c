/* ============================================================
 *  gfx_dirty.c — the short list of rectangles that changed
 *  See gfx/gfx.h. Public domain (CC0). No warranty.
 * ============================================================ */

#include "gfx/gfx.h"

static int32_t area(GfxRect r) {
    return (int32_t)(r.x1 - r.x0) * (r.y1 - r.y0);
}

static GfxRect join(GfxRect a, GfxRect b) {
    if (b.x0 < a.x0) a.x0 = b.x0;
    if (b.y0 < a.y0) a.y0 = b.y0;
    if (b.x1 > a.x1) a.x1 = b.x1;
    if (b.y1 > a.y1) a.y1 = b.y1;
    return a;
}

/* Pixels sent for nothing if the two were one. Negative: they overlap. */
static int32_t waste(GfxRect a, GfxRect b) {
    return area(join(a, b)) - area(a) - area(b);
}

void gfx_dirty_add(GfxDirty *d, GfxRect r) {
    if (r.x0 >= r.x1 || r.y0 >= r.y1) return;
    for (;;) {
        unsigned best = 0;
        int32_t  least = INT32_MAX;
        for (unsigned i = 0; i < d->count; i++) {
            int32_t w = waste(d->r[i], r);
            if (w < least) { least = w; best = i; }
        }
        if (least <= GFX_DIRTY_SLACK) {
            /* Joined, it may now be worth joining to another. */
            r = join(d->r[best], r);
            d->r[best] = d->r[--d->count];
            continue;
        }
        if (d->count < GFX_DIRTY_MAX) {
            d->r[d->count++] = r;
            return;
        }
        /* Full: the cheapest pair of all, r among them. */
        unsigned a = best, b = GFX_DIRTY_MAX;
        for (unsigned i = 0; i < d->count; i++) {
            for (unsigned j = i + 1; j < d->count; j++) {
                int32_t w = waste(d->r[i], d->r[j]);
                if (w < least) { least = w; a = i; b = j; }
            }
        }
        if (b == GFX_DIRTY_MAX) {
            r = join(d->r[a], r);
            d->r[a] = d->r[--d->count];
        } else {
            GfxRect both = join(d->r[a], d->r[b]);
            d->r[a] = r;                      /* r takes one's place */
            d->r[b] = d->r[--d->count];       /* b > a: a stays put */
            r = both;                         /* and the pair is placed next */
        }
    }
}

uint32_t gfx_dirty_area(const GfxDirty *d) {
    uint32_t sum = 0;
    for (unsigned i = 0; i < d->count; i++) sum += (uint32_t)area(d->r[i]);
    return sum;
}
