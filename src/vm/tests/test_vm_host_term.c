/* ============================================================
 *  test_vm_host_term.c — the console on a small screen
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "vm_host_term"
#include "hxtests.h"
#include "example_elf.h"

#include "storage/trashfs.h"
#include "vm/vm_core.h"
#include "vm/vm_ecall.h"
#include "vm/vm_host_fs.h"
#include "vm/vm_host_gfx.h"
#include "vm/vm_host_input.h"
#include "vm/vm_host_platform.h"
#include "vm/vm_host_stdio.h"
#include "vm/vm_host_term.h"
#include "vm/vm_host_tui.h"

#include <stdio.h>
#include <string.h>

enum { W = 320, H = 240, COLS = W / TERM_CELL_W, ROWS = H / TERM_CELL_H };

static uint8_t       g_shared[64 * 1024], g_local[1024 * 1024], g_disk[256 * 1024], g_elf[256 * 1024];
static uint8_t       g_buf[2][GFX_BYTES(W, H, 8)], g_panel[GFX_BYTES(W, H, 8)], g_want[GFX_BYTES(W, H, 8)];
static TermCell      g_cells[TERM_CELLS(COLS, ROWS, 50)];
static TrashfsVolume g_vol;
static VmSystem      g_sys;
static Display       g_d;
static DisplayDump   g_dump;
static Input         g_in;
static Term          g_term;
static VmHostTerm    g_con;
static uint32_t      g_now;

static uint32_t now_ms(void *u) { (void)u; return g_now; }

static void start(void) {
    DisplayInfo    info = { W, H, GFX_8BIT, 0, 1, 1, 0, 0 };
    VmSystemConfig cfg = {
        .shared_storage = g_shared, .shared_storage_size = sizeof g_shared,
        .local_storage = g_local, .local_storage_size = sizeof g_local,
        .max_vms = 4, .spawn_data_kb = 64, .tick_source = now_ms, .ticks_per_second = 1000,
    };
    g_now = 0;
    memset(g_panel, 0xEE, sizeof g_panel);
    g_dump = (DisplayDump){ .panel = g_panel, .width = W, .height = H, .format = GFX_8BIT };
    HXREQUIRE(display_init(&g_d, &info, &display_dump, &g_dump, g_buf[0], g_buf[1]));
    input_init(&g_in, NULL);
    HXREQUIRE(term_init(&g_term, COLS, ROWS, 50, g_cells, sizeof g_cells / sizeof g_cells[0]));
    HXREQUIRE(vm_host_term_init(&g_con, &g_term, &g_d, &g_in, 1));
    HXREQUIRE(vm_system_init(&g_sys, &cfg));
    HXREQUIRE(vm_host_install_stdio(&g_sys) && vm_host_install_platform(&g_sys, NULL) &&
              vm_host_install_fs(&g_sys) && vm_host_install_tui(&g_sys) &&
              vm_host_install_gfx(&g_sys, &g_d) && vm_host_install_input(&g_sys, &g_in));
    vm_host_set_transport(&g_con.transport);
}

/* What's on the panel is the terminal's screen, and nothing else. */
static void check_panel(void) {
    GfxSurface s;
    static Term     t;
    static TermCell cells[sizeof g_cells / sizeof g_cells[0]];
    memset(g_want, 0, sizeof g_want);
    gfx_surface_init(&s, g_want, W, H, GFX_8BIT);
    memcpy(cells, g_cells, sizeof cells);
    t = g_term;
    t.main = cells;
    t.alt = cells + (g_term.alt - g_term.main);
    t.shown = cells + (g_term.shown - g_term.main);
    term_redraw(&t);
    term_draw(&t, &s, (W - COLS * TERM_CELL_W) / 2, 0, 1);
    HXCHECK_EQ_MEM(g_want, g_panel, sizeof g_panel);
}

static bool on_screen(const char *text) {
    char line[COLS + 1];
    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) line[c] = (char)term_cell(&g_term, r, c).ch;
        line[COLS] = 0;
        if (strstr(line, text)) return true;
    }
    return false;
}

HXTEST(draws_what_is_printed) {
    start();
    VmHostTransport *t = &g_con.transport;
    int rows = 0, cols = 0;
    HXCHECK(t->size(t, &rows, &cols));
    HXCHECK_EQ_INT(ROWS, rows);
    HXCHECK_EQ_INT(COLS, cols);
    vm_host_term_poll(&g_con, 0);                        /* the empty screen */
    check_panel();
    uint32_t frames = g_d.stats.frames;
    HXCHECK_EQ_INT(5, t->write(t, "hello", 5));
    HXCHECK(vm_host_term_poll(&g_con, 5));               /* not so soon */
    HXCHECK_EQ_INT((int)frames, (int)g_d.stats.frames);
    HXCHECK(!vm_host_term_poll(&g_con, VM_TERM_FRAME_MS));
    HXCHECK_EQ_INT((int)frames + 1, (int)g_d.stats.frames);
    check_panel();
    vm_host_term_poll(&g_con, 100);
    HXCHECK_EQ_INT((int)frames + 1, (int)g_d.stats.frames);
    /* A frame half done waits for its end, but not for ever. */
    t->write(t, "\x1b[?2026hhalf", 12);
    HXCHECK(vm_host_term_poll(&g_con, 110));
    HXCHECK(vm_host_term_poll(&g_con, 60 + VM_TERM_FRAME_MS));
    HXCHECK_EQ_INT((int)frames + 1, (int)g_d.stats.frames);
    t->write(t, "\x1b[?2026l", 8);
    vm_host_term_poll(&g_con, 112);
    HXCHECK_EQ_INT((int)frames + 2, (int)g_d.stats.frames);
    t->write(t, "\x1b[?2026hmore", 12);
    vm_host_term_poll(&g_con, 112 + VM_TERM_HOLD_MS - 1);
    HXCHECK_EQ_INT((int)frames + 2, (int)g_d.stats.frames);
    vm_host_term_poll(&g_con, 112 + VM_TERM_HOLD_MS);
    HXCHECK_EQ_INT((int)frames + 3, (int)g_d.stats.frames);
    check_panel();
}

HXTEST(too_big_a_terminal) {
    start();
    HXCHECK(!vm_host_term_init(&g_con, &g_term, &g_d, &g_in, 2));
}

/* A panel that's still busy with the last frame. */
static Display *g_busy;
static bool slow_present(void *ctx, Display *d, const uint8_t *p, uint32_t stride, const GfxRect *r, unsigned n) {
    (void)stride; (void)r; (void)n;
    (*(int *)ctx)++;
    (void)p;
    g_busy = d;
    return true;
}

HXTEST(a_slow_panel) {
    static const DisplayBackend slow = { .present = slow_present };
    for (int buffers = 1; buffers <= 2; buffers++) {
        int sent = 0;
        DisplayInfo info = { W, H, GFX_8BIT, 0, 1, 1, 0, 0 };
        start();
        HXREQUIRE(display_init(&g_d, &info, &slow, &sent, g_buf[0], buffers == 2 ? g_buf[1] : NULL));
        VmHostTransport *t = &g_con.transport;
        uint32_t now = 0;
        vm_host_term_poll(&g_con, now);
        HXCHECK_EQ_INT(1, sent);
        t->write(t, "a", 1);
        for (int i = 0; i < 10; i++) HXCHECK(vm_host_term_poll(&g_con, now += 20));
        HXCHECK_EQ_INT(1, sent);
        t->write(t, "b", 1);
        display_sent(g_busy);
        for (int i = 0; i < 4; i++) {
            vm_host_term_poll(&g_con, now += 20);
            if (atomic_load(&g_d.sending)) display_sent(g_busy);
        }
        HXCHECK(!vm_host_term_poll(&g_con, now += 20));
        HXCHECK_EQ_INT(buffers == 2 ? 3 : 2, sent);
        /* Both letters are in the picture. */
        GfxSurface *s = display_draw(&g_d), want;
        HXREQUIRE(s != NULL);
        memset(g_want, 0, sizeof g_want);
        gfx_surface_init(&want, g_want, W, H, GFX_8BIT);
        gfx_text(&want, 1, 0, "ab", 2, GFX_FONT_MONO, 1, 7, 0, true);
        gfx_fill(&want, 1 + 12, 0, 6, 8, 7);
        HXCHECK_EQ_MEM(g_want, s->pixels, sizeof g_want);
    }
}

HXTEST(the_tui_fits_the_screen) {
    static uint8_t data[64];
    VmCpu cpu;
    start();
    vm_init(&cpu, 0);
    cpu.regions[2].base = data;
    cpu.regions[2].length = sizeof data;
    cpu.regions[2].writable = true;
    cpu.regs[VM_REG_A7] = SYS_TTY_SIZE;
    vm_ecall_dispatch(g_sys.ecall_router, &cpu, &g_sys);
    HXCHECK_EQ_INT(ROWS << 16 | COLS, (int)cpu.regs[VM_REG_A0]);
    static const struct { int rows, cols, r, c; } k[] = {
        { 0, 0, ROWS, COLS }, { 30, 80, ROWS, COLS }, { 20, 40, 20, 40 },
    };
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        cpu.regs[VM_REG_A7] = SYS_TUI_INIT;
        cpu.regs[VM_REG_A0] = (uint32_t)k[i].rows;
        cpu.regs[VM_REG_A1] = (uint32_t)k[i].cols;
        cpu.regs[VM_REG_A2] = 0;
        vm_ecall_dispatch(g_sys.ecall_router, &cpu, &g_sys);
        HXCHECK_EQ_INT(0, (int)cpu.regs[VM_REG_A0]);
        cpu.regs[VM_REG_A7] = SYS_TUI_GET_DIMS;
        vm_ecall_dispatch(g_sys.ecall_router, &cpu, &g_sys);
        HXCHECK_EQ_INT(k[i].r << 16 | k[i].c, (int)cpu.regs[VM_REG_A0]);
    }
    vm_host_tui_release_for_vm(0);
    vm_host_set_transport(NULL);
    cpu.regs[VM_REG_A7] = SYS_TTY_SIZE;
    vm_ecall_dispatch(g_sys.ecall_router, &cpu, &g_sys);
    HXCHECK_EQ_INT(0, (int)cpu.regs[VM_REG_A0]);
}

/* Struck for a guest that ended before it read them: not for the shell. */
HXTEST(keys_left_over_from_a_guest) {
    VmCpu cpu;
    start();
    vm_init(&cpu, 0);
    cpu.regs[VM_REG_A7] = SYS_INPUT_OPEN;
    vm_ecall_dispatch(g_sys.ecall_router, &cpu, &g_sys);
    HXREQUIRE(vm_host_input_in_use());
    vm_host_term_key(&g_con, &g_sys, INPUT_KEY_A, true, 1);
    vm_host_term_poll(&g_con, 1);
    vm_host_input_release_for_vm(0);
    vm_host_term_poll(&g_con, 2);
    HXCHECK_EQ_INT(0, (int)g_term.in_count);
    vm_host_term_key(&g_con, &g_sys, INPUT_KEY_A, true, 3);
    vm_host_term_poll(&g_con, 3);
    HXCHECK_EQ_INT(1, (int)g_term.in_count);
}

/* ---- the shell, on the screen ---- */

static size_t load(const char *example, const char *target, const char *name) {
    const char *path = example_elf(example, target, name);
    if (!path) hxtests_skip("examples/05_shell or 09_display not built: run ci/build.sh examples");
    FILE *f = fopen(path, "rb");
    HXREQUIRE(f != NULL);
    size_t n = fread(g_elf, 1, sizeof g_elf, f);
    fclose(f);
    return n;
}

static void put_program(const char *name, const char *example, const char *target, const char *elf) {
    TrashfsFile f;
    uint32_t    done = 0;
    size_t      n = load(example, target, elf);
    HXREQUIRE_EQ_INT(TRASHFS_OK, trashfs_open(&g_vol, name, TRASHFS_O_CREAT | TRASHFS_O_TRUNC, &f));
    HXREQUIRE_EQ_INT(TRASHFS_OK, trashfs_write(&f, g_elf, (uint32_t)n, &done, 0));
    HXREQUIRE_EQ_INT((int)n, (int)done);
    trashfs_close(&f);
}

static void run_ms(int ms) {
    while (ms--) {
        g_now++;
        input_poll(&g_in, g_now);
        vm_host_term_poll(&g_con, g_now);
        for (int i = 0; i < 20 && vm_system_step(&g_sys) == VM_SCHED_RAN; i++) { }
    }
}

static void key(uint8_t usage, bool down) { vm_host_term_key(&g_con, &g_sys, usage, down, g_now); }
static void strike(uint8_t usage) { key(usage, true); key(usage, false); run_ms(20); }

static void type(const char *s) {
    for (; *s; s++)
        for (int k = 0; k < INPUT_LAYOUT_KEYS; k++)
            if (input_layout_us.plain[k] == (uint8_t)*s) { strike((uint8_t)(INPUT_LAYOUT_FIRST + k)); break; }
}

static void end_the_program(void) {
    key(INPUT_KEY_LEFT_CTRL, true);
    key(INPUT_KEY_LEFT_ALT, true);
    strike(INPUT_KEY_BACKSPACE);
    key(INPUT_KEY_LEFT_ALT, false);
    key(INPUT_KEY_LEFT_CTRL, false);
}

static void boot(void) {
    start();
    vm_host_fs_unmount_all();
    HXREQUIRE_EQ_INT(TRASHFS_OK, trashfs_format(g_disk, sizeof g_disk, 0, 0));
    HXREQUIRE_EQ_INT(TRASHFS_OK, trashfs_mount(&g_vol, g_disk, sizeof g_disk));
    HXREQUIRE(vm_host_fs_mount_trashfs("td0", &g_vol));
    put_program("/demo", "09_display", "demo", "demo.elf");
    put_program("/keys", "09_display", "keys", "keys.elf");
    put_program("/sh", "05_shell", "shell", "shell.elf");
    size_t n = load("05_shell", "shell", "shell.elf");
    HXREQUIRE_EQ_INT(VM_SYS_OK, vm_system_load_vm(&g_sys, g_elf, n, 16 * 1024, VM_BACKING_COPY_RAM,
                                                  VM_BACKING_COPY_RAM).code);
    run_ms(100);
    HXREQUIRE(on_screen("[/td0]"));
}

HXTEST(the_shell) {
    boot();
    check_panel();
    type("pwd\n");
    run_ms(50);
    HXCHECK(on_screen("$ pwd"));
    HXCHECK_EQ_INT('/', term_cell(&g_term, 3, 0).ch);
    type("nosuch\n");
    run_ms(50);
    HXCHECK(on_screen("nosuch: unknown command"));
    HXCHECK(!vm_system_stop_child(&g_sys, 1));           /* the shell itself isn't ended */
    check_panel();
}

/* Longer than the screen is wide: typed, rubbed out, and recalled. */
HXTEST(a_line_longer_than_the_screen) {
    static const char k_line[] = "abcdefghij0123456789abcdefghij0123456789abcdefghij0123456789";
    boot();
    int row = g_term.at.row;
    type(k_line);
    HXCHECK_EQ_INT(row + 1, g_term.at.row);
    HXCHECK_EQ_INT(2 + 60 - COLS, g_term.at.col);
    for (int i = 0; i < 20; i++) strike(INPUT_KEY_BACKSPACE);
    HXCHECK_EQ_INT(row, g_term.at.row);
    HXCHECK_EQ_INT(2 + 40, g_term.at.col);
    HXCHECK_EQ_INT(' ', term_cell(&g_term, row + 1, 0).ch);
    HXCHECK_EQ_INT(' ', term_cell(&g_term, row, 42).ch);
    HXCHECK_EQ_INT('9', term_cell(&g_term, row, 41).ch);
    for (int i = 0; i < 11; i++) type("x");              /* exactly to the edge */
    HXCHECK_EQ_INT(row + 1, g_term.at.row);
    HXCHECK_EQ_INT(0, g_term.at.col);
    type("\n");
    run_ms(50);
    strike(INPUT_KEY_UP);
    row = g_term.at.row;
    type("yz");
    strike(INPUT_KEY_DOWN);                              /* and gone, both rows of it */
    HXCHECK_EQ_INT(row - 1, g_term.at.row);
    HXCHECK_EQ_INT(2, g_term.at.col);
    HXCHECK_EQ_INT(' ', term_cell(&g_term, row, 0).ch);
    HXCHECK_EQ_INT('[', term_cell(&g_term, row - 2, 0).ch);
    check_panel();
}

HXTEST(programs_take_the_screen_and_give_it_back) {
    boot();
    type("./demo\n");
    run_ms(500);
    HXREQUIRE(vm_host_gfx_in_use());
    uint32_t frames = g_d.stats.frames;
    run_ms(200);
    HXCHECK(g_d.stats.frames > frames + 3);
    end_the_program();
    run_ms(100);
    HXCHECK(!vm_host_gfx_in_use());
    HXCHECK(on_screen("run: exit 130"));
    check_panel();

    /* This one has the keys as well. */
    type("./keys\n");
    run_ms(200);
    HXREQUIRE(vm_host_gfx_in_use() && vm_host_input_in_use());
    type("q");
    HXCHECK_EQ_INT(0, (int)g_term.in_count);
    key(INPUT_KEY_ESCAPE, true);
    key(INPUT_KEY_ESCAPE, false);
    key(INPUT_KEY_A, true);                              /* too late for it, and not for the shell */
    key(INPUT_KEY_A, false);
    run_ms(200);
    HXCHECK(!vm_host_input_in_use());
    HXCHECK_EQ_INT(2, g_term.at.col);
    check_panel();
    type("pwd");
    HXCHECK(on_screen("$ pwd"));
    check_panel();
}

HXTEST(the_program_in_front_is_the_one_ended) {
    boot();
    type("./sh\n");
    run_ms(100);
    type("./demo\n");
    run_ms(200);
    HXREQUIRE(vm_host_gfx_in_use());
    key(INPUT_KEY_LEFT_CTRL, true);
    strike(INPUT_KEY_BACKSPACE);                         /* not without Alt */
    key(INPUT_KEY_LEFT_CTRL, false);
    HXCHECK(vm_host_gfx_in_use());
    end_the_program();
    run_ms(100);
    HXCHECK(!vm_host_gfx_in_use());
    HXCHECK(on_screen("run: exit 130"));                 /* the inner shell says */
    type("exit\n");
    run_ms(100);
    HXCHECK(on_screen("bye"));
    HXCHECK(vm_system_step(&g_sys) != VM_SCHED_ALL_HALTED);
}

HXTESTS_MAIN()
