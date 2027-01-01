/* ============================================================
 *  test_vm_host_text_lcd.c — SYS_LCD_*, and the console on one
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "vm_host_text_lcd"
#include "hxtests.h"
#include "example_elf.h"

#include "vm/vm_core.h"
#include "vm/vm_ecall.h"
#include "vm/vm_host_input.h"
#include "vm/vm_host_platform.h"
#include "vm/vm_host_stdio.h"
#include "vm/vm_host_term.h"
#include "vm/vm_host_text_lcd.h"
#include "vm/vm_system.h"

#include <stdio.h>
#include <string.h>

#define DATA 0x80000000u      /* region 2 */

static uint8_t    g_shared[64 * 1024], g_local[1024 * 1024], g_elf[128 * 1024], g_data[2][256];
static uint8_t    g_text[TEXT_LCD_CELLS + 1];        /* on the display */
static uint8_t    g_glyph[TEXT_LCD_GLYPHS][TEXT_LCD_CELL_H];
static unsigned   g_col, g_row, g_cursor, g_cols, g_redrawn;
static bool       g_light;
static VmSystem   g_sys;
static VmCpu      g_cpu[2];
static TextLcd    g_lcd;
static Input      g_in;
static Term       g_term;
static TermCell   g_cells[TERM_CELLS(20, 4, 10)];
static VmHostTerm g_con;
static uint32_t   g_now;

static uint32_t now_ms(void *u) { (void)u; return g_now; }
static unsigned put(void *ctx, unsigned col, unsigned row, const uint8_t *text, unsigned n) {
    (void)ctx;
    memcpy(g_text + row * g_cols + col, text, n);
    return n;
}
static bool glyph(void *ctx, unsigned n, const uint8_t *rows) { (void)ctx; memcpy(g_glyph[n], rows, 8); g_redrawn++; return true; }
static bool control(void *ctx, unsigned col, unsigned row, TextLcdCursor cursor, bool light) {
    (void)ctx;
    g_col = col; g_row = row; g_cursor = cursor; g_light = light;
    return true;
}
static const TextLcdBackend k_lcd = { .text = put, .glyph = glyph, .control = control };

static void start(unsigned cols, unsigned rows, unsigned glyphs, bool there) {
    VmSystemConfig cfg = {
        .shared_storage = g_shared, .shared_storage_size = sizeof g_shared,
        .local_storage = g_local, .local_storage_size = sizeof g_local,
        .max_vms = 2, .spawn_data_kb = 64, .tick_source = now_ms, .ticks_per_second = 1000,
    };
    TextLcdInfo info = { .cols = (uint8_t)cols, .rows = (uint8_t)rows, .cell_w = 5, .cell_h = 8, .glyphs = (uint8_t)glyphs,
                         .flags = TEXT_LCD_LINE | TEXT_LCD_BLOCK | TEXT_LCD_LIGHT };
    g_now = g_redrawn = 0;
    g_cols = cols;
    memset(g_text, 0, sizeof g_text);
    HXREQUIRE(text_lcd_init(&g_lcd, &info, &k_lcd, NULL));
    input_init(&g_in, NULL);
    HXREQUIRE(vm_system_init(&g_sys, &cfg));
    HXREQUIRE(vm_host_install_stdio(&g_sys) && vm_host_install_platform(&g_sys, NULL) &&
              vm_host_install_text_lcd(&g_sys, there ? &g_lcd : NULL) && vm_host_install_input(&g_sys, &g_in));
    HXREQUIRE(term_init(&g_term, (int)cols, (int)rows, 10, g_cells, sizeof g_cells / sizeof g_cells[0]));
    HXREQUIRE(vm_host_term_init_text(&g_con, &g_term, &g_lcd, &g_in));
    vm_host_set_transport(&g_con.transport);
    for (int i = 0; i < 2; i++) {
        vm_init(&g_cpu[i], (uint16_t)i);
        g_cpu[i].regions[2].base = g_data[i];
        g_cpu[i].regions[2].length = sizeof g_data[i];
        g_cpu[i].regions[2].writable = true;
    }
}

static int32_t call(int vm, uint32_t n, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    VmCpu *c = &g_cpu[vm];
    c->regs[VM_REG_A7] = n;
    c->regs[VM_REG_A0] = a0;
    c->regs[VM_REG_A1] = a1;
    c->regs[VM_REG_A2] = a2;
    c->regs[VM_REG_A3] = a3;
    vm_ecall_dispatch(g_sys.ecall_router, c, &g_sys);
    HXCHECK_EQ_INT(TRAP_NONE, (int)c->trap_cause);
    return (int32_t)c->regs[VM_REG_A0];
}

HXTEST(a_guest_asks_what_there_is) {
    TextLcdInfo info;
    start(16, 2, 8, true);
    HXCHECK_EQ_INT(0, call(1, SYS_LCD_INFO, DATA + 16, 0, 0, 0));       /* without having it */
    memcpy(&info, g_data[1] + 16, sizeof info);
    HXCHECK_EQ_INT(16, info.cols);
    HXCHECK_EQ_INT(2, info.rows);
    HXCHECK_EQ_INT(5, info.cell_w);
    HXCHECK_EQ_INT(8, info.cell_h);
    HXCHECK_EQ_INT(8, info.glyphs);
    HXCHECK_EQ_INT(-VM_EFAULT, call(1, SYS_LCD_INFO, DATA + 250, 0, 0, 0));
    start(16, 2, 8, false);
    HXCHECK_EQ_INT(-VM_ENODEV, call(0, SYS_LCD_INFO, DATA, 0, 0, 0));
    HXCHECK_EQ_INT(-VM_ENODEV, call(0, SYS_LCD_OPEN, 0, 0, 0, 0));
    HXCHECK_EQ_INT(-VM_ENODEV, call(0, SYS_LCD_WRITE, 0, 0, DATA, 1));
}

HXTEST(one_guest_has_it) {
    start(16, 2, 2, true);
    memcpy(g_data[0], "Hello, all of you out there", 27);
    memcpy(g_data[0] + 32, "\x01\x02\x04\x08\x10\x08\x04\xFF", 8);
    HXCHECK_EQ_INT(-VM_EBUSY, call(0, SYS_LCD_WRITE, 0, 0, DATA, 5));   /* not opened */
    HXREQUIRE_EQ_INT(0, call(0, SYS_LCD_OPEN, 0, 0, 0, 0));
    HXCHECK_EQ_INT(-VM_EBUSY, call(1, SYS_LCD_OPEN, 0, 0, 0, 0));
    HXCHECK_EQ_INT(-VM_EBUSY, call(1, SYS_LCD_LIGHT, 0, 0, 0, 0));
    HXCHECK_EQ_INT(12, call(0, SYS_LCD_WRITE, 4, 1, DATA, 27));
    HXCHECK_EQ_INT(0, call(0, SYS_LCD_WRITE, 16, 1, DATA, 27));
    HXCHECK_EQ_INT(0, call(0, SYS_LCD_WRITE, 0xFFFFFFFFu, 0, DATA, 27));
    HXCHECK_EQ_INT(-VM_EFAULT, call(0, SYS_LCD_WRITE, 0, 0, DATA + 250, 16));
    HXCHECK_EQ_INT(0, call(0, SYS_LCD_GLYPH, 1, DATA + 32, 0, 0));
    HXCHECK_EQ_INT(-VM_EINVAL, call(0, SYS_LCD_GLYPH, 2, DATA + 32, 0, 0));
    HXCHECK_EQ_INT(-VM_EFAULT, call(0, SYS_LCD_GLYPH, 1, DATA + 252, 0, 0));
    HXCHECK_EQ_INT(0, call(0, SYS_LCD_CURSOR, 3, 1, TEXT_LCD_CURSOR_BLOCK, 0));
    HXCHECK_EQ_INT(-VM_EINVAL, call(0, SYS_LCD_CURSOR, 3, 1, 3, 0));
    HXCHECK_EQ_INT(0, call(0, SYS_LCD_LIGHT, 0, 0, 0, 0));
    vm_host_term_poll(&g_con, 0);
    HXCHECK_EQ_MEM("                    Hello, all o", g_text, 32);
    HXCHECK_EQ_MEM("\x01\x02\x04\x08\x10\x08\x04\x1F", g_glyph[1], 8);
    HXCHECK_EQ_INT(3, (int)g_col);
    HXCHECK_EQ_INT(TEXT_LCD_CURSOR_BLOCK, (int)g_cursor);
    HXCHECK(!g_light);
    vm_host_text_lcd_release_for_vm(0);
    HXCHECK_EQ_INT(0, call(1, SYS_LCD_OPEN, 0, 0, 0, 0));
    HXCHECK(g_lcd.light);                                 /* as new */
}

HXTEST(the_console_is_on_it) {
    start(20, 4, 8, true);
    VmHostTransport *t = &g_con.transport;
    int rows = 0, cols = 0;
    HXCHECK(t->size(t, &rows, &cols));
    HXCHECK_EQ_INT(4, rows);
    HXCHECK_EQ_INT(20, cols);
    t->write(t, "one\ntwo\n", 8);
    (void)vm_host_term_poll(&g_con, 0);
    HXCHECK_EQ_MEM("one                 two                                                         ", g_text, 80);
    HXCHECK_EQ_INT(TEXT_LCD_CURSOR_LINE, (int)g_cursor);
    HXCHECK_EQ_INT(2, (int)g_row);
    t->write(t, "three\nfour\nfive", 15);                  /* it scrolls */
    HXCHECK(vm_host_term_poll(&g_con, 3));                /* not so soon */
    HXCHECK(!vm_host_term_poll(&g_con, 50));
    HXCHECK_EQ_MEM("two                 three               four                five                ", g_text, 80);
    /* A guest takes it, and gives it back. */
    HXREQUIRE_EQ_INT(0, call(0, SYS_LCD_OPEN, 0, 0, 0, 0));
    memcpy(g_data[0], "mine", 4);
    call(0, SYS_LCD_WRITE, 0, 0, DATA, 4);
    t->write(t, "!", 1);
    (void)vm_host_term_poll(&g_con, 100);
    HXCHECK_EQ_MEM("mine                                                                            ", g_text, 80);
    call(0, SYS_LCD_CLOSE, 0, 0, 0, 0);
    (void)vm_host_term_poll(&g_con, 101);
    HXCHECK_EQ_MEM("two                 three               four                five!               ", g_text, 80);
    Term big = g_term;
    big.rows = 5;
    HXCHECK(!vm_host_term_init_text(&g_con, &big, &g_lcd, &g_in));
}

/* 09_display's program, on displays that can do more and less. */
static void run_meter(unsigned cols, unsigned rows, unsigned glyphs, unsigned ms) {
    const char *path = example_elf("09_display", "lcd", "lcd.elf");
    if (!path) hxtests_skip("examples/09_display not built: run ci/build.sh examples");
    FILE  *f = fopen(path, "rb");
    size_t n = fread(g_elf, 1, sizeof g_elf, f);
    fclose(f);
    start(cols, rows, glyphs, true);
    HXREQUIRE_EQ_INT(VM_SYS_OK, vm_system_load_vm(&g_sys, g_elf, n, 64 * 1024, VM_BACKING_COPY_RAM, VM_BACKING_COPY_RAM).code);
    input_keyboard(&g_in, true, 0);
    for (; g_now < ms; g_now++) {
        input_poll(&g_in, g_now);
        (void)vm_host_term_poll(&g_con, g_now);
        for (int k = 0; k < 20 && vm_system_step(&g_sys) == VM_SCHED_RAN; k++) {}
        if (g_now == ms / 2) vm_host_term_key(&g_con, &g_sys, INPUT_KEY_A + 11, true, g_now);    /* L */
        if (g_now == ms / 2 + 60) vm_host_term_key(&g_con, &g_sys, INPUT_KEY_A + 11, false, g_now);
    }
}

HXTEST(a_program_fits_itself_to_the_display) {
    run_meter(20, 4, 8, 3000);
    HXCHECK_EQ_MEM("Level", g_text, 5);
    HXCHECK_EQ_INT(TEXT_LCD_GLYPH(5), g_text[19]);        /* the heart */
    HXCHECK_EQ_INT(TEXT_LCD_GLYPH(4), g_text[20]);        /* five columns of dots */
    HXCHECK(g_redrawn > 8 + 6 + 2);                       /* it beats */
    HXCHECK_EQ_MEM("20x4, 8 own chars   ", g_text + 40, 20);
    HXCHECK(!g_light);
    run_meter(20, 4, 0, 3000);
    HXCHECK_EQ_INT('#', g_text[20]);
    HXCHECK_EQ_INT(0, (int)g_redrawn);
    run_meter(8, 1, 8, 1000);
    HXCHECK_EQ_INT(TEXT_LCD_GLYPH(4), g_text[0]);
    HXCHECK(g_text[7] >= '0' && g_text[7] <= '9');
}

HXTESTS_MAIN()
