/* ============================================================
 *  display_dump.c — a display that writes image files
 *
 *  Keeps the picture a panel would show, from the changed
 *  rectangles alone, and writes it as a PPM each frame. For tests
 *  and for machines with no screen; the counterpart of the audio
 *  sinks' WAV file.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#include "gfx/display.h"

#include <string.h>

#include "config.h"   /* GARBAGE_HOSTED */
#if GARBAGE_HOSTED
#include <stdio.h>

static bool write_ppm(const DisplayDump *p, const char *path) {
    GfxSurface s;
    if (!gfx_surface_init(&s, p->panel, p->width, p->height, p->format)) return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%u %u\n255\n", p->width, p->height);
    for (int y = 0; y < p->height; y++) {
        for (int x = 0; x < p->width; x++) {
            uint8_t  v = gfx_get(&s, x, y);
            uint32_t c = p->format == GFX_8BIT ? p->rgb[v] : v ? p->ink : p->paper;
            uint8_t  rgb[3] = { (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c };
            fwrite(rgb, 1, 3, f);
        }
    }
    bool ok = !ferror(f);
    return fclose(f) == 0 && ok;
}

static bool write_frame(DisplayDump *p) {
    char path[512];
    int  n = snprintf(path, sizeof path, "%s%05u.ppm", p->prefix, p->frame);
    return n > 0 && (size_t)n < sizeof path && write_ppm(p, path);
}
#else
static bool write_frame(DisplayDump *p) { (void)p; return false; }
#endif

static bool dump_present(void *ctx, Display *d, const uint8_t *pixels,
                         uint32_t stride, const GfxRect *changed, unsigned count) {
    DisplayDump *p = ctx;
    GfxSurface   s;
    GfxImage     img = { pixels, stride, p->width, p->height, p->format };
    if (!gfx_surface_init(&s, p->panel, p->width, p->height, p->format)) return false;
    for (unsigned i = 0; i < count; i++) {
        GfxRect r = changed[i];
        gfx_stamp(&s, r.x0, r.y0, &img, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0,
                  GFX_COPY, 0, 0, 0);
    }
    bool ok = !p->prefix || write_frame(p);
    p->frame++;
    if (ok) display_sent(d);
    return ok;
}

static void dump_palette(void *ctx, const uint32_t *rgb) {
    DisplayDump *p = ctx;
    memcpy(p->rgb, rgb, sizeof p->rgb);
}

const DisplayBackend display_dump = { dump_present, dump_palette, NULL };
