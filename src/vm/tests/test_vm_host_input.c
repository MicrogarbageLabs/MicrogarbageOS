/* ============================================================
 *  test_vm_host_input.c — the input syscalls
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "vm_host_input"
#include "hxtests.h"
#include "example_elf.h"

#include "gfx/display.h"
#include "usb/usb_host.h"
#include "usb/usb_keyboard.h"
#include "usb/usb_sim.h"
#include "vm/vm_core.h"
#include "vm/vm_ecall.h"
#include "vm/vm_host_gfx.h"
#include "vm/vm_host_input.h"
#include "vm/vm_host_platform.h"
#include "vm/vm_system.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t  g_shared[16 * 1024], g_local[128 * 1024], g_data[2][4096];
static VmSystem g_sys;
static VmCpu    g_cpu[2];
static Input    g_in;

#define DATA 0x80000000u      /* region 2 */

static void start(bool input) {
    VmSystemConfig cfg = {
        .shared_storage = g_shared, .shared_storage_size = sizeof g_shared,
        .local_storage = g_local, .local_storage_size = sizeof g_local,
        .max_vms = 2, .spawn_data_kb = 8,
    };
    memset(g_data, 0, sizeof g_data);
    input_init(&g_in, NULL);
    HXREQUIRE(vm_system_init(&g_sys, &cfg));
    HXREQUIRE(vm_host_install_input(&g_sys, input ? &g_in : NULL));
    for (int i = 0; i < 2; i++) {
        vm_init(&g_cpu[i], (uint16_t)i);
        g_cpu[i].regions[2].base = g_data[i];
        g_cpu[i].regions[2].length = sizeof g_data[i];
        g_cpu[i].regions[2].writable = true;
    }
}

static int32_t call(int vm, uint32_t n, uint32_t a0, uint32_t a1) {
    VmCpu *c = &g_cpu[vm];
    c->regs[VM_REG_A7] = n;
    c->regs[VM_REG_A0] = a0;
    c->regs[VM_REG_A1] = a1;
    vm_ecall_dispatch(g_sys.ecall_router, c, &g_sys);
    HXCHECK_EQ_INT(TRAP_NONE, (int)c->trap_cause);
    return (int32_t)c->regs[VM_REG_A0];
}

HXTEST(open_read_close) {
    InputEvent e[3];
    start(true);
    input_keyboard(&g_in, true, 1);
    input_key(&g_in, INPUT_KEY_A, true, 2);             /* before anyone listens */
    HXREQUIRE_EQ_INT(0, call(0, SYS_INPUT_OPEN, 0, 0));
    input_key(&g_in, INPUT_KEY_A + 1, true, 3);
    input_key(&g_in, INPUT_KEY_A + 1, false, 4);
    HXREQUIRE_EQ_INT(2, call(0, SYS_INPUT_READ, DATA + 8, 2));
    HXREQUIRE_EQ_INT(1, call(0, SYS_INPUT_READ, DATA + 8 + 2 * sizeof e[0], 2));
    HXCHECK_EQ_INT(0, call(0, SYS_INPUT_READ, DATA + 8, 2));
    memcpy(e, g_data[0] + 8, sizeof e);
    HXCHECK_EQ_INT(INPUT_KEYBOARD_IN, e[0].kind);
    HXCHECK_EQ_INT(INPUT_DOWN, e[1].kind);
    HXCHECK_EQ_INT('b', (int)e[1].text);
    HXCHECK_EQ_INT(INPUT_UP, e[2].kind);
    HXCHECK_EQ_INT(0, call(0, SYS_INPUT_CLOSE, 0, 0));
    HXCHECK_EQ_INT(-VM_EBUSY, call(0, SYS_INPUT_READ, DATA, 1));
}

HXTEST(one_reader) {
    start(true);
    HXREQUIRE_EQ_INT(0, call(0, SYS_INPUT_OPEN, 0, 0));
    HXCHECK_EQ_INT(-VM_EBUSY, call(1, SYS_INPUT_OPEN, 0, 0));
    HXCHECK_EQ_INT(-VM_EBUSY, call(1, SYS_INPUT_READ, DATA, 1));
    HXCHECK_EQ_INT(-VM_EBUSY, call(1, SYS_INPUT_CLOSE, 0, 0));
    vm_host_input_release_for_vm(1);
    HXCHECK_EQ_INT(-VM_EBUSY, call(1, SYS_INPUT_OPEN, 0, 0));
    vm_host_input_release_for_vm(0);                    /* it was killed */
    HXCHECK_EQ_INT(0, call(1, SYS_INPUT_OPEN, 0, 0));
}

HXTEST(a_bad_buffer_loses_nothing) {
    start(true);
    HXREQUIRE_EQ_INT(0, call(0, SYS_INPUT_OPEN, 0, 0));
    input_key(&g_in, INPUT_KEY_A, true, 0);
    HXCHECK_EQ_INT(-VM_EFAULT, call(0, SYS_INPUT_READ, 0, 1));
    HXCHECK_EQ_INT(-VM_EFAULT, call(0, SYS_INPUT_READ, DATA + sizeof g_data[0] - 12, 2));
    HXCHECK_EQ_INT(0, call(0, SYS_INPUT_READ, DATA, 0));
    HXCHECK_EQ_INT(1, call(0, SYS_INPUT_READ, DATA + sizeof g_data[0] - 12, 1));
    HXCHECK_EQ_INT(0, call(0, SYS_INPUT_READ, DATA, 0xFFFFFFFFu) > 0);
}

HXTEST(no_input) {
    start(false);
    HXCHECK_EQ_INT(-VM_ENODEV, call(0, SYS_INPUT_OPEN, 0, 0));
    HXCHECK_EQ_INT(-VM_ENODEV, call(0, SYS_INPUT_READ, DATA, 1));
}

/* The whole way: struck on a USB keyboard, read by a guest (09_display's
 * notepad), drawn on its screen. The same text drawn here must match. */
static uint32_t g_now;
static uint32_t now_ms(void *u) { (void)u; return g_now; }
static void on_key(void *ctx, uint8_t usage, bool down) { input_key(ctx, usage, down, g_now); }
static void on_plugged(void *ctx, bool in) { input_keyboard(ctx, in, g_now); }

HXTEST(typed_on_a_usb_keyboard_and_shown_by_a_guest) {
    static uint8_t elf[256 * 1024], local[512 * 1024], buf[GFX_BYTES(128, 64, 1)], panel[GFX_BYTES(128, 64, 1)];
    static UsbSim port;
    static UsbHost usb;
    static UsbKeyboard kbd;
    static Display d;
    static const UsbKeyboardEvents events = { on_key, on_plugged };
    const char *path = example_elf("09_display", "keys", "keys.elf");
    if (!path) hxtests_skip(EXAMPLE_ELF_SKIP_MSG("09_display"));
    FILE *f = fopen(path, "rb");
    HXREQUIRE(f != NULL);
    size_t size = fread(elf, 1, sizeof elf, f);
    fclose(f);

    DisplayInfo    info = { 128, 64, GFX_1BIT, 0, 1, 1, 0, 0 };
    DisplayDump    dump = { .panel = panel, .width = 128, .height = 64, .format = GFX_1BIT };
    VmSystemConfig cfg = {
        .shared_storage = g_shared, .shared_storage_size = sizeof g_shared,
        .local_storage = local, .local_storage_size = sizeof local,
        .max_vms = 1, .spawn_data_kb = 16, .tick_source = now_ms, .ticks_per_second = 1000,
    };
    HXREQUIRE(display_init(&d, &info, &display_dump, &dump, buf, NULL));
    HXREQUIRE(vm_system_init(&g_sys, &cfg));
    HXREQUIRE(vm_host_install_platform(&g_sys, NULL) && vm_host_install_gfx(&g_sys, &d) &&
              vm_host_install_input(&g_sys, &g_in));
    HXREQUIRE_EQ_INT(VM_SYS_OK, vm_system_load_vm(&g_sys, elf, size, 16 * 1024, VM_BACKING_COPY_RAM,
                                                  VM_BACKING_COPY_RAM).code);
    input_init(&g_in, NULL);
    usb_sim_init(&port);
    usb_keyboard_init(&kbd, &events, &g_in);
    usb_host_init(&usb, &usb_sim, &port);
    HXREQUIRE(usb_host_add_class(&usb, &usb_keyboard_class, &kbd));

    static const uint8_t keys[] = { INPUT_KEY_LEFT_SHIFT, 0x0B, 0, 0x0C, INPUT_KEY_1, 0x1B, INPUT_KEY_BACKSPACE };
    for (g_now = 0; g_now < 1500; g_now++) {
        if (g_now == 100) usb_sim_plug(&port, true);
        if (g_now >= 500 && g_now % 50 == 0 && (g_now - 500) / 50 < sizeof keys) {
            uint8_t k = keys[(g_now - 500) / 50];
            usb_sim_key(&port, k ? k : INPUT_KEY_LEFT_SHIFT, k != 0);
            if (k && k != INPUT_KEY_LEFT_SHIFT) usb_sim_key(&port, k, false);
        }
        usb_host_poll(&usb, g_now);
        input_poll(&g_in, g_now);
        for (int i = 0; i < 20 && vm_system_step(&g_sys) == VM_SCHED_RAN; i++) { }
    }

    static uint8_t want[GFX_BYTES(128, 64, 1)];
    GfxSurface s;
    gfx_surface_init(&s, want, 128, 64, GFX_1BIT);
    gfx_text(&s, 2, 1, "Hi1", 3, GFX_FONT_MONO, 1, 1, 0, false);
    gfx_fill(&s, 1 + 3 * 6, 1, 1, 8, 1);                /* the cursor */
    HXCHECK_EQ_MEM(want, panel, GFX_STRIDE(128, 1) * 54);
}

HXTESTS_MAIN()
