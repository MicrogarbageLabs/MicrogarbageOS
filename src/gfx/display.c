/* ============================================================
 *  display.c — buffers, what changed, and the panel behind them
 *  See gfx/display.h for the public contract.
 *
 *  With two buffers, what holds between frames:
 *    - the front buffer is what the panel shows;
 *    - the back buffer is the front, except in `dirty`, and in `shown`
 *      until the copy after a swap has been made (`behind`).
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#include "gfx/display.h"

#include <string.h>

/* Compared in tiles this size when looking for what really changed.
 * 16 wide is whole bytes in either format. */
#define TILE_W 16
#define TILE_H 8

static uint32_t buffer_bytes(const Display *d) {
    return d->surface.stride * d->info.height;
}

static GfxRect everything(const Display *d) {
    return (GfxRect){ 0, 0, (int16_t)d->info.width, (int16_t)d->info.height };
}

/* The bytes of a row that hold pixels x0..x1. */
static void row_bytes(const Display *d, int x0, int x1, uint32_t *from, uint32_t *n) {
    if (d->info.format == GFX_8BIT) {
        *from = (uint32_t)x0;
        *n = (uint32_t)(x1 - x0);
    } else {
        *from = (uint32_t)x0 / 8u;
        *n = ((uint32_t)x1 + 7u) / 8u - *from;
    }
}

bool display_init(Display *d, const DisplayInfo *info,
                  const DisplayBackend *backend, void *ctx,
                  void *buffer0, void *buffer1) {
    if (!d || !info || !backend || !backend->present || !buffer0) return false;
    memset(d, 0, sizeof *d);
    if (!gfx_surface_init(&d->surface, buffer0, info->width, info->height, info->format))
        return false;
    if (info->grey > 8 || (info->grey && info->format != GFX_8BIT)) return false;
    d->info = *info;
    d->surface.grey = info->grey != 0;
    if (!d->info.align_x) d->info.align_x = 1;
    if (!d->info.align_y) d->info.align_y = 1;
    d->backend = backend;
    d->ctx = ctx;
    d->buffer[0] = buffer0;
    d->buffer[1] = buffer1;
    d->surface.dirty = &d->dirty;
    atomic_init(&d->sending, false);
    atomic_init(&d->copying, false);
    memset(buffer0, 0, buffer_bytes(d));
    if (buffer1) memset(buffer1, 0, buffer_bytes(d));
    d->whole = true;
    display_default_palette(d);
    return true;
}

void display_sent(Display *d)   { atomic_store(&d->sending, false); }
void display_copied(Display *d) { atomic_store(&d->copying, false); }

/* ---- the copy after a swap ---- */

static void copy_by_cpu(const Display *d, uint8_t *to, const uint8_t *from,
                        const GfxDirty *rects) {
    uint32_t stride = d->surface.stride;
    for (unsigned i = 0; i < rects->count; i++) {
        GfxRect  r = rects->r[i];
        uint32_t at, n, rows = (uint32_t)(r.y1 - r.y0);
        row_bytes(d, r.x0, r.x1, &at, &n);
        at += (uint32_t)r.y0 * stride;
        if (r.x0 == 0 && r.x1 == d->info.width) {
            memcpy(to + at, from + at, (size_t)rows * stride);     /* in one go */
            continue;
        }
        for (; rows; rows--, at += stride) memcpy(to + at, from + at, n);
    }
}

static void start_copy(Display *d) {
    d->behind = false;
    d->copying_rects = d->shown;
    /* Most of the screen: one block is quicker than many short rows. */
    uint32_t all = (uint32_t)d->info.width * d->info.height;
    if (gfx_dirty_area(&d->copying_rects) >= all / 4u * 3u) {
        d->copying_rects.count = 1;
        d->copying_rects.r[0] = everything(d);
    }
    d->stats.copied += gfx_dirty_area(&d->copying_rects);

    uint8_t *to = d->buffer[d->back], *from = d->buffer[d->back ^ 1u];
    if (d->backend->copy) {
        atomic_store(&d->copying, true);
        if (d->backend->copy(d->ctx, d, to, from, d->surface.stride,
                             d->copying_rects.r, d->copying_rects.count)) return;
        atomic_store(&d->copying, false);
    }
    copy_by_cpu(d, to, from, &d->copying_rects);
}

GfxSurface *display_draw(Display *d) {
    /* While it's sent, the only buffer is in use; so is the back one if the
     * panel shows it until the flip. Otherwise only the front one is, and
     * copying from it is no harm. */
    if (atomic_load(&d->sending) &&
        (!d->buffer[1] || (d->info.flags & DISPLAY_SCANOUT))) return NULL;
    if (d->behind) start_copy(d);
    return atomic_load(&d->copying) ? NULL : &d->surface;
}

/* ---- present ---- */

/* Keep what differs between the buffers, tile by tile. */
static void keep_differences(const Display *d, GfxDirty *dirty) {
    GfxDirty old = *dirty;
    const uint8_t *a = d->buffer[0], *b = d->buffer[1];
    uint32_t stride = d->surface.stride;
    dirty->count = 0;
    for (unsigned i = 0; i < old.count; i++) {
        GfxRect r = old.r[i];
        for (int y = r.y0; y < r.y1; ) {
            int next_y = (y / TILE_H + 1) * TILE_H;
            if (next_y > r.y1) next_y = r.y1;
            int from = -1, x = r.x0;                 /* a run of changed tiles */
            while (x < r.x1) {
                int next_x = (x / TILE_W + 1) * TILE_W;
                if (next_x > r.x1) next_x = r.x1;
                uint32_t at, n;
                row_bytes(d, x, next_x, &at, &n);
                at += (uint32_t)y * stride;
                bool same = true;
                for (int j = y; same && j < next_y; j++, at += stride)
                    same = memcmp(a + at, b + at, n) == 0;
                if (!same && from < 0) from = x;
                if (same && from >= 0) {
                    gfx_dirty_add(dirty, (GfxRect){ (int16_t)from, (int16_t)y,
                                                    (int16_t)x, (int16_t)next_y });
                    from = -1;
                }
                x = next_x;
            }
            if (from >= 0)
                gfx_dirty_add(dirty, (GfxRect){ (int16_t)from, (int16_t)y,
                                                r.x1, (int16_t)next_y });
            y = next_y;
        }
    }
}

/* Out to the panel's alignment. */
static void widen(const Display *d, GfxDirty *dirty) {
    int ax = d->info.align_x, ay = d->info.align_y;
    if (ax == 1 && ay == 1) return;
    GfxDirty old = *dirty;
    dirty->count = 0;
    for (unsigned i = 0; i < old.count; i++) {
        int x0 = old.r[i].x0 / ax * ax, x1 = (old.r[i].x1 + ax - 1) / ax * ax;
        int y0 = old.r[i].y0 / ay * ay, y1 = (old.r[i].y1 + ay - 1) / ay * ay;
        if (x1 > d->info.width)  x1 = d->info.width;
        if (y1 > d->info.height) y1 = d->info.height;
        gfx_dirty_add(dirty, (GfxRect){ (int16_t)x0, (int16_t)y0,
                                        (int16_t)x1, (int16_t)y1 });
    }
}

DisplayResult display_present(Display *d, unsigned flags) {
    if (atomic_load(&d->sending) || !display_draw(d)) return DISPLAY_BUSY;

    bool two = d->buffer[1] != NULL;
    if (d->new_palette) {
        if (d->backend->palette) d->backend->palette(d->ctx, d->palette);
        d->new_palette = false;
        if (!(d->info.flags & DISPLAY_HW_PALETTE) && d->info.format == GFX_8BIT)
            d->whole = true;
        else if (!d->dirty.count)
            gfx_dirty_add(&d->dirty, (GfxRect){ 0, 0, 1, 1 });   /* so it's presented */
    } else if (two && !d->whole && !(d->info.flags & DISPLAY_SCANOUT)) {
        keep_differences(d, &d->dirty);
    }
    if (d->whole) {
        d->dirty.count = 1;
        d->dirty.r[0] = everything(d);
    }
    if (!d->dirty.count) return DISPLAY_OK;
    widen(d, &d->dirty);

    d->shown = d->dirty;
    d->dirty.count = 0;
    d->whole = false;
    d->stats.frames++;
    d->stats.sent += gfx_dirty_area(&d->shown);

    const uint8_t *pixels = d->buffer[d->back];
    if (two) {
        d->back ^= 1u;
        d->surface.pixels = d->buffer[d->back];
        if (flags & GFX_PRESENT_REDRAW) d->dirty = d->shown;     /* not copied: it differs */
        else                            d->behind = true;
    }
    atomic_store(&d->sending, true);
    if (!d->backend->present(d->ctx, d, pixels, d->surface.stride,
                             d->shown.r, d->shown.count)) {
        atomic_store(&d->sending, false);
        d->whole = true;
        return DISPLAY_FAILED;
    }
    return DISPLAY_OK;
}

/* ---- colours ---- */

bool display_palette(Display *d, const uint32_t *rgb, unsigned first, unsigned count) {
    if (d->info.grey || first > 256u || count > 256u - first) return false;
    for (unsigned i = 0; i < count; i++) d->palette[first + i] = rgb[i] & 0xFFFFFFu;
    if (count) d->new_palette = true;
    return true;
}

void display_default_palette(Display *d) {
    static const uint32_t k_sixteen[16] = {
        0x000000, 0xCD0000, 0x00CD00, 0xCDCD00, 0x0000EE, 0xCD00CD, 0x00CDCD, 0xE5E5E5,
        0x7F7F7F, 0xFF0000, 0x00FF00, 0xFFFF00, 0x5C5CFF, 0xFF00FF, 0x00FFFF, 0xFFFFFF,
    };
    if (d->info.grey) {
        unsigned top = (1u << d->info.grey) - 1u;                   /* the lightest */
        for (unsigned i = 0; i < 256; i++)
            d->palette[i] = (i * top + 127u) / 255u * 255u / top * 0x010101u;
        d->new_palette = true;
        return;
    }
    memcpy(d->palette, k_sixteen, sizeof k_sixteen);
    for (unsigned i = 0; i < 216; i++) {
        unsigned r = i / 36, g = i / 6 % 6, b = i % 6;
        d->palette[16 + i] = (r ? 55u + 40u * r : 0u) << 16 |
                             (g ? 55u + 40u * g : 0u) << 8 | (b ? 55u + 40u * b : 0u);
    }
    for (unsigned i = 0; i < 24; i++) d->palette[232 + i] = (8u + 10u * i) * 0x010101u;
    d->new_palette = true;
}

bool display_reset(Display *d) {
    GfxSurface *s = display_draw(d);
    if (!s) return false;
    gfx_unclip(s);
    gfx_clear(s, 0);
    display_default_palette(d);
    return true;
}
