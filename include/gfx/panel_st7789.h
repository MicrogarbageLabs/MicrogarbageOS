/* ============================================================
 *  panel_st7789.h — a 240x320 colour panel on SPI
 *
 *  A display backend (display.h) for the ST7789 controller, as on
 *  Waveshare's 2inch LCD Module: 4-wire SPI, mode 0, high bit
 *  first, nothing to read back. The board supplies the bus, a few
 *  functions below; the rest is here, and runs on a PC in a test.
 *
 *  The panel takes 16 bits a pixel, so the picture's 1 or 8 are made
 *  into that as they are sent, a piece at a time: one goes out while
 *  the next is made ready. The panel stays dark until it has its
 *  first whole picture.
 *
 *    static St7789  panel;
 *    static uint8_t line[2 * 640];                 // where DMA can read it
 *    st7789_init(&panel, &bus, ctx, 1, GFX_8BIT, line, sizeof line);
 *    st7789_info(&panel, &info);
 *    display_init(&display, &info, &st7789_backend, &panel, buf0, buf1);
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef GFX_PANEL_ST7789_H
#define GFX_PANEL_ST7789_H

#include "gfx/display.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    /* One command byte with D/C low, then n bytes (up to 16) with it high.
     * Returns when it's all on the wire. May be called from the interrupt
     * that calls st7789_sent. */
    void (*command)(void *ctx, uint8_t command, const uint8_t *data, unsigned n);

    /* Start sending pixels, D/C high; returns at once. st7789_sent() when the
     * last bit has gone, from an interrupt or before this returns. The bytes
     * stay as they are until then. With a data cache, clean them first. */
    void (*send)(void *ctx, const uint8_t *data, uint32_t n);

    /* The reset pin: true holds the panel in reset. */
    void (*reset)(void *ctx, bool on);

    /* NULL if it's always lit. From the interrupt too. */
    void (*backlight)(void *ctx, bool on);

    /* Only while starting up. */
    void (*wait_ms)(void *ctx, unsigned ms);
} St7789Bus;

typedef struct {
    const St7789Bus *bus;
    void            *ctx;
    uint16_t         width, height;   /* as turned */
    uint8_t          format, turns;
    uint16_t         rgb[256];        /* as the wire wants them; 1-bit: the four
                                       * pixels for each value of four bits */

    uint8_t         *piece[2];        /* each piece_bytes long */
    uint32_t         piece_bytes;
    uint32_t         ready;           /* bytes made ready in piece[next] */
    unsigned         next;

    /* What's being sent. */
    Display         *display;
    const uint8_t   *pixels;
    uint32_t         stride;
    const GfxRect   *rects;
    unsigned         left;            /* rectangles after this one */
    GfxRect          r;
    int              x, y;            /* the next pixel to make ready */
    bool             lit;
    atomic_uchar     phase;
} St7789;

/* Resets the panel and sets it up, which takes about a quarter of a second.
 * turns: quarter turns from upright (240 wide); 1 and 3 are 320 wide. `work`
 * is for making pixels ready: two rows' worth (2 * 640) is plenty, 8 bytes the
 * least. False if the arguments make no sense. */
bool st7789_init(St7789 *p, const St7789Bus *bus, void *ctx, unsigned turns,
                 unsigned format, uint8_t *work, uint32_t work_bytes);

/* For display_init. */
void st7789_info(const St7789 *p, DisplayInfo *info);

/* Black on white unless told otherwise, for GFX_1BIT: 0xRRGGBB, from the next
 * present. Not while a picture is being sent. */
void st7789_ink(St7789 *p, uint32_t ink, uint32_t paper);

/* The bus is done with what `send` was given. */
void st7789_sent(St7789 *p);

extern const DisplayBackend st7789_backend;     /* ctx: an St7789 */

#endif /* GFX_PANEL_ST7789_H */
