/* ============================================================
 *  gfx.h — 2D drawing for small displays
 *
 *  Draws into a 1-bit or 8-bit buffer the caller owns: lines,
 *  rectangles, round corners, ellipses, polygons (outlined or
 *  filled), patterns, text, and stamps (rectangles copied from
 *  another image). It keeps a short list of the rectangles that
 *  changed, so a display need only be sent those (display.h).
 *
 *  Plain C: no OS calls, no allocation, no floating point. It
 *  knows nothing of VMs; vm/vm_host_gfx.h lets guests in.
 *
 *  Coordinates are signed, from the top left. Drawing outside the
 *  clip rectangle isn't an error; it just isn't drawn.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef GFX_H
#define GFX_H

#include "gfx/gfx_list.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Half open: x0 <= x < x1. Empty when x0 >= x1 or y0 >= y1. */
typedef struct { int16_t x0, y0, x1, y1; } GfxRect;

/* ---- changed rectangles ---- */

/* When the list is full the two that waste least are merged: it can
 * say too much has changed, never too little. */
#ifndef GFX_DIRTY_MAX
#define GFX_DIRTY_MAX 12
#endif

/* Rectangles are merged anyway when it costs no more than this many
 * unchanged pixels: a rectangle has a cost of its own to send. */
#ifndef GFX_DIRTY_SLACK
#define GFX_DIRTY_SLACK 32
#endif

typedef struct {
    GfxRect  r[GFX_DIRTY_MAX];
    unsigned count;
} GfxDirty;

void gfx_dirty_add(GfxDirty *d, GfxRect r);
uint32_t gfx_dirty_area(const GfxDirty *d);   /* pixels, overlaps counted twice */

/* ---- images and surfaces ---- */

/* Bytes in a row: padded to 32 bits, so rows can be moved by words. */
#define GFX_STRIDE(width, format) \
    ((((uint32_t)(width) * (uint32_t)(format) + 31u) / 32u) * 4u)
#define GFX_BYTES(width, height, format) \
    (GFX_STRIDE(width, format) * (uint32_t)(height))

typedef struct {
    const uint8_t *pixels;
    uint32_t       stride;     /* bytes a row, any number */
    uint16_t       width, height;
    uint8_t        format;
} GfxImage;

/* Grey letters, kept once made: making one takes many times as long as
 * drawing it. The oldest make room for new ones. */
#define GFX_GLYPH_SLOTS 256
typedef struct {
    uint8_t *cells;            /* the caller's: how much ink is in each pixel */
    uint32_t bytes, at;        /* how many, and where the next letter goes */
    uint32_t round;            /* times it has started over from the first */
    struct { uint32_t round, at; uint16_t key; } slot[GFX_GLYPH_SLOTS];
} GfxGlyphs;

/* A letter takes 8 * scale rows of its width, that rounded up to 4: about 200
 * bytes at scale 2. mem is aligned to 4, and stays the glyphs'. */
void gfx_glyphs_init(GfxGlyphs *g, void *mem, uint32_t bytes);

typedef struct {
    uint8_t  *pixels;
    uint32_t  stride;
    uint16_t  width, height;   /* up to 32767 */
    uint8_t   format;
    bool      grey;            /* 8-bit pixels are brightnesses, 0 black to 255
                                * white, and what isn't straight gets grey edges:
                                * lines, curves, and letters from scale 2. An
                                * edge mixes with what's under it, so drawing the
                                * same in another colour doesn't quite undo it. */
    GfxGlyphs *glyphs;         /* for grey letters, or NULL: made each time. The
                                * caller sets it; one thread at a time uses it. */
    GfxRect   clip;            /* always inside the surface */
    GfxDirty *dirty;           /* NULL: nobody's asking */
    uint32_t  cost;            /* about how many pixels have been worked on */
} GfxSurface;

/* False for a format or size it can't do. Leaves the pixels alone. */
bool gfx_surface_init(GfxSurface *s, void *pixels, unsigned width,
                      unsigned height, unsigned format);

/* ---- drawing ---- */

void gfx_clip(GfxSurface *s, int x, int y, int w, int h);
void gfx_unclip(GfxSurface *s);

void gfx_clear(GfxSurface *s, uint8_t color);          /* the clip rectangle */
void gfx_pixel(GfxSurface *s, int x, int y, uint8_t color);
uint8_t gfx_get(const GfxSurface *s, int x, int y);    /* 0 outside */
void gfx_fill(GfxSurface *s, int x, int y, int w, int h, uint8_t color);
void gfx_rect(GfxSurface *s, int x, int y, int w, int h, uint8_t color);
void gfx_invert(GfxSurface *s, int x, int y, int w, int h, uint8_t with);
void gfx_pattern(GfxSurface *s, int x, int y, int w, int h,
                 const uint8_t rows[8], uint8_t fg, uint8_t bg);
void gfx_line(GfxSurface *s, int x0, int y0, int x1, int y1, uint8_t color);

void gfx_round(GfxSurface *s, int x, int y, int w, int h, int radius, uint8_t color);
void gfx_round_fill(GfxSurface *s, int x, int y, int w, int h, int radius, uint8_t color);
void gfx_ellipse(GfxSurface *s, int cx, int cy, int rx, int ry, uint8_t color);
void gfx_ellipse_fill(GfxSurface *s, int cx, int cy, int rx, int ry, uint8_t color);

/* Up to GFX_MAX_POINTS points; more are left out. kind: GFX_POLY_OPEN,
 * _CLOSED (joined up) or _FILLED (even-odd, its outline included). */
void gfx_poly(GfxSurface *s, const GfxPoint *p, unsigned count,
              int kind, uint8_t color);

/* False when the formats can't be combined that way. */
bool gfx_stamp(GfxSurface *s, int x, int y, const GfxImage *src,
               int sx, int sy, int w, int h, int mode,
               uint8_t fg, uint8_t bg, uint8_t key);

/* Returns the x after the last character. bg is used when opaque. */
int gfx_text(GfxSurface *s, int x, int y, const char *text, unsigned count,
             int font, int scale, uint8_t fg, uint8_t bg, bool opaque);

/* ---- fonts ---- */

const uint8_t *gfx_font_glyph(int font, unsigned char c, int *width);
int gfx_text_width(const char *text, unsigned count, int font, int scale);

/* ---- command lists ---- */

/* A stamp's image: where `addr` is, if [addr, addr + bytes) may be read;
 * NULL if not. */
typedef const void *(*GfxResolve)(void *ctx, uint32_t addr, uint32_t bytes);

typedef enum {
    GFX_LIST_OK = 0,
    GFX_LIST_BAD,         /* unknown, cut short or meaningless: not drawn */
    GFX_LIST_FAULT        /* a stamp's image can't be read */
} GfxListResult;

/* Runs the commands in list[0..bytes), from the state (clip) the surface
 * is in. Stops after a command that takes the cost past max_cost (0: no
 * limit), or before one that's wrong; *done says how many bytes were
 * drawn, always whole commands and, with nothing wrong, at least one. */
GfxListResult gfx_list_run(GfxSurface *s, const void *list, uint32_t bytes,
                           uint32_t max_cost, GfxResolve resolve, void *ctx,
                           uint32_t *done);

#endif /* GFX_H */
