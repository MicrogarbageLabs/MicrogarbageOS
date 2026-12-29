/* 09_display/viewer.c — a screen and a keyboard for a board that has none.
 *
 * Opens the board's USB serial port and says hello (gfx/display_link.h): the
 * board stops being a terminal, runs the program asked for on a display of
 * the size asked for, and sends the picture here. The window's keys go back.
 * Closing the window gives the port back to a terminal.
 *
 * The window is the main thread's; another reads the port, draws on a Display
 * of its own whose backend is the window, and sends the keys.
 *
 * Public domain (CC0). No warranty.
 */

#include "display_hxui.h"
#include "pretend_keyboard.h"
#include "serial.h"

#include "gfx/display_link.h"
#include "vm/host_platform.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum { MOST = 640 * 480 };                 /* pixels; the board has its own limit */
static uint8_t  g_buffer[2][GFX_BYTES(MOST, 1, 8)];
static Display  g_display;
static DisplayHxui *g_window;
static Serial  *g_port;
static LinkHello g_hello;
static LinkReader g_reader;
static LinkView g_view;
static atomic_bool g_stop;
static unsigned g_max_seconds;
static bool     g_welcome, g_gone;         /* the board answered; the port is no more */
static int      g_result;
static uint64_t g_bytes;
static uint32_t g_shown, g_first_ms, g_last_ms;

static uint32_t now_ms(void) { return host_platform_monotonic_ms(NULL); }

static void give_up(const char *why) {
    fprintf(stderr, "viewer: %s\n", why);
    g_result = 1;
    atomic_store(&g_stop, true);
}

/* ---- to the board ---- */

static void send_packet(uint8_t type, const uint8_t *data, unsigned n) {
    uint8_t packet[LINK_HEADER + 2];
    if (g_welcome && !g_gone && !serial_write(g_port, packet, link_packet(packet, type, data, n))) g_gone = true;
}

static void on_key(void *ctx, uint8_t usage, bool down) {
    (void)ctx;
    send_packet(LINK_KEY, (uint8_t[]){ usage, down }, 2);
}
static void on_plugged(void *ctx, bool in) {
    (void)ctx;
    send_packet(LINK_PLUG, (uint8_t[]){ in }, 1);
}

static void say_hello(void) {
    uint8_t hello[LINK_HELLO_BYTES];
    if (!serial_write(g_port, hello, link_hello(hello, &g_hello))) g_gone = true;
}

/* ---- from the board ---- */

static void take(void) {
    LinkViewResult r;
    DisplayInfo    info;
    switch (g_reader.type) {
    case LINK_WELCOME:
        if (g_welcome) return;             /* a second hello crossed the first's answer */
        if (!link_read_welcome(g_reader.data, g_reader.bytes, &info) || info.width != g_hello.width ||
            info.height != g_hello.height || info.format != g_hello.format || info.grey != g_hello.grey) {
            give_up("the board offers another screen than the one asked for");
            return;
        }
        g_welcome = true;
        return;
    case LINK_ERROR: {
        char why[LINK_PAYLOAD + 1];
        memcpy(why, g_reader.data, g_reader.bytes);
        why[g_reader.bytes] = 0;
        give_up(why);
        return;
    }
    case LINK_ENDED:
        printf("The program ended.\n");
        fflush(stdout);
        return;
    default:
        if (!g_welcome) return;            /* what was on its way before the hello */
        if (g_reader.type == LINK_SHOW) {
            g_last_ms = now_ms();
            if (!g_shown++) g_first_ms = g_last_ms;
        }
        while ((r = link_view_packet(&g_view, g_reader.type, g_reader.data, g_reader.bytes)) == LINK_VIEW_BUSY) {
            if (atomic_load(&g_stop)) return;
            host_platform_sleep_ms(1);
        }
        if (r == LINK_VIEW_BAD) give_up("what the board sends makes no sense");
    }
}

static void *run_link(void *arg) {
    static uint8_t in[16384];
    uint32_t start = now_ms(), asked = start;
    int      hellos = 1;
    (void)arg;
    say_hello();
    while (!atomic_load(&g_stop) && !host_platform_stop_requested()) {
        int n = g_gone ? -1 : serial_read(g_port, in, sizeof in);
        if (n < 0) { give_up("the board has gone"); break; }
        for (int i = 0; i < n && !atomic_load(&g_stop); i++)
            if (link_read(&g_reader, in[i])) take();
        if (g_welcome) g_bytes += (unsigned)n;
        uint32_t now = now_ms();
        if (g_welcome) pretend_keyboard_poll(now, 0);
        if (!g_welcome && now - asked > 1500) {
            if (++hellos > 4) { give_up("no answer: is that the board's port, and its firmware new enough?"); break; }
            say_hello();
            asked = now;
        }
        if (g_max_seconds && now - start >= g_max_seconds * 1000u) atomic_store(&g_stop, true);
    }
    display_hxui_quit(g_window);
    return NULL;
}

static void usage(void) {
    fputs("usage: viewer [options] [program]\n"
          "  Runs a program on a board (boards/nucleo-h745) with this window as its\n"
          "  screen and keyboard. program: menu unless given, or panel, demo, keys,\n"
          "  shell (which runs the others in /host), snake...\n"
          "  --port=PORT    /dev/ttyACM0, COM5...; on Linux it's found if there's one\n"
          "  --size=WxH     the screen, 128x64 unless given (the shell: 320x240)\n"
          "  --color        8-bit colour; otherwise 1-bit (the shell: colour)\n"
          "  --grey=BITS    shades of grey, 1 to 8 bits of them\n"
          "  --letters=N    say the screen needs letters N times as big\n"
          "  --scale=N      window pixels a dot, 1 to 16\n"
          "  --no-dots      no gap between the dots\n"
          "  --changed      outline what each frame sent (or press F11)\n"
          "  --uk           a UK keyboard; otherwise US\n"
          "  --unplugged    start with no keyboard (F12 plugs it in and out)\n"
          "  --type=TEXT    type this; \\n is Enter, \\t Tab, \\e Escape, \\b Backspace,\n"
          "                 \\u \\d \\l \\r the arrows\n"
          "  --seconds=N    stop after this long\n"
          "  --shot=FILE    save the window's picture at the end, as a PPM\n", stderr);
}

int main(int argc, char **argv) {
    const char *program = "menu", *port = NULL, *shot = NULL;
    const InputLayout *layout = &input_layout_us;
    unsigned width = 0, height = 0, grey = 0, letters = 0;
    bool     unplugged = false, color = false;
    char     found[300];
    DisplayHxuiConfig cfg = { .dots = true, .paper = 0xB4C2A2, .ink = 0x1F2A24 };

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (sscanf(a, "--size=%ux%u", &width, &height) == 2) continue;
        if (sscanf(a, "--scale=%d", &cfg.scale) == 1) continue;
        if (sscanf(a, "--letters=%u", &letters) == 1 && letters <= 16) continue;
        if (sscanf(a, "--seconds=%u", &g_max_seconds) == 1) continue;
        if (sscanf(a, "--grey=%u", &grey) == 1 && grey >= 1 && grey <= 8) continue;
        if (!strcmp(a, "--color"))     { color = true; continue; }
        if (!strcmp(a, "--no-dots"))   { cfg.dots = false; continue; }
        if (!strcmp(a, "--changed"))   { cfg.show_changed = true; continue; }
        if (!strcmp(a, "--uk"))        { layout = &input_layout_uk; continue; }
        if (!strcmp(a, "--unplugged")) { unplugged = true; continue; }
        if (!strncmp(a, "--port=", 7)) { port = a + 7; continue; }
        if (!strncmp(a, "--type=", 7)) { pretend_keyboard_type(a + 7); continue; }
        if (!strncmp(a, "--shot=", 7)) { shot = a + 7; continue; }
        if (a[0] == '-') { usage(); return 2; }
        program = a;
    }
    if (!width) {
        bool shell = !strcmp(program, "shell");
        width = shell ? 320 : 128;
        height = shell ? 240 : 64;
        if (shell && !grey) color = true;
    }
    if (!cfg.scale) cfg.scale = width > 480 ? 2 : width > 200 ? 3 : 5;
    if (width < 16 || height < 16 || width > 2048 || height > 2048 || (width + 31) / 32 * 32 * height > MOST) {
        fprintf(stderr, "viewer: no screen of %ux%u\n", width, height);
        return 2;
    }
    if (!port && serial_find(found, sizeof found)) port = found;
    if (!port) {
        fputs("viewer: which port? --port=/dev/ttyACM0, or --port=COM5 on Windows\n", stderr);
        return 2;
    }

    g_hello = (LinkHello){ (uint16_t)width, (uint16_t)height, color || grey ? GFX_8BIT : GFX_1BIT,
                           (uint8_t)grey, (uint8_t)letters, layout == &input_layout_uk, "" };
    snprintf(g_hello.program, sizeof g_hello.program, "%s", program);

    g_port = serial_open(port);
    if (!g_port) {
        fprintf(stderr, "viewer: %s: %s\n", port, serial_error());
        return 1;
    }

    static const UsbKeyboardEvents events = { on_key, on_plugged };
    static char title[64];
    snprintf(title, sizeof title, "%s, on the board", g_hello.program);
    cfg.title = title;
    cfg.width = g_hello.width;
    cfg.height = g_hello.height;
    cfg.format = g_hello.format;
    cfg.grey = g_hello.grey;
    cfg.keyboard = pretend_keyboard_init(&events, layout, !unplugged);
    cfg.unplugged = unplugged;
    g_window = display_hxui_open(&cfg);
    DisplayInfo info = { cfg.width, cfg.height, cfg.format, 0, 1, 1, 0, cfg.grey };
    if (!g_window || !display_init(&g_display, &info, &display_hxui, g_window, g_buffer[0], g_buffer[1])) {
        fputs("viewer: no window\n", stderr);
        serial_close(g_port);
        return 1;
    }
    link_view_init(&g_view, &g_display);
    host_platform_install_stop_handler();

    pthread_t t;
    if (pthread_create(&t, NULL, run_link, NULL) != 0) return 1;
    display_hxui_run(g_window);
    atomic_store(&g_stop, true);
    pthread_join(t, NULL);
    serial_close(g_port);
    if (shot && !g_result && !display_hxui_shot(g_window, shot))
        fprintf(stderr, "viewer: can't write %s\n", shot);
    display_hxui_close(g_window);

    uint32_t ms = g_last_ms - g_first_ms;
    if (g_welcome) printf("%u frames", (unsigned)g_shown);
    if (g_shown > 1 && ms)
        printf(", %.1f a second; %.0f bytes each, %.0f KB a second",
               (g_shown - 1) * 1000.0 / ms, (double)g_bytes / g_shown, (double)g_bytes / 1.024 / ms);
    if (g_welcome) printf("\n");
    else if (!g_result) fputs("viewer: the board hadn't answered yet\n", stderr);
    return g_result;
}
