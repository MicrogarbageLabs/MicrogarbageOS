/* ============================================================
 *  test_hxuu_guest.c — hxuui on a guest's display, run natively
 *
 *  hxuui tests its windows and its own drawing. Tested here is
 *  what this repo adds, examples/common/guest/hxuu_guest.c: its
 *  drawing functions, through gfx.h's calls and the drawing core,
 *  must give hxuui's own pixels, whatever the clip; and each key
 *  event must reach the windows as the right key.
 *
 *  hxuui is a release that examples/common/get-hxuui.sh fetches.
 *  Without it this is skipped.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "hxuu_guest"
#include "hxtests.h"

#if !__has_include("hxuui.h")

HXTEST(hxuui_is_here) { hxtests_skip("needs examples/common/get-hxuui.sh to have been run"); }

#else

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* hxuui's own drawing, with the names it has. */
#include "../../../examples/common/deps/hxuui/src/font.c"
#include "../../../examples/common/deps/hxuui/src/draw.c"
#include "../../../examples/common/deps/hxuui/src/shapes.c"

/* The guest's, and hxuui's windows drawn with it, as port_... */
#define hxuu_surface_init port_surface_init
#define hxuu_clip port_clip
#define hxuu_unclip port_unclip
#define hxuu_fill port_fill
#define hxuu_frame port_frame
#define hxuu_round port_round
#define hxuu_round_fill port_round_fill
#define hxuu_fade port_fade
#define hxuu_text port_text
#define hxuu_text_width port_text_width
#define hxuu_pixel port_pixel
#define hxuu_line port_line
#define hxuu_ellipse port_ellipse
#define hxuu_ellipse_fill port_ellipse_fill
#define hxuu_poly port_poly
#define hxuu_pattern port_pattern
#define hxuu_invert port_invert
#define hxuu_picture port_picture

/* The guest's calls have the core's names: move them out of the way. */
#define gfx_clip guest_clip
#define gfx_unclip guest_unclip
#define gfx_clear guest_clear
#define gfx_pixel guest_pixel
#define gfx_line guest_line
#define gfx_rect guest_rect
#define gfx_ellipse guest_ellipse
#define gfx_invert guest_invert
#define gfx_pattern guest_pattern
#define gfx_text guest_text
#define gfx_stamp guest_stamp
#define input_poll guest_input_poll
#define MICROGARBAGE_VM_RUNTIME_H          /* its calls are RISC-V's */
#define SYS_TICKS_NOW 1043
#define SYS_SLEEP_UNTIL 1046
static uint32_t g_clock = 0xFFFFFFF0u;     /* soon round to 0 */
static uint32_t _vm_sys0(uint32_t call) { (void)call; return g_clock; }
static uint32_t _vm_sys1(uint32_t call, uint32_t a) {
    if (call == SYS_SLEEP_UNTIL && (int32_t)(a - g_clock) > 0) g_clock = a;
    return 0;
}

/* The header's again, under the new names. */
int  port_surface_init(hxuu_surface *s, void *pixels, int width, int height, int format);
void port_clip(hxuu_surface *s, hxuu_box box);
void port_unclip(hxuu_surface *s);
void port_fill(hxuu_surface *s, int x, int y, int w, int h, int color);
void port_frame(hxuu_surface *s, int x, int y, int w, int h, int color);
void port_round(hxuu_surface *s, int x, int y, int w, int h, int radius, int color);
void port_round_fill(hxuu_surface *s, int x, int y, int w, int h, int radius, int color);
void port_fade(hxuu_surface *s, int x, int y, int w, int h, int color);
int  port_text(hxuu_surface *s, int x, int y, const char *text, int scale, int color);
int  port_text_width(const char *text, int scale);
#include "../../../examples/common/deps/hxuui/src/gui.c"
#include "../../../examples/common/guest/hxuu_guest.c"
#undef hxuu_surface_init
#undef hxuu_clip
#undef hxuu_unclip
#undef hxuu_fill
#undef hxuu_frame
#undef hxuu_round
#undef hxuu_round_fill
#undef hxuu_fade
#undef hxuu_text
#undef hxuu_text_width
#undef hxuu_pixel
#undef hxuu_line
#undef hxuu_ellipse
#undef hxuu_ellipse_fill
#undef hxuu_poly
#undef hxuu_pattern
#undef hxuu_invert
#undef hxuu_picture
#undef gfx_clip
#undef gfx_unclip
#undef gfx_clear
#undef gfx_pixel
#undef gfx_line
#undef gfx_rect
#undef gfx_ellipse
#undef gfx_invert
#undef gfx_pattern
#undef gfx_text
#undef gfx_stamp
#include "gfx/gfx.h"

/* ---- the guest's side of the calls ---- */

#define W 75
#define H 41

static uint8_t       g_px[GFX_BYTES(W, H, 8)], g_own_px[HXUU_BYTES(W, H, 8)];
static GfxSurface    g_s;                  /* what the host draws on */
static hxuu_surface  g_own, g_port;
static int           g_format = 1, g_shown;
static InputEvent    g_event[64];
static int           g_event_at, g_event_count;
GfxScreenInfo gfx_screen;

int gfx_open(void) {
    memset(g_px, 0, sizeof g_px);
    gfx_surface_init(&g_s, g_px, W, H, (unsigned)g_format);
    gfx_screen = (GfxScreenInfo){ .width = W, .height = H, .format = (uint8_t)g_format, .scale = 1 };
    return 0;
}
void gfx_close(void) {}
int  gfx_present(uint32_t flags) { (void)flags; g_shown++; return 0; }
void guest_clip(int x, int y, int w, int h) { gfx_clip(&g_s, x, y, w, h); }
void guest_unclip(void) { gfx_unclip(&g_s); }
void guest_pixel(int x, int y, int c) { gfx_pixel(&g_s, x, y, (uint8_t)c); }
void guest_line(int x0, int y0, int x1, int y1, int c) { gfx_line(&g_s, x0, y0, x1, y1, (uint8_t)c); }
void guest_rect(int x, int y, int w, int h, int c) { gfx_rect(&g_s, x, y, w, h, (uint8_t)c); }
void guest_invert(int x, int y, int w, int h) { gfx_invert(&g_s, x, y, w, h, 0xFF); }
void guest_ellipse(int cx, int cy, int rx, int ry, int c) { gfx_ellipse(&g_s, cx, cy, rx, ry, (uint8_t)c); }
void gfx_fill_ellipse(int cx, int cy, int rx, int ry, int c) { gfx_ellipse_fill(&g_s, cx, cy, rx, ry, (uint8_t)c); }
void guest_pattern(int x, int y, int w, int h, const uint8_t rows[8], int fg, int bg) {
    gfx_pattern(&g_s, x, y, w, h, rows, (uint8_t)fg, (uint8_t)bg);
}
void gfx_polyline(const GfxPoint *p, unsigned n, int c) { gfx_poly(&g_s, p, n, GFX_POLY_OPEN, (uint8_t)c); }
void gfx_polygon(const GfxPoint *p, unsigned n, int c) { gfx_poly(&g_s, p, n, GFX_POLY_CLOSED, (uint8_t)c); }
void gfx_fill_polygon(const GfxPoint *p, unsigned n, int c) { gfx_poly(&g_s, p, n, GFX_POLY_FILLED, (uint8_t)c); }
void gfx_fill_rect(int x, int y, int w, int h, int c) { gfx_fill(&g_s, x, y, w, h, (uint8_t)c); }
void gfx_round_rect(int x, int y, int w, int h, int r, int c) { gfx_round(&g_s, x, y, w, h, r, (uint8_t)c); }
void gfx_fill_round_rect(int x, int y, int w, int h, int r, int c) { gfx_round_fill(&g_s, x, y, w, h, r, (uint8_t)c); }
int guest_text(int x, int y, const char *t, int font, int scale, int fg, int bg) {
    return gfx_text(&g_s, x, y, t, (unsigned)strlen(t), font, scale, (uint8_t)fg, (uint8_t)bg, bg >= 0);
}
int gfx_text_size(const char *t, int font, int scale) { return gfx_text_width(t, (unsigned)strlen(t), font, scale); }
void guest_stamp(int x, int y, const GfxPicture *p, int sx, int sy, int w, int h, int mode, int fg, int bg, int key) {
    GfxImage im = { p->pixels, p->stride, (uint16_t)(sx + w), (uint16_t)(sy + h), p->format };
    HXREQUIRE(gfx_stamp(&g_s, x, y, &im, sx, sy, w, h, mode, (uint8_t)fg, (uint8_t)bg, (uint8_t)key));
}
int  input_open(void) { g_event_at = g_event_count = 0; return 0; }
void input_close(void) {}
int  input_poll(InputEvent *e) {
    if (g_event_at == g_event_count) { g_event_at = g_event_count = 0; return 0; }
    *e = g_event[g_event_at++];
    return 1;
}

/* ---- the drawing ---- */

static uint32_t g_rng = 1;
static uint32_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return g_rng; }
static int between(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }

static bool same_picture(void) {
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) if (gfx_get(&g_s, x, y) != hxuu_get(&g_own, x, y)) return false;
    return true;
}

HXTEST(it_draws_what_hxuui_draws) {
    static uint8_t image[60 * 30];
    static int     used[17];
    for (unsigned i = 0; i < sizeof image; i++) image[i] = (uint8_t)rnd();
    for (int round = 0; round < 40000; round++) {
        if (round % 200 == 0) {
            g_format = round % 400 ? 8 : 1;
            HXREQUIRE_EQ_INT(gfx_open(), 0);
            HXREQUIRE(hxuu_surface_init(&g_own, g_own_px, W, H, g_format));
            memset(g_own_px, 0, sizeof g_own_px);
            HXREQUIRE(port_surface_init(&g_port, NULL, W, H, g_format));
        }
        int x = between(-20, W), y = between(-20, H), w = between(-2, 60), h = between(-2, 40);
        int c = between(0, 255), c2 = between(0, 255), op = between(0, 16);
        if (rnd() % 3 == 0) c = 0;
        used[op]++;
        switch (op) {
        case 0: {
            hxuu_box b = { (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h };
            hxuu_clip(&g_own, b); port_clip(&g_port, b);
            HXREQUIRE(memcmp(&g_own.clip, &g_port.clip, sizeof g_own.clip) == 0);
            break;
        }
        case 1: hxuu_unclip(&g_own); port_unclip(&g_port); break;
#define BOTH(name, ...) hxuu_##name(&g_own, __VA_ARGS__); port_##name(&g_port, __VA_ARGS__); break
        case 2: BOTH(fill, x, y, w, h, c);
        case 3: BOTH(frame, x, y, w, h, c);
        case 4: { int r = between(-1, 20); BOTH(round, x, y, w, h, r, c); }
        case 5: { int r = between(-1, 20); BOTH(round_fill, x, y, w, h, r, c); }
        case 6: BOTH(fade, x, y, w, h, c);
        case 7: BOTH(pixel, x, y, c);
        case 8: BOTH(line, x, y, x + w, y + h, c);
        case 9: BOTH(ellipse, x, y, w, h, c);
        case 10: BOTH(ellipse_fill, x, y, w, h, c);
        case 11: BOTH(pattern, x, y, w, h, image, c, c2);
        case 12: BOTH(invert, x, y, w, h, 0xFF);
        case 13: {
            hxuu_point p[40];                  /* past the most there may be */
            int n = rnd() % 20 ? between(0, 8) : 40, kind = between(0, 2);
            for (int i = 0; i < n; i++) p[i] = (hxuu_point){ (int16_t)between(-9, W + 9), (int16_t)between(-9, H + 9) };
            BOTH(poly, p, n, kind, c);
        }
        case 14: case 15: {
            int        bits = rnd() & 1 ? 1 : 8, wide = between(1, 60), paper = between(-1, 255);
            hxuu_image im = { image, 60, (uint16_t)wide, (uint16_t)between(1, 30), (uint8_t)bits };
            BOTH(picture, x, y, &im, c, paper);
        }
        default: {
            char t[13] = { 0 };
            int  scale = between(1, 4);
            for (int i = 0; i < 12; i++) t[i] = (char)between(1, 255);
            HXREQUIRE_EQ_INT(hxuu_text_width(t, scale), port_text_width(t, scale));
            HXREQUIRE_EQ_INT(hxuu_text(&g_own, x, y, t, scale, c), port_text(&g_port, x, y, t, scale, c));
            break;
        }
        }
        if (!same_picture()) { printf("round %d, operation %d\n", round, op); HXREQUIRE(!"the same picture"); }
    }
    for (int i = 0; i < 17; i++) HXCHECK(used[i] > 1000);
}

/* ---- the keys ---- */

static char g_name[40];
static int  g_on, g_level = 50, g_pressed;
static void pressed(void) { g_pressed++; }
HXUU_WINDOW(form, "Form",
    HXUU_FIELD("Name", g_name, sizeof g_name),
    HXUU_CHECK("On", &g_on),
    HXUU_SLIDER("Level", &g_level, 0, 100),
    HXUU_BUTTON("Go", pressed));

static void event(int kind, int key, int mods, int text) {
    HXREQUIRE(g_event_count < 64);
    g_event[g_event_count++] = (InputEvent){ (uint8_t)kind, (uint8_t)mods, (uint16_t)key, (uint32_t)text, 0 };
}
static void down(int key) { event(INPUT_DOWN, key, 0, 0); }
static void type(char c) { event(INPUT_DOWN, 0, 0, c); }

HXTEST(sixty_steps_a_second) {
    HXREQUIRE_EQ_INT(hxuu_guest_open(), 0);
    hxuu_show(&form);
    uint32_t start = g_clock;
    for (int i = 0; i < 60; i++) {
        g_clock += 5;                            /* the program's own work */
        hxuu_guest_step();
    }
    HXREQUIRE_EQ_INT(g_clock - start, 1000);
    g_clock += 500;                              /* held up: the lost steps stay lost */
    start = g_clock;
    hxuu_guest_step();
    HXREQUIRE_EQ_INT(g_clock - start, 0);
    for (int i = 0; i < 3; i++) hxuu_guest_step();
    HXREQUIRE_EQ_INT(g_clock - start, 50);
    hxuu_hide(0);
    hxuu_guest_close();
}

HXTEST(keys_reach_the_windows) {
    HXREQUIRE_EQ_INT(hxuu_guest_open(), 0);
    hxuu_show(&form);
    HXREQUIRE_EQ_INT(hxuu_guest_step(), 1);
    HXREQUIRE_EQ_INT(g_shown, 1);
    hxuu_guest_step();
    HXREQUIRE_EQ_INT(g_shown, 1);                /* nothing changed: nothing shown */

    for (const char *t = "abcdefghijklmnopqrstuvwxyz 0123"; *t; t++) type(*t);     /* more than hxuui's queue */
    hxuu_guest_step();
    HXREQUIRE_EQ_STR(g_name, "abcdefghijklmnopqrstuvwxyz 0123");
    down(INPUT_KEY_BACKSPACE);
    event(INPUT_REPEAT, INPUT_KEY_BACKSPACE, 0, 0);
    event(INPUT_UP, 0, 0, 'x');                  /* none of these type */
    event(INPUT_DOWN, INPUT_KEY_A, INPUT_CTRL, 'a');
    event(INPUT_DOWN, 0, 0, 0xE9);
    event(INPUT_KEYBOARD_IN, 0, 0, 0);
    down(INPUT_KEY_F1);
    down(INPUT_KEY_HOME); type('<');
    down(INPUT_KEY_RIGHT); type('1');
    down(INPUT_KEY_LEFT); down(INPUT_KEY_DELETE);
    down(INPUT_KEY_END); type('>');
    hxuu_guest_step();
    HXREQUIRE_EQ_STR(g_name, "<abcdefghijklmnopqrstuvwxyz 01>");

    down(INPUT_KEY_TAB); event(INPUT_DOWN, INPUT_KEY_SPACE, 0, ' ');
    hxuu_guest_step();
    HXREQUIRE_EQ_INT(g_on, 1);
    event(INPUT_DOWN, INPUT_KEY_TAB, INPUT_SHIFT, 0); type('!');
    down(INPUT_KEY_DOWN); down(INPUT_KEY_ENTER);
    hxuu_guest_step();
    HXREQUIRE_EQ_STR(g_name, "<abcdefghijklmnopqrstuvwxyz 01>!");
    HXREQUIRE_EQ_INT(g_on, 0);
    down(INPUT_KEY_DOWN); down(INPUT_KEY_PAGE_UP); down(INPUT_KEY_RIGHT);
    hxuu_guest_step();
    HXREQUIRE_EQ_INT(g_level, 61);
    down(INPUT_KEY_PAGE_DOWN); down(INPUT_KEY_PAGE_DOWN); down(INPUT_KEY_LEFT);
    hxuu_guest_step();
    HXREQUIRE_EQ_INT(g_level, 40);
    down(INPUT_KEY_DOWN); down(INPUT_KEY_PAD_ENTER);
    event(INPUT_REPEAT, INPUT_KEY_PAD_ENTER, 0, 0);          /* held: pressed once */
    down(INPUT_KEY_UP); down(INPUT_KEY_RIGHT);
    hxuu_guest_step();
    HXREQUIRE_EQ_INT(g_pressed, 1);
    HXREQUIRE_EQ_INT(g_level, 41);
    down(INPUT_KEY_ESCAPE);
    HXREQUIRE_EQ_INT(hxuu_guest_step(), 0);
    hxuu_guest_close();
}

#endif /* hxuui.h */

HXTESTS_MAIN()
