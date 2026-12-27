/* ============================================================
 *  gfx_widths.h — how wide text is, in the built-in fonts
 *
 *  Only the numbers, so a guest can lay text out without the
 *  glyphs and without asking the host. Include it in one source
 *  file: gfx_font.c on the host, the guest library's gfx.c.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef GFX_WIDTHS_H
#define GFX_WIDTHS_H

#include "gfx/gfx_list.h"

#define GFX_FONT_FIRST  32
#define GFX_FONT_COUNT_ 95

/* With the gap after the character. The mono font's are all 6. */
static const uint8_t k_gfx_prop_width[GFX_FONT_COUNT_] = {
    4, 2, 4, 6, 6, 6, 6, 2, 4, 4, 6, 6, 4, 6, 3, 6, 6, 4, 6,
    6, 6, 6, 6, 6, 6, 6, 3, 3, 5, 6, 5, 6, 6, 6, 6, 6, 6, 6,
    6, 6, 6, 4, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    6, 6, 4, 6, 4, 6, 6, 4, 6, 6, 6, 6, 6, 6, 6, 6, 4, 5, 5,
    4, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 4, 2, 4, 6,
};

/* Its place in the fonts; one they don't have is shown as '?'. */
static inline unsigned gfx_font_index(unsigned char c) {
    unsigned i = c - (unsigned)GFX_FONT_FIRST;
    return i < GFX_FONT_COUNT_ ? i : '?' - GFX_FONT_FIRST;
}

static inline int gfx_font_width(int font, unsigned char c) {
    return font == GFX_FONT_PROP ? k_gfx_prop_width[gfx_font_index(c)] : 6;
}

static inline int gfx_widths_sum(const char *text, unsigned count, int font, int scale) {
    int sum = 0;
    while (count--) sum += gfx_font_width(font, (unsigned char)*text++);
    return sum * scale;
}

#endif /* GFX_WIDTHS_H */
