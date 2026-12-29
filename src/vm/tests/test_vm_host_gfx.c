/* ============================================================
 *  test_vm_host_gfx.c — the display syscalls
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "vm_host_gfx"
#include "hxtests.h"
#include "example_elf.h"

#include "vm/vm_core.h"
#include "vm/vm_ecall.h"
#include "vm/vm_host_gfx.h"
#include "vm/vm_host_platform.h"
#include "vm/vm_system.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 64
#define H 48

static uint8_t  g_shared[16 * 1024], g_local[128 * 1024], g_data[2][4096];
static VmSystem g_sys;
static VmCpu    g_cpu[2];
static Display  g_d;
static uint8_t  g_buf[GFX_BYTES(W, H, 8)], g_panel[GFX_BYTES(W, H, 8)];
static DisplayDump g_dump;

/* A panel that finishes when told to. */
static bool g_hold;
static bool hold_present(void *ctx, Display *d, const uint8_t *px, uint32_t stride,
                         const GfxRect *r, unsigned n) {
    bool ok = display_dump.present(ctx, d, px, stride, r, n);
    if (g_hold) atomic_store(&d->sending, true);
    return ok;
}
static void hold_palette(void *ctx, const uint32_t *rgb) { display_dump.palette(ctx, rgb); }
static const DisplayBackend k_hold = { hold_present, hold_palette, NULL };

static bool start(int format, bool screen) {
    VmSystemConfig cfg = {
        .shared_storage = g_shared, .shared_storage_size = sizeof g_shared,
        .local_storage = g_local, .local_storage_size = sizeof g_local,
        .max_vms = 2, .spawn_data_kb = 8,
    };
    DisplayInfo info = { W, H, (uint8_t)format, 0, 1, 1, 3, 0 };
    memset(g_data, 0, sizeof g_data);
    memset(&g_dump, 0, sizeof g_dump);
    g_dump.panel = g_panel;
    g_dump.width = W;
    g_dump.height = H;
    g_dump.format = (uint8_t)format;
    g_hold = false;
    if (!display_init(&g_d, &info, &k_hold, &g_dump, g_buf, NULL)) return false;
    if (!vm_system_init(&g_sys, &cfg)) return false;
    if (!vm_host_install_gfx(&g_sys, screen ? &g_d : NULL)) return false;
    for (int i = 0; i < 2; i++) {
        vm_init(&g_cpu[i], (uint16_t)i);
        g_cpu[i].regions[2].base = g_data[i];
        g_cpu[i].regions[2].length = sizeof g_data[i];
        g_cpu[i].regions[2].writable = true;
    }
    return true;
}

#define DATA 0x80000000u      /* region 2 */

static int32_t call(int vm, uint32_t n, uint32_t a0, uint32_t a1, uint32_t a2) {
    VmCpu *c = &g_cpu[vm];
    c->regs[VM_REG_A7] = n;
    c->regs[VM_REG_A0] = a0;
    c->regs[VM_REG_A1] = a1;
    c->regs[VM_REG_A2] = a2;
    vm_ecall_dispatch(g_sys.ecall_router, c, &g_sys);
    HXCHECK_EQ_INT(TRAP_NONE, (int)c->trap_cause);   /* an error, never a trap */
    return (int32_t)c->regs[VM_REG_A0];
}

static uint32_t fill_cmd(int vm, uint32_t at, int x, int y, int w, int h, uint8_t color) {
    GfxCmdRect c = { { GFX_OP_FILL, sizeof c }, (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, color, { 0 } };
    memcpy(g_data[vm] + at, &c, sizeof c);
    return at + (uint32_t)sizeof c;
}

HXTEST(open_draw_present_close) {
    GfxScreenInfo info;
    GfxSurface    p;
    HXREQUIRE(start(8, true));
    HXREQUIRE_EQ_INT(0, call(0, SYS_GFX_OPEN, DATA + 100, 0, 0));
    memcpy(&info, g_data[0] + 100, sizeof info);
    HXCHECK_EQ_INT(W, info.width);
    HXCHECK_EQ_INT(H, info.height);
    HXCHECK_EQ_INT(8, info.format);
    HXCHECK_EQ_INT(1, info.buffers);
    HXCHECK_EQ_INT(3, info.scale);

    uint32_t n = fill_cmd(0, 0, 3, 4, 5, 6, 77);
    HXCHECK_EQ_INT((int)n, call(0, SYS_GFX_DRAW, DATA, n, 0));
    HXCHECK_EQ_INT(0, call(0, SYS_GFX_PRESENT, 0, 0, 0));
    gfx_surface_init(&p, g_panel, W, H, 8);
    HXCHECK_EQ_INT(77, gfx_get(&p, 7, 9));
    HXCHECK_EQ_INT(0, gfx_get(&p, 8, 9));
    HXCHECK_EQ_INT(0, call(0, SYS_GFX_CLOSE, 0, 0, 0));
    HXCHECK_EQ_INT(-VM_EBUSY, call(0, SYS_GFX_DRAW, DATA, n, 0));
}

HXTEST(a_guest_is_told_the_screen_is_grey) {
    GfxScreenInfo info;
    DisplayInfo   grey = { W, H, GFX_8BIT, 0, 1, 1, 0, 4 };
    HXREQUIRE(start(8, true));
    HXREQUIRE_EQ_INT(0, call(0, SYS_GFX_OPEN, DATA + 100, 0, 0));
    memcpy(&info, g_data[0] + 100, sizeof info);
    HXCHECK_EQ_INT(0, info.grey);
    HXCHECK_EQ_INT(0, call(0, SYS_GFX_PALETTE, DATA, 0, 1));
    HXREQUIRE(display_init(&g_d, &grey, &k_hold, &g_dump, g_buf, NULL));
    HXREQUIRE_EQ_INT(0, call(0, SYS_GFX_OPEN, DATA + 100, 0, 0));
    memcpy(&info, g_data[0] + 100, sizeof info);
    HXCHECK_EQ_INT(4, info.grey);
    HXCHECK_EQ_INT(-VM_EINVAL, call(0, SYS_GFX_PALETTE, DATA, 0, 1));
}

HXTEST(a_display_that_goes_and_comes_back) {
    HXREQUIRE(start(8, true));
    HXREQUIRE_EQ_INT(0, call(0, SYS_GFX_OPEN, DATA + 100, 0, 0));
    vm_host_gfx_set_display(NULL);
    HXCHECK(!vm_host_gfx_in_use());
    HXCHECK_EQ_INT(-VM_ENODEV, call(0, SYS_GFX_PRESENT, 0, 0, 0));
    HXCHECK_EQ_INT(-VM_ENODEV, call(1, SYS_GFX_OPEN, DATA + 100, 0, 0));
    vm_host_gfx_set_display(&g_d);
    HXCHECK_EQ_INT(-VM_EBUSY, call(0, SYS_GFX_PRESENT, 0, 0, 0));      /* it has to open it again */
    HXCHECK_EQ_INT(0, call(1, SYS_GFX_OPEN, DATA + 100, 0, 0));
}

HXTEST(one_owner_and_a_clean_screen_for_the_next) {
    HXREQUIRE(start(8, true));
    HXCHECK_EQ_INT(-VM_EBUSY, call(0, SYS_GFX_PRESENT, 0, 0, 0));      /* not opened */
    HXREQUIRE_EQ_INT(0, call(0, SYS_GFX_OPEN, DATA + 100, 0, 0));
    HXCHECK_EQ_INT(-VM_EBUSY, call(1, SYS_GFX_OPEN, DATA + 100, 0, 0));
    HXCHECK_EQ_INT(-VM_EBUSY, call(1, SYS_GFX_DRAW, DATA, 16, 0));
    HXCHECK_EQ_INT(-VM_EBUSY, call(1, SYS_GFX_CLOSE, 0, 0, 0));

    /* The first leaves a mess, and is killed. */
    uint32_t n = fill_cmd(0, 0, 0, 0, W, H, 9);
    GfxCmdRect clip = { { GFX_OP_CLIP, sizeof clip }, 1, 1, 2, 2, 0, { 0 } };
    memcpy(g_data[0] + n, &clip, sizeof clip);
    HXREQUIRE(call(0, SYS_GFX_DRAW, DATA, n + sizeof clip, 0) > 0);
    uint32_t rgb = 0x123456;
    memcpy(g_data[0] + 200, &rgb, 4);
    HXREQUIRE_EQ_INT(0, call(0, SYS_GFX_PALETTE, DATA + 200, 9, 1));
    HXREQUIRE_EQ_INT(0x123456, (int)g_d.palette[9]);
    vm_host_gfx_release_for_vm(1);                                      /* not its owner */
    HXCHECK_EQ_INT(-VM_EBUSY, call(1, SYS_GFX_OPEN, DATA + 100, 0, 0));
    vm_host_gfx_release_for_vm(0);

    HXREQUIRE_EQ_INT(0, call(1, SYS_GFX_OPEN, DATA + 100, 0, 0));
    HXCHECK_EQ_INT(0, gfx_get(&g_d.surface, 20, 20));
    HXCHECK_EQ_INT(W, g_d.surface.clip.x1);
    HXCHECK_EQ_INT(0xFF0000, (int)g_d.palette[9]);
}

HXTEST(a_busy_panel_says_try_again) {
    HXREQUIRE(start(1, true));
    HXREQUIRE_EQ_INT(0, call(0, SYS_GFX_OPEN, DATA + 100, 0, 0));
    uint32_t n = fill_cmd(0, 0, 0, 0, 9, 9, 1);
    g_hold = true;
    HXCHECK_EQ_INT(0, call(0, SYS_GFX_PRESENT, 0, 0, 0));
    HXCHECK_EQ_INT(-VM_EAGAIN, call(0, SYS_GFX_DRAW, DATA, n, 0));
    HXCHECK_EQ_INT(-VM_EAGAIN, call(0, SYS_GFX_PRESENT, 0, 0, 0));
    vm_host_gfx_release_for_vm(0);
    HXCHECK_EQ_INT(-VM_EAGAIN, call(1, SYS_GFX_OPEN, DATA + 100, 0, 0));
    display_sent(&g_d);
    HXCHECK_EQ_INT(0, call(1, SYS_GFX_OPEN, DATA + 100, 0, 0));
}

HXTEST(bad_arguments_are_errors) {
    HXREQUIRE(start(8, true));
    HXCHECK_EQ_INT(-VM_EFAULT, call(0, SYS_GFX_OPEN, 0, 0, 0));
    HXCHECK_EQ_INT(-VM_EFAULT, call(0, SYS_GFX_OPEN, DATA + sizeof g_data[0] - 4, 0, 0));
    HXREQUIRE_EQ_INT(0, call(0, SYS_GFX_OPEN, DATA + 100, 0, 0));
    uint32_t n = fill_cmd(0, 0, 0, 0, 9, 9, 1);
    HXCHECK_EQ_INT(0, call(0, SYS_GFX_DRAW, DATA, 0, 0));
    HXCHECK_EQ_INT(-VM_EINVAL, call(0, SYS_GFX_DRAW, DATA + 2, n, 0));
    HXCHECK_EQ_INT(-VM_EINVAL, call(0, SYS_GFX_DRAW, DATA, 0x80000000u, 0));
    HXCHECK_EQ_INT(-VM_EFAULT, call(0, SYS_GFX_DRAW, DATA, sizeof g_data[0] + 4, 0));
    HXCHECK_EQ_INT(-VM_EFAULT, call(0, SYS_GFX_DRAW, 0x10, n, 0));
    HXCHECK_EQ_INT(-VM_EINVAL, call(0, SYS_GFX_DRAW, DATA, n - 4, 0));
    HXCHECK_EQ_INT(-VM_EINVAL, call(0, SYS_GFX_PRESENT, 2, 0, 0));
    HXCHECK_EQ_INT(-VM_EINVAL, call(0, SYS_GFX_PALETTE, DATA, 256, 1));
    HXCHECK_EQ_INT(-VM_EINVAL, call(0, SYS_GFX_PALETTE, DATA, 1, 0xFFFFFFFFu));
    HXCHECK_EQ_INT(-VM_EFAULT, call(0, SYS_GFX_PALETTE, 0, 0, 1));

    /* An image running off the end of the caller's memory. */
    GfxCmdStamp c = { { GFX_OP_STAMP, sizeof c }, DATA + sizeof g_data[0] - 64, 8,
                      0, 0, 0, 0, 8, 8, GFX_8BIT, GFX_COPY, 0, 0, 0, { 0 } };
    memcpy(g_data[0], &c, sizeof c);
    HXCHECK_EQ_INT((int)sizeof c, call(0, SYS_GFX_DRAW, DATA, sizeof c, 0));
    c.addr++;
    memcpy(g_data[0], &c, sizeof c);
    HXCHECK_EQ_INT(-VM_EFAULT, call(0, SYS_GFX_DRAW, DATA, sizeof c, 0));
}

HXTEST(a_long_list_is_drawn_in_turns) {
    HXREQUIRE(start(8, true));
    HXREQUIRE_EQ_INT(0, call(0, SYS_GFX_OPEN, DATA + 4000, 0, 0));
    uint32_t n = 0, at = 0;
    for (int i = 0; i < 200; i++) n = fill_cmd(0, n, 0, 0, W, H, (uint8_t)i);
    int calls = 0;
    while (at < n) {
        int32_t r = call(0, SYS_GFX_DRAW, DATA + at, n - at, 0);
        HXREQUIRE(r > 0);
        at += (uint32_t)r;
        calls++;
    }
    HXCHECK(calls > 1 && calls < 50);
    HXCHECK_EQ_INT(199, gfx_get(&g_d.surface, 5, 5));
}

HXTEST(no_screen) {
    HXREQUIRE(start(8, false));
    HXCHECK_EQ_INT(-VM_ENODEV, call(0, SYS_GFX_OPEN, DATA, 0, 0));
    HXCHECK_EQ_INT(-VM_ENODEV, call(0, SYS_GFX_DRAW, DATA, 16, 0));
}

/* The demo of examples/09_display, through the guest's library: the panel
 * shows the same with one buffer, with two, and with two that flip. */
static uint8_t g_big[2][GFX_BYTES(128, 64, 8)], g_seen[3][GFX_BYTES(128, 64, 8)];
static uint8_t g_demo_local[512 * 1024];

static void run_demo(const uint8_t *elf, size_t size, int buffers, unsigned flags, uint8_t *panel) {
    static Display d;
    DisplayInfo    info = { 128, 64, GFX_8BIT, (uint8_t)flags, 1, 1, 0, 0 };
    DisplayDump    p = { .panel = panel, .width = 128, .height = 64, .format = GFX_8BIT };
    VmSystemConfig cfg = {
        .shared_storage = g_shared, .shared_storage_size = sizeof g_shared,
        .local_storage = g_demo_local, .local_storage_size = sizeof g_demo_local,
        .max_vms = 1, .spawn_data_kb = 16,
    };
    HXREQUIRE(display_init(&d, &info, &display_dump, &p, g_big[0], buffers == 2 ? g_big[1] : NULL));
    HXREQUIRE(vm_system_init(&g_sys, &cfg));
    HXREQUIRE(vm_host_install_platform(&g_sys, NULL));
    HXREQUIRE(vm_host_install_gfx(&g_sys, &d));
    HXREQUIRE_EQ_INT(VM_SYS_OK, vm_system_load_vm(&g_sys, elf, size, 16 * 1024, VM_BACKING_COPY_RAM,
                                                  VM_BACKING_COPY_RAM).code);
    for (long i = 0; d.stats.frames < 40; i++) {
        HXREQUIRE(i < 5000000);
        HXREQUIRE(vm_system_step(&g_sys) != VM_SCHED_ALL_HALTED);
    }
    vm_system_destroy(&g_sys);
}

HXTEST(the_demo_guest_draws_the_same_on_every_kind_of_display) {
    const char *path = example_elf("09_display", "demo", "demo.elf");
    if (!path) hxtests_skip(EXAMPLE_ELF_SKIP_MSG("09_display"));
    static uint8_t elf[256 * 1024];
    FILE *f = fopen(path, "rb");
    HXREQUIRE(f != NULL);
    size_t size = fread(elf, 1, sizeof elf, f);
    fclose(f);
    HXREQUIRE(size > 0 && size < sizeof elf);

    run_demo(elf, size, 1, 0, g_seen[0]);
    run_demo(elf, size, 2, 0, g_seen[1]);
    run_demo(elf, size, 2, DISPLAY_SCANOUT, g_seen[2]);
    HXCHECK_EQ_MEM(g_seen[0], g_seen[1], sizeof g_seen[0]);
    HXCHECK_EQ_MEM(g_seen[0], g_seen[2], sizeof g_seen[0]);
    int inked = 0;
    for (size_t i = 0; i < sizeof g_seen[0]; i++) inked += g_seen[0][i] != 0;
    HXCHECK(inked > 1500 && inked < 6000);
}

HXTESTS_MAIN()
