/* ============================================================
 *  display.h — buffers, what changed, and the panel behind them
 *
 *  A Display joins a surface to draw on (gfx.h) to a backend that
 *  shows it: a window on a PC, an SPI panel, an LCD controller. Each
 *  present sends the backend only the rectangles that changed.
 *
 *  One buffer: drawing waits while the panel is being sent the
 *  picture.
 *
 *  Two buffers: present swaps them, and the rectangles that changed
 *  are copied from the one now shown to the one drawn next, so the
 *  picture is always as the drawer left it and a small change stays a
 *  small change. The backend may do that copy (a DMA engine);
 *  otherwise the CPU does. What it's for depends on the panel:
 *
 *    - One that keeps its own picture (SPI): drawing the next frame
 *      goes on while this one is sent. The two buffers are also
 *      compared, so an app that draws everything again each frame
 *      still sends only the pixels that came out different.
 *    - One that is read from memory all the time (DISPLAY_SCANOUT, an
 *      LCD controller): the swap is a flip at vblank. No tearing.
 *
 *  Threads: one draws and presents. display_sent and display_copied
 *  may come from another, or from an interrupt.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef GFX_DISPLAY_H
#define GFX_DISPLAY_H

#include "gfx/gfx.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

/* The panel shows a buffer straight from memory, so the old one is in use
 * until the flip is done. */
#define DISPLAY_SCANOUT      1u
/* The panel looks its colours up as it shows them, so a new palette needs
 * no pixels sent again. */
#define DISPLAY_HW_PALETTE   2u

typedef struct {
    uint16_t width, height;
    uint8_t  format;             /* GFX_1BIT or GFX_8BIT */
    uint8_t  flags;              /* DISPLAY_* */
    uint8_t  align_x, align_y;   /* changed rectangles are widened to multiples
                                  * of these (0 is 1): a panel written in whole
                                  * lines has align_x = its width */
    uint8_t  scale;              /* how many times 8 pixels high letters should be
                                  * to read well on it; 0: programs guess */
    uint8_t  grey;               /* GFX_8BIT only: the panel shows this many bits of
                                  * grey (1 to 8). Drawing is in 256 shades, and the
                                  * palette has them rounded to the panel's. */
} DisplayInfo;

struct Display;

typedef struct {
    /* Start showing `pixels`, of which only the rectangles changed since the
     * last time. Returns at once; display_sent() when the panel is done with
     * it, which may be before this returns. The pixels stay as they are, and
     * the rectangles valid, until then. False: it couldn't; the whole picture
     * is sent next time. */
    bool (*present)(void *ctx, struct Display *d, const uint8_t *pixels,
                    uint32_t stride, const GfxRect *changed, unsigned count);

    /* 256 colours, 0xRRGGBB, before the present they first apply to. NULL if
     * there are none (1-bit). */
    void (*palette)(void *ctx, const uint32_t *rgb);

    /* Copy the rectangles from one buffer to the other, for a DMA engine.
     * True: started, and display_copied() when it's done. False, or NULL:
     * the CPU copies. */
    bool (*copy)(void *ctx, struct Display *d, uint8_t *to, const uint8_t *from,
                 uint32_t stride, const GfxRect *rects, unsigned count);
} DisplayBackend;

typedef enum {
    DISPLAY_OK = 0,
    DISPLAY_BUSY,                /* not yet: try again */
    DISPLAY_FAILED               /* the backend refused */
} DisplayResult;

typedef struct {
    uint32_t frames;             /* presents that had something to send */
    uint64_t sent, copied;       /* pixels, over all of them */
} DisplayStats;

typedef struct Display {
    DisplayInfo           info;
    const DisplayBackend *backend;
    void                 *ctx;
    uint8_t              *buffer[2];     /* [1] is NULL with one buffer */
    unsigned              back;          /* the one being drawn on */
    GfxSurface            surface;
    GfxDirty              dirty;
    GfxDirty              shown;         /* what the last present sent */
    GfxDirty              copying_rects;
    bool                  whole;         /* the panel's picture isn't known: send it all */
    bool                  behind;        /* the back buffer lacks `shown` */
    bool                  new_palette;
    uint32_t              palette[256];
    atomic_bool           sending, copying;
    DisplayStats          stats;
} Display;

/* The caller supplies the memory: GFX_BYTES(width, height, format) for each
 * buffer; the second may be NULL. Clears them. */
bool display_init(Display *d, const DisplayInfo *info,
                  const DisplayBackend *backend, void *ctx,
                  void *buffer0, void *buffer1);

/* The surface to draw on, or NULL while the panel or a copy still needs the
 * buffer. The surface is the same one each time, but its pixels move. */
GfxSurface *display_draw(Display *d);

/* Show what has been drawn. DISPLAY_BUSY while the last one is still being
 * sent. Nothing changed: nothing is sent, and it returns DISPLAY_OK at once,
 * so a loop that may draw nothing needs a pace of its own.
 * flags: GFX_PRESENT_REDRAW (gfx_list.h). */
DisplayResult display_present(Display *d, unsigned flags);

/* False for colours outside 0..255, or on a grey display. Takes effect at the
 * next present. */
bool display_palette(Display *d, const uint32_t *rgb, unsigned first, unsigned count);
/* xterm's: 16 terminal colours, a 6x6x6 cube (16..231), 24 greys. On a grey
 * display, the greys it can show. */
void display_default_palette(Display *d);

/* Back to a blank picture, no clip, the default palette: for a new owner.
 * False while the buffer is in use. */
bool display_reset(Display *d);

/* For the backend: safe from an interrupt or another thread. */
void display_sent(Display *d);
void display_copied(Display *d);

/* ---- a backend that writes image files ---- */

/* Every frame as PREFIX00000.ppm, PREFIX00001.ppm...: the whole picture, put
 * together from the changed rectangles alone, as a panel would. */
typedef struct {
    const char *prefix;          /* NULL: keep the picture, write nothing */
    uint8_t    *panel;           /* GFX_BYTES of the display: the caller's */
    uint16_t    width, height;
    uint8_t     format;
    unsigned    frame;
    uint32_t    paper, ink;      /* 0xRRGGBB, for 1-bit */
    uint32_t    rgb[256];
} DisplayDump;

extern const DisplayBackend display_dump;     /* ctx: a DisplayDump */

#endif /* GFX_DISPLAY_H */
