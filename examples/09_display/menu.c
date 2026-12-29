/* 09_display/menu.c — a device's settings menu on a small black and white
 * LCD, worked with the keyboard: pick a page with the arrows and Enter, type
 * in its text fields, Escape goes back.
 *
 * The status page shows what the others were set to, and follows as they
 * change. Written for 128x64; it lays itself out for other sizes too.
 *
 * Public domain (CC0). No warranty.
 */

#include "hxuu_guest.h"

#include "vm_runtime.h"

#include <stdio.h>

static void back(void) { hxuu_hide(NULL); }

/* ---- the settings ---- */

static char g_name[17] = "LCD demo", g_note[41];
static char g_network[17], g_address[16] = "192.168.1.20";
static int  g_automatic = 1, g_by_hand;          /* one is the other's opposite */
static int  g_volume = 40, g_mute, g_tone;

static const char *const k_tones[] = { "Beep", "Chime", "Buzz" };

static void address_changed(void) { g_by_hand = !g_automatic; }

/* ---- the pages ---- */

HXUU_WINDOW(device, "Device",
    HXUU_FIELD("Name", g_name, sizeof g_name),
    HXUU_FIELD("Note", g_note, sizeof g_note),
    HXUU_BUTTON("Back", back));

HXUU_WINDOW(network, "Network",
    HXUU_FIELD("Join", g_network, sizeof g_network),
    HXUU_CHECK("Automatic", &g_automatic, .action = address_changed),
    HXUU_FIELD("IP", g_address, sizeof g_address, .accept = "0123456789.", .enabled = &g_by_hand),
    HXUU_BUTTON("Back", back));

HXUU_WINDOW(sound, "Sound",
    HXUU_SLIDER("Volume", &g_volume, 0, 100),
    HXUU_CHOICE("Tone", &g_tone, k_tones, 3),
    HXUU_CHECK("Mute", &g_mute),
    HXUU_BUTTON("Back", back));

static int g_seconds;
HXUU_WINDOW(status, g_name,                       /* the title is the device's name */
    HXUU_TEXT(g_note),
    HXUU_BAR("Volume", &g_volume, 0, 100),
    HXUU_VALUE("Tone", &g_tone, .names = k_tones, .max = 3),
    HXUU_VALUE("Running", &g_seconds, .max = 99999, .unit = " s", .width = 100),
    HXUU_BUTTON("Back", back));

/* ---- the menu ---- */

static void quit(void);
HXUU_DIALOG(leave, "Quit",
    HXUU_TEXT("Switch it off?", .align = HXUU_CENTER),
    HXUU_BUTTON("No", back),
    HXUU_BUTTON("Yes", quit, .beside = 1));

static const char *const k_pages[] = { "Device", "Network", "Sound", "Status", "Quit" };
static hxuu_window *const k_page[] = { &device, &network, &sound, &status, &leave };
static int g_page;
static void open_page(void) { hxuu_show(k_page[g_page]); }

HXUU_WINDOW(menu, "Menu",
    HXUU_LIST(&g_page, k_pages, 5, .action = open_page));

static void quit(void) { hxuu_hide(&leave); hxuu_hide(&menu); }

int main(void) {
    int r = hxuu_guest_open();
    if (r < 0) { printf("no display (%d)\n", r); return 1; }
    menu.stay = 1;                               /* Escape doesn't close it: Quit does */
    hxuu_show(&menu);
    uint32_t start = _vm_sys0(SYS_TICKS_NOW);
    while (hxuu_guest_step())
        g_seconds = (int)((_vm_sys0(SYS_TICKS_NOW) - start) / 1000u);
    hxuu_guest_close();
    return 0;
}
