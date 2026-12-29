/* ============================================================
 *  display_link.h — a display and a keyboard over a byte stream
 *
 *  For a device with no screen or keyboard of its own, on the end of
 *  a serial port: a program on the PC shows the picture in a window
 *  and sends the keys. The device draws on an ordinary Display, whose
 *  backend is a DisplayLink; the PC has a Display too, which a
 *  LinkView draws the packets on.
 *
 *  The same port can be a terminal's. The PC starts with a hello, 47
 *  bytes that nobody types, which a LinkListener finds among what is.
 *
 *  A packet is 0xFF, 'M', its type, its length in 2 bytes, and that
 *  many bytes (512 at most). Numbers are little-endian.
 *
 *    from the PC
 *      H  hello: "mgdisplay1", then the screen it wants (LinkHello)
 *      K  a key: its USB HID usage, 1 down or 0 up
 *      P  the keyboard: 1 plugged in, 0 out
 *    from the device
 *      W  welcome: width, height (2 bytes each), format, bits of grey
 *      E  it can't: why, as text
 *      C  colours: the first's number, then 3 bytes each, R G B
 *      R  a rectangle's x, y, width, height, 2 bytes each. In 1-bit, x is a
 *         multiple of 8 and the pixels are whole bytes
 *      D  its pixels, by rows: operations as below, none split between
 *         packets, none going on into the next row
 *      F  the frame is whole: show it
 *      X  the program ended
 *
 *  Pixels are compressed as PackBits does it: an operation of 0 to 127
 *  is that many bytes and one more, as they are; 129 to 255, the next
 *  byte 257 less that many times; and 128 at the start of a row, the
 *  row above again.
 *
 *  The stream has to be reliable, as USB is: nothing is sent twice.
 *  Plain C: no OS calls and no allocation.
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef GFX_DISPLAY_LINK_H
#define GFX_DISPLAY_LINK_H

#include "gfx/display.h"

#include <stdbool.h>
#include <stdint.h>

#define LINK_HEADER   5
#define LINK_PAYLOAD  512

enum {
    LINK_HELLO = 'H', LINK_KEY = 'K', LINK_PLUG = 'P',
    LINK_WELCOME = 'W', LINK_ERROR = 'E', LINK_COLOURS = 'C', LINK_RECT = 'R',
    LINK_PIXELS = 'D', LINK_SHOW = 'F', LINK_ENDED = 'X'
};

/* What the PC asks for. */
#define LINK_NAME 24
typedef struct {
    uint16_t width, height;
    uint8_t  format, grey, letters;      /* as DisplayInfo has them; letters is its scale */
    uint8_t  uk;                         /* a UK keyboard; 0: US */
    char     program[LINK_NAME];         /* what to run; "": the device's choice */
} LinkHello;
#define LINK_HELLO_BYTES (LINK_HEADER + 10 + 8 + LINK_NAME)

/* Writes a packet, LINK_HEADER + n bytes, and returns that. */
unsigned link_packet(uint8_t *out, uint8_t type, const void *payload, unsigned n);
unsigned link_hello(uint8_t out[LINK_HELLO_BYTES], const LinkHello *hello);

/* ---- packets out of a stream, at either end ---- */

typedef struct {
    uint8_t  type;                       /* the packet, once link_read says so */
    uint16_t bytes;
    uint8_t  data[LINK_PAYLOAD];
    uint8_t  header[LINK_HEADER];
    unsigned at;
    uint32_t skipped;                    /* bytes that belonged to no packet */
} LinkReader;                            /* starts as all zeros */

/* The next byte. True: that completed a packet, there until the next call. */
bool link_read(LinkReader *r, uint8_t byte);
/* A hello's payload. False if it isn't one. */
bool link_read_hello(const uint8_t *data, unsigned n, LinkHello *hello);
/* A welcome's: width, height, format and grey, the rest left alone. */
bool link_read_welcome(const uint8_t *data, unsigned n, DisplayInfo *info);

/* ---- a hello, among what's typed on a terminal ---- */

typedef struct { uint8_t held[LINK_HELLO_BYTES]; unsigned n; } LinkListener;   /* starts as zeros */

/* The next byte. What isn't a hello goes to `out`, and how many bytes that is
 * is returned: a hello's first few are held until it's clear they aren't one.
 * *heard: `hello` has come. */
unsigned link_listen(LinkListener *l, uint8_t byte, uint8_t out[LINK_HELLO_BYTES],
                     LinkHello *hello, bool *heard);

/* ---- the device's end ---- */

typedef struct {
    uint32_t (*room)(void *ctx);         /* how many bytes write would take now */
    void     (*write)(void *ctx, const uint8_t *data, uint32_t bytes);
    void      *ctx;

    uint8_t  packet[LINK_HEADER + LINK_PAYLOAD];
    unsigned bytes, sent;                /* the packet being written */
    bool     welcome, ended;             /* still to be said */
    DisplayInfo info;
    const uint32_t *colours;             /* the palette, and the next to go */
    unsigned colour;

    Display       *display;              /* the frame being sent, or NULL */
    const uint8_t *pixels;
    uint32_t       stride;
    const GfxRect *rects;
    unsigned       count, rect;
    bool           in_rect;
    int            y;
    uint32_t       x;                    /* bytes into the row */
} DisplayLink;

/* The first thing it sends is the welcome. */
void display_link_init(DisplayLink *l, const DisplayInfo *info,
                       uint32_t (*room)(void *ctx),
                       void (*write)(void *ctx, const uint8_t *data, uint32_t bytes), void *ctx);

extern const DisplayBackend display_link;        /* ctx: a DisplayLink */

/* Writes what there's room for, and never waits: call it often. True if it
 * wrote anything. From the thread that draws. */
bool display_link_poll(DisplayLink *l);
/* Says, after the frame being sent, that the program ended. */
void display_link_ended(DisplayLink *l);

/* ---- the PC's end ---- */

typedef struct {
    Display *display;                    /* of the welcome's size, format and grey */
    GfxRect  rect;
    bool     in_rect;
    int      y;
    uint32_t x;
} LinkView;

typedef enum {
    LINK_VIEW_OK = 0,
    LINK_VIEW_BUSY,                      /* the display is: give it the same packet again */
    LINK_VIEW_BAD                        /* it makes no sense: the stream is broken */
} LinkViewResult;

void link_view_init(LinkView *v, Display *display);
/* A C, R, D or F packet; any other does nothing. */
LinkViewResult link_view_packet(LinkView *v, uint8_t type, const uint8_t *data, unsigned n);

#endif /* GFX_DISPLAY_LINK_H */
