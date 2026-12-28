/* ============================================================
 *  panel_st7789.c — a 240x320 colour panel on SPI
 *  See gfx/panel_st7789.h. Public domain (CC0). No warranty.
 * ============================================================ */

#include "gfx/panel_st7789.h"

#include <string.h>

enum { WIDE = 240, TALL = 320 };

enum {
    SLEEP_OUT  = 0x11, NORMAL     = 0x13, INVERT_ON = 0x21, DISPLAY_ON = 0x29,
    COLUMNS    = 0x2A, ROWS       = 0x2B, PIXELS    = 0x2C, ACCESS     = 0x36,
    PIXEL_BITS = 0x3A
};

/* How the picture is turned: which way rows and columns run, and whether
 * they're swapped (bits 7, 6 and 5 of ACCESS). */
static const uint8_t k_access[4] = { 0x00, 0x60, 0xC0, 0xA0 };

/* The bus's end of a piece and the making of the next one can come in either
 * order; whoever is second goes on. */
enum { WORKING, WAITING, GONE };

/* 0xRRGGBB as 5, 6 and 5 bits, the high byte first in memory. */
static uint16_t wire(uint32_t c) {
    uint16_t v;
    uint8_t  b[2] = { (uint8_t)((c >> 16 & 0xF8) | (c >> 13 & 0x07)),
                      (uint8_t)((c >> 5 & 0xE0) | (c >> 3 & 0x1F)) };
    memcpy(&v, b, 2);
    return v;
}

static void command(St7789 *p, uint8_t c, const uint8_t *data, unsigned n) {
    p->bus->command(p->ctx, c, data, n);
}

bool st7789_init(St7789 *p, const St7789Bus *bus, void *ctx, unsigned turns,
                 unsigned format, uint8_t *work, uint32_t work_bytes) {
    static const uint8_t k_16_bits = 0x55;
    if (!bus || !bus->command || !bus->send || !bus->reset || !bus->wait_ms ||
        turns > 3 || (format != GFX_1BIT && format != GFX_8BIT) || !work || work_bytes < 8) return false;
    memset(p, 0, sizeof *p);
    p->bus = bus;
    p->ctx = ctx;
    p->turns = (uint8_t)turns;
    p->format = (uint8_t)format;
    p->width  = turns & 1u ? TALL : WIDE;
    p->height = turns & 1u ? WIDE : TALL;
    p->piece_bytes = work_bytes / 8u * 4u;               /* halves, of whole pixels */
    p->piece[0] = work;
    p->piece[1] = work + p->piece_bytes;
    atomic_init(&p->phase, WAITING);
    st7789_ink(p, 0x000000, 0xFFFFFF);

    if (bus->backlight) bus->backlight(ctx, false);
    bus->reset(ctx, true);
    bus->wait_ms(ctx, 10);
    bus->reset(ctx, false);
    bus->wait_ms(ctx, 120);                              /* before it can leave sleep */
    command(p, SLEEP_OUT, NULL, 0);
    bus->wait_ms(ctx, 120);                              /* its supplies settle */
    command(p, PIXEL_BITS, &k_16_bits, 1);
    command(p, ACCESS, &k_access[turns], 1);
    command(p, INVERT_ON, NULL, 0);                      /* an IPS panel's colours, the right way */
    command(p, NORMAL, NULL, 0);
    return true;
}

void st7789_info(const St7789 *p, DisplayInfo *info) {
    *info = (DisplayInfo){ .width = p->width, .height = p->height, .format = p->format,
                           .align_x = 1, .align_y = 1 };
}

void st7789_ink(St7789 *p, uint32_t ink, uint32_t paper) {
    if (p->format != GFX_1BIT) return;
    for (unsigned i = 0; i < 64; i++)                    /* four pixels for each four bits */
        p->rgb[i] = wire(i / 4u >> (3u - i % 4u) & 1u ? ink : paper);
}

static void palette(void *ctx, const uint32_t *rgb) {
    St7789 *p = ctx;
    if (p->format != GFX_8BIT) return;
    for (unsigned i = 0; i < 256; i++) p->rgb[i] = wire(rgb[i]);
}

/* ---- sending ---- */

static void window(St7789 *p) {
    int x1 = p->r.x1 - 1, y1 = p->r.y1 - 1;
    uint8_t x[4] = { (uint8_t)(p->r.x0 >> 8), (uint8_t)p->r.x0, (uint8_t)(x1 >> 8), (uint8_t)x1 };
    uint8_t y[4] = { (uint8_t)(p->r.y0 >> 8), (uint8_t)p->r.y0, (uint8_t)(y1 >> 8), (uint8_t)y1 };
    command(p, COLUMNS, x, 4);
    command(p, ROWS, y, 4);
    command(p, PIXELS, NULL, 0);
}

/* The pixels x to stop of a 1-bit row, as the wire wants them: four at a
 * time, but for the odd ones at the ends. Returns where the next go. */
static uint8_t *make_bits(const St7789 *p, uint8_t *to, const uint8_t *row, int x, int stop) {
    const uint16_t *four = p->rgb;
    for (; x < stop && (x & 7); x++, to += 2)
        memcpy(to, &four[(row[x >> 3] >> (7 - (x & 7)) & 1) * 60], 2);
    for (row += x >> 3; stop - x >= 8; x += 8, to += 16) {
        unsigned b = *row++;
        memcpy(to, &four[(b >> 4) * 4u], 8);
        memcpy(to + 8, &four[(b & 15u) * 4u], 8);
    }
    for (; x < stop; x++, to += 2)
        memcpy(to, &four[(*row >> (7 - (x & 7)) & 1) * 60], 2);
    return to;
}

/* As much of the rectangle as goes into piece[next]. */
static void make_ready(St7789 *p) {
    uint8_t *to = p->piece[p->next], *end = to + p->piece_bytes;
    while (to < end && p->y < p->r.y1) {
        const uint8_t *row = p->pixels + (uint32_t)p->y * p->stride;
        int n = p->r.x1 - p->x, room = (int)((end - to) / 2);
        if (n > room) n = room;
        int x = p->x, stop = x + n;
        if (p->format == GFX_8BIT)
            for (; x < stop; x++, to += 2) memcpy(to, &p->rgb[row[x]], 2);
        else
            to = make_bits(p, to, row, x, stop);
        p->x = stop;
        if (stop == p->r.x1) { p->x = p->r.x0; p->y++; }
    }
    p->ready = (uint32_t)(to - p->piece[p->next]);
}

static void begin(St7789 *p) {
    p->r = *p->rects++;
    p->x = p->r.x0;
    p->y = p->r.y0;
    window(p);
    make_ready(p);
}

static void finish(St7789 *p) {
    if (!p->lit) {                                       /* there's something to see now */
        p->lit = true;
        command(p, DISPLAY_ON, NULL, 0);
        if (p->bus->backlight) p->bus->backlight(p->ctx, true);
    }
    display_sent(p->display);                            /* the next present may come at once */
}

/* The bus is free: the next piece, the next rectangle, or the end. */
static void go_on(St7789 *p) {
    do {
        if (!p->ready) {
            if (!p->left) { finish(p); return; }
            p->left--;
            begin(p);
        }
        const uint8_t *piece = p->piece[p->next];
        uint32_t       bytes = p->ready;
        p->next ^= 1u;
        atomic_store(&p->phase, WORKING);
        p->bus->send(p->ctx, piece, bytes);
        make_ready(p);                                   /* while that goes out */
    } while (atomic_exchange(&p->phase, WAITING) == GONE);
}

void st7789_sent(St7789 *p) {
    if (atomic_exchange(&p->phase, GONE) == WAITING) go_on(p);
}

static bool present(void *ctx, Display *d, const uint8_t *pixels, uint32_t stride,
                    const GfxRect *changed, unsigned count) {
    St7789 *p = ctx;
    if (d->info.width != p->width || d->info.height != p->height || d->info.format != p->format)
        return false;
    p->display = d;
    p->pixels = pixels;
    p->stride = stride;
    p->rects = changed;
    p->left = count;
    p->ready = 0;
    go_on(p);
    return true;
}

const DisplayBackend st7789_backend = { present, palette, NULL };
