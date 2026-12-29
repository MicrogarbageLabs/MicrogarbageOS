/* ============================================================
 *  lcdbench.c — see lcdbench.h. Four screens: 128x64 in 1 bit, and
 *  320x240 in 1, in 8 and in grey. For each,
 *
 *    - updates of a set size, drawn natively: what drawing, finding
 *      what changed, copying it to the other buffer, and making the
 *      panel's pixels take, in microseconds;
 *    - examples/09_display's menu.elf and panel.elf in a VM, with keys
 *      typed at a set pace: the same four as a share of the M7, beside
 *      the VM's own.
 *
 *  All of it is the library's code, as a board with a panel would run it,
 *  up to the bus: that takes its bytes at once. So a real panel adds its
 *  driver's interrupts and cache cleaning, and nothing here waits for it.
 *
 *  The library's functions are timed from outside, by the linker's --wrap
 *  (nucleo-h745.hxproj): a call to display_present comes to
 *  __wrap_display_present here, and __real_display_present is the
 *  library's.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#include "lcdbench.h"
#include "board.h"
#include "guests.h"
#include "h745.h"
#include "vmhost.h"
#include "gfx/display.h"
#include "gfx/panel_st7789.h"
#include "input/input.h"
#include "vm/host_platform.h"
#include "vm/vm_host_gfx.h"
#include "vm/vm_host_input.h"
#include "vm/vm_system.h"

#include <stdio.h>
#include <string.h>

/* ---- the stopwatch ---- */

typedef struct { uint64_t draw, find, copy, panel; } Cycles;
static Cycles   g_c;
static uint64_t g_wire;                    /* bytes the panel was sent */

GfxListResult __real_gfx_list_run(GfxSurface *, const void *, uint32_t, uint32_t, GfxResolve, void *, uint32_t *);
GfxListResult __wrap_gfx_list_run(GfxSurface *, const void *, uint32_t, uint32_t, GfxResolve, void *, uint32_t *);
GfxSurface   *__real_display_draw(Display *);
GfxSurface   *__wrap_display_draw(Display *);
DisplayResult __real_display_present(Display *, unsigned);
DisplayResult __wrap_display_present(Display *, unsigned);

GfxListResult __wrap_gfx_list_run(GfxSurface *s, const void *list, uint32_t bytes, uint32_t max_cost,
                                  GfxResolve resolve, void *ctx, uint32_t *done) {
    uint32_t      c0 = DWT_CYCCNT;
    GfxListResult r = __real_gfx_list_run(s, list, bytes, max_cost, resolve, ctx, done);
    g_c.draw += DWT_CYCCNT - c0;
    return r;
}

/* The first after a present copies what that one changed. */
GfxSurface *__wrap_display_draw(Display *d) {
    uint32_t    c0 = DWT_CYCCNT;
    GfxSurface *s = __real_display_draw(d);
    g_c.copy += DWT_CYCCNT - c0;
    return s;
}

DisplayResult __wrap_display_present(Display *d, unsigned flags) {
    (void)__wrap_display_draw(d);          /* it would do this itself: the copy, counted as one */
    uint64_t      panel = g_c.panel;
    uint32_t      c0 = DWT_CYCCNT;
    DisplayResult r = __real_display_present(d, flags);
    g_c.find += (DWT_CYCCNT - c0) - (g_c.panel - panel);
    return r;
}

/* ---- the panels ---- */

/* 1-bit: a controller that takes the picture's own bytes, by rows. They go
 * to where a DMA engine could send them from. */
static uint8_t g_work[2 * 640] __attribute__((section(".axibss"), aligned(32)));

static bool rows_present(void *ctx, Display *d, const uint8_t *pixels, uint32_t stride,
                         const GfxRect *r, unsigned count) {
    (void)ctx;
    uint32_t c0 = DWT_CYCCNT;
    for (; count; count--, r++) {
        uint32_t from = (uint32_t)r->x0 / 8u, n = ((uint32_t)r->x1 + 7u) / 8u - from;
        for (int y = r->y0; y < r->y1; y++) memcpy(g_work, pixels + (uint32_t)y * stride + from, n);
        g_wire += n * (uint32_t)(r->y1 - r->y0);
    }
    display_sent(d);
    g_c.panel += DWT_CYCCNT - c0;
    return true;
}
static const DisplayBackend k_rows = { rows_present, NULL, NULL };

/* The ST7789's driver, on a bus that is done at once. */
static St7789 g_panel;
static void bus_command(void *ctx, uint8_t c, const uint8_t *data, unsigned n) {
    (void)ctx; (void)c; (void)data;
    g_wire += 1u + n;
}
static void bus_send(void *ctx, const uint8_t *data, uint32_t n) {
    (void)ctx; (void)data;
    g_wire += n;
    st7789_sent(&g_panel);
}
static void bus_reset(void *ctx, bool on) { (void)ctx; (void)on; }
static void bus_wait(void *ctx, unsigned ms) { (void)ctx; (void)ms; }
static const St7789Bus k_bus = { bus_command, bus_send, bus_reset, NULL, bus_wait };

static bool colour_present(void *ctx, Display *d, const uint8_t *pixels, uint32_t stride,
                           const GfxRect *r, unsigned count) {
    uint32_t c0 = DWT_CYCCNT;
    bool     ok = st7789_backend.present(ctx, d, pixels, stride, r, count);
    g_c.panel += DWT_CYCCNT - c0;
    return ok;
}
static void colour_palette(void *ctx, const uint32_t *rgb) {
    uint32_t c0 = DWT_CYCCNT;
    st7789_backend.palette(ctx, rgb);
    g_c.panel += DWT_CYCCNT - c0;
}
static const DisplayBackend k_colour = { colour_present, colour_palette, NULL };

/* ---- the display ---- */

enum { BUFFER = GFX_BYTES(320, 240, GFX_8BIT) };
static uint8_t g_pixels[2][BUFFER] __attribute__((section(".axibss"), aligned(32)));
static uint8_t g_letters[8 * 1024] __attribute__((section(".axibss"), aligned(32)));   /* grey ones, kept */
static GfxGlyphs g_glyphs;
static Display g_display;
static Input   g_input;

static bool open_display(bool colour_panel, unsigned format, unsigned grey) {
    DisplayInfo info = { .width = 128, .height = 64, .format = GFX_1BIT, .align_x = 8, .align_y = 1 };
    if (colour_panel) {
        if (!st7789_init(&g_panel, &k_bus, NULL, 1, format, g_work, sizeof g_work)) return false;
        st7789_info(&g_panel, &info);
        info.grey = (uint8_t)grey;
    }
    if (!display_init(&g_display, &info, colour_panel ? &k_colour : &k_rows, &g_panel,
                      g_pixels[0], g_pixels[1])) return false;
    gfx_glyphs_init(&g_glyphs, g_letters, sizeof g_letters);
    if (grey) g_display.surface.glyphs = &g_glyphs;
    return true;
}

/* ---- updates of a set size ---- */

static unsigned mhz(void) { return (unsigned)(board_clock()->sys_hz / 1000000u); }

static void restart(void) {
    memset(&g_c, 0, sizeof g_c);
    g_wire = 0;
    g_display.stats = (DisplayStats){ 0 };
}

static void line_of_text(GfxSurface *s, int y, int scale, unsigned from, uint8_t ink) {
    char     text[64];
    unsigned n = s->width / (6u * (unsigned)scale) + 1u;
    if (n > sizeof text) n = sizeof text;
    for (unsigned i = 0; i < n; i++) text[i] = (char)('A' + (from + i) % 26u);
    gfx_fill(s, 0, y, s->width, 8 * scale + 2, 0);
    gfx_text(s, 1, y + 1, text, n, 0, scale, ink, 0, false);
}

enum { ONE_LETTER, ONE_LINE, ALL_NEW, ALL_SAME };

static void draw(GfxSurface *s, int what, unsigned turn) {
    int     scale = s->width >= 320 ? 2 : 1, high = 8 * scale + 2;
    uint8_t ink = s->grey ? 255 : s->format == GFX_8BIT ? 15 : 1;
    char    c = (char)('A' + turn % 26u);
    switch (what) {
    case ONE_LETTER:
        gfx_fill(s, 40, 3 * high, 8 * scale, high, 0);
        gfx_text(s, 40, 3 * high + 1, &c, 1, 0, scale, ink, 0, false);
        break;
    case ONE_LINE:
        line_of_text(s, 3 * high, scale, turn, ink);
        break;
    default:
        gfx_clear(s, 0);
        for (int y = 0, i = 0; y < s->height; y += high, i++)
            line_of_text(s, y, scale, (unsigned)i + (what == ALL_NEW ? turn : 0u), ink);
        break;
    }
}

static void us(uint64_t cycles, unsigned times) {
    unsigned tenths = (unsigned)(cycles * 10u / ((uint64_t)mhz() * times));
    printf(" %6u.%u", tenths / 10u, tenths % 10u);
}

static void updates(void) {
    static const char *const k_names[] = { "one letter", "a line of text", "everything", "drawn again, the same" };
    enum { TIMES = 60 };
    printf("  An update, natively (us)    draw     find     copy    panel      all  screen changed, bytes sent\n");
    for (int what = 0; what < 4; what++) {
        for (unsigned i = 0; i <= TIMES + 1; i++) {       /* two not counted: the first copy */
            if (i == 2) restart();                        /* is of whatever was there before */
            GfxSurface *s = display_draw(&g_display);
            uint32_t    c0 = DWT_CYCCNT;
            draw(s, what, i);
            g_c.draw += DWT_CYCCNT - c0;
            display_present(&g_display, 0);
        }
        uint64_t all = (uint64_t)g_display.info.width * g_display.info.height * TIMES;
        printf("  %-22s", k_names[what]);
        us(g_c.draw, TIMES); us(g_c.find, TIMES); us(g_c.copy, TIMES); us(g_c.panel, TIMES);
        us(g_c.draw + g_c.find + g_c.copy + g_c.panel, TIMES);
        printf("  %3u%% %7u\n", (unsigned)(g_display.stats.sent * 100u / all), (unsigned)(g_wire / TIMES));
    }
}

/* ---- the interface, in a VM ---- */

typedef struct {
    const char    *name;
    const uint8_t *keys;                   /* typed in turn, over and over; 0 ends them */
    unsigned       every_ms;
} Part;

static void type(uint8_t usage) {
    uint32_t now = host_platform_monotonic_ms(NULL);
    input_key(&g_input, usage, true, now);
    input_key(&g_input, usage, false, now);
}

/* Steps the VM as the main loop would, asleep when it is. Returns the cycles
 * spent stepping it, the calls it made included. */
static uint64_t run_for(VmSystem *sys, unsigned ms, const uint8_t *keys, unsigned every_ms) {
    uint64_t cycles = 0;
    uint32_t start = host_platform_monotonic_ms(NULL), next = start, now;
    unsigned at = 0;
    while ((now = host_platform_monotonic_ms(NULL)) - start < ms) {
        if (keys && (int32_t)(now - next) >= 0) {
            type(keys[at++]);
            if (!keys[at]) at = 0;
            next += every_ms;
        }
        input_poll(&g_input, now);
        uint32_t          c0 = DWT_CYCCNT;
        VmSchedStepResult r = vm_system_step(sys);
        cycles += DWT_CYCCNT - c0;
        if (r != VM_SCHED_RAN) __asm__ volatile("wfi");
    }
    return cycles;
}

static void percent(uint64_t cycles, uint64_t of) {
    unsigned h = (unsigned)(cycles * 10000u / of);
    printf(" %5u.%02u", h / 100u, h % 100u);
}

static void part(VmSystem *sys, const Part *p) {
    enum { MS = 2000 };
    restart();
    uint64_t busy = run_for(sys, MS, p->keys, p->every_ms);
    uint64_t of = (uint64_t)mhz() * 1000u * MS, native = g_c.draw + g_c.find + g_c.copy + g_c.panel;
    printf("  %-22s", p->name);
    percent(g_c.draw, of); percent(g_c.find, of); percent(g_c.copy, of); percent(g_c.panel, of);
    percent(native, of); percent(busy - native, of);
    unsigned frames = (unsigned)g_display.stats.frames;
    printf("  %3u", frames * 1000u / MS);
    if (frames) { us(native, frames); us(busy - native, frames); }
    printf("\n");
}

static bool guest(VmSystem *sys, const Guest *g, const Part *parts, unsigned count, uint8_t before_last) {
    VmLoadVmResult r = vm_system_load_vm(sys, g->start, (size_t)(g->end - g->start), 16u * 1024u,
                                         VM_BACKING_XIP, VM_BACKING_XIP);
    if (r.code != VM_SYS_OK) { printf("  %s didn't load (%d)\n", g->name, (int)r.code); return false; }
    run_for(sys, 500, NULL, 0);            /* its first picture, its code translated */
    bool ok = vm_host_gfx_in_use();
    if (!ok) printf("  %s didn't open the display\n", g->name);
    for (unsigned i = 0; ok && i < count; i++) {
        if (before_last && i == count - 1u) { type(before_last); run_for(sys, 200, NULL, 0); }
        part(sys, &parts[i]);
    }
    vm_system_unload_vm(sys, (uint16_t)r.assigned_vm_id);
    return ok;
}

static void interface(VmSystem *sys) {
    static const uint8_t k_arrows[] = { INPUT_KEY_DOWN, INPUT_KEY_DOWN, INPUT_KEY_UP, INPUT_KEY_UP, 0 };
    static const uint8_t k_pages[]  = { INPUT_KEY_ENTER, INPUT_KEY_ESCAPE, 0 };
    static const uint8_t k_typing[] = { 0x04, 0x05, 0x06, INPUT_KEY_BACKSPACE, INPUT_KEY_BACKSPACE,
                                        INPUT_KEY_BACKSPACE, 0 };     /* abc, and away again */
    static const Part k_menu[] = {
        { "menu: left alone",       NULL,     0 },
        { "menu: arrows, 10/s",     k_arrows, 100 },
        { "menu: pages, 4/s",       k_pages,  250 },
        { "menu: typing, 10/s",     k_typing, 100 },
    };
    static const Part k_panel[] = { { "panel: moving trace", NULL, 0 } };
    printf("  In a VM (%% of the M7)       draw     find     copy    panel   native       VM  frames/s, us each: native, VM\n");
    if (guest(sys, &guest_menu, k_menu, 4, INPUT_KEY_ENTER)) guest(sys, &guest_panel, k_panel, 1, 0);
}

int lcdbench_main(void) {
    static const struct { const char *name; bool colour_panel; unsigned format, grey; } k[] = {
        { "128x64, 1 bit a pixel",                      false, GFX_1BIT, 0 },
        { "320x240, 1 bit a pixel, on a colour panel",  true,  GFX_1BIT, 0 },
        { "320x240, 8 bits a pixel, on a colour panel", true,  GFX_8BIT, 0 },
        { "320x240, 16 greys, on a colour panel",       true,  GFX_8BIT, 4 },
    };
    static bool installed;
    VmSystem *sys = vmhost_system();
    if (!sys || vmhost_busy()) {
        printf("A guest is running: exit it first.\n");
        return 1;
    }
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        if (!open_display(k[i].colour_panel, k[i].format, k[i].grey)) { printf("no display\n"); return 1; }
        if (!installed) {
            input_init(&g_input, &input_layout_us);
            if (!vm_host_install_gfx(sys, &g_display) || !vm_host_install_input(sys, &g_input)) {
                printf("the display service didn't install\n");
                return 1;
            }
            installed = true;
        }
        input_keyboard(&g_input, true, host_platform_monotonic_ms(NULL));
        printf("%s:\n", k[i].name);
        updates();
        interface(sys);
    }
    return 0;
}
