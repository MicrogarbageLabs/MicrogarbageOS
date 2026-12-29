/* 09_display/panel.c — a small instrument's front panel: every object that
 * hxuui has, on whatever screen there is.
 *
 * Tab and the arrows move and change, Enter presses, Escape goes back.
 * Nothing here says where anything goes, or draws anything but the trace:
 * the items show these variables, and follow when they change.
 *
 * Public domain (CC0). No warranty.
 */

#include "hxuu_guest.h"
#include "vm_runtime.h"

#include <stdio.h>
#include <string.h>

static const char *const k_waves[] = { "Sine", "Square", "Triangle", "Saw" };

#define PRESETS 12                               /* the last ones are to save in */
static char g_names[PRESETS][14] = { "Bass", "Lead", "Bell", "Organ", "Siren", "Slow sweep", "Test tone" };
static const char *const k_presets[PRESETS] = {
    g_names[0], g_names[1], g_names[2], g_names[3], g_names[4], g_names[5],
    g_names[6], g_names[7], g_names[8], g_names[9], g_names[10], g_names[11],
};
static struct { int wave, speed; } g_presets[PRESETS] = {
    { 0, 10 }, { 1, 23 }, { 2, 36 }, { 3, 49 }, { 0, 62 }, { 1, 5 }, { 2, 88 },
};
static int g_preset_count = 7;

static int g_wave, g_speed = 30, g_level = -65, g_run = 1, g_preset;
static int g_time, g_heat = 215, g_load;

/* ---- the trace ---- */

/* A quarter of a sine, 0 to 256, in steps of 1/64 of a turn. */
static const int16_t k_quarter[17] = { 0, 25, 50, 74, 98, 121, 142, 162, 181, 198, 213, 226, 237, 245, 251, 255, 256 };

/* -256 to 256; a turn is 256. */
static int wave_at(int phase) {
    int p = phase & 255, half = p & 127, up = half < 64 ? half : 128 - half, v;
    if (g_wave == 1) return p < 128 ? 256 : -256;
    if (g_wave == 3) return 2 * p - 256;
    if (g_wave == 2) v = up * 4;
    else v = k_quarter[up / 4] + (up < 64 ? (k_quarter[up / 4 + 1] - k_quarter[up / 4]) * (up & 3) / 4 : 0);
    return p < 128 ? v : -v;
}

static void draw_trace(hxuu_surface *s, hxuu_box b) {
    hxuu_point p[HXUU_MAX_POINTS];
    int mid = b.y + b.h / 2, high = b.h / 2 - 2 - hxuu_scale, n = 0;
    hxuu_frame(s, b.x, b.y, b.w, b.h, hxuu_colors.line);
    for (int x = b.x + 2; x < b.x + b.w - 2; x += 4) hxuu_pixel(s, x, mid, hxuu_colors.line);
    for (int x = 1; x < b.w - 1; x++) {
        int y = mid - wave_at(x * 4 / hxuu_scale + g_time) * high / 256;
        p[n++] = (hxuu_point){ (int16_t)(b.x + x), (int16_t)y };
        if (n < HXUU_MAX_POINTS && x < b.w - 2) continue;
        hxuu_point end = p[n - 1];
        for (int k = 0; k < hxuu_scale; k++) {                /* as thick as the letters */
            hxuu_poly(s, p, n, HXUU_OPEN, hxuu_colors.ink);
            for (int i = 0; i < n; i++) p[i].y++;
        }
        p[0] = end;                                           /* the next piece goes on from here */
        n = 1;
    }
}

/* ---- the windows ---- */

static void back(void) { hxuu_hide(0); }

static void reset(void) {
    g_wave = 0; g_speed = 30; g_level = -65; g_run = 1;
    hxuu_hide(0);
}

HXUU_DIALOG(ask, "Reset",
    HXUU_TEXT("Put everything back?", .align = HXUU_CENTER),
    HXUU_BUTTON("Cancel", back),
    HXUU_BUTTON("Reset", reset, .beside = 1));

static void use_preset(void) {
    g_wave = g_presets[g_preset].wave;
    g_speed = g_presets[g_preset].speed;
    hxuu_hide(0);
}

static char g_name[sizeof g_names[0]];
static int  g_named, g_room = 1;                 /* there's a name; there's a place for it */

static void save(void) {
    if (!g_name[0] || !g_room) return;
    g_preset = g_preset_count++;
    strcpy(g_names[g_preset], g_name);
    g_presets[g_preset].wave = g_wave;
    g_presets[g_preset].speed = g_speed;
    g_room = g_preset_count < PRESETS;
    hxuu_hide(0);
}

HXUU_DIALOG(name_it, "Save as",
    HXUU_FIELD("Name", g_name, sizeof g_name, .action = save),
    HXUU_BUTTON("Cancel", back),
    HXUU_BUTTON("Save", save, .beside = 1, .enabled = &g_named));

static void show_name_it(void) { g_name[0] = 0; hxuu_show(&name_it); }

HXUU_WINDOW(presets, "Presets",
    HXUU_LIST(&g_preset, k_presets, PRESETS, .length = &g_preset_count, .action = use_preset),
    HXUU_BUTTON("Back", back),
    HXUU_BUTTON("Save", show_name_it, .beside = 1, .enabled = &g_room));

static const uint8_t k_therm_rows[16] = {
    0x18, 0x24, 0x24, 0x24, 0x24, 0x3C, 0x3C, 0x3C, 0x3C, 0x7E, 0xFF, 0xFF, 0xFF, 0x7E, 0x3C, 0
};
static const hxuu_image k_therm = { k_therm_rows, 1, 8, 16, HXUU_1BIT };

HXUU_WINDOW(status, "Status",
    HXUU_ICON(&k_therm),
    HXUU_VALUE("", &g_heat, .beside = 1, .decimals = 1, .unit = " C", .scale = 2),
    HXUU_LINE(),
    HXUU_BAR("Load", &g_load, 0, 100),
    HXUU_VALUE("Preset", &g_preset, .names = k_presets, .length = &g_preset_count),
    HXUU_BUTTON("Back", back));

static void show_presets(void) { hxuu_show(&presets); }
static void show_status(void)  { hxuu_show(&status); }
static void show_ask(void)     { hxuu_show(&ask); }

HXUU_WINDOW(front, "Signal",
    HXUU_CANVAS(draw_trace, &g_time),
    HXUU_CHOICE("Wave", &g_wave, k_waves, 4),
    HXUU_SLIDER("Speed", &g_speed, 0, 100),
    HXUU_NUMBER("Level", &g_level, -600, 60, .step = 5, .decimals = 1, .unit = " dB"),
    HXUU_CHECK("Run", &g_run),
    HXUU_BUTTON("Load", show_presets),
    HXUU_BUTTON("Info", show_status, .beside = 1),
    HXUU_BUTTON("Reset", show_ask, .beside = 1, .enabled = &g_run));

int main(void) {
    int r = hxuu_guest_open();
    if (r < 0) { printf("no display (%d)\n", r); return 1; }
    hxuu_show(&front);
    uint32_t last = _vm_sys0(SYS_TICKS_NOW), second = last, moved = 0;
    while (hxuu_guest_step()) {                  /* 60 times a second, if the screen can */
        uint32_t now = _vm_sys0(SYS_TICKS_NOW);
        g_named = g_name[0] != 0;
        /* By the clock, so a slow screen shows fewer pictures of the same motion. */
        if (g_run) moved = (moved + (now - last) * (uint32_t)g_speed) % (256u * 160u);
        g_time = (int)(moved / 160u);            /* at full speed, 2.4 turns a second */
        last = now;
        if (now - second >= 1000u) {
            second = now;
            g_load = (g_load + 7) % 101;
            g_heat = 200 + g_load / 3;
        }
    }
    hxuu_guest_close();
    return 0;
}
