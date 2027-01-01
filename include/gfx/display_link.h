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
 *  Before that it can ask what kind of port it has opened, with a query of
 *  15 bytes that changes nothing: whatever runs there goes on, and never
 *  sees it. A device answers on every port it has, so a program that needs
 *  a fast one can tell it from a UART behind a USB adapter, which looks the
 *  same to the PC. No answer: not a device that knows this.
 *
 *  A packet is 0xFF, 'M', its type, its length in 2 bytes, and that
 *  many bytes (512 at most). Numbers are little-endian.
 *
 *    from the PC
 *      Q  query: "mgdisplay1". Not once there's been a hello
 *      H  hello: "mgdisplay1", then the screen it wants (LinkHello)
 *      K  a key: its USB HID usage, 1 down or 0 up
 *      P  the keyboard: 1 plugged in, 0 out
 *    from the device
 *      I  which port this is, the answer to a query (LinkPort): 1 byte of
 *         bits, 1 fast and 2 has the screen; its bits a second (4); its name
 *         (8) and the board's (24), padded with zeros. More may follow one day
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
 *  A character LCD (gfx/text_lcd.h) goes over it too. The hello asks for one
 *  with the format LINK_TEXT: columns and rows for a width and height, and
 *  for grey how many characters programs can draw. Or its width is 0, and the
 *  device has one. Then from the device, after which F, E and X as above:
 *      T  welcome: a TextLcdInfo
 *      L  text: column, row, then the characters
 *      G  a character of the program's own: which, then its rows
 *      U  the cursor's column, row and kind (TextLcdCursor), then 1 for light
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
#include "gfx/text_lcd.h"

#include <stdbool.h>
#include <stdint.h>

#define LINK_HEADER   5
#define LINK_PAYLOAD  512

enum {
    LINK_QUERY = 'Q', LINK_HELLO = 'H', LINK_KEY = 'K', LINK_PLUG = 'P',
    LINK_PORT = 'I', LINK_WELCOME = 'W', LINK_ERROR = 'E', LINK_COLOURS = 'C', LINK_RECT = 'R',
    LINK_PIXELS = 'D', LINK_SHOW = 'F', LINK_ENDED = 'X',
    LINK_TEXT_WELCOME = 'T', LINK_TEXT_LINE = 'L', LINK_TEXT_GLYPH = 'G', LINK_TEXT_CURSOR = 'U'
};
#define LINK_TEXT 'T'                    /* a hello's format: a character LCD */

/* What the PC asks for. A width of 0: the screen the device has, or stands in
 * for, which its welcome then tells. */
#define LINK_NAME 24
typedef struct {
    uint16_t width, height;
    uint8_t  format, grey, letters;      /* as DisplayInfo has them; letters is its scale */
    uint8_t  uk;                         /* a UK keyboard; 0: US */
    char     program[LINK_NAME];         /* what to run; "": the device's choice */
} LinkHello;
#define LINK_HELLO_BYTES (LINK_HEADER + 10 + 8 + LINK_NAME)

/* What the device says of the port it's asked on. */
typedef struct {
    bool     fast;                       /* USB all the way: no UART on the way sets its speed */
    bool     screen;                     /* a hello here gets a screen */
    uint32_t bits_per_second;            /* of the wire */
    char     name[8];                    /* the device's own for it: "usb1" */
    char     board[24];
} LinkPort;
#define LINK_QUERY_BYTES (LINK_HEADER + 10)
#define LINK_PORT_BYTES  (LINK_HEADER + 1 + 4 + 8 + 24)

/* Writes a packet, LINK_HEADER + n bytes, and returns that. */
unsigned link_packet(uint8_t *out, uint8_t type, const void *payload, unsigned n);
unsigned link_hello(uint8_t out[LINK_HELLO_BYTES], const LinkHello *hello);
unsigned link_query(uint8_t out[LINK_QUERY_BYTES]);
unsigned link_port(uint8_t out[LINK_PORT_BYTES], const LinkPort *port);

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
/* The answer to a query. */
bool link_read_port(const uint8_t *data, unsigned n, LinkPort *port);
/* A welcome's: width, height, format and grey, the rest left alone. */
bool link_read_welcome(const uint8_t *data, unsigned n, DisplayInfo *info);
/* A text welcome's. text_lcd_init says whether it makes sense. */
bool link_read_text_welcome(const uint8_t *data, unsigned n, TextLcdInfo *info);

/* ---- a hello or a query, among what's typed on a terminal ---- */

typedef struct { uint8_t held[LINK_HELLO_BYTES]; unsigned n; } LinkListener;   /* starts as zeros */

typedef enum { LINK_HEARD_NOTHING = 0, LINK_HEARD_HELLO, LINK_HEARD_QUERY } LinkHeard;

/* The next byte. What's neither goes to `out`, and how many bytes that is
 * is returned: the first few of one are held until it's clear they aren't.
 * *heard: one is complete; a hello is in `hello`. */
unsigned link_listen(LinkListener *l, uint8_t byte, uint8_t out[LINK_HELLO_BYTES],
                     LinkHello *hello, LinkHeard *heard);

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

/* ---- a character LCD ---- */

typedef struct {
    uint32_t (*room)(void *ctx);         /* as a DisplayLink's; a buffer of 100 bytes or more */
    void     (*write)(void *ctx, const uint8_t *data, uint32_t bytes);
    void      *ctx;
    TextLcdInfo info;
    bool        welcome, ended;          /* still to be said */
} TextLcdLink;

/* What a hello asks for. False: it asks for no character LCD. */
bool link_hello_text(const LinkHello *hello, TextLcdInfo *info);

void text_lcd_link_init(TextLcdLink *l, const TextLcdInfo *info,
                        uint32_t (*room)(void *ctx),
                        void (*write)(void *ctx, const uint8_t *data, uint32_t bytes), void *ctx);
extern const TextLcdBackend text_lcd_link;       /* ctx: a TextLcdLink */
/* Says, after what `lcd` has still to show, that the program ended. */
void text_lcd_link_ended(TextLcdLink *l);
/* text_lcd_poll, and what there is to say besides. Never waits. */
bool text_lcd_link_poll(TextLcdLink *l, TextLcd *lcd);

/* The PC's end: an L, G, U or F packet, for a TextLcd of the welcome's info;
 * any other does nothing. */
LinkViewResult link_text_packet(TextLcd *lcd, uint8_t type, const uint8_t *data, unsigned n);

#endif /* GFX_DISPLAY_LINK_H */
