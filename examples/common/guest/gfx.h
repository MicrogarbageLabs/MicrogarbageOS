/* ============================================================
 *  gfx.h — draw on the pixel display from a guest
 *
 *      if (gfx_open() < 0) return 1;           // no screen, or taken
 *      for (;;) {
 *          gfx_clear(0);
 *          gfx_fill_circle(x, y, 5, 1);
 *          gfx_present(0);                     // shows it; paces the loop
 *      }
 *
 *  The host draws, natively. These calls only write commands into a
 *  small buffer, sent when it fills and at gfx_present. The picture
 *  stays as you left it from frame to frame: draw only what changes,
 *  or everything again; either way only the pixels that came out
 *  different go to a panel with two buffers.
 *
 *  Colours: on a 1-bit screen 0 is paper and anything else is ink; on
 *  an 8-bit one they are palette entries (xterm's 256 by default).
 *  Coordinates are from the top left; what's off the screen or outside
 *  the clip rectangle isn't drawn.
 *
 *  gfx_present doesn't wait when nothing has changed, so a loop that
 *  may draw nothing should sleep on its own.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef MICROGARBAGE_GUEST_GFX_H
#define MICROGARBAGE_GUEST_GFX_H

#include "gfx/gfx_list.h"

#include <stdint.h>

/* The screen, once gfx_open has returned 0. */
extern GfxScreenInfo gfx_screen;

int  gfx_open(void);                   /* 0, or -errno */
void gfx_close(void);                  /* the last picture stays up */
int  gfx_present(uint32_t flags);      /* 0 or -errno; GFX_PRESENT_REDRAW */
int  gfx_flush(void);                  /* send what's waiting: before changing an
                                        * image that has been stamped. 0 or -errno */
int  gfx_palette(const uint32_t *rgb, unsigned first, unsigned count);  /* 0xRRGGBB */

/* The clip rectangle stays set, across frames too. */
void gfx_clip(int x, int y, int w, int h);
void gfx_unclip(void);

void gfx_clear(int color);             /* the clip rectangle */
void gfx_pixel(int x, int y, int color);
void gfx_line(int x0, int y0, int x1, int y1, int color);
void gfx_rect(int x, int y, int w, int h, int color);
void gfx_fill_rect(int x, int y, int w, int h, int color);
void gfx_round_rect(int x, int y, int w, int h, int radius, int color);
void gfx_fill_round_rect(int x, int y, int w, int h, int radius, int color);
void gfx_circle(int cx, int cy, int r, int color);
void gfx_fill_circle(int cx, int cy, int r, int color);
void gfx_ellipse(int cx, int cy, int rx, int ry, int color);
void gfx_fill_ellipse(int cx, int cy, int rx, int ry, int color);
void gfx_pattern(int x, int y, int w, int h, const uint8_t rows[8], int fg, int bg);
void gfx_invert(int x, int y, int w, int h);

/* Up to GFX_MAX_POINTS points. */
void gfx_polyline(const GfxPoint *p, unsigned count, int color);
void gfx_polygon(const GfxPoint *p, unsigned count, int color);
void gfx_fill_polygon(const GfxPoint *p, unsigned count, int color);

/* Vector shapes: the points of `in` turned, scaled and moved. cos_q16 and
 * sin_q16 are the angle's cosine and sine times the scale, 65536 = 1. */
void gfx_place(GfxPoint *out, const GfxPoint *in, unsigned count,
               int32_t cos_q16, int32_t sin_q16, int x, int y);

/* font: GFX_FONT_MONO or GFX_FONT_PROP, 8 * scale pixels high; smoothed at an
 * even scale. bg -1: what's
 * behind shows through. Returns the x after the text. */
int gfx_text(int x, int y, const char *text, int font, int scale, int fg, int bg);
int gfx_text_size(const char *text, int font, int scale);       /* its width */

/* Part of an image in your memory; mode is GFX_COPY and the rest in
 * gfx_list.h. The image is read when the list is sent (gfx_flush). */
typedef struct {
    const void *pixels;
    uint32_t    stride;                /* bytes a row */
    uint8_t     format;                /* GFX_1BIT or GFX_8BIT */
} GfxPicture;
void gfx_stamp(int x, int y, const GfxPicture *pic, int sx, int sy, int w, int h,
               int mode, int fg, int bg, int key);

#endif /* MICROGARBAGE_GUEST_GFX_H */
