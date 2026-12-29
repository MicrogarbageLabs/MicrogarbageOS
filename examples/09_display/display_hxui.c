/* ============================================================
 *  display_hxui.c — a small display in a window, drawn by hxui
 *  See display_hxui.h. Public domain (CC0). No warranty.
 *
 *  present() runs on the thread that draws. It posts the frame to
 *  the window's thread and returns; the pixels and rectangles stay
 *  put until display_sent(), so nothing is copied on the way. One
 *  frame is in flight at a time.
 * ============================================================ */

#include "display_hxui.h"

#include "hxui.h"
#include "input/input_events.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MARGIN 12                      /* round the panel, in window pixels */

typedef struct {
    Display       *display;            /* NULL: no frame */
    const uint8_t *pixels;
    uint32_t       stride;
    const GfxRect *rects;
    unsigned       count;
} Frame;

struct DisplayHxui {
    DisplayHxuiConfig cfg;
    hxu              *ui;
    hxu_surface      *panel;
    hxu_image        *image;           /* the panel, scaled up */
    uint8_t          *block;           /* one rectangle of it, R G B A */
    uint32_t          rgb[256];

    Frame             next;            /* written by the drawing thread, and
                                        * read here once show() is posted */
    /* The window's thread only: */
    Frame             now;             /* the frame in flight */
    bool              uploaded;
    uint64_t          due;             /* when the bus is done, or when to stop
                                        * waiting for the window to be drawn */
    GfxRect           last[GFX_DIRTY_MAX];
    unsigned          last_count;

    uint8_t           held[256 / 8];   /* what the keyboard was told is down */
    bool              caps;
};

/* ---- the window's thread ---- */

static void put_dot(const DisplayHxui *w, uint8_t *at, size_t row, uint32_t c, uint32_t gap) {
    int  s = w->cfg.scale;
    bool dots = w->cfg.dots && s >= 3;
    for (int y = 0; y < s; y++, at += row) {
        for (int x = 0; x < s; x++) {
            uint32_t v = dots && (x == s - 1 || y == s - 1) ? gap : c;
            at[x * 4 + 0] = (uint8_t)(v >> 16);
            at[x * 4 + 1] = (uint8_t)(v >> 8);
            at[x * 4 + 2] = (uint8_t)v;
            at[x * 4 + 3] = 255;
        }
    }
}

static void upload(DisplayHxui *w) {
    int  s = w->cfg.scale;
    bool one = w->cfg.format == GFX_1BIT;
    for (unsigned i = 0; i < w->now.count; i++) {
        GfxRect r = w->now.rects[i];
        int     cols = r.x1 - r.x0, rows = r.y1 - r.y0;
        size_t  row = (size_t)cols * (size_t)s * 4u;
        for (int y = 0; y < rows; y++) {
            const uint8_t *src = w->now.pixels + (size_t)(r.y0 + y) * w->now.stride;
            uint8_t       *at = w->block + (size_t)y * (size_t)s * row;
            for (int x = r.x0; x < r.x1; x++, at += (size_t)s * 4u) {
                uint32_t c, gap;
                if (one) {
                    c = (src[x >> 3] << (x & 7)) & 0x80 ? w->cfg.ink : w->cfg.paper;
                    gap = w->cfg.paper;
                } else {
                    c = w->rgb[src[x]];
                    gap = w->cfg.grey ? w->cfg.paper : (c >> 1) & 0x7F7F7F;     /* half as bright */
                }
                put_dot(w, at, row, c, gap);
            }
        }
        hxu_image_update(w->image, r.x0 * s, r.y0 * s, cols * s, rows * s, w->block, 0);
    }
    memcpy(w->last, w->now.rects, w->now.count * sizeof w->last[0]);
    w->last_count = w->now.count;
    w->uploaded = true;
    hxu_invalidate(w->panel);
}

static void done(DisplayHxui *w) {
    Display *d = w->now.display;
    w->now.display = NULL;
    display_sent(d);                   /* the other thread may present again at once */
}

static void show(hxu *ui, void *arg) {
    DisplayHxui *w = arg;
    uint64_t     now = hxu_time_us(ui);
    w->now = w->next;
    w->uploaded = false;
    if (w->cfg.bus_khz) {
        uint64_t bits = 0;
        for (unsigned i = 0; i < w->now.count; i++) {
            GfxRect r = w->now.rects[i];
            bits += (uint64_t)(r.x1 - r.x0) * (uint64_t)(r.y1 - r.y0) *
                    (w->cfg.format == GFX_1BIT ? 1u : w->cfg.grey ? w->cfg.grey : 16u) + 88u;
        }
        w->due = now + bits * 1000u / w->cfg.bus_khz;
    } else {
        upload(w);
        w->due = now + 100000;         /* a minimized window isn't drawn */
    }
    hxu_wake_at(ui, w->due);
}

static void wake(DisplayHxui *w) {
    if (!w->now.display) return;
    if (hxu_time_us(w->ui) < w->due) { hxu_wake_at(w->ui, w->due); return; }
    if (!w->uploaded) upload(w);
    done(w);
}

static int root_events(hxu_surface *s, hxu_event *e) {
    if (e->type == HXU_EV_WAKE) wake(hxu_user(s));
    return 0;
}

/* ---- keys: hxui's to a USB keyboard's ---- */

/* hxui names a printable key by what it types unshifted, so this is its place
 * on a US keyboard; on another layout, some keys land elsewhere. */
static uint8_t usage_of(uint32_t key) {
    static const char k_typed[] = "1234567890\r\x1B\b\t -=[]\\\x01;'`,./";
    static const uint8_t k_moves[] = {                     /* from HXU_KEY_LEFT */
        INPUT_KEY_LEFT, INPUT_KEY_RIGHT, INPUT_KEY_UP, INPUT_KEY_DOWN, INPUT_KEY_HOME, INPUT_KEY_END,
        INPUT_KEY_PAGE_UP, INPUT_KEY_PAGE_DOWN, INPUT_KEY_INSERT,
        INPUT_KEY_LEFT_SHIFT, INPUT_KEY_LEFT_CTRL, INPUT_KEY_LEFT_ALT, INPUT_KEY_LEFT_GUI,
    };
    if (key >= 'a' && key <= 'z') return (uint8_t)(INPUT_KEY_A + (key - 'a'));
    if (key == HXU_KEY_DELETE) return INPUT_KEY_DELETE;
    if (key >= HXU_KEY_LEFT && key <= HXU_KEY_SUPER) return k_moves[key - HXU_KEY_LEFT];
    if (key >= HXU_KEY_F1 && key < HXU_KEY_F1 + 12) return (uint8_t)(INPUT_KEY_F1 + (key - HXU_KEY_F1));
    const char *at = key && key < 128 ? strchr(k_typed, (int)key) : NULL;
    return at ? (uint8_t)(INPUT_KEY_1 + (at - k_typed)) : 0;
}

static void give_key(DisplayHxui *w, uint8_t usage, bool down) {
    if (((w->held[usage / 8] >> (usage % 8)) & 1) == down) return;
    if (usb_sim_key(w->cfg.keyboard, usage, down)) w->held[usage / 8] ^= (uint8_t)(1u << (usage % 8));
}

static int on_key(DisplayHxui *w, const hxu_key *k, bool down) {
    if (k->key == HXU_KEY_F1 + 10) {
        if (down && !k->repeat) w->cfg.show_changed = !w->cfg.show_changed;
        hxu_invalidate(w->panel);
        return 1;
    }
    if (!w->cfg.keyboard) return 0;
    if (k->key == HXU_KEY_F1 + 11) {
        if (down && !k->repeat) {
            w->cfg.unplugged = !w->cfg.unplugged;
            memset(w->held, 0, sizeof w->held);
            w->caps = false;
            usb_sim_plug(w->cfg.keyboard, !w->cfg.unplugged);
        }
        return 1;
    }
    /* hxui has no Caps Lock key, only whether it's on. The keyboard's own is
     * struck to agree before the key it matters to. */
    bool caps = (k->mods & HXU_MOD_CAPS) != 0;
    if (down && caps != w->caps) {
        w->caps = caps;
        give_key(w, INPUT_KEY_CAPS_LOCK, true);
        give_key(w, INPUT_KEY_CAPS_LOCK, false);
    }
    uint8_t usage = usage_of(k->key);
    /* hxui doesn't say when the window loses the keyboard, so a key let go
     * elsewhere (Alt, after Alt+Tab) would stay down. Any other key's event
     * says which modifiers really are. */
    if (usage < INPUT_KEY_LEFT_CTRL) {
        if (!(k->mods & HXU_MOD_CTRL))  give_key(w, INPUT_KEY_LEFT_CTRL, false);
        if (!(k->mods & HXU_MOD_SHIFT)) give_key(w, INPUT_KEY_LEFT_SHIFT, false);
        if (!(k->mods & HXU_MOD_ALT))   give_key(w, INPUT_KEY_LEFT_ALT, false);
        if (!(k->mods & HXU_MOD_SUPER)) give_key(w, INPUT_KEY_LEFT_GUI, false);
    }
    if (usage && !k->repeat) give_key(w, usage, down);     /* the device repeats on its own */
    return 1;
}

static int panel_events(hxu_surface *s, hxu_event *e) {
    DisplayHxui *w = hxu_user(s);
    if (e->type == HXU_EV_KEY_DOWN) return on_key(w, e->data, true);
    if (e->type == HXU_EV_KEY_UP)   return on_key(w, e->data, false);
    if (e->type == HXU_EV_BLUR && w->cfg.keyboard)         /* their ups will go elsewhere */
        for (unsigned u = 0; u < 256; u++) give_key(w, (uint8_t)u, false);
    return 0;
}

static void draw_panel(hxu_surface *s, hxu_canvas *c) {
    DisplayHxui *w = hxu_user(s);
    int          k = w->cfg.scale;
    hxu_draw_image(c, w->image, hxu_bounds(s), 0xFFFFFFFFu);
    if (w->cfg.show_changed) {
        for (unsigned i = 0; i < w->last_count; i++) {
            GfxRect  r = w->last[i];
            hxu_rect box = { HXU_DP(r.x0 * k), HXU_DP(r.y0 * k),
                             HXU_DP((r.x1 - r.x0) * k), HXU_DP((r.y1 - r.y0) * k) };
            hxu_stroke(c, box, 0, HXU_DP(2), HXU_RGB(255, 64, 64));
        }
    }
    /* With no bus to wait for, the window's own frame is the pace. */
    if (w->now.display && w->uploaded && !w->cfg.bus_khz) done(w);
}

/* ---- the drawing thread ---- */

static bool present(void *ctx, Display *d, const uint8_t *pixels, uint32_t stride,
                    const GfxRect *changed, unsigned count) {
    DisplayHxui *w = ctx;
    w->next = (Frame){ d, pixels, stride, changed, count };
    return hxu_post(w->ui, show, w) == 0;
}

/* Nothing is in flight when the palette changes, so nobody is reading it. */
static void palette(void *ctx, const uint32_t *rgb) {
    DisplayHxui *w = ctx;
    memcpy(w->rgb, rgb, sizeof w->rgb);
    if (!w->cfg.grey) return;
    for (int i = 0; i < 256; i++) {                        /* from the LCD's ink to its paper */
        uint32_t v = rgb[i] & 255u, c = 0;
        for (int at = 0; at < 24; at += 8)
            c |= ((w->cfg.ink >> at & 255u) * (255u - v) + (w->cfg.paper >> at & 255u) * v) / 255u << at;
        w->rgb[i] = c;
    }
}

const DisplayBackend display_hxui = { present, palette, NULL };

/* ---- open, run, close ---- */

DisplayHxui *display_hxui_open(const DisplayHxuiConfig *cfg) {
    DisplayHxui *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    w->cfg = *cfg;
    if (w->cfg.scale < 1)  w->cfg.scale = 1;
    if (w->cfg.scale > 16) w->cfg.scale = 16;
    int pw = cfg->width * w->cfg.scale, ph = cfg->height * w->cfg.scale;

    w->block = malloc((size_t)pw * (size_t)ph * 4u);
    /* 96 dpi: a unit is a pixel, so the dots come out even. */
    w->ui = hxu_open(&(hxu_desc){
        .title = cfg->title, .width = HXU_DP(pw + 2 * MARGIN), .height = HXU_DP(ph + 2 * MARGIN),
        .flags = HXU_WIN_FIXED_SIZE, .background = HXU_RGB(28, 28, 32), .dpi = 96.0f });
    if (w->ui) w->image = hxu_image_new(w->ui, pw, ph, NULL);
    if (!w->block || !w->ui || !w->image) { display_hxui_close(w); return NULL; }

    hxu_set_user(hxu_root(w->ui), w);
    hxu_set_handler(hxu_root(w->ui), root_events);
    w->panel = hxu_surface_new(hxu_root(w->ui), &(hxu_surface_desc){
        .name = "panel", .anchor = HXU_PIN(0.5, 0.5),
        .l = HXU_DP(-(pw / 2)), .t = HXU_DP(-(ph / 2)),
        .r = HXU_DP(pw - pw / 2), .b = HXU_DP(ph - ph / 2),
        .flags = HXU_FOCUSABLE, .draw = draw_panel, .on = panel_events, .user = w });
    if (!w->panel) { display_hxui_close(w); return NULL; }
    hxu_focus(w->panel);
    return w;
}

void display_hxui_run(DisplayHxui *w) { hxu_run(w->ui); }

static void quit(hxu *ui, void *arg) { (void)arg; hxu_quit(ui, 0); }
void display_hxui_quit(DisplayHxui *w) { hxu_post(w->ui, quit, NULL); }

bool display_hxui_shot(DisplayHxui *w, const char *path) {
    int pw, ph;
    hxu_size_px(w->ui, &pw, &ph);
    uint32_t *px = malloc((size_t)pw * (size_t)ph * 4u);
    FILE     *f = px && hxu_screenshot(w->ui, px) == 0 ? fopen(path, "wb") : NULL;
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", pw, ph);
        for (size_t i = 0; i < (size_t)pw * (size_t)ph; i++) {
            uint8_t c[3] = { (uint8_t)(px[i] >> 16), (uint8_t)(px[i] >> 8), (uint8_t)px[i] };
            fwrite(c, 1, 3, f);
        }
    }
    free(px);
    return f && fclose(f) == 0;
}

void display_hxui_close(DisplayHxui *w) {
    if (!w) return;
    if (w->image) hxu_image_free(w->image);
    if (w->ui) hxu_close(w->ui);
    free(w->block);
    free(w);
}
