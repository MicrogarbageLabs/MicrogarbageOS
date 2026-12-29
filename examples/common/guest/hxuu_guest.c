/* ============================================================
 *  hxuu_guest.c — hxuui on a guest's display. See hxuu_guest.h.
 *
 *  hxuui's gui.c calls the functions of its hxuu_draw.h. Here they
 *  write gfx.h's commands instead of pixels, in place of hxuui's own
 *  draw.c, font.c and shapes.c.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#include "hxuu_guest.h"
#include "gfx.h"
#include "input.h"
#include "vm_runtime.h"

/* ---- the drawing ---- */

int hxuu_surface_init(hxuu_surface *s, void *pixels, int width, int height, int format) {
    s->pixels = pixels;                /* nothing is written there */
    s->stride = 0;
    s->width  = (uint16_t)width;
    s->height = (uint16_t)height;
    s->format = (uint8_t)format;
    s->clip = (hxuu_box){ 0, 0, (int16_t)width, (int16_t)height };
    return 1;
}

void hxuu_unclip(hxuu_surface *s) {
    s->clip = (hxuu_box){ 0, 0, (int16_t)s->width, (int16_t)s->height };
    gfx_unclip();
}

void hxuu_clip(hxuu_surface *s, hxuu_box b) {
    int x0 = b.x > 0 ? b.x : 0, x1 = b.x + b.w < s->width ? b.x + b.w : s->width;
    int y0 = b.y > 0 ? b.y : 0, y1 = b.y + b.h < s->height ? b.y + b.h : s->height;
    if (x0 >= x1 || y0 >= y1) x0 = y0 = x1 = y1 = 0;
    s->clip = (hxuu_box){ (int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0), (int16_t)(y1 - y0) };
    gfx_clip(x0, y0, x1 - x0, y1 - y0);
}

void hxuu_fill(hxuu_surface *s, int x, int y, int w, int h, int color) {
    (void)s; gfx_fill_rect(x, y, w, h, color);
}
void hxuu_frame(hxuu_surface *s, int x, int y, int w, int h, int color) {
    (void)s; gfx_rect(x, y, w, h, color);
}
void hxuu_round(hxuu_surface *s, int x, int y, int w, int h, int radius, int color) {
    (void)s; gfx_round_rect(x, y, w, h, radius, color);
}
void hxuu_round_fill(hxuu_surface *s, int x, int y, int w, int h, int radius, int color) {
    (void)s; gfx_fill_round_rect(x, y, w, h, radius, color);
}

void hxuu_fade(hxuu_surface *s, int x, int y, int w, int h, int color) {
    /* Two rows of it; which pixels depends on the place on the screen. */
    static const uint32_t k_rows[2] = { 0x88888888u, 0x22222222u };
    static const GfxPicture k_mesh = { k_rows, 4, GFX_1BIT };
    int x1 = x + w, y1 = y + h;
    (void)s;
    for (int j = y; j < y1; j = (j | 1) + 1)
        for (int i = x; i < x1; i += 32 - (i & 3)) {
            int left = x1 - i, down = 2 - (j & 1), wide = 32 - (i & 3);
            if (down > y1 - j) down = y1 - j;
            gfx_stamp(i, j, &k_mesh, i & 3, j & 1, left < wide ? left : wide, down, GFX_MASK, color, 0, 0);
        }
}

int hxuu_text(hxuu_surface *s, int x, int y, const char *text, int scale, int color) {
    (void)s;
    return gfx_text(x, y, text, GFX_FONT_PROP, scale, color, -1);
}
int hxuu_text_width(const char *text, int scale) { return gfx_text_size(text, GFX_FONT_PROP, scale); }

/* ---- more, for canvases ---- */

void hxuu_pixel(hxuu_surface *s, int x, int y, int color) { (void)s; gfx_pixel(x, y, color); }
void hxuu_line(hxuu_surface *s, int x0, int y0, int x1, int y1, int color) {
    (void)s; gfx_line(x0, y0, x1, y1, color);
}
void hxuu_ellipse(hxuu_surface *s, int cx, int cy, int rx, int ry, int color) {
    (void)s; gfx_ellipse(cx, cy, rx, ry, color);
}
void hxuu_ellipse_fill(hxuu_surface *s, int cx, int cy, int rx, int ry, int color) {
    (void)s; gfx_fill_ellipse(cx, cy, rx, ry, color);
}
void hxuu_pattern(hxuu_surface *s, int x, int y, int w, int h, const uint8_t rows[8], int ink, int paper) {
    (void)s; gfx_pattern(x, y, w, h, rows, ink, paper);
}

void hxuu_invert(hxuu_surface *s, int x, int y, int w, int h, int with) {
    (void)s;
    if (with) gfx_invert(x, y, w, h);            /* every bit, whichever were asked for */
}

void hxuu_poly(hxuu_surface *s, const hxuu_point *p, int count, int kind, int color) {
    GfxPoint at[HXUU_MAX_POINTS];
    (void)s;
    if (count > HXUU_MAX_POINTS) count = HXUU_MAX_POINTS;
    if (count < 1) return;
    for (int i = 0; i < count; i++) at[i] = (GfxPoint){ p[i].x, p[i].y };
    if (kind == HXUU_FILLED) gfx_fill_polygon(at, (unsigned)count, color);
    else if (kind == HXUU_CLOSED) gfx_polygon(at, (unsigned)count, color);
    else gfx_polyline(at, (unsigned)count, color);
}

void hxuu_picture(hxuu_surface *s, int x, int y, const hxuu_image *im, int ink, int paper) {
    GfxPicture pic = { im->pixels, im->stride, im->format };
    int mode = im->format == HXUU_8BIT ? paper < 0 ? GFX_COPY : GFX_KEYED : paper < 0 ? GFX_MASK : GFX_OPAQUE;
    if (im->format == HXUU_8BIT && s->format != HXUU_8BIT) return;
    gfx_stamp(x, y, &pic, 0, 0, im->width, im->height, mode, ink, paper < 0 ? 0 : paper, paper < 0 ? 0 : paper);
}

/* ---- running it ---- */

static int      g_keys;                /* there's an input to read */
static uint32_t g_next;                /* when the next step is due */
static unsigned g_steps;

static void send(void *ctx, const hxuu_surface *s, const hxuu_box *changed, int count) {
    (void)ctx; (void)s; (void)changed; (void)count;      /* the host knows what changed */
    gfx_present(0);
}

/* hxuui's key for an event, or 0. */
static int key_of(const InputEvent *e) {
    static const struct { uint8_t from, to; } k_keys[] = {
        { INPUT_KEY_UP, HXUU_KEY_UP }, { INPUT_KEY_DOWN, HXUU_KEY_DOWN },
        { INPUT_KEY_LEFT, HXUU_KEY_LEFT }, { INPUT_KEY_RIGHT, HXUU_KEY_RIGHT },
        { INPUT_KEY_HOME, HXUU_KEY_HOME }, { INPUT_KEY_END, HXUU_KEY_END },
        { INPUT_KEY_PAGE_UP, HXUU_KEY_PAGE_UP }, { INPUT_KEY_PAGE_DOWN, HXUU_KEY_PAGE_DOWN },
        { INPUT_KEY_BACKSPACE, HXUU_KEY_BACKSPACE }, { INPUT_KEY_DELETE, HXUU_KEY_DELETE },
        { INPUT_KEY_ENTER, HXUU_KEY_ENTER }, { INPUT_KEY_PAD_ENTER, HXUU_KEY_ENTER },
        { INPUT_KEY_ESCAPE, HXUU_KEY_ESCAPE },
    };
    if (e->text >= ' ' && e->text <= '~')
        return e->mods & (INPUT_CTRL | INPUT_ALT | INPUT_GUI) ? 0 : (int)e->text;
    if (e->key == INPUT_KEY_TAB) return e->mods & INPUT_SHIFT ? HXUU_KEY_BACK_TAB : HXUU_KEY_TAB;
    for (unsigned i = 0; i < sizeof k_keys / sizeof k_keys[0]; i++)
        if (k_keys[i].from == e->key) return k_keys[i].to;
    return 0;
}

int hxuu_guest_open(void) {
    static uint8_t none;
    int r = gfx_open();
    if (r < 0) return r;
    hxuu_screen screen = { .pixels = &none, .width = gfx_screen.width, .height = gfx_screen.height,
                           .format = gfx_screen.format, .scale = gfx_screen.scale, .send = send };
    hxuu_open(&screen);
    if (gfx_screen.grey)               /* shades that a panel with only four has too */
        hxuu_colors = (hxuu_color_set){ .paper = 255, .ink = 0, .title = 85, .title_ink = 255,
                                        .focus = 0, .focus_ink = 255, .line = 85, .fill = 85 };
    g_keys = input_open() >= 0;
    g_next = _vm_sys0(SYS_TICKS_NOW);
    return 0;
}

void hxuu_guest_close(void) {
    if (g_keys) input_close();
    g_keys = 0;
    gfx_close();
}

int hxuu_guest_step(void) {
    InputEvent e;
    while (g_keys && input_poll(&e)) {
        int key = e.kind == INPUT_DOWN || e.kind == INPUT_REPEAT ? key_of(&e) : 0;
        if (e.kind == INPUT_REPEAT) key |= HXUU_REPEAT;
        if (key & ~HXUU_REPEAT && !hxuu_key(key)) {      /* its queue is full: let it catch up */
            if (!hxuu_step()) return 0;
            hxuu_key(key);
        }
    }
    if (!hxuu_step()) return 0;
    g_next += 16 + (g_steps++ % 3u != 0);        /* 60 a second: three in 50 ms */
    uint32_t now = _vm_sys0(SYS_TICKS_NOW);
    if ((int32_t)(g_next - now) < 0) g_next = now;       /* late: no catching up */
    _vm_sys1(SYS_SLEEP_UNTIL, g_next);
    return 1;
}
