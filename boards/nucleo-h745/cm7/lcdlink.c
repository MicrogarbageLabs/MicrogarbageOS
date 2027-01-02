/* ============================================================
 *  lcdlink.c — see lcdlink.h. Public domain (CC0). No warranty.
 * ============================================================ */
#include "lcdlink.h"
#include "listen.h"
#include "screen.h"
#include "ports.h"
#include "vmhost.h"
#include "gfx/display_link.h"
#include "term/term.h"
#include "vm/host_platform.h"
#include "vm/vm_pre.h"
#include "vm/vm_host_term.h"

#include <stdio.h>
#include <string.h>

static uint32_t g_opens;                   /* the opening of the port this is about */
static bool g_on;                          /* a screen, not a terminal's */
static bool g_drawing;                     /* there is one: the hello made sense */

/* While it's a screen: */
static bool         g_text;                /* a character LCD: g_text_link, and not g_link */
static DisplayLink  g_link;
static TextLcdLink  g_text_link;
static LinkReader   g_reader;
static Term         g_term;
static VmHostTerm   g_console;
/* 53x30 characters (320x240) and 40 lines above them. A smaller screen has
 * more lines above; a bigger one in 1 bit gets bigger letters. */
static TermCell     g_cells[TERM_CELLS(53, 30, 40)] __attribute__((section(".axibss")));

/* The LCD this board says it has, if the PC asks for none of its own: what the
 * panel that goes on it will be (gfx/panel_st7789.h), on its side. */
static const DisplayInfo k_lcd = { .width = 320, .height = 240, .format = GFX_8BIT };
/* Or a character LCD: with columns here, it's this one that the board says. */
static const TextLcdInfo k_text_lcd = { .cols = 0, .rows = 0, .cell_w = 5, .cell_h = 8, .glyphs = 8,
                                        .flags = TEXT_LCD_LINE | TEXT_LCD_BLOCK | TEXT_LCD_LIGHT };

static uint32_t room(void *ctx) { (void)ctx; return (uint32_t)port_room(PORT_SCREEN); }
static void write(void *ctx, const uint8_t *data, uint32_t n) { (void)ctx; port_write(PORT_SCREEN, (const char *)data, n); }

static void refuse_on(PortId p, const char *why) {
    uint8_t packet[LINK_HEADER + 240];
    size_t  n = strlen(why);
    unsigned bytes = link_packet(packet, LINK_ERROR, why, n > 240 ? 240 : (unsigned)n);
    port_write(p, (const char *)packet, bytes);
}
static void refuse(const char *why) { refuse_on(PORT_SCREEN, why); }

void lcdlink_refuse(PortId p) {
    char why[120];
    snprintf(why, sizeof why, "%s is %s: the screen is on %s", port_name(p),
             port_fast(p) ? "a terminal's" : "a slow serial port", port_name(PORT_SCREEN));
    refuse_on(p, why);
}

static bool open_console(const DisplayInfo *info) {
    const int cells = (int)(sizeof g_cells / sizeof g_cells[0]);
    for (int scale = info->scale ? info->scale : 1; scale <= 16; scale++) {
        int cols, rows;
        vm_host_term_fit(info, scale, &cols, &rows);
        if (!cols || !rows) return false;
        if (cols * rows * 3 > cells) continue;
        int above = cells / cols - rows * 3;
        return term_init(&g_term, cols, rows, above > 200 ? 200 : above, g_cells, (size_t)cells) &&
               vm_host_term_init(&g_console, &g_term, &screen_display, &screen_input, scale);
    }
    return false;
}

static bool open_text(const TextLcdInfo *lcd, const LinkHello *h) {
    const int cells = (int)(sizeof g_cells / sizeof g_cells[0]);
    text_lcd_link_init(&g_text_link, lcd, room, write, NULL);
    if (!screen_open_text(lcd, &text_lcd_link, &g_text_link, h->uk ? &input_layout_uk : &input_layout_us)) {
        refuse("there's no character LCD like that: 80 columns at most, 320 characters, and 16 to draw");
        return false;
    }
    int above = cells / lcd->cols - lcd->rows * 3;
    return term_init(&g_term, lcd->cols, lcd->rows, above > 200 ? 200 : above, g_cells, (size_t)cells) &&
           vm_host_term_init_text(&g_console, &g_term, &screen_text, &screen_input);
}

static bool open_pixels(const LinkHello *h) {
    DisplayInfo info = { .width = h->width, .height = h->height, .format = h->format, .grey = h->grey,
                         .scale = h->letters, .align_x = h->format == GFX_1BIT ? 8 : 1, .align_y = 1 };
    if (!h->width) {
        info.width = k_lcd.width;
        info.height = k_lcd.height;
        info.format = k_lcd.format;
        info.grey = k_lcd.grey;
        info.align_x = k_lcd.format == GFX_1BIT ? 8 : 1;
    }
    display_link_init(&g_link, &info, room, write, NULL);
    if (!screen_open(&info, &display_link, &g_link, h->uk ? &input_layout_uk : &input_layout_us) ||
        !open_console(&info)) {
        refuse("the board has no memory for a screen like that: 320x240 at most in 8 bits, "
               "and 640x480 or so in 1");
        return false;
    }
    return true;
}

static void start(const LinkHello *h) {
    TextLcdInfo lcd = k_text_lcd;
    vmhost_stop(PORT_SCREEN);
    port_drop(PORT_SCREEN);
    if (g_on) screen_close();              /* it may have been of the other kind */
    g_on = true;
    g_drawing = false;
    memset(&g_reader, 0, sizeof g_reader);
    g_text = link_hello_text(h, &lcd) || (!h->width && lcd.cols);
    if (!(g_text ? open_text(&lcd, h) : open_pixels(h))) return;
    vmhost_set_console(PORT_SCREEN, &g_console.transport);
    const char *err = vmhost_start(PORT_SCREEN, h->program[0] ? h->program : "menu");
    if (err) {
        char why[240];
        snprintf(why, sizeof why, "%s: %s; there are %s", h->program, err, vmhost_guests(PORT_SCREEN));
        refuse(why);
        return;
    }
    g_drawing = true;
    if (g_text) printf("\n%s is a character LCD, %ux%u.\n", port_name(PORT_SCREEN), (unsigned)lcd.cols, (unsigned)lcd.rows);
    else        printf("\n%s is a screen, %ux%u.\n", port_name(PORT_SCREEN), (unsigned)screen_display.info.width,
                       (unsigned)screen_display.info.height);
}

void lcdlink_reset(uint32_t opens) {
    g_opens = opens;
    if (!g_on) return;
    vmhost_stop(PORT_SCREEN);
    screen_close();
    vmhost_set_console(PORT_SCREEN, NULL);
    port_drop(PORT_SCREEN);
    g_on = g_drawing = false;
    printf("\n%s is a terminal's again.\n", port_name(PORT_SCREEN));
}

static bool take_packets(uint32_t now) {
    LinkHello hello;
    bool any = false;
    int  c;
    while ((c = port_getc_raw(PORT_SCREEN)) >= 0) {
        any = true;
        if (!link_read(&g_reader, (uint8_t)c)) continue;
        const uint8_t *d = g_reader.data;
        if (g_reader.type == LINK_HELLO && link_read_hello(d, g_reader.bytes, &hello)) {
            start(&hello);                 /* it didn't hear the answer, or wants another */
            break;
        }
        if (!g_drawing) continue;
        if (g_reader.type == LINK_KEY && g_reader.bytes == 2)
            vm_host_term_key(&g_console, vmhost_system(), d[0], d[1] != 0, now);
        else if (g_reader.type == LINK_PLUG && g_reader.bytes == 1)
        {
            vm_pre_lock(VM_LOCK_SCREEN);
            input_keyboard(&screen_input, d[0] != 0, now);
            vm_pre_unlock(VM_LOCK_SCREEN);
        }
    }
    return any;
}

bool lcdlink_on(void) { return g_on; }
bool lcdlink_text(void) { return g_on && g_text; }

bool lcdlink_poll(void) {
    if (port_opens(PORT_SCREEN) != g_opens) return false;
    if (!g_on) {
        LinkHello hello;
        if (!listen_poll(PORT_SCREEN, &hello)) return false;
        listen_reset(PORT_SCREEN, g_opens);      /* what was typed was for what ran here */
        start(&hello);
        return true;
    }
    uint32_t now = host_platform_monotonic_ms(NULL);
    bool     any = take_packets(now);
    if (!g_drawing) return any;
    vm_pre_lock(VM_LOCK_SCREEN);           /* the guest draws from a task of its own */
    input_poll(&screen_input, now);
    (void)vm_host_term_poll(&g_console, now);
    if (g_text) (void)text_lcd_link_poll(&g_text_link, &screen_text);
    else        any = display_link_poll(&g_link) || any;
    vm_pre_unlock(VM_LOCK_SCREEN);
    return any;
}

void lcdlink_ended(void) {
    vm_pre_lock(VM_LOCK_SCREEN);
    if (g_text) text_lcd_link_ended(&g_text_link);
    else        display_link_ended(&g_link);
    vm_pre_unlock(VM_LOCK_SCREEN);
}
