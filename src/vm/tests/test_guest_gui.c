/* ============================================================
 *  test_guest_gui.c — the guests' GUI library, run natively
 *
 *  gui.c is included as it is; the guest's gfx.h calls it makes go
 *  straight to the drawing core, on a screen kept here. What matters
 *  most: painting only what changed leaves the same picture as
 *  painting everything.
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "guest_gui"
#include "hxtests.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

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
#define SYS_SLEEP_TICKS 1045
static uint32_t _vm_sys1(uint32_t call, uint32_t a) { (void)call; return a; }
#include "../../../examples/common/guest/gui.c"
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

static uint8_t       g_px[GFX_BYTES(400, 240, 8)], g_kept[sizeof g_px];
static GfxSurface    g_s;
static unsigned      g_format = 1, g_width = 128, g_height = 64, g_scale, g_shown;
static InputEvent    g_event[64];
static int           g_event_at, g_event_count;
GfxScreenInfo gfx_screen;

int gfx_open(void) {
    memset(g_px, 0xA5, sizeof g_px);           /* what the last program left */
    gfx_surface_init(&g_s, g_px, g_width, g_height, g_format);
    gfx_screen.width = (uint16_t)g_width;
    gfx_screen.height = (uint16_t)g_height;
    gfx_screen.format = (uint8_t)g_format;
    gfx_screen.scale = (uint8_t)g_scale;
    return 0;
}
void gfx_close(void) {}
int  gfx_present(uint32_t flags) { (void)flags; g_shown++; return 0; }
void guest_clip(int x, int y, int w, int h) { gfx_clip(&g_s, x, y, w, h); }
void guest_unclip(void) { gfx_unclip(&g_s); }
void guest_clear(int c) { gfx_clear(&g_s, (uint8_t)c); }
void guest_pixel(int x, int y, int c) { gfx_pixel(&g_s, x, y, (uint8_t)c); }
void guest_line(int x0, int y0, int x1, int y1, int c) { gfx_line(&g_s, x0, y0, x1, y1, (uint8_t)c); }
void guest_rect(int x, int y, int w, int h, int c) { gfx_rect(&g_s, x, y, w, h, (uint8_t)c); }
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

/* ---- a program ---- */

static int  g_volume, g_mute, g_wave, g_level, g_pick, g_tick, g_load, g_on, g_count, g_ran;
static char g_label[20], g_first[12], g_name[24], g_code[5];
static const char *const k_waves[] = { "Sine", "Square", "Saw" };
static const char *const k_names[] = { g_first, "two", "three", "four", "five", "six", "seven", "eight", "nine" };
static const uint32_t k_dot_rows[8] = { 0x3C, 0x7E, 0xFF, 0xFF, 0xFF, 0xFF, 0x7E, 0x3C };
static const GfxPicture k_dot = { k_dot_rows, 4, GFX_1BIT };

static void ran(void) { g_ran++; }
static void close_top(void) { g_ran++; gui_hide(NULL); }
static void draw(GuiBox b) {
    gfx_rect(&g_s, b.x, b.y, b.w, b.h, gui_colors.line);
    gfx_line(&g_s, b.x, b.y, b.x + g_tick % (b.w > 0 ? b.w : 1), b.y + b.h - 1, gui_colors.ink);
}

GUI_WINDOW(all, "Everything",
    GUI_CANVAS(draw, &g_tick),
    GUI_TEXT(g_label, .align = GUI_RIGHT),
    GUI_SLIDER("Volume", &g_volume, 0, 100),
    GUI_CHECK("Mute", &g_mute, .action = ran),
    GUI_CHOICE("Wave", &g_wave, k_waves, 3),
    GUI_ICON(&k_dot, 8, 8),
    GUI_VALUE("Load", &g_load, .beside = 1, .unit = "%"),
    GUI_LINE(),
    GUI_NUMBER("Level", &g_level, -600, 60, .step = 5, .decimals = 1, .enabled = &g_on),
    GUI_BAR("Load", &g_load, 0, 100),
    GUI_LIST(&g_pick, k_names, 9, .length = &g_count, .action = ran),
    GUI_BUTTON("One", ran),
    GUI_BUTTON("Two", ran, .beside = 1, .enabled = &g_on));

GUI_DIALOG(ask, "Sure?",
    GUI_TEXT("Really?", .align = GUI_CENTER),
    GUI_BUTTON("No", close_top),
    GUI_BUTTON("Yes", close_top, .beside = 1));

GUI_DIALOG(ask_more, g_label,
    GUI_SLIDER("Volume", &g_volume, 0, 100),
    GUI_VALUE("", &g_load, .scale = 2));

GUI_DIALOG(form, "Form",
    GUI_FIELD("Name", g_name, sizeof g_name),
    GUI_FIELD("Code", g_code, sizeof g_code, .accept = "0123456789", .enabled = &g_on, .action = ran),
    GUI_CHECK("Mute", &g_mute),
    GUI_FIELD("", g_name, sizeof g_name),      /* the same text again */
    GUI_BUTTON("OK", close_top, .beside = 1));

static void start(unsigned width, unsigned height, unsigned format) {
    g_width = width; g_height = height; g_format = format;
    g_volume = 40; g_mute = g_wave = g_level = g_pick = g_tick = g_ran = 0;
    g_load = 10; g_on = 1; g_count = 9; g_shown = 0;
    strcpy(g_label, "ready");
    strcpy(g_first, "one");
    memset(g_name, 0, sizeof g_name);
    memset(g_code, 0, sizeof g_code);
    HXREQUIRE_EQ_INT(gui_open(), 0);
}

static void key(int k, int mods) {
    HXREQUIRE(g_event_count < 64);
    InputEvent e = { INPUT_DOWN, (uint8_t)mods, (uint16_t)k, 0, 0 };
    g_event[g_event_count++] = e;
}
static void letter(char c) {
    HXREQUIRE(g_event_count < 64);
    InputEvent e = { INPUT_DOWN, 0, 0, (uint32_t)(unsigned char)c, 0 };
    g_event[g_event_count++] = e;
}
static void type(const char *t) {
    while (*t) letter(*t++);
    gui_step();
}
static int press_key(int k) { key(k, 0); return gui_step(); }

/* What's on the screen is what painting all of it gives. */
static bool same_as_all(void) {
    uint32_t n = GFX_BYTES(g_width, g_height, g_format);
    memcpy(g_kept, g_px, n);
    memset(g_px, 0xA5, n);
    gui_redraw();
    gui_step();
    return memcmp(g_kept, g_px, n) == 0;
}

/* The top of what's in view isn't halfway through a row. */
static bool no_row_cut(const GuiWindow *w) {
    int high = inside(w).h;
    for (int i = 0; i < w->count; i++) {
        int y0 = 32767, y1 = 0;                /* its row's */
        for (int k = 0; k < w->count; k++) {
            if (w->state[k].row != w->state[i].row) continue;
            y0 = least(y0, w->state[k].box.y);
            y1 = most(y1, w->state[k].box.y + w->state[k].box.h);
        }
        if (y0 < w->scroll && w->scroll < y1 && y1 - y0 <= high / 2) return false;
    }
    return true;
}

HXTEST(a_change_paints_what_a_full_redraw_would) {
    static const uint16_t k_size[][2] = { { 128, 64 }, { 97, 33 }, { 160, 128 }, { 240, 128 }, { 400, 240 } };
    static const uint8_t k_keys[] = {
        INPUT_KEY_TAB, INPUT_KEY_TAB, INPUT_KEY_UP, INPUT_KEY_DOWN, INPUT_KEY_DOWN, INPUT_KEY_LEFT, INPUT_KEY_RIGHT,
        INPUT_KEY_RIGHT, INPUT_KEY_ENTER, INPUT_KEY_SPACE, INPUT_KEY_PAGE_UP, INPUT_KEY_PAGE_DOWN, INPUT_KEY_ESCAPE,
        INPUT_KEY_HOME, INPUT_KEY_END, INPUT_KEY_BACKSPACE, INPUT_KEY_DELETE };
    srand(5);
    for (int s = 0; s < 10; s++) {
        start(k_size[s / 2][0], k_size[s / 2][1], s & 1 ? 8 : 1);
        all.stay = 1;
        gui_show(&all);
        for (int i = 0; i < 1200; i++) {
            for (int n = rand() % 3; n >= 0; n--)
                switch (rand() % 21) {
                case 0: g_tick++; break;
                case 1: g_volume = rand() % 130 - 10; break;       /* and outside its range */
                case 2: g_load = rand() % 101; break;
                case 3: g_on = !g_on; break;
                case 4: g_count = rand() % 10; break;
                case 5: g_pick = rand() % 11 - 1; break;
                case 6: g_label[0] = (char)('a' + rand() % 26); break;
                case 7: g_first[0] = (char)('a' + rand() % 26); break;
                case 8: if (rand() % 4 == 0) gui_show(rand() % 2 ? &ask : &ask_more); break;
                case 9: if (rand() % 4 == 0) gui_hide(&ask); break;
                case 10: if (rand() % 3 == 0) gui_show(&form); break;
                case 11: if (rand() % 3 == 0) memset(g_name, 'i', (size_t)rand() % sizeof g_name); break;
                case 12: if (rand() % 3 == 0) g_name[rand() % (int)(sizeof g_name - 1)] = 0; break;
                case 13: if (rand() % 4 == 0) gui_resize(rand() % 5); break;
                case 14: case 15: case 16: letter((char)(' ' + rand() % 95)); break;
                default: key(k_keys[(unsigned)rand() % sizeof k_keys], rand() % 4 ? 0 : INPUT_SHIFT); break;
                }
            HXREQUIRE_EQ_INT(gui_step(), 1);
            HXREQUIRE(same_as_all());
            HXREQUIRE(no_row_cut(&all));
        }
        all.stay = 0;
    }
}

HXTEST(nothing_is_shown_when_nothing_changes) {
    start(128, 64, 1);
    gui_show(&all);
    gui_step();
    HXREQUIRE_EQ_INT(g_shown, 1u);
    for (int i = 0; i < 20; i++) gui_step();
    HXREQUIRE_EQ_INT(g_shown, 1u);
    g_tick++;
    gui_step();
    HXREQUIRE_EQ_INT(g_shown, 2u);
}

HXTEST(everything_can_change_at_once) {
    start(400, 240, 1);
    gui_show(&all);
    gui_step();
    for (int i = 0; i < 20; i++) {
        g_tick++; g_volume++; g_mute = !g_mute; g_wave = i % 3; g_level += 5; g_load++; g_pick = i % 9;
        g_on = i & 1;
        gui_step();
        HXREQUIRE(same_as_all());
    }
}

HXTEST(keys_change_values_and_keep_them_in_range) {
    start(240, 128, 1);
    gui_show(&all);
    gui_step();
    press_key(INPUT_KEY_RIGHT);
    HXREQUIRE_EQ_INT(g_volume, 41);
    press_key(INPUT_KEY_PAGE_DOWN);
    HXREQUIRE_EQ_INT(g_volume, 31);
    for (int i = 0; i < 9; i++) press_key(INPUT_KEY_PAGE_UP);
    HXREQUIRE_EQ_INT(g_volume, 100);
    press_key(INPUT_KEY_DOWN);
    press_key(INPUT_KEY_SPACE);
    HXREQUIRE_EQ_INT(g_mute, 1);
    HXREQUIRE_EQ_INT(g_ran, 1);
    press_key(INPUT_KEY_DOWN);
    press_key(INPUT_KEY_LEFT);
    HXREQUIRE_EQ_INT(g_wave, 2);               /* round the end */
    press_key(INPUT_KEY_ENTER);
    HXREQUIRE_EQ_INT(g_wave, 0);
    press_key(INPUT_KEY_DOWN);
    press_key(INPUT_KEY_LEFT);
    HXREQUIRE_EQ_INT(g_level, -5);
    press_key(INPUT_KEY_DOWN);                 /* into the list, and along it */
    press_key(INPUT_KEY_DOWN);
    HXREQUIRE_EQ_INT(g_pick, 1);
    press_key(INPUT_KEY_ENTER);
    HXREQUIRE_EQ_INT(g_ran, 2);
}

HXTEST(a_field_takes_what_is_typed) {
    start(240, 128, 1);
    gui_show(&form);
    type("Helo wrld");
    HXREQUIRE_EQ_STR(g_name, "Helo wrld");
    for (int i = 0; i < 6; i++) press_key(INPUT_KEY_LEFT);
    type("l");
    press_key(INPUT_KEY_END);
    for (int i = 0; i < 3; i++) press_key(INPUT_KEY_LEFT);
    type("o");
    HXREQUIRE_EQ_STR(g_name, "Hello world");
    press_key(INPUT_KEY_BACKSPACE);
    press_key(INPUT_KEY_DELETE);
    HXREQUIRE_EQ_STR(g_name, "Hello wld");
    press_key(INPUT_KEY_HOME);
    press_key(INPUT_KEY_BACKSPACE);            /* nothing before it */
    press_key(INPUT_KEY_LEFT);
    press_key(INPUT_KEY_DELETE);
    type("J");
    HXREQUIRE_EQ_STR(g_name, "Jello wld");
    press_key(INPUT_KEY_END);
    press_key(INPUT_KEY_DELETE);               /* nor after */
    press_key(INPUT_KEY_RIGHT);
    type("!");
    HXREQUIRE_EQ_STR(g_name, "Jello wld!");
    HXREQUIRE(same_as_all());
}

HXTEST(a_field_types_text_only) {
    start(240, 128, 1);
    gui_show(&form);
    InputEvent e = { INPUT_DOWN, INPUT_CTRL, INPUT_KEY_A, 'a', 0 };
    g_event[g_event_count++] = e;
    e.mods = 0; e.text = 0xE9;                 /* the font has no such letter */
    g_event[g_event_count++] = e;
    e.kind = INPUT_UP; e.text = 'a';
    g_event[g_event_count++] = e;
    e.kind = INPUT_REPEAT; e.text = 'b';
    g_event[g_event_count++] = e;
    e.kind = INPUT_DOWN; e.key = INPUT_KEY_SPACE; e.text = ' ';
    g_event[g_event_count++] = e;
    gui_step();
    HXREQUIRE_EQ_STR(g_name, "b ");
}

HXTEST(a_field_keeps_to_its_size_and_its_characters) {
    start(240, 128, 1);
    gui_show(&form);
    type("abcdefghijklmnopqrstuvwxyz");
    HXREQUIRE_EQ_STR(g_name, "abcdefghijklmnopqrstuvw");
    press_key(INPUT_KEY_ENTER);                /* no action: on to the next */
    HXREQUIRE_EQ_INT(form.focus, 1);
    HXREQUIRE_EQ_INT(g_ran, 0);
    type("1x2-34567");
    HXREQUIRE_EQ_STR(g_code, "1234");
    press_key(INPUT_KEY_ENTER);
    HXREQUIRE_EQ_INT(g_ran, 1);
    HXREQUIRE_EQ_INT(form.focus, 1);
    memset(g_name, 'x', sizeof g_name);        /* a program's mistake: no 0 */
    key(INPUT_KEY_TAB, INPUT_SHIFT);
    gui_step();
    press_key(INPUT_KEY_BACKSPACE);
    HXREQUIRE_EQ_INT(strlen(g_name), 22u);
}

HXTEST(a_field_follows_the_program) {
    start(240, 128, 1);
    gui_show(&form);
    type("four");
    strcpy(g_name, "no");                      /* shorter than where the cursor was */
    gui_step();
    HXREQUIRE_EQ_INT(form.cursor, 2);
    HXREQUIRE(same_as_all());
    type("w");
    HXREQUIRE_EQ_STR(g_name, "now");
    g_name[0] = 0;
    press_key(INPUT_KEY_BACKSPACE);
    type("t");                                 /* and not what was after it */
    HXREQUIRE_EQ_STR(g_name, "t");
    HXREQUIRE(same_as_all());
    strcpy(g_code, "12");                      /* the cursor starts at the end */
    press_key(INPUT_KEY_HOME);
    press_key(INPUT_KEY_TAB);
    type("3");
    HXREQUIRE_EQ_STR(g_code, "123");
}

HXTEST(a_long_text_scrolls_with_its_cursor) {
    start(97, 64, 1);
    gui_show(&form);
    gui_step();
    int room = field_room(control_box(&form, 0, form.state[0].box));
    for (int i = 0; i < 60; i++) {
        if (i < 20) type("W");
        else if (i < 40) press_key(INPUT_KEY_LEFT);
        else if (i == 40) press_key(INPUT_KEY_END);
        else press_key(INPUT_KEY_BACKSPACE);
        int before = 0, after = 0;
        for (int k = form.from; k < form.cursor; k++) before += char_width(g_name[k]);
        for (int k = form.cursor; g_name[k]; k++) after += char_width(g_name[k]);
        HXREQUIRE(form.from <= form.cursor && before <= room);
        HXREQUIRE(form.cursor == 0 || before > 0);     /* what Backspace would take */
        if (form.from > 0) HXREQUIRE(before + after + char_width('W') > room);
        HXREQUIRE(same_as_all());
    }
    HXREQUIRE_EQ_INT(strlen(g_name), 1u);
}

static char g_long[120];
GUI_WINDOW(wide, "Wide", GUI_FIELD("", g_long, sizeof g_long), GUI_BUTTON("OK", ran));

HXTEST(a_wide_field_shows_a_long_text) {
    start(400, 64, 1);
    memset(g_long, 'i', sizeof g_long - 1);    /* the narrowest letter: the most of them */
    gui_show(&wide);
    gui_step();
    HXREQUIRE(wide.cursor - wide.from > 64);
    press_key(INPUT_KEY_HOME);
    HXREQUIRE(same_as_all());
    press_key(INPUT_KEY_TAB);                  /* and without the keys */
    HXREQUIRE(same_as_all());
}

HXTEST(typing_brings_the_field_into_view) {
    start(128, 40, 1);
    gui_show(&form);
    gui_step();
    form.scroll = 0;
    scroll_to(&form, 100);
    HXREQUIRE(out_of_view(&form) != 0);
    type("a");
    HXREQUIRE_EQ_STR(g_name, "a");
    HXREQUIRE_EQ_INT(out_of_view(&form), 0);
    HXREQUIRE(same_as_all());
}

HXTEST(what_is_greyed_out_is_passed_over) {
    start(400, 240, 1);
    gui_show(&all);
    g_on = 0;
    gui_step();
    HXREQUIRE_EQ_INT(all.focus, 2);
    key(INPUT_KEY_TAB, INPUT_SHIFT);           /* back past Two, to One */
    gui_step();
    HXREQUIRE_EQ_INT(all.focus, 11);
    press_key(INPUT_KEY_RIGHT);
    HXREQUIRE_EQ_INT(all.focus, 11);
    g_on = 1;
    press_key(INPUT_KEY_RIGHT);
    HXREQUIRE_EQ_INT(all.focus, 12);
    g_on = 0;                                  /* it can't keep the keys */
    gui_step();
    HXREQUIRE_EQ_INT(all.focus, 2);
}

HXTEST(a_dialog_has_the_keys_until_it_closes) {
    start(128, 64, 1);
    gui_show(&all);
    gui_step();
    gui_show(&ask);
    press_key(INPUT_KEY_RIGHT);
    HXREQUIRE_EQ_INT(ask.focus, 2);
    HXREQUIRE_EQ_INT(g_volume, 40);
    key(INPUT_KEY_ENTER, 0);                   /* closes it; the next is the window's */
    key(INPUT_KEY_RIGHT, 0);
    HXREQUIRE_EQ_INT(gui_step(), 1);
    HXREQUIRE_EQ_INT(g_ran, 1);
    HXREQUIRE_EQ_INT(g_volume, 41);
    HXREQUIRE(same_as_all());
    HXREQUIRE_EQ_INT(press_key(INPUT_KEY_ESCAPE), 0);
}

HXTEST(letters_are_as_big_as_the_screen_needs) {
    static const struct { unsigned w, h, says; int scale; } k_screens[] = {
        { 128, 64, 0, 1 }, { 240, 128, 0, 1 }, { 319, 240, 0, 1 }, { 320, 199, 0, 1 }, { 320, 200, 0, 2 },
        { 240, 320, 0, 2 }, { 400, 240, 0, 2 }, { 400, 240, 1, 1 }, { 128, 64, 2, 2 }, { 400, 240, 200, 4 } };
    for (unsigned i = 0; i < sizeof k_screens / sizeof k_screens[0]; i++) {
        g_scale = k_screens[i].says;
        start(k_screens[i].w, k_screens[i].h, 1);
        g_scale = 0;
        HXREQUIRE_EQ_INT(gui_scale, k_screens[i].scale);
    }
}

HXTEST(a_new_size_keeps_the_keys_where_they_were) {
    start(240, 128, 1);
    gui_show(&all);
    gui_step();
    press_key(INPUT_KEY_DOWN);
    press_key(INPUT_KEY_DOWN);
    int focus = all.focus, high = all.state[focus].box.h;
    gui_resize(2);
    gui_step();
    HXREQUIRE_EQ_INT(all.focus, focus);
    HXREQUIRE_EQ_INT(all.state[focus].box.h, 2 * high);
    HXREQUIRE_EQ_INT(out_of_view(&all), 0);
    HXREQUIRE(same_as_all());
    press_key(INPUT_KEY_RIGHT);
    HXREQUIRE_EQ_INT(g_wave, 1);
}

HXTEST(an_icon_grows_with_the_letters) {
    start(100, 60, 1);
    for (int scale = 1; scale <= 4; scale++) {
        gui_resize(scale);
        gfx_clear(&g_s, 0);
        GuiItem it = GUI_ICON(&k_dot, 7, 8);       /* 7: the last column isn't its */
        draw_icon(&it, box(3, 5, 7 * scale, 8 * scale), 1);
        for (int y = 0; y < 60; y++)
            for (int x = 0; x < 100; x++) {
                int col = (x - 3 + scale) / scale - 1, row = (y - 5 + 2 * scale) / scale - 2;
                bool in = x >= 3 && y >= 5 && col < 7 && row < 8 && (k_dot_rows[row] >> (7 - col) & 1);
                HXREQUIRE((gfx_get(&g_s, x, y) != 0) == in);
            }
    }
}

static const int k_five = 5;
GUI_WINDOW(tall, "Tall",
    GUI_TEXT("a"), GUI_TEXT("b"), GUI_TEXT("c"), GUI_TEXT("d"), GUI_TEXT("e"),
    GUI_TEXT("f"), GUI_TEXT("g"), GUI_TEXT("h"), GUI_BUTTON("OK", ran, .enabled = &k_five));

HXTEST(a_tall_window_opens_at_its_top_and_scrolls) {
    start(128, 64, 1);
    gui_show(&tall);
    gui_step();
    HXREQUIRE_EQ_INT(tall.scroll, 0);
    press_key(INPUT_KEY_DOWN);
    HXREQUIRE_EQ_INT(tall.scroll, 10);
    press_key(INPUT_KEY_ENTER);                /* out of sight: shown, not pressed */
    HXREQUIRE_EQ_INT(g_ran, 0);
    HXREQUIRE_EQ_INT(tall.scroll, 40);
    HXREQUIRE(same_as_all());
    press_key(INPUT_KEY_ENTER);
    HXREQUIRE_EQ_INT(g_ran, 1);
    press_key(INPUT_KEY_DOWN);
    HXREQUIRE_EQ_INT(tall.scroll, 40);         /* no further */
    for (int i = 0; i < 6; i++) press_key(INPUT_KEY_UP);
    HXREQUIRE_EQ_INT(tall.scroll, 0);
}

HXTEST(scrolling_stops_at_the_end) {
    start(128, 64, 1);
    gui_show(&all);
    gui_step();
    int last = 0;
    for (int i = 0; i < 60; i++) {             /* the list is on the way, too */
        press_key(INPUT_KEY_DOWN);
        HXREQUIRE(all.scroll >= last);
        last = all.scroll;
    }
    HXREQUIRE(last > 0 && all.focus >= 11);
    HXREQUIRE_EQ_INT(out_of_view(&all), 0);
}

HXTEST(numbers_as_text) {
    char    s[32];
    GuiItem it = GUI_VALUE("", &g_level, .decimals = 1, .unit = " dB");
    HXREQUIRE_EQ_STR(format(s, &it, -65), "-6.5 dB");
    HXREQUIRE_EQ_STR(format(s, &it, 0), "0.0 dB");
    HXREQUIRE_EQ_STR(format(s, &it, 1234), "123.4 dB");
    it.decimals = 3;
    HXREQUIRE_EQ_STR(format(s, &it, -7), "-0.007 dB");
    it.decimals = 0;
    it.unit = " a unit that is far too long for it";
    HXREQUIRE_EQ_INT(strlen(format(s, &it, INT32_MIN)), 31u);
    HXREQUIRE(memcmp(s, "-2147483648 a", 13) == 0);
}

HXTEST(a_slider_can_span_every_int) {
    int     v = 0;
    GuiItem it = GUI_SLIDER("", &v, INT32_MIN, INT32_MAX, .step = INT32_MAX);
    HXREQUIRE_EQ_INT(place_of(&it, 100), 50);
    v = INT32_MAX;
    HXREQUIRE_EQ_INT(place_of(&it, 100), 100);
    change(&it, 10);
    HXREQUIRE_EQ_INT(v, INT32_MAX);
    change(&it, -10);
    HXREQUIRE_EQ_INT(v, INT32_MIN);
    HXREQUIRE_EQ_INT(place_of(&it, 100), 0);
}

HXTESTS_MAIN()
