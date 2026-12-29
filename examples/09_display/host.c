/* 09_display/host.c — a small device: a pixel display and a USB keyboard.
 *
 * Runs a guest ELF with a small screen, in a window drawn by hxui
 * (display_hxui.c) or, with --dump, as image files and no window. The guest
 * draws through the SYS_GFX_* calls (vm/vm_host_gfx.h), and the screen is its
 * alone from the start; what it prints goes to the PC's terminal.
 *
 * --shell puts a terminal on the screen instead (vm/vm_host_term.h) and runs
 * the shell of 05_shell on it, which runs other guests of either kind.
 *
 * The window's keys go to a pretend USB keyboard (usb/usb_sim.h), and come
 * back through the USB host as they would on a device with a real one: F12
 * plugs it in and out.
 *
 * The window belongs to the main thread; the VM and the USB host run on
 * another. They meet only in the display's backend and in the pretend
 * keyboard's queue.
 *
 * Public domain (CC0). No warranty.
 */

#include "display_hxui.h"

#include "vm/host_platform.h"
#include "input/input.h"
#include "storage/trashfs.h"
#include "term/term.h"
#include "usb/usb_host.h"
#include "usb/usb_keyboard.h"
#include "usb/usb_sim.h"
#include "vm/vm_host_fs.h"
#include "vm/vm_host_gfx.h"
#include "vm/vm_host_input.h"
#include "vm/vm_host_platform.h"
#include "vm/vm_host_stdio.h"
#include "vm/vm_host_term.h"
#include "vm/vm_host_tui.h"
#include "vm/vm_system.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t g_shared[256 * 1024];
static uint8_t g_local[2 * 1024 * 1024];
static uint8_t g_buffer[2][GFX_BYTES(1024, 1024, 8)];
static uint8_t g_panel[GFX_BYTES(1024, 1024, 8)];

static uint32_t g_letters[4096];       /* grey ones, kept */
static GfxGlyphs g_glyphs;

static VmSystem     g_sys;
static Display      g_display;
static DisplayHxui *g_window;
static unsigned     g_max_frames, g_max_seconds;
static atomic_bool  g_stop;

/* The console: enough for the biggest screen in the smallest letters. */
#define HISTORY 200
static TermCell   g_cells[TERM_CELLS(1024 / TERM_CELL_W, 1024 / TERM_CELL_H, HISTORY)];
static Term       g_term;
static VmHostTerm g_console;
static bool       g_shell;       /* the console is on the screen */

/* The files: /td0, a RAM disk, and with --files=DIR a folder of the PC's. */
static uint8_t       g_disk[128 * 1024];
static TrashfsVolume g_td0;

/* ---- the keyboard: USB port, host, driver, input ---- */

static UsbSim      g_port;
static UsbHost     g_usb;
static UsbKeyboard g_keyboard;
static Input       g_input;

static void on_key(void *ctx, uint8_t usage, bool down) {
    (void)ctx;
    vm_host_term_key(&g_console, &g_sys, usage, down, host_platform_monotonic_ms(NULL));
}

static void on_plugged(void *ctx, bool in) {
    (void)ctx;
    input_keyboard(&g_input, in, host_platform_monotonic_ms(NULL));
}

static void keyboard_init(const InputLayout *layout) {
    static const UsbKeyboardEvents events = { on_key, on_plugged };
    input_init(&g_input, layout);
    usb_sim_init(&g_port);
    usb_keyboard_init(&g_keyboard, &events, NULL);
    usb_host_init(&g_usb, &usb_sim, &g_port);
    usb_host_add_class(&g_usb, &usb_keyboard_class, &g_keyboard);
}

/* --type: a key every 50 ms from half a second in, as if somebody typed. */
static const char *g_type;

/* The key that types c, and whether with Shift. */
static uint8_t key_for(char c, bool *shift) {
    const InputLayout *l = g_input.layout;
    for (int k = 0; k < INPUT_LAYOUT_KEYS; k++) {
        *shift = l->shift[k] == c && l->plain[k] != c;
        if (*shift || l->plain[k] == c) return (uint8_t)(INPUT_LAYOUT_FIRST + k);
    }
    return 0;
}

static void type_next(uint32_t now) {
    static uint32_t next;
    if (!g_type || !*g_type || g_usb.state != USB_READY) return;
    if (!next) next = now + 500;
    if ((int32_t)(now - next) < 0) return;
    next = now + 50;
    char c = *g_type++;
    bool    shift = false;
    uint8_t usage = 0;
    if (c == '\\' && *g_type) {        /* a key that isn't a letter */
        c = *g_type++;
        switch (c) {
        case 'n': usage = INPUT_KEY_ENTER; break;
        case 't': usage = INPUT_KEY_TAB; break;
        case 'e': usage = INPUT_KEY_ESCAPE; break;
        case 'b': usage = INPUT_KEY_BACKSPACE; break;
        case 'u': usage = INPUT_KEY_UP; break;
        case 'd': usage = INPUT_KEY_DOWN; break;
        case 'l': usage = INPUT_KEY_LEFT; break;
        case 'r': usage = INPUT_KEY_RIGHT; break;
        default: break;
        }
    }
    if (!usage) usage = key_for(c, &shift);
    if (!usage) return;
    if (shift) usb_sim_key(&g_port, INPUT_KEY_LEFT_SHIFT, true);
    usb_sim_key(&g_port, usage, true);
    usb_sim_key(&g_port, usage, false);
    if (shift) usb_sim_key(&g_port, INPUT_KEY_LEFT_SHIFT, false);
}

/* Once a millisecond is plenty. */
static void keyboard_poll(void) {
    static uint32_t last;
    uint32_t now = host_platform_monotonic_ms(NULL);
    if (now == last) return;
    last = now;
    type_next(now);
    usb_host_poll(&g_usb, now);
    input_poll(&g_input, now);
    usb_keyboard_leds(&g_keyboard, input_leds(&g_input));
}

static void usage(void) {
    fputs("usage: display [options] [guest.elf]\n"
          "  --shell        the shell, on 320x240 in colour unless told otherwise,\n"
          "                 with the programs of 05_shell/host_files_src in /host\n"
          "  --files=DIR    this folder as /host, to read\n"
          "  --size=WxH     the screen, 128x64 unless given (up to 1024x1024)\n"
          "  --color        8-bit colour; otherwise 1-bit\n"
          "  --grey=BITS    shades of grey, 1 to 8 bits of them (2 is 4 shades, 4 is 16)\n"
          "  --letters=N    say the screen needs letters N times as big (programs guess)\n"
          "  --scale=N      window pixels a dot, 1 to 16 (5)\n"
          "  --no-dots      no gap between the dots\n"
          "  --buffers=N    1 or 2 (2)\n"
          "  --bus=KHZ      as slow as a panel on a serial bus this fast\n"
          "  --changed      outline what each frame sent (or press F11)\n"
          "  --uk           a UK keyboard; otherwise US\n"
          "  --unplugged    start with no keyboard (F12 plugs it in and out)\n"
          "  --type=TEXT    type this, half a second in; \\n is Enter, \\t Tab, \\e Escape,\n"
          "                 \\b Backspace, \\u \\d \\l \\r the arrows\n"
          "  --dump=PREFIX  no window: PREFIX00000.ppm, PREFIX00001.ppm...\n"
          "  --frames=N     stop after N frames\n"
          "  --seconds=N    or after this long\n"
          "  --shot=FILE    save the window's picture at the end, as a PPM\n", stderr);
}

static uint8_t *load_file(const char *path, size_t *size) {
    FILE    *f = fopen(path, "rb");
    uint8_t *buf = NULL;
    long     n;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 &&
        (buf = malloc((size_t)n)) != NULL) {
        *size = fread(buf, 1, (size_t)n, f);
        if (*size != (size_t)n) { free(buf); buf = NULL; }
    }
    fclose(f);
    return buf;
}

static bool readable(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

static bool disk_init(void) {
    static const char k_readme[] =
        "A small screen and a keyboard, and no PC.\n\n"
        "  /td0/    a RAM disk to write on\n"
        "  /host/   programs to run\n\n"
        "Run one by name: /host/snake.elf\n"
        "Shift+Page Up looks back.\n"
        "Ctrl+Alt+Backspace ends a program.\n";
    TrashfsFile f;
    uint32_t    done;
    if (trashfs_format(g_disk, sizeof g_disk, 0, 0) != TRASHFS_OK ||
        trashfs_mount(&g_td0, g_disk, sizeof g_disk) != TRASHFS_OK) return false;
    if (trashfs_open(&g_td0, "/readme.txt", TRASHFS_O_CREAT | TRASHFS_O_TRUNC, &f) == TRASHFS_OK) {
        (void)trashfs_write(&f, k_readme, sizeof k_readme - 1, &done, 0);
        trashfs_close(&f);
    }
    return vm_host_fs_mount_trashfs("td0", &g_td0);
}

/* The VM's thread: until the guest exits, the window closes or the frames
 * run out. */
static void *run_vm(void *arg) {
    (void)arg;
    uint32_t start = host_platform_monotonic_ms(NULL);
    while (!atomic_load(&g_stop) && !host_platform_stop_requested()) {
        keyboard_poll();
        if (g_shell) (void)vm_host_term_poll(&g_console, host_platform_monotonic_ms(NULL));
        VmSchedStepResult r = vm_system_step(&g_sys);
        if (r == VM_SCHED_ALL_HALTED) break;
        if (r != VM_SCHED_RAN) host_platform_sleep_ms(1);
        if (g_max_frames && g_display.stats.frames >= g_max_frames) atomic_store(&g_stop, true);
        if (g_max_seconds && host_platform_monotonic_ms(NULL) - start >= g_max_seconds * 1000u)
            atomic_store(&g_stop, true);
    }
    /* A guest that ended leaves its picture, or what it last printed, up until
     * the window is closed. */
    for (int ms = 0; ms < 2000 && g_shell && !g_console.away && !atomic_load(&g_stop); ms++) {
        if (!vm_host_term_poll(&g_console, host_platform_monotonic_ms(NULL))) break;
        host_platform_sleep_ms(1);
    }
    if (g_window && (atomic_load(&g_stop) || host_platform_stop_requested()))
        display_hxui_quit(g_window);
    return NULL;
}

int main(int argc, char **argv) {
    const char *elf_path = NULL, *files = NULL, *dump = NULL, *shot = NULL;
    const InputLayout *layout = &input_layout_us;
    bool        unplugged = false;
    unsigned    width = 0, height = 0, buffers = 2, grey = 0;
    int         letters = 0;
    DisplayHxuiConfig cfg = { .title = "microgarbage display", .format = GFX_1BIT, .scale = 0,
                              .dots = true, .paper = 0xB4C2A2, .ink = 0x1F2A24 };

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (sscanf(a, "--size=%ux%u", &width, &height) == 2) continue;
        if (sscanf(a, "--scale=%d", &cfg.scale) == 1) continue;
        if (sscanf(a, "--letters=%d", &letters) == 1 && letters >= 0 && letters <= 16) continue;
        if (sscanf(a, "--buffers=%u", &buffers) == 1) continue;
        if (sscanf(a, "--bus=%u", &cfg.bus_khz) == 1) continue;
        if (sscanf(a, "--frames=%u", &g_max_frames) == 1) continue;
        if (sscanf(a, "--seconds=%u", &g_max_seconds) == 1) continue;
        if (sscanf(a, "--grey=%u", &grey) == 1 && grey >= 1 && grey <= 8) { cfg.format = GFX_8BIT; continue; }
        if (!strcmp(a, "--color"))   { cfg.format = GFX_8BIT; continue; }
        if (!strcmp(a, "--no-dots")) { cfg.dots = false; continue; }
        if (!strcmp(a, "--changed")) { cfg.show_changed = true; continue; }
        if (!strcmp(a, "--uk"))        { layout = &input_layout_uk; continue; }
        if (!strcmp(a, "--unplugged")) { unplugged = true; continue; }
        if (!strcmp(a, "--shell"))     { g_shell = true; continue; }
        if (!strncmp(a, "--files=", 8)) { files = a + 8; continue; }
        if (!strncmp(a, "--type=", 7)) { g_type = a + 7; continue; }
        if (!strncmp(a, "--dump=", 7)) { dump = a + 7; continue; }
        if (!strncmp(a, "--shot=", 7)) { shot = a + 7; continue; }
        if (a[0] == '-') { usage(); return 2; }
        elf_path = a;
    }
    if (g_shell && grey) {
        fputs("host: --shell is in colour or 1-bit, not --grey\n", stderr);
        return 2;
    }
    cfg.grey = (uint8_t)grey;
    if (g_shell) {
        const char *k_shell = "../05_shell/dist/shell/release/shell.elf";
        if (!elf_path) elf_path = readable(k_shell) ? k_shell : "../05_shell/dist/shell/debug/shell.elf";
        if (!files) files = "../05_shell/host_files_src/dist/packages/host_files";
        if (!width) { width = 320; height = 240; cfg.format = GFX_8BIT; }
        if (!cfg.scale) cfg.scale = 3;
    }
    if (!elf_path) elf_path = "dist/demo/debug/demo.elf";
    if (!width && !height) { width = 128; height = 64; }
    if (!cfg.scale) cfg.scale = 5;
    if (!width || !height || width > 1024 || height > 1024 || buffers < 1 || buffers > 2) {
        usage();
        return 2;
    }

    size_t   elf_size = 0;
    uint8_t *elf = load_file(elf_path, &elf_size);
    if (!elf) {
        fprintf(stderr, "host: can't read %s%s\n", elf_path,
                g_shell ? " (build 05_shell and its host_files_src first)" : "");
        return 1;
    }

    keyboard_init(layout);
    cfg.keyboard = &g_port;
    cfg.unplugged = unplugged;
    if (!unplugged) usb_sim_plug(&g_port, true);

    /* The display: a window, or image files. */
    DisplayInfo info = { (uint16_t)width, (uint16_t)height, cfg.format, 0, 1, 1, (uint8_t)letters, cfg.grey };
    DisplayDump images = { .prefix = dump, .panel = g_panel, .width = info.width,
                          .height = info.height, .format = cfg.format,
                          .paper = cfg.paper, .ink = cfg.ink };
    const DisplayBackend *backend = &display_dump;
    void                 *ctx = &images;
    if (!dump) {
        cfg.width = info.width;
        cfg.height = info.height;
        g_window = display_hxui_open(&cfg);
        if (!g_window) {
            fprintf(stderr, "host: no window (--dump=PREFIX writes images instead)\n");
            return 1;
        }
        backend = &display_hxui;
        ctx = g_window;
    }
    if (!display_init(&g_display, &info, backend, ctx, g_buffer[0],
                      buffers == 2 ? g_buffer[1] : NULL)) {
        fprintf(stderr, "host: display_init failed\n");
        return 1;
    }
    gfx_glyphs_init(&g_glyphs, g_letters, sizeof g_letters);
    g_display.surface.glyphs = &g_glyphs;

    /* The console on it. */
    int cols, rows;
    vm_host_term_fit(&info, 1, &cols, &rows);
    if (!term_init(&g_term, cols ? cols : 1, rows ? rows : 1, HISTORY, g_cells,
                   sizeof g_cells / sizeof g_cells[0]) ||
        !vm_host_term_init(&g_console, &g_term, &g_display, &g_input, 1)) {
        fprintf(stderr, "host: the screen is too small for a character\n");
        return 1;
    }

    /* The VM, with the display's calls beside the console, files and clock. */
    VmSystemConfig vm = {
        .shared_storage = g_shared, .shared_storage_size = sizeof g_shared,
        .local_storage = g_local, .local_storage_size = sizeof g_local,
        .max_vms = 4, .spawn_data_kb = 64,
        .tick_source = host_platform_monotonic_ms, .ticks_per_second = 1000,
    };
    VmHostPlatformConfig platform = { .realtime_source = host_platform_realtime, .rand_seed = 1 };
    if (!vm_system_init(&g_sys, &vm) || !vm_host_install_stdio(&g_sys) ||
        !vm_host_install_platform(&g_sys, &platform) ||
        !vm_host_install_fs(&g_sys) || !vm_host_install_tui(&g_sys) ||
        !vm_host_install_gfx(&g_sys, &g_display) || !vm_host_install_input(&g_sys, &g_input) ||
        !disk_init()) {
        fprintf(stderr, "host: the VM system didn't start\n");
        return 1;
    }
    if (g_shell) vm_host_set_transport(&g_console.transport);
    if (files && !vm_host_fs_mount_host("host", files, false))
        fprintf(stderr, "host: can't open the folder %s: no /host\n", files);
    VmLoadVmResult lr = vm_system_load_vm(&g_sys, elf, elf_size, 64 * 1024,
                                          VM_BACKING_COPY_RAM, VM_BACKING_COPY_RAM);
    if (lr.code != VM_SYS_OK) {
        fprintf(stderr, "host: %s didn't load (%d)\n", elf_path, lr.code);
        return 1;
    }
    host_platform_install_stop_handler();

    if (g_window) {
        pthread_t t;
        if (pthread_create(&t, NULL, run_vm, NULL) != 0) return 1;
        display_hxui_run(g_window);
        atomic_store(&g_stop, true);
        pthread_join(t, NULL);
        if (shot && !display_hxui_shot(g_window, shot))
            fprintf(stderr, "host: can't write %s\n", shot);
        display_hxui_close(g_window);
    } else {
        run_vm(NULL);
    }

    const DisplayStats *s = &g_display.stats;
    if (s->frames) {
        double screen = (double)width * height * s->frames / 100.0;
        printf("%u frames; of the screen, on average %.1f%% sent a frame, %.1f%% copied\n",
               (unsigned)s->frames, (double)s->sent / screen, (double)s->copied / screen);
    }
    vm_system_destroy(&g_sys);
    free(elf);
    return 0;
}
