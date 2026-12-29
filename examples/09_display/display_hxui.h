/* ============================================================
 *  display_hxui.h — a small display in a window, drawn by hxui
 *
 *  A backend for gfx/display.h on Linux and Windows. It stands in
 *  for a dot-matrix panel: each pixel is a square of the window's,
 *  with the gap between dots if wanted, and it takes only the
 *  rectangles that changed, as a panel would.
 *
 *  hxui belongs to the thread that opened it. The display is drawn
 *  on by another (the one that runs the VMs).
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef DISPLAY_HXUI_H
#define DISPLAY_HXUI_H

#include "gfx/display.h"
#include "usb/usb_sim.h"

typedef struct {
    const char *title;
    uint16_t    width, height;
    uint8_t     format;          /* GFX_1BIT or GFX_8BIT */
    uint8_t     grey;            /* bits of grey a pixel with GFX_8BIT; 0: colours */
    int         scale;           /* window pixels a dot, 1..16 */
    bool        dots;            /* leave a gap between them (scale 3 and up) */
    bool        show_changed;    /* outline what each frame sent (F11 turns it on and off) */
    uint32_t    paper, ink;      /* 0xRRGGBB, for 1-bit */
    /* Take as long as a serial bus this fast, in kHz; 0: a frame of the
     * window. An 8-bit panel is sent 16 bits a pixel, as the usual colour
     * controllers are, and each rectangle costs 11 bytes to set up. */
    uint32_t    bus_khz;
    /* The window's keys go to this pretend USB keyboard, and F12 plugs it in
     * and out. NULL: they go nowhere. */
    UsbSim     *keyboard;
    bool        unplugged;       /* it starts that way */
} DisplayHxuiConfig;

typedef struct DisplayHxui DisplayHxui;

extern const DisplayBackend display_hxui;               /* ctx: a DisplayHxui */

/* All from the thread that owns the window. NULL: no window can be made. */
DisplayHxui *display_hxui_open(const DisplayHxuiConfig *cfg);
/* Until the window is closed or display_hxui_quit is called. */
void display_hxui_run(DisplayHxui *w);
/* After the run, what the window showed last, as a PPM. */
bool display_hxui_shot(DisplayHxui *w, const char *path);
void display_hxui_close(DisplayHxui *w);

/* Any thread. */
void display_hxui_quit(DisplayHxui *w);

#endif /* DISPLAY_HXUI_H */
