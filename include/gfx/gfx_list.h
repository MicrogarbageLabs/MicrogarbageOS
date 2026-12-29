/* ============================================================
 *  gfx_list.h — the drawing commands, as bytes
 *
 *  A guest draws by writing commands into its own memory and
 *  sending them together (SYS_GFX_DRAW). This header is that
 *  format, and the constants the native API shares with it. Host
 *  and guest both include it, so it needs nothing but <stdint.h>.
 *
 *  Each command is a struct below: a header (operation, length in
 *  bytes with the header) and its fields, little-endian, the length
 *  a multiple of 4 and the list aligned to 4. Points and text follow
 *  their command, inside its length.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef GFX_LIST_H
#define GFX_LIST_H

#include <stdint.h>

/* Pixel formats. */
#define GFX_1BIT  1   /* leftmost pixel in a byte's high bit, 1 = ink */
#define GFX_8BIT  8   /* a byte a pixel, an index into 256 colours, or
                       * a brightness (GfxScreenInfo's `grey`) */

/* How a stamp lands on what's there. A colour on a 1-bit screen is
 * ink (not 0) or paper (0). */
enum {
    GFX_COPY = 0,     /* every pixel (source and screen the same format)   */
    GFX_KEYED,        /* every pixel but those equal to `key` (same format)*/
    GFX_MASK,         /* 1-bit source: its ink in `fg`, the rest untouched */
    GFX_OPAQUE,       /* 1-bit source: its ink in `fg`, the rest in `bg`   */
    GFX_OR,           /* combined bit by bit (same format)                 */
    GFX_AND,
    GFX_XOR,
    GFX_MODE_COUNT
};

/* The built-in fonts: printable ASCII, 8 rows high at scale 1. An even scale
 * smooths the corners. */
enum {
    GFX_FONT_MONO = 0,   /* 6 pixels a character: numbers and tables */
    GFX_FONT_PROP,       /* each character its own width             */
    GFX_FONT_COUNT
};
#define GFX_FONT_HEIGHT  8

#define GFX_MAX_POINTS   64    /* in one polyline or polygon        */
#define GFX_MAX_TEXT     240   /* bytes in one text command         */
#define GFX_MAX_SCALE    16
#define GFX_MAX_RADIUS   4095

enum {
    GFX_OP_CLEAR = 1,
    GFX_OP_CLIP,
    GFX_OP_FILL,
    GFX_OP_PATTERN,
    GFX_OP_INVERT,
    GFX_OP_RECT,
    GFX_OP_ROUND,
    GFX_OP_ELLIPSE,
    GFX_OP_LINE,
    GFX_OP_POLY,
    GFX_OP_TEXT,
    GFX_OP_STAMP
};

typedef struct { uint16_t op, bytes; } GfxCmd;
typedef struct { int16_t x, y; } GfxPoint;

/* CLEAR: the whole clip rectangle in `color`. */
typedef struct { GfxCmd h; uint8_t color, zero[3]; } GfxCmdClear;

/* CLIP, FILL, INVERT, RECT (a one-pixel outline). CLIP ignores the
 * colour. INVERT combines the pixels with `color` by exclusive or; a
 * 1-bit screen flips. */
typedef struct { GfxCmd h; int16_t x, y, w, h_; uint8_t color, zero[3]; } GfxCmdRect;

/* PATTERN: 8x8, high bit left, fixed to the screen: patterns side by
 * side join up. */
typedef struct { GfxCmd h; int16_t x, y, w, h_; uint8_t fg, bg, zero[2]; uint8_t rows[8]; } GfxCmdPattern;

/* ROUND: a rectangle with round corners. */
typedef struct { GfxCmd h; int16_t x, y, w, h_; uint16_t radius; uint8_t color, filled; } GfxCmdRound;

/* ELLIPSE: 2rx+1 by 2ry+1 pixels, centred on a pixel. */
typedef struct { GfxCmd h; int16_t cx, cy; uint16_t rx, ry; uint8_t color, filled, zero[2]; } GfxCmdEllipse;

/* LINE: both ends drawn. */
typedef struct { GfxCmd h; int16_t x0, y0, x1, y1; uint8_t color, zero[3]; } GfxCmdLine;

/* POLY: `count` GfxPoints follow. */
enum { GFX_POLY_OPEN = 0, GFX_POLY_CLOSED, GFX_POLY_FILLED };
typedef struct { GfxCmd h; uint16_t count; uint8_t kind, color; } GfxCmdPoly;

/* TEXT: `count` bytes follow, padded to 4. */
typedef struct {
    GfxCmd   h;
    int16_t  x, y;                     /* the first character's top left */
    uint16_t count;
    uint8_t  font, scale, fg, bg, opaque, zero;
} GfxCmdText;

/* STAMP: the part (sx, sy, w, h) of the image at `addr`. */
typedef struct {
    GfxCmd   h;
    uint32_t addr, stride;             /* the image's first byte; bytes a row */
    int16_t  x, y;                     /* where on the screen */
    uint16_t sx, sy, w, h_;
    uint8_t  format, mode, fg, bg, key, zero[3];
} GfxCmdStamp;

/* What SYS_GFX_OPEN fills in. */
typedef struct {
    uint16_t width, height;
    uint8_t  format;                   /* GFX_1BIT or GFX_8BIT */
    uint8_t  buffers;                  /* 1 or 2 */
    uint8_t  scale;                    /* for letters easy to read here; 0: not known */
    uint8_t  grey;                     /* bits of grey a pixel (2, 4...): GFX_8BIT's
                                        * pixels are then brightnesses, 0 black to 255
                                        * white, and there's no palette. 0: colours */
} GfxScreenInfo;

/* SYS_GFX_PRESENT flags. */
#define GFX_PRESENT_REDRAW  1u   /* the next frame draws every pixel again: don't
                                  * copy this one into the next buffer. What was
                                  * there before must not be relied on. */

#endif /* GFX_LIST_H */
