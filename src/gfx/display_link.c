/* ============================================================
 *  display_link.c — a display and a keyboard over a byte stream
 *  See gfx/display_link.h. Public domain (CC0). No warranty.
 * ============================================================ */

#include "gfx/display_link.h"

#include <string.h>

#define MAGIC       "mgdisplay1"
#define MAGIC_BYTES 10
#define HELLO_DATA  (LINK_HELLO_BYTES - LINK_HEADER)
#define OPERATION   129u                 /* the longest: 128 bytes as they are */

static void put16(uint8_t *at, unsigned v) { at[0] = (uint8_t)v; at[1] = (uint8_t)(v >> 8); }
static unsigned get16(const uint8_t *at) { return at[0] | (unsigned)at[1] << 8; }

static void put_header(uint8_t *out, uint8_t type, unsigned n) {
    out[0] = 0xFF;
    out[1] = 'M';
    out[2] = type;
    put16(out + 3, n);
}

unsigned link_packet(uint8_t *out, uint8_t type, const void *payload, unsigned n) {
    put_header(out, type, n);
    if (n) memcpy(out + LINK_HEADER, payload, n);
    return LINK_HEADER + n;
}

unsigned link_hello(uint8_t out[LINK_HELLO_BYTES], const LinkHello *h) {
    uint8_t data[HELLO_DATA] = { 0 };
    memcpy(data, MAGIC, MAGIC_BYTES);
    put16(data + 10, h->width);
    put16(data + 12, h->height);
    data[14] = h->format;
    data[15] = h->grey;
    data[16] = h->letters;
    data[17] = h->uk;
    for (unsigned i = 0; i < LINK_NAME - 1 && h->program[i]; i++) data[18 + i] = (uint8_t)h->program[i];
    return link_packet(out, LINK_HELLO, data, sizeof data);
}

bool link_read_hello(const uint8_t *data, unsigned n, LinkHello *h) {
    if (n != HELLO_DATA || memcmp(data, MAGIC, MAGIC_BYTES) != 0) return false;
    h->width = (uint16_t)get16(data + 10);
    h->height = (uint16_t)get16(data + 12);
    h->format = data[14];
    h->grey = data[15];
    h->letters = data[16];
    h->uk = data[17];
    memcpy(h->program, data + 18, LINK_NAME);
    h->program[LINK_NAME - 1] = 0;
    return true;
}

bool link_read_welcome(const uint8_t *data, unsigned n, DisplayInfo *info) {
    if (n != 6) return false;
    info->width = (uint16_t)get16(data);
    info->height = (uint16_t)get16(data + 2);
    info->format = data[4];
    info->grey = data[5];
    return true;
}

unsigned link_query(uint8_t out[LINK_QUERY_BYTES]) {
    return link_packet(out, LINK_QUERY, MAGIC, MAGIC_BYTES);
}

enum { PORT_FAST = 1, PORT_HAS_SCREEN = 2, PORT_NAME = 5, PORT_BOARD = 13,
       PORT_DATA = LINK_PORT_BYTES - LINK_HEADER };

unsigned link_port(uint8_t out[LINK_PORT_BYTES], const LinkPort *p) {
    uint8_t data[PORT_DATA] = { 0 };
    data[0] = (uint8_t)((p->fast ? PORT_FAST : 0) | (p->screen ? PORT_HAS_SCREEN : 0));
    put16(data + 1, p->bits_per_second & 0xFFFFu);
    put16(data + 3, p->bits_per_second >> 16);
    for (unsigned i = 0; i < sizeof p->name - 1 && p->name[i]; i++) data[PORT_NAME + i] = (uint8_t)p->name[i];
    for (unsigned i = 0; i < sizeof p->board - 1 && p->board[i]; i++) data[PORT_BOARD + i] = (uint8_t)p->board[i];
    return link_packet(out, LINK_PORT, data, sizeof data);
}

bool link_read_port(const uint8_t *data, unsigned n, LinkPort *p) {
    if (n < PORT_DATA) return false;
    p->fast = (data[0] & PORT_FAST) != 0;
    p->screen = (data[0] & PORT_HAS_SCREEN) != 0;
    p->bits_per_second = get16(data + 1) | (uint32_t)get16(data + 3) << 16;
    memcpy(p->name, data + PORT_NAME, sizeof p->name);
    memcpy(p->board, data + PORT_BOARD, sizeof p->board);
    p->name[sizeof p->name - 1] = p->board[sizeof p->board - 1] = 0;
    return true;
}

/* ---- reading ---- */

static bool header_so_far(const uint8_t *h, unsigned n) {
    return (n < 1 || h[0] == 0xFF) && (n < 2 || h[1] == 'M') &&
           (n < 3 || (h[2] >= 'A' && h[2] <= 'Z')) && (n < 5 || get16(h + 3) <= LINK_PAYLOAD);
}

bool link_read(LinkReader *r, uint8_t byte) {
    if (r->at < LINK_HEADER) {
        r->header[r->at++] = byte;
        while (!header_so_far(r->header, r->at)) {      /* look for one from the next byte on */
            memmove(r->header, r->header + 1, --r->at);
            r->skipped++;
        }
        if (r->at < LINK_HEADER) return false;
        r->type = r->header[2];
        r->bytes = (uint16_t)get16(r->header + 3);
    } else {
        r->data[r->at++ - LINK_HEADER] = byte;
    }
    if (r->at < LINK_HEADER + (unsigned)r->bytes) return false;
    r->at = 0;
    return true;
}

/* Whether n bytes could be the start of a packet with the magic in it. */
static bool could_be(const uint8_t *held, unsigned n, uint8_t type, unsigned data) {
    uint8_t want[LINK_HEADER + MAGIC_BYTES];
    put_header(want, type, data);
    memcpy(want + LINK_HEADER, MAGIC, MAGIC_BYTES);
    return memcmp(held, want, n < sizeof want ? n : sizeof want) == 0;
}

unsigned link_listen(LinkListener *l, uint8_t byte, uint8_t out[LINK_HELLO_BYTES],
                     LinkHello *hello, LinkHeard *heard) {
    unsigned n = 0;
    *heard = LINK_HEARD_NOTHING;
    l->held[l->n++] = byte;
    bool query = could_be(l->held, l->n, LINK_QUERY, MAGIC_BYTES);
    if (!query && !could_be(l->held, l->n, LINK_HELLO, HELLO_DATA)) {
        memcpy(out, l->held, n = l->n - 1);              /* neither: 0xFF is only the first byte, */
        l->n = 0;                                        /* so another can only start here */
        if (byte == 0xFF) l->held[l->n++] = byte;
        else              out[n++] = byte;
    } else if (query && l->n == LINK_QUERY_BYTES) {
        l->n = 0;
        *heard = LINK_HEARD_QUERY;
    } else if (l->n == LINK_HELLO_BYTES) {
        l->n = 0;
        if (link_read_hello(l->held + LINK_HEADER, HELLO_DATA, hello)) *heard = LINK_HEARD_HELLO;
    }
    return n;
}

/* ---- the device's end ---- */

void display_link_init(DisplayLink *l, const DisplayInfo *info, uint32_t (*room)(void *ctx),
                       void (*write)(void *ctx, const uint8_t *data, uint32_t bytes), void *ctx) {
    memset(l, 0, sizeof *l);
    l->info = *info;
    l->room = room;
    l->write = write;
    l->ctx = ctx;
    l->welcome = true;
}

void display_link_ended(DisplayLink *l) { l->ended = true; }

static bool present(void *ctx, Display *d, const uint8_t *pixels, uint32_t stride,
                    const GfxRect *changed, unsigned count) {
    DisplayLink *l = ctx;
    l->display = d;
    l->pixels = pixels;
    l->stride = stride;
    l->rects = changed;
    l->count = count;
    l->rect = 0;
    l->in_rect = false;
    return true;
}

/* They're the Display's own, and stay. */
static void palette(void *ctx, const uint32_t *rgb) {
    DisplayLink *l = ctx;
    if (l->info.grey || l->info.format != GFX_8BIT) return;      /* the PC knows those */
    l->colours = rgb;
    l->colour = 0;
}

const DisplayBackend display_link = { present, palette, NULL };

static unsigned same_from(const uint8_t *p, unsigned n) {
    unsigned i = 1;
    if (n > 128) n = 128;
    while (i < n && p[i] == p[0]) i++;
    return i;
}

/* One operation, for the n bytes left of a row (n > 0): *took of them. */
static unsigned squeeze(uint8_t *out, const uint8_t *p, unsigned n, unsigned *took) {
    unsigned same = same_from(p, n), i;
    if (same > 1) {
        out[0] = (uint8_t)(257u - same);
        out[1] = p[0];
        *took = same;
        return 2;
    }
    if (n > 128) n = 128;
    for (i = 1; i < n; i++)                              /* until three alike */
        if (i + 2 < n && p[i] == p[i + 1] && p[i] == p[i + 2]) break;
    out[0] = (uint8_t)(i - 1u);
    memcpy(out + 1, p, i);
    *took = i;
    return i + 1;
}

static void row_bytes(uint8_t format, const GfxRect *r, uint32_t *from, uint32_t *n) {
    if (format == GFX_8BIT) {
        *from = (uint32_t)r->x0;
        *n = (uint32_t)(r->x1 - r->x0);
    } else {
        *from = (uint32_t)r->x0 / 8u;
        *n = ((uint32_t)r->x1 + 7u) / 8u - *from;
    }
}

static unsigned some_pixels(DisplayLink *l, uint8_t *out) {
    const GfxRect *r = &l->rects[l->rect];
    uint32_t from, n;
    unsigned bytes = 0;
    row_bytes(l->info.format, r, &from, &n);
    const uint8_t *row = l->pixels + (uint32_t)l->y * l->stride + from;
    while (l->y < r->y1 && bytes + OPERATION <= LINK_PAYLOAD) {
        unsigned took = n;
        if (l->x == 0 && l->y > r->y0 && memcmp(row, row - l->stride, n) == 0) out[bytes++] = 128;
        else bytes += squeeze(out + bytes, row + l->x, n - l->x, &took);
        l->x += took;
        if (l->x == n) { l->x = 0; l->y++; row += l->stride; }
    }
    if (l->y == r->y1) { l->in_rect = false; l->rect++; }
    return bytes;
}

/* The next packet, or false if there's nothing to say. */
static bool next_packet(DisplayLink *l) {
    uint8_t *data = l->packet + LINK_HEADER, type;
    unsigned n = 0;
    if (l->welcome) {
        l->welcome = false;
        type = LINK_WELCOME;
        put16(data, l->info.width);
        put16(data + 2, l->info.height);
        data[4] = l->info.format;
        data[5] = l->info.grey;
        n = 6;
    } else if (l->colours) {
        type = LINK_COLOURS;
        data[n++] = (uint8_t)l->colour;
        for (; l->colour < 256 && n + 3 <= LINK_PAYLOAD; l->colour++) {
            data[n++] = (uint8_t)(l->colours[l->colour] >> 16);
            data[n++] = (uint8_t)(l->colours[l->colour] >> 8);
            data[n++] = (uint8_t)l->colours[l->colour];
        }
        if (l->colour == 256) l->colours = NULL;
    } else if (l->display && l->rect == l->count) {
        Display *d = l->display;
        type = LINK_SHOW;
        l->display = NULL;
        display_sent(d);
    } else if (l->display && l->in_rect) {
        type = LINK_PIXELS;
        n = some_pixels(l, data);
    } else if (l->display) {
        GfxRect r = l->rects[l->rect];
        type = LINK_RECT;
        if (l->info.format == GFX_1BIT) {
            r.x0 = (int16_t)(r.x0 & ~7);
            r.x1 = (int16_t)((r.x1 + 7) & ~7);
            if (r.x1 > l->info.width) r.x1 = (int16_t)l->info.width;
        }
        put16(data, (unsigned)r.x0);
        put16(data + 2, (unsigned)r.y0);
        put16(data + 4, (unsigned)(r.x1 - r.x0));
        put16(data + 6, (unsigned)(r.y1 - r.y0));
        n = 8;
        l->in_rect = true;
        l->y = r.y0;
        l->x = 0;
    } else if (l->ended) {
        type = LINK_ENDED;
        l->ended = false;
    } else {
        return false;
    }
    put_header(l->packet, type, n);
    l->bytes = LINK_HEADER + n;
    l->sent = 0;
    return true;
}

bool display_link_poll(DisplayLink *l) {
    bool wrote = false;
    for (;;) {
        if (l->sent == l->bytes && !next_packet(l)) return wrote;
        uint32_t room = l->room(l->ctx), n = l->bytes - l->sent;
        if (!room) return wrote;
        if (n > room) n = room;
        l->write(l->ctx, l->packet + l->sent, n);
        l->sent += n;
        wrote = true;
    }
}

/* ---- the PC's end ---- */

void link_view_init(LinkView *v, Display *display) {
    memset(v, 0, sizeof *v);
    v->display = display;
}

static LinkViewResult pixels(LinkView *v, const uint8_t *in, unsigned n) {
    if (!v->in_rect) return LINK_VIEW_BAD;
    GfxSurface *s = display_draw(v->display);
    if (!s) return LINK_VIEW_BUSY;
    uint32_t from, wide;
    row_bytes(s->format, &v->rect, &from, &wide);
    const uint8_t *end = in + n;
    while (in < end) {
        if (v->y >= v->rect.y1) return LINK_VIEW_BAD;
        uint8_t *row = s->pixels + (uint32_t)v->y * s->stride + from;
        unsigned op = *in++, count = op < 128 ? op + 1u : 257u - op;
        if (op == 128) {
            if (v->x || v->y == v->rect.y0) return LINK_VIEW_BAD;
            memcpy(row, row - s->stride, wide);
            count = wide;
        } else {
            unsigned needs = op < 128 ? count : 1u;
            if (count > wide - v->x || needs > (unsigned)(end - in)) return LINK_VIEW_BAD;
            if (op < 128) memcpy(row + v->x, in, count);
            else          memset(row + v->x, *in, count);
            in += needs;
        }
        v->x += count;
        if (v->x == wide) { v->x = 0; v->y++; }
    }
    if (v->y == v->rect.y1) {
        v->in_rect = false;
        gfx_dirty_add(s->dirty, v->rect);
    }
    return LINK_VIEW_OK;
}

static LinkViewResult colours(LinkView *v, const uint8_t *in, unsigned n) {
    uint32_t rgb[256];
    unsigned count = n / 3u;
    if (n % 3u != 1u || in[0] + count > 256u) return LINK_VIEW_BAD;
    for (unsigned i = 0; i < count; i++)
        rgb[i] = (uint32_t)in[1 + i * 3] << 16 | (uint32_t)in[2 + i * 3] << 8 | in[3 + i * 3];
    return display_palette(v->display, rgb, in[0], count) ? LINK_VIEW_OK : LINK_VIEW_BAD;
}

LinkViewResult link_view_packet(LinkView *v, uint8_t type, const uint8_t *data, unsigned n) {
    const DisplayInfo *info = &v->display->info;
    switch (type) {
    case LINK_COLOURS: return colours(v, data, n);
    case LINK_PIXELS:  return pixels(v, data, n);
    case LINK_RECT: {
        if (n != 8 || v->in_rect) return LINK_VIEW_BAD;
        unsigned x = get16(data), y = get16(data + 2), w = get16(data + 4), h = get16(data + 6);
        if (!w || !h || x + w > info->width || y + h > info->height ||
            (info->format == GFX_1BIT && x % 8u)) return LINK_VIEW_BAD;
        v->rect = (GfxRect){ (int16_t)x, (int16_t)y, (int16_t)(x + w), (int16_t)(y + h) };
        v->in_rect = true;
        v->y = (int)y;
        v->x = 0;
        return LINK_VIEW_OK;
    }
    case LINK_SHOW:
        if (v->in_rect) return LINK_VIEW_BAD;
        return display_present(v->display, 0) == DISPLAY_BUSY ? LINK_VIEW_BUSY : LINK_VIEW_OK;
    default:
        return LINK_VIEW_OK;
    }
}

/* ---- a character LCD ---- */

bool link_hello_text(const LinkHello *h, TextLcdInfo *info) {
    if (h->format != LINK_TEXT || !h->width) return false;
    *info = (TextLcdInfo){
        .cols = h->width > 255 ? 255 : (uint8_t)h->width, .rows = h->height > 255 ? 255 : (uint8_t)h->height,
        .cell_w = 5, .cell_h = 8, .glyphs = h->grey,
        .flags = TEXT_LCD_LINE | TEXT_LCD_BLOCK | TEXT_LCD_LIGHT,
    };
    return true;
}

bool link_read_text_welcome(const uint8_t *data, unsigned n, TextLcdInfo *info) {
    if (n != sizeof *info) return false;
    memcpy(info, data, sizeof *info);
    return true;
}

void text_lcd_link_init(TextLcdLink *l, const TextLcdInfo *info, uint32_t (*room)(void *ctx),
                        void (*write)(void *ctx, const uint8_t *data, uint32_t bytes), void *ctx) {
    *l = (TextLcdLink){ .room = room, .write = write, .ctx = ctx, .info = *info, .welcome = true };
}

void text_lcd_link_ended(TextLcdLink *l) { l->ended = true; }

/* All of a packet or none of it: they're short. */
static bool send(TextLcdLink *l, uint8_t type, const uint8_t *data, unsigned n) {
    uint8_t packet[LINK_HEADER + 2 + TEXT_LCD_COLS];
    if (l->welcome && type != LINK_TEXT_WELCOME) {
        uint8_t info[sizeof l->info];
        memcpy(info, &l->info, sizeof info);
        if (!send(l, LINK_TEXT_WELCOME, info, sizeof info)) return false;
        l->welcome = false;
    }
    if (l->room(l->ctx) < LINK_HEADER + n) return false;
    l->write(l->ctx, packet, link_packet(packet, type, data, n));
    return true;
}

static unsigned link_text(void *ctx, unsigned col, unsigned row, const uint8_t *text, unsigned n) {
    uint8_t data[2 + TEXT_LCD_COLS] = { (uint8_t)col, (uint8_t)row };
    memcpy(data + 2, text, n);
    return send(ctx, LINK_TEXT_LINE, data, 2 + n) ? n : 0;
}

static bool link_glyph(void *ctx, unsigned n, const uint8_t *rows) {
    TextLcdLink *l = ctx;
    uint8_t data[1 + TEXT_LCD_CELL_H] = { (uint8_t)n };
    memcpy(data + 1, rows, l->info.cell_h);
    return send(l, LINK_TEXT_GLYPH, data, 1u + l->info.cell_h);
}

static bool link_control(void *ctx, unsigned col, unsigned row, TextLcdCursor cursor, bool light) {
    const uint8_t data[4] = { (uint8_t)col, (uint8_t)row, (uint8_t)cursor, light };
    return send(ctx, LINK_TEXT_CURSOR, data, sizeof data);
}

static bool link_show(void *ctx) { return send(ctx, LINK_SHOW, NULL, 0); }

const TextLcdBackend text_lcd_link = { link_text, link_glyph, link_control, link_show };

bool text_lcd_link_poll(TextLcdLink *l, TextLcd *lcd) {
    if (text_lcd_poll(lcd)) return true;
    if (l->ended && !send(l, LINK_ENDED, NULL, 0)) return true;
    l->ended = false;
    return false;
}

LinkViewResult link_text_packet(TextLcd *lcd, uint8_t type, const uint8_t *data, unsigned n) {
    switch (type) {
    case LINK_TEXT_LINE:
        return n > 2 && text_lcd_write(lcd, data[0], data[1], data + 2, n - 2) == n - 2 ? LINK_VIEW_OK : LINK_VIEW_BAD;
    case LINK_TEXT_GLYPH:
        return n == 1u + lcd->info.cell_h && text_lcd_glyph(lcd, data[0], data + 1) ? LINK_VIEW_OK : LINK_VIEW_BAD;
    case LINK_TEXT_CURSOR:
        if (n != 4 || data[2] > TEXT_LCD_CURSOR_BLOCK) return LINK_VIEW_BAD;
        text_lcd_cursor(lcd, data[0], data[1], (TextLcdCursor)data[2]);
        text_lcd_light(lcd, data[3] != 0);
        return LINK_VIEW_OK;
    case LINK_SHOW:
        return text_lcd_poll(lcd) ? LINK_VIEW_BUSY : LINK_VIEW_OK;
    default:
        return LINK_VIEW_OK;
    }
}
